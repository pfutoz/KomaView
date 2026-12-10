#pragma once

#include "app/renderer/dx12_context.h"
#include "app/renderer/texture_manager.h"

#include <d3d12.h>
#include <memory>
#include <wrl/client.h>

namespace koma {

enum class FitMode {
    FitWindow = 0,
    FitWidth = 1,
    FitHeight = 2,
    Original = 3
};

struct ColorAdjustSettings {
    float black_point = 0.0f;       // 0.0 .. 0.4
    float white_point = 1.0f;       // 0.6 .. 1.0
    float gamma = 1.0f;             // 0.5 .. 2.5
    float deyellow = 0.0f;          // 0.0 .. 1.0 (aged manga paper de-yellowing)
    float grayscale = 0.0f;         // 0.0 .. 1.0 (monochrome color-noise suppression)
    float sharpness = 0.0f;         // 0.0 .. 1.0
};

struct PageDrawItem {
    std::shared_ptr<GpuTexture> original;
    std::shared_ptr<GpuTexture> upscaled; // optional (if AI upscaled is ready)
};

struct MangaViewState {
    FitMode fit_mode = FitMode::FitWindow;
    float zoom = 1.0f;
    float pan_x = 0.0f;             // pixels
    float pan_y = 0.0f;             // pixels
    bool spread_mode = true;
    bool right_to_left = true;      // Japanese manga default
    bool compare_enabled = false;
    float compare_ratio = 0.5f;     // 0.0 .. 1.0 screen X
    bool loupe_active = false;
    float loupe_mouse_x = 0.0f;
    float loupe_mouse_y = 0.0f;
    float loupe_zoom = 2.5f;
    float loupe_size = 260.0f;
    ColorAdjustSettings color;
};

struct ScreenRect {
    float x = 0.0f;
    float y = 0.0f;
    float w = 0.0f;
    float h = 0.0f;
};

class MangaRenderer {
public:
    explicit MangaRenderer(Dx12Context* ctx);
    ~MangaRenderer() = default;

    bool Initialize();

    // Renders 1 page (or 2 pages in spread mode) into the specified viewport sub-rect (in pixels).
    void RenderPages(const PageDrawItem& primary, const PageDrawItem* secondary,
                     const MangaViewState& view, const ScreenRect& viewport_rect);

private:
    struct alignas(4) RootConstants {
        float rect_ndc[4];
        float uv_rect[4];
        float adjust_params[4];
        float extra_params[4];
        float texel_info[4];
    };

    void DrawQuad(const PageDrawItem& item, const ScreenRect& screen_rect,
                  const float uv_rect[4], const MangaViewState& view, bool allow_compare);

    Dx12Context* ctx_ = nullptr;
    Microsoft::WRL::ComPtr<ID3D12RootSignature> root_sig_;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> pso_;
};

} // namespace koma
