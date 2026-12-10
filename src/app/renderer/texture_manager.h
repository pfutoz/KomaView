#pragma once

#include "app/renderer/dx12_context.h"

#include <cstdint>
#include <d3d12.h>
#include <memory>
#include <mutex>
#include <vector>
#include <wrl/client.h>

namespace koma {

struct GpuTexture {
    Microsoft::WRL::ComPtr<ID3D12Resource> resource;
    uint32_t srv_slot = UINT32_MAX;
    D3D12_GPU_DESCRIPTOR_HANDLE gpu_handle{};
    uint32_t width = 0;
    uint32_t height = 0;
    size_t vram_bytes = 0;

    bool Valid() const { return resource != nullptr && srv_slot != UINT32_MAX && width > 0 && height > 0; }
};

// Manages DX12 RGBA8 texture uploads and fence-safe deferred deletion.
class TextureManager {
public:
    explicit TextureManager(Dx12Context* ctx);
    ~TextureManager();

    // Uploads RGBA8 pixel data to GPU VRAM on the active command list (or dedicated upload batch).
    // Must be called on the main/render thread between BeginFrame() and EndFrame().
    std::shared_ptr<GpuTexture> CreateTextureRGBA8(const uint8_t* rgba, uint32_t width, uint32_t height);

    // Enqueues texture for safe destruction once GPU finishes the current frame.
    void ReleaseTexture(std::shared_ptr<GpuTexture> tex);

    // Reclaims completed staging buffers and retired textures. Call once per frame after BeginFrame().
    void ProcessDeferredReleases();

    size_t ActiveVramBytes() const { return active_vram_bytes_; }

private:
    struct PendingRelease {
        uint64_t fence_value = 0;
        Microsoft::WRL::ComPtr<ID3D12Resource> resource;
        uint32_t srv_slot = UINT32_MAX;
        size_t vram_bytes = 0;
    };

    Dx12Context* ctx_ = nullptr;
    std::vector<PendingRelease> pending_releases_;
    size_t active_vram_bytes_ = 0;
};

} // namespace koma
