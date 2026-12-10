#include "app/history_manager.h"
#include "common/logger.h"
#include "common/vfs_types.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <shlobj.h>
#include <windows.h>

using json = nlohmann::json;

namespace koma {

std::wstring HistoryManager::GetDefaultHistoryPath() {
    PWSTR local_app = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local_app)) && local_app) {
        std::filesystem::path dir = std::filesystem::path(local_app) / L"KomaView";
        CoTaskMemFree(local_app);
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        return (dir / L"history.json").wstring();
    }
    return L"history.json";
}

std::wstring HistoryManager::NormalizePathKey(const std::wstring& path) {
    if (path.empty()) return {};
    std::wstring s = path;
    for (auto& ch : s) {
        if (ch == L'/') ch = L'\\';
    }
    // Strip trailing backslashes except root like "C:\"
    while (s.size() > 3 && s.back() == L'\\') {
        s.pop_back();
    }
    if (!s.empty()) {
        CharLowerBuffW(s.data(), static_cast<DWORD>(s.size()));
    }
    return s;
}

int64_t HistoryManager::NowEpochSec() {
    auto now = std::chrono::system_clock::now();
    return std::chrono::duration_cast<std::chrono::seconds>(now.time_since_epoch()).count();
}

std::wstring HistoryManager::MakeDisplayName(const std::wstring& path) {
    std::wstring cleaned = path;
    while (cleaned.size() > 3 && (cleaned.back() == L'\\' || cleaned.back() == L'/')) {
        cleaned.pop_back();
    }
    std::filesystem::path p(cleaned);
    std::wstring name = p.filename().wstring();
    if (name.empty()) name = cleaned;
    return name;
}

void HistoryManager::PushFrontUnique(std::vector<HistoryEntry>& list, const HistoryEntry& entry, size_t max_count) {
    std::wstring key = NormalizePathKey(entry.path);
    list.erase(std::remove_if(list.begin(), list.end(), [&](const HistoryEntry& e) {
        return NormalizePathKey(e.path) == key;
    }), list.end());

    list.insert(list.begin(), entry);
    if (list.size() > max_count) {
        list.resize(max_count);
    }
}

void HistoryManager::TrimPositionsIfNeeded() {
    while (positions_.size() > kMaxPositions) {
        auto oldest = positions_.begin();
        for (auto it = positions_.begin(); it != positions_.end(); ++it) {
            if (it->second.last_opened < oldest->second.last_opened) {
                oldest = it;
            }
        }
        positions_.erase(oldest);
    }
}

void HistoryManager::RecordOpen(const std::wstring& path, bool is_folder, int total_pages, int page_index) {
    if (path.empty()) return;

    int64_t now = NowEpochSec();
    HistoryEntry entry;
    entry.path = path;
    entry.display_name = MakeDisplayName(path);
    entry.page_index = (std::max)(0, page_index);
    entry.total_pages = (std::max)(0, total_pages);
    entry.last_opened = now;
    entry.is_folder = is_folder;

    std::wstring key = NormalizePathKey(path);
    positions_[key] = entry;
    TrimPositionsIfNeeded();

    if (is_folder) {
        PushFrontUnique(recent_folders_, entry, kMaxRecentFolders);
    } else {
        PushFrontUnique(recent_files_, entry, kMaxRecentFiles);

        // Also record parent directory in recent_folders_ for quick folder navigation
        std::filesystem::path parent = std::filesystem::path(path).parent_path();
        if (!parent.empty()) {
            std::wstring parent_str = parent.wstring();
            std::wstring pkey = NormalizePathKey(parent_str);
            HistoryEntry folder_entry;
            auto pit = positions_.find(pkey);
            if (pit != positions_.end()) {
                folder_entry = pit->second;
                folder_entry.last_opened = now;
                folder_entry.is_folder = true;
            } else {
                folder_entry.path = parent_str;
                folder_entry.display_name = MakeDisplayName(parent_str);
                folder_entry.page_index = 0;
                folder_entry.total_pages = 0;
                folder_entry.last_opened = now;
                folder_entry.is_folder = true;
            }
            PushFrontUnique(recent_folders_, folder_entry, kMaxRecentFolders);
        }
    }
}

void HistoryManager::UpdatePage(const std::wstring& path, int page_index, int total_pages) {
    if (path.empty()) return;
    std::wstring key = NormalizePathKey(path);
    int64_t now = NowEpochSec();
    int clamped_page = (std::max)(0, page_index);
    int clamped_total = (std::max)(0, total_pages);

    auto it = positions_.find(key);
    if (it != positions_.end()) {
        it->second.page_index = clamped_page;
        if (clamped_total > 0) it->second.total_pages = clamped_total;
        it->second.last_opened = now;
    } else {
        HistoryEntry entry;
        entry.path = path;
        entry.display_name = MakeDisplayName(path);
        entry.page_index = clamped_page;
        entry.total_pages = clamped_total;
        entry.last_opened = now;
        std::error_code ec;
        entry.is_folder = std::filesystem::is_directory(std::filesystem::path(path), ec);
        positions_[key] = entry;
        TrimPositionsIfNeeded();
    }

    auto sync_list = [&](std::vector<HistoryEntry>& list) {
        for (auto& e : list) {
            if (NormalizePathKey(e.path) == key) {
                e.page_index = clamped_page;
                if (clamped_total > 0) e.total_pages = clamped_total;
                e.last_opened = now;
                break;
            }
        }
    };
    sync_list(recent_files_);
    sync_list(recent_folders_);
}

std::optional<int> HistoryManager::GetSavedPage(const std::wstring& path) const {
    auto it = positions_.find(NormalizePathKey(path));
    if (it == positions_.end()) return std::nullopt;
    return it->second.page_index;
}

std::optional<HistoryEntry> HistoryManager::GetPositionEntry(const std::wstring& path) const {
    auto it = positions_.find(NormalizePathKey(path));
    if (it == positions_.end()) return std::nullopt;
    return it->second;
}

void HistoryManager::RemoveFileHistory(const std::wstring& path) {
    std::wstring key = NormalizePathKey(path);
    recent_files_.erase(std::remove_if(recent_files_.begin(), recent_files_.end(), [&](const HistoryEntry& e) {
        return NormalizePathKey(e.path) == key;
    }), recent_files_.end());
}

void HistoryManager::RemoveFolderHistory(const std::wstring& path) {
    std::wstring key = NormalizePathKey(path);
    recent_folders_.erase(std::remove_if(recent_folders_.begin(), recent_folders_.end(), [&](const HistoryEntry& e) {
        return NormalizePathKey(e.path) == key;
    }), recent_folders_.end());
}

void HistoryManager::ClearFileHistory() {
    recent_files_.clear();
}

void HistoryManager::ClearFolderHistory() {
    recent_folders_.clear();
}

void HistoryManager::ClearAllPositions() {
    positions_.clear();
    for (auto& e : recent_files_) e.page_index = 0;
    for (auto& e : recent_folders_) e.page_index = 0;
}

namespace {

json EntryToJson(const HistoryEntry& e) {
    return json{
        {"path", WideToUtf8(e.path)},
        {"name", WideToUtf8(e.display_name)},
        {"page", e.page_index},
        {"total", e.total_pages},
        {"last_opened", e.last_opened},
        {"is_folder", e.is_folder}
    };
}

HistoryEntry JsonToEntry(const json& j) {
    HistoryEntry e;
    e.path = Utf8ToWide(j.value("path", ""));
    e.display_name = Utf8ToWide(j.value("name", ""));
    if (e.display_name.empty()) {
        e.display_name = std::filesystem::path(e.path).filename().wstring();
    }
    e.page_index = j.value("page", 0);
    e.total_pages = j.value("total", 0);
    e.last_opened = j.value("last_opened", int64_t(0));
    e.is_folder = j.value("is_folder", false);
    return e;
}

} // namespace

bool HistoryManager::Save(const std::wstring& file_path) const {
    try {
        std::wstring target = file_path.empty() ? GetDefaultHistoryPath() : file_path;
        json j;
        json pos_arr = json::array();
        for (const auto& [k, v] : positions_) {
            pos_arr.push_back(EntryToJson(v));
        }
        json files_arr = json::array();
        for (const auto& e : recent_files_) {
            files_arr.push_back(EntryToJson(e));
        }
        json folders_arr = json::array();
        for (const auto& e : recent_folders_) {
            folders_arr.push_back(EntryToJson(e));
        }

        j["version"] = 1;
        j["positions"] = std::move(pos_arr);
        j["recent_files"] = std::move(files_arr);
        j["recent_folders"] = std::move(folders_arr);

        std::string dump = j.dump(2);
        std::filesystem::path p(target);
        std::error_code ec;
        if (p.has_parent_path()) std::filesystem::create_directories(p.parent_path(), ec);
        std::ofstream ofs(p, std::ios::binary);
        if (!ofs) return false;
        ofs.write(dump.data(), static_cast<std::streamsize>(dump.size()));
        return ofs.good();
    } catch (const std::exception& e) {
        KOMA_LOG_WARN("HISTORY", "Failed to save history: %s", e.what());
        return false;
    }
}

bool HistoryManager::Load(const std::wstring& file_path) {
    try {
        std::wstring target = file_path.empty() ? GetDefaultHistoryPath() : file_path;
        std::filesystem::path p(target);
        if (!std::filesystem::exists(p)) return false;

        std::ifstream ifs(p);
        auto j = json::parse(ifs);

        positions_.clear();
        recent_files_.clear();
        recent_folders_.clear();

        if (j.contains("positions") && j["positions"].is_array()) {
            for (const auto& item : j["positions"]) {
                auto e = JsonToEntry(item);
                if (!e.path.empty()) {
                    positions_[NormalizePathKey(e.path)] = std::move(e);
                }
            }
        }
        if (j.contains("recent_files") && j["recent_files"].is_array()) {
            for (const auto& item : j["recent_files"]) {
                auto e = JsonToEntry(item);
                if (!e.path.empty()) recent_files_.push_back(std::move(e));
            }
        }
        if (j.contains("recent_folders") && j["recent_folders"].is_array()) {
            for (const auto& item : j["recent_folders"]) {
                auto e = JsonToEntry(item);
                if (!e.path.empty()) recent_folders_.push_back(std::move(e));
            }
        }
        return true;
    } catch (const std::exception& e) {
        KOMA_LOG_WARN("HISTORY", "Failed to load history: %s", e.what());
        return false;
    }
}

} // namespace koma
