#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace koma {

struct HistoryEntry {
    std::wstring path;
    std::wstring display_name;
    int page_index = 0;
    int total_pages = 0;
    int64_t last_opened = 0; // Unix timestamp (seconds)
    bool is_folder = false;
};

// Persists per-file/folder reading positions (bookmarks) and recent file/folder histories
// in %LOCALAPPDATA%/KomaView/history.json.
class HistoryManager {
public:
    static constexpr size_t kMaxRecentFiles = 50;
    static constexpr size_t kMaxRecentFolders = 50;
    static constexpr size_t kMaxPositions = 500;

    static std::wstring GetDefaultHistoryPath();
    static std::wstring NormalizePathKey(const std::wstring& path);

    bool Load(const std::wstring& file_path = L"");
    // Reloads from disk and merges newer entries without discarding unsaved local updates.
    bool ReloadMerge(const std::wstring& file_path = L"");
    bool Save(const std::wstring& file_path = L"") const;
    // Saves only when there are unsaved changes; returns true if clean or save succeeded.
    bool SaveIfDirty(const std::wstring& file_path = L"") const;
    bool IsDirty() const { return dirty_; }

    // Records opening a file (archive/PDF) or folder, updating recent lists and position map.
    void RecordOpen(const std::wstring& path, bool is_folder, int total_pages, int page_index);

    // Updates the current page for an already-opened file or folder.
    void UpdatePage(const std::wstring& path, int page_index, int total_pages);

    // Returns the saved 0-based page index for a given file/folder, if any.
    std::optional<int> GetSavedPage(const std::wstring& path) const;
    std::optional<HistoryEntry> GetPositionEntry(const std::wstring& path) const;

    const std::vector<HistoryEntry>& RecentFiles() const { return recent_files_; }
    const std::vector<HistoryEntry>& RecentFolders() const { return recent_folders_; }
    size_t SavedPositionCount() const { return positions_.size(); }

    void RemoveFileHistory(const std::wstring& path);
    void RemoveFolderHistory(const std::wstring& path);
    void ClearFileHistory();
    void ClearFolderHistory();
    void ClearAllPositions();

private:
    static int64_t NowEpochSec();
    static std::wstring MakeDisplayName(const std::wstring& path);
    void PushFrontUnique(std::vector<HistoryEntry>& list, const HistoryEntry& entry, size_t max_count);
    void TrimPositionsIfNeeded();

    std::unordered_map<std::wstring, HistoryEntry> positions_;
    std::vector<HistoryEntry> recent_files_;
    std::vector<HistoryEntry> recent_folders_;

    mutable bool dirty_ = false;
    mutable bool clear_files_pending_ = false;
    mutable bool clear_folders_pending_ = false;
    mutable bool clear_positions_pending_ = false;
    mutable std::unordered_set<std::wstring> dirty_position_keys_;
    mutable std::vector<std::wstring> removed_file_keys_;
    mutable std::vector<std::wstring> removed_folder_keys_;
};

} // namespace koma
