#include <gtest/gtest.h>
#include "common/logger.h"
#include "worker/pdf_renderer.h"
#include "worker/sevenzip_bridge.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {

// Builds a minimal standards-compliant 2-page PDF with valid xref offsets
std::vector<uint8_t> MakeMinimalTwoPagePdf() {
    std::string pdf = "%PDF-1.4\n";
    std::vector<size_t> offsets;

    auto add_obj = [&](const std::string& body) {
        offsets.push_back(pdf.size());
        pdf += body;
    };

    add_obj("1 0 obj\n<< /Type /Catalog /Pages 2 0 R >>\nendobj\n");
    add_obj("2 0 obj\n<< /Type /Pages /Kids [3 0 R 4 0 R] /Count 2 >>\nendobj\n");
    add_obj("3 0 obj\n<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 300] >>\nendobj\n");
    add_obj("4 0 obj\n<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 300] >>\nendobj\n");

    size_t xref_pos = pdf.size();
    pdf += "xref\n0 5\n0000000000 65535 f \n";
    for (size_t off : offsets) {
        char line[32]{};
        snprintf(line, sizeof(line), "%010zu 00000 n \n", off);
        pdf += line;
    }
    pdf += "trailer\n<< /Size 5 /Root 1 0 R >>\nstartxref\n" + std::to_string(xref_pos) + "\n%%EOF\n";
    return std::vector<uint8_t>(pdf.begin(), pdf.end());
}

} // namespace

TEST(PdfRendererTest, RendersInMemoryAndDiskPdfPages) {
    koma::PdfRenderer pdf;
    ASSERT_TRUE(pdf.Initialize()) << "pdfium.dll must be present next to koma_tests.exe";

    auto bytes = MakeMinimalTwoPagePdf();
    EXPECT_EQ(pdf.GetPageCountFromMemory(bytes.data(), bytes.size()), 2);

    auto img = pdf.RenderPageFromMemory(L"mem://test.pdf", bytes, 0, 240);
    ASSERT_TRUE(img.Valid()) << img.error;
    EXPECT_EQ(img.height, 240u);
    EXPECT_EQ(img.width, 160u);
    // White page background
    EXPECT_EQ(img.rgba[0], 255);
    EXPECT_EQ(img.rgba[1], 255);
    EXPECT_EQ(img.rgba[2], 255);
    EXPECT_EQ(img.rgba[3], 255);

    // Test SevenZipBridge indexing a disk PDF file into 2 virtual pages
    auto tmp_pdf = std::filesystem::temp_directory_path() / L"komaview_test_sample.pdf";
    {
        std::ofstream ofs(tmp_pdf, std::ios::binary);
        ofs.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    }

    koma::SevenZipBridge bridge;
    bridge.SetPdfRenderer(&pdf);
    std::vector<koma::PageEntry> pages;
    std::string err;
    ASSERT_TRUE(bridge.IndexRoot(tmp_pdf.wstring(), pages, err)) << err;
    ASSERT_EQ(pages.size(), 2u);
    EXPECT_EQ(pages[0].display_name, L"Page 0001");
    EXPECT_EQ(pages[1].display_name, L"Page 0002");

    std::error_code ec;
    std::filesystem::remove(tmp_pdf, ec);
}

TEST(LoggerToggleTest, RespectsEnableDisableState) {
    koma::Logger::Initialize(L"KomaTestToggle", false);
    EXPECT_FALSE(koma::Logger::IsEnabled());
    koma::Logger::SetEnabled(true);
    EXPECT_TRUE(koma::Logger::IsEnabled());
    koma::Logger::SetEnabled(false);
    EXPECT_FALSE(koma::Logger::IsEnabled());
    koma::Logger::Shutdown();
}
