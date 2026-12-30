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
    // Strip Windows extended-length path prefix ("\\?\UNC\..." -> "\\...", "\\?\C:\..." -> "C:\...")
    if (s.rfind(L"\\\\?\\UNC\\", 0) == 0) {
        s = L"\\" + s.substr(7);
    } else if (s.rfind(L"\\\\?\\", 0) == 0) {
        s = s.substr(4);
    }
    // Canonicalize relative segments ('.', '..') and duplicate separators without requiring file existence
    DWORD needed = GetFullPathNameW(s.c_str(), 0, nullptr, nullptr);
    if (needed > 0) {
        std::wstring full(needed, L'\0');
        DWORD written = GetFullPathNameW(s.c_str(), needed, full.data(), nullptr);
        if (written > 0 && written < needed) {
            full.resize(written);
            s = std::move(full);
        }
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
    dirty_position_keys_.insert(key);
    TrimPositionsIfNeeded();

    if (is_folder) {
        removed_folder_keys_.erase(std::remove(removed_folder_keys_.begin(), removed_folder_keys_.end(), key), removed_folder_keys_.end());
        PushFrontUnique(recent_folders_, entry, kMaxRecentFolders);
    } else {
        removed_file_keys_.erase(std::remove(removed_file_keys_.begin(), removed_file_keys_.end(), key), removed_file_keys_.end());
        PushFrontUnique(recent_files_, entry, kMaxRecentFiles);

        // Also record parent directory in recent_folders_ for quick folder navigation
        std::filesystem::path parent = std::filesystem::path(path).parent_path();
        if (!parent.empty()) {
            std::wstring parent_str = parent.wstring();
            std::wstring pkey = NormalizePathKey(parent_str);
            removed_folder_keys_.erase(std::remove(removed_folder_keys_.begin(), removed_folder_keys_.end(), pkey), removed_folder_keys_.end());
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
    dirty_ = true;
}

void HistoryManager::UpdatePage(const std::wstring& path, int page_index, int total_pages) {
    if (path.empty()) return;
    std::wstring key = NormalizePathKey(path);
    int clamped_page = (std::max)(0, page_index);
    int clamped_total = (std::max)(0, total_pages);

    auto it = positions_.find(key);
    if (it != positions_.end()) {
        bool page_changed = (it->second.page_index != clamped_page);
        bool total_changed = (clamped_total > 0 && it->second.total_pages != clamped_total);
        if (!page_changed && !total_changed) {
            return; // No actual change: avoid marking dirty / unnecessary SSD writes
        }
        int64_t now = NowEpochSec();
        it->second.page_index = clamped_page;
        if (clamped_total > 0) it->second.total_pages = clamped_total;
        it->second.last_opened = now;
    } else {
        int64_t now = NowEpochSec();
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

    int64_t now = positions_[key].last_opened;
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
    dirty_position_keys_.insert(key);
    dirty_ = true;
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
    size_t before = recent_files_.size();
    recent_files_.erase(std::remove_if(recent_files_.begin(), recent_files_.end(), [&](const HistoryEntry& e) {
        return NormalizePathKey(e.path) == key;
    }), recent_files_.end());
    if (recent_files_.size() != before) {
        removed_file_keys_.push_back(key);
        dirty_ = true;
    }
}

void HistoryManager::RemoveFolderHistory(const std::wstring& path) {
    std::wstring key = NormalizePathKey(path);
    size_t before = recent_folders_.size();
    recent_folders_.erase(std::remove_if(recent_folders_.begin(), recent_folders_.end(), [&](const HistoryEntry& e) {
        return NormalizePathKey(e.path) == key;
    }), recent_folders_.end());
    if (recent_folders_.size() != before) {
        removed_folder_keys_.push_back(key);
        dirty_ = true;
    }
}

void HistoryManager::ClearFileHistory() {
    recent_files_.clear();
    removed_file_keys_.clear();
    clear_files_pending_ = true;
    dirty_ = true;
}

void HistoryManager::ClearFolderHistory() {
    recent_folders_.clear();
    removed_folder_keys_.clear();
    clear_folders_pending_ = true;
    dirty_ = true;
}

void HistoryManager::ClearAllPositions() {
    positions_.clear();
    dirty_position_keys_.clear();
    for (auto& e : recent_files_) e.page_index = 0;
    for (auto& e : recent_folders_) e.page_index = 0;
    clear_positions_pending_ = true;
    dirty_ = true;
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

struct ParsedHistoryDisk {
    std::unordered_map<std::wstring, HistoryEntry> positions;
    std::vector<HistoryEntry> recent_files;
    std::vector<HistoryEntry> recent_folders;
};

bool ParseHistoryFile(const std::filesystem::path& p, ParsedHistoryDisk& out) {
    std::error_code ec;
    if (!std::filesystem::exists(p, ec)) return false;
    std::ifstream ifs(p, std::ios::binary);
    if (!ifs) return false;
    auto j = json::parse(ifs);

    if (j.contains("positions") && j["positions"].is_array()) {
        for (const auto& item : j["positions"]) {
            auto e = JsonToEntry(item);
            if (!e.path.empty()) {
                out.positions[HistoryManager::NormalizePathKey(e.path)] = std::move(e);
            }
        }
    }
    if (j.contains("recent_files") && j["recent_files"].is_array()) {
        for (const auto& item : j["recent_files"]) {
            auto e = JsonToEntry(item);
            if (!e.path.empty()) out.recent_files.push_back(std::move(e));
        }
    }
    if (j.contains("recent_folders") && j["recent_folders"].is_array()) {
        for (const auto& item : j["recent_folders"]) {
            auto e = JsonToEntry(item);
            if (!e.path.empty()) out.recent_folders.push_back(std::move(e));
        }
    }
    return true;
}

bool ContainsKey(const std::vector<std::wstring>& keys, const std::wstring& k) {
    return std::find(keys.begin(), keys.end(), k) != keys.end();
}

void MergeHistoryLists(
    const std::vector<HistoryEntry>& local_list,
    const std::vector<HistoryEntry>& disk_list,
    const std::unordered_map<std::wstring, HistoryEntry>& merged_positions,
    bool local_cleared,
    const std::vector<std::wstring>& removed_keys,
    size_t max_count,
    std::vector<HistoryEntry>& out_list) {
    struct RankedEntry {
        HistoryEntry entry;
        size_t rank = 0; // smaller rank = more recent in insertion order when timestamps tie
    };
    std::unordered_map<std::wstring, RankedEntry> by_key;
    size_t next_rank = 0;

    // Insert local_list first so local recency order wins on timestamp ties
    for (const auto& e : local_list) {
        std::wstring k = HistoryManager::NormalizePathKey(e.path);
        if (k.empty()) continue;
        if (by_key.find(k) == by_key.end()) {
            by_key[k] = RankedEntry{e, next_rank++};
        }
    }

    if (!local_cleared) {
        for (const auto& e : disk_list) {
            std::wstring k = HistoryManager::NormalizePathKey(e.path);
            if (k.empty() || ContainsKey(removed_keys, k)) continue;
            auto it = by_key.find(k);
            if (it == by_key.end()) {
                by_key[k] = RankedEntry{e, next_rank++};
            } else if (e.last_opened > it->second.entry.last_opened) {
                it->second.entry = e;
            }
        }
    }

    // Sync page_index / total_pages from merged_positions where available
    for (auto& [k, r] : by_key) {
        auto pit = merged_positions.find(k);
        if (pit != merged_positions.end()) {
            r.entry.page_index = pit->second.page_index;
            if (pit->second.total_pages > 0) r.entry.total_pages = pit->second.total_pages;
            if (pit->second.last_opened > r.entry.last_opened) r.entry.last_opened = pit->second.last_opened;
        }
    }

    std::vector<RankedEntry> ranked;
    ranked.reserve(by_key.size());
    for (auto& [k, r] : by_key) {
        ranked.push_back(std::move(r));
    }
    std::sort(ranked.begin(), ranked.end(), [](const RankedEntry& a, const RankedEntry& b) {
        if (a.entry.last_opened != b.entry.last_opened) {
            return a.entry.last_opened > b.entry.last_opened;
        }
        return a.rank < b.rank;
    });
    if (ranked.size() > max_count) {
        ranked.resize(max_count);
    }

    out_list.clear();
    out_list.reserve(ranked.size());
    for (auto& r : ranked) {
        out_list.push_back(std::move(r.entry));
    }
}

bool AtomicWriteStringToFile(const std::filesystem::path& target, const std::string& content) {
    std::error_code ec;
    if (target.has_parent_path()) {
        std::filesystem::create_directories(target.parent_path(), ec);
    }
    std::wstring tmp_path = target.wstring() + L".tmp." + std::to_wstring(GetCurrentProcessId());
    {
        std::ofstream ofs(std::filesystem::path(tmp_path), std::ios::binary | std::ios::trunc);
        if (!ofs) return false;
        ofs.write(content.data(), static_cast<std::streamsize>(content.size()));
        ofs.flush();
        if (!ofs.good()) {
            ofs.close();
            std::filesystem::remove(std::filesystem::path(tmp_path), ec);
            return false;
        }
    }
    if (!MoveFileExW(tmp_path.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        // Fallback: remove tmp and try direct write
        std::filesystem::remove(std::filesystem::path(tmp_path), ec);
        std::ofstream ofs(target, std::ios::binary | std::ios::trunc);
        if (!ofs) return false;
        ofs.write(content.data(), static_cast<std::streamsize>(content.size()));
        return ofs.good();
    }
    return true;
}

} // namespace

bool HistoryManager::ReloadMerge(const std::wstring& file_path) {
    try {
        std::wstring target = file_path.empty() ? GetDefaultHistoryPath() : file_path;
        ParsedHistoryDisk disk;
        if (!ParseHistoryFile(std::filesystem::path(target), disk)) {
            return false;
        }

        if (!clear_positions_pending_) {
            for (const auto& [k, de] : disk.positions) {
                auto it = positions_.find(k);
                const bool locally_modified = (dirty_position_keys_.find(k) != dirty_position_keys_.end());
                if (it == positions_.end() ||
                    (!locally_modified && de.last_opened >= it->second.last_opened) ||
                    de.last_opened > it->second.last_opened) {
                    positions_[k] = de;
                }
            }
            TrimPositionsIfNeeded();
        }

        std::vector<HistoryEntry> merged_files;
        MergeHistoryLists(recent_files_, disk.recent_files, positions_,
                          clear_files_pending_, removed_file_keys_, kMaxRecentFiles, merged_files);
        recent_files_ = std::move(merged_files);

        std::vector<HistoryEntry> merged_folders;
        MergeHistoryLists(recent_folders_, disk.recent_folders, positions_,
                          clear_folders_pending_, removed_folder_keys_, kMaxRecentFolders, merged_folders);
        recent_folders_ = std::move(merged_folders);
        return true;
    } catch (const std::exception& e) {
        KOMA_LOG_WARN("HISTORY", "Failed to merge history from disk: %s", e.what());
        return false;
    }
}

bool HistoryManager::SaveIfDirty(const std::wstring& file_path) const {
    if (!dirty_) return true;
    return Save(file_path);
}

bool HistoryManager::Save(const std::wstring& file_path) const {
    try {
        std::wstring target = file_path.empty() ? GetDefaultHistoryPath() : file_path;
        std::filesystem::path p(target);

        // Merge with latest on-disk state before writing so concurrent windows never clobber each other
        std::unordered_map<std::wstring, HistoryEntry> out_positions = positions_;
        std::vector<HistoryEntry> out_files = recent_files_;
        std::vector<HistoryEntry> out_folders = recent_folders_;

        try {
            ParsedHistoryDisk disk;
            if (ParseHistoryFile(p, disk)) {
                if (!clear_positions_pending_) {
                    for (const auto& [k, de] : disk.positions) {
                        auto it = out_positions.find(k);
                        const bool locally_modified = (dirty_position_keys_.find(k) != dirty_position_keys_.end());
                        if (it == out_positions.end() ||
                            (!locally_modified && de.last_opened >= it->second.last_opened) ||
                            de.last_opened > it->second.last_opened) {
                            out_positions[k] = de;
                        }
                    }
                    while (out_positions.size() > kMaxPositions) {
                        auto oldest = out_positions.begin();
                        for (auto it = out_positions.begin(); it != out_positions.end(); ++it) {
                            if (it->second.last_opened < oldest->second.last_opened) oldest = it;
                        }
                        out_positions.erase(oldest);
                    }
                }
                MergeHistoryLists(recent_files_, disk.recent_files, out_positions,
                                  clear_files_pending_, removed_file_keys_, kMaxRecentFiles, out_files);
                MergeHistoryLists(recent_folders_, disk.recent_folders, out_positions,
                                  clear_folders_pending_, removed_folder_keys_, kMaxRecentFolders, out_folders);
            }
        } catch (...) {
            // If existing disk file is corrupt, overwrite cleanly with current valid in-memory state
        }

        json j;
        json pos_arr = json::array();
        for (const auto& [k, v] : out_positions) {
            pos_arr.push_back(EntryToJson(v));
        }
        json files_arr = json::array();
        for (const auto& e : out_files) {
            files_arr.push_back(EntryToJson(e));
        }
        json folders_arr = json::array();
        for (const auto& e : out_folders) {
            folders_arr.push_back(EntryToJson(e));
        }

        j["version"] = 1;
        j["positions"] = std::move(pos_arr);
        j["recent_files"] = std::move(files_arr);
        j["recent_folders"] = std::move(folders_arr);

        std::string dump = j.dump(2);
        if (!AtomicWriteStringToFile(p, dump)) return false;

        dirty_ = false;
        clear_files_pending_ = false;
        clear_folders_pending_ = false;
        clear_positions_pending_ = false;
        dirty_position_keys_.clear();
        removed_file_keys_.clear();
        removed_folder_keys_.clear();
        return true;
    } catch (const std::exception& e) {
        KOMA_LOG_WARN("HISTORY", "Failed to save history: %s", e.what());
        return false;
    }
}

bool HistoryManager::Load(const std::wstring& file_path) {
    try {
        std::wstring target = file_path.empty() ? GetDefaultHistoryPath() : file_path;
        ParsedHistoryDisk disk;
        if (!ParseHistoryFile(std::filesystem::path(target), disk)) return false;

        positions_ = std::move(disk.positions);
        recent_files_ = std::move(disk.recent_files);
        recent_folders_ = std::move(disk.recent_folders);
        dirty_ = false;
        clear_files_pending_ = false;
        clear_folders_pending_ = false;
        clear_positions_pending_ = false;
        dirty_position_keys_.clear();
        removed_file_keys_.clear();
        removed_folder_keys_.clear();
        return true;
    } catch (const std::exception& e) {
        KOMA_LOG_WARN("HISTORY", "Failed to load history: %s", e.what());
        return false;
    }
}

} // namespace koma
