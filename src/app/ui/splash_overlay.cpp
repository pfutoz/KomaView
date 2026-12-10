#include "app/ui/splash_overlay.h"

#include <algorithm>
#include <cmath>
#include <imgui.h>

namespace koma {

namespace {
float EaseOutCubic(float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    float inv = 1.0f - t;
    return 1.0f - inv * inv * inv;
}
float EaseInOutQuad(float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    return t < 0.5f ? 2.0f * t * t : 1.0f - std::pow(-2.0f * t + 2.0f, 2.0f) * 0.5f;
}
} // namespace

void SplashOverlay::Start(const std::string& gpu_name, bool enabled) {
    active_ = enabled;
    elapsed_ = 0.0f;
    gpu_label_ = gpu_name.empty() ? "DirectX 12 + DirectML" : (gpu_name + "  ·  DirectX 12 + DirectML");
}

void SplashOverlay::Skip() {
    active_ = false;
}

void SplashOverlay::Draw(float delta_sec) {
    if (!active_) return;

    elapsed_ += (std::min)(delta_sec, 0.05f);
    if (elapsed_ >= kDuration) {
        active_ = false;
        return;
    }

    ImGuiIO& io = ImGui::GetIO();
    const float w = io.DisplaySize.x;
    const float h = io.DisplaySize.y;
    const ImVec2 center(w * 0.5f, h * 0.5f);

    // Master fade-out during the last 0.35s for seamless reveal into loaded manga
    float master_alpha = 1.0f;
    if (elapsed_ > kDuration - 0.35f) {
        master_alpha = 1.0f - EaseInOutQuad((elapsed_ - (kDuration - 0.35f)) / 0.35f);
    }

    ImDrawList* dl = ImGui::GetForegroundDrawList();

    // 1. Deep cinematic backdrop with subtle radial cyan glow
    ImU32 bg_col = ImGui::ColorConvertFloat4ToU32(ImVec4(0.035f, 0.042f, 0.062f, 0.96f * master_alpha));
    dl->AddRectFilled(ImVec2(0, 0), ImVec2(w, h), bg_col);

    float glow_r = (std::min)(w, h) * 0.42f * EaseOutCubic(elapsed_ / 0.6f);
    for (int ring = 3; ring >= 1; --ring) {
        float r = glow_r * (0.45f + 0.22f * ring);
        float a = (0.08f / ring) * master_alpha;
        dl->AddCircleFilled(center, r, ImGui::ColorConvertFloat4ToU32(ImVec4(0.12f, 0.72f, 0.98f, a)), 48);
    }

    // 2. Manga "Koma" geometric panel unfold (0.00s .. 0.45s)
    float unfold = EaseOutCubic(elapsed_ / 0.42f);
    const float box_w = 240.0f * unfold;
    const float box_h = 112.0f * unfold;
    ImVec2 bmin(center.x - box_w * 0.5f, center.y - box_h * 0.5f - 18.0f);
    ImVec2 bmax(center.x + box_w * 0.5f, center.y + box_h * 0.5f - 18.0f);

    ImU32 frame_col = ImGui::ColorConvertFloat4ToU32(ImVec4(0.24f, 0.84f, 1.0f, 0.90f * master_alpha));
    ImU32 sub_frame = ImGui::ColorConvertFloat4ToU32(ImVec4(0.85f, 0.93f, 1.0f, 0.25f * master_alpha));
    ImU32 fill_col = ImGui::ColorConvertFloat4ToU32(ImVec4(0.06f, 0.08f, 0.12f, 0.85f * master_alpha));

    dl->AddRectFilled(bmin, bmax, fill_col, 8.0f);
    dl->AddRect(bmin, bmax, frame_col, 8.0f, 0, 2.0f);

    // Subtle manga diagonal panel divider accents on left/right edges
    if (unfold > 0.35f) {
        float acc_a = std::clamp((unfold - 0.35f) / 0.65f, 0.0f, 1.0f) * master_alpha;
        ImU32 acc_col = ImGui::ColorConvertFloat4ToU32(ImVec4(0.24f, 0.84f, 1.0f, 0.35f * acc_a));
        dl->AddLine(ImVec2(bmin.x - 26.0f, bmin.y + 18.0f), ImVec2(bmin.x - 10.0f, bmax.y - 18.0f), acc_col, 2.0f);
        dl->AddLine(ImVec2(bmax.x + 10.0f, bmin.y + 18.0f), ImVec2(bmax.x + 26.0f, bmax.y - 18.0f), acc_col, 2.0f);
        dl->AddLine(ImVec2(bmin.x + 16.0f, bmax.y - 26.0f), ImVec2(bmax.x - 16.0f, bmax.y - 26.0f), sub_frame, 1.0f);
    }

    // 3. AI Super-Resolution cyan scanline sweep across the Koma frame (0.28s .. 0.82s)
    if (elapsed_ >= 0.25f && elapsed_ <= 0.88f) {
        float scan_t = EaseInOutQuad((elapsed_ - 0.25f) / 0.58f);
        float scan_x = bmin.x + scan_t * (bmax.x - bmin.x);
        float scan_a = std::sin(scan_t * 3.14159265f) * master_alpha;
        dl->AddLine(ImVec2(scan_x, bmin.y + 4.0f), ImVec2(scan_x, bmax.y - 4.0f),
                    ImGui::ColorConvertFloat4ToU32(ImVec4(0.45f, 0.95f, 1.0f, 0.95f * scan_a)), 2.5f);
        // Trailing glow strip
        dl->AddRectFilledMultiColor(
            ImVec2((std::max)(bmin.x, scan_x - 36.0f), bmin.y + 4.0f),
            ImVec2(scan_x, bmax.y - 4.0f),
            IM_COL32(40, 200, 255, 0),
            ImGui::ColorConvertFloat4ToU32(ImVec4(0.20f, 0.82f, 1.0f, 0.28f * scan_a)),
            ImGui::ColorConvertFloat4ToU32(ImVec4(0.20f, 0.82f, 1.0f, 0.28f * scan_a)),
            IM_COL32(40, 200, 255, 0));
    }

    // 4. Crisp Brand Typography ("KomaView") & GPU badge (0.20s .. end)
    float text_a = EaseOutCubic((elapsed_ - 0.18f) / 0.30f) * master_alpha;
    if (text_a > 0.01f) {
        ImFont* font = ImGui::GetFont();
        const char* title = "KomaView";
        float title_size = 34.0f;
        ImVec2 tsz = font->CalcTextSizeA(title_size, FLT_MAX, 0.0f, title);
        ImVec2 tpos(center.x - tsz.x * 0.5f, bmin.y + 22.0f);
        dl->AddText(font, title_size, ImVec2(tpos.x + 1.5f, tpos.y + 1.5f),
                    ImGui::ColorConvertFloat4ToU32(ImVec4(0.05f, 0.65f, 0.95f, 0.45f * text_a)), title);
        dl->AddText(font, title_size, tpos,
                    ImGui::ColorConvertFloat4ToU32(ImVec4(0.96f, 0.98f, 1.0f, text_a)), title);

        const char* subtitle = "ULTRA-FAST MANGA VIEWER  ·  AI SUPER-RESOLUTION";
        float sub_size = 11.5f;
        ImVec2 ssz = font->CalcTextSizeA(sub_size, FLT_MAX, 0.0f, subtitle);
        dl->AddText(font, sub_size, ImVec2(center.x - ssz.x * 0.5f, bmax.y - 20.0f),
                    ImGui::ColorConvertFloat4ToU32(ImVec4(0.55f, 0.86f, 1.0f, 0.85f * text_a)), subtitle);

        // GPU info below the frame
        float gpu_size = 13.0f;
        ImVec2 gsz = font->CalcTextSizeA(gpu_size, FLT_MAX, 0.0f, gpu_label_.c_str());
        dl->AddText(font, gpu_size, ImVec2(center.x - gsz.x * 0.5f, bmax.y + 16.0f),
                    ImGui::ColorConvertFloat4ToU32(ImVec4(0.70f, 0.76f, 0.85f, 0.82f * text_a)), gpu_label_.c_str());
    }
}

} // namespace koma
