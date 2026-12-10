#include "app/ui/icon_toolbar.h"

#include <algorithm>
#include <cmath>
#include <imgui.h>

namespace koma {

namespace {

enum class IconKind {
    OpenFile,
    Spread,
    RtlOrder,
    SpreadShift,
    FitCycle,
    AiUpscale,
    CompareSplit,
    Loupe,
    Sidebar,
    Filmstrip,
    Settings,
    Fullscreen
};

void DrawVectorIcon(ImDrawList* dl, IconKind kind, ImVec2 c, float s, ImU32 col) {
    const float t = 1.6f;
    switch (kind) {
        case IconKind::OpenFile: {
            // Folder outline
            dl->AddRect(ImVec2(c.x - s, c.y - s * 0.55f), ImVec2(c.x + s, c.y + s * 0.78f), col, 2.0f, 0, t);
            dl->AddLine(ImVec2(c.x - s, c.y - s * 0.55f), ImVec2(c.x - s * 0.25f, c.y - s * 0.55f), col, t);
            dl->AddLine(ImVec2(c.x - s * 0.85f, c.y - s * 0.82f), ImVec2(c.x - s * 0.20f, c.y - s * 0.82f), col, t);
            dl->AddLine(ImVec2(c.x - s * 0.20f, c.y - s * 0.82f), ImVec2(c.x, c.y - s * 0.55f), col, t);
            break;
        }
        case IconKind::Spread: {
            // Open double-page book
            dl->AddRect(ImVec2(c.x - s, c.y - s * 0.75f), ImVec2(c.x, c.y + s * 0.75f), col, 1.5f, 0, t);
            dl->AddRect(ImVec2(c.x, c.y - s * 0.75f), ImVec2(c.x + s, c.y + s * 0.75f), col, 1.5f, 0, t);
            break;
        }
        case IconKind::RtlOrder: {
            // Left-pointing manga reading direction arrow inside page
            dl->AddLine(ImVec2(c.x + s * 0.85f, c.y), ImVec2(c.x - s * 0.85f, c.y), col, t + 0.2f);
            dl->AddLine(ImVec2(c.x - s * 0.85f, c.y), ImVec2(c.x - s * 0.25f, c.y - s * 0.55f), col, t + 0.2f);
            dl->AddLine(ImVec2(c.x - s * 0.85f, c.y), ImVec2(c.x - s * 0.25f, c.y + s * 0.55f), col, t + 0.2f);
            dl->AddLine(ImVec2(c.x + s * 0.85f, c.y - s * 0.65f), ImVec2(c.x + s * 0.85f, c.y + s * 0.65f), col, t);
            break;
        }
        case IconKind::SpreadShift: {
            // Offset double rectangles
            dl->AddRect(ImVec2(c.x - s * 0.95f, c.y - s * 0.75f), ImVec2(c.x + s * 0.15f, c.y + s * 0.45f), col, 1.5f, 0, t);
            dl->AddRect(ImVec2(c.x - s * 0.15f, c.y - s * 0.45f), ImVec2(c.x + s * 0.95f, c.y + s * 0.75f), col, 1.5f, 0, t);
            break;
        }
        case IconKind::FitCycle: {
            // Four inward/outward frame corners
            float k = s * 0.85f;
            float l = s * 0.42f;
            dl->AddLine(ImVec2(c.x - k, c.y - k), ImVec2(c.x - k + l, c.y - k), col, t);
            dl->AddLine(ImVec2(c.x - k, c.y - k), ImVec2(c.x - k, c.y - k + l), col, t);
            dl->AddLine(ImVec2(c.x + k, c.y - k), ImVec2(c.x + k - l, c.y - k), col, t);
            dl->AddLine(ImVec2(c.x + k, c.y - k), ImVec2(c.x + k, c.y - k + l), col, t);
            dl->AddLine(ImVec2(c.x - k, c.y + k), ImVec2(c.x - k + l, c.y + k), col, t);
            dl->AddLine(ImVec2(c.x - k, c.y + k), ImVec2(c.x - k, c.y + k - l), col, t);
            dl->AddLine(ImVec2(c.x + k, c.y + k), ImVec2(c.x + k - l, c.y + k), col, t);
            dl->AddLine(ImVec2(c.x + k, c.y + k), ImVec2(c.x + k, c.y + k - l), col, t);
            dl->AddRect(ImVec2(c.x - s * 0.3f, c.y - s * 0.3f), ImVec2(c.x + s * 0.3f, c.y + s * 0.3f), col, 0.0f, 0, t);
            break;
        }
        case IconKind::AiUpscale: {
            // 4-point sparkle + mini sparkle
            ImVec2 pts[8] = {
                {c.x, c.y - s}, {c.x + s * 0.25f, c.y - s * 0.25f},
                {c.x + s, c.y}, {c.x + s * 0.25f, c.y + s * 0.25f},
                {c.x, c.y + s}, {c.x - s * 0.25f, c.y + s * 0.25f},
                {c.x - s, c.y}, {c.x - s * 0.25f, c.y - s * 0.25f}
            };
            dl->AddPolyline(pts, 8, col, ImDrawFlags_Closed, t);
            // Small secondary star top-right
            ImVec2 m(c.x + s * 0.72f, c.y - s * 0.72f);
            float ms = s * 0.28f;
            dl->AddLine(ImVec2(m.x - ms, m.y), ImVec2(m.x + ms, m.y), col, 1.3f);
            dl->AddLine(ImVec2(m.x, m.y - ms), ImVec2(m.x, m.y + ms), col, 1.3f);
            break;
        }
        case IconKind::CompareSplit: {
            dl->AddRect(ImVec2(c.x - s, c.y - s * 0.78f), ImVec2(c.x + s, c.y + s * 0.78f), col, 2.0f, 0, t);
            dl->AddLine(ImVec2(c.x, c.y - s * 0.98f), ImVec2(c.x, c.y + s * 0.98f), col, t + 0.4f);
            dl->AddRectFilled(ImVec2(c.x + 1.0f, c.y - s * 0.72f), ImVec2(c.x + s - 1.0f, c.y + s * 0.72f),
                              (col & 0x00FFFFFF) | 0x35000000);
            break;
        }
        case IconKind::Loupe: {
            ImVec2 lc(c.x - s * 0.18f, c.y - s * 0.18f);
            dl->AddCircle(lc, s * 0.62f, col, 20, t);
            dl->AddLine(ImVec2(lc.x + s * 0.45f, lc.y + s * 0.45f), ImVec2(c.x + s * 0.95f, c.y + s * 0.95f), col, t + 0.5f);
            break;
        }
        case IconKind::Sidebar: {
            dl->AddRect(ImVec2(c.x - s, c.y - s * 0.78f), ImVec2(c.x + s, c.y + s * 0.78f), col, 2.0f, 0, t);
            dl->AddLine(ImVec2(c.x - s * 0.35f, c.y - s * 0.78f), ImVec2(c.x - s * 0.35f, c.y + s * 0.78f), col, t);
            break;
        }
        case IconKind::Filmstrip: {
            dl->AddRect(ImVec2(c.x - s, c.y - s * 0.72f), ImVec2(c.x + s, c.y + s * 0.72f), col, 2.0f, 0, t);
            dl->AddLine(ImVec2(c.x - s * 0.33f, c.y - s * 0.72f), ImVec2(c.x - s * 0.33f, c.y + s * 0.72f), col, t);
            dl->AddLine(ImVec2(c.x + s * 0.33f, c.y - s * 0.72f), ImVec2(c.x + s * 0.33f, c.y + s * 0.72f), col, t);
            break;
        }
        case IconKind::Settings: {
            dl->AddCircle(c, s * 0.36f, col, 16, t);
            for (int i = 0; i < 6; ++i) {
                float a = i * (3.14159265f / 3.0f);
                ImVec2 p0(c.x + std::cos(a) * s * 0.55f, c.y + std::sin(a) * s * 0.55f);
                ImVec2 p1(c.x + std::cos(a) * s * 0.92f, c.y + std::sin(a) * s * 0.92f);
                dl->AddLine(p0, p1, col, t + 0.2f);
            }
            break;
        }
        case IconKind::Fullscreen: {
            float k = s * 0.85f;
            float l = s * 0.45f;
            dl->AddLine(ImVec2(c.x - k, c.y - k), ImVec2(c.x - k + l, c.y - k), col, t);
            dl->AddLine(ImVec2(c.x - k, c.y - k), ImVec2(c.x - k, c.y - k + l), col, t);
            dl->AddLine(ImVec2(c.x + k, c.y - k), ImVec2(c.x + k - l, c.y - k), col, t);
            dl->AddLine(ImVec2(c.x + k, c.y - k), ImVec2(c.x + k, c.y - k + l), col, t);
            dl->AddLine(ImVec2(c.x - k, c.y + k), ImVec2(c.x - k + l, c.y + k), col, t);
            dl->AddLine(ImVec2(c.x - k, c.y + k), ImVec2(c.x - k, c.y + k - l), col, t);
            dl->AddLine(ImVec2(c.x + k, c.y + k), ImVec2(c.x + k - l, c.y + k), col, t);
            dl->AddLine(ImVec2(c.x + k, c.y + k), ImVec2(c.x + k, c.y + k - l), col, t);
            break;
        }
    }
}

bool IconButton(const char* id, IconKind kind, bool active, bool pulsing, const char* tooltip) {
    constexpr float kBtnSize = 34.0f;
    ImVec2 p = ImGui::GetCursorScreenPos();
    bool clicked = ImGui::InvisibleButton(id, ImVec2(kBtnSize, kBtnSize));
    bool hovered = ImGui::IsItemHovered();

    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 p_max(p.x + kBtnSize, p.y + kBtnSize);
    ImVec2 center(p.x + kBtnSize * 0.5f, p.y + kBtnSize * 0.5f);

    if (active) {
        float pulse = pulsing ? (0.55f + 0.45f * std::sin(static_cast<float>(ImGui::GetTime()) * 6.0f)) : 1.0f;
        ImU32 bg = ImGui::ColorConvertFloat4ToU32(ImVec4(0.10f, 0.52f, 0.78f, 0.34f * pulse + 0.14f));
        ImU32 brd = ImGui::ColorConvertFloat4ToU32(ImVec4(0.28f, 0.80f, 1.00f, 0.70f * pulse + 0.20f));
        dl->AddRectFilled(p, p_max, bg, 8.0f);
        dl->AddRect(p, p_max, brd, 8.0f, 0, 1.2f);
    } else if (hovered) {
        dl->AddRectFilled(p, p_max, IM_COL32(255, 255, 255, 28), 8.0f);
    }

    ImU32 icon_col = active
                         ? IM_COL32(95, 220, 255, 255)
                         : (hovered ? IM_COL32(245, 250, 255, 255) : IM_COL32(195, 206, 222, 230));
    DrawVectorIcon(dl, kind, center, 8.5f, icon_col);

    if (hovered && tooltip) {
        ImGui::SetTooltip("%s", tooltip);
    }
    return clicked;
}

} // namespace

ToolbarLayoutMargins IconToolbar::Draw(AppController& app, HWND hwnd, bool is_fullscreen,
                                       float menu_top_h, float sidebar_left_w, bool filmstrip_visible,
                                       bool& out_toggle_fullscreen) {
    ToolbarLayoutMargins margins{};
    auto& s = app.Settings();
    auto& v = app.ViewState();

    if (s.toolbar_pos == ToolbarPosition::Hidden) {
        return margins;
    }

    ImGuiIO& io = ImGui::GetIO();
    const float win_w = io.DisplaySize.x;
    const float win_h = io.DisplaySize.y;
    const bool horizontal = (s.toolbar_pos == ToolbarPosition::Top || s.toolbar_pos == ToolbarPosition::Bottom);

    constexpr int kNumButtons = 12;
    constexpr float kBtn = 34.0f;
    constexpr float kGap = 4.0f;
    constexpr float kPad = 8.0f;
    const float long_side = kNumButtons * kBtn + (kNumButtons - 1) * kGap + kPad * 2.0f;
    const float short_side = kBtn + kPad * 2.0f;

    ImVec2 bar_size = horizontal ? ImVec2(long_side, short_side) : ImVec2(short_side, long_side);
    ImVec2 bar_pos{};

    const float avail_x0 = sidebar_left_w;
    const float avail_w = (std::max)(1.0f, win_w - sidebar_left_w);
    const float bottom_offset = filmstrip_visible ? 142.0f : 14.0f;

    switch (s.toolbar_pos) {
        case ToolbarPosition::Top:
            bar_pos = ImVec2(avail_x0 + (avail_w - bar_size.x) * 0.5f, menu_top_h + 10.0f);
            break;
        case ToolbarPosition::Bottom:
            bar_pos = ImVec2(avail_x0 + (avail_w - bar_size.x) * 0.5f, win_h - bar_size.y - bottom_offset);
            break;
        case ToolbarPosition::Left:
            bar_pos = ImVec2(sidebar_left_w + 12.0f, menu_top_h + (win_h - menu_top_h - bar_size.y) * 0.5f);
            break;
        case ToolbarPosition::Right:
            bar_pos = ImVec2(win_w - bar_size.x - 12.0f, menu_top_h + (win_h - menu_top_h - bar_size.y) * 0.5f);
            break;
        default:
            return margins;
    }

    // Auto-hide hover detection with smooth hysteresis
    if (s.toolbar_auto_hide) {
        bool near_edge = false;
        switch (s.toolbar_pos) {
            case ToolbarPosition::Top:    near_edge = (io.MousePos.y < menu_top_h + 72.0f); break;
            case ToolbarPosition::Bottom: near_edge = (io.MousePos.y > win_h - 86.0f); break;
            case ToolbarPosition::Left:   near_edge = (io.MousePos.x >= sidebar_left_w && io.MousePos.x < sidebar_left_w + 76.0f); break;
            case ToolbarPosition::Right:  near_edge = (io.MousePos.x > win_w - 76.0f); break;
            default: break;
        }
        bool popup_open = ImGui::IsPopupOpen("##ToolbarContext", ImGuiPopupFlags_None);
        if (near_edge || popup_open) {
            hover_hold_timer_ = 0.45f;
        } else {
            hover_hold_timer_ = (std::max)(0.0f, hover_hold_timer_ - io.DeltaTime);
        }
        if (hover_hold_timer_ <= 0.0f) {
            return margins;
        }
    }

    ImGui::SetNextWindowPos(bar_pos, ImGuiCond_Always);
    ImGui::SetNextWindowSize(bar_size, ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 14.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(kPad, kPad));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(kGap, kGap));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.07f, 0.09f, 0.12f, 0.84f));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.32f, 0.42f, 0.56f, 0.38f));

    ImGui::Begin("##IconToolbar", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize |
                 ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing);

    auto place_next = [&]() {
        if (horizontal) ImGui::SameLine();
    };

    auto up_st = app.Upscaler().GetStatus();

    if (IconButton("##tb_open", IconKind::OpenFile, false, false, "ファイル / 書庫を開く (O)")) {
        app.OpenFileDialog(hwnd);
    }
    place_next();
    if (IconButton("##tb_spread", IconKind::Spread, s.spread_mode, false, "見開き / 単ページ切替 (M)")) {
        s.spread_mode = !s.spread_mode;
    }
    place_next();
    if (IconButton("##tb_rtl", IconKind::RtlOrder, s.right_to_left, false, s.right_to_left ? "綴じ方向: 右綴じ (クリックで左綴じへ)" : "綴じ方向: 左綴じ (クリックで右綴じへ)")) {
        s.right_to_left = !s.right_to_left;
    }
    place_next();
    if (IconButton("##tb_shift", IconKind::SpreadShift, s.spread_shift, false, "見開き1ページずらし (Shift+←/→)")) {
        app.ToggleSpreadShift();
    }
    place_next();
    const char* fit_names[] = {"ウィンドウ合わせ", "幅合わせ", "高さ合わせ", "原寸表示"};
    char fit_tip[64]{};
    snprintf(fit_tip, sizeof(fit_tip), "フィット切替 [現在: %s] (1-4)", fit_names[static_cast<int>(s.fit_mode) % 4]);
    if (IconButton("##tb_fit", IconKind::FitCycle, s.fit_mode != FitMode::FitWindow, false, fit_tip)) {
        s.fit_mode = static_cast<FitMode>((static_cast<int>(s.fit_mode) + 1) % 4);
        app.ResetZoom();
    }
    place_next();
    if (IconButton("##tb_ai", IconKind::AiUpscale, s.upscale_enabled, up_st.busy, "DirectML AI超解像 ON/OFF (U)")) {
        s.upscale_enabled = !s.upscale_enabled;
        app.ApplyUpscalerSettings();
    }
    place_next();
    if (IconButton("##tb_cmp", IconKind::CompareSplit, v.compare_enabled, false, "Before / After 比較バー (C)")) {
        v.compare_enabled = !v.compare_enabled;
    }
    place_next();
    if (IconButton("##tb_loupe", IconKind::Loupe, v.loupe_active, false, "ルーペ拡大鏡 ON/OFF (L / 右クリック長押し)")) {
        v.loupe_active = !v.loupe_active;
    }
    place_next();
    if (IconButton("##tb_side", IconKind::Sidebar, s.show_sidebar, false, "フォルダ / 書庫ツリー (Tab)")) {
        s.show_sidebar = !s.show_sidebar;
    }
    place_next();
    if (IconButton("##tb_film", IconKind::Filmstrip, s.show_filmstrip, false, "サムネイルバー固定 (B)")) {
        s.show_filmstrip = !s.show_filmstrip;
    }
    place_next();
    if (IconButton("##tb_cfg", IconKind::Settings, s.show_settings, false, "AI超解像・画質・配置設定 (S)")) {
        s.show_settings = !s.show_settings;
    }
    place_next();
    if (IconButton("##tb_fs", IconKind::Fullscreen, is_fullscreen, false, "フルスクリーン切替 (F11)")) {
        out_toggle_fullscreen = true;
    }

    // Right-click on toolbar lets user relocate it immediately
    if (ImGui::BeginPopupContextWindow("##ToolbarContext")) {
        ImGui::TextDisabled("ツールバー配置場所");
        ImGui::Separator();
        if (ImGui::MenuItem("上部 (Top)", nullptr, s.toolbar_pos == ToolbarPosition::Top)) s.toolbar_pos = ToolbarPosition::Top;
        if (ImGui::MenuItem("下部 (Bottom)", nullptr, s.toolbar_pos == ToolbarPosition::Bottom)) s.toolbar_pos = ToolbarPosition::Bottom;
        if (ImGui::MenuItem("左側 (Left)", nullptr, s.toolbar_pos == ToolbarPosition::Left)) s.toolbar_pos = ToolbarPosition::Left;
        if (ImGui::MenuItem("右側 (Right)", nullptr, s.toolbar_pos == ToolbarPosition::Right)) s.toolbar_pos = ToolbarPosition::Right;
        if (ImGui::MenuItem("非表示 (Hidden)", nullptr, s.toolbar_pos == ToolbarPosition::Hidden)) s.toolbar_pos = ToolbarPosition::Hidden;
        ImGui::Separator();
        ImGui::MenuItem("ホバー時のみ表示 (自動隠蔽)", nullptr, &s.toolbar_auto_hide);
        ImGui::EndPopup();
    }

    ImGui::End();
    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar(3);

    return margins;
}

} // namespace koma
