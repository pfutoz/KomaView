#include <gtest/gtest.h>
#include "common/lru_cache.h"

#include <vector>

TEST(LruCacheTest, EnforcesByteBudgetAndEvictsOldest) {
    std::vector<int> evicted;
    koma::LruCache<int, std::vector<uint8_t>> cache(
        100,
        [](const std::vector<uint8_t>& v) { return v.size(); },
        [&](const int& k, std::vector<uint8_t>&&) { evicted.push_back(k); });

    cache.Put(1, std::vector<uint8_t>(40));
    cache.Put(2, std::vector<uint8_t>(40));
    EXPECT_EQ(cache.CurrentBytes(), 80u);

    // Touch key 1 so key 2 becomes LRU
    EXPECT_TRUE(cache.Get(1).has_value());

    // Inserting key 3 (40 bytes) exceeds 100 -> must evict key 2
    cache.Put(3, std::vector<uint8_t>(40));
    EXPECT_EQ(cache.CurrentBytes(), 80u);
    EXPECT_FALSE(cache.Contains(2));
    EXPECT_TRUE(cache.Contains(1));
    EXPECT_TRUE(cache.Contains(3));
    ASSERT_EQ(evicted.size(), 1u);
    EXPECT_EQ(evicted[0], 2);
}
