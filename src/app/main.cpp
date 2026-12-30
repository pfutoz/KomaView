#include "app/app_controller.h"
#include "app/renderer/dx12_context.h"
#include "app/ui/ui_manager.h"
#include "common/logger.h"
#include "common/version.h"

#include <dwmapi.h>
#include <filesystem>
#include <shellapi.h>
#include <string>
#include <windows.h>
#include <windowsx.h>

namespace {

struct WindowAppState {
    koma::Dx12Context* dx12 = nullptr;
    koma::UiManager* ui = nullptr;
    koma::AppController* app = nullptr;

    bool is_fullscreen = false;
    WINDOWPLACEMENT saved_placement{sizeof(WINDOWPLACEMENT)};
    bool dragging = false;
    POINT last_drag_pt{};
    int drag_distance = 0;
};

void ToggleFullscreen(HWND hwnd, WindowAppState& st) {
    DWORD style = static_cast<DWORD>(GetWindowLongW(hwnd, GWL_STYLE));
    if (!st.is_fullscreen) {
        MONITORINFO mi{sizeof(mi)};
        if (GetWindowPlacement(hwnd, &st.saved_placement) &&
            GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTOPRIMARY), &mi)) {
            SetWindowLongW(hwnd, GWL_STYLE, style & ~WS_OVERLAPPEDWINDOW);
            SetWindowPos(hwnd, HWND_TOP,
                         mi.rcMonitor.left, mi.rcMonitor.top,
                         mi.rcMonitor.right - mi.rcMonitor.left,
                         mi.rcMonitor.bottom - mi.rcMonitor.top,
                         SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
            st.is_fullscreen = true;
        }
    } else {
        SetWindowLongW(hwnd, GWL_STYLE, style | WS_OVERLAPPEDWINDOW);
        SetWindowPlacement(hwnd, &st.saved_placement);
        SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
        st.is_fullscreen = false;
    }
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
    auto* st = reinterpret_cast<WindowAppState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (st && st->ui && st->ui->HandleWndProc(hwnd, msg, wparam, lparam)) {
        return 1;
    }

    switch (msg) {
        case WM_SIZE:
            if (st && st->dx12 && wparam != SIZE_MINIMIZED) {
                UINT w = LOWORD(lparam);
                UINT h = HIWORD(lparam);
                if (w > 0 && h > 0) st->dx12->Resize(w, h);
            }
            return 0;

        case WM_DROPFILES:
            if (st && st->app) {
                HDROP hdrop = reinterpret_cast<HDROP>(wparam);
                wchar_t path[4096]{};
                if (DragQueryFileW(hdrop, 0, path, static_cast<UINT>(std::size(path))) > 0) {
                    st->app->OpenPath(path);
                }
                DragFinish(hdrop);
            }
            return 0;

        case WM_MOUSEWHEEL:
            if (st && st->app && st->ui && !st->ui->WantCaptureMouse()) {
                int delta = GET_WHEEL_DELTA_WPARAM(wparam);
                bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
                if (ctrl) {
                    st->app->AdjustZoom(delta > 0 ? 1.15f : (1.0f / 1.15f));
                } else {
                    if (delta < 0) st->app->NextPage();
                    else st->app->PrevPage();
                }
            }
            return 0;

        case WM_LBUTTONDOWN:
            if (st && st->ui && st->ui->IsSplashActive()) {
                st->ui->SkipSplash();
                return 0;
            }
            if (st && st->app && st->ui && !st->ui->WantCaptureMouse()) {
                st->dragging = true;
                st->drag_distance = 0;
                st->last_drag_pt = {GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
                SetCapture(hwnd);
            }
            return 0;

        case WM_MOUSEMOVE:
            if (st && st->app) {
                int x = GET_X_LPARAM(lparam);
                int y = GET_Y_LPARAM(lparam);
                st->app->ViewState().loupe_mouse_x = static_cast<float>(x);
                st->app->ViewState().loupe_mouse_y = static_cast<float>(y);
                if (st->dragging) {
                    int dx = x - st->last_drag_pt.x;
                    int dy = y - st->last_drag_pt.y;
                    st->drag_distance += std::abs(dx) + std::abs(dy);
                    st->app->PanBy(static_cast<float>(dx), static_cast<float>(dy));
                    st->last_drag_pt = {x, y};
                }
            }
            return 0;

        case WM_LBUTTONUP:
            if (st && st->dragging) {
                st->dragging = false;
                ReleaseCapture();
                // Short click on left/right half turns page (NeeView-style navigation)
                if (st->drag_distance < 8 && st->app && st->dx12) {
                    int x = GET_X_LPARAM(lparam);
                    bool clicked_left = (x < static_cast<int>(st->dx12->Width() / 2));
                    bool rtl = st->app->Settings().right_to_left;
                    if (clicked_left == rtl) st->app->NextPage();
                    else st->app->PrevPage();
                }
            }
            return 0;

        case WM_RBUTTONDOWN:
            if (st && st->app && st->ui && !st->ui->WantCaptureMouse()) {
                st->app->ViewState().loupe_active = true;
                st->app->ViewState().loupe_mouse_x = static_cast<float>(GET_X_LPARAM(lparam));
                st->app->ViewState().loupe_mouse_y = static_cast<float>(GET_Y_LPARAM(lparam));
            }
            return 0;

        case WM_RBUTTONUP:
            if (st && st->app) {
                st->app->ViewState().loupe_active = false;
            }
            return 0;

        case WM_KEYDOWN:
            if (st && st->ui && st->ui->IsSplashActive()) {
                st->ui->SkipSplash();
                return 0;
            }
            if (st && st->app && st->ui && !st->ui->WantCaptureKeyboard()) {
                bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
                bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
                bool rtl = st->app->Settings().right_to_left;

                switch (wparam) {
                    case VK_LEFT:
                    case 'A':
                        if (shift) st->app->ToggleSpreadShift();
                        else if (rtl) st->app->NextPage();
                        else st->app->PrevPage();
                        break;
                    case VK_RIGHT:
                    case 'D':
                        if (shift) st->app->ToggleSpreadShift();
                        else if (rtl) st->app->PrevPage();
                        else st->app->NextPage();
                        break;
                    case VK_SPACE:
                        st->app->NextPage();
                        break;
                    case VK_NEXT:
                        if (ctrl) st->app->OpenAdjacentContainer(+1);
                        else st->app->NextPage();
                        break;
                    case VK_BACK:
                        st->app->PrevPage();
                        break;
                    case VK_PRIOR:
                        if (ctrl) st->app->OpenAdjacentContainer(-1);
                        else st->app->PrevPage();
                        break;
                    case VK_OEM_6: // ']'
                        st->app->OpenAdjacentContainer(+1);
                        break;
                    case VK_OEM_4: // '['
                        st->app->OpenAdjacentContainer(-1);
                        break;
                    case VK_HOME:
                        st->app->JumpToPage(0);
                        break;
                    case VK_END:
                        st->app->JumpToPage(st->app->Vfs().PageCount() - 1);
                        break;
                    case VK_TAB:
                        st->app->Settings().show_sidebar = !st->app->Settings().show_sidebar;
                        break;
                    case 'B':
                        st->app->Settings().show_filmstrip = !st->app->Settings().show_filmstrip;
                        break;
                    case 'S':
                        st->app->Settings().show_settings = !st->app->Settings().show_settings;
                        break;
                    case 'H':
                        st->app->Settings().show_hud = !st->app->Settings().show_hud;
                        break;
                    case 'K':
                    case VK_F1:
                        st->app->Settings().show_keybind_overlay = !st->app->Settings().show_keybind_overlay;
                        break;
                    case VK_OEM_2: // '?' (Shift+/)
                        if (shift) {
                            st->app->Settings().show_keybind_overlay = !st->app->Settings().show_keybind_overlay;
                        }
                        break;
                    case 'I':
                        st->app->Settings().show_page_overlay = !st->app->Settings().show_page_overlay;
                        break;
                    case 'M':
                        st->app->Settings().spread_mode = !st->app->Settings().spread_mode;
                        break;
                    case 'U':
                        st->app->Settings().upscale_enabled = !st->app->Settings().upscale_enabled;
                        st->app->ApplyUpscalerSettings();
                        break;
                    case 'C':
                        st->app->ViewState().compare_enabled = !st->app->ViewState().compare_enabled;
                        break;
                    case 'L':
                        st->app->ViewState().loupe_active = !st->app->ViewState().loupe_active;
                        break;
                    case 'O':
                        if (ctrl) st->app->OpenFolderDialog(hwnd);
                        else st->app->OpenFileDialog(hwnd);
                        break;
                    case '0':
                        st->app->ResetZoom();
                        break;
                    case VK_OEM_PLUS:
                    case VK_ADD:
                        st->app->AdjustZoom(1.2f);
                        break;
                    case VK_OEM_MINUS:
                    case VK_SUBTRACT:
                        st->app->AdjustZoom(1.0f / 1.2f);
                        break;
                    case '1':
                        st->app->Settings().fit_mode = koma::FitMode::FitWindow;
                        st->app->ResetZoom();
                        break;
                    case '2':
                        st->app->Settings().fit_mode = koma::FitMode::FitWidth;
                        st->app->ResetZoom();
                        break;
                    case '3':
                        st->app->Settings().fit_mode = koma::FitMode::FitHeight;
                        st->app->ResetZoom();
                        break;
                    case '4':
                        st->app->Settings().fit_mode = koma::FitMode::Original;
                        st->app->ResetZoom();
                        break;
                    case VK_F11:
                        ToggleFullscreen(hwnd, *st);
                        break;
                    case VK_ESCAPE:
                        if (st->app->Settings().show_keybind_overlay) {
                            st->app->Settings().show_keybind_overlay = false;
                        } else if (st->is_fullscreen) {
                            ToggleFullscreen(hwnd, *st);
                        }
                        break;
                }
            }
            return 0;

        case WM_ACTIVATEAPP:
            // Save reading position only when leaving the app AND there are unsaved page changes (zero writes while reading)
            if (wparam == FALSE && st && st->app) {
                st->app->FlushHistoryIfDirty();
            }
            return 0;

        case WM_QUERYENDSESSION:
            return TRUE;

        case WM_ENDSESSION:
            if (wparam == TRUE && st && st->app) {
                st->app->CaptureWindowPlacement(hwnd);
                st->app->SaveSettings();
            }
            return 0;

        case WM_CLOSE:
            if (st && st->app) {
                st->app->CaptureWindowPlacement(hwnd);
                st->app->SaveSettings();
            }
            DestroyWindow(hwnd);
            return 0;

        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wparam, lparam);
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR, int nCmdShow) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    bool enable_log = koma::AppController::LoadSavedLoggingFlag();
    koma::Logger::Initialize(L"KomaView", enable_log);
    KOMA_LOG_INFO("MAIN", "KomaView starting...");

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_CLASSDC;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInstance;
    wc.hIcon = LoadIconW(hInstance, MAKEINTRESOURCEW(101));
    wc.hIconSm = LoadIconW(hInstance, MAKEINTRESOURCEW(101));
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"KomaViewWindowClass";
    RegisterClassExW(&wc);

    int win_x = CW_USEDEFAULT, win_y = CW_USEDEFAULT, win_w = 1440, win_h = 900;
    bool win_maximized = false;
    bool has_saved_pos = koma::AppController::LoadSavedWindowPlacement(win_x, win_y, win_w, win_h, win_maximized);

    std::wstring window_title = L"KomaView v" + koma::Utf8ToWide(KOMA_APP_VERSION);
    HWND hwnd = CreateWindowExW(
        WS_EX_ACCEPTFILES,
        wc.lpszClassName,
        window_title.c_str(),
        WS_OVERLAPPEDWINDOW,
        has_saved_pos ? win_x : CW_USEDEFAULT,
        has_saved_pos ? win_y : CW_USEDEFAULT,
        win_w, win_h,
        nullptr, nullptr, hInstance, nullptr);
    if (!hwnd) {
        KOMA_LOG_FATAL("MAIN", "CreateWindowExW failed");
        koma::Logger::Shutdown();
        return 1;
    }

    // Enable Windows 11 dark titlebar
    BOOL dark_mode = TRUE;
    DwmSetWindowAttribute(hwnd, 20 /*DWMWA_USE_IMMERSIVE_DARK_MODE*/, &dark_mode, sizeof(dark_mode));

    RECT rc{};
    GetClientRect(hwnd, &rc);

    koma::Dx12Context dx12;
    if (!dx12.Initialize(hwnd, static_cast<uint32_t>(rc.right - rc.left), static_cast<uint32_t>(rc.bottom - rc.top))) {
        MessageBoxW(hwnd, L"DirectX 12 の初期化に失敗しました。logs/KomaView.log を確認してください。", L"KomaView Error", MB_ICONERROR);
        koma::Logger::Shutdown();
        return 2;
    }

    koma::UiManager ui;
    if (!ui.Initialize(hwnd, &dx12)) {
        KOMA_LOG_FATAL("MAIN", "UiManager::Initialize failed");
        koma::Logger::Shutdown();
        return 3;
    }

    koma::AppController app;
    if (!app.Initialize(&dx12)) {
        KOMA_LOG_FATAL("MAIN", "AppController::Initialize failed");
        koma::Logger::Shutdown();
        return 4;
    }

    WindowAppState state{};
    state.dx12 = &dx12;
    state.ui = &ui;
    state.app = &app;
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&state));

    ShowWindow(hwnd, win_maximized ? SW_SHOWMAXIMIZED : nCmdShow);
    UpdateWindow(hwnd);

    // Start non-blocking cinematic splash animation
    ui.StartSplash(koma::WideToUtf8(dx12.ActiveAdapter().name), app.Settings().show_splash);

    // Open command-line argument if provided (e.g. "Open with KomaView"), else restore last session
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    bool opened_from_cli = false;
    std::error_code fs_ec;
    if (argv && argc >= 2) {
        std::wstring arg_path = argv[1];
        if (std::filesystem::exists(arg_path, fs_ec)) {
            app.OpenPath(arg_path);
            opened_from_cli = true;
        }
    }
    if (argv) LocalFree(argv);

    if (!opened_from_cli && !app.Settings().last_path.empty() && std::filesystem::exists(app.Settings().last_path, fs_ec)) {
        // Prefer per-file saved position from history.json when enabled so stale settings.last_page never overwrites it
        const bool has_history_pos = app.Settings().remember_page_per_file &&
                                     app.History().GetSavedPage(app.Settings().last_path).has_value();
        app.OpenPath(app.Settings().last_path, has_history_pos ? -1 : app.Settings().last_page);
    }

    const float clear_color[4] = {0.06f, 0.065f, 0.075f, 1.0f};
    MSG msg{};
    bool running = true;
    while (running) {
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) {
                running = false;
                break;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (!running) break;

        dx12.BeginFrame(clear_color);
        ui.BeginUiFrame();
        bool req_toggle_fs = false;
        koma::ScreenRect content_rect = ui.BuildUi(app, hwnd, state.is_fullscreen, req_toggle_fs);
        if (req_toggle_fs) {
            ToggleFullscreen(hwnd, state);
        }
        app.UpdateAndRenderPages(content_rect);
        ui.RenderUi(&dx12);
        dx12.EndFrame(true);
    }

    app.CaptureWindowPlacement(hwnd);
    dx12.WaitForGpu();
    app.Shutdown();
    ui.Shutdown();
    dx12.Shutdown();
    DestroyWindow(hwnd);
    UnregisterClassW(wc.lpszClassName, hInstance);

    KOMA_LOG_INFO("MAIN", "KomaView exited cleanly.");
    koma::Logger::Shutdown();
    return 0;
}
