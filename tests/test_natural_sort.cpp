#include <gtest/gtest.h>
#include "common/natural_sort.h"

#include <algorithm>
#include <vector>

TEST(NaturalSortTest, NumericOrder) {
    std::vector<std::wstring> names = {
        L"page10.jpg", L"page2.jpg", L"page1.jpg", L"page20.jpg", L"page3.jpg"
    };
    std::sort(names.begin(), names.end(), koma::LessNatural);
    ASSERT_EQ(names.size(), 5u);
    EXPECT_EQ(names[0], L"page1.jpg");
    EXPECT_EQ(names[1], L"page2.jpg");
    EXPECT_EQ(names[2], L"page3.jpg");
    EXPECT_EQ(names[3], L"page10.jpg");
    EXPECT_EQ(names[4], L"page20.jpg");
}

TEST(NaturalSortTest, NestedVirtualPathOrder) {
    std::vector<std::wstring> paths = {
        L"D:\\Manga\\Series.zip|Vol10.rar|1.jpg",
        L"D:\\Manga\\Series.zip|Vol2.rar|10.jpg",
        L"D:\\Manga\\Series.zip|Vol2.rar|2.jpg",
        L"D:\\Manga\\Series.zip|Vol1.rar|1.jpg",
    };
    std::sort(paths.begin(), paths.end(), koma::LessVirtualPathNatural);
    EXPECT_EQ(paths[0], L"D:\\Manga\\Series.zip|Vol1.rar|1.jpg");
    EXPECT_EQ(paths[1], L"D:\\Manga\\Series.zip|Vol2.rar|2.jpg");
    EXPECT_EQ(paths[2], L"D:\\Manga\\Series.zip|Vol2.rar|10.jpg");
    EXPECT_EQ(paths[3], L"D:\\Manga\\Series.zip|Vol10.rar|1.jpg");
}
