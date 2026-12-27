#pragma once

#include "app/app_controller.h"
#include "app/renderer/dx12_context.h"
#include "app/ui/icon_toolbar.h"
#include "app/ui/splash_overlay.h"

#include <windows.h>

namespace koma {

class UiManager {
public:
    UiManager() = default;
    ~UiManager();

    bool Initialize(HWND hwnd, Dx12Context* dx12);
    void Shutdown();

    bool HandleWndProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam);

    void StartSplash(const std::string& gpu_name, bool enabled);
    void SkipSplash();
    bool IsSplashActive() const { return splash_.IsActive(); }

    void BeginUiFrame();
    // Builds ImGui overlays and returns the unobstructed content viewport rect for page rendering.
    ScreenRect BuildUi(AppController& app, HWND hwnd, bool is_fullscreen, bool& out_toggle_fullscreen);
    void RenderUi(Dx12Context* dx12);

    bool WantCaptureMouse() const;
    bool WantCaptureKeyboard() const;

private:
    void DrawPageInfoOverlay(AppController& app, float win_w, float win_h,
                             float sidebar_left_w, float menu_top_h, bool filmstrip_visible);
    void DrawUpdateBanner(AppController& app, HWND hwnd, float win_w, float menu_top_h, float sidebar_left_w);

    bool initialized_ = false;
    float menu_hold_timer_ = 0.0f;
    IconToolbar toolbar_;
    SplashOverlay splash_;
};

void DrawSidebarPanel(AppController& app, float top_offset, float width, float height);
void DrawFilmstripBar(AppController& app, float x, float y, float width, float height);
void DrawSettingsOverlay(AppController& app, UiManager& ui, HWND hwnd);
void DrawKeybindOverlay(AppController& app, float win_w, float win_h,
                        float sidebar_left_w, float menu_top_h, bool filmstrip_visible);

} // namespace koma
