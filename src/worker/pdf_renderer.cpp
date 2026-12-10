#include "worker/pdf_renderer.h"
#include "common/logger.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>

namespace koma {

namespace {
constexpr int kFPDFBitmap_BGRA = 4;
constexpr int kFPDF_ANNOT = 0x01;
constexpr int kFPDF_LCD_TEXT = 0x02;
constexpr size_t kMaxCachedDocs = 2;
} // namespace

PdfRenderer::~PdfRenderer() {
    Shutdown();
}

bool PdfRenderer::Initialize(const std::wstring& dll_path) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (initialized_) return true;

    std::vector<std::wstring> candidates;
    if (!dll_path.empty()) candidates.push_back(dll_path);

    wchar_t exe_path[MAX_PATH]{};
    if (GetModuleFileNameW(nullptr, exe_path, MAX_PATH) > 0) {
        auto dir = std::filesystem::path(exe_path).parent_path();
        candidates.push_back((dir / L"pdfium.dll").wstring());
        candidates.push_back((dir.parent_path().parent_path() / L"third_party" / L"pdfium" / L"bin" / L"pdfium.dll").wstring());
    }
    candidates.push_back(L"pdfium.dll");

    for (const auto& c : candidates) {
        HMODULE mod = LoadLibraryW(c.c_str());
        if (!mod) continue;

        auto load = [&](auto& fn, const char* name) -> bool {
            fn = reinterpret_cast<std::remove_reference_t<decltype(fn)>>(GetProcAddress(mod, name));
            return fn != nullptr;
        };

        bool ok =
            load(fn_init_, "FPDF_InitLibrary") &&
            load(fn_destroy_, "FPDF_DestroyLibrary") &&
            load(fn_load_mem_, "FPDF_LoadMemDocument") &&
            load(fn_close_doc_, "FPDF_CloseDocument") &&
            load(fn_get_page_count_, "FPDF_GetPageCount") &&
            load(fn_load_page_, "FPDF_LoadPage") &&
            load(fn_close_page_, "FPDF_ClosePage") &&
            load(fn_get_width_f_, "FPDF_GetPageWidthF") &&
            load(fn_get_height_f_, "FPDF_GetPageHeightF") &&
            load(fn_bmp_create_ex_, "FPDFBitmap_CreateEx") &&
            load(fn_bmp_fill_rect_, "FPDFBitmap_FillRect") &&
            load(fn_render_bmp_, "FPDF_RenderPageBitmap") &&
            load(fn_bmp_destroy_, "FPDFBitmap_Destroy");

        if (ok) {
            module_ = mod;
            fn_init_();
            initialized_ = true;
            KOMA_LOG_INFO("PDF", "PDFium initialized from %s", WideToUtf8(c).c_str());
            return true;
        }
        FreeLibrary(mod);
    }

    KOMA_LOG_WARN("PDF", "pdfium.dll not found; PDF support disabled.");
    return false;
}

void PdfRenderer::Shutdown() {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& d : doc_cache_) {
        if (d.doc && fn_close_doc_) fn_close_doc_(d.doc);
    }
    doc_cache_.clear();
    if (initialized_ && fn_destroy_) {
        fn_destroy_();
    }
    initialized_ = false;
    if (module_) {
        FreeLibrary(module_);
        module_ = nullptr;
    }
}

void PdfRenderer::ClearCache() {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& d : doc_cache_) {
        if (d.doc && fn_close_doc_) fn_close_doc_(d.doc);
    }
    doc_cache_.clear();
}

int PdfRenderer::GetPageCountFromFile(const std::wstring& file_path) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!initialized_) return 0;
    auto* cd = GetOrOpenDocLocked(file_path, nullptr, true);
    return cd ? cd->page_count : 0;
}

int PdfRenderer::GetPageCountFromMemory(const uint8_t* data, size_t size) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!initialized_ || !data || size == 0 || size > 512ull * 1024 * 1024) return 0;
    void* doc = fn_load_mem_(data, static_cast<int>(size), nullptr);
    if (!doc) return 0;
    int count = fn_get_page_count_(doc);
    fn_close_doc_(doc);
    return count;
}

PdfRenderer::CachedDoc* PdfRenderer::GetOrOpenDocLocked(const std::wstring& key,
                                                        const std::vector<uint8_t>* mem_bytes,
                                                        bool is_file) {
    for (auto it = doc_cache_.begin(); it != doc_cache_.end(); ++it) {
        if (it->key == key) {
            doc_cache_.splice(doc_cache_.begin(), doc_cache_, it);
            return &doc_cache_.front();
        }
    }

    CachedDoc entry;
    entry.key = key;
    if (is_file) {
        std::ifstream ifs(std::filesystem::path(key), std::ios::binary | std::ios::ate);
        if (!ifs) return nullptr;
        auto sz = ifs.tellg();
        if (sz <= 0 || static_cast<uint64_t>(sz) > 512ull * 1024 * 1024) return nullptr;
        ifs.seekg(0, std::ios::beg);
        entry.backing_bytes.resize(static_cast<size_t>(sz));
        ifs.read(reinterpret_cast<char*>(entry.backing_bytes.data()), sz);
    } else if (mem_bytes && !mem_bytes->empty()) {
        entry.backing_bytes = *mem_bytes;
    } else {
        return nullptr;
    }

    entry.doc = fn_load_mem_(entry.backing_bytes.data(), static_cast<int>(entry.backing_bytes.size()), nullptr);
    if (!entry.doc) return nullptr;
    entry.page_count = fn_get_page_count_(entry.doc);

    doc_cache_.push_front(std::move(entry));
    while (doc_cache_.size() > kMaxCachedDocs) {
        auto& back = doc_cache_.back();
        if (back.doc) fn_close_doc_(back.doc);
        doc_cache_.pop_back();
    }
    return &doc_cache_.front();
}

DecodedImage PdfRenderer::RenderDocPageLocked(void* doc, int page_index, uint32_t max_dim) {
    DecodedImage out;
    if (!doc || page_index < 0) {
        out.error = "Invalid PDF document or page index";
        return out;
    }

    void* page = fn_load_page_(doc, page_index);
    if (!page) {
        out.error = "FPDF_LoadPage failed";
        return out;
    }

    float pt_w = fn_get_width_f_(page);
    float pt_h = fn_get_height_f_(page);
    if (pt_w <= 1.0f || pt_h <= 1.0f) {
        fn_close_page_(page);
        out.error = "Invalid PDF page dimensions";
        return out;
    }

    // Target resolution: thumbnail max_dim, or high-clarity 2200px long edge for manga reading
    const float target_long = (max_dim > 0) ? static_cast<float>(max_dim) : 2200.0f;
    const float scale = target_long / (std::max)(pt_w, pt_h);
    const uint32_t w = std::clamp(static_cast<uint32_t>(std::round(pt_w * scale)), 1u, 8192u);
    const uint32_t h = std::clamp(static_cast<uint32_t>(std::round(pt_h * scale)), 1u, 8192u);

    std::vector<uint8_t> bgra(static_cast<size_t>(w) * h * 4, 255);
    void* bmp = fn_bmp_create_ex_(static_cast<int>(w), static_cast<int>(h), kFPDFBitmap_BGRA,
                                  bgra.data(), static_cast<int>(w * 4));
    if (!bmp) {
        fn_close_page_(page);
        out.error = "FPDFBitmap_CreateEx failed";
        return out;
    }

    // Fill crisp white page background before rendering
    fn_bmp_fill_rect_(bmp, 0, 0, static_cast<int>(w), static_cast<int>(h), 0xFFFFFFFFu);
    fn_render_bmp_(bmp, page, 0, 0, static_cast<int>(w), static_cast<int>(h), 0, kFPDF_ANNOT | kFPDF_LCD_TEXT);
    fn_bmp_destroy_(bmp);
    fn_close_page_(page);

    // Convert BGRA -> RGBA in-place
    const size_t pixels = static_cast<size_t>(w) * h;
    for (size_t i = 0; i < pixels; ++i) {
        std::swap(bgra[i * 4 + 0], bgra[i * 4 + 2]);
        bgra[i * 4 + 3] = 255;
    }

    out.width = w;
    out.height = h;
    out.rgba = std::move(bgra);
    return out;
}

DecodedImage PdfRenderer::RenderPageFromMemory(const std::wstring& cache_key,
                                               const std::vector<uint8_t>& pdf_bytes,
                                               int page_index, uint32_t max_dim) {
    std::lock_guard<std::mutex> lock(mutex_);
    DecodedImage out;
    if (!initialized_) {
        out.error = "PDFium is not initialized";
        return out;
    }
    auto* cd = GetOrOpenDocLocked(cache_key, &pdf_bytes, false);
    if (!cd) {
        out.error = "Failed to open PDF from memory";
        return out;
    }
    return RenderDocPageLocked(cd->doc, page_index, max_dim);
}

DecodedImage PdfRenderer::RenderPageFromFile(const std::wstring& file_path,
                                             int page_index, uint32_t max_dim) {
    std::lock_guard<std::mutex> lock(mutex_);
    DecodedImage out;
    if (!initialized_) {
        out.error = "PDFium is not initialized";
        return out;
    }
    auto* cd = GetOrOpenDocLocked(file_path, nullptr, true);
    if (!cd) {
        out.error = "Failed to open PDF file";
        return out;
    }
    return RenderDocPageLocked(cd->doc, page_index, max_dim);
}

} // namespace koma
