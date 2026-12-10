#pragma once

#include "app/upscaler/dml_upscaler.h"
#include "common/lru_cache.h"
#include "common/vfs_types.h"

#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <queue>
#include <string>
#include <thread>
#include <unordered_set>

namespace koma {

struct UpscaleStatus {
    bool enabled = false;
    bool model_loaded = false;
    bool busy = false;
    int active_page = -1;
    int completed_tiles = 0;
    int total_tiles = 0;
    double last_ms = 0.0;
    uint32_t scale_factor = 4;
    std::string last_error;
};

// Asynchronous DirectML AI upscaling scheduler with priority queue, prefetching,
// and instant mid-tile cancellation on rapid page turns.
class UpscaleQueue {
public:
    explicit UpscaleQueue(size_t cache_bytes = 2048ull * 1024 * 1024);
    ~UpscaleQueue();

    void Start();
    void Stop();

    void Configure(bool enabled, const std::wstring& model_path, uint32_t adapter_index,
                   uint32_t tile_size, uint32_t tile_pad, size_t cache_bytes);

    // Clears cached upscaled pages and cancels in-flight work (e.g. when opening a new archive).
    void Reset();

    // Cancels stale jobs if focus moved far away, and prioritizes active_pages.
    void SetActivePages(int primary_page, int secondary_page);

    // Submits a decoded source image for upscaling if not already cached or queued.
    void Enqueue(int page_index, std::shared_ptr<DecodedImage> src, int priority);

    // Non-blocking lookup of completed AI-upscaled image.
    std::shared_ptr<DecodedImage> GetUpscaled(int page_index);
    bool HasUpscaled(int page_index) const;

    UpscaleStatus GetStatus() const;

private:
    struct Job {
        int page_index = -1;
        int priority = 100;
        uint64_t generation = 0;
        std::shared_ptr<DecodedImage> src;

        bool operator>(const Job& o) const { return priority > o.priority; }
    };

    void WorkerLoop();

    DmlUpscaler upscaler_;
    LruCache<int, std::shared_ptr<DecodedImage>> cache_;

    std::atomic<bool> running_{false};
    std::atomic<bool> enabled_{false};
    std::atomic<bool> cancel_current_{false};
    std::atomic<uint64_t> generation_{1};
    std::atomic<int> active_primary_{-1};
    std::atomic<int> active_secondary_{-1};

    mutable std::mutex mutex_;
    std::condition_variable cv_;
    bool need_reload_ = false;
    std::wstring desired_model_;
    uint32_t desired_adapter_ = 0;
    uint32_t tile_size_ = 512;
    uint32_t tile_pad_ = 16;

    std::priority_queue<Job, std::vector<Job>, std::greater<Job>> queue_;
    std::unordered_set<int> queued_pages_;

    mutable std::mutex status_mutex_;
    UpscaleStatus status_;

    std::thread thread_;
};

} // namespace koma
