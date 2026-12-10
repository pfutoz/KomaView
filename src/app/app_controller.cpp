#include "app/app_controller.h"
#include "common/logger.h"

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
    ApplyUpscalerSettings();

    prefetch_.Start();
    upscaler_.Start();

    KOMA_LOG_INFO("APP", "AppController initialized (profile=%d, models=%zu)",
                  static_cast<int>(detected), models_.size());
    return true;
}

void AppController::Shutdown() {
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

    // If a single image file was opened, jump directly to it inside its parent directory
    int target_page = std::clamp(initial_page, 0, total - 1);
    std::error_code ec;
    if (initial_page == 0 && std::filesystem::is_regular_file(path, ec) && IsImageExtension(GetExtensionLower(path))) {
        const auto& pages = vfs_.Pages();
        for (int i = 0; i < total; ++i) {
            if (_wcsicmp(pages[i].virtual_path.c_str(), path.c_str()) == 0) {
                target_page = i;
                break;
            }
        }
    }

    settings_.last_path = path;
    last_direction_ = 1;
    JumpToPage(target_page);
    SetToast("");
    return true;
}

void AppController::OpenFileDialog(HWND hwnd) {
    wchar_t file_buf[4096]{};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = hwnd;
    ofn.lpstrFilter = L"アーカイブ / 画像\0*.zip;*.cbz;*.rar;*.cbr;*.7z;*.cb7;*.tar;*.jpg;*.jpeg;*.png;*.webp;*.bmp;*.avif\0すべてのファイル\0*.*\0";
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
    JumpToPage(std::clamp(current_page_ + step, 0, total - 1));
}

void AppController::PrevPage() {
    int total = vfs_.PageCount();
    if (total <= 0) return;
    int step = settings_.spread_mode ? 2 : 1;
    if (settings_.cover_single && !settings_.spread_shift && current_page_ == 1) {
        step = 1;
    }
    last_direction_ = -1;
    JumpToPage(std::clamp(current_page_ - step, 0, total - 1));
}

void AppController::JumpToPage(int page_index) {
    int total = vfs_.PageCount();
    if (total <= 0) return;
    current_page_ = std::clamp(page_index, 0, total - 1);
    settings_.last_page = current_page_;
    ResetZoom();
    ComputeSpreadPair();
    prefetch_.UpdateFocus(current_page_, last_direction_);
    upscaler_.SetActivePages(current_page_, secondary_page_);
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

void AppController::SetToast(const std::string& msg) {
    toast_msg_ = msg;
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
        std::ofstream ofs(std::filesystem::path(SettingsFilePath()), std::ios::binary);
        ofs.write(dump.data(), static_cast<std::streamsize>(dump.size()));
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
