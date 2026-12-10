#include "app/renderer/manga_renderer.h"
#include "common/logger.h"

#include <algorithm>
#include <d3dcompiler.h>
#include <filesystem>

using Microsoft::WRL::ComPtr;

namespace koma {

namespace {

// Embedded fallback HLSL so KomaView works even if shaders/manga_ps.hlsl is moved.
const char* kFallbackShaderSource = R"(
cbuffer MangaConstants : register(b0) {
    float4 rect_ndc;
    float4 uv_rect;
    float4 adjust_params;
    float4 extra_params;
    float4 texel_info;
};
Texture2D<float4> g_origTex : register(t0);
Texture2D<float4> g_upTex   : register(t1);
SamplerState      g_sampler : register(s0);
struct VSOut {
    float4 pos : SV_POSITION;
    float2 uv  : TEXCOORD0;
    float  ndc_x : TEXCOORD1;
};
VSOut VSMain(uint vid : SV_VertexID) {
    float2 corner = float2((vid & 1) ? 1.0 : 0.0, (vid & 2) ? 1.0 : 0.0);
    VSOut o;
    float x = rect_ndc.x + corner.x * rect_ndc.z;
    float y = rect_ndc.y - corner.y * rect_ndc.w;
    o.pos = float4(x, y, 0.0, 1.0);
    o.uv = uv_rect.xy + corner * uv_rect.zw;
    o.ndc_x = x;
    return o;
}
float4 PSMain(VSOut i) : SV_TARGET {
    bool use_up = (extra_params.w > 0.5);
    if (extra_params.z > -1.5 && i.ndc_x < extra_params.z) use_up = false;
    float3 col = use_up ? g_upTex.Sample(g_sampler, i.uv).rgb : g_origTex.Sample(g_sampler, i.uv).rgb;
    float bp = adjust_params.x;
    float wp = max(bp + 0.05, adjust_params.y);
    col = pow(saturate((col - bp) / (wp - bp)), 1.0 / max(0.1, adjust_params.z));
    return float4(col, 1.0);
}
)";

bool CompileShader(const std::wstring& path, const char* entry, const char* target, ComPtr<ID3DBlob>& out_blob) {
    ComPtr<ID3DBlob> err;
    HRESULT hr = E_FAIL;
    if (std::filesystem::exists(path)) {
        hr = D3DCompileFromFile(path.c_str(), nullptr, D3D_COMPILE_STANDARD_FILE_INCLUDE,
                                entry, target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &out_blob, &err);
    }
    if (FAILED(hr)) {
        if (err) {
            KOMA_LOG_WARN("RENDER", "Shader file compile failed (%s): %s. Using embedded fallback.",
                          entry, static_cast<const char*>(err->GetBufferPointer()));
        }
        err.Reset();
        hr = D3DCompile(kFallbackShaderSource, strlen(kFallbackShaderSource), "fallback_manga.hlsl",
                        nullptr, nullptr, entry, target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &out_blob, &err);
    }
    if (FAILED(hr)) {
        if (err) KOMA_LOG_ERROR("RENDER", "Shader compile failed: %s", static_cast<const char*>(err->GetBufferPointer()));
        return false;
    }
    return true;
}

} // namespace

MangaRenderer::MangaRenderer(Dx12Context* ctx) : ctx_(ctx) {}

bool MangaRenderer::Initialize() {
    if (!ctx_ || !ctx_->Device()) return false;

    wchar_t exe_path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, exe_path, MAX_PATH);
    std::wstring shader_path = (std::filesystem::path(exe_path).parent_path() / L"shaders" / L"manga_ps.hlsl").wstring();

    ComPtr<ID3DBlob> vs_blob, ps_blob;
    if (!CompileShader(shader_path, "VSMain", "vs_5_0", vs_blob)) return false;
    if (!CompileShader(shader_path, "PSMain", "ps_5_0", ps_blob)) return false;

    // Root parameters:
    // [0] 20 x 32-bit root constants (b0)
    // [1] SRV table t0 (original texture)
    // [2] SRV table t1 (upscaled texture)
    D3D12_DESCRIPTOR_RANGE range_t0{};
    range_t0.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    range_t0.NumDescriptors = 1;
    range_t0.BaseShaderRegister = 0;

    D3D12_DESCRIPTOR_RANGE range_t1{};
    range_t1.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    range_t1.NumDescriptors = 1;
    range_t1.BaseShaderRegister = 1;

    D3D12_ROOT_PARAMETER params[3]{};
    params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    params[0].Constants.ShaderRegister = 0;
    params[0].Constants.RegisterSpace = 0;
    params[0].Constants.Num32BitValues = sizeof(RootConstants) / 4;
    params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

    params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    params[1].DescriptorTable.NumDescriptorRanges = 1;
    params[1].DescriptorTable.pDescriptorRanges = &range_t0;
    params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

    params[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    params[2].DescriptorTable.NumDescriptorRanges = 1;
    params[2].DescriptorTable.pDescriptorRanges = &range_t1;
    params[2].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

    D3D12_STATIC_SAMPLER_DESC sampler{};
    sampler.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
    sampler.AddressU = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    sampler.AddressV = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    sampler.ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER;
    sampler.MaxLOD = D3D12_FLOAT32_MAX;
    sampler.ShaderRegister = 0;
    sampler.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

    D3D12_ROOT_SIGNATURE_DESC rs_desc{};
    rs_desc.NumParameters = 3;
    rs_desc.pParameters = params;
    rs_desc.NumStaticSamplers = 1;
    rs_desc.pStaticSamplers = &sampler;
    rs_desc.Flags = D3D12_ROOT_SIGNATURE_FLAG_NONE;

    ComPtr<ID3DBlob> sig_blob, err_blob;
    if (FAILED(D3D12SerializeRootSignature(&rs_desc, D3D_ROOT_SIGNATURE_VERSION_1, &sig_blob, &err_blob))) {
        if (err_blob) KOMA_LOG_ERROR("RENDER", "RootSig serialize failed: %s", static_cast<const char*>(err_blob->GetBufferPointer()));
        return false;
    }
    if (FAILED(ctx_->Device()->CreateRootSignature(0, sig_blob->GetBufferPointer(), sig_blob->GetBufferSize(), IID_PPV_ARGS(&root_sig_)))) {
        return false;
    }

    D3D12_GRAPHICS_PIPELINE_STATE_DESC pso_desc{};
    pso_desc.pRootSignature = root_sig_.Get();
    pso_desc.VS = {vs_blob->GetBufferPointer(), vs_blob->GetBufferSize()};
    pso_desc.PS = {ps_blob->GetBufferPointer(), ps_blob->GetBufferSize()};
    pso_desc.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    pso_desc.SampleMask = UINT_MAX;
    pso_desc.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    pso_desc.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    pso_desc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    pso_desc.NumRenderTargets = 1;
    pso_desc.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
    pso_desc.SampleDesc.Count = 1;

    if (FAILED(ctx_->Device()->CreateGraphicsPipelineState(&pso_desc, IID_PPV_ARGS(&pso_)))) {
        KOMA_LOG_ERROR("RENDER", "CreateGraphicsPipelineState failed");
        return false;
    }

    KOMA_LOG_INFO("RENDER", "MangaRenderer initialized");
    return true;
}

void MangaRenderer::DrawQuad(const PageDrawItem& item, const ScreenRect& screen_rect,
                             const float uv_rect[4], const MangaViewState& view, bool allow_compare) {
    if (!item.original || !item.original->Valid()) return;

    auto* cmd = ctx_->CommandList();
    const float vp_w = static_cast<float>((std::max)(1u, ctx_->Width()));
    const float vp_h = static_cast<float>((std::max)(1u, ctx_->Height()));

    const auto& active_tex = (item.upscaled && item.upscaled->Valid()) ? item.upscaled : item.original;
    bool has_up = (item.upscaled && item.upscaled->Valid());

    RootConstants rc{};
    rc.rect_ndc[0] = (screen_rect.x / vp_w) * 2.0f - 1.0f;
    rc.rect_ndc[1] = 1.0f - (screen_rect.y / vp_h) * 2.0f;
    rc.rect_ndc[2] = (screen_rect.w / vp_w) * 2.0f;
    rc.rect_ndc[3] = (screen_rect.h / vp_h) * 2.0f;

    rc.uv_rect[0] = uv_rect[0];
    rc.uv_rect[1] = uv_rect[1];
    rc.uv_rect[2] = uv_rect[2];
    rc.uv_rect[3] = uv_rect[3];

    rc.adjust_params[0] = view.color.black_point;
    rc.adjust_params[1] = view.color.white_point;
    rc.adjust_params[2] = view.color.gamma;
    rc.adjust_params[3] = view.color.deyellow;

    rc.extra_params[0] = view.color.grayscale;
    rc.extra_params[1] = view.color.sharpness;
    rc.extra_params[2] = (allow_compare && view.compare_enabled && has_up)
                             ? (view.compare_ratio * 2.0f - 1.0f)
                             : -2.0f;
    rc.extra_params[3] = has_up ? 1.0f : 0.0f;

    rc.texel_info[0] = 1.0f / static_cast<float>((std::max)(1u, active_tex->width));
    rc.texel_info[1] = 1.0f / static_cast<float>((std::max)(1u, active_tex->height));
    rc.texel_info[2] = vp_w;
    rc.texel_info[3] = vp_h;

    cmd->SetGraphicsRoot32BitConstants(0, sizeof(RootConstants) / 4, &rc, 0);
    cmd->SetGraphicsRootDescriptorTable(1, item.original->gpu_handle);
    cmd->SetGraphicsRootDescriptorTable(2, active_tex->gpu_handle);
    cmd->DrawInstanced(4, 1, 0, 0);
}

void MangaRenderer::RenderPages(const PageDrawItem& primary, const PageDrawItem* secondary,
                                const MangaViewState& view, const ScreenRect& viewport_rect) {
    if (!pso_ || !root_sig_ || !primary.original || !primary.original->Valid()) return;

    auto* cmd = ctx_->CommandList();
    cmd->SetPipelineState(pso_.Get());
    cmd->SetGraphicsRootSignature(root_sig_.Get());
    cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);

    // Clip to content viewport rect so pages do not bleed under sidebars
    D3D12_RECT scissor{
        static_cast<LONG>((std::max)(0.0f, viewport_rect.x)),
        static_cast<LONG>((std::max)(0.0f, viewport_rect.y)),
        static_cast<LONG>((std::min)(static_cast<float>(ctx_->Width()), viewport_rect.x + viewport_rect.w)),
        static_cast<LONG>((std::min)(static_cast<float>(ctx_->Height()), viewport_rect.y + viewport_rect.h))
    };
    cmd->RSSetScissorRects(1, &scissor);

    const bool has_two = (secondary && secondary->original && secondary->original->Valid());
    const float p1_w = static_cast<float>(primary.original->width);
    const float p1_h = static_cast<float>(primary.original->height);

    float total_w = p1_w;
    float total_h = p1_h;
    float p2_scaled_w = 0.0f;

    if (has_two) {
        // Normalize secondary page height to match primary page height for clean spread alignment
        float p2_w = static_cast<float>(secondary->original->width);
        float p2_h = static_cast<float>(secondary->original->height);
        p2_scaled_w = p2_w * (p1_h / (std::max)(1.0f, p2_h));
        total_w = p1_w + p2_scaled_w;
    }

    float base_scale = 1.0f;
    switch (view.fit_mode) {
        case FitMode::FitWindow:
            base_scale = (std::min)(viewport_rect.w / total_w, viewport_rect.h / total_h);
            break;
        case FitMode::FitWidth:
            base_scale = viewport_rect.w / total_w;
            break;
        case FitMode::FitHeight:
            base_scale = viewport_rect.h / total_h;
            break;
        case FitMode::Original:
            base_scale = 1.0f;
            break;
    }
    const float scale = base_scale * view.zoom;
    const float draw_total_w = total_w * scale;
    const float draw_h = total_h * scale;

    const float origin_x = viewport_rect.x + (viewport_rect.w - draw_total_w) * 0.5f + view.pan_x;
    const float origin_y = viewport_rect.y + (viewport_rect.h - draw_h) * 0.5f + view.pan_y;

    const float full_uv[4] = {0.0f, 0.0f, 1.0f, 1.0f};
    ScreenRect left_rect{}, right_rect{};
    const PageDrawItem* left_item = nullptr;
    const PageDrawItem* right_item = nullptr;

    if (!has_two) {
        left_rect = {origin_x, origin_y, draw_total_w, draw_h};
        left_item = &primary;
        DrawQuad(*left_item, left_rect, full_uv, view, true);
    } else {
        float w1 = p1_w * scale;
        float w2 = p2_scaled_w * scale;
        if (view.right_to_left) {
            // Japanese manga: primary (page N) on right, secondary (page N+1) on left
            left_item = secondary;
            right_item = &primary;
            left_rect = {origin_x, origin_y, w2, draw_h};
            right_rect = {origin_x + w2, origin_y, w1, draw_h};
        } else {
            left_item = &primary;
            right_item = secondary;
            left_rect = {origin_x, origin_y, w1, draw_h};
            right_rect = {origin_x + w1, origin_y, w2, draw_h};
        }
        DrawQuad(*left_item, left_rect, full_uv, view, true);
        DrawQuad(*right_item, right_rect, full_uv, view, true);
    }

    // Loupe (magnifying glass overlay around mouse cursor)
    if (view.loupe_active) {
        auto try_loupe = [&](const PageDrawItem* item, const ScreenRect& r) {
            if (!item || !item->original) return false;
            if (view.loupe_mouse_x < r.x || view.loupe_mouse_x > r.x + r.w ||
                view.loupe_mouse_y < r.y || view.loupe_mouse_y > r.y + r.h) {
                return false;
            }
            float u = (view.loupe_mouse_x - r.x) / (std::max)(1.0f, r.w);
            float v = (view.loupe_mouse_y - r.y) / (std::max)(1.0f, r.h);
            float half_w_uv = (view.loupe_size * 0.5f) / (std::max)(1.0f, r.w * view.loupe_zoom);
            float half_h_uv = (view.loupe_size * 0.5f) / (std::max)(1.0f, r.h * view.loupe_zoom);
            float uv[4] = {
                std::clamp(u - half_w_uv, 0.0f, 1.0f),
                std::clamp(v - half_h_uv, 0.0f, 1.0f),
                (std::min)(1.0f, half_w_uv * 2.0f),
                (std::min)(1.0f, half_h_uv * 2.0f)
            };
            ScreenRect loupe_rect{
                view.loupe_mouse_x - view.loupe_size * 0.5f,
                view.loupe_mouse_y - view.loupe_size * 0.5f,
                view.loupe_size,
                view.loupe_size
            };
            DrawQuad(*item, loupe_rect, uv, view, false);
            return true;
        };
        if (!try_loupe(left_item, left_rect)) {
            try_loupe(right_item, right_rect);
        }
    }

    // Restore full window scissor for Dear ImGui
    D3D12_RECT full_scissor{0, 0, static_cast<LONG>(ctx_->Width()), static_cast<LONG>(ctx_->Height())};
    cmd->RSSetScissorRects(1, &full_scissor);
}

} // namespace koma
