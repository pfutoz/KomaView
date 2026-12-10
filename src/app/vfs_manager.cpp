#include "app/vfs_manager.h"
#include "common/ipc_protocol.h"
#include "common/logger.h"
#include "common/natural_sort.h"

#include <cstring>
#include <filesystem>
#include <nlohmann/json.hpp>

using json = nlohmann::json;

namespace koma {

VfsManager::~VfsManager() {
    StopWorker();
}

bool VfsManager::StartWorker() {
    std::lock_guard<std::mutex> lock(ipc_mutex_);
    return EnsureWorkerLocked();
}

void VfsManager::StopWorker() {
    std::lock_guard<std::mutex> lock(ipc_mutex_);
    if (pipe_ != INVALID_HANDLE_VALUE) {
        std::string dummy;
        json req = {{"cmd", "SHUTDOWN"}};
        ipc::WriteMessage(pipe_, req.dump());
        ipc::ReadMessage(pipe_, dummy);
        DisconnectNamedPipe(pipe_);
        CloseHandle(pipe_);
        pipe_ = INVALID_HANDLE_VALUE;
    }
    if (worker_proc_) {
        if (WaitForSingleObject(worker_proc_, 1500) == WAIT_TIMEOUT) {
            TerminateProcess(worker_proc_, 1);
        }
        CloseHandle(worker_proc_);
        worker_proc_ = nullptr;
    }
}

bool VfsManager::IsWorkerAlive() const {
    if (!worker_proc_) return false;
    DWORD code = 0;
    return GetExitCodeProcess(worker_proc_, &code) && code == STILL_ACTIVE;
}

void VfsManager::SetLoggingEnabled(bool enabled) {
    logging_enabled_.store(enabled, std::memory_order_release);
    std::lock_guard<std::mutex> lock(ipc_mutex_);
    if (pipe_ != INVALID_HANDLE_VALUE && IsWorkerAlive()) {
        json req = {{"cmd", "SET_LOGGING"}, {"enabled", enabled}};
        std::string resp;
        SendCommandLocked(req.dump(), resp);
    }
}

bool VfsManager::EnsureWorkerLocked() {
    if (pipe_ != INVALID_HANDLE_VALUE && IsWorkerAlive()) {
        return true;
    }

    // Clean up dead handles
    if (pipe_ != INVALID_HANDLE_VALUE) {
        CloseHandle(pipe_);
        pipe_ = INVALID_HANDLE_VALUE;
    }
    if (worker_proc_) {
        CloseHandle(worker_proc_);
        worker_proc_ = nullptr;
        restart_count_.fetch_add(1);
        KOMA_LOG_WARN("VFS", "KomaWorker exited unexpectedly. Restarting worker (restart #%d)...", restart_count_.load());
    }

    uint64_t seq = pipe_seq_.fetch_add(1);
    std::wstring pipe_name = L"\\\\.\\pipe\\KomaViewWorker_" + std::to_wstring(GetCurrentProcessId()) + L"_" + std::to_wstring(seq);

    pipe_ = CreateNamedPipeW(
        pipe_name.c_str(),
        PIPE_ACCESS_DUPLEX,
        PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT,
        1, 1024 * 1024, 1024 * 1024, 0, nullptr);
    if (pipe_ == INVALID_HANDLE_VALUE) {
        KOMA_LOG_ERROR("VFS", "CreateNamedPipeW failed (err=%lu)", GetLastError());
        return false;
    }

    wchar_t exe_path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, exe_path, MAX_PATH);
    std::wstring worker_exe = (std::filesystem::path(exe_path).parent_path() / L"KomaWorker.exe").wstring();
    std::wstring cmd_line = L"\"" + worker_exe + L"\" --pipe \"" + pipe_name + L"\"";
    if (logging_enabled_.load(std::memory_order_acquire)) {
        cmd_line += L" --log";
    }

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};

    if (!CreateProcessW(nullptr, cmd_line.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        KOMA_LOG_ERROR("VFS", "CreateProcessW(%s) failed (err=%lu)", WideToUtf8(worker_exe).c_str(), GetLastError());
        CloseHandle(pipe_);
        pipe_ = INVALID_HANDLE_VALUE;
        return false;
    }
    CloseHandle(pi.hThread);
    worker_proc_ = pi.hProcess;

    if (!ConnectNamedPipe(pipe_, nullptr) && GetLastError() != ERROR_PIPE_CONNECTED) {
        KOMA_LOG_ERROR("VFS", "ConnectNamedPipe failed (err=%lu)", GetLastError());
        CloseHandle(pipe_);
        pipe_ = INVALID_HANDLE_VALUE;
        TerminateProcess(worker_proc_, 1);
        CloseHandle(worker_proc_);
        worker_proc_ = nullptr;
        return false;
    }

    KOMA_LOG_INFO("VFS", "KomaWorker spawned and connected (PID=%lu)", pi.dwProcessId);
    return true;
}

bool VfsManager::SendCommandLocked(const std::string& req_json, std::string& out_resp_json) {
    for (int attempt = 0; attempt < 2; ++attempt) {
        if (!EnsureWorkerLocked()) return false;
        if (ipc::WriteMessage(pipe_, req_json) && ipc::ReadMessage(pipe_, out_resp_json)) {
            return true;
        }
        KOMA_LOG_WARN("VFS", "IPC failure on attempt %d, recycling worker...", attempt + 1);
        if (pipe_ != INVALID_HANDLE_VALUE) {
            CloseHandle(pipe_);
            pipe_ = INVALID_HANDLE_VALUE;
        }
    }
    return false;
}

bool VfsManager::OpenPath(const std::wstring& path, std::string& out_error) {
    out_error.clear();
    KOMA_LOG_INFO("VFS", "Opening path: %s", WideToUtf8(path).c_str());

    json req = {
        {"cmd", "INDEX"},
        {"path", WideToUtf8(path)}
    };

    std::string resp_str;
    {
        std::lock_guard<std::mutex> lock(ipc_mutex_);
        if (!SendCommandLocked(req.dump(), resp_str)) {
            out_error = "Failed to communicate with KomaWorker";
            KOMA_LOG_ERROR("VFS", "%s", out_error.c_str());
            return false;
        }
    }

    try {
        auto resp = json::parse(resp_str);
        if (!resp.value("ok", false)) {
            out_error = resp.value("error", "Unknown index error");
            KOMA_LOG_ERROR("VFS", "Index error: %s", out_error.c_str());
            return false;
        }

        std::vector<PageEntry> new_pages;
        if (resp.contains("pages") && resp["pages"].is_array()) {
            new_pages.reserve(resp["pages"].size());
            for (const auto& item : resp["pages"]) {
                PageEntry pe;
                pe.index = item.value("index", 0);
                pe.virtual_path = Utf8ToWide(item.value("vpath", ""));
                pe.display_name = Utf8ToWide(item.value("name", ""));
                pe.container_path = Utf8ToWide(item.value("container", ""));
                pe.file_size = item.value("size", 0ull);
                pe.depth = item.value("depth", 0);
                new_pages.push_back(std::move(pe));
            }
        }

        {
            std::lock_guard<std::mutex> lock(data_mutex_);
            current_root_ = path;
            pages_ = std::move(new_pages);
            BuildSidebarTree();
        }
        KOMA_LOG_INFO("VFS", "Indexed %zu pages successfully", pages_.size());
        return true;
    } catch (const std::exception& e) {
        out_error = std::string("JSON parse error: ") + e.what();
        KOMA_LOG_ERROR("VFS", "%s", out_error.c_str());
        return false;
    }
}

DecodedImage VfsManager::DecodePage(int page_index, uint32_t max_dim) {
    DecodedImage result;
    std::wstring vpath;
    {
        std::lock_guard<std::mutex> lock(data_mutex_);
        if (page_index < 0 || page_index >= static_cast<int>(pages_.size())) {
            result.error = "Page index out of range";
            return result;
        }
        vpath = pages_[page_index].virtual_path;
    }

    json req = {
        {"cmd", "DECODE"},
        {"vpath", WideToUtf8(vpath)},
        {"max_dim", max_dim}
    };

    std::string resp_str;
    {
        std::lock_guard<std::mutex> lock(ipc_mutex_);
        if (!SendCommandLocked(req.dump(), resp_str)) {
            result.error = "Worker IPC failed while decoding page";
            KOMA_LOG_ERROR("VFS", "DecodePage(%d) failed: %s", page_index, result.error.c_str());
            return result;
        }
        try {
            auto resp = json::parse(resp_str);
            if (!resp.value("ok", false)) {
                result.error = resp.value("error", "Decode error");
                KOMA_LOG_WARN("VFS", "DecodePage(%d) worker error: %s", page_index, result.error.c_str());
                return result;
            }
            uint32_t w = resp.value("width", 0u);
            uint32_t h = resp.value("height", 0u);
            std::wstring shm_name = Utf8ToWide(resp.value("shm_name", ""));
            size_t shm_size = resp.value("shm_size", 0ull);

            ipc::SharedMemoryBuffer shm;
            if (!shm.Open(shm_name, shm_size)) {
                result.error = "Failed to map shared memory from worker";
                return result;
            }
            result.width = w;
            result.height = h;
            result.rgba.resize(shm_size);
            std::memcpy(result.rgba.data(), shm.Data(), shm_size);
        } catch (const std::exception& e) {
            result.error = std::string("Decode response parse error: ") + e.what();
        }
    }
    return result;
}

void VfsManager::BuildSidebarTree() {
    root_tree_ = TreeNode{};
    root_tree_.name = std::filesystem::path(current_root_).filename().wstring();
    if (root_tree_.name.empty()) root_tree_.name = current_root_;
    root_tree_.full_path = current_root_;
    root_tree_.is_container = true;
    root_tree_.first_page_index = pages_.empty() ? -1 : 0;
    root_tree_.page_count = static_cast<int>(pages_.size());

    // Build relative container hierarchy from root_path
    std::wstring prefix = current_root_;
    std::error_code ec;
    if (std::filesystem::is_regular_file(current_root_, ec) && IsImageExtension(GetExtensionLower(current_root_))) {
        prefix = std::filesystem::path(current_root_).parent_path().wstring();
    }

    for (const auto& page : pages_) {
        std::wstring rel = page.virtual_path;
        if (rel.size() > prefix.size() && rel.compare(0, prefix.size(), prefix) == 0) {
            rel = rel.substr(prefix.size());
            while (!rel.empty() && (rel.front() == L'\\' || rel.front() == L'/' || rel.front() == L'|')) {
                rel.erase(rel.begin());
            }
        }

        auto segments = SplitVirtualPath(rel);
        if (segments.empty()) continue;

        TreeNode* cur = &root_tree_;
        // Insert intermediate containers (folders / nested archives)
        for (size_t i = 0; i + 1 < segments.size(); ++i) {
            const auto& seg = segments[i];
            TreeNode* found = nullptr;
            for (auto& child : cur->children) {
                if (child.is_container && child.name == seg) {
                    found = &child;
                    break;
                }
            }
            if (!found) {
                TreeNode node;
                node.name = seg;
                node.is_container = true;
                node.first_page_index = page.index;
                node.page_count = 0;
                cur->children.push_back(std::move(node));
                found = &cur->children.back();
            }
            found->page_count++;
            cur = found;
        }

        // Leaf page node
        TreeNode leaf;
        leaf.name = segments.back();
        leaf.full_path = page.virtual_path;
        leaf.is_container = false;
        leaf.first_page_index = page.index;
        leaf.page_count = 1;
        cur->children.push_back(std::move(leaf));
    }
}

} // namespace koma
