#pragma once

#include "app/vfs_manager.h"
#include "common/lru_cache.h"
#include "common/vfs_types.h"

#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <queue>
#include <thread>
#include <unordered_set>

namespace koma {

// Predictive background prefetch engine for full-resolution pages and filmstrip thumbnails.
class PrefetchEngine {
public:
    PrefetchEngine(VfsManager* vfs, size_t cpu_cache_bytes = 2048ull * 1024 * 1024);
    ~PrefetchEngine();

    void Start();
    void Stop();

    void SetBudgetBytes(size_t cpu_cache_bytes);
    void SetPrefetchWindow(int forward_pages, int backward_pages);

    // Clears caches and resets generation when opening a new folder/archive.
    void Reset();

    // Hints the current page and reading direction (+1 forward, -1 backward).
    void UpdateFocus(int current_page, int direction);

    // Non-blocking lookup of a decoded full-resolution page.
    std::shared_ptr<DecodedImage> GetPage(int page_index);

    // Requests a page at high priority if not already cached.
    void RequestPage(int page_index, int priority = 0);

    // Non-blocking lookup/request for a filmstrip thumbnail (max_dim = 160).
    std::shared_ptr<DecodedImage> GetOrRequestThumbnail(int page_index);

    size_t CacheBytesUsed() const { return page_cache_.CurrentBytes(); }
    size_t CachePageCount() const { return page_cache_.Count(); }
    double LastDecodeMs() const { return last_decode_ms_.load(); }

private:
    struct Job {
        int page_index = -1;
        uint32_t max_dim = 0; // 0 = full page, >0 = thumbnail
        int priority = 100;   // lower = higher priority
        uint64_t generation = 0;

        bool operator>(const Job& o) const { return priority > o.priority; }
    };

    void WorkerLoop();
    void EnqueueLocked(int page_index, uint32_t max_dim, int priority);

    VfsManager* vfs_ = nullptr;
    LruCache<int, std::shared_ptr<DecodedImage>> page_cache_;
    LruCache<int, std::shared_ptr<DecodedImage>> thumb_cache_;

    std::atomic<bool> running_{false};
    std::atomic<uint64_t> generation_{1};
    std::atomic<int> forward_window_{8};
    std::atomic<int> backward_window_{3};
    std::atomic<double> last_decode_ms_{0.0};

    std::mutex queue_mutex_;
    std::condition_variable queue_cv_;
    std::priority_queue<Job, std::vector<Job>, std::greater<Job>> queue_;
    std::unordered_set<uint64_t> in_flight_; // (max_dim << 32) | page_index
    std::thread worker_thread_;
};

} // namespace koma
