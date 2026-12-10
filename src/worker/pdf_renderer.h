#pragma once

#include "common/vfs_types.h"

#include <cstdint>
#include <list>
#include <memory>
#include <mutex>
#include <string>
#include <vector>
#include <windows.h>

namespace koma {

// Dynamically loads pdfium.dll (Google Chrome's PDF engine) inside KomaWorker.exe.
// Supports both disk PDFs and in-memory PDFs extracted from nested ZIP/RAR/7z archives.
class PdfRenderer {
public:
    PdfRenderer() = default;
    ~PdfRenderer();

    PdfRenderer(const PdfRenderer&) = delete;
    PdfRenderer& operator=(const PdfRenderer&) = delete;

    bool Initialize(const std::wstring& dll_path = L"");
    void Shutdown();
    bool IsInitialized() const { return initialized_; }

    int GetPageCountFromFile(const std::wstring& file_path);
    int GetPageCountFromMemory(const uint8_t* data, size_t size);

    // Renders a 0-based page index from in-memory PDF bytes (caches open FPDF_DOCUMENT by cache_key).
    // If max_dim == 0, renders at high quality (target long edge ~2200px).
    DecodedImage RenderPageFromMemory(const std::wstring& cache_key, const std::vector<uint8_t>& pdf_bytes,
                                      int page_index, uint32_t max_dim = 0);

    // Renders a 0-based page index from a PDF file on disk (caches open FPDF_DOCUMENT).
    DecodedImage RenderPageFromFile(const std::wstring& file_path, int page_index, uint32_t max_dim = 0);

    void ClearCache();

private:
    struct CachedDoc {
        std::wstring key;
        std::vector<uint8_t> backing_bytes; // kept alive for FPDF_LoadMemDocument
        void* doc = nullptr;
        int page_count = 0;
    };

    CachedDoc* GetOrOpenDocLocked(const std::wstring& key, const std::vector<uint8_t>* mem_bytes, bool is_file);
    DecodedImage RenderDocPageLocked(void* doc, int page_index, uint32_t max_dim);

    HMODULE module_ = nullptr;
    bool initialized_ = false;
    std::mutex mutex_;
    std::list<CachedDoc> doc_cache_;

    // Dynamic PDFium C API function pointers
    void(__stdcall* fn_init_)() = nullptr;
    void(__stdcall* fn_destroy_)() = nullptr;
    void*(__stdcall* fn_load_mem_)(const void*, int, const char*) = nullptr;
    void(__stdcall* fn_close_doc_)(void*) = nullptr;
    int(__stdcall* fn_get_page_count_)(void*) = nullptr;
    void*(__stdcall* fn_load_page_)(void*, int) = nullptr;
    void(__stdcall* fn_close_page_)(void*) = nullptr;
    float(__stdcall* fn_get_width_f_)(void*) = nullptr;
    float(__stdcall* fn_get_height_f_)(void*) = nullptr;
    void*(__stdcall* fn_bmp_create_ex_)(int, int, int, void*, int) = nullptr;
    int(__stdcall* fn_bmp_fill_rect_)(void*, int, int, int, int, unsigned long) = nullptr;
    void(__stdcall* fn_render_bmp_)(void*, void*, int, int, int, int, int, int) = nullptr;
    void(__stdcall* fn_bmp_destroy_)(void*) = nullptr;
};

} // namespace koma
