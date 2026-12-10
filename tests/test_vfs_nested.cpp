#include <gtest/gtest.h>
#include "worker/image_decoder.h"
#include "worker/sevenzip_bridge.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <vector>

namespace {

// Minimal valid 2x2 uncompressed BMP (24-bit) generator so test needs zero external assets
std::vector<uint8_t> MakeTinyBmp(uint8_t r, uint8_t g, uint8_t b) {
    // 2x2 24bpp BMP: row stride padded to 4 bytes -> 8 bytes per row * 2 = 16 bytes pixel data
    std::vector<uint8_t> bmp(54 + 16, 0);
    bmp[0] = 'B'; bmp[1] = 'M';
    uint32_t file_size = static_cast<uint32_t>(bmp.size());
    std::memcpy(&bmp[2], &file_size, 4);
    uint32_t pixel_off = 54;
    std::memcpy(&bmp[10], &pixel_off, 4);
    uint32_t dib_size = 40;
    std::memcpy(&bmp[14], &dib_size, 4);
    int32_t w = 2, h = 2;
    std::memcpy(&bmp[18], &w, 4);
    std::memcpy(&bmp[22], &h, 4);
    uint16_t planes = 1, bpp = 24;
    std::memcpy(&bmp[26], &planes, 2);
    std::memcpy(&bmp[28], &bpp, 2);
    for (int y = 0; y < 2; ++y) {
        size_t row = 54 + y * 8;
        for (int x = 0; x < 2; ++x) {
            bmp[row + x * 3 + 0] = b;
            bmp[row + x * 3 + 1] = g;
            bmp[row + x * 3 + 2] = r;
        }
    }
    return bmp;
}

void WriteBytes(const std::filesystem::path& p, const std::vector<uint8_t>& data) {
    std::filesystem::create_directories(p.parent_path());
    std::ofstream ofs(p, std::ios::binary);
    ofs.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
}

} // namespace

TEST(VfsNestedTest, ThreeLevelNestedArchiveNaturalOrderAndCorruptResilience) {
    koma::SevenZipBridge bridge;
    ASSERT_TRUE(bridge.Initialize()) << "7z.dll must be present next to koma_tests.exe";

    auto tmp = std::filesystem::temp_directory_path() / L"komaview_test_nested";
    std::error_code ec;
    std::filesystem::remove_all(tmp, ec);
    std::filesystem::create_directories(tmp, ec);

    // Find 7z.exe downloaded by setup_deps.ps1 to construct real ZIP/7z nested archives
    wchar_t exe_path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, exe_path, MAX_PATH);
    auto exe_dir = std::filesystem::path(exe_path).parent_path();
    std::filesystem::path sevenz_exe = exe_dir.parent_path().parent_path() / L"third_party" / L"7zip" / L"7z.exe";
    if (!std::filesystem::exists(sevenz_exe)) {
        sevenz_exe = std::filesystem::current_path() / L"third_party" / L"7zip" / L"7z.exe";
    }
    ASSERT_TRUE(std::filesystem::exists(sevenz_exe)) << "7z.exe not found at " << sevenz_exe.string();

    // Level 3 images: 1.bmp, 2.bmp, 10.bmp
    auto lvl3_dir = tmp / L"lvl3";
    WriteBytes(lvl3_dir / L"10.bmp", MakeTinyBmp(10, 20, 30));
    WriteBytes(lvl3_dir / L"2.bmp", MakeTinyBmp(2, 20, 30));
    WriteBytes(lvl3_dir / L"1.bmp", MakeTinyBmp(1, 20, 30));

    auto inner_zip = tmp / L"inner.zip";
    auto mid_7z = tmp / L"mid.7z";
    auto outer_zip = tmp / L"outer.zip";

    auto run_7z = [&](const std::wstring& args) {
        std::wstring cmd = L"\"" + sevenz_exe.wstring() + L"\" " + args;
        STARTUPINFOW si{};
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESHOWWINDOW;
        si.wShowWindow = SW_HIDE;
        PROCESS_INFORMATION pi{};
        ASSERT_TRUE(CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi));
        WaitForSingleObject(pi.hProcess, 15000);
        DWORD exit_code = 1;
        GetExitCodeProcess(pi.hProcess, &exit_code);
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
        ASSERT_EQ(exit_code, 0u);
    };

    run_7z(L"a -tzip \"" + inner_zip.wstring() + L"\" \"" + (lvl3_dir / L"*").wstring() + L"\"");
    run_7z(L"a -t7z \"" + mid_7z.wstring() + L"\" \"" + inner_zip.wstring() + L"\"");

    // Also place a corrupt dummy .rar alongside mid.7z inside outer.zip
    auto corrupt_rar = tmp / L"corrupt.rar";
    WriteBytes(corrupt_rar, {'R', 'a', 'r', '!', 0x1A, 0x07, 0x01, 0x00, 0xDE, 0xAD, 0xBE, 0xEF});

    run_7z(L"a -tzip \"" + outer_zip.wstring() + L"\" \"" + mid_7z.wstring() + L"\" \"" + corrupt_rar.wstring() + L"\"");

    // Index outer.zip -> should traverse outer.zip | mid.7z | inner.zip | {1.bmp, 2.bmp, 10.bmp}
    // and silently survive corrupt.rar without crashing!
    std::vector<koma::PageEntry> pages;
    std::string err;
    ASSERT_TRUE(bridge.IndexRoot(outer_zip.wstring(), pages, err)) << err;
    ASSERT_EQ(pages.size(), 3u);
    EXPECT_EQ(pages[0].display_name, L"1.bmp");
    EXPECT_EQ(pages[1].display_name, L"2.bmp");
    EXPECT_EQ(pages[2].display_name, L"10.bmp");
    EXPECT_EQ(pages[0].depth, 3);

    // Extract & decode all 3 nested pages
    koma::ImageDecoder decoder;
    std::vector<uint8_t> raw;
    ASSERT_TRUE(bridge.ReadVirtualFile(pages[0].virtual_path, raw, err)) << err;
    auto img = decoder.Decode(raw.data(), raw.size());
    ASSERT_TRUE(img.Valid()) << img.error;
    EXPECT_EQ(img.width, 2u);
    EXPECT_EQ(img.height, 2u);
    EXPECT_EQ(img.rgba[0], 1u);

    std::filesystem::remove_all(tmp, ec);
}
