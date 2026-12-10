#include "app/upscaler/dml_upscaler.h"
#include "app/upscaler/tile_processor.h"
#include "common/logger.h"

#include <algorithm>
#include <filesystem>
#include <onnxruntime_cxx_api.h>
#include <dml_provider_factory.h>
#include <windows.h>

namespace koma {

struct DmlUpscaler::Impl {
    Ort::Env env{ORT_LOGGING_LEVEL_WARNING, "KomaViewDML"};
    std::unique_ptr<Ort::Session> session;
    std::string input_name;
    std::string output_name;
    ONNXTensorElementDataType input_type = ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT;
    ONNXTensorElementDataType output_type = ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT;
    Ort::MemoryInfo mem_info = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
};

DmlUpscaler::DmlUpscaler() : impl_(std::make_unique<Impl>()) {}
DmlUpscaler::~DmlUpscaler() = default;

std::vector<UpscaleModelInfo> DmlUpscaler::DiscoverModels() {
    std::vector<UpscaleModelInfo> models;
    std::vector<std::filesystem::path> dirs;

    wchar_t exe_path[MAX_PATH]{};
    if (GetModuleFileNameW(nullptr, exe_path, MAX_PATH) > 0) {
        auto exe_dir = std::filesystem::path(exe_path).parent_path();
        dirs.push_back(exe_dir / L"models");
        dirs.push_back(exe_dir.parent_path().parent_path() / L"models");
    }
    dirs.push_back(std::filesystem::current_path() / L"models");

    std::error_code ec;
    for (const auto& dir : dirs) {
        if (!std::filesystem::exists(dir, ec)) continue;
        for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
            if (!entry.is_regular_file(ec)) continue;
            auto ext = ToLowerWide(entry.path().extension().wstring());
            if (ext != L".onnx") continue;

            std::wstring canon = std::filesystem::weakly_canonical(entry.path(), ec).wstring();
            bool dup = false;
            for (const auto& m : models) {
                if (m.path == canon) { dup = true; break; }
            }
            if (!dup) {
                UpscaleModelInfo info;
                info.path = canon;
                info.filename = entry.path().filename().wstring();
                models.push_back(std::move(info));
            }
        }
    }
    return models;
}

bool DmlUpscaler::LoadModel(const std::wstring& model_path, uint32_t adapter_index, std::string& out_error) {
    Unload();
    out_error.clear();

    try {
        KOMA_LOG_INFO("DML", "Loading ONNX model '%s' on GPU adapter %u...",
                      WideToUtf8(model_path).c_str(), adapter_index);

        Ort::SessionOptions opts;
        // DirectML official best practices for dynamic image shapes
        opts.SetExecutionMode(ExecutionMode::ORT_SEQUENTIAL);
        opts.DisableMemPattern();
        opts.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);

        OrtStatus* status = OrtSessionOptionsAppendExecutionProvider_DML(opts, static_cast<int>(adapter_index));
        if (status != nullptr) {
            const char* msg = Ort::GetApi().GetErrorMessage(status);
            out_error = std::string("DirectML EP attach failed: ") + (msg ? msg : "unknown");
            Ort::GetApi().ReleaseStatus(status);
            KOMA_LOG_ERROR("DML", "%s", out_error.c_str());
            return false;
        }

        impl_->session = std::make_unique<Ort::Session>(impl_->env, model_path.c_str(), opts);

        Ort::AllocatorWithDefaultOptions alloc;
        auto in_name = impl_->session->GetInputNameAllocated(0, alloc);
        auto out_name = impl_->session->GetOutputNameAllocated(0, alloc);
        impl_->input_name = in_name.get();
        impl_->output_name = out_name.get();

        auto in_info = impl_->session->GetInputTypeInfo(0).GetTensorTypeAndShapeInfo();
        auto out_info = impl_->session->GetOutputTypeInfo(0).GetTensorTypeAndShapeInfo();
        impl_->input_type = in_info.GetElementType();
        impl_->output_type = out_info.GetElementType();

        // Probe scale factor with a tiny 32x32 dummy inference
        constexpr int64_t kProbeDim = 32;
        std::array<int64_t, 4> probe_shape{1, 3, kProbeDim, kProbeDim};
        const char* in_names[] = {impl_->input_name.c_str()};
        const char* out_names[] = {impl_->output_name.c_str()};

        std::vector<Ort::Value> outputs;
        if (impl_->input_type == ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT16) {
            std::vector<Ort::Float16_t> dummy(3 * kProbeDim * kProbeDim, Ort::Float16_t::FromBits(0));
            auto tensor = Ort::Value::CreateTensor<Ort::Float16_t>(
                impl_->mem_info, dummy.data(), dummy.size(), probe_shape.data(), probe_shape.size());
            outputs = impl_->session->Run(Ort::RunOptions{nullptr}, in_names, &tensor, 1, out_names, 1);
        } else {
            std::vector<float> dummy(3 * kProbeDim * kProbeDim, 0.0f);
            auto tensor = Ort::Value::CreateTensor<float>(
                impl_->mem_info, dummy.data(), dummy.size(), probe_shape.data(), probe_shape.size());
            outputs = impl_->session->Run(Ort::RunOptions{nullptr}, in_names, &tensor, 1, out_names, 1);
        }

        auto out_shape = outputs[0].GetTensorTypeAndShapeInfo().GetShape();
        if (out_shape.size() == 4 && out_shape[3] >= kProbeDim) {
            scale_factor_ = static_cast<uint32_t>(out_shape[3] / kProbeDim);
        } else {
            scale_factor_ = 4;
        }

        model_path_ = model_path;
        adapter_index_ = adapter_index;
        KOMA_LOG_INFO("DML", "Model loaded successfully! scale=%ux, fp16=%d, in=%s, out=%s",
                      scale_factor_, (impl_->input_type == ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT16) ? 1 : 0,
                      impl_->input_name.c_str(), impl_->output_name.c_str());
        return true;
    } catch (const std::exception& e) {
        out_error = std::string("ONNX/DirectML load exception: ") + e.what();
        KOMA_LOG_ERROR("DML", "%s", out_error.c_str());
        Unload();
        return false;
    }
}

void DmlUpscaler::Unload() {
    if (impl_) {
        impl_->session.reset();
    }
    model_path_.clear();
}

bool DmlUpscaler::IsLoaded() const {
    return impl_ && impl_->session != nullptr;
}

bool DmlUpscaler::Upscale(const DecodedImage& src, uint32_t tile_size, uint32_t tile_pad,
                          const std::atomic<bool>& cancel_flag, DecodedImage& out_dst,
                          ProgressCallback on_progress, std::string& out_error) {
    out_error.clear();
    if (!IsLoaded() || !src.Valid()) {
        out_error = "Upscaler not loaded or invalid source image";
        return false;
    }

    // Cap maximum output dimension to 16384 to stay within DX12 texture limits
    const uint32_t dst_w = src.width * scale_factor_;
    const uint32_t dst_h = src.height * scale_factor_;
    if (dst_w > 16384 || dst_h > 16384) {
        out_error = "Upscaled image would exceed 16384px DX12 texture limit";
        return false;
    }

    auto tiles = TileProcessor::ComputeTiles(src.width, src.height, tile_size, tile_pad);
    out_dst.width = dst_w;
    out_dst.height = dst_h;
    out_dst.rgba.resize(static_cast<size_t>(dst_w) * dst_h * 4);

    std::vector<float> in_fp32;
    std::vector<Ort::Float16_t> in_fp16;
    std::vector<float> out_fp32_conv;

    const char* in_names[] = {impl_->input_name.c_str()};
    const char* out_names[] = {impl_->output_name.c_str()};
    const int total = static_cast<int>(tiles.size());

    try {
        for (int i = 0; i < total; ++i) {
            if (cancel_flag.load(std::memory_order_relaxed)) {
                out_error = "Cancelled";
                return false;
            }

            const auto& tile = tiles[i];
            TileProcessor::ExtractTileToNCHW(src.rgba.data(), src.width, src.height, tile, in_fp32);
            std::array<int64_t, 4> in_shape{1, 3, static_cast<int64_t>(tile.pad_h), static_cast<int64_t>(tile.pad_w)};

            std::vector<Ort::Value> outputs;
            if (impl_->input_type == ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT16) {
                in_fp16.resize(in_fp32.size());
                for (size_t k = 0; k < in_fp32.size(); ++k) {
                    in_fp16[k] = Ort::Float16_t::FromBits(TileProcessor::FloatToHalf(in_fp32[k]));
                }
                auto tensor = Ort::Value::CreateTensor<Ort::Float16_t>(
                    impl_->mem_info, in_fp16.data(), in_fp16.size(), in_shape.data(), in_shape.size());
                outputs = impl_->session->Run(Ort::RunOptions{nullptr}, in_names, &tensor, 1, out_names, 1);
            } else {
                auto tensor = Ort::Value::CreateTensor<float>(
                    impl_->mem_info, in_fp32.data(), in_fp32.size(), in_shape.data(), in_shape.size());
                outputs = impl_->session->Run(Ort::RunOptions{nullptr}, in_names, &tensor, 1, out_names, 1);
            }

            if (outputs.empty()) {
                out_error = "Model returned empty output";
                return false;
            }

            const float* out_ptr = nullptr;
            if (impl_->output_type == ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT16) {
                size_t count = outputs[0].GetTensorTypeAndShapeInfo().GetElementCount();
                const auto* hptr = outputs[0].GetTensorData<Ort::Float16_t>();
                out_fp32_conv.resize(count);
                for (size_t k = 0; k < count; ++k) {
                    out_fp32_conv[k] = TileProcessor::HalfToFloat(hptr[k].val);
                }
                out_ptr = out_fp32_conv.data();
            } else {
                out_ptr = outputs[0].GetTensorData<float>();
            }

            TileProcessor::WriteTileFromNCHW(out_ptr, scale_factor_, tile, out_dst.rgba.data(), dst_w, dst_h);
            if (on_progress) on_progress(i + 1, total);
        }
        return true;
    } catch (const std::exception& e) {
        out_error = std::string("DirectML inference exception: ") + e.what();
        KOMA_LOG_ERROR("DML", "%s", out_error.c_str());
        return false;
    }
}

} // namespace koma
