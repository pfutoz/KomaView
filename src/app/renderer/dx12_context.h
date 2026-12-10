#pragma once

#include <cstdint>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <mutex>
#include <string>
#include <vector>
#include <windows.h>
#include <wrl/client.h>

namespace koma {

struct GpuAdapterInfo {
    uint32_t adapter_index = 0;       // DXGI EnumAdapters1 index (matches DirectML device_id)
    std::wstring name;
    uint64_t dedicated_vram_mb = 0;
    uint64_t shared_mem_mb = 0;
    uint32_t vendor_id = 0;
    bool is_discrete = false;
    LUID luid{};
};

enum class GpuProfile {
    HighEnd, // >= 6 GB dedicated VRAM (e.g. RTX 5070 12GB)
    Balanced, // 2-6 GB dedicated VRAM
    LaptopEco // iGPU / < 2 GB dedicated VRAM
};

class Dx12Context {
public:
    static constexpr uint32_t kFrameCount = 3;
    static constexpr uint32_t kMaxSrvDescriptors = 2048;

    Dx12Context() = default;
    ~Dx12Context();

    static std::vector<GpuAdapterInfo> EnumerateAdapters();
    static GpuProfile DetectProfile(const GpuAdapterInfo& adapter);

    bool Initialize(HWND hwnd, uint32_t width, uint32_t height, int preferred_adapter_index = -1);
    void Shutdown();
    void Resize(uint32_t width, uint32_t height);

    void BeginFrame(const float clear_color[4]);
    void EndFrame(bool vsync = true);
    void WaitForGpu();

    // Descriptor allocator for SRV heap (slot 0 is reserved for Dear ImGui font atlas)
    uint32_t AllocateSrvSlot();
    void FreeSrvSlot(uint32_t slot);
    D3D12_CPU_DESCRIPTOR_HANDLE GetSrvCpuHandle(uint32_t slot) const;
    D3D12_GPU_DESCRIPTOR_HANDLE GetSrvGpuHandle(uint32_t slot) const;

    ID3D12Device* Device() const { return device_.Get(); }
    ID3D12CommandQueue* CommandQueue() const { return cmd_queue_.Get(); }
    ID3D12GraphicsCommandList* CommandList() const { return cmd_list_.Get(); }
    ID3D12DescriptorHeap* SrvHeap() const { return srv_heap_.Get(); }
    uint32_t Width() const { return width_; }
    uint32_t Height() const { return height_; }
    uint32_t FrameIndex() const { return frame_index_; }
    uint64_t CompletedFenceValue() const;
    uint64_t CurrentFenceValue() const { return fence_value_; }
    const GpuAdapterInfo& ActiveAdapter() const { return active_adapter_; }
    const std::vector<GpuAdapterInfo>& AllAdapters() const { return adapters_; }

private:
    void CreateRenderTargetViews();
    void ReleaseRenderTargetViews();

    HWND hwnd_ = nullptr;
    uint32_t width_ = 1280;
    uint32_t height_ = 720;

    std::vector<GpuAdapterInfo> adapters_;
    GpuAdapterInfo active_adapter_{};

    Microsoft::WRL::ComPtr<IDXGIFactory6> factory_;
    Microsoft::WRL::ComPtr<ID3D12Device> device_;
    Microsoft::WRL::ComPtr<ID3D12CommandQueue> cmd_queue_;
    Microsoft::WRL::ComPtr<IDXGISwapChain3> swap_chain_;

    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> rtv_heap_;
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> srv_heap_;
    uint32_t rtv_descriptor_size_ = 0;
    uint32_t srv_descriptor_size_ = 0;

    Microsoft::WRL::ComPtr<ID3D12Resource> render_targets_[kFrameCount];
    Microsoft::WRL::ComPtr<ID3D12CommandAllocator> cmd_allocators_[kFrameCount];
    Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> cmd_list_;

    Microsoft::WRL::ComPtr<ID3D12Fence> fence_;
    HANDLE fence_event_ = nullptr;
    uint64_t fence_values_[kFrameCount]{};
    uint64_t fence_value_ = 0;
    uint32_t frame_index_ = 0;

    std::mutex srv_mutex_;
    std::vector<uint32_t> free_srv_slots_;
    uint32_t next_srv_slot_ = 1; // 0 reserved for ImGui
};

} // namespace koma
