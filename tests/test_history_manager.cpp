#include <gtest/gtest.h>
#include "app/history_manager.h"

#include <filesystem>

TEST(HistoryManagerTest, PerFilePositionSaveAndRestoreRoundtrip) {
    auto tmp_file = std::filesystem::temp_directory_path() / L"komaview_test_history.json";
    std::error_code ec;
    std::filesystem::remove(tmp_file, ec);

    {
        koma::HistoryManager hm;
        hm.RecordOpen(L"D:\\Manga\\Vol01.zip", false, 180, 0);
        hm.UpdatePage(L"D:\\Manga\\Vol01.zip", 41, 180);

        hm.RecordOpen(L"D:\\Manga\\Vol02.pdf", false, 200, 12);
        hm.RecordOpen(L"D:\\Manga\\FolderA\\", true, 50, 9);

        ASSERT_TRUE(hm.Save(tmp_file.wstring()));
    }

    {
        koma::HistoryManager hm2;
        ASSERT_TRUE(hm2.Load(tmp_file.wstring()));

        // Case-insensitive & slash-normalized lookup
        auto p1 = hm2.GetSavedPage(L"d:/manga/vol01.zip");
        ASSERT_TRUE(p1.has_value());
        EXPECT_EQ(*p1, 41);

        auto p2 = hm2.GetSavedPage(L"D:\\Manga\\Vol02.pdf");
        ASSERT_TRUE(p2.has_value());
        EXPECT_EQ(*p2, 12);

        auto pf = hm2.GetSavedPage(L"D:\\Manga\\FolderA");
        ASSERT_TRUE(pf.has_value());
        EXPECT_EQ(*pf, 9);

        // Recent files: Vol02.pdf should be first (most recent), then Vol01.zip
        ASSERT_EQ(hm2.RecentFiles().size(), 2u);
        EXPECT_EQ(hm2.RecentFiles()[0].display_name, L"Vol02.pdf");
        EXPECT_EQ(hm2.RecentFiles()[1].display_name, L"Vol01.zip");
        EXPECT_EQ(hm2.RecentFiles()[1].page_index, 41);

        // Recent folders: FolderA first, then parent folder D:\Manga recorded from archives
        ASSERT_EQ(hm2.RecentFolders().size(), 2u);
        EXPECT_EQ(hm2.RecentFolders()[0].display_name, L"FolderA");
        EXPECT_EQ(hm2.RecentFolders()[1].display_name, L"Manga");
    }

    std::filesystem::remove(tmp_file, ec);
}

TEST(HistoryManagerTest, DeduplicatesAndRespectsMaxLimit) {
    koma::HistoryManager hm;
    for (int i = 0; i < 65; ++i) {
        hm.RecordOpen(L"C:\\Books\\Vol" + std::to_wstring(i) + L".zip", false, 100, i);
    }
    EXPECT_EQ(hm.RecentFiles().size(), koma::HistoryManager::kMaxRecentFiles);
    EXPECT_EQ(hm.RecentFiles().front().display_name, L"Vol64.zip");

    // Re-opening Vol50 moves it to front without duplicating
    hm.RecordOpen(L"C:\\Books\\Vol50.zip", false, 100, 77);
    EXPECT_EQ(hm.RecentFiles().size(), koma::HistoryManager::kMaxRecentFiles);
    EXPECT_EQ(hm.RecentFiles().front().display_name, L"Vol50.zip");
    EXPECT_EQ(hm.RecentFiles().front().page_index, 77);

    hm.RemoveFileHistory(L"C:\\Books\\Vol50.zip");
    EXPECT_EQ(hm.RecentFiles().size(), koma::HistoryManager::kMaxRecentFiles - 1);
}

TEST(HistoryManagerTest, NormalizePathKeyHandlesPrefixesAndRelativeSegments) {
    auto k1 = koma::HistoryManager::NormalizePathKey(L"D:\\Manga\\Vol01.zip");
    auto k2 = koma::HistoryManager::NormalizePathKey(L"\\\\?\\D:\\Manga\\Vol01.zip");
    auto k3 = koma::HistoryManager::NormalizePathKey(L"d:/manga/Sub/../Vol01.zip");
    auto k4 = koma::HistoryManager::NormalizePathKey(L"D:\\Manga\\\\Vol01.zip");

    EXPECT_EQ(k1, k2);
    EXPECT_EQ(k1, k3);
    EXPECT_EQ(k1, k4);
}

TEST(HistoryManagerTest, DirtyFlagAvoidsRedundantSaves) {
    auto tmp_file = std::filesystem::temp_directory_path() / L"komaview_test_dirty_history.json";
    std::error_code ec;
    std::filesystem::remove(tmp_file, ec);

    koma::HistoryManager hm;
    EXPECT_FALSE(hm.IsDirty());
    EXPECT_TRUE(hm.SaveIfDirty(tmp_file.wstring()));
    EXPECT_FALSE(std::filesystem::exists(tmp_file, ec));

    hm.RecordOpen(L"D:\\Manga\\Book.rar", false, 300, 10);
    EXPECT_TRUE(hm.IsDirty());
    ASSERT_TRUE(hm.SaveIfDirty(tmp_file.wstring()));
    EXPECT_FALSE(hm.IsDirty());
    ASSERT_TRUE(std::filesystem::exists(tmp_file, ec));

    // Updating to the exact same page must not mark dirty
    hm.UpdatePage(L"D:\\Manga\\Book.rar", 10, 300);
    EXPECT_FALSE(hm.IsDirty());

    // Advancing to a new page marks dirty and saves cleanly
    hm.UpdatePage(L"D:\\Manga\\Book.rar", 42, 300);
    EXPECT_TRUE(hm.IsDirty());
    ASSERT_TRUE(hm.SaveIfDirty(tmp_file.wstring()));
    EXPECT_FALSE(hm.IsDirty());

    koma::HistoryManager verify;
    ASSERT_TRUE(verify.Load(tmp_file.wstring()));
    auto p = verify.GetSavedPage(L"D:\\Manga\\Book.rar");
    ASSERT_TRUE(p.has_value());
    EXPECT_EQ(*p, 42);

    std::filesystem::remove(tmp_file, ec);
}

TEST(HistoryManagerTest, ConcurrentWindowsMergeWithoutClobbering) {
    auto tmp_file = std::filesystem::temp_directory_path() / L"komaview_test_merge_history.json";
    std::error_code ec;
    std::filesystem::remove(tmp_file, ec);

    // Initial state on disk
    {
        koma::HistoryManager init;
        init.RecordOpen(L"D:\\Manga\\Vol01.rar", false, 200, 5);
        init.RecordOpen(L"D:\\Manga\\Vol02.rar", false, 200, 10);
        ASSERT_TRUE(init.Save(tmp_file.wstring()));
    }

    // Two windows load the same initial history.json
    koma::HistoryManager winA;
    koma::HistoryManager winB;
    ASSERT_TRUE(winA.Load(tmp_file.wstring()));
    ASSERT_TRUE(winB.Load(tmp_file.wstring()));

    // Window A advances Vol01 and saves
    winA.UpdatePage(L"D:\\Manga\\Vol01.rar", 120, 200);
    ASSERT_TRUE(winA.Save(tmp_file.wstring()));

    // Window B advances Vol02 and saves later (must NOT wipe Window A's progress on Vol01)
    winB.UpdatePage(L"D:\\Manga\\Vol02.rar", 88, 200);
    ASSERT_TRUE(winB.Save(tmp_file.wstring()));

    // Reloading must contain both windows' updates
    koma::HistoryManager final_hm;
    ASSERT_TRUE(final_hm.Load(tmp_file.wstring()));
    auto p1 = final_hm.GetSavedPage(L"D:\\Manga\\Vol01.rar");
    auto p2 = final_hm.GetSavedPage(L"D:\\Manga\\Vol02.rar");
    ASSERT_TRUE(p1.has_value());
    ASSERT_TRUE(p2.has_value());
    EXPECT_EQ(*p1, 120);
    EXPECT_EQ(*p2, 88);

    // Window A calls ReloadMerge and sees Window B's update without losing its own
    ASSERT_TRUE(winA.ReloadMerge(tmp_file.wstring()));
    EXPECT_EQ(winA.GetSavedPage(L"D:\\Manga\\Vol01.rar").value_or(-1), 120);
    EXPECT_EQ(winA.GetSavedPage(L"D:\\Manga\\Vol02.rar").value_or(-1), 88);

    std::filesystem::remove(tmp_file, ec);
}
