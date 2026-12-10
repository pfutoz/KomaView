#pragma once

#include <cstddef>
#include <functional>
#include <list>
#include <mutex>
#include <optional>
#include <unordered_map>

namespace koma {

// Thread-safe LRU cache with strict byte-budget enforcement to prevent OOM.
template <typename Key, typename Value>
class LruCache {
public:
    using SizeFunc = std::function<size_t(const Value&)>;
    using EvictCallback = std::function<void(const Key&, Value&&)>;

    explicit LruCache(size_t max_bytes, SizeFunc size_fn, EvictCallback on_evict = nullptr)
        : max_bytes_(max_bytes), size_fn_(std::move(size_fn)), on_evict_(std::move(on_evict)) {}

    void SetMaxBytes(size_t max_bytes) {
        std::lock_guard<std::mutex> lock(mutex_);
        max_bytes_ = max_bytes;
        EvictIfNeededLocked();
    }

    size_t MaxBytes() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return max_bytes_;
    }

    size_t CurrentBytes() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return current_bytes_;
    }

    size_t Count() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return map_.size();
    }

    bool Contains(const Key& key) const {
        std::lock_guard<std::mutex> lock(mutex_);
        return map_.find(key) != map_.end();
    }

    std::optional<Value> Get(const Key& key) {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = map_.find(key);
        if (it == map_.end()) return std::nullopt;
        order_.splice(order_.begin(), order_, it->second);
        return it->second->value;
    }

    // Touch without copying Value
    bool Touch(const Key& key) {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = map_.find(key);
        if (it == map_.end()) return false;
        order_.splice(order_.begin(), order_, it->second);
        return true;
    }

    void Put(const Key& key, Value value) {
        std::lock_guard<std::mutex> lock(mutex_);
        size_t sz = size_fn_ ? size_fn_(value) : 1;

        auto it = map_.find(key);
        if (it != map_.end()) {
            current_bytes_ -= it->second->bytes;
            if (on_evict_) on_evict_(it->second->key, std::move(it->second->value));
            order_.erase(it->second);
            map_.erase(it);
        }

        // If a single item exceeds max_bytes_, evict everything else and still allow
        // keeping the current item if max_bytes_ > 0 so the active page can display.
        if (max_bytes_ == 0) {
            if (on_evict_) on_evict_(key, std::move(value));
            return;
        }

        order_.push_front(Entry{key, std::move(value), sz});
        map_[key] = order_.begin();
        current_bytes_ += sz;

        EvictIfNeededLocked();
    }

    bool Erase(const Key& key) {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = map_.find(key);
        if (it == map_.end()) return false;
        current_bytes_ -= it->second->bytes;
        if (on_evict_) on_evict_(it->second->key, std::move(it->second->value));
        order_.erase(it->second);
        map_.erase(it);
        return true;
    }

    void Clear() {
        std::lock_guard<std::mutex> lock(mutex_);
        if (on_evict_) {
            for (auto& e : order_) {
                on_evict_(e.key, std::move(e.value));
            }
        }
        order_.clear();
        map_.clear();
        current_bytes_ = 0;
    }

private:
    struct Entry {
        Key key;
        Value value;
        size_t bytes = 0;
    };

    void EvictIfNeededLocked() {
        while (current_bytes_ > max_bytes_ && order_.size() > 1) {
            auto& back = order_.back();
            current_bytes_ -= back.bytes;
            if (on_evict_) on_evict_(back.key, std::move(back.value));
            map_.erase(back.key);
            order_.pop_back();
        }
    }

    mutable std::mutex mutex_;
    size_t max_bytes_ = 0;
    size_t current_bytes_ = 0;
    SizeFunc size_fn_;
    EvictCallback on_evict_;
    std::list<Entry> order_;
    std::unordered_map<Key, typename std::list<Entry>::iterator> map_;
};

} // namespace koma
