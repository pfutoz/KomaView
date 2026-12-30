#include "app/app_controller.h"
#include "common/logger.h"
#include "common/natural_sort.h"

#include <algorithm>
#include <commdlg.h>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <shlobj.h>

using json = nlohmann::json;

namespace koma {

AppController::AppController()
    : prefetch_(&vfs_, 2048ull * 1024 * 1024),
      upscaler_(2048ull * 1024 * 1024),
      orig_vram_cache_(
          1024ull * 1024 * 1024,
          [](const std::shared_ptr<GpuTexture>& t) { return t ? t->vram_bytes : 0; },
          [this](const int&, std::shared_ptr<GpuTexture>&& t) {
              if (tex_mgr_) tex_mgr_->ReleaseTexture(std::move(t));
          }),
      up_vram_cache_(
          2048ull * 1024 * 1024,
          [](const std::shared_ptr<GpuTexture>& t) { return t ? t->vram_bytes : 0; },
          [this](const int&, std::shared_ptr<GpuTexture>&& t) {
              if (tex_mgr_) tex_mgr_->ReleaseTexture(std::move(t));
          }),
      thumb_vram_cache_(
          128ull * 1024 * 1024,
          [](const std::shared_ptr<GpuTexture>& t) { return t ? t->vram_bytes : 0; },
          [this](const int&, std::shared_ptr<GpuTexture>&& t) {
              if (tex_mgr_) tex_mgr_->ReleaseTexture(std::move(t));
          }) {}

AppController::~AppController() {
    Shutdown();
}

bool AppController::Initialize(Dx12Context* dx12) {
    dx12_ = dx12;
    tex_mgr_ = std::make_unique<TextureManager>(dx12_);
    renderer_ = std::make_unique<MangaRenderer>(dx12_);
    if (!renderer_->Initialize()) {
        KOMA_LOG_ERROR("APP", "MangaRenderer::Initialize failed");
        return false;
    }

    if (!vfs_.StartWorker()) {
        KOMA_LOG_ERROR("APP", "Failed to start KomaWorker");
        SetToast("ワーカープロセスの起動に失敗しました");
    }

    RefreshModels();

    // Auto-detect GPU profile before loading saved settings (so first launch is optimal)
    GpuProfile detected = Dx12Context::DetectProfile(dx12_->ActiveAdapter());
    settings_.upscale_gpu_index = static_cast<int>(dx12_->ActiveAdapter().adapter_index);
    ApplyProfilePreset(detected);

    LoadSettings();
    history_.Load();
    ApplyLoggingSetting();
    ApplyUpscalerSettings();

    prefetch_.Start();
    upscaler_.Start();

    updater_.Initialize();
    if (settings_.auto_check_updates) {
        updater_.CheckForUpdatesAsync(false);
    }

    KOMA_LOG_INFO("APP", "AppController initialized (profile=%d, models=%zu)",
                  static_cast<int>(detected), models_.size());
    return true;
}

void AppController::Shutdown() {
    updater_.Shutdown();
    SaveSettings();
    upscaler_.Stop();
    prefetch_.Stop();
    orig_vram_cache_.Clear();
    up_vram_cache_.Clear();
    thumb_vram_cache_.Clear();
    vfs_.StopWorker();
    renderer_.reset();
    tex_mgr_.reset();
}

void AppController::RefreshModels() {
    models_ = DmlUpscaler::DiscoverModels();
    KOMA_LOG_INFO("APP", "Discovered %zu ONNX upscaler models", models_.size());
}

void AppController::ApplyProfilePreset(GpuProfile profile) {
    if (profile == GpuProfile::HighEnd) {
        // RTX 5070 (12GB) & discrete GPUs: maximize quality & zero-latency prefetch
        settings_.upscale_tile_size = 512;
        settings_.upscale_tile_pad = 16;
        settings_.upscale_prefetch_pages = 5;
        settings_.cpu_cache_mb = 4096;
        settings_.vram_cache_mb = 4096;
        prefetch_.SetPrefetchWindow(12, 4);
        // Prefer high-quality 6B anime/manga model if present
        for (const auto& m : models_) {
            if (m.filename.find(L"6B") != std::wstring::npos || m.filename.find(L"x4plus") != std::wstring::npos) {
                settings_.upscale_model_path = m.path;
                break;
            }
        }
    } else if (profile == GpuProfile::Balanced) {
        settings_.upscale_tile_size = 384;
        settings_.upscale_tile_pad = 16;
        settings_.upscale_prefetch_pages = 2;
        settings_.cpu_cache_mb = 2048;
        settings_.vram_cache_mb = 1536;
        prefetch_.SetPrefetchWindow(8, 3);
    } else {
        // Laptop / iGPU preset: low VRAM footprint & fast lightweight model
        settings_.upscale_tile_size = 256;
        settings_.upscale_tile_pad = 12;
        settings_.upscale_prefetch_pages = 1;
        settings_.cpu_cache_mb = 1024;
        settings_.vram_cache_mb = 512;
        prefetch_.SetPrefetchWindow(5, 2);
        for (const auto& m : models_) {
            if (m.filename.find(L"AnimeVideo") != std::wstring::npos || m.filename.find(L"v3") != std::wstring::npos) {
                settings_.upscale_model_path = m.path;
                break;
            }
        }
    }

    if (settings_.upscale_model_path.empty() && !models_.empty()) {
        settings_.upscale_model_path = models_.front().path;
    }

    prefetch_.SetBudgetBytes(settings_.cpu_cache_mb * 1024ull * 1024ull);
    orig_vram_cache_.SetMaxBytes((settings_.vram_cache_mb / 2) * 1024ull * 1024ull);
    up_vram_cache_.SetMaxBytes((settings_.vram_cache_mb) * 1024ull * 1024ull);
    ApplyUpscalerSettings();
}

void AppController::ApplyUpscalerSettings() {
    if (settings_.upscale_model_path.empty() && !models_.empty()) {
        settings_.upscale_model_path = models_.front().path;
    }
    upscaler_.Configure(
        settings_.upscale_enabled,
        settings_.upscale_model_path,
        static_cast<uint32_t>((std::max)(0, settings_.upscale_gpu_index)),
        settings_.upscale_tile_size,
        settings_.upscale_tile_pad,
        settings_.cpu_cache_mb * 1024ull * 1024ull);
    up_vram_cache_.Clear();
}

bool AppController::OpenPath(const std::wstring& path, int initial_page) {
    // Flush current container's reading position before switching
    if (!active_history_key_.empty() && vfs_.PageCount() > 0) {
        history_.UpdatePage(active_history_key_, current_page_, vfs_.PageCount());
    }
    // Pull any newer positions saved by other KomaView windows before resolving resume page
    history_.ReloadMerge();

    std::string err;
    if (!vfs_.OpenPath(path, err)) {
        SetToast("読み込み失敗: " + err);
        return false;
    }

    prefetch_.Reset();
    upscaler_.Reset();
    orig_vram_cache_.Clear();
    up_vram_cache_.Clear();
    thumb_vram_cache_.Clear();

    int total = vfs_.PageCount();
    if (total == 0) {
        current_page_ = 0;
        secondary_page_ = -1;
        SetToast("画像が見つかりませんでした");
        return false;
    }

    std::error_code ec;
    const bool is_dir = std::filesystem::is_directory(path, ec);
    const bool is_single_img = !is_dir && std::filesystem::is_regular_file(path, ec) &&
                               IsImageExtension(GetExtensionLower(path));

    // History key is the parent folder when opening a loose image file, otherwise the opened path itself
    std::wstring history_key = is_single_img ? std::filesystem::path(path).parent_path().wstring() : path;
    bool history_is_folder = is_dir || is_single_img;

    int target_page = 0;
    bool resumed = false;
    if (initial_page >= 0) {
        target_page = std::clamp(initial_page, 0, total - 1);
    } else if (is_single_img) {
        const auto& pages = vfs_.Pages();
        for (int i = 0; i < total; ++i) {
            if (_wcsicmp(pages[i].virtual_path.c_str(), path.c_str()) == 0) {
                target_page = i;
                break;
            }
        }
    } else if (settings_.remember_page_per_file) {
        if (auto saved = history_.GetSavedPage(history_key)) {
            target_page = std::clamp(*saved, 0, total - 1);
            resumed = (target_page > 0);
        }
    }

    active_history_key_ = history_key;
    settings_.last_path = path;
    last_direction_ = 1;
    history_.RecordOpen(history_key, history_is_folder, total, target_page);
    history_.Save();

    JumpToPage(target_page);
    if (resumed) {
        char buf[128]{};
        snprintf(buf, sizeof(buf), "前回の続きから再開 (%d / %d)", target_page + 1, total);
        SetToast(buf, 2.2f);
    } else {
        SetToast("");
    }
    return true;
}

void AppController::ApplyLoggingSetting() {
    Logger::SetEnabled(settings_.enable_logging);
    vfs_.SetLoggingEnabled(settings_.enable_logging);
}

void AppController::OpenFileDialog(HWND hwnd) {
    wchar_t file_buf[4096]{};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = hwnd;
    ofn.lpstrFilter = L"アーカイブ / PDF / 画像\0*.zip;*.cbz;*.rar;*.cbr;*.7z;*.cb7;*.tar;*.pdf;*.jpg;*.jpeg;*.png;*.webp;*.bmp;*.avif\0すべてのファイル\0*.*\0";
    ofn.lpstrFile = file_buf;
    ofn.nMaxFile = static_cast<DWORD>(std::size(file_buf));
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
    if (GetOpenFileNameW(&ofn)) {
        OpenPath(file_buf);
    }
}

void AppController::OpenFolderDialog(HWND hwnd) {
    BROWSEINFOW bi{};
    bi.hwndOwner = hwnd;
    bi.lpszTitle = L"漫画フォルダを選択";
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    PIDLIST_ABSOLUTE pidl = SHBrowseForFolderW(&bi);
    if (pidl) {
        wchar_t path_buf[MAX_PATH]{};
        if (SHGetPathFromIDListW(pidl, path_buf)) {
            OpenPath(path_buf);
        }
        CoTaskMemFree(pidl);
    }
}

void AppController::ComputeSpreadPair() {
    int total = vfs_.PageCount();
    secondary_page_ = -1;
    if (!settings_.spread_mode || total <= 1) return;

    // Cover page alone
    if (settings_.cover_single && !settings_.spread_shift && current_page_ == 0) {
        return;
    }

    // Auto-single for wide landscape pages (already a double-page scan)
    if (settings_.auto_single_landscape) {
        if (auto p1 = prefetch_.GetPage(current_page_); p1 && p1->Valid()) {
            if (static_cast<float>(p1->width) > static_cast<float>(p1->height) * 1.15f) {
                return;
            }
        }
    }

    int next = current_page_ + 1;
    if (next < total) {
        if (settings_.auto_single_landscape) {
            if (auto p2 = prefetch_.GetPage(next); p2 && p2->Valid()) {
                if (static_cast<float>(p2->width) > static_cast<float>(p2->height) * 1.15f) {
                    return;
                }
            }
        }
        secondary_page_ = next;
    }
}

void AppController::NextPage() {
    int total = vfs_.PageCount();
    if (total <= 0) return;
    ComputeSpreadPair();
    int step = (secondary_page_ >= 0) ? 2 : 1;
    last_direction_ = 1;
    if (current_page_ + step >= total) {
        if (settings_.auto_next_folder && OpenAdjacentContainer(+1, true)) {
            return;
        }
        JumpToPage(total - 1);
        return;
    }
    JumpToPage(current_page_ + step);
}

void AppController::PrevPage() {
    int total = vfs_.PageCount();
    if (total <= 0) return;
    int step = settings_.spread_mode ? 2 : 1;
    if (settings_.cover_single && !settings_.spread_shift && current_page_ == 1) {
        step = 1;
    }
    last_direction_ = -1;
    if (current_page_ == 0) {
        if (settings_.auto_next_folder && OpenAdjacentContainer(-1, true)) {
            return;
        }
        return;
    }
    JumpToPage((std::max)(0, current_page_ - step));
}

bool AppController::OpenAdjacentContainer(int delta, bool from_page_turn) {
    if (delta == 0 || vfs_.CurrentRootPath().empty()) return false;

    // Flush current container's reading position before switching
    if (!active_history_key_.empty() && vfs_.PageCount() > 0) {
        history_.UpdatePage(active_history_key_, current_page_, vfs_.PageCount());
    }
    history_.ReloadMerge();

    std::error_code ec;
    std::filesystem::path cur_path(vfs_.CurrentRootPath());
    // If the user opened a single image, treat its parent folder as the current container
    if (std::filesystem::is_regular_file(cur_path, ec) && IsImageExtension(GetExtensionLower(cur_path.wstring()))) {
        cur_path = cur_path.parent_path();
    }
    std::filesystem::path parent_dir = cur_path.parent_path();
    if (parent_dir.empty() || parent_dir == cur_path || !std::filesystem::exists(parent_dir, ec)) {
        return false;
    }

    // Collect sibling folders, archives, and PDFs in Explorer natural order
    std::vector<std::filesystem::path> siblings;
    for (const auto& entry : std::filesystem::directory_iterator(
             parent_dir, std::filesystem::directory_options::skip_permission_denied, ec)) {
        if (entry.is_directory(ec)) {
            siblings.push_back(entry.path());
        } else if (entry.is_regular_file(ec)) {
            auto ext = GetExtensionLower(entry.path().wstring());
            if (IsArchiveExtension(ext) || IsPdfExtension(ext)) {
                siblings.push_back(entry.path());
            }
        }
    }
    if (siblings.size() <= 1) return false;

    std::sort(siblings.begin(), siblings.end(), [](const std::filesystem::path& a, const std::filesystem::path& b) {
        return LessNatural(a.filename().wstring(), b.filename().wstring());
    });

    int cur_idx = -1;
    std::wstring cur_name = cur_path.filename().wstring();
    for (size_t i = 0; i < siblings.size(); ++i) {
        if (_wcsicmp(siblings[i].filename().wstring().c_str(), cur_name.c_str()) == 0) {
            cur_idx = static_cast<int>(i);
            break;
        }
    }
    if (cur_idx < 0) return false;

    std::wstring saved_root = vfs_.CurrentRootPath();
    int step = (delta > 0) ? 1 : -1;
    for (int idx = cur_idx + step; idx >= 0 && idx < static_cast<int>(siblings.size()); idx += step) {
        std::wstring next_path = siblings[idx].wstring();
        // Open and verify it contains at least 1 readable page; skip empty folders automatically
        std::string err;
        if (vfs_.OpenPath(next_path, err) && vfs_.PageCount() > 0) {
            prefetch_.Reset();
            upscaler_.Reset();
            orig_vram_cache_.Clear();
            up_vram_cache_.Clear();
            thumb_vram_cache_.Clear();

            settings_.last_path = next_path;
            active_history_key_ = next_path;
            bool next_is_dir = std::filesystem::is_directory(siblings[idx], ec);
            int start_page = (step < 0 && from_page_turn) ? (vfs_.PageCount() - 1) : 0;
            bool resumed = false;
            // Resume saved position on forward move or explicit '[' container switch;
            // only open at the last page when continuously paging backward past page 1.
            if (!(step < 0 && from_page_turn) && settings_.remember_page_per_file) {
                if (auto saved = history_.GetSavedPage(next_path)) {
                    start_page = std::clamp(*saved, 0, vfs_.PageCount() - 1);
                    resumed = (start_page > 0);
                }
            }
            history_.RecordOpen(next_path, next_is_dir, vfs_.PageCount(), start_page);
            history_.Save();

            last_direction_ = step;
            JumpToPage(start_page);

            std::string label = (step > 0 ? "次のフォルダ/書庫へ移動: " : "前のフォルダ/書庫へ移動: ") +
                                WideToUtf8(siblings[idx].filename().wstring());
            if (resumed) {
                char buf[64]{};
                snprintf(buf, sizeof(buf), " (%d/%dから再開)", start_page + 1, vfs_.PageCount());
                label += buf;
            }
            SetToast(label, 2.4f);
            KOMA_LOG_INFO("APP", "Moved to adjacent container: %s", WideToUtf8(next_path).c_str());
            return true;
        }
    }

    // Restore original root if no valid sibling was found
    if (vfs_.CurrentRootPath() != saved_root) {
        std::string restore_err;
        vfs_.OpenPath(saved_root, restore_err);
    }
    SetToast(step > 0 ? "最後のフォルダ/書庫です" : "最初のフォルダ/書庫です", 1.8f);
    return false;
}

void AppController::JumpToPage(int page_index) {
    int total = vfs_.PageCount();
    if (total <= 0) return;
    current_page_ = std::clamp(page_index, 0, total - 1);
    settings_.last_page = current_page_;
    if (!active_history_key_.empty()) {
        history_.UpdatePage(active_history_key_, current_page_, total);
    }
    ResetZoom();
    ComputeSpreadPair();
    prefetch_.UpdateFocus(current_page_, last_direction_);
    upscaler_.SetActivePages(current_page_, secondary_page_);
}

void AppController::FlushHistoryIfDirty() {
    if (!active_history_key_.empty() && vfs_.PageCount() > 0) {
        history_.UpdatePage(active_history_key_, current_page_, vfs_.PageCount());
    }
    history_.SaveIfDirty();
}

void AppController::ToggleSpreadShift() {
    settings_.spread_shift = !settings_.spread_shift;
    ComputeSpreadPair();
    upscaler_.SetActivePages(current_page_, secondary_page_);
}

void AppController::ResetZoom() {
    view_.zoom = 1.0f;
    view_.pan_x = 0.0f;
    view_.pan_y = 0.0f;
}

void AppController::AdjustZoom(float factor) {
    view_.zoom = std::clamp(view_.zoom * factor, 0.2f, 12.0f);
}

void AppController::PanBy(float dx, float dy) {
    view_.pan_x += dx;
    view_.pan_y += dy;
}

std::shared_ptr<GpuTexture> AppController::GetOrUploadOrigTexture(int page_index) {
    if (auto tex = orig_vram_cache_.Get(page_index)) {
        return *tex;
    }
    auto img = prefetch_.GetPage(page_index);
    if (!img) {
        prefetch_.RequestPage(page_index, 0);
        return nullptr;
    }
    if (!img->Valid()) return nullptr;
    auto tex = tex_mgr_->CreateTextureRGBA8(img->rgba.data(), img->width, img->height);
    if (tex) {
        orig_vram_cache_.Put(page_index, tex);
    }
    return tex;
}

std::shared_ptr<GpuTexture> AppController::GetOrUploadUpscaledTexture(int page_index) {
    if (!settings_.upscale_enabled) return nullptr;
    if (auto tex = up_vram_cache_.Get(page_index)) {
        return *tex;
    }
    if (auto up_img = upscaler_.GetUpscaled(page_index); up_img && up_img->Valid()) {
        auto tex = tex_mgr_->CreateTextureRGBA8(up_img->rgba.data(), up_img->width, up_img->height);
        if (tex) {
            up_vram_cache_.Put(page_index, tex);
        }
        return tex;
    }
    return nullptr;
}

std::shared_ptr<GpuTexture> AppController::GetThumbnailTexture(int page_index) {
    if (auto tex = thumb_vram_cache_.Get(page_index)) {
        return *tex;
    }
    auto img = prefetch_.GetOrRequestThumbnail(page_index);
    if (!img || !img->Valid()) return nullptr;
    auto tex = tex_mgr_->CreateTextureRGBA8(img->rgba.data(), img->width, img->height);
    if (tex) {
        thumb_vram_cache_.Put(page_index, tex);
    }
    return tex;
}

void AppController::UpdateAndRenderPages(const ScreenRect& content_rect) {
    if (tex_mgr_) {
        tex_mgr_->ProcessDeferredReleases();
    }
    if (vfs_.PageCount() == 0) return;

    // Sync settings into view state
    view_.fit_mode = settings_.fit_mode;
    view_.spread_mode = settings_.spread_mode;
    view_.right_to_left = settings_.right_to_left;
    view_.color = settings_.color;

    ComputeSpreadPair();

    // Schedule AI upscaling for active pages + predictive prefetch pages
    if (settings_.upscale_enabled) {
        upscaler_.SetActivePages(current_page_, secondary_page_);
        auto submit_if_decoded = [&](int idx, int prio) {
            if (idx < 0 || idx >= vfs_.PageCount()) return;
            if (upscaler_.HasUpscaled(idx)) return;
            if (auto decoded = prefetch_.GetPage(idx); decoded && decoded->Valid()) {
                upscaler_.Enqueue(idx, decoded, prio);
            }
        };
        submit_if_decoded(current_page_, 0);
        if (secondary_page_ >= 0) submit_if_decoded(secondary_page_, 1);
        for (int i = 1; i <= settings_.upscale_prefetch_pages; ++i) {
            submit_if_decoded(current_page_ + last_direction_ * i, 10 + i);
        }
    }

    PageDrawItem primary;
    primary.original = GetOrUploadOrigTexture(current_page_);
    primary.upscaled = GetOrUploadUpscaledTexture(current_page_);

    PageDrawItem secondary;
    PageDrawItem* sec_ptr = nullptr;
    if (secondary_page_ >= 0) {
        secondary.original = GetOrUploadOrigTexture(secondary_page_);
        secondary.upscaled = GetOrUploadUpscaledTexture(secondary_page_);
        if (secondary.original && secondary.original->Valid()) {
            sec_ptr = &secondary;
        }
    }

    if (primary.original && primary.original->Valid()) {
        renderer_->RenderPages(primary, sec_ptr, view_, content_rect);
    }
}

void AppController::SetToast(const std::string& msg, float duration_sec) {
    toast_msg_ = msg;
    toast_timer_ = msg.empty() ? 0.0f : duration_sec;
}

bool AppController::LoadSavedLoggingFlag() {
    try {
        std::filesystem::path p(GetSettingsFilePath());
        if (!std::filesystem::exists(p)) return false;
        std::ifstream ifs(p);
        auto j = json::parse(ifs);
        return j.value("enable_logging", false);
    } catch (...) {
        return false;
    }
}

std::wstring AppController::GetSettingsFilePath() {
    PWSTR local_app = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local_app)) && local_app) {
        std::filesystem::path dir = std::filesystem::path(local_app) / L"KomaView";
        CoTaskMemFree(local_app);
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        return (dir / L"settings.json").wstring();
    }
    return L"settings.json";
}

std::wstring AppController::SettingsFilePath() const {
    return GetSettingsFilePath();
}

void AppController::CaptureWindowPlacement(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) return;
    WINDOWPLACEMENT wp{};
    wp.length = sizeof(WINDOWPLACEMENT);
    if (GetWindowPlacement(hwnd, &wp)) {
        settings_.has_window_pos = true;
        settings_.win_x = wp.rcNormalPosition.left;
        settings_.win_y = wp.rcNormalPosition.top;
        settings_.win_w = (std::max)(640, static_cast<int>(wp.rcNormalPosition.right - wp.rcNormalPosition.left));
        settings_.win_h = (std::max)(480, static_cast<int>(wp.rcNormalPosition.bottom - wp.rcNormalPosition.top));
        settings_.win_maximized = (wp.showCmd == SW_SHOWMAXIMIZED);
    }
}

bool AppController::LoadSavedWindowPlacement(int& x, int& y, int& w, int& h, bool& maximized) {
    try {
        std::filesystem::path p(GetSettingsFilePath());
        if (!std::filesystem::exists(p)) return false;
        std::ifstream ifs(p);
        auto j = json::parse(ifs);
        if (!j.value("has_window_pos", false)) return false;

        int sx = j.value("win_x", 100);
        int sy = j.value("win_y", 100);
        int sw = (std::max)(640, j.value("win_w", 1440));
        int sh = (std::max)(480, j.value("win_h", 900));
        maximized = j.value("win_maximized", false);

        // Clamp into nearest visible monitor work area (safe when external monitors are disconnected)
        RECT desired{sx, sy, sx + sw, sy + sh};
        HMONITOR mon = MonitorFromRect(&desired, MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi{};
        mi.cbSize = sizeof(mi);
        if (GetMonitorInfoW(mon, &mi)) {
            const RECT& wa = mi.rcWork;
            int mon_w = wa.right - wa.left;
            int mon_h = wa.bottom - wa.top;
            if (sw > mon_w) sw = mon_w;
            if (sh > mon_h) sh = mon_h;
            if (sx < wa.left) sx = wa.left;
            if (sy < wa.top) sy = wa.top;
            if (sx + sw > wa.right) sx = wa.right - sw;
            if (sy + sh > wa.bottom) sy = wa.bottom - sh;
        }
        x = sx;
        y = sy;
        w = sw;
        h = sh;
        return true;
    } catch (...) {
        return false;
    }
}

void AppController::SaveSettings() {
    try {
        json j;
        j["spread_mode"] = settings_.spread_mode;
        j["right_to_left"] = settings_.right_to_left;
        j["cover_single"] = settings_.cover_single;
        j["fit_mode"] = static_cast<int>(settings_.fit_mode);
        j["show_hud"] = settings_.show_hud;
        j["menu_always_visible"] = settings_.menu_always_visible;
        j["toolbar_pos"] = static_cast<int>(settings_.toolbar_pos);
        j["toolbar_auto_hide"] = settings_.toolbar_auto_hide;
        j["show_page_overlay"] = settings_.show_page_overlay;
        j["page_overlay_corner"] = static_cast<int>(settings_.page_overlay_corner);
        j["show_splash"] = settings_.show_splash;
        j["auto_next_folder"] = settings_.auto_next_folder;
        j["remember_page_per_file"] = settings_.remember_page_per_file;
        j["enable_logging"] = settings_.enable_logging;
        j["auto_check_updates"] = settings_.auto_check_updates;
        j["skipped_update_version"] = settings_.skipped_update_version;
        j["has_window_pos"] = settings_.has_window_pos;
        j["win_x"] = settings_.win_x;
        j["win_y"] = settings_.win_y;
        j["win_w"] = settings_.win_w;
        j["win_h"] = settings_.win_h;
        j["win_maximized"] = settings_.win_maximized;
        j["upscale_enabled"] = settings_.upscale_enabled;
        j["upscale_gpu_index"] = settings_.upscale_gpu_index;
        j["upscale_model_path"] = WideToUtf8(settings_.upscale_model_path);
        j["upscale_tile_size"] = settings_.upscale_tile_size;
        j["upscale_prefetch_pages"] = settings_.upscale_prefetch_pages;
        j["color"] = {
            {"black_point", settings_.color.black_point},
            {"white_point", settings_.color.white_point},
            {"gamma", settings_.color.gamma},
            {"deyellow", settings_.color.deyellow},
            {"grayscale", settings_.color.grayscale},
            {"sharpness", settings_.color.sharpness}
        };
        j["last_path"] = WideToUtf8(settings_.last_path);
        j["last_page"] = settings_.last_page;

        std::string dump = j.dump(2);
        std::filesystem::path target(SettingsFilePath());
        std::wstring tmp_path = target.wstring() + L".tmp." + std::to_wstring(GetCurrentProcessId());
        {
            std::ofstream ofs(std::filesystem::path(tmp_path), std::ios::binary | std::ios::trunc);
            if (ofs) {
                ofs.write(dump.data(), static_cast<std::streamsize>(dump.size()));
                ofs.flush();
            }
        }
        if (!MoveFileExW(tmp_path.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            std::error_code ec;
            std::filesystem::remove(std::filesystem::path(tmp_path), ec);
            std::ofstream ofs(target, std::ios::binary | std::ios::trunc);
            ofs.write(dump.data(), static_cast<std::streamsize>(dump.size()));
        }
        FlushHistoryIfDirty();
    } catch (const std::exception& e) {
        KOMA_LOG_WARN("APP", "Failed to save settings: %s", e.what());
    }
}

void AppController::LoadSettings() {
    try {
        std::filesystem::path p(SettingsFilePath());
        if (!std::filesystem::exists(p)) return;
        std::ifstream ifs(p);
        auto j = json::parse(ifs);

        settings_.spread_mode = j.value("spread_mode", settings_.spread_mode);
        settings_.right_to_left = j.value("right_to_left", settings_.right_to_left);
        settings_.cover_single = j.value("cover_single", settings_.cover_single);
        settings_.fit_mode = static_cast<FitMode>(j.value("fit_mode", static_cast<int>(settings_.fit_mode)));
        settings_.show_hud = j.value("show_hud", settings_.show_hud);
        settings_.menu_always_visible = j.value("menu_always_visible", settings_.menu_always_visible);
        settings_.toolbar_pos = static_cast<ToolbarPosition>(j.value("toolbar_pos", static_cast<int>(settings_.toolbar_pos)));
        settings_.toolbar_auto_hide = j.value("toolbar_auto_hide", settings_.toolbar_auto_hide);
        settings_.show_page_overlay = j.value("show_page_overlay", settings_.show_page_overlay);
        settings_.page_overlay_corner = static_cast<OverlayCorner>(j.value("page_overlay_corner", static_cast<int>(settings_.page_overlay_corner)));
        settings_.show_splash = j.value("show_splash", settings_.show_splash);
        settings_.auto_next_folder = j.value("auto_next_folder", settings_.auto_next_folder);
        settings_.remember_page_per_file = j.value("remember_page_per_file", settings_.remember_page_per_file);
        settings_.enable_logging = j.value("enable_logging", settings_.enable_logging);
        settings_.auto_check_updates = j.value("auto_check_updates", settings_.auto_check_updates);
        settings_.skipped_update_version = j.value("skipped_update_version", settings_.skipped_update_version);
        settings_.has_window_pos = j.value("has_window_pos", settings_.has_window_pos);
        settings_.win_x = j.value("win_x", settings_.win_x);
        settings_.win_y = j.value("win_y", settings_.win_y);
        settings_.win_w = j.value("win_w", settings_.win_w);
        settings_.win_h = j.value("win_h", settings_.win_h);
        settings_.win_maximized = j.value("win_maximized", settings_.win_maximized);
        settings_.upscale_enabled = j.value("upscale_enabled", settings_.upscale_enabled);
        settings_.upscale_gpu_index = j.value("upscale_gpu_index", settings_.upscale_gpu_index);
        std::wstring saved_model = Utf8ToWide(j.value("upscale_model_path", ""));
        if (!saved_model.empty() && std::filesystem::exists(saved_model)) {
            settings_.upscale_model_path = saved_model;
        }
        settings_.upscale_tile_size = j.value("upscale_tile_size", settings_.upscale_tile_size);
        settings_.upscale_prefetch_pages = j.value("upscale_prefetch_pages", settings_.upscale_prefetch_pages);

        if (j.contains("color") && j["color"].is_object()) {
            const auto& c = j["color"];
            settings_.color.black_point = c.value("black_point", 0.0f);
            settings_.color.white_point = c.value("white_point", 1.0f);
            settings_.color.gamma = c.value("gamma", 1.0f);
            settings_.color.deyellow = c.value("deyellow", 0.0f);
            settings_.color.grayscale = c.value("grayscale", 0.0f);
            settings_.color.sharpness = c.value("sharpness", 0.0f);
        }
        settings_.last_path = Utf8ToWide(j.value("last_path", ""));
        settings_.last_page = j.value("last_page", 0);
    } catch (const std::exception& e) {
        KOMA_LOG_WARN("APP", "Failed to load settings: %s", e.what());
    }
}

} // namespace koma
