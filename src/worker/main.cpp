#include "common/ipc_protocol.h"
#include "common/logger.h"
#include "common/vfs_types.h"
#include "worker/image_decoder.h"
#include "worker/sevenzip_bridge.h"

#include <atomic>
#include <cstring>
#include <iostream>
#include <nlohmann/json.hpp>
#include <string>
#include <windows.h>

using json = nlohmann::json;

namespace {

bool DecodeRequestImpl(koma::SevenZipBridge& bridge, koma::ImageDecoder& decoder,
                       const std::wstring& virtual_path, uint32_t max_dim,
                       koma::DecodedImage& out_img, std::string& out_error) {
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

// SEH-protected decode helper so corrupt archives/images never bring down the viewer.
bool SafeDecodeRequest(koma::SevenZipBridge& bridge, koma::ImageDecoder& decoder,
                       const std::wstring& virtual_path, uint32_t max_dim,
                       koma::DecodedImage& out_img, std::string& out_error) {
    __try {
        return DecodeRequestImpl(bridge, decoder, virtual_path, max_dim, out_img, out_error);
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
        out_error = "Worker caught SEH hardware exception while indexing archive";
        return false;
    }
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    koma::Logger::Initialize(L"KomaWorker");
    KOMA_LOG_INFO("WORKER", "KomaWorker starting...");

    std::wstring pipe_name;
    for (int i = 1; i + 1 < argc; ++i) {
        if (std::wstring(argv[i]) == L"--pipe") {
            pipe_name = argv[i + 1];
        }
    }
    if (pipe_name.empty()) {
        KOMA_LOG_ERROR("WORKER", "Missing --pipe argument");
        return 1;
    }

    // Connect to parent's Named Pipe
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

    koma::SevenZipBridge bridge;
    bool sz_ok = bridge.Initialize();
    KOMA_LOG_INFO("WORKER", "Connected to pipe. 7z.dll initialized=%d", sz_ok ? 1 : 0);
    koma::ImageDecoder decoder;

    // Keep the most recent shared memory mapping alive until the next DECODE request
    // so the main process has plenty of time to read it.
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
            } else if (cmd == "SHUTDOWN") {
                resp["ok"] = true;
                koma::ipc::WriteMessage(pipe, resp.dump());
                break;
            } else if (cmd == "CLEAR_CACHE") {
                bridge.ClearCache();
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
                bool ok = SafeDecodeRequest(bridge, decoder, vpath, max_dim, img, err);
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
    return 0;
}
