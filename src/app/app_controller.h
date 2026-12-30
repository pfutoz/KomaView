#pragma once

#include "app/history_manager.h"
#include "app/prefetch_engine.h"
#include "app/renderer/dx12_context.h"
#include "app/renderer/manga_renderer.h"
#include "app/renderer/texture_manager.h"
#include "app/update_manager.h"
#include "app/upscaler/dml_upscaler.h"
#include "app/upscaler/upscale_queue.h"
#include "app/vfs_manager.h"
#include "common/lru_cache.h"

#include <memory>
#include <string>
#include <vector>

namespace koma {

enum class ToolbarPosition {
    Top = 0,
    Bottom = 1,
    Left = 2,
    Right = 3,
    Hidden = 4
};

enum class OverlayCorner {
    BottomLeft = 0,
    BottomRight = 1,
    TopLeft = 2,
    TopRight = 3
};

struct AppSettings {
    bool spread_mode = true;
    bool right_to_left = true;
    bool cover_single = true;
    bool spread_shift = false;
    bool auto_single_landscape = true;
    FitMode fit_mode = FitMode::FitWindow;

    bool show_sidebar = false;
    bool show_filmstrip = false;
    bool show_settings = false;
    bool show_hud = true;
    bool show_keybind_overlay = false;

    // v1.1 / v1.2 / v1.3 UI / UX & updater settings
    bool menu_always_visible = false;
    ToolbarPosition toolbar_pos = ToolbarPosition::Top;
    bool toolbar_auto_hide = false;
    bool show_page_overlay = true;
    OverlayCorner page_overlay_corner = OverlayCorner::BottomLeft;
    bool show_splash = true;
    bool auto_next_folder = true;
    bool remember_page_per_file = true;
    bool enable_logging = false;
    bool auto_check_updates = true;
    std::string skipped_update_version;

    // Window placement persistence
    bool has_window_pos = false;
    int win_x = 100;
    int win_y = 100;
    int win_w = 1440;
    int win_h = 900;
    bool win_maximized = false;

    ColorAdjustSettings color;

    // AI Upscaling
    bool upscale_enabled = false;
    int upscale_gpu_index = 0;
    std::wstring upscale_model_path;
    uint32_t upscale_tile_size = 512;
    uint32_t upscale_tile_pad = 16;
    int upscale_prefetch_pages = 4;

    // Memory budgets (MB)
    size_t cpu_cache_mb = 2048;
    size_t vram_cache_mb = 2048;

    // Session restore
    std::wstring last_path;
    int last_page = 0;
};

class AppController {
public:
    AppController();
    ~AppController();

    bool Initialize(Dx12Context* dx12);
    void Shutdown();

    // initial_page < 0 means auto-resume from saved per-file position if enabled.
    bool OpenPath(const std::wstring& path, int initial_page = -1);
    void OpenFileDialog(HWND hwnd);
    void OpenFolderDialog(HWND hwnd);

    void NextPage();
    void PrevPage();
    void JumpToPage(int page_index);
    bool OpenAdjacentContainer(int delta, bool from_page_turn = false);
    void FlushHistoryIfDirty();
    void ToggleSpreadShift();
    void ResetZoom();
    void AdjustZoom(float factor);
    void PanBy(float dx, float dy);

    // Applies GPU-tailored preset (HighEnd for RTX 5070 12GB, LaptopEco for iGPU).
    void ApplyProfilePreset(GpuProfile profile);
    void ApplyUpscalerSettings();
    void ApplyLoggingSetting();

    // Per-frame update & DX12 page rendering (called between BeginFrame and ImGui render).
    void UpdateAndRenderPages(const ScreenRect& content_rect);

    // Thumbnail texture lookup for filmstrip bar (uploads to DX12 on demand).
    std::shared_ptr<GpuTexture> GetThumbnailTexture(int page_index);

    void SaveSettings();
    void LoadSettings();
    void CaptureWindowPlacement(HWND hwnd);
    static bool LoadSavedWindowPlacement(int& x, int& y, int& w, int& h, bool& maximized);
    static bool LoadSavedLoggingFlag();
    static std::wstring GetSettingsFilePath();

    AppSettings& Settings() { return settings_; }
    const AppSettings& Settings() const { return settings_; }
    MangaViewState& ViewState() { return view_; }
    const MangaViewState& ViewState() const { return view_; }

    VfsManager& Vfs() { return vfs_; }
    const VfsManager& Vfs() const { return vfs_; }
    HistoryManager& History() { return history_; }
    const HistoryManager& History() const { return history_; }
    UpdateManager& Updater() { return updater_; }
    const UpdateManager& Updater() const { return updater_; }
    PrefetchEngine& Prefetch() { return prefetch_; }
    UpscaleQueue& Upscaler() { return upscaler_; }
    TextureManager* Textures() { return tex_mgr_.get(); }
    Dx12Context* Dx12() { return dx12_; }

    int CurrentPage() const { return current_page_; }
    int SecondaryPage() const { return secondary_page_; }
    const std::vector<UpscaleModelInfo>& AvailableModels() const { return models_; }
    const std::string& LastToastMessage() const { return toast_msg_; }
    float ToastRemainingSec() const { return toast_timer_; }
    void TickToast(float dt) { if (toast_timer_ > 0.0f) toast_timer_ = (std::max)(0.0f, toast_timer_ - dt); }
    void SetToast(const std::string& msg, float duration_sec = 2.4f);
    void RefreshModels();

private:
    void ComputeSpreadPair();
    std::shared_ptr<GpuTexture> GetOrUploadOrigTexture(int page_index);
    std::shared_ptr<GpuTexture> GetOrUploadUpscaledTexture(int page_index);
    std::wstring SettingsFilePath() const;

    Dx12Context* dx12_ = nullptr;
    std::unique_ptr<TextureManager> tex_mgr_;
    std::unique_ptr<MangaRenderer> renderer_;

    VfsManager vfs_;
    HistoryManager history_;
    UpdateManager updater_;
    PrefetchEngine prefetch_;
    UpscaleQueue upscaler_;

    LruCache<int, std::shared_ptr<GpuTexture>> orig_vram_cache_;
    LruCache<int, std::shared_ptr<GpuTexture>> up_vram_cache_;
    LruCache<int, std::shared_ptr<GpuTexture>> thumb_vram_cache_;

    AppSettings settings_;
    MangaViewState view_;
    std::vector<UpscaleModelInfo> models_;

    int current_page_ = 0;
    int secondary_page_ = -1;
    int last_direction_ = 1;
    std::wstring active_history_key_;
    std::string toast_msg_;
    float toast_timer_ = 0.0f;
};

} // namespace koma
