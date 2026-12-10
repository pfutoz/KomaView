#include "worker/solid_cache.h"

namespace koma {

SolidArchiveCache::SolidArchiveCache(size_t max_bytes)
    : cache_(max_bytes, [](const std::shared_ptr<CachedArchiveContents>& v) {
          return v ? v->total_bytes : 0;
      }) {}

std::shared_ptr<CachedArchiveContents> SolidArchiveCache::Get(const std::wstring& archive_key) {
    auto res = cache_.Get(archive_key);
    return res.value_or(nullptr);
}

void SolidArchiveCache::Put(const std::wstring& archive_key, std::shared_ptr<CachedArchiveContents> contents) {
    if (!contents) return;
    cache_.Put(archive_key, std::move(contents));
}

void SolidArchiveCache::Clear() {
    cache_.Clear();
}

} // namespace koma
