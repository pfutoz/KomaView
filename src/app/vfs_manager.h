#pragma once

#include "common/vfs_types.h"

#include <atomic>
#include <mutex>
#include <string>
#include <vector>
#include <windows.h>

namespace koma {

// Manages the isolated KomaWorker.exe process over Named Pipe + Shared Memory.
// Automatically restarts the worker if a corrupt archive/image ever crashes it.
class VfsManager {
public:
    VfsManager() = default;
    ~VfsManager();

    bool StartWorker();
    void StopWorker();
    bool IsWorkerAlive() const;
    void SetLoggingEnabled(bool enabled);

    // Indexes a folder, image, or (nested) archive into natural-sorted pages and sidebar tree.
    bool OpenPath(const std::wstring& path, std::string& out_error);

    // Decodes a page via the isolated worker (max_dim == 0 for full resolution, >0 for thumbnail).
    DecodedImage DecodePage(int page_index, uint32_t max_dim = 0);

    const std::vector<PageEntry>& Pages() const { return pages_; }
    const TreeNode& RootTree() const { return root_tree_; }
    const std::wstring& CurrentRootPath() const { return current_root_; }
    int PageCount() const { return static_cast<int>(pages_.size()); }
    int WorkerRestartCount() const { return restart_count_.load(); }

private:
    bool EnsureWorkerLocked();
    bool SendCommandLocked(const std::string& req_json, std::string& out_resp_json);
    void BuildSidebarTree();

    mutable std::mutex ipc_mutex_;
    HANDLE pipe_ = INVALID_HANDLE_VALUE;
    HANDLE worker_proc_ = nullptr;
    std::atomic<int> restart_count_{0};
    std::atomic<uint64_t> pipe_seq_{1};
    std::atomic<bool> logging_enabled_{false};

    mutable std::mutex data_mutex_;
    std::wstring current_root_;
    std::vector<PageEntry> pages_;
    TreeNode root_tree_;
};

} // namespace koma
