#include "app/ui/ui_manager.h"
#include "common/logger.h"
#include "common/version.h"

#include <algorithm>
#include <filesystem>
#include <imgui.h>
#include <imgui_impl_dx12.h>
#include <imgui_impl_win32.h>
#include <shellapi.h>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

namespace koma {

UiManager::~UiManager() {
    Shutdown();
}

bool UiManager::Initialize(HWND hwnd, Dx12Context* dx12) {
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.IniFilename = nullptr;

    ImGui::StyleColorsDark();
    ImGuiStyle& style = ImGui::GetStyle();
    style.WindowRounding = 8.0f;
    style.FrameRounding = 5.0f;
    style.GrabRounding = 4.0f;
    style.PopupRounding = 6.0f;
    style.WindowBorderSize = 1.0f;
    style.Colors[ImGuiCol_WindowBg] = ImVec4(0.08f, 0.09f, 0.12f, 0.93f);
    style.Colors[ImGuiCol_MenuBarBg] = ImVec4(0.08f, 0.10f, 0.14f, 0.94f);
    style.Colors[ImGuiCol_PopupBg] = ImVec4(0.09f, 0.11f, 0.15f, 0.97f);
    style.Colors[ImGuiCol_Header] = ImVec4(0.16f, 0.44f, 0.70f, 0.65f);
    style.Colors[ImGuiCol_HeaderHovered] = ImVec4(0.22f, 0.54f, 0.84f, 0.85f);

    const char* font_candidates[] = {
        "C:\\Windows\\Fonts\\YuGothM.ttc",
        "C:\\Windows\\Fonts\\meiryo.ttc",
        "C:\\Windows\\Fonts\\msgothic.ttc"
    };
    bool font_loaded = false;
    for (const char* fp : font_candidates) {
        if (std::filesystem::exists(fp)) {
            ImFontConfig cfg;
            cfg.OversampleH = 2;
            cfg.OversampleV = 1;
            io.Fonts->AddFontFromFileTTF(fp, 16.0f, &cfg, io.Fonts->GetGlyphRangesJapanese());
            font_loaded = true;
            KOMA_LOG_INFO("UI", "Loaded Japanese font: %s", fp);
            break;
        }
    }
    if (!font_loaded) {
        io.Fonts->AddFontDefault();
    }

    if (!ImGui_ImplWin32_Init(hwnd)) {
        KOMA_LOG_ERROR("UI", "ImGui_ImplWin32_Init failed");
        return false;
    }

    ImGui_ImplDX12_InitInfo init_info{};
    init_info.Device = dx12->Device();
    init_info.CommandQueue = dx12->CommandQueue();
    init_info.NumFramesInFlight = static_cast<int>(Dx12Context::kFrameCount);
    init_info.RTVFormat = DXGI_FORMAT_R8G8B8A8_UNORM;
    init_info.DSVFormat = DXGI_FORMAT_UNKNOWN;
    init_info.SrvDescriptorHeap = dx12->SrvHeap();
    init_info.LegacySingleSrvCpuDescriptor = dx12->GetSrvCpuHandle(0);
    init_info.LegacySingleSrvGpuDescriptor = dx12->GetSrvGpuHandle(0);

    if (!ImGui_ImplDX12_Init(&init_info)) {
        KOMA_LOG_ERROR("UI", "ImGui_ImplDX12_Init failed");
        return false;
    }

    initialized_ = true;
    return true;
}

void UiManager::Shutdown() {
    if (!initialized_) return;
    ImGui_ImplDX12_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    initialized_ = false;
}

bool UiManager::HandleWndProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
    if (!initialized_) return false;
    return ImGui_ImplWin32_WndProcHandler(hwnd, msg, wparam, lparam) != 0;
}

void UiManager::StartSplash(const std::string& gpu_name, bool enabled) {
    splash_.Start(gpu_name, enabled);
}

void UiManager::SkipSplash() {
    splash_.Skip();
}

void UiManager::BeginUiFrame() {
    ImGui_ImplDX12_NewFrame();
    ImGui_ImplWin32_NewFrame();
    ImGui::NewFrame();
}

void UiManager::DrawPageInfoOverlay(AppController& app, float win_w, float win_h,
                                    float sidebar_left_w, float menu_top_h, bool filmstrip_visible) {
    const auto& s = app.Settings();
    if (!s.show_page_overlay || app.Vfs().PageCount() == 0) return;

    int cur = app.CurrentPage();
    int sec = app.SecondaryPage();
    int total = app.Vfs().PageCount();
    const auto& page = app.Vfs().Pages()[cur];

    // Show leaf filename (and immediate parent archive name if nested)
    std::string fname = WideToUtf8(page.display_name);
    if (page.depth > 0 && !page.container_path.empty()) {
        auto pos = page.container_path.find_last_of(L"\\/|");
        std::wstring parent_name = (pos == std::wstring::npos) ? page.container_path : page.container_path.substr(pos + 1);
        if (!parent_name.empty()) {
            fname = WideToUtf8(parent_name) + " > " + fname;
        }
    }

    char label[512]{};
    if (sec >= 0) {
        snprintf(label, sizeof(label), "%d-%d / %d  |  %s", cur + 1, sec + 1, total, fname.c_str());
    } else {
        snprintf(label, sizeof(label), "%d / %d  |  %s", cur + 1, total, fname.c_str());
    }

    const float pad_x = 12.0f;
    const float pad_y = 10.0f;
    const float bottom_pad = filmstrip_visible ? 142.0f : pad_y;
    const float top_pad = menu_top_h + pad_y;
    const float left_pad = sidebar_left_w + pad_x;

    ImVec2 pos{};
    ImVec2 pivot{};
    switch (s.page_overlay_corner) {
        case OverlayCorner::BottomLeft:
            pos = ImVec2(left_pad, win_h - bottom_pad);
            pivot = ImVec2(0.0f, 1.0f);
            break;
        case OverlayCorner::BottomRight:
            pos = ImVec2(win_w - pad_x, win_h - bottom_pad);
            pivot = ImVec2(1.0f, 1.0f);
            break;
        case OverlayCorner::TopLeft:
            pos = ImVec2(left_pad, top_pad);
            pivot = ImVec2(0.0f, 0.0f);
            break;
        case OverlayCorner::TopRight:
            pos = ImVec2(win_w - pad_x, top_pad);
            pivot = ImVec2(1.0f, 0.0f);
            break;
    }

    ImGui::SetNextWindowPos(pos, ImGuiCond_Always, pivot);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 8.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(9.0f, 4.0f));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.05f, 0.06f, 0.09f, 0.56f));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(1.0f, 1.0f, 1.0f, 0.12f));
    ImGui::Begin("##PageInfoPill", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                 ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav |
                 ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoSavedSettings);
    ImGui::SetWindowFontScale(0.86f);
    ImGui::TextColored(ImVec4(0.86f, 0.90f, 0.95f, 0.90f), "%s", label);
    ImGui::End();
    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar(2);
}

void UiManager::DrawUpdateBanner(AppController& app, HWND hwnd, float win_w, float menu_top_h, float sidebar_left_w) {
    auto snap = app.Updater().GetSnapshot();
    auto& s = app.Settings();

    const bool show_avail = (snap.state == UpdateState::UpdateAvailable) &&
                            !snap.banner_dismissed &&
                            (snap.manual_check || snap.latest_version != s.skipped_update_version);
    const bool show_progress = (snap.state == UpdateState::Downloading);
    const bool show_ready = (snap.state == UpdateState::ReadyToInstall);
    const bool show_manual_err = (snap.state == UpdateState::Error && snap.manual_check && !snap.banner_dismissed);

    if (!show_avail && !show_progress && !show_ready && !show_manual_err) return;

    const float top_y = menu_top_h + (s.toolbar_pos == ToolbarPosition::Top && !s.toolbar_auto_hide ? 62.0f : 12.0f);
    const float right_x = (s.toolbar_pos == ToolbarPosition::Right && !s.toolbar_auto_hide) ? (win_w - 72.0f) : (win_w - 14.0f);
    const float min_x = sidebar_left_w + 16.0f;
    if (right_x <= min_x + 220.0f) return;

    ImGui::SetNextWindowPos(ImVec2(right_x, top_y), ImGuiCond_Always, ImVec2(1.0f, 0.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 8.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12.0f, 9.0f));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.06f, 0.10f, 0.16f, 0.94f));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.28f, 0.80f, 1.00f, 0.65f));

    if (ImGui::Begin("##UpdateBanner", nullptr,
                     ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                     ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove |
                     ImGuiWindowFlags_NoSavedSettings)) {
        if (show_avail) {
            ImGui::TextColored(ImVec4(0.42f, 0.90f, 1.0f, 1.0f),
                               "KomaView v%s が利用可能です (現在 v%s)",
                               snap.latest_version.c_str(), snap.current_version.c_str());
            ImGui::Spacing();
            if (!snap.asset_url.empty()) {
                if (ImGui::Button("今すぐ更新 (Inno Setup)")) {
                    app.Updater().StartDownloadAsync();
                }
                ImGui::SameLine();
            }
            if (!snap.html_url.empty()) {
                if (ImGui::Button("リリースページ")) {
                    ShellExecuteW(nullptr, L"open", Utf8ToWide(snap.html_url).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                }
                ImGui::SameLine();
            }
            if (ImGui::Button("スキップ")) {
                s.skipped_update_version = snap.latest_version;
                app.Updater().DismissBanner();
                app.SaveSettings();
            }
            ImGui::SameLine();
            if (ImGui::Button("あとで")) {
                app.Updater().DismissBanner();
            }
        } else if (show_progress) {
            ImGui::TextColored(ImVec4(0.42f, 0.90f, 1.0f, 1.0f),
                               "v%s をダウンロード中...", snap.latest_version.c_str());
            float frac = (snap.total_bytes > 0)
                             ? static_cast<float>(static_cast<double>(snap.downloaded_bytes) / static_cast<double>(snap.total_bytes))
                             : 0.0f;
            char overlay[96]{};
            if (snap.total_bytes > 0) {
                snprintf(overlay, sizeof(overlay), "%.1f / %.1f MB (%.0f%%)",
                         snap.downloaded_bytes / (1024.0 * 1024.0),
                         snap.total_bytes / (1024.0 * 1024.0),
                         frac * 100.0f);
            } else {
                snprintf(overlay, sizeof(overlay), "%.1f MB", snap.downloaded_bytes / (1024.0 * 1024.0));
            }
            ImGui::ProgressBar(std::clamp(frac, 0.0f, 1.0f), ImVec2(260.0f, 0.0f), overlay);
            ImGui::SameLine();
            if (ImGui::Button("キャンセル")) {
                app.Updater().CancelDownload();
            }
        } else if (show_ready) {
            ImGui::TextColored(ImVec4(0.45f, 1.0f, 0.60f, 1.0f),
                               "v%s のダウンロードが完了しました", snap.latest_version.c_str());
            ImGui::Spacing();
            if (ImGui::Button("再起動して更新を適用")) {
                std::string err;
                if (!app.Updater().LaunchUpdateAndRequestExit(hwnd, err)) {
                    app.SetToast("更新適用エラー: " + err, 3.5f);
                }
            }
            ImGui::SameLine();
            if (ImGui::Button("あとで")) {
                app.Updater().DismissBanner();
            }
        } else if (show_manual_err) {
            ImGui::TextColored(ImVec4(1.0f, 0.50f, 0.45f, 1.0f), "アップデートエラー: %s", snap.error_message.c_str());
            ImGui::SameLine();
            if (ImGui::Button("閉じる")) {
                app.Updater().DismissBanner();
            }
        }
    }
    ImGui::End();
    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar(2);
}

ScreenRect UiManager::BuildUi(AppController& app, HWND hwnd, bool is_fullscreen, bool& out_toggle_fullscreen) {
    out_toggle_fullscreen = false;
    ImGuiIO& io = ImGui::GetIO();
    const float win_w = io.DisplaySize.x;
    const float win_h = io.DisplaySize.y;
    auto& s = app.Settings();
    auto& v = app.ViewState();

    // Robust menu bar visibility:
    // - Never disappears while any menu dropdown/popup is open!
    // - Uses 0.45s hysteresis after cursor leaves the top zone so accessing sub-menus is rock-solid.
    // - Works in fullscreen too when cursor touches top edge (y < 16).
    const bool any_popup_open = ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId);
    const float trigger_y = is_fullscreen ? 16.0f : 38.0f;
    const bool near_top = (io.MousePos.y >= 0.0f && io.MousePos.y < trigger_y);

    if (near_top || any_popup_open) {
        menu_hold_timer_ = 0.45f;
    } else {
        menu_hold_timer_ = (std::max)(0.0f, menu_hold_timer_ - io.DeltaTime);
    }

    const bool show_top_bar = s.menu_always_visible || (menu_hold_timer_ > 0.0f) ||
                              (app.Vfs().PageCount() == 0) || s.show_settings;
    float menu_bar_h = 0.0f;

    if (show_top_bar) {
        if (ImGui::BeginMainMenuBar()) {
            menu_bar_h = ImGui::GetWindowHeight();
            if (ImGui::BeginMenu("ファイル")) {
                if (ImGui::MenuItem("アーカイブ / PDF / 画像を開く...", "O")) app.OpenFileDialog(hwnd);
                if (ImGui::MenuItem("フォルダを開く...", "Ctrl+O")) app.OpenFolderDialog(hwnd);
                ImGui::Separator();
                if (ImGui::BeginMenu("最近開いたファイル")) {
                    auto files = app.History().RecentFiles();
                    if (files.empty()) {
                        ImGui::MenuItem("(履歴なし)", nullptr, false, false);
                    } else {
                        size_t limit = (std::min)(files.size(), size_t(20));
                        for (size_t i = 0; i < limit; ++i) {
                            const auto& e = files[i];
                            char buf[384]{};
                            if (e.total_pages > 0) {
                                snprintf(buf, sizeof(buf), "%s  [%d/%d]##rf_%zu",
                                         WideToUtf8(e.display_name).c_str(), e.page_index + 1, e.total_pages, i);
                            } else {
                                snprintf(buf, sizeof(buf), "%s##rf_%zu", WideToUtf8(e.display_name).c_str(), i);
                            }
                            if (ImGui::MenuItem(buf)) {
                                app.OpenPath(e.path);
                            }
                            if (ImGui::IsItemHovered()) {
                                ImGui::SetTooltip("%s", WideToUtf8(e.path).c_str());
                            }
                        }
                        ImGui::Separator();
                        if (ImGui::MenuItem("ファイル履歴をクリア")) {
                            app.History().ClearFileHistory();
                            app.History().Save();
                        }
                    }
                    ImGui::EndMenu();
                }
                if (ImGui::BeginMenu("最近開いたフォルダ")) {
                    auto folders = app.History().RecentFolders();
                    if (folders.empty()) {
                        ImGui::MenuItem("(履歴なし)", nullptr, false, false);
                    } else {
                        size_t limit = (std::min)(folders.size(), size_t(20));
                        for (size_t i = 0; i < limit; ++i) {
                            const auto& e = folders[i];
                            char buf[384]{};
                            if (e.total_pages > 0) {
                                snprintf(buf, sizeof(buf), "%s  [%d/%d]##rd_%zu",
                                         WideToUtf8(e.display_name).c_str(), e.page_index + 1, e.total_pages, i);
                            } else {
                                snprintf(buf, sizeof(buf), "%s##rd_%zu", WideToUtf8(e.display_name).c_str(), i);
                            }
                            if (ImGui::MenuItem(buf)) {
                                app.OpenPath(e.path);
                            }
                            if (ImGui::IsItemHovered()) {
                                ImGui::SetTooltip("%s", WideToUtf8(e.path).c_str());
                            }
                        }
                        ImGui::Separator();
                        if (ImGui::MenuItem("フォルダ履歴をクリア")) {
                            app.History().ClearFolderHistory();
                            app.History().Save();
                        }
                    }
                    ImGui::EndMenu();
                }
                ImGui::Separator();
                if (ImGui::MenuItem("次のフォルダ / 書庫へ移動", "]")) app.OpenAdjacentContainer(+1);
                if (ImGui::MenuItem("前のフォルダ / 書庫へ移動", "[")) app.OpenAdjacentContainer(-1);
                ImGui::MenuItem("末尾で次のフォルダへ自動移動", nullptr, &s.auto_next_folder);
                ImGui::MenuItem("ファイル別に閲覧位置を記憶", nullptr, &s.remember_page_per_file);
                ImGui::Separator();
                if (ImGui::MenuItem("終了", "Alt+F4")) PostMessageW(hwnd, WM_CLOSE, 0, 0);
                ImGui::EndMenu();
            }
            if (ImGui::BeginMenu("表示")) {
                ImGui::MenuItem("見開き表示", "M", &s.spread_mode);
                ImGui::MenuItem("右綴じ (日本漫画)", nullptr, &s.right_to_left);
                ImGui::MenuItem("表紙を単独表示", nullptr, &s.cover_single);
                if (ImGui::MenuItem("見開き1ページずらし", "Shift+←/→")) app.ToggleSpreadShift();
                ImGui::Separator();
                if (ImGui::MenuItem("ウィンドウに合わせる", "1", s.fit_mode == FitMode::FitWindow)) { s.fit_mode = FitMode::FitWindow; app.ResetZoom(); }
                if (ImGui::MenuItem("幅に合わせる", "2", s.fit_mode == FitMode::FitWidth)) { s.fit_mode = FitMode::FitWidth; app.ResetZoom(); }
                if (ImGui::MenuItem("高さに合わせる", "3", s.fit_mode == FitMode::FitHeight)) { s.fit_mode = FitMode::FitHeight; app.ResetZoom(); }
                if (ImGui::MenuItem("原寸表示", "4", s.fit_mode == FitMode::Original)) { s.fit_mode = FitMode::Original; app.ResetZoom(); }
                ImGui::Separator();
                ImGui::MenuItem("メニューバー常時表示", nullptr, &s.menu_always_visible);
                ImGui::MenuItem("ページ / ファイル名オーバーレイ", "I", &s.show_page_overlay);
                ImGui::MenuItem("サイドバー (ツリー)", "Tab", &s.show_sidebar);
                ImGui::MenuItem("サムネイルバー固定", "B", &s.show_filmstrip);
                ImGui::MenuItem("パフォーマンス HUD", "H", &s.show_hud);
                ImGui::MenuItem("キーバインド一覧 (左端)", "K / F1", &s.show_keybind_overlay);
                if (ImGui::BeginMenu("アイコンツールバー配置")) {
                    if (ImGui::MenuItem("上部 (Top)", nullptr, s.toolbar_pos == ToolbarPosition::Top)) s.toolbar_pos = ToolbarPosition::Top;
                    if (ImGui::MenuItem("下部 (Bottom)", nullptr, s.toolbar_pos == ToolbarPosition::Bottom)) s.toolbar_pos = ToolbarPosition::Bottom;
                    if (ImGui::MenuItem("左側 (Left)", nullptr, s.toolbar_pos == ToolbarPosition::Left)) s.toolbar_pos = ToolbarPosition::Left;
                    if (ImGui::MenuItem("右側 (Right)", nullptr, s.toolbar_pos == ToolbarPosition::Right)) s.toolbar_pos = ToolbarPosition::Right;
                    if (ImGui::MenuItem("非表示 (Hidden)", nullptr, s.toolbar_pos == ToolbarPosition::Hidden)) s.toolbar_pos = ToolbarPosition::Hidden;
                    ImGui::Separator();
                    ImGui::MenuItem("ホバー時のみ表示", nullptr, &s.toolbar_auto_hide);
                    ImGui::EndMenu();
                }
                ImGui::EndMenu();
            }
            if (ImGui::BeginMenu("AI超解像 / 画質")) {
                if (ImGui::MenuItem("AI超解像を有効化", "U", &s.upscale_enabled)) {
                    app.ApplyUpscalerSettings();
                }
                ImGui::MenuItem("Before / After 比較バー", "C", &v.compare_enabled);
                ImGui::Separator();
                ImGui::MenuItem("詳細設定パネル...", "S", &s.show_settings);
                ImGui::EndMenu();
            }
            if (ImGui::BeginMenu("ヘルプ")) {
                ImGui::MenuItem("キーバインド一覧 (左端表示)", "K / F1", &s.show_keybind_overlay);
                ImGui::Separator();
                if (ImGui::MenuItem("アップデートを確認...")) {
                    app.Updater().CheckForUpdatesAsync(true);
                    app.SetToast("最新バージョンを確認中...", 2.0f);
                }
                ImGui::MenuItem("起動時にアップデートを自動確認", nullptr, &s.auto_check_updates);
                ImGui::Separator();
                ImGui::TextDisabled("KomaView v%s", KOMA_APP_VERSION);
                ImGui::EndMenu();
            }

            if (app.Vfs().PageCount() > 0) {
                char buf[160]{};
                if (app.SecondaryPage() >= 0) {
                    snprintf(buf, sizeof(buf), " %d-%d / %d  [%.0f%%]",
                             app.CurrentPage() + 1, app.SecondaryPage() + 1, app.Vfs().PageCount(), v.zoom * 100.0f);
                } else {
                    snprintf(buf, sizeof(buf), " %d / %d  [%.0f%%]",
                             app.CurrentPage() + 1, app.Vfs().PageCount(), v.zoom * 100.0f);
                }
                ImGui::Separator();
                ImGui::TextUnformatted(buf);
            }

            // Right-aligned version label in the menu bar
            char ver_lbl[48]{};
            snprintf(ver_lbl, sizeof(ver_lbl), "v%s", KOMA_APP_VERSION);
            float ver_w = ImGui::CalcTextSize(ver_lbl).x;
            float right_pos = ImGui::GetWindowWidth() - ver_w - 14.0f;
            if (right_pos > ImGui::GetCursorPosX() + 12.0f) {
                ImGui::SetCursorPosX(right_pos);
                ImGui::TextDisabled("%s", ver_lbl);
            }
            ImGui::EndMainMenuBar();
        }
    }

    // Only reserve top layout space when menu bar is pinned (prevents image jitter on hover!)
    const float reserved_top_h = s.menu_always_visible ? menu_bar_h : 0.0f;
    const float left_w = s.show_sidebar ? 280.0f : 0.0f;
    const bool hover_bottom = (app.Vfs().PageCount() > 0 && io.MousePos.y > win_h - 135.0f && !v.loupe_active &&
                               s.toolbar_pos != ToolbarPosition::Bottom);
    const bool draw_filmstrip = (app.Vfs().PageCount() > 0) && (s.show_filmstrip || hover_bottom);
    const float bottom_h = s.show_filmstrip ? 132.0f : 0.0f;

    if (s.show_sidebar) {
        DrawSidebarPanel(app, menu_bar_h, left_w, win_h - menu_bar_h);
    }
    if (draw_filmstrip) {
        DrawFilmstripBar(app, left_w, win_h - 132.0f, win_w - left_w, 132.0f);
    }
    if (s.show_settings) {
        DrawSettingsOverlay(app, *this, hwnd);
    }

    // Left-edge keybind cheat-sheet overlay (K / F1 / ?)
    if (s.show_keybind_overlay) {
        DrawKeybindOverlay(app, win_w, win_h, left_w, menu_bar_h, draw_filmstrip);
    }

    // Floating auto-update notification / download progress banner
    DrawUpdateBanner(app, hwnd, win_w, menu_bar_h, left_w);

    // Sleek vector-icon shortcut toolbar (positioned at Top / Bottom / Left / Right)
    toolbar_.Draw(app, hwnd, is_fullscreen, menu_bar_h, left_w, draw_filmstrip, out_toggle_fullscreen);

    // Subtle always-on page & filename overlay pill
    DrawPageInfoOverlay(app, win_w, win_h, left_w, menu_bar_h, draw_filmstrip);

    // Before/After comparison slider overlay
    if (v.compare_enabled) {
        float cmp_y = menu_bar_h + (s.toolbar_pos == ToolbarPosition::Top ? 64.0f : 12.0f);
        ImGui::SetNextWindowPos(ImVec2(left_w + (win_w - left_w) * 0.5f - 160.0f, cmp_y), ImGuiCond_Always);
        ImGui::SetNextWindowBgAlpha(0.78f);
        ImGui::Begin("##CompareBar", nullptr,
                     ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove);
        ImGui::Text("元画像  <--");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(160.0f);
        ImGui::SliderFloat("##cmp", &v.compare_ratio, 0.05f, 0.95f, "");
        ImGui::SameLine();
        ImGui::Text("-->  AI超解像");
        ImGui::End();
    }

    // Minimal floating performance HUD
    if (s.show_hud) {
        auto up_st = app.Upscaler().GetStatus();
        float hud_y = (s.page_overlay_corner == OverlayCorner::TopRight && s.show_page_overlay)
                          ? (menu_bar_h + 44.0f)
                          : (menu_bar_h + 10.0f);
        float hud_x = (s.toolbar_pos == ToolbarPosition::Right && !s.toolbar_auto_hide)
                          ? (win_w - 72.0f)
                          : (win_w - 14.0f);
        ImGui::SetNextWindowPos(ImVec2(hud_x, hud_y), ImGuiCond_Always, ImVec2(1.0f, 0.0f));
        ImGui::SetNextWindowBgAlpha(0.55f);
        ImGui::Begin("##PerfHud", nullptr,
                     ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                     ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoInputs);
        ImGui::SetWindowFontScale(0.90f);
        ImGui::Text("FPS: %.0f | Decode: %.1f ms", io.Framerate, app.Prefetch().LastDecodeMs());
        ImGui::Text("Cache: CPU %zu MB / VRAM %zu MB",
                    app.Prefetch().CacheBytesUsed() / (1024 * 1024),
                    app.Textures() ? app.Textures()->ActiveVramBytes() / (1024 * 1024) : 0);
        if (s.upscale_enabled) {
            if (up_st.busy) {
                ImGui::TextColored(ImVec4(0.3f, 0.85f, 1.0f, 1.0f), "AI超解像中: Page %d (%d/%d tiles)",
                                   up_st.active_page + 1, up_st.completed_tiles, up_st.total_tiles);
            } else if (up_st.model_loaded) {
                ImGui::TextColored(ImVec4(0.4f, 1.0f, 0.55f, 1.0f), "AI超解像 ON (%ux | Last: %.0f ms)",
                                   up_st.scale_factor, up_st.last_ms);
            } else if (!up_st.last_error.empty()) {
                ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.4f, 1.0f), "AIエラー: %s", up_st.last_error.c_str());
            }
        }
        if (app.Vfs().WorkerRestartCount() > 0) {
            ImGui::TextColored(ImVec4(1.0f, 0.8f, 0.3f, 1.0f), "Worker自動復旧: %d回", app.Vfs().WorkerRestartCount());
        }
        ImGui::End();
    }

    // Subtle toast notification (e.g. when auto-advancing to next folder/archive)
    app.TickToast(io.DeltaTime);
    if (app.ToastRemainingSec() > 0.0f && !app.LastToastMessage().empty() && app.Vfs().PageCount() > 0) {
        float alpha = std::clamp(app.ToastRemainingSec() / 0.5f, 0.0f, 1.0f);
        float toast_y = menu_bar_h + (s.toolbar_pos == ToolbarPosition::Top ? 64.0f : 16.0f);
        ImGui::SetNextWindowPos(ImVec2(left_w + (win_w - left_w) * 0.5f, toast_y), ImGuiCond_Always, ImVec2(0.5f, 0.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 10.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(14.0f, 7.0f));
        ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.06f, 0.10f, 0.16f, 0.82f * alpha));
        ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.25f, 0.80f, 1.0f, 0.55f * alpha));
        ImGui::Begin("##ToastPill", nullptr,
                     ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                     ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav |
                     ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoSavedSettings);
        ImGui::TextColored(ImVec4(0.92f, 0.97f, 1.0f, alpha), "%s", app.LastToastMessage().c_str());
        ImGui::End();
        ImGui::PopStyleColor(2);
        ImGui::PopStyleVar(2);
    }

    // Empty state welcome prompt
    if (app.Vfs().PageCount() == 0 && !splash_.IsActive()) {
        ImGui::SetNextWindowPos(ImVec2(win_w * 0.5f, win_h * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
        ImGui::Begin("##Welcome", nullptr,
                     ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove);
        ImGui::Text("KomaView v%s — 高速・高安定・AI超解像 漫画ビューワー", KOMA_APP_VERSION);
        ImGui::Separator();
        ImGui::Text("フォルダ / PDF / ZIP / RAR / 7z（多段圧縮対応）を");
        ImGui::Text("このウィンドウにドラッグ＆ドロップしてください。");
        ImGui::TextDisabled("ヒント: K または F1 キーで画面左端にキーバインド一覧を表示できます");
        ImGui::Spacing();
        if (ImGui::Button("書庫 / PDF / 画像を開く (O)", ImVec2(230, 34))) app.OpenFileDialog(hwnd);
        ImGui::SameLine();
        if (ImGui::Button("フォルダを開く (Ctrl+O)", ImVec2(200, 34))) app.OpenFolderDialog(hwnd);

        // Quick-resume recent files on empty welcome screen
        auto recent = app.History().RecentFiles();
        if (!recent.empty()) {
            ImGui::Spacing();
            ImGui::Separator();
            ImGui::TextDisabled("最近開いたファイル (クリックで続きから再開):");
            size_t cnt = (std::min)(recent.size(), size_t(5));
            for (size_t i = 0; i < cnt; ++i) {
                const auto& e = recent[i];
                char lbl[384]{};
                if (e.total_pages > 0) {
                    snprintf(lbl, sizeof(lbl), "  %s  [%d / %d]##wel_%zu",
                             WideToUtf8(e.display_name).c_str(), e.page_index + 1, e.total_pages, i);
                } else {
                    snprintf(lbl, sizeof(lbl), "  %s##wel_%zu", WideToUtf8(e.display_name).c_str(), i);
                }
                if (ImGui::Selectable(lbl)) {
                    app.OpenPath(e.path);
                }
            }
        }
        if (!app.LastToastMessage().empty()) {
            ImGui::Spacing();
            ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.4f, 1.0f), "%s", app.LastToastMessage().c_str());
        }
        ImGui::End();
    }

    // Cinematic startup splash animation on top of everything
    splash_.Draw(io.DeltaTime);

    return ScreenRect{left_w, reserved_top_h, (std::max)(1.0f, win_w - left_w), (std::max)(1.0f, win_h - reserved_top_h - bottom_h)};
}

void UiManager::RenderUi(Dx12Context* dx12) {
    ImGui::Render();
    ImGui_ImplDX12_RenderDrawData(ImGui::GetDrawData(), dx12->CommandList());
}

bool UiManager::WantCaptureMouse() const {
    return initialized_ && ImGui::GetIO().WantCaptureMouse;
}

bool UiManager::WantCaptureKeyboard() const {
    return initialized_ && ImGui::GetIO().WantCaptureKeyboard;
}

} // namespace koma
