#pragma once

#include "common/vfs_types.h"
#include "worker/solid_cache.h"

#include <cstdint>
#include <string>
#include <vector>
#include <windows.h>

namespace koma {

class PdfRenderer;

// Native C++ COM wrapper for 7z.dll supporting ZIP, RAR4, RAR5, 7z, TAR, etc.
// Supports recursive in-memory extraction of arbitrarily nested archives (up to kMaxNestDepth).
class SevenZipBridge {
public:
    static constexpr int kMaxNestDepth = 8;
    static constexpr uint64_t kMaxInMemoryArchiveBytes = 512ull * 1024 * 1024; // 512 MB safety cap

    SevenZipBridge();
    ~SevenZipBridge();

    SevenZipBridge(const SevenZipBridge&) = delete;
    SevenZipBridge& operator=(const SevenZipBridge&) = delete;

    // Load 7z.dll from given path or alongside current executable.
    bool Initialize(const std::wstring& dll_path = L"");
    bool IsInitialized() const { return module_ != nullptr && create_object_ != nullptr; }

    // Optional PDFium renderer for indexing disk & archive-nested PDFs into pages.
    void SetPdfRenderer(PdfRenderer* pdf) { pdf_ = pdf; }

    // Recursively index a filesystem path (single image, folder, or archive) into sorted PageEntries.
    bool IndexRoot(const std::wstring& root_path, std::vector<PageEntry>& out_pages, std::string& out_error);

    // Extract raw bytes of a file specified by virtual_path (with '|' delimiters for nested archives).
    bool ReadVirtualFile(const std::wstring& virtual_path, std::vector<uint8_t>& out_bytes, std::string& out_error);

    void ClearCache() { solid_cache_.Clear(); }

private:
    using CreateObjectFunc = HRESULT(WINAPI*)(const GUID* clsID, const GUID* interfaceID, void** outObject);

    bool IndexDirectory(const std::wstring& dir_path, std::vector<PageEntry>& out_pages);
    void AppendPdfPages(const std::wstring& pdf_vpath, int page_count, int depth, std::vector<PageEntry>& out_pages);
    bool IndexArchiveFromFile(const std::wstring& file_path, const std::wstring& virtual_prefix, int depth, std::vector<PageEntry>& out_pages);
    bool IndexArchiveFromMemory(const std::vector<uint8_t>& archive_bytes, const std::wstring& ext_hint,
                                const std::wstring& virtual_prefix, int depth, std::vector<PageEntry>& out_pages);

    bool ExtractEntryFromMemory(const std::vector<uint8_t>& archive_bytes, const std::wstring& ext_hint,
                                const std::wstring& archive_cache_key, const std::wstring& target_internal_path,
                                std::vector<uint8_t>& out_bytes, std::string& out_error);
    bool ExtractEntryFromFile(const std::wstring& file_path, const std::wstring& target_internal_path,
                              std::vector<uint8_t>& out_bytes, std::string& out_error);

    HMODULE module_ = nullptr;
    CreateObjectFunc create_object_ = nullptr;
    SolidArchiveCache solid_cache_;
    PdfRenderer* pdf_ = nullptr;
};

} // namespace koma
