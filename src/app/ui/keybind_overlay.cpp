#include "app/ui/ui_manager.h"
#include "common/version.h"

#include <algorithm>
#include <imgui.h>

namespace koma {

namespace {

void DrawKeybindSectionHeader(const char* title) {
    ImGui::Spacing();
    ImGui::TextColored(ImVec4(0.35f, 0.85f, 1.00f, 0.96f), "%s", title);
    ImGui::Separator();
}

void DrawKeybindRow(const char* keys, const char* desc) {
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);

    // Draw subtle keycap badge behind the shortcut label
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImVec2 text_sz = ImGui::CalcTextSize(keys);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 pad(5.0f, 1.5f);
    dl->AddRectFilled(
        ImVec2(p.x - 1.0f, p.y - 0.5f),
        ImVec2(p.x + text_sz.x + pad.x * 2.0f, p.y + text_sz.y + pad.y * 2.0f - 1.0f),
        IM_COL32(34, 62, 92, 195), 4.0f);
    dl->AddRect(
        ImVec2(p.x - 1.0f, p.y - 0.5f),
        ImVec2(p.x + text_sz.x + pad.x * 2.0f, p.y + text_sz.y + pad.y * 2.0f - 1.0f),
        IM_COL32(82, 195, 245, 130), 4.0f, 0, 1.0f);

    ImGui::SetCursorScreenPos(ImVec2(p.x + pad.x, p.y + pad.y - 0.5f));
    ImGui::TextColored(ImVec4(0.88f, 0.96f, 1.00f, 1.0f), "%s", keys);

    ImGui::TableSetColumnIndex(1);
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 1.0f);
    ImGui::TextColored(ImVec4(0.86f, 0.90f, 0.95f, 0.95f), "%s", desc);
}

} // namespace

void DrawKeybindOverlay(AppController& app, float win_w, float win_h,
                        float sidebar_left_w, float menu_top_h, bool filmstrip_visible) {
    auto& s = app.Settings();
    if (!s.show_keybind_overlay) return;

    // Anchor cleanly along the left edge without colliding with sidebar or left-docked toolbar
    const float left_toolbar_offset = (s.toolbar_pos == ToolbarPosition::Left && !s.toolbar_auto_hide) ? 56.0f : 0.0f;
    const float top_toolbar_offset = (s.toolbar_pos == ToolbarPosition::Top && !s.toolbar_auto_hide) ? 54.0f : 0.0f;
    const float x = sidebar_left_w + left_toolbar_offset + 10.0f;
    const float y = menu_top_h + top_toolbar_offset + 10.0f;

    const float bottom_reserved = filmstrip_visible ? 148.0f : 44.0f;
    const float max_h = (std::max)(180.0f, win_h - y - bottom_reserved);
    const float panel_w = (std::min)(336.0f, (std::max)(240.0f, win_w - x - 20.0f));

    ImGui::SetNextWindowPos(ImVec2(x, y), ImGuiCond_Always, ImVec2(0.0f, 0.0f));
    ImGui::SetNextWindowSizeConstraints(ImVec2(panel_w, 120.0f), ImVec2(panel_w, max_h));

    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 8.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12.0f, 10.0f));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.05f, 0.07f, 0.11f, 0.88f));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.25f, 0.78f, 1.00f, 0.45f));

    ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove |
                             ImGuiWindowFlags_NoResize | ImGuiWindowFlags_AlwaysAutoResize |
                             ImGuiWindowFlags_NoSavedSettings;

    if (ImGui::Begin("##KeybindOverlay", nullptr, flags)) {
        ImGui::SetWindowFontScale(0.90f);

        // Header row with title, version badge, and close button
        ImGui::TextColored(ImVec4(0.95f, 0.98f, 1.0f, 1.0f), "キーバインド一覧");
        ImGui::SameLine();
        ImGui::TextDisabled("v%s", KOMA_APP_VERSION);

        float close_btn_w = 24.0f;
        ImGui::SameLine(ImGui::GetWindowContentRegionMax().x - close_btn_w);
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.24f, 0.32f, 0.65f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.80f, 0.25f, 0.30f, 0.85f));
        if (ImGui::SmallButton("x##close_kb")) {
            s.show_keybind_overlay = false;
        }
        ImGui::PopStyleColor(2);

        const bool rtl = s.right_to_left;
        const ImGuiTableFlags tbl_flags = ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_PadOuterX;

        DrawKeybindSectionHeader("ページ移動");
        if (ImGui::BeginTable("##kb_nav", 2, tbl_flags)) {
            ImGui::TableSetupColumn("k", ImGuiTableColumnFlags_WidthFixed, 122.0f);
            ImGui::TableSetupColumn("d", ImGuiTableColumnFlags_WidthStretch);
            DrawKeybindRow("← / A", rtl ? "次のページ (右綴じ)" : "前のページ (左綴じ)");
            DrawKeybindRow("→ / D", rtl ? "前のページ (右綴じ)" : "次のページ (左綴じ)");
            DrawKeybindRow("Space / PgDn", "次のページ");
            DrawKeybindRow("Back / PgUp", "前のページ");
            DrawKeybindRow("Home / End", "先頭 / 末尾ページ");
            DrawKeybindRow("ホイール / クリック", "ページ送り (左右クリック)");
            ImGui::EndTable();
        }

        DrawKeybindSectionHeader("書庫・フォルダ");
        if (ImGui::BeginTable("##kb_file", 2, tbl_flags)) {
            ImGui::TableSetupColumn("k", ImGuiTableColumnFlags_WidthFixed, 122.0f);
            ImGui::TableSetupColumn("d", ImGuiTableColumnFlags_WidthStretch);
            DrawKeybindRow("O", "書庫 / PDF / 画像を開く");
            DrawKeybindRow("Ctrl + O", "フォルダを開く");
            DrawKeybindRow("] / Ctrl+PgDn", "次のフォルダ / 書庫へ");
            DrawKeybindRow("[ / Ctrl+PgUp", "前のフォルダ / 書庫へ");
            ImGui::EndTable();
        }

        DrawKeybindSectionHeader("表示・ズーム");
        if (ImGui::BeginTable("##kb_view", 2, tbl_flags)) {
            ImGui::TableSetupColumn("k", ImGuiTableColumnFlags_WidthFixed, 122.0f);
            ImGui::TableSetupColumn("d", ImGuiTableColumnFlags_WidthStretch);
            DrawKeybindRow("M", "見開き表示 ON/OFF");
            DrawKeybindRow("Shift + ←/→", "見開き 1 ページずらし");
            DrawKeybindRow("1 / 2 / 3 / 4", "窓 / 幅 / 高 / 原寸フィット");
            DrawKeybindRow("+ / - / Ctrl+輪", "拡大 / 縮小");
            DrawKeybindRow("0", "ズームリセット");
            DrawKeybindRow("L / 右ドラッグ", "ルーペ拡大鏡");
            DrawKeybindRow("F11 / Esc", "フルスクリーン切替 / 解除");
            ImGui::EndTable();
        }

        DrawKeybindSectionHeader("AI超解像・UI");
        if (ImGui::BeginTable("##kb_ui", 2, tbl_flags)) {
            ImGui::TableSetupColumn("k", ImGuiTableColumnFlags_WidthFixed, 122.0f);
            ImGui::TableSetupColumn("d", ImGuiTableColumnFlags_WidthStretch);
            DrawKeybindRow("U", "AI超解像 ON/OFF");
            DrawKeybindRow("C", "Before / After 比較バー");
            DrawKeybindRow("S", "設定パネル");
            DrawKeybindRow("Tab", "サイドバー (ツリー)");
            DrawKeybindRow("B", "サムネイルバー固定");
            DrawKeybindRow("I", "ページ / ファイル名表示");
            DrawKeybindRow("H", "パフォーマンス HUD");
            DrawKeybindRow("K / F1 / ?", "このキーバインド一覧");
            ImGui::EndTable();
        }

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::TextDisabled("K / F1 / Esc で閉じる");
    }
    ImGui::End();

    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar(2);
}

} // namespace koma
