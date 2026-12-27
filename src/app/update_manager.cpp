#include "app/update_manager.h"
#include "common/logger.h"
#include "common/vfs_types.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <shellapi.h>
#include <vector>
#include <winhttp.h>

namespace koma {

namespace {

struct WinHttpHandle {
    HINTERNET h = nullptr;
    WinHttpHandle() = default;
    explicit WinHttpHandle(HINTERNET handle) : h(handle) {}
    ~WinHttpHandle() {
        if (h) WinHttpCloseHandle(h);
    }
    WinHttpHandle(const WinHttpHandle&) = delete;
    WinHttpHandle& operator=(const WinHttpHandle&) = delete;
    explicit operator bool() const { return h != nullptr; }
};

std::wstring GetCurrentExeDirectory() {
    wchar_t buf[MAX_PATH]{};
    DWORD len = GetModuleFileNameW(nullptr, buf, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) return L"";
    return std::filesystem::path(buf).parent_path().wstring();
}

std::wstring GetUpdateTempDirectory() {
    wchar_t temp_dir[MAX_PATH]{};
    DWORD len = GetTempPathW(MAX_PATH, temp_dir);
    std::filesystem::path base = (len > 0) ? std::filesystem::path(temp_dir) : std::filesystem::temp_directory_path();
    std::filesystem::path dir = base / L"KomaView-Update";
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    return dir.wstring();
}

bool CrackHttpsUrl(const std::string& url_utf8, std::wstring& out_host, INTERNET_PORT& out_port, std::wstring& out_path) {
    std::wstring url_w = Utf8ToWide(url_utf8);
    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t host_buf[512]{};
    wchar_t path_buf[4096]{};
    uc.lpszHostName = host_buf;
    uc.dwHostNameLength = static_cast<DWORD>(std::size(host_buf));
    uc.lpszUrlPath = path_buf;
    uc.dwUrlPathLength = static_cast<DWORD>(std::size(path_buf));

    if (!WinHttpCrackUrl(url_w.c_str(), static_cast<DWORD>(url_w.size()), 0, &uc)) {
        return false;
    }
    if (uc.nScheme != INTERNET_SCHEME_HTTPS) {
        return false;
    }
    out_host = host_buf;
    out_port = uc.nPort;
    out_path = path_buf;
    if (out_path.empty()) out_path = L"/";
    return !out_host.empty();
}

bool HttpGetString(const std::string& url, std::string& out_body, std::string& out_error) {
    std::wstring host, path;
    INTERNET_PORT port = INTERNET_DEFAULT_HTTPS_PORT;
    if (!CrackHttpsUrl(url, host, port, path)) {
        out_error = "URL の解析に失敗しました";
        return false;
    }

    std::wstring ua = L"KomaView/" + Utf8ToWide(KOMA_APP_VERSION);
    WinHttpHandle session(WinHttpOpen(ua.c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                      WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    if (!session) {
        out_error = "WinHTTP セッションの初期化に失敗しました";
        return false;
    }
    WinHttpSetTimeouts(session.h, 8000, 8000, 10000, 15000);

    WinHttpHandle connect(WinHttpConnect(session.h, host.c_str(), port, 0));
    if (!connect) {
        out_error = "GitHub サーバーへ接続できませんでした";
        return false;
    }

    WinHttpHandle request(WinHttpOpenRequest(connect.h, L"GET", path.c_str(), nullptr,
                                             WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                             WINHTTP_FLAG_SECURE));
    if (!request) {
        out_error = "HTTP リクエストの作成に失敗しました";
        return false;
    }

    DWORD redirect_policy = WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
    WinHttpSetOption(request.h, WINHTTP_OPTION_REDIRECT_POLICY, &redirect_policy, sizeof(redirect_policy));

    const wchar_t* headers = L"Accept: application/vnd.github+json\r\nX-GitHub-Api-Version: 2022-11-28\r\n";
    if (!WinHttpSendRequest(request.h, headers, static_cast<DWORD>(-1L),
                            WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(request.h, nullptr)) {
        out_error = "ネットワーク接続エラー（オフラインまたはタイムアウト）";
        return false;
    }

    DWORD status_code = 0;
    DWORD status_size = sizeof(status_code);
    WinHttpQueryHeaders(request.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                        WINHTTP_HEADER_NAME_BY_INDEX, &status_code, &status_size, WINHTTP_NO_HEADER_INDEX);
    if (status_code == 404) {
        out_error = "公開リリースが見つかりませんでした (404)";
        return false;
    }
    if (status_code < 200 || status_code >= 300) {
        out_error = "サーバーエラー (HTTP " + std::to_string(status_code) + ")";
        return false;
    }

    out_body.clear();
    char buf[8192];
    for (;;) {
        DWORD avail = 0;
        if (!WinHttpQueryDataAvailable(request.h, &avail)) break;
        if (avail == 0) break;
        DWORD to_read = (std::min)(avail, static_cast<DWORD>(sizeof(buf)));
        DWORD read = 0;
        if (!WinHttpReadData(request.h, buf, to_read, &read) || read == 0) break;
        out_body.append(buf, read);
        if (out_body.size() > 4 * 1024 * 1024) {
            out_error = "レスポンスサイズが大きすぎます";
            return false;
        }
    }
    return !out_body.empty();
}

} // namespace

UpdateManager::UpdateManager() = default;

UpdateManager::~UpdateManager() {
    Shutdown();
}

void UpdateManager::Initialize() {
    std::lock_guard<std::mutex> lock(mtx_);
    snap_.current_version = KOMA_APP_VERSION;
    snap_.is_installed_via_inno = DetectInnoSetupInstallation();
}

void UpdateManager::Shutdown() {
    shutting_down_.store(true);
    cancel_requested_.store(true);
    JoinWorker();
}

void UpdateManager::JoinWorker() {
    if (worker_.joinable()) {
        worker_.join();
    }
}

bool UpdateManager::DetectInnoSetupInstallation(std::wstring* out_exe_dir) {
    std::wstring exe_dir = GetCurrentExeDirectory();
    if (out_exe_dir) *out_exe_dir = exe_dir;
    if (exe_dir.empty()) return false;

    std::error_code ec;
    if (std::filesystem::exists(std::filesystem::path(exe_dir) / L"unins000.exe", ec)) {
        return true;
    }

    // Check Inno Setup uninstall registry key (HKCU and HKLM)
    const wchar_t* subkey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\{8D6E4A2B-5F91-4B3C-9E2D-7A1C4E8F3B01}_is1";
    HKEY roots[2] = {HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE};
    for (HKEY root : roots) {
        HKEY hkey = nullptr;
        if (RegOpenKeyExW(root, subkey, 0, KEY_READ, &hkey) == ERROR_SUCCESS) {
            wchar_t val[MAX_PATH]{};
            DWORD type = 0;
            DWORD size = sizeof(val);
            bool match = false;
            if (RegQueryValueExW(hkey, L"InstallLocation", nullptr, &type,
                                 reinterpret_cast<LPBYTE>(val), &size) == ERROR_SUCCESS &&
                type == REG_SZ) {
                std::filesystem::path p_reg = std::filesystem::path(val).lexically_normal();
                std::filesystem::path p_exe = std::filesystem::path(exe_dir).lexically_normal();
                std::wstring s_reg = p_reg.wstring();
                std::wstring s_exe = p_exe.wstring();
                while (!s_reg.empty() && (s_reg.back() == L'\\' || s_reg.back() == L'/')) s_reg.pop_back();
                while (!s_exe.empty() && (s_exe.back() == L'\\' || s_exe.back() == L'/')) s_exe.pop_back();
                if (_wcsicmp(s_reg.c_str(), s_exe.c_str()) == 0) {
                    match = true;
                }
            }
            RegCloseKey(hkey);
            if (match) return true;
        }
    }
    return false;
}

void UpdateManager::CheckForUpdatesAsync(bool manual) {
    if (shutting_down_.load()) return;

    {
        std::lock_guard<std::mutex> lock(mtx_);
        if (snap_.state == UpdateState::Checking || snap_.state == UpdateState::Downloading) {
            return;
        }
        snap_.state = UpdateState::Checking;
        snap_.manual_check = manual;
        if (manual) snap_.banner_dismissed = false;
        snap_.status_message = "最新バージョンを確認中...";
        snap_.error_message.clear();
    }

    JoinWorker();
    cancel_requested_.store(false);
    worker_ = std::thread(&UpdateManager::WorkerCheck, this, manual);
}

void UpdateManager::WorkerCheck(bool manual) {
    const std::string api_url = std::string("https://api.github.com/repos/") +
                                KOMA_GITHUB_OWNER + "/" + KOMA_GITHUB_REPO + "/releases/latest";

    std::string body;
    std::string err;
    if (!HttpGetString(api_url, body, err)) {
        KOMA_LOG_WARN("UPDATER", "Update check failed: %s", err.c_str());
        std::lock_guard<std::mutex> lock(mtx_);
        snap_.state = manual ? UpdateState::Error : UpdateState::Idle;
        snap_.error_message = err;
        snap_.status_message = manual ? ("確認失敗: " + err) : "";
        return;
    }

    ParsedReleaseInfo rel = ParseGitHubReleaseJson(body);
    if (!rel.valid) {
        KOMA_LOG_WARN("UPDATER", "Failed to parse GitHub release JSON");
        std::lock_guard<std::mutex> lock(mtx_);
        snap_.state = manual ? UpdateState::Error : UpdateState::Idle;
        snap_.error_message = "リリース情報の解析に失敗しました";
        snap_.status_message = manual ? snap_.error_message : "";
        return;
    }

    SemVer cur = SemVer::Parse(KOMA_APP_VERSION);
    if (rel.version > cur) {
        // Prefer Inno Setup installer (KomaView-Setup-x64.exe) for seamless silent upgrade & relaunch
        ReleaseAssetInfo chosen = rel.installer_asset;
        if (chosen.download_url.empty()) {
            chosen = rel.portable_asset;
        }

        KOMA_LOG_INFO("UPDATER", "Update available: %s -> %s (asset=%s)",
                      cur.ToString().c_str(), rel.version.ToString().c_str(), chosen.name.c_str());

        std::lock_guard<std::mutex> lock(mtx_);
        snap_.state = UpdateState::UpdateAvailable;
        snap_.latest_version = rel.version.ToString();
        snap_.tag_name = rel.tag_name;
        snap_.html_url = rel.html_url;
        snap_.release_notes = rel.release_notes;
        snap_.asset_name = chosen.name;
        snap_.asset_url = chosen.download_url;
        snap_.total_bytes = chosen.size_bytes;
        snap_.downloaded_bytes = 0;
        snap_.downloaded_file_path.clear();
        snap_.status_message = "新しいバージョン v" + snap_.latest_version + " が利用可能です";
        snap_.error_message.clear();
    } else {
        KOMA_LOG_INFO("UPDATER", "Up to date (current=%s, latest=%s)",
                      cur.ToString().c_str(), rel.version.ToString().c_str());
        std::lock_guard<std::mutex> lock(mtx_);
        snap_.state = UpdateState::UpToDate;
        snap_.latest_version = rel.version.ToString();
        snap_.tag_name = rel.tag_name;
        snap_.html_url = rel.html_url;
        snap_.status_message = "最新版 (v" + cur.ToString() + ") を使用中です";
        snap_.error_message.clear();
    }
}

void UpdateManager::StartDownloadAsync() {
    if (shutting_down_.load()) return;

    std::string url;
    std::string name;
    uint64_t expected_size = 0;
    {
        std::lock_guard<std::mutex> lock(mtx_);
        if (snap_.state == UpdateState::Downloading) return;
        if (snap_.asset_url.empty() || !IsTrustedReleaseDownloadUrl(snap_.asset_url)) {
            snap_.state = UpdateState::Error;
            snap_.error_message = "ダウンロード可能なインストーラが見つかりません";
            return;
        }
        url = snap_.asset_url;
        name = snap_.asset_name;
        expected_size = snap_.total_bytes;
        snap_.state = UpdateState::Downloading;
        snap_.downloaded_bytes = 0;
        snap_.downloaded_file_path.clear();
        snap_.error_message.clear();
        snap_.status_message = name + " をダウンロード中...";
    }

    JoinWorker();
    cancel_requested_.store(false);
    worker_ = std::thread(&UpdateManager::WorkerDownload, this, std::move(url), std::move(name), expected_size);
}

void UpdateManager::CancelDownload() {
    cancel_requested_.store(true);
}

void UpdateManager::DismissBanner() {
    std::lock_guard<std::mutex> lock(mtx_);
    snap_.banner_dismissed = true;
}

void UpdateManager::WorkerDownload(std::string url, std::string asset_name, uint64_t expected_size) {
    std::wstring host, path;
    INTERNET_PORT port = INTERNET_DEFAULT_HTTPS_PORT;
    if (!CrackHttpsUrl(url, host, port, path)) {
        std::lock_guard<std::mutex> lock(mtx_);
        snap_.state = UpdateState::Error;
        snap_.error_message = "ダウンロード URL が不正です";
        return;
    }

    std::wstring ua = L"KomaView/" + Utf8ToWide(KOMA_APP_VERSION);
    WinHttpHandle session(WinHttpOpen(ua.c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                      WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    if (!session) {
        std::lock_guard<std::mutex> lock(mtx_);
        snap_.state = UpdateState::Error;
        snap_.error_message = "WinHTTP セッションの初期化に失敗しました";
        return;
    }
    WinHttpSetTimeouts(session.h, 10000, 15000, 15000, 60000);

    WinHttpHandle connect(WinHttpConnect(session.h, host.c_str(), port, 0));
    if (!connect) {
        std::lock_guard<std::mutex> lock(mtx_);
        snap_.state = UpdateState::Error;
        snap_.error_message = "ダウンロードサーバーへ接続できませんでした";
        return;
    }

    WinHttpHandle request(WinHttpOpenRequest(connect.h, L"GET", path.c_str(), nullptr,
                                             WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                             WINHTTP_FLAG_SECURE));
    if (!request) {
        std::lock_guard<std::mutex> lock(mtx_);
        snap_.state = UpdateState::Error;
        snap_.error_message = "ダウンロードリクエスト作成に失敗しました";
        return;
    }

    DWORD redirect_policy = WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
    WinHttpSetOption(request.h, WINHTTP_OPTION_REDIRECT_POLICY, &redirect_policy, sizeof(redirect_policy));

    if (!WinHttpSendRequest(request.h, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                            WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(request.h, nullptr)) {
        std::lock_guard<std::mutex> lock(mtx_);
        snap_.state = UpdateState::Error;
        snap_.error_message = "ダウンロードの開始に失敗しました";
        return;
    }

    DWORD status_code = 0;
    DWORD status_size = sizeof(status_code);
    WinHttpQueryHeaders(request.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                        WINHTTP_HEADER_NAME_BY_INDEX, &status_code, &status_size, WINHTTP_NO_HEADER_INDEX);
    if (status_code < 200 || status_code >= 300) {
        std::lock_guard<std::mutex> lock(mtx_);
        snap_.state = UpdateState::Error;
        snap_.error_message = "ダウンロード失敗 (HTTP " + std::to_string(status_code) + ")";
        return;
    }

    // Query Content-Length if available
    wchar_t cl_buf[64]{};
    DWORD cl_size = sizeof(cl_buf);
    uint64_t total = expected_size;
    if (WinHttpQueryHeaders(request.h, WINHTTP_QUERY_CONTENT_LENGTH,
                            WINHTTP_HEADER_NAME_BY_INDEX, cl_buf, &cl_size, WINHTTP_NO_HEADER_INDEX)) {
        try {
            uint64_t parsed = std::stoull(cl_buf);
            if (parsed > 0) total = parsed;
        } catch (...) {}
    }

    {
        std::lock_guard<std::mutex> lock(mtx_);
        snap_.total_bytes = total;
    }

    std::filesystem::path temp_dir = GetUpdateTempDirectory();
    std::filesystem::path final_path = temp_dir / Utf8ToWide(asset_name);
    std::filesystem::path part_path = temp_dir / (Utf8ToWide(asset_name) + L".part");

    std::ofstream ofs(part_path, std::ios::binary | std::ios::trunc);
    if (!ofs) {
        std::lock_guard<std::mutex> lock(mtx_);
        snap_.state = UpdateState::Error;
        snap_.error_message = "一時ファイルの作成に失敗しました";
        return;
    }

    std::vector<char> buf(64 * 1024);
    uint64_t received = 0;
    bool failed = false;

    for (;;) {
        if (cancel_requested_.load() || shutting_down_.load()) {
            ofs.close();
            std::error_code ec;
            std::filesystem::remove(part_path, ec);
            if (!shutting_down_.load()) {
                std::lock_guard<std::mutex> lock(mtx_);
                snap_.state = UpdateState::UpdateAvailable;
                snap_.downloaded_bytes = 0;
                snap_.status_message = "ダウンロードをキャンセルしました";
            }
            return;
        }

        DWORD avail = 0;
        if (!WinHttpQueryDataAvailable(request.h, &avail)) {
            failed = true;
            break;
        }
        if (avail == 0) break;

        DWORD to_read = (std::min)(avail, static_cast<DWORD>(buf.size()));
        DWORD read = 0;
        if (!WinHttpReadData(request.h, buf.data(), to_read, &read)) {
            failed = true;
            break;
        }
        if (read == 0) break;

        ofs.write(buf.data(), static_cast<std::streamsize>(read));
        if (!ofs.good()) {
            failed = true;
            break;
        }

        received += read;
        {
            std::lock_guard<std::mutex> lock(mtx_);
            snap_.downloaded_bytes = received;
        }
    }

    ofs.close();
    if (failed || received == 0) {
        std::error_code ec;
        std::filesystem::remove(part_path, ec);
        std::lock_guard<std::mutex> lock(mtx_);
        snap_.state = UpdateState::Error;
        snap_.error_message = "ダウンロード中に通信が中断されました";
        return;
    }

    std::error_code ec;
    std::filesystem::remove(final_path, ec);
    std::filesystem::rename(part_path, final_path, ec);
    if (ec) {
        std::lock_guard<std::mutex> lock(mtx_);
        snap_.state = UpdateState::Error;
        snap_.error_message = "ダウンロードファイルの配置に失敗しました";
        return;
    }

    KOMA_LOG_INFO("UPDATER", "Downloaded update asset: %s (%llu bytes)",
                  WideToUtf8(final_path.wstring()).c_str(), received);

    std::lock_guard<std::mutex> lock(mtx_);
    snap_.state = UpdateState::ReadyToInstall;
    snap_.downloaded_bytes = received;
    if (snap_.total_bytes == 0) snap_.total_bytes = received;
    snap_.downloaded_file_path = final_path.wstring();
    snap_.status_message = "ダウンロード完了！再起動してアップデートを適用できます";
}

bool UpdateManager::LaunchUpdateAndRequestExit(HWND hwnd, std::string& out_error) {
    std::wstring file_path;
    bool is_inno_installed = false;
    {
        std::lock_guard<std::mutex> lock(mtx_);
        file_path = snap_.downloaded_file_path;
        is_inno_installed = snap_.is_installed_via_inno;
    }

    std::error_code ec;
    if (file_path.empty() || !std::filesystem::exists(file_path, ec)) {
        out_error = "ダウンロード済みファイルが見つかりません";
        return false;
    }

    std::wstring ext = std::filesystem::path(file_path).extension().wstring();
    std::transform(ext.begin(), ext.end(), ext.begin(), ::towlower);

    std::wstring exe_dir = GetCurrentExeDirectory();

    if (ext == L".exe") {
        // Leverage Inno Setup native silent update flags:
        // /SILENT shows compact progress bar, /CLOSEAPPLICATIONS waits for KomaView.exe/KomaWorker.exe,
        // and komaview.iss [Run] skipifnotsilent automatically relaunches KomaView.exe after install.
        std::wstring args = L"/SILENT /SUPPRESSMSGBOXES /NORESTART /CLOSEAPPLICATIONS";
        if (!is_inno_installed && !exe_dir.empty()) {
            // Portable user upgrading via Inno Setup: target current folder cleanly
            args += L" /DIR=\"" + exe_dir + L"\"";
        }

        KOMA_LOG_INFO("UPDATER", "Launching Inno Setup updater: %s %s",
                      WideToUtf8(file_path).c_str(), WideToUtf8(args).c_str());

        HINSTANCE res = ShellExecuteW(hwnd, L"open", file_path.c_str(), args.c_str(), nullptr, SW_SHOWNORMAL);
        if (reinterpret_cast<intptr_t>(res) <= 32) {
            out_error = "インストーラの起動に失敗しました";
            return false;
        }
        if (hwnd) PostMessageW(hwnd, WM_CLOSE, 0, 0);
        return true;
    }

    if (ext == L".zip") {
        // Fallback for portable ZIP when Setup.exe is unavailable
        std::filesystem::path script_path = std::filesystem::path(GetUpdateTempDirectory()) / L"apply_portable_update.ps1";
        DWORD pid = GetCurrentProcessId();
        std::ofstream ps(script_path, std::ios::binary | std::ios::trunc);
        if (!ps) {
            out_error = "更新スクリプトの作成に失敗しました";
            return false;
        }
        ps << "$ErrorActionPreference = 'Stop'\n"
           << "try { Wait-Process -Id " << pid << " -Timeout 30 -ErrorAction SilentlyContinue } catch {}\n"
           << "Start-Sleep -Milliseconds 500\n"
           << "$extractDir = Join-Path $env:TEMP 'KomaView-Update\\extracted'\n"
           << "if (Test-Path $extractDir) { Remove-Item -Recurse -Force $extractDir }\n"
           << "Expand-Archive -Path '" << WideToUtf8(file_path) << "' -DestinationPath $extractDir -Force\n"
           << "Copy-Item -Path (Join-Path $extractDir '*') -Destination '" << WideToUtf8(exe_dir) << "' -Recurse -Force\n"
           << "Start-Process -FilePath (Join-Path '" << WideToUtf8(exe_dir) << "' 'KomaView.exe')\n";
        ps.close();

        std::wstring ps_args = L"-NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden -File \"" + script_path.wstring() + L"\"";
        HINSTANCE res = ShellExecuteW(hwnd, L"open", L"powershell.exe", ps_args.c_str(), nullptr, SW_HIDE);
        if (reinterpret_cast<intptr_t>(res) <= 32) {
            out_error = "更新スクリプトの起動に失敗しました";
            return false;
        }
        if (hwnd) PostMessageW(hwnd, WM_CLOSE, 0, 0);
        return true;
    }

    out_error = "未対応の更新ファイル形式です";
    return false;
}

UpdateSnapshot UpdateManager::GetSnapshot() const {
    std::lock_guard<std::mutex> lock(mtx_);
    return snap_;
}

} // namespace koma
