#include "app/upscaler/upscale_queue.h"
#include "common/logger.h"

#include <chrono>

namespace koma {

UpscaleQueue::UpscaleQueue(size_t cache_bytes)
    : cache_(cache_bytes, [](const std::shared_ptr<DecodedImage>& img) {
          return img ? img->ByteSize() : 0;
      }) {}

UpscaleQueue::~UpscaleQueue() {
    Stop();
}

void UpscaleQueue::Start() {
    if (running_.exchange(true)) return;
    thread_ = std::thread(&UpscaleQueue::WorkerLoop, this);
}

void UpscaleQueue::Stop() {
    if (!running_.exchange(false)) return;
    cancel_current_.store(true);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        cv_.notify_all();
    }
    if (thread_.joinable()) {
        thread_.join();
    }
}

void UpscaleQueue::Configure(bool enabled, const std::wstring& model_path, uint32_t adapter_index,
                             uint32_t tile_size, uint32_t tile_pad, size_t cache_bytes) {
    cache_.SetMaxBytes(cache_bytes);

    bool model_changed = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (desired_model_ != model_path || desired_adapter_ != adapter_index) {
            desired_model_ = model_path;
            desired_adapter_ = adapter_index;
            need_reload_ = true;
            model_changed = true;
        }
        tile_size_ = tile_size;
        tile_pad_ = tile_pad;
        enabled_.store(enabled);
    }

    if (model_changed || !enabled) {
        cancel_current_.store(true);
        if (model_changed) {
            generation_.fetch_add(1);
            cache_.Clear();
            std::lock_guard<std::mutex> lock(mutex_);
            while (!queue_.empty()) queue_.pop();
            queued_pages_.clear();
        }
    }

    {
        std::lock_guard<std::mutex> slock(status_mutex_);
        status_.enabled = enabled;
    }
    cv_.notify_one();
}

void UpscaleQueue::Reset() {
    cancel_current_.store(true);
    generation_.fetch_add(1);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        while (!queue_.empty()) queue_.pop();
        queued_pages_.clear();
    }
    cache_.Clear();
}

void UpscaleQueue::SetActivePages(int primary_page, int secondary_page) {
    int prev_p = active_primary_.exchange(primary_page);
    int prev_s = active_secondary_.exchange(secondary_page);
    if (prev_p != primary_page || prev_s != secondary_page) {
        // Cancel current background tile job if it is no longer one of the active pages
        int running_page = -1;
        {
            std::lock_guard<std::mutex> slock(status_mutex_);
            running_page = status_.active_page;
        }
        if (running_page >= 0 && running_page != primary_page && running_page != secondary_page) {
            cancel_current_.store(true);
        }
    }
}

void UpscaleQueue::Enqueue(int page_index, std::shared_ptr<DecodedImage> src, int priority) {
    if (!enabled_.load() || !src || !src->Valid()) return;
    if (cache_.Contains(page_index)) return;

    std::lock_guard<std::mutex> lock(mutex_);
    if (queued_pages_.count(page_index)) return;
    queued_pages_.insert(page_index);
    queue_.push(Job{page_index, priority, generation_.load(), std::move(src)});
    cv_.notify_one();
}

std::shared_ptr<DecodedImage> UpscaleQueue::GetUpscaled(int page_index) {
    auto res = cache_.Get(page_index);
    return res.value_or(nullptr);
}

bool UpscaleQueue::HasUpscaled(int page_index) const {
    return cache_.Contains(page_index);
}

UpscaleStatus UpscaleQueue::GetStatus() const {
    std::lock_guard<std::mutex> slock(status_mutex_);
    return status_;
}

void UpscaleQueue::WorkerLoop() {
    while (running_.load()) {
        std::wstring reload_model;
        uint32_t reload_adapter = 0;
        bool do_reload = false;
        uint32_t t_size = 512;
        uint32_t t_pad = 16;
        Job job;
        bool has_job = false;

        {
            std::unique_lock<std::mutex> lock(mutex_);
            cv_.wait(lock, [&] {
                return !running_.load() || need_reload_ || (enabled_.load() && !queue_.empty());
            });
            if (!running_.load()) break;

            if (need_reload_) {
                do_reload = true;
                need_reload_ = false;
                reload_model = desired_model_;
                reload_adapter = desired_adapter_;
            } else if (enabled_.load() && !queue_.empty()) {
                job = queue_.top();
                queue_.pop();
                has_job = true;
            }
            t_size = tile_size_;
            t_pad = tile_pad_;
        }

        if (do_reload) {
            std::string err;
            bool ok = false;
            if (!reload_model.empty()) {
                ok = upscaler_.LoadModel(reload_model, reload_adapter, err);
            } else {
                upscaler_.Unload();
            }
            std::lock_guard<std::mutex> slock(status_mutex_);
            status_.model_loaded = ok;
            status_.scale_factor = upscaler_.ScaleFactor();
            status_.last_error = ok ? "" : err;
            continue;
        }

        if (!has_job) continue;

        if (job.generation != generation_.load() || !enabled_.load() || !upscaler_.IsLoaded()) {
            std::lock_guard<std::mutex> lock(mutex_);
            queued_pages_.erase(job.page_index);
            continue;
        }

        cancel_current_.store(false);
        {
            std::lock_guard<std::mutex> slock(status_mutex_);
            status_.busy = true;
            status_.active_page = job.page_index;
            status_.completed_tiles = 0;
            status_.total_tiles = 0;
        }

        auto t0 = std::chrono::steady_clock::now();
        DecodedImage upscaled;
        std::string err;
        bool ok = upscaler_.Upscale(
            *job.src, t_size, t_pad, cancel_current_, upscaled,
            [&](int done, int total) {
                std::lock_guard<std::mutex> slock(status_mutex_);
                status_.completed_tiles = done;
                status_.total_tiles = total;
            },
            err);
        auto t1 = std::chrono::steady_clock::now();
        double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();

        if (ok && job.generation == generation_.load()) {
            cache_.Put(job.page_index, std::make_shared<DecodedImage>(std::move(upscaled)));
            KOMA_LOG_INFO("UPSCALE", "Page %d upscaled in %.1f ms (GPU adapter %u)",
                          job.page_index, ms, upscaler_.AdapterIndex());
        } else if (!ok && err != "Cancelled") {
            KOMA_LOG_WARN("UPSCALE", "Page %d upscale failed: %s", job.page_index, err.c_str());
        }

        {
            std::lock_guard<std::mutex> slock(status_mutex_);
            status_.busy = false;
            status_.active_page = -1;
            if (ok) {
                status_.last_ms = ms;
                status_.last_error.clear();
            } else if (err != "Cancelled") {
                status_.last_error = err;
            }
        }

        {
            std::lock_guard<std::mutex> lock(mutex_);
            queued_pages_.erase(job.page_index);
        }
    }
    upscaler_.Unload();
}

} // namespace koma
