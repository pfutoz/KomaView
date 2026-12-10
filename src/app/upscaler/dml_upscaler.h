#pragma once

#include "common/vfs_types.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace koma {

struct UpscaleModelInfo {
    std::wstring path;
    std::wstring filename;
    uint32_t scale = 4;
    bool is_fp16 = false;
};

// ONNX Runtime + DirectML super-resolution inference engine.
// Supports arbitrary GPU adapter selection (e.g. RTX 5070 12GB or integrated AMD/Intel GPU).
class DmlUpscaler {
public:
    using ProgressCallback = std::function<void(int completed_tiles, int total_tiles)>;

    DmlUpscaler();
    ~DmlUpscaler();

    DmlUpscaler(const DmlUpscaler&) = delete;
    DmlUpscaler& operator=(const DmlUpscaler&) = delete;

    // Scans <exe_dir>/models and <workspace>/models for .onnx files.
    static std::vector<UpscaleModelInfo> DiscoverModels();

    bool LoadModel(const std::wstring& model_path, uint32_t adapter_index, std::string& out_error);
    void Unload();
    bool IsLoaded() const;

    uint32_t ScaleFactor() const { return scale_factor_; }
    uint32_t AdapterIndex() const { return adapter_index_; }
    const std::wstring& LoadedModelPath() const { return model_path_; }

    // Runs tiled super-resolution on an RGBA8 image. Checks cancel_flag between every tile.
    bool Upscale(const DecodedImage& src, uint32_t tile_size, uint32_t tile_pad,
                 const std::atomic<bool>& cancel_flag, DecodedImage& out_dst,
                 ProgressCallback on_progress, std::string& out_error);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    std::wstring model_path_;
    uint32_t adapter_index_ = 0;
    uint32_t scale_factor_ = 4;
};

} // namespace koma
