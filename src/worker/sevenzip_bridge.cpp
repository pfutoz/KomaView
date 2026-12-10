#include "worker/sevenzip_bridge.h"
#include "worker/pdf_renderer.h"
#include "common/natural_sort.h"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <unknwn.h>
#include <oleauto.h>

namespace koma {

namespace {

// 7-Zip COM GUIDs
// {23170F69-40C1-278A-0000-000000050000}
static const GUID kIID_IProgress = {0x23170F69, 0x40C1, 0x278A, {0x00, 0x00, 0x00, 0x00, 0x00, 0x05, 0x00, 0x00}};
// {23170F69-40C1-278A-0000-000300010000}
static const GUID kIID_ISequentialInStream = {0x23170F69, 0x40C1, 0x278A, {0x00, 0x00, 0x00, 0x03, 0x00, 0x01, 0x00, 0x00}};
// {23170F69-40C1-278A-0000-000300020000}
static const GUID kIID_ISequentialOutStream = {0x23170F69, 0x40C1, 0x278A, {0x00, 0x00, 0x00, 0x03, 0x00, 0x02, 0x00, 0x00}};
// {23170F69-40C1-278A-0000-000300030000}
static const GUID kIID_IInStream = {0x23170F69, 0x40C1, 0x278A, {0x00, 0x00, 0x00, 0x03, 0x00, 0x03, 0x00, 0x00}};
// {23170F69-40C1-278A-0000-000600100000}
static const GUID kIID_IArchiveOpenCallback = {0x23170F69, 0x40C1, 0x278A, {0x00, 0x00, 0x00, 0x06, 0x00, 0x10, 0x00, 0x00}};
// {23170F69-40C1-278A-0000-000600200000}
static const GUID kIID_IArchiveExtractCallback = {0x23170F69, 0x40C1, 0x278A, {0x00, 0x00, 0x00, 0x06, 0x00, 0x20, 0x00, 0x00}};
// {23170F69-40C1-278A-0000-000600600000}
static const GUID kIID_IInArchive = {0x23170F69, 0x40C1, 0x278A, {0x00, 0x00, 0x00, 0x06, 0x00, 0x60, 0x00, 0x00}};

GUID MakeFormatClsid(uint8_t format_id) {
    return GUID{0x23170F69, 0x40C1, 0x278A, {0x10, 0x00, 0x00, 0x01, 0x10, format_id, 0x00, 0x00}};
}

// 7-Zip Property IDs
constexpr PROPID kPidPath = 3;
constexpr PROPID kPidIsDir = 6;
constexpr PROPID kPidSize = 7;

// 7-Zip Minimal COM Interfaces
struct ISequentialInStream : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE Read(void* data, UINT32 size, UINT32* processedSize) = 0;
};

struct ISequentialOutStream : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE Write(const void* data, UINT32 size, UINT32* processedSize) = 0;
};

struct IInStream : public ISequentialInStream {
    virtual HRESULT STDMETHODCALLTYPE Seek(INT64 offset, UINT32 seekOrigin, UINT64* newPosition) = 0;
};

struct IProgress : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE SetTotal(UINT64 total) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetCompleted(const UINT64* completeValue) = 0;
};

struct IArchiveOpenCallback : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE SetTotal(const UINT64* files, const UINT64* bytes) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetCompleted(const UINT64* files, const UINT64* bytes) = 0;
};

struct IArchiveExtractCallback : public IProgress {
    virtual HRESULT STDMETHODCALLTYPE GetStream(UINT32 index, ISequentialOutStream** outStream, INT32 askExtractMode) = 0;
    virtual HRESULT STDMETHODCALLTYPE PrepareOperation(INT32 askExtractMode) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetOperationResult(INT32 opRes) = 0;
};

struct IInArchive : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE Open(IInStream* stream, const UINT64* maxCheckStartPosition, IArchiveOpenCallback* openCallback) = 0;
    virtual HRESULT STDMETHODCALLTYPE Close() = 0;
    virtual HRESULT STDMETHODCALLTYPE GetNumberOfItems(UINT32* numItems) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetProperty(UINT32 index, PROPID propID, PROPVARIANT* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE Extract(const UINT32* indices, UINT32 numItems, INT32 testMode, IArchiveExtractCallback* extractCallback) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetArchiveProperty(PROPID propID, PROPVARIANT* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetNumberOfProperties(UINT32* numProps) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetPropertyInfo(UINT32 index, BSTR* name, PROPID* propID, VARTYPE* varType) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetNumberOfArchiveProperties(UINT32* numProps) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetArchivePropertyInfo(UINT32 index, BSTR* name, PROPID* propID, VARTYPE* varType) = 0;
};

// In-memory IInStream implementation
class MemoryInStream final : public IInStream {
public:
    MemoryInStream(const uint8_t* data, size_t size) : data_(data), size_(size) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == kIID_ISequentialInStream || riid == kIID_IInStream) {
            *ppv = static_cast<IInStream*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++ref_; }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG r = --ref_;
        if (r == 0) delete this;
        return r;
    }

    HRESULT STDMETHODCALLTYPE Read(void* data, UINT32 size, UINT32* processedSize) override {
        if (pos_ >= size_) {
            if (processedSize) *processedSize = 0;
            return S_OK;
        }
        size_t avail = size_ - pos_;
        size_t to_read = (size < avail) ? size : avail;
        if (to_read > 0 && data) {
            std::memcpy(data, data_ + pos_, to_read);
        }
        pos_ += to_read;
        if (processedSize) *processedSize = static_cast<UINT32>(to_read);
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE Seek(INT64 offset, UINT32 seekOrigin, UINT64* newPosition) override {
        INT64 target = 0;
        switch (seekOrigin) {
            case STREAM_SEEK_SET: target = offset; break;
            case STREAM_SEEK_CUR: target = static_cast<INT64>(pos_) + offset; break;
            case STREAM_SEEK_END: target = static_cast<INT64>(size_) + offset; break;
            default: return STG_E_INVALIDFUNCTION;
        }
        if (target < 0) return HRESULT_FROM_WIN32(ERROR_NEGATIVE_SEEK);
        pos_ = static_cast<size_t>(target);
        if (newPosition) *newPosition = pos_;
        return S_OK;
    }

private:
    std::atomic<ULONG> ref_{1};
    const uint8_t* data_ = nullptr;
    size_t size_ = 0;
    size_t pos_ = 0;
};

// File-backed IInStream implementation
class FileInStream final : public IInStream {
public:
    explicit FileInStream(HANDLE file) : file_(file) {}
    ~FileInStream() {
        if (file_ != INVALID_HANDLE_VALUE) CloseHandle(file_);
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == kIID_ISequentialInStream || riid == kIID_IInStream) {
            *ppv = static_cast<IInStream*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++ref_; }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG r = --ref_;
        if (r == 0) delete this;
        return r;
    }

    HRESULT STDMETHODCALLTYPE Read(void* data, UINT32 size, UINT32* processedSize) override {
        DWORD read_bytes = 0;
        if (!ReadFile(file_, data, size, &read_bytes, nullptr)) {
            return HRESULT_FROM_WIN32(GetLastError());
        }
        if (processedSize) *processedSize = read_bytes;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE Seek(INT64 offset, UINT32 seekOrigin, UINT64* newPosition) override {
        DWORD method = FILE_BEGIN;
        if (seekOrigin == STREAM_SEEK_CUR) method = FILE_CURRENT;
        else if (seekOrigin == STREAM_SEEK_END) method = FILE_END;
        LARGE_INTEGER dist{}, out_pos{};
        dist.QuadPart = offset;
        if (!SetFilePointerEx(file_, dist, &out_pos, method)) {
            return HRESULT_FROM_WIN32(GetLastError());
        }
        if (newPosition) *newPosition = static_cast<UINT64>(out_pos.QuadPart);
        return S_OK;
    }

private:
    std::atomic<ULONG> ref_{1};
    HANDLE file_ = INVALID_HANDLE_VALUE;
};

// In-memory ISequentialOutStream
class MemoryOutStream final : public ISequentialOutStream {
public:
    explicit MemoryOutStream(std::vector<uint8_t>* target, size_t max_bytes = 256ull * 1024 * 1024)
        : target_(target), max_bytes_(max_bytes) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == kIID_ISequentialOutStream) {
            *ppv = static_cast<ISequentialOutStream*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++ref_; }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG r = --ref_;
        if (r == 0) delete this;
        return r;
    }

    HRESULT STDMETHODCALLTYPE Write(const void* data, UINT32 size, UINT32* processedSize) override {
        if (!target_) return E_FAIL;
        if (target_->size() + size > max_bytes_) {
            return E_OUTOFMEMORY;
        }
        const uint8_t* p = static_cast<const uint8_t*>(data);
        target_->insert(target_->end(), p, p + size);
        if (processedSize) *processedSize = size;
        return S_OK;
    }

private:
    std::atomic<ULONG> ref_{1};
    std::vector<uint8_t>* target_ = nullptr;
    size_t max_bytes_ = 0;
};

class DummyOpenCallback final : public IArchiveOpenCallback {
public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == kIID_IArchiveOpenCallback) {
            *ppv = static_cast<IArchiveOpenCallback*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++ref_; }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG r = --ref_;
        if (r == 0) delete this;
        return r;
    }
    HRESULT STDMETHODCALLTYPE SetTotal(const UINT64*, const UINT64*) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE SetCompleted(const UINT64*, const UINT64*) override { return S_OK; }
private:
    std::atomic<ULONG> ref_{1};
};

class MultiExtractCallback final : public IArchiveExtractCallback {
public:
    explicit MultiExtractCallback(std::unordered_map<UINT32, std::vector<uint8_t>>* outputs)
        : outputs_(outputs) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == kIID_IProgress || riid == kIID_IArchiveExtractCallback) {
            *ppv = static_cast<IArchiveExtractCallback*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++ref_; }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG r = --ref_;
        if (r == 0) delete this;
        return r;
    }
    HRESULT STDMETHODCALLTYPE SetTotal(UINT64) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE SetCompleted(const UINT64*) override { return S_OK; }

    HRESULT STDMETHODCALLTYPE GetStream(UINT32 index, ISequentialOutStream** outStream, INT32 askExtractMode) override {
        *outStream = nullptr;
        if (askExtractMode != 0) return S_OK; // 0 == kExtract
        auto it = outputs_->find(index);
        if (it == outputs_->end()) return S_OK;
        it->second.clear();
        *outStream = new MemoryOutStream(&it->second);
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE PrepareOperation(INT32) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE SetOperationResult(INT32 opRes) override {
        if (opRes != 0) last_error_ = opRes;
        return S_OK;
    }

    INT32 LastError() const { return last_error_; }

private:
    std::atomic<ULONG> ref_{1};
    std::unordered_map<UINT32, std::vector<uint8_t>>* outputs_ = nullptr;
    INT32 last_error_ = 0;
};

std::wstring NormalizeInternalPath(std::wstring p) {
    for (auto& c : p) {
        if (c == L'/') c = L'\\';
    }
    while (!p.empty() && p.front() == L'\\') p.erase(p.begin());
    return p;
}

std::wstring LeafName(const std::wstring& path) {
    auto pos = path.find_last_of(L"\\/|");
    return (pos == std::wstring::npos) ? path : path.substr(pos + 1);
}

std::wstring ParentContainer(const std::wstring& path) {
    auto pos = path.find_last_of(L"\\/|");
    return (pos == std::wstring::npos) ? L"" : path.substr(0, pos);
}

std::vector<uint8_t> CandidateFormatIds(const std::wstring& ext_lower, const uint8_t* header, size_t header_len) {
    std::vector<uint8_t> ids;
    auto push_unique = [&](uint8_t id) {
        if (std::find(ids.begin(), ids.end(), id) == ids.end()) ids.push_back(id);
    };

    // Magic bytes first (most reliable for misnamed .cbr/.cbz)
    if (header && header_len >= 8) {
        if (header[0] == 'P' && header[1] == 'K') push_unique(0x01); // ZIP
        if (header[0] == '7' && header[1] == 'z' && header[2] == 0xBC && header[3] == 0xAF) push_unique(0x07); // 7z
        if (header[0] == 'R' && header[1] == 'a' && header[2] == 'r' && header[3] == '!') {
            if (header[4] == 0x1A && header[5] == 0x07 && header[6] == 0x01 && header[7] == 0x00) {
                push_unique(0xCC); // RAR5
                push_unique(0x03); // RAR4 fallback
            } else {
                push_unique(0x03); // RAR4
                push_unique(0xCC); // RAR5 fallback
            }
        }
    }

    // Extension hints
    if (ext_lower == L".zip" || ext_lower == L".cbz") push_unique(0x01);
    else if (ext_lower == L".7z" || ext_lower == L".cb7") push_unique(0x07);
    else if (ext_lower == L".rar" || ext_lower == L".cbr") { push_unique(0xCC); push_unique(0x03); }
    else if (ext_lower == L".tar") push_unique(0xEE);
    else if (ext_lower == L".gz") push_unique(0xEF);
    else if (ext_lower == L".bz2") push_unique(0x02);
    else if (ext_lower == L".xz") push_unique(0x0C);
    else if (ext_lower == L".lzh" || ext_lower == L".lha") push_unique(0x06);
    else if (ext_lower == L".iso") push_unique(0xE7);

    // Fallback common formats
    push_unique(0x01);
    push_unique(0x07);
    push_unique(0xCC);
    push_unique(0x03);
    push_unique(0xEE);
    return ids;
}

bool GetItemStringProp(IInArchive* arc, UINT32 idx, PROPID pid, std::wstring& out) {
    PROPVARIANT prop;
    PropVariantInit(&prop);
    if (FAILED(arc->GetProperty(idx, pid, &prop))) {
        PropVariantClear(&prop);
        return false;
    }
    bool ok = false;
    if (prop.vt == VT_BSTR && prop.bstrVal) {
        out.assign(prop.bstrVal, SysStringLen(prop.bstrVal));
        ok = true;
    }
    PropVariantClear(&prop);
    return ok;
}

bool GetItemBoolProp(IInArchive* arc, UINT32 idx, PROPID pid) {
    PROPVARIANT prop;
    PropVariantInit(&prop);
    bool val = false;
    if (SUCCEEDED(arc->GetProperty(idx, pid, &prop)) && prop.vt == VT_BOOL) {
        val = (prop.boolVal != VARIANT_FALSE);
    }
    PropVariantClear(&prop);
    return val;
}

uint64_t GetItemUInt64Prop(IInArchive* arc, UINT32 idx, PROPID pid) {
    PROPVARIANT prop;
    PropVariantInit(&prop);
    uint64_t val = 0;
    if (SUCCEEDED(arc->GetProperty(idx, pid, &prop))) {
        if (prop.vt == VT_UI8) val = prop.uhVal.QuadPart;
        else if (prop.vt == VT_UI4) val = prop.ulVal;
        else if (prop.vt == VT_I8) val = static_cast<uint64_t>(prop.hVal.QuadPart);
        else if (prop.vt == VT_I4) val = static_cast<uint64_t>(prop.lVal);
    }
    PropVariantClear(&prop);
    return val;
}

} // namespace

SevenZipBridge::SevenZipBridge() = default;

SevenZipBridge::~SevenZipBridge() {
    if (module_) {
        FreeLibrary(module_);
        module_ = nullptr;
    }
}

bool SevenZipBridge::Initialize(const std::wstring& dll_path) {
    if (IsInitialized()) return true;

    std::vector<std::wstring> candidates;
    if (!dll_path.empty()) candidates.push_back(dll_path);

    wchar_t exe_path[MAX_PATH]{};
    if (GetModuleFileNameW(nullptr, exe_path, MAX_PATH) > 0) {
        std::filesystem::path dir = std::filesystem::path(exe_path).parent_path();
        candidates.push_back((dir / L"7z.dll").wstring());
        candidates.push_back((dir.parent_path() / L"third_party" / L"7zip" / L"7z.dll").wstring());
    }
    candidates.push_back(L"7z.dll");
    candidates.push_back(L"C:\\Program Files\\7-Zip\\7z.dll");

    for (const auto& c : candidates) {
        HMODULE mod = LoadLibraryW(c.c_str());
        if (mod) {
            auto fn = reinterpret_cast<CreateObjectFunc>(GetProcAddress(mod, "CreateObject"));
            if (fn) {
                module_ = mod;
                create_object_ = fn;
                return true;
            }
            FreeLibrary(mod);
        }
    }
    return false;
}

bool SevenZipBridge::IndexRoot(const std::wstring& root_path, std::vector<PageEntry>& out_pages, std::string& out_error) {
    out_pages.clear();
    out_error.clear();

    std::error_code ec;
    std::filesystem::path p(root_path);
    if (!std::filesystem::exists(p, ec)) {
        out_error = "Path does not exist: " + WideToUtf8(root_path);
        return false;
    }

    if (std::filesystem::is_directory(p, ec)) {
        IndexDirectory(root_path, out_pages);
    } else if (std::filesystem::is_regular_file(p, ec)) {
        auto ext = GetExtensionLower(root_path);
        if (IsImageExtension(ext)) {
            // When opening a single image, index its parent directory so user can browse siblings seamlessly
            auto parent = p.parent_path().wstring();
            IndexDirectory(parent, out_pages);
        } else if (IsPdfExtension(ext)) {
            if (!pdf_ || !pdf_->IsInitialized()) {
                out_error = "PDFium (pdfium.dll) is not loaded";
                return false;
            }
            int count = pdf_->GetPageCountFromFile(root_path);
            AppendPdfPages(root_path, count, 1, out_pages);
        } else if (IsArchiveExtension(ext)) {
            if (!IsInitialized()) {
                out_error = "7z.dll is not loaded";
                return false;
            }
            IndexArchiveFromFile(root_path, root_path, 1, out_pages);
        } else {
            out_error = "Unsupported file format";
            return false;
        }
    }

    // Sort all pages in Explorer-compatible natural order across nested folders/archives
    std::sort(out_pages.begin(), out_pages.end(), [](const PageEntry& a, const PageEntry& b) {
        return LessVirtualPathNatural(a.virtual_path, b.virtual_path);
    });
    for (size_t i = 0; i < out_pages.size(); ++i) {
        out_pages[i].index = static_cast<int>(i);
    }
    return true;
}

void SevenZipBridge::AppendPdfPages(const std::wstring& pdf_vpath, int page_count, int depth, std::vector<PageEntry>& out_pages) {
    if (page_count <= 0) return;
    for (int p = 0; p < page_count; ++p) {
        wchar_t num_buf[16]{};
        swprintf_s(num_buf, L"%04d", p + 1);
        PageEntry pe;
        pe.virtual_path = pdf_vpath + L"#pdf=" + num_buf;
        pe.display_name = std::wstring(L"Page ") + num_buf;
        pe.container_path = pdf_vpath;
        pe.file_size = 0;
        pe.depth = depth;
        out_pages.push_back(std::move(pe));
    }
}

bool SevenZipBridge::IndexDirectory(const std::wstring& dir_path, std::vector<PageEntry>& out_pages) {
    std::error_code ec;
    std::vector<std::filesystem::directory_entry> entries;
    for (const auto& entry : std::filesystem::directory_iterator(dir_path, std::filesystem::directory_options::skip_permission_denied, ec)) {
        entries.push_back(entry);
    }
    std::sort(entries.begin(), entries.end(), [](const auto& a, const auto& b) {
        return LessNatural(a.path().filename().wstring(), b.path().filename().wstring());
    });

    for (const auto& entry : entries) {
        std::wstring full = entry.path().wstring();
        if (entry.is_directory(ec)) {
            IndexDirectory(full, out_pages);
        } else if (entry.is_regular_file(ec)) {
            auto ext = GetExtensionLower(full);
            if (IsImageExtension(ext)) {
                PageEntry pe;
                pe.virtual_path = full;
                pe.display_name = entry.path().filename().wstring();
                pe.container_path = dir_path;
                pe.file_size = entry.file_size(ec);
                pe.depth = 0;
                out_pages.push_back(std::move(pe));
            } else if (IsPdfExtension(ext) && pdf_ && pdf_->IsInitialized()) {
                int count = pdf_->GetPageCountFromFile(full);
                AppendPdfPages(full, count, 1, out_pages);
            } else if (IsArchiveExtension(ext) && IsInitialized()) {
                IndexArchiveFromFile(full, full, 1, out_pages);
            }
        }
    }
    return true;
}

bool SevenZipBridge::IndexArchiveFromFile(const std::wstring& file_path, const std::wstring& virtual_prefix, int depth, std::vector<PageEntry>& out_pages) {
    if (!IsInitialized() || depth > kMaxNestDepth) return false;

    HANDLE hFile = CreateFileW(file_path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) return false;

    uint8_t header[16]{};
    DWORD hdr_read = 0;
    ReadFile(hFile, header, sizeof(header), &hdr_read, nullptr);
    LARGE_INTEGER zero{};
    SetFilePointerEx(hFile, zero, nullptr, FILE_BEGIN);

    auto* stream = new FileInStream(hFile); // takes ownership of hFile
    auto* open_cb = new DummyOpenCallback();

    IInArchive* arc = nullptr;
    auto ext = GetExtensionLower(file_path);
    auto candidates = CandidateFormatIds(ext, header, hdr_read);

    for (uint8_t fmt_id : candidates) {
        GUID clsid = MakeFormatClsid(fmt_id);
        IInArchive* try_arc = nullptr;
        if (FAILED(create_object_(&clsid, &kIID_IInArchive, reinterpret_cast<void**>(&try_arc))) || !try_arc) {
            continue;
        }
        stream->Seek(0, STREAM_SEEK_SET, nullptr);
        UINT64 max_check = 1 << 20;
        if (SUCCEEDED(try_arc->Open(stream, &max_check, open_cb))) {
            arc = try_arc;
            break;
        }
        try_arc->Release();
    }

    if (!arc) {
        open_cb->Release();
        stream->Release();
        return false;
    }

    UINT32 num_items = 0;
    arc->GetNumberOfItems(&num_items);

    std::vector<UINT32> nested_indices;
    std::unordered_map<UINT32, std::wstring> nested_paths;

    for (UINT32 i = 0; i < num_items; ++i) {
        if (GetItemBoolProp(arc, i, kPidIsDir)) continue;
        std::wstring internal_path;
        if (!GetItemStringProp(arc, i, kPidPath, internal_path) || internal_path.empty()) continue;
        internal_path = NormalizeInternalPath(internal_path);
        uint64_t sz = GetItemUInt64Prop(arc, i, kPidSize);
        auto item_ext = GetExtensionLower(internal_path);

        if (IsImageExtension(item_ext)) {
            PageEntry pe;
            pe.virtual_path = virtual_prefix + L"|" + internal_path;
            pe.display_name = LeafName(internal_path);
            pe.container_path = ParentContainer(pe.virtual_path);
            pe.file_size = sz;
            pe.depth = depth;
            out_pages.push_back(std::move(pe));
        } else if ((IsArchiveExtension(item_ext) || (IsPdfExtension(item_ext) && pdf_ && pdf_->IsInitialized())) &&
                   depth < kMaxNestDepth && sz <= kMaxInMemoryArchiveBytes) {
            nested_indices.push_back(i);
            nested_paths[i] = internal_path;
        }
    }

    // Extract and recursively index nested archives & nested PDFs in a single pass
    if (!nested_indices.empty()) {
        std::sort(nested_indices.begin(), nested_indices.end());
        std::unordered_map<UINT32, std::vector<uint8_t>> extracted;
        for (UINT32 idx : nested_indices) extracted[idx] = {};

        auto* ext_cb = new MultiExtractCallback(&extracted);
        arc->Extract(nested_indices.data(), static_cast<UINT32>(nested_indices.size()), 0, ext_cb);
        ext_cb->Release();

        for (UINT32 idx : nested_indices) {
            auto& bytes = extracted[idx];
            if (!bytes.empty()) {
                std::wstring child_prefix = virtual_prefix + L"|" + nested_paths[idx];
                auto child_ext = GetExtensionLower(nested_paths[idx]);
                if (IsPdfExtension(child_ext) && pdf_ && pdf_->IsInitialized()) {
                    int count = pdf_->GetPageCountFromMemory(bytes.data(), bytes.size());
                    AppendPdfPages(child_prefix, count, depth + 1, out_pages);
                } else {
                    IndexArchiveFromMemory(bytes, child_ext, child_prefix, depth + 1, out_pages);
                }
            }
        }
    }

    arc->Close();
    arc->Release();
    open_cb->Release();
    stream->Release();
    return true;
}

bool SevenZipBridge::IndexArchiveFromMemory(const std::vector<uint8_t>& archive_bytes, const std::wstring& ext_hint,
                                            const std::wstring& virtual_prefix, int depth, std::vector<PageEntry>& out_pages) {
    if (!IsInitialized() || depth > kMaxNestDepth || archive_bytes.empty()) return false;

    auto* stream = new MemoryInStream(archive_bytes.data(), archive_bytes.size());
    auto* open_cb = new DummyOpenCallback();

    IInArchive* arc = nullptr;
    auto candidates = CandidateFormatIds(ext_hint, archive_bytes.data(), archive_bytes.size());
    for (uint8_t fmt_id : candidates) {
        GUID clsid = MakeFormatClsid(fmt_id);
        IInArchive* try_arc = nullptr;
        if (FAILED(create_object_(&clsid, &kIID_IInArchive, reinterpret_cast<void**>(&try_arc))) || !try_arc) {
            continue;
        }
        stream->Seek(0, STREAM_SEEK_SET, nullptr);
        UINT64 max_check = 1 << 20;
        if (SUCCEEDED(try_arc->Open(stream, &max_check, open_cb))) {
            arc = try_arc;
            break;
        }
        try_arc->Release();
    }

    if (!arc) {
        open_cb->Release();
        stream->Release();
        return false;
    }

    UINT32 num_items = 0;
    arc->GetNumberOfItems(&num_items);

    std::vector<UINT32> nested_indices;
    std::unordered_map<UINT32, std::wstring> nested_paths;

    for (UINT32 i = 0; i < num_items; ++i) {
        if (GetItemBoolProp(arc, i, kPidIsDir)) continue;
        std::wstring internal_path;
        if (!GetItemStringProp(arc, i, kPidPath, internal_path) || internal_path.empty()) continue;
        internal_path = NormalizeInternalPath(internal_path);
        uint64_t sz = GetItemUInt64Prop(arc, i, kPidSize);
        auto item_ext = GetExtensionLower(internal_path);

        if (IsImageExtension(item_ext)) {
            PageEntry pe;
            pe.virtual_path = virtual_prefix + L"|" + internal_path;
            pe.display_name = LeafName(internal_path);
            pe.container_path = ParentContainer(pe.virtual_path);
            pe.file_size = sz;
            pe.depth = depth;
            out_pages.push_back(std::move(pe));
        } else if ((IsArchiveExtension(item_ext) || (IsPdfExtension(item_ext) && pdf_ && pdf_->IsInitialized())) &&
                   depth < kMaxNestDepth && sz <= kMaxInMemoryArchiveBytes) {
            nested_indices.push_back(i);
            nested_paths[i] = internal_path;
        }
    }

    if (!nested_indices.empty()) {
        std::sort(nested_indices.begin(), nested_indices.end());
        std::unordered_map<UINT32, std::vector<uint8_t>> extracted;
        for (UINT32 idx : nested_indices) extracted[idx] = {};

        auto* ext_cb = new MultiExtractCallback(&extracted);
        arc->Extract(nested_indices.data(), static_cast<UINT32>(nested_indices.size()), 0, ext_cb);
        ext_cb->Release();

        for (UINT32 idx : nested_indices) {
            auto& bytes = extracted[idx];
            if (!bytes.empty()) {
                std::wstring child_prefix = virtual_prefix + L"|" + nested_paths[idx];
                auto child_ext = GetExtensionLower(nested_paths[idx]);
                if (IsPdfExtension(child_ext) && pdf_ && pdf_->IsInitialized()) {
                    int count = pdf_->GetPageCountFromMemory(bytes.data(), bytes.size());
                    AppendPdfPages(child_prefix, count, depth + 1, out_pages);
                } else {
                    IndexArchiveFromMemory(bytes, child_ext, child_prefix, depth + 1, out_pages);
                }
            }
        }
    }

    arc->Close();
    arc->Release();
    open_cb->Release();
    stream->Release();
    return true;
}

bool SevenZipBridge::ReadVirtualFile(const std::wstring& virtual_path, std::vector<uint8_t>& out_bytes, std::string& out_error) {
    out_bytes.clear();
    out_error.clear();

    // Split by '|'
    std::vector<std::wstring> layers;
    size_t start = 0;
    while (start <= virtual_path.size()) {
        size_t pos = virtual_path.find(L'|', start);
        if (pos == std::wstring::npos) {
            layers.push_back(virtual_path.substr(start));
            break;
        }
        layers.push_back(virtual_path.substr(start, pos - start));
        start = pos + 1;
    }

    if (layers.empty()) {
        out_error = "Empty virtual path";
        return false;
    }

    // Layer 0 only: plain filesystem file
    if (layers.size() == 1) {
        std::ifstream ifs(std::filesystem::path(layers[0]), std::ios::binary | std::ios::ate);
        if (!ifs) {
            out_error = "Failed to open file: " + WideToUtf8(layers[0]);
            return false;
        }
        auto sz = ifs.tellg();
        if (sz <= 0 || static_cast<uint64_t>(sz) > kMaxInMemoryArchiveBytes) {
            out_error = "Invalid file size";
            return false;
        }
        ifs.seekg(0, std::ios::beg);
        out_bytes.resize(static_cast<size_t>(sz));
        ifs.read(reinterpret_cast<char*>(out_bytes.data()), sz);
        return true;
    }

    // Nested archive chain: layers[0] is disk archive, layers[1..N-1] are internal paths
    std::vector<uint8_t> current_bytes;
    std::wstring current_key = layers[0];

    if (!ExtractEntryFromFile(layers[0], NormalizeInternalPath(layers[1]), current_bytes, out_error)) {
        return false;
    }

    for (size_t i = 2; i < layers.size(); ++i) {
        std::wstring parent_ext = GetExtensionLower(layers[i - 1]);
        current_key += L"|" + NormalizeInternalPath(layers[i - 1]);
        std::vector<uint8_t> next_bytes;
        if (!ExtractEntryFromMemory(current_bytes, parent_ext, current_key, NormalizeInternalPath(layers[i]), next_bytes, out_error)) {
            return false;
        }
        current_bytes = std::move(next_bytes);
    }

    out_bytes = std::move(current_bytes);
    return true;
}

bool SevenZipBridge::ExtractEntryFromFile(const std::wstring& file_path, const std::wstring& target_internal_path,
                                          std::vector<uint8_t>& out_bytes, std::string& out_error) {
    // Fast path: check solid/archive cache
    if (auto cached = solid_cache_.Get(file_path)) {
        auto it = cached->entries.find(target_internal_path);
        if (it != cached->entries.end()) {
            out_bytes = it->second;
            return true;
        }
    }

    if (!IsInitialized()) {
        out_error = "7z.dll not initialized";
        return false;
    }

    HANDLE hFile = CreateFileW(file_path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) {
        out_error = "Cannot open archive file";
        return false;
    }

    uint8_t header[16]{};
    DWORD hdr_read = 0;
    ReadFile(hFile, header, sizeof(header), &hdr_read, nullptr);
    LARGE_INTEGER zero{};
    SetFilePointerEx(hFile, zero, nullptr, FILE_BEGIN);

    auto* stream = new FileInStream(hFile);
    auto* open_cb = new DummyOpenCallback();
    IInArchive* arc = nullptr;

    auto candidates = CandidateFormatIds(GetExtensionLower(file_path), header, hdr_read);
    for (uint8_t fmt_id : candidates) {
        GUID clsid = MakeFormatClsid(fmt_id);
        IInArchive* try_arc = nullptr;
        if (FAILED(create_object_(&clsid, &kIID_IInArchive, reinterpret_cast<void**>(&try_arc))) || !try_arc) continue;
        stream->Seek(0, STREAM_SEEK_SET, nullptr);
        UINT64 max_check = 1 << 20;
        if (SUCCEEDED(try_arc->Open(stream, &max_check, open_cb))) {
            arc = try_arc;
            break;
        }
        try_arc->Release();
    }

    if (!arc) {
        open_cb->Release();
        stream->Release();
        out_error = "Failed to open archive with 7z.dll";
        return false;
    }

    UINT32 num_items = 0;
    arc->GetNumberOfItems(&num_items);

    UINT32 target_idx = UINT32_MAX;
    uint64_t total_uncompressed = 0;
    std::vector<std::pair<UINT32, std::wstring>> all_files;

    for (UINT32 i = 0; i < num_items; ++i) {
        if (GetItemBoolProp(arc, i, kPidIsDir)) continue;
        std::wstring p;
        if (!GetItemStringProp(arc, i, kPidPath, p)) continue;
        p = NormalizeInternalPath(p);
        uint64_t sz = GetItemUInt64Prop(arc, i, kPidSize);
        total_uncompressed += sz;
        all_files.emplace_back(i, p);
        if (p == target_internal_path) {
            target_idx = i;
        }
    }

    bool ok = false;
    if (target_idx == UINT32_MAX) {
        out_error = "Entry not found in archive: " + WideToUtf8(target_internal_path);
    } else if (total_uncompressed <= 256ull * 1024 * 1024 && all_files.size() <= 4000) {
        // Smart solid/batch cache: extract all files in one sequential pass for instant subsequent paging
        std::unordered_map<UINT32, std::vector<uint8_t>> extracted;
        std::vector<UINT32> indices;
        indices.reserve(all_files.size());
        for (const auto& [idx, path] : all_files) {
            indices.push_back(idx);
            extracted[idx] = {};
        }
        auto* ext_cb = new MultiExtractCallback(&extracted);
        HRESULT hr = arc->Extract(indices.data(), static_cast<UINT32>(indices.size()), 0, ext_cb);
        ext_cb->Release();

        if (SUCCEEDED(hr)) {
            auto cached = std::make_shared<CachedArchiveContents>();
            for (const auto& [idx, path] : all_files) {
                auto& data = extracted[idx];
                cached->total_bytes += data.size();
                if (idx == target_idx) {
                    out_bytes = data;
                    ok = !out_bytes.empty();
                }
                cached->entries.emplace(path, std::move(data));
            }
            solid_cache_.Put(file_path, std::move(cached));
        } else {
            out_error = "Archive batch extraction failed";
        }
    } else {
        // Large archive: extract only the requested item
        std::unordered_map<UINT32, std::vector<uint8_t>> extracted;
        extracted[target_idx] = {};
        auto* ext_cb = new MultiExtractCallback(&extracted);
        HRESULT hr = arc->Extract(&target_idx, 1, 0, ext_cb);
        ext_cb->Release();
        if (SUCCEEDED(hr) && !extracted[target_idx].empty()) {
            out_bytes = std::move(extracted[target_idx]);
            ok = true;
        } else {
            out_error = "Archive single-item extraction failed";
        }
    }

    arc->Close();
    arc->Release();
    open_cb->Release();
    stream->Release();
    return ok;
}

bool SevenZipBridge::ExtractEntryFromMemory(const std::vector<uint8_t>& archive_bytes, const std::wstring& ext_hint,
                                            const std::wstring& archive_cache_key, const std::wstring& target_internal_path,
                                            std::vector<uint8_t>& out_bytes, std::string& out_error) {
    if (auto cached = solid_cache_.Get(archive_cache_key)) {
        auto it = cached->entries.find(target_internal_path);
        if (it != cached->entries.end()) {
            out_bytes = it->second;
            return true;
        }
    }

    if (!IsInitialized() || archive_bytes.empty()) {
        out_error = "7z.dll not initialized or empty nested archive";
        return false;
    }

    auto* stream = new MemoryInStream(archive_bytes.data(), archive_bytes.size());
    auto* open_cb = new DummyOpenCallback();
    IInArchive* arc = nullptr;

    auto candidates = CandidateFormatIds(ext_hint, archive_bytes.data(), archive_bytes.size());
    for (uint8_t fmt_id : candidates) {
        GUID clsid = MakeFormatClsid(fmt_id);
        IInArchive* try_arc = nullptr;
        if (FAILED(create_object_(&clsid, &kIID_IInArchive, reinterpret_cast<void**>(&try_arc))) || !try_arc) continue;
        stream->Seek(0, STREAM_SEEK_SET, nullptr);
        UINT64 max_check = 1 << 20;
        if (SUCCEEDED(try_arc->Open(stream, &max_check, open_cb))) {
            arc = try_arc;
            break;
        }
        try_arc->Release();
    }

    if (!arc) {
        open_cb->Release();
        stream->Release();
        out_error = "Failed to open nested archive in memory";
        return false;
    }

    UINT32 num_items = 0;
    arc->GetNumberOfItems(&num_items);

    UINT32 target_idx = UINT32_MAX;
    uint64_t total_uncompressed = 0;
    std::vector<std::pair<UINT32, std::wstring>> all_files;
    for (UINT32 i = 0; i < num_items; ++i) {
        if (GetItemBoolProp(arc, i, kPidIsDir)) continue;
        std::wstring p;
        if (!GetItemStringProp(arc, i, kPidPath, p)) continue;
        p = NormalizeInternalPath(p);
        total_uncompressed += GetItemUInt64Prop(arc, i, kPidSize);
        all_files.emplace_back(i, p);
        if (p == target_internal_path) target_idx = i;
    }

    bool ok = false;
    if (target_idx == UINT32_MAX) {
        out_error = "Entry not found in nested archive";
    } else if (total_uncompressed <= 256ull * 1024 * 1024 && all_files.size() <= 4000) {
        std::unordered_map<UINT32, std::vector<uint8_t>> extracted;
        std::vector<UINT32> indices;
        for (const auto& [idx, path] : all_files) {
            indices.push_back(idx);
            extracted[idx] = {};
        }
        auto* ext_cb = new MultiExtractCallback(&extracted);
        HRESULT hr = arc->Extract(indices.data(), static_cast<UINT32>(indices.size()), 0, ext_cb);
        ext_cb->Release();
        if (SUCCEEDED(hr)) {
            auto cached = std::make_shared<CachedArchiveContents>();
            for (const auto& [idx, path] : all_files) {
                auto& data = extracted[idx];
                cached->total_bytes += data.size();
                if (idx == target_idx) {
                    out_bytes = data;
                    ok = !out_bytes.empty();
                }
                cached->entries.emplace(path, std::move(data));
            }
            solid_cache_.Put(archive_cache_key, std::move(cached));
        } else {
            out_error = "Nested archive extraction failed";
        }
    } else {
        std::unordered_map<UINT32, std::vector<uint8_t>> extracted;
        extracted[target_idx] = {};
        auto* ext_cb = new MultiExtractCallback(&extracted);
        HRESULT hr = arc->Extract(&target_idx, 1, 0, ext_cb);
        ext_cb->Release();
        if (SUCCEEDED(hr) && !extracted[target_idx].empty()) {
            out_bytes = std::move(extracted[target_idx]);
            ok = true;
        } else {
            out_error = "Nested single-item extraction failed";
        }
    }

    arc->Close();
    arc->Release();
    open_cb->Release();
    stream->Release();
    return ok;
}

} // namespace koma
