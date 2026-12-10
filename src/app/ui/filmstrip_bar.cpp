#include "app/ui/ui_manager.h"

#include <algorithm>
#include <imgui.h>

namespace koma {

void DrawFilmstripBar(AppController& app, float x, float y, float width, float height) {
    ImGui::SetNextWindowPos(ImVec2(x, y), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(width, height), ImGuiCond_Always);
    ImGui::SetNextWindowBgAlpha(0.88f);
    ImGui::Begin("##Filmstrip", nullptr,
                 ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse);

    int total = app.Vfs().PageCount();
    int cur = app.CurrentPage();

    // Quick page scrubber slider
    int slider_val = cur + 1;
    ImGui::SetNextItemWidth(width - 140.0f);
    if (ImGui::SliderInt("##PageSlider", &slider_val, 1, (std::max)(1, total), "%d")) {
        app.JumpToPage(slider_val - 1);
    }
    ImGui::SameLine();
    ImGui::Text("%d / %d", cur + 1, total);

    // Horizontal virtualized thumbnail strip around current page
    ImGui::BeginChild("##ThumbStrip", ImVec2(0, height - 42.0f), false, ImGuiWindowFlags_HorizontalScrollbar);
    const float thumb_h = height - 56.0f;
    const float thumb_w = thumb_h * 0.72f;

    int window_start = (std::max)(0, cur - 18);
    int window_end = (std::min)(total, cur + 19);

    for (int i = window_start; i < window_end; ++i) {
        if (i > window_start) ImGui::SameLine();
        ImGui::PushID(i);
        bool is_active = (i == cur || i == app.SecondaryPage());
        if (is_active) {
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.20f, 0.65f, 1.0f, 0.9f));
        }

        auto tex = app.GetThumbnailTexture(i);
        if (tex && tex->Valid()) {
            ImTextureID tid = static_cast<ImTextureID>(tex->gpu_handle.ptr);
            if (ImGui::ImageButton("##th", tid, ImVec2(thumb_w, thumb_h))) {
                app.JumpToPage(i);
            }
        } else {
            char lbl[16]{};
            snprintf(lbl, sizeof(lbl), "%d", i + 1);
            if (ImGui::Button(lbl, ImVec2(thumb_w + 6.0f, thumb_h + 6.0f))) {
                app.JumpToPage(i);
            }
        }

        if (is_active) ImGui::PopStyleColor();
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("Page %d: %s", i + 1, WideToUtf8(app.Vfs().Pages()[i].display_name).c_str());
        }
        ImGui::PopID();
    }
    ImGui::EndChild();
    ImGui::End();
}

} // namespace koma
