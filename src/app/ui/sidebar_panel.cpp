#include "app/ui/ui_manager.h"
#include "common/vfs_types.h"

#include <algorithm>
#include <cctype>
#include <imgui.h>
#include <string>

namespace koma {

namespace {

bool ContainsCaseInsensitive(const std::string& haystack, const char* needle) {
    if (!needle || needle[0] == '\0') return true;
    std::string h = haystack;
    std::string n = needle;
    std::transform(h.begin(), h.end(), h.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    std::transform(n.begin(), n.end(), n.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return h.find(n) != std::string::npos;
}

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

void DrawHistoryListTab(AppController& app, bool is_folder_tab, char* filter_buf, size_t filter_size) {
    ImGui::SetNextItemWidth(-1.0f);
    ImGui::InputTextWithHint("##HistFilter", "履歴を絞り込み...", filter_buf, filter_size);
    ImGui::Separator();

    // Copy snapshot so opening or removing an entry never invalidates iteration
    auto entries = is_folder_tab ? app.History().RecentFolders() : app.History().RecentFiles();
    if (entries.empty()) {
        ImGui::TextDisabled(is_folder_tab ? "フォルダ履歴はまだありません" : "ファイル履歴はまだありません");
        return;
    }

    ImGui::BeginChild(is_folder_tab ? "FolderHistScroll" : "FileHistScroll", ImVec2(0, 0), false);
    for (size_t i = 0; i < entries.size(); ++i) {
        const auto& e = entries[i];
        std::string name = WideToUtf8(e.display_name);
        std::string full = WideToUtf8(e.path);
        if (!ContainsCaseInsensitive(name, filter_buf) && !ContainsCaseInsensitive(full, filter_buf)) {
            continue;
        }

        ImGui::PushID(static_cast<int>(i));
        char lbl[512]{};
        if (e.total_pages > 0) {
            snprintf(lbl, sizeof(lbl), "%s  [%d/%d]##h_%zu", name.c_str(), e.page_index + 1, e.total_pages, i);
        } else {
            snprintf(lbl, sizeof(lbl), "%s##h_%zu", name.c_str(), i);
        }

        bool is_current = (HistoryManager::NormalizePathKey(e.path) ==
                           HistoryManager::NormalizePathKey(app.Vfs().CurrentRootPath()));
        if (ImGui::Selectable(lbl, is_current)) {
            app.OpenPath(e.path); // auto-resumes saved page
        }
        if (ImGui::IsItemHovered()) {
            if (e.total_pages > 0) {
                ImGui::SetTooltip("%s\n前回位置: %d / %d ページ", full.c_str(), e.page_index + 1, e.total_pages);
            } else {
                ImGui::SetTooltip("%s", full.c_str());
            }
        }
        if (ImGui::BeginPopupContextItem("##HistCtx")) {
            if (ImGui::MenuItem("続きから開く")) {
                app.OpenPath(e.path);
            }
            if (ImGui::MenuItem("1ページ目から開く")) {
                app.OpenPath(e.path, 0);
            }
            ImGui::Separator();
            if (ImGui::MenuItem("履歴から削除")) {
                if (is_folder_tab) app.History().RemoveFolderHistory(e.path);
                else app.History().RemoveFileHistory(e.path);
                app.History().Save();
            }
            ImGui::EndPopup();
        }
        ImGui::PopID();
    }
    ImGui::EndChild();
}

} // namespace

void DrawSidebarPanel(AppController& app, float top_offset, float width, float height) {
    ImGui::SetNextWindowPos(ImVec2(0.0f, top_offset), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(width, height), ImGuiCond_Always);
    ImGui::Begin("ナビゲーション##Sidebar", &app.Settings().show_sidebar,
                 ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse);

    static char file_filter[128]{};
    static char folder_filter[128]{};

    if (ImGui::BeginTabBar("##SidebarTabs")) {
        if (ImGui::BeginTabItem("ツリー")) {
            if (app.Vfs().PageCount() == 0) {
                ImGui::TextDisabled("ファイル未読込");
            } else {
                ImGui::Text("総ページ数: %d", app.Vfs().PageCount());
                ImGui::Separator();
                ImGui::BeginChild("TreeScroll", ImVec2(0, 0), false);
                DrawTreeNodeRecursive(app.Vfs().RootTree(), app, 0);
                ImGui::EndChild();
            }
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("ファイル履歴")) {
            DrawHistoryListTab(app, false, file_filter, sizeof(file_filter));
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("フォルダ履歴")) {
            DrawHistoryListTab(app, true, folder_filter, sizeof(folder_filter));
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    ImGui::End();
}

} // namespace koma
