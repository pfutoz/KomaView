#include "app/ui/ui_manager.h"
#include "common/vfs_types.h"

#include <imgui.h>

namespace koma {

namespace {

void DrawTreeNodeRecursive(const TreeNode& node, AppController& app, int depth) {
    std::string label = WideToUtf8(node.name);
    if (node.is_container) {
        char buf[512]{};
        snprintf(buf, sizeof(buf), "%s (%d)##n_%d_%d", label.c_str(), node.page_count, depth, node.first_page_index);
        ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth;
        if (depth == 0) flags |= ImGuiTreeNodeFlags_DefaultOpen;

        bool opened = ImGui::TreeNodeEx(buf, flags);
        if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen() && node.first_page_index >= 0) {
            app.JumpToPage(node.first_page_index);
        }
        if (opened) {
            for (const auto& child : node.children) {
                DrawTreeNodeRecursive(child, app, depth + 1);
            }
            ImGui::TreePop();
        }
    } else {
        bool selected = (node.first_page_index == app.CurrentPage() || node.first_page_index == app.SecondaryPage());
        char buf[512]{};
        snprintf(buf, sizeof(buf), "%4d: %s##p_%d", node.first_page_index + 1, label.c_str(), node.first_page_index);
        if (ImGui::Selectable(buf, selected)) {
            app.JumpToPage(node.first_page_index);
        }
    }
}

} // namespace

void DrawSidebarPanel(AppController& app, float top_offset, float width, float height) {
    ImGui::SetNextWindowPos(ImVec2(0.0f, top_offset), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(width, height), ImGuiCond_Always);
    ImGui::Begin("フォルダ / 書庫ツリー##Sidebar", &app.Settings().show_sidebar,
                 ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse);

    if (app.Vfs().PageCount() == 0) {
        ImGui::TextDisabled("ファイル未読込");
    } else {
        ImGui::Text("総ページ数: %d", app.Vfs().PageCount());
        ImGui::Separator();
        ImGui::BeginChild("TreeScroll", ImVec2(0, 0), false);
        DrawTreeNodeRecursive(app.Vfs().RootTree(), app, 0);
        ImGui::EndChild();
    }
    ImGui::End();
}

} // namespace koma
