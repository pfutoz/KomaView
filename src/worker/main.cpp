#include "common/ipc_protocol.h"
#include "common/logger.h"
#include "common/vfs_types.h"
#include "worker/image_decoder.h"
#include "worker/pdf_renderer.h"
#include "worker/sevenzip_bridge.h"

#include <atomic>
#include <cstring>
#include <nlohmann/json.hpp>
#include <string>
#include <windows.h>

using json = nlohmann::json;

namespace {

bool DecodeRequestImpl(koma::SevenZipBridge& bridge, koma::ImageDecoder& decoder,
                       koma::PdfRenderer& pdf, const std::wstring& virtual_path, uint32_t max_dim,
                       koma::DecodedImage& out_img, std::string& out_error) {
    // Check if virtual_path targets a PDF page: "<base_pdf>#pdf=<1-based page>"
    const std::wstring marker = L"#pdf=";
    size_t pdf_pos = virtual_path.rfind(marker);
    if (pdf_pos != std::wstring::npos) {
        std::wstring base_pdf = virtual_path.substr(0, pdf_pos);
        int page_one_based = _wtoi(virtual_path.substr(pdf_pos + marker.size()).c_str());
        int page_index = page_one_based - 1;
        if (page_index < 0) {
            out_error = "Invalid PDF page number";
            return false;
        }
        if (base_pdf.find(L'|') == std::wstring::npos) {
            out_img = pdf.RenderPageFromFile(base_pdf, page_index, max_dim);
        } else {
            std::vector<uint8_t> pdf_bytes;
            if (!bridge.ReadVirtualFile(base_pdf, pdf_bytes, out_error)) {
                return false;
            }
            out_img = pdf.RenderPageFromMemory(base_pdf, pdf_bytes, page_index, max_dim);
        }
        if (!out_img.Valid()) {
            out_error = out_img.error.empty() ? "PDF render failed" : out_img.error;
            return false;
        }
        return true;
    }

    std::vector<uint8_t> raw;
    if (!bridge.ReadVirtualFile(virtual_path, raw, out_error)) {
        return false;
    }
    out_img = decoder.Decode(raw.data(), raw.size(), max_dim);
    if (!out_img.Valid()) {
        out_error = out_img.error.empty() ? "Decode failed" : out_img.error;
        return false;
    }
    return true;
}

// SEH-protected decode helper so corrupt archives/PDFs/images never bring down the viewer.
bool SafeDecodeRequest(koma::SevenZipBridge& bridge, koma::ImageDecoder& decoder,
                       koma::PdfRenderer& pdf, const std::wstring& virtual_path, uint32_t max_dim,
                       koma::DecodedImage& out_img, std::string& out_error) {
    __try {
        return DecodeRequestImpl(bridge, decoder, pdf, virtual_path, max_dim, out_img, out_error);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out_error = "Worker caught SEH hardware exception while decoding corrupt file";
        return false;
    }
}

bool SafeIndexRequest(koma::SevenZipBridge& bridge, const std::wstring& root_path,
                      std::vector<koma::PageEntry>& out_pages, std::string& out_error) {
    __try {
        return bridge.IndexRoot(root_path, out_pages, out_error);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out_error = "Worker caught SEH hardware exception while indexing archive/PDF";
        return false;
    }
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    std::wstring pipe_name;
    bool enable_log = false;
    for (int i = 1; i < argc; ++i) {
        std::wstring arg = argv[i];
        if (arg == L"--pipe" && i + 1 < argc) {
            pipe_name = argv[++i];
        } else if (arg == L"--log") {
            enable_log = true;
        }
    }

    koma::Logger::Initialize(L"KomaWorker", enable_log);
    KOMA_LOG_INFO("WORKER", "KomaWorker starting...");

    if (pipe_name.empty()) {
        KOMA_LOG_ERROR("WORKER", "Missing --pipe argument");
        return 1;
    }

    HANDLE pipe = INVALID_HANDLE_VALUE;
    for (int attempt = 0; attempt < 50; ++attempt) {
        pipe = CreateFileW(pipe_name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        if (pipe != INVALID_HANDLE_VALUE) break;
        Sleep(20);
    }
    if (pipe == INVALID_HANDLE_VALUE) {
        KOMA_LOG_ERROR("WORKER", "Failed to connect to named pipe: %s (err=%lu)",
                       koma::WideToUtf8(pipe_name).c_str(), GetLastError());
        return 2;
    }

    koma::PdfRenderer pdf_renderer;
    bool pdf_ok = pdf_renderer.Initialize();

    koma::SevenZipBridge bridge;
    bool sz_ok = bridge.Initialize();
    bridge.SetPdfRenderer(&pdf_renderer);

    KOMA_LOG_INFO("WORKER", "Connected to pipe. 7z.dll=%d, pdfium.dll=%d", sz_ok ? 1 : 0, pdf_ok ? 1 : 0);
    koma::ImageDecoder decoder;

    koma::ipc::SharedMemoryBuffer active_shm;
    std::atomic<uint64_t> shm_seq{1};
    DWORD pid = GetCurrentProcessId();

    std::string req_str;
    while (koma::ipc::ReadMessage(pipe, req_str)) {
        json resp;
        try {
            auto req = json::parse(req_str);
            std::string cmd = req.value("cmd", "");

            if (cmd == "PING") {
                resp["ok"] = true;
                resp["sevenzip"] = bridge.IsInitialized();
                resp["pdfium"] = pdf_renderer.IsInitialized();
            } else if (cmd == "SET_LOGGING") {
                bool on = req.value("enabled", false);
                koma::Logger::SetEnabled(on);
                resp["ok"] = true;
            } else if (cmd == "SHUTDOWN") {
                resp["ok"] = true;
                koma::ipc::WriteMessage(pipe, resp.dump());
                break;
            } else if (cmd == "CLEAR_CACHE") {
                bridge.ClearCache();
                pdf_renderer.ClearCache();
                resp["ok"] = true;
            } else if (cmd == "INDEX") {
                std::wstring root = koma::Utf8ToWide(req.value("path", ""));
                std::vector<koma::PageEntry> pages;
                std::string err;
                bool ok = SafeIndexRequest(bridge, root, pages, err);
                resp["ok"] = ok;
                if (!ok) {
                    resp["error"] = err;
                } else {
                    json arr = json::array();
                    for (const auto& p : pages) {
                        arr.push_back({
                            {"index", p.index},
                            {"vpath", koma::WideToUtf8(p.virtual_path)},
                            {"name", koma::WideToUtf8(p.display_name)},
                            {"container", koma::WideToUtf8(p.container_path)},
                            {"size", p.file_size},
                            {"depth", p.depth}
                        });
                    }
                    resp["pages"] = std::move(arr);
                }
            } else if (cmd == "DECODE") {
                std::wstring vpath = koma::Utf8ToWide(req.value("vpath", ""));
                uint32_t max_dim = req.value("max_dim", 0u);
                koma::DecodedImage img;
                std::string err;
                bool ok = SafeDecodeRequest(bridge, decoder, pdf_renderer, vpath, max_dim, img, err);
                if (!ok) {
                    resp["ok"] = false;
                    resp["error"] = err;
                } else {
                    uint64_t seq = shm_seq.fetch_add(1);
                    std::wstring shm_name = L"Local\\KomaViewShm_" + std::to_wstring(pid) + L"_" + std::to_wstring(seq);
                    if (active_shm.Create(shm_name, img.rgba.size())) {
                        std::memcpy(active_shm.Data(), img.rgba.data(), img.rgba.size());
                        resp["ok"] = true;
                        resp["width"] = img.width;
                        resp["height"] = img.height;
                        resp["shm_name"] = koma::WideToUtf8(shm_name);
                        resp["shm_size"] = img.rgba.size();
                    } else {
                        resp["ok"] = false;
                        resp["error"] = "Failed to allocate shared memory";
                    }
                }
            } else {
                resp["ok"] = false;
                resp["error"] = "Unknown command";
            }
        } catch (const std::exception& e) {
            resp["ok"] = false;
            resp["error"] = e.what();
        }

        if (!koma::ipc::WriteMessage(pipe, resp.dump())) {
            break;
        }
    }

    active_shm.Close();
    CloseHandle(pipe);
    koma::Logger::Shutdown();
    return 0;
}
