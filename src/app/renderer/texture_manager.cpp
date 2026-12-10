#include "app/renderer/texture_manager.h"
#include "common/logger.h"

#include <cstring>

using Microsoft::WRL::ComPtr;

namespace koma {

TextureManager::TextureManager(Dx12Context* ctx) : ctx_(ctx) {}

TextureManager::~TextureManager() {
    if (ctx_) ctx_->WaitForGpu();
    for (auto& pr : pending_releases_) {
        if (pr.srv_slot != UINT32_MAX && ctx_) {
            ctx_->FreeSrvSlot(pr.srv_slot);
        }
    }
    pending_releases_.clear();
}

std::shared_ptr<GpuTexture> TextureManager::CreateTextureRGBA8(const uint8_t* rgba, uint32_t width, uint32_t height) {
    if (!ctx_ || !ctx_->Device() || !rgba || width == 0 || height == 0) return nullptr;

    uint32_t slot = ctx_->AllocateSrvSlot();
    if (slot == UINT32_MAX) {
        KOMA_LOG_WARN("TEX", "SRV descriptor heap exhausted!");
        return nullptr;
    }

    D3D12_RESOURCE_DESC tex_desc{};
    tex_desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    tex_desc.Width = width;
    tex_desc.Height = height;
    tex_desc.DepthOrArraySize = 1;
    tex_desc.MipLevels = 1;
    tex_desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    tex_desc.SampleDesc.Count = 1;
    tex_desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;

    D3D12_HEAP_PROPERTIES default_heap{};
    default_heap.Type = D3D12_HEAP_TYPE_DEFAULT;

    ComPtr<ID3D12Resource> texture;
    HRESULT hr = ctx_->Device()->CreateCommittedResource(
        &default_heap, D3D12_HEAP_FLAG_NONE, &tex_desc,
        D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&texture));
    if (FAILED(hr)) {
        ctx_->FreeSrvSlot(slot);
        KOMA_LOG_ERROR("TEX", "CreateCommittedResource(texture %ux%u) failed hr=0x%08lX", width, height, hr);
        return nullptr;
    }

    D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
    UINT num_rows = 0;
    UINT64 row_size_bytes = 0;
    UINT64 total_bytes = 0;
    ctx_->Device()->GetCopyableFootprints(&tex_desc, 0, 1, 0, &footprint, &num_rows, &row_size_bytes, &total_bytes);

    D3D12_HEAP_PROPERTIES upload_heap{};
    upload_heap.Type = D3D12_HEAP_TYPE_UPLOAD;
    D3D12_RESOURCE_DESC buf_desc{};
    buf_desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    buf_desc.Width = total_bytes;
    buf_desc.Height = 1;
    buf_desc.DepthOrArraySize = 1;
    buf_desc.MipLevels = 1;
    buf_desc.Format = DXGI_FORMAT_UNKNOWN;
    buf_desc.SampleDesc.Count = 1;
    buf_desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

    ComPtr<ID3D12Resource> staging;
    hr = ctx_->Device()->CreateCommittedResource(
        &upload_heap, D3D12_HEAP_FLAG_NONE, &buf_desc,
        D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&staging));
    if (FAILED(hr)) {
        ctx_->FreeSrvSlot(slot);
        KOMA_LOG_ERROR("TEX", "CreateCommittedResource(staging) failed hr=0x%08lX", hr);
        return nullptr;
    }

    uint8_t* mapped = nullptr;
    D3D12_RANGE read_range{0, 0};
    if (FAILED(staging->Map(0, &read_range, reinterpret_cast<void**>(&mapped)))) {
        ctx_->FreeSrvSlot(slot);
        return nullptr;
    }
    const size_t src_stride = static_cast<size_t>(width) * 4;
    for (uint32_t y = 0; y < height; ++y) {
        std::memcpy(mapped + footprint.Offset + static_cast<size_t>(y) * footprint.Footprint.RowPitch,
                    rgba + static_cast<size_t>(y) * src_stride, src_stride);
    }
    staging->Unmap(0, nullptr);

    D3D12_TEXTURE_COPY_LOCATION dst_loc{};
    dst_loc.pResource = texture.Get();
    dst_loc.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    dst_loc.SubresourceIndex = 0;

    D3D12_TEXTURE_COPY_LOCATION src_loc{};
    src_loc.pResource = staging.Get();
    src_loc.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    src_loc.PlacedFootprint = footprint;

    auto* cmd = ctx_->CommandList();
    cmd->CopyTextureRegion(&dst_loc, 0, 0, 0, &src_loc, nullptr);

    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition.pResource = texture.Get();
    barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
    barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    cmd->ResourceBarrier(1, &barrier);

    D3D12_SHADER_RESOURCE_VIEW_DESC srv_desc{};
    srv_desc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    srv_desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    srv_desc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    srv_desc.Texture2D.MipLevels = 1;
    ctx_->Device()->CreateShaderResourceView(texture.Get(), &srv_desc, ctx_->GetSrvCpuHandle(slot));

    // Keep staging buffer alive until this frame finishes on GPU
    PendingRelease stage_rel;
    stage_rel.fence_value = ctx_->CurrentFenceValue() + 1;
    stage_rel.resource = std::move(staging);
    stage_rel.srv_slot = UINT32_MAX;
    stage_rel.vram_bytes = 0;
    pending_releases_.push_back(std::move(stage_rel));

    auto tex = std::make_shared<GpuTexture>();
    tex->resource = std::move(texture);
    tex->srv_slot = slot;
    tex->gpu_handle = ctx_->GetSrvGpuHandle(slot);
    tex->width = width;
    tex->height = height;
    tex->vram_bytes = static_cast<size_t>(width) * height * 4;
    active_vram_bytes_ += tex->vram_bytes;
    return tex;
}

void TextureManager::ReleaseTexture(std::shared_ptr<GpuTexture> tex) {
    if (!tex || !tex->Valid() || !ctx_) return;
    PendingRelease rel;
    rel.fence_value = ctx_->CurrentFenceValue() + 1;
    rel.resource = tex->resource;
    rel.srv_slot = tex->srv_slot;
    rel.vram_bytes = tex->vram_bytes;
    pending_releases_.push_back(std::move(rel));
    tex->resource.Reset();
    tex->srv_slot = UINT32_MAX;
}

void TextureManager::ProcessDeferredReleases() {
    if (!ctx_) return;
    uint64_t completed = ctx_->CompletedFenceValue();
    size_t write_idx = 0;
    for (size_t i = 0; i < pending_releases_.size(); ++i) {
        auto& pr = pending_releases_[i];
        if (completed >= pr.fence_value) {
            if (pr.srv_slot != UINT32_MAX) {
                ctx_->FreeSrvSlot(pr.srv_slot);
            }
            if (active_vram_bytes_ >= pr.vram_bytes) {
                active_vram_bytes_ -= pr.vram_bytes;
            }
        } else {
            if (write_idx != i) pending_releases_[write_idx] = std::move(pr);
            ++write_idx;
        }
    }
    pending_releases_.resize(write_idx);
}

} // namespace koma
