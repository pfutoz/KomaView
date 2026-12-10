#include "app/prefetch_engine.h"
#include "common/logger.h"

#include <chrono>

namespace koma {

namespace {
uint64_t MakeJobKey(int page_index, uint32_t max_dim) {
    return (static_cast<uint64_t>(max_dim) << 32) | static_cast<uint32_t>(page_index);
}
} // namespace

PrefetchEngine::PrefetchEngine(VfsManager* vfs, size_t cpu_cache_bytes)
    : vfs_(vfs),
      page_cache_(cpu_cache_bytes, [](const std::shared_ptr<DecodedImage>& img) {
          return img ? img->ByteSize() : 0;
      }),
      thumb_cache_(128ull * 1024 * 1024, [](const std::shared_ptr<DecodedImage>& img) {
          return img ? img->ByteSize() : 0;
      }) {}

PrefetchEngine::~PrefetchEngine() {
    Stop();
}

void PrefetchEngine::Start() {
    if (running_.exchange(true)) return;
    worker_thread_ = std::thread(&PrefetchEngine::WorkerLoop, this);
}

void PrefetchEngine::Stop() {
    if (!running_.exchange(false)) return;
    {
        std::lock_guard<std::mutex> lock(queue_mutex_);
        queue_cv_.notify_all();
    }
    if (worker_thread_.joinable()) {
        worker_thread_.join();
    }
}

void PrefetchEngine::SetBudgetBytes(size_t cpu_cache_bytes) {
    page_cache_.SetMaxBytes(cpu_cache_bytes);
}

void PrefetchEngine::SetPrefetchWindow(int forward_pages, int backward_pages) {
    forward_window_.store(forward_pages);
    backward_window_.store(backward_pages);
}

void PrefetchEngine::Reset() {
    generation_.fetch_add(1);
    {
        std::lock_guard<std::mutex> lock(queue_mutex_);
        while (!queue_.empty()) queue_.pop();
        in_flight_.clear();
    }
    page_cache_.Clear();
    thumb_cache_.Clear();
}

void PrefetchEngine::UpdateFocus(int current_page, int direction) {
    if (!vfs_) return;
    int total = vfs_->PageCount();
    if (total <= 0 || current_page < 0 || current_page >= total) return;

    int step = (direction < 0) ? -1 : 1;
    int fwd = forward_window_.load();
    int bwd = backward_window_.load();

    std::lock_guard<std::mutex> lock(queue_mutex_);
    // Current page + spread partner get highest priority
    EnqueueLocked(current_page, 0, 0);
    if (current_page + 1 < total) EnqueueLocked(current_page + 1, 0, 1);

    // Predictive forward pages
    for (int i = 1; i <= fwd; ++i) {
        int idx = current_page + step * i;
        if (idx >= 0 && idx < total) {
            EnqueueLocked(idx, 0, 10 + i);
        }
    }
    // Backward pages
    for (int i = 1; i <= bwd; ++i) {
        int idx = current_page - step * i;
        if (idx >= 0 && idx < total) {
            EnqueueLocked(idx, 0, 40 + i);
        }
    }
    queue_cv_.notify_one();
}

std::shared_ptr<DecodedImage> PrefetchEngine::GetPage(int page_index) {
    auto res = page_cache_.Get(page_index);
    return res.value_or(nullptr);
}

void PrefetchEngine::RequestPage(int page_index, int priority) {
    if (!vfs_ || page_index < 0 || page_index >= vfs_->PageCount()) return;
    if (page_cache_.Contains(page_index)) return;
    std::lock_guard<std::mutex> lock(queue_mutex_);
    EnqueueLocked(page_index, 0, priority);
    queue_cv_.notify_one();
}

std::shared_ptr<DecodedImage> PrefetchEngine::GetOrRequestThumbnail(int page_index) {
    if (!vfs_ || page_index < 0 || page_index >= vfs_->PageCount()) return nullptr;
    if (auto res = thumb_cache_.Get(page_index)) {
        return *res;
    }
    std::lock_guard<std::mutex> lock(queue_mutex_);
    EnqueueLocked(page_index, 160, 80);
    queue_cv_.notify_one();
    return nullptr;
}

void PrefetchEngine::EnqueueLocked(int page_index, uint32_t max_dim, int priority) {
    if (max_dim == 0 && page_cache_.Contains(page_index)) return;
    if (max_dim > 0 && thumb_cache_.Contains(page_index)) return;
    uint64_t key = MakeJobKey(page_index, max_dim);
    if (in_flight_.count(key)) return;
    in_flight_.insert(key);
    queue_.push(Job{page_index, max_dim, priority, generation_.load()});
}

void PrefetchEngine::WorkerLoop() {
    while (running_.load()) {
        Job job;
        {
            std::unique_lock<std::mutex> lock(queue_mutex_);
            queue_cv_.wait(lock, [&] { return !running_.load() || !queue_.empty(); });
            if (!running_.load()) break;
            job = queue_.top();
            queue_.pop();
        }

        if (job.generation != generation_.load()) {
            std::lock_guard<std::mutex> lock(queue_mutex_);
            in_flight_.erase(MakeJobKey(job.page_index, job.max_dim));
            continue;
        }

        auto t0 = std::chrono::steady_clock::now();
        DecodedImage img = vfs_->DecodePage(job.page_index, job.max_dim);
        auto t1 = std::chrono::steady_clock::now();
        if (job.max_dim == 0) {
            last_decode_ms_.store(std::chrono::duration<double, std::milli>(t1 - t0).count());
        }

        if (job.generation == generation_.load()) {
            auto ptr = std::make_shared<DecodedImage>(std::move(img));
            if (job.max_dim == 0) {
                page_cache_.Put(job.page_index, std::move(ptr));
            } else {
                thumb_cache_.Put(job.page_index, std::move(ptr));
            }
        }

        {
            std::lock_guard<std::mutex> lock(queue_mutex_);
            in_flight_.erase(MakeJobKey(job.page_index, job.max_dim));
        }
    }
}

} // namespace koma
