#include "app/ui/ui_manager.h"
#include "common/logger.h"
#include "common/version.h"
#include "common/vfs_types.h"

#include <algorithm>
#include <imgui.h>
#include <shellapi.h>

namespace koma {

void DrawSettingsOverlay(AppController& app, UiManager& ui, HWND hwnd) {
    auto& s = app.Settings();
    auto& v = app.ViewState();

    ImGui::SetNextWindowSize(ImVec2(420.0f, 560.0f), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("AI超解像・画質・パフォーマンス設定 (S)", &s.show_settings)) {
        ImGui::End();
        return;
    }

    // 1. Hardware Profile Presets
    if (ImGui::CollapsingHeader("ハードウェア・プロファイル", ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::Text("描画GPU: %s (%llu MB VRAM)",
                    WideToUtf8(app.Dx12()->ActiveAdapter().name).c_str(),
                    app.Dx12()->ActiveAdapter().dedicated_vram_mb);
        if (ImGui::Button("ハイエンドGPU (RTX 5070 12GB 向け)")) {
            app.ApplyProfilePreset(GpuProfile::HighEnd);
        }
        ImGui::SameLine();
        if (ImGui::Button("ノートPC / 内蔵GPU 向け")) {
            app.ApplyProfilePreset(GpuProfile::LaptopEco);
        }
    }

    // 2. DirectML AI Super-Resolution
    if (ImGui::CollapsingHeader("DirectML AI超解像 (古いスキャン漫画向け)", ImGuiTreeNodeFlags_DefaultOpen)) {
        bool changed = false;
        if (ImGui::Checkbox("AI超解像を有効にする (U)", &s.upscale_enabled)) {
            changed = true;
        }
        ImGui::SameLine();
        ImGui::Checkbox("Before/After比較 (C)", &v.compare_enabled);

        // GPU Adapter selector for DirectML
        const auto& adapters = app.Dx12()->AllAdapters();
        if (!adapters.empty()) {
            std::string cur_gpu_label = "GPU未選択";
            for (const auto& a : adapters) {
                if (static_cast<int>(a.adapter_index) == s.upscale_gpu_index) {
                    cur_gpu_label = "[" + std::to_string(a.adapter_index) + "] " + WideToUtf8(a.name) +
                                    " (" + std::to_string(a.dedicated_vram_mb) + " MB)";
                    break;
                }
            }
            if (ImGui::BeginCombo("推論GPU (DirectML)", cur_gpu_label.c_str())) {
                for (const auto& a : adapters) {
                    std::string item = "[" + std::to_string(a.adapter_index) + "] " + WideToUtf8(a.name) +
                                       " (" + std::to_string(a.dedicated_vram_mb) + " MB)";
                    bool selected = (static_cast<int>(a.adapter_index) == s.upscale_gpu_index);
                    if (ImGui::Selectable(item.c_str(), selected)) {
                        s.upscale_gpu_index = static_cast<int>(a.adapter_index);
                        changed = true;
                    }
                }
                ImGui::EndCombo();
            }
        }

        // Model selector
        const auto& models = app.AvailableModels();
        std::string cur_model_name = s.upscale_model_path.empty() ? "(モデル未選択)" : "";
        for (const auto& m : models) {
            if (m.path == s.upscale_model_path) {
                cur_model_name = WideToUtf8(m.filename);
                break;
            }
        }
        if (ImGui::BeginCombo("ONNXモデル", cur_model_name.c_str())) {
            for (const auto& m : models) {
                std::string name = WideToUtf8(m.filename);
                bool selected = (m.path == s.upscale_model_path);
                if (ImGui::Selectable(name.c_str(), selected)) {
                    s.upscale_model_path = m.path;
                    changed = true;
                }
            }
            ImGui::EndCombo();
        }
        if (ImGui::Button("モデル一覧を再スキャン")) {
            app.RefreshModels();
        }

        const int tile_options[] = {256, 384, 512, 768};
        int tile_idx = 2;
        for (int i = 0; i < 4; ++i) {
            if (static_cast<uint32_t>(tile_options[i]) == s.upscale_tile_size) tile_idx = i;
        }
        const char* tile_labels[] = {"256px (ノートPC/省VRAM)", "384px (バランス)", "512px (RTX 5070 推奨)", "768px (大容量VRAM)"};
        if (ImGui::Combo("タイルサイズ", &tile_idx, tile_labels, 4)) {
            s.upscale_tile_size = static_cast<uint32_t>(tile_options[tile_idx]);
            changed = true;
        }
        if (ImGui::SliderInt("AI先読みページ数", &s.upscale_prefetch_pages, 0, 8)) {
            changed = true;
        }

        if (changed) {
            app.ApplyUpscalerSettings();
        }
    }

    // 3. Aged Manga Scan Real-Time Shader Adjustments
    if (ImGui::CollapsingHeader("古いスキャン漫画・リアルタイム画質補正", ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::SliderFloat("紙の黄ばみ除去", &s.color.deyellow, 0.0f, 1.0f, "%.2f");
        ImGui::SliderFloat("黒レベル (墨の締まり)", &s.color.black_point, 0.0f, 0.35f, "%.2f");
        ImGui::SliderFloat("白レベル (紙の白さ)", &s.color.white_point, 0.65f, 1.0f, "%.2f");
        ImGui::SliderFloat("ガンマ", &s.color.gamma, 0.5f, 2.0f, "%.2f");
        ImGui::SliderFloat("モノクロ化 (色ノイズ除去)", &s.color.grayscale, 0.0f, 1.0f, "%.2f");
        ImGui::SliderFloat("シャープネス", &s.color.sharpness, 0.0f, 1.0f, "%.2f");

        if (ImGui::Button("古本スキャン自動補正プリセット")) {
            s.color.deyellow = 0.65f;
            s.color.black_point = 0.06f;
            s.color.white_point = 0.93f;
            s.color.gamma = 1.05f;
            s.color.grayscale = 0.0f;
            s.color.sharpness = 0.20f;
        }
        ImGui::SameLine();
        if (ImGui::Button("補正リセット")) {
            s.color = ColorAdjustSettings{};
        }
    }

    // 4. UI, Toolbar, Overlay & Startup Splash
    if (ImGui::CollapsingHeader("UI・ツールバー・オーバーレイ・起動演出", ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::Checkbox("メニューバーを常に表示", &s.menu_always_visible);

        int tb_pos = static_cast<int>(s.toolbar_pos);
        const char* tb_labels[] = {"上部 (Top)", "下部 (Bottom)", "左側 (Left)", "右側 (Right)", "非表示 (Hidden)"};
        if (ImGui::Combo("アイコンツールバー配置", &tb_pos, tb_labels, 5)) {
            s.toolbar_pos = static_cast<ToolbarPosition>(tb_pos);
        }
        ImGui::Checkbox("ツールバーをホバー時のみ表示", &s.toolbar_auto_hide);

        ImGui::Separator();
        ImGui::Checkbox("ページ / ファイル名を常に小さく表示 (I)", &s.show_page_overlay);
        int corner = static_cast<int>(s.page_overlay_corner);
        const char* corner_labels[] = {"左下 (デフォルト)", "右下", "左上", "右上"};
        if (ImGui::Combo("ページ / ファイル名表示位置", &corner, corner_labels, 4)) {
            s.page_overlay_corner = static_cast<OverlayCorner>(corner);
        }

        ImGui::Separator();
        ImGui::Checkbox("フォルダ/書庫の最後まで見たら次へ自動移動", &s.auto_next_folder);
        ImGui::Checkbox("ファイル別に前回の閲覧位置から自動再開する", &s.remember_page_per_file);
        ImGui::Checkbox("起動時スプラッシュ演出を有効にする", &s.show_splash);
        ImGui::SameLine();
        if (ImGui::Button("スプラッシュ再生テスト")) {
            ui.StartSplash(WideToUtf8(app.Dx12()->ActiveAdapter().name), true);
        }
    }

    // 5. History & Bookmarks
    if (ImGui::CollapsingHeader("履歴・閲覧位置の管理")) {
        ImGui::Text("保存済み閲覧位置: %zu 件 / ファイル履歴: %zu 件 / フォルダ履歴: %zu 件",
                    app.History().SavedPositionCount(),
                    app.History().RecentFiles().size(),
                    app.History().RecentFolders().size());
        if (ImGui::Button("ファイル履歴クリア")) {
            app.History().ClearFileHistory();
            app.History().Save();
        }
        ImGui::SameLine();
        if (ImGui::Button("フォルダ履歴クリア")) {
            app.History().ClearFolderHistory();
            app.History().Save();
        }
        ImGui::SameLine();
        if (ImGui::Button("全閲覧位置リセット")) {
            app.History().ClearAllPositions();
            app.History().Save();
        }
    }

    // 6. Diagnostics & Logs
    if (ImGui::CollapsingHeader("ログ・診断情報", ImGuiTreeNodeFlags_DefaultOpen)) {
        if (ImGui::Checkbox("デバッグログ出力を有効にする (ON/OFF)", &s.enable_logging)) {
            app.ApplyLoggingSetting();
        }
        ImGui::TextDisabled("※OFF時も万が一のクラッシュ時は .dmp を自動保存します");
        ImGui::TextWrapped("ログ出力先: %s", WideToUtf8(Logger::GetLogFilePath()).c_str());
        if (ImGui::Button("ログフォルダを開く")) {
            ShellExecuteW(nullptr, L"open", Logger::GetLogDirectory().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        }
    }

    // 7. Version & Auto-Update (Inno Setup)
    if (ImGui::CollapsingHeader("バージョン情報・自動アップデート", ImGuiTreeNodeFlags_DefaultOpen)) {
        auto snap = app.Updater().GetSnapshot();
        ImGui::Text("現在のバージョン: v%s (%s)",
                    snap.current_version.c_str(),
                    snap.is_installed_via_inno ? "Inno Setup インストーラ版" : "ポータブル版");
        ImGui::Checkbox("起動時に最新バージョンを自動確認する", &s.auto_check_updates);

        bool busy = (snap.state == UpdateState::Checking || snap.state == UpdateState::Downloading);
        if (busy) ImGui::BeginDisabled();
        if (ImGui::Button("今すぐアップデートを確認")) {
            app.Updater().CheckForUpdatesAsync(true);
        }
        if (busy) ImGui::EndDisabled();

        if (!snap.status_message.empty()) {
            ImVec4 col = ImVec4(0.82f, 0.88f, 0.95f, 1.0f);
            if (snap.state == UpdateState::UpdateAvailable) col = ImVec4(0.35f, 0.88f, 1.0f, 1.0f);
            else if (snap.state == UpdateState::ReadyToInstall || snap.state == UpdateState::UpToDate) col = ImVec4(0.45f, 1.0f, 0.60f, 1.0f);
            else if (snap.state == UpdateState::Error) col = ImVec4(1.0f, 0.45f, 0.45f, 1.0f);
            ImGui::TextColored(col, "%s", snap.status_message.c_str());
        }

        if (snap.state == UpdateState::UpdateAvailable) {
            if (!snap.asset_url.empty()) {
                if (ImGui::Button("ダウンロードして更新 (Inno Setup)")) {
                    app.Updater().StartDownloadAsync();
                }
                ImGui::SameLine();
            }
            if (!snap.html_url.empty()) {
                if (ImGui::Button("GitHub リリースを開く")) {
                    ShellExecuteW(nullptr, L"open", Utf8ToWide(snap.html_url).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                }
            }
        } else if (snap.state == UpdateState::Downloading) {
            float frac = (snap.total_bytes > 0)
                             ? static_cast<float>(static_cast<double>(snap.downloaded_bytes) / static_cast<double>(snap.total_bytes))
                             : 0.0f;
            ImGui::ProgressBar(std::clamp(frac, 0.0f, 1.0f), ImVec2(-1.0f, 0.0f));
            if (ImGui::Button("ダウンロードをキャンセル")) {
                app.Updater().CancelDownload();
            }
        } else if (snap.state == UpdateState::ReadyToInstall) {
            if (ImGui::Button("再起動してアップデートを適用")) {
                std::string err;
                if (!app.Updater().LaunchUpdateAndRequestExit(hwnd, err)) {
                    app.SetToast("更新適用エラー: " + err, 3.5f);
                }
            }
        }
    }

    ImGui::End();
}

} // namespace koma
