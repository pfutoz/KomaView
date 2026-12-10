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
