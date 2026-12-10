#pragma once

#include "common/lru_cache.h"

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace koma {

// Caches extracted archive entries in memory (especially useful for solid 7z/RAR archives
// and nested archives so subsequent page reads are instant).
struct CachedArchiveContents {
    std::unordered_map<std::wstring, std::vector<uint8_t>> entries; // normalized internal path -> bytes
    size_t total_bytes = 0;
};

class SolidArchiveCache {
public:
    explicit SolidArchiveCache(size_t max_bytes = 512ull * 1024 * 1024);

    std::shared_ptr<CachedArchiveContents> Get(const std::wstring& archive_key);
    void Put(const std::wstring& archive_key, std::shared_ptr<CachedArchiveContents> contents);
    void Clear();

private:
    LruCache<std::wstring, std::shared_ptr<CachedArchiveContents>> cache_;
};

} // namespace koma
