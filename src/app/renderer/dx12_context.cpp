#include "app/renderer/dx12_context.h"
#include "common/logger.h"
#include "common/vfs_types.h"

#include <algorithm>

using Microsoft::WRL::ComPtr;

namespace koma {

Dx12Context::~Dx12Context() {
    Shutdown();
}

std::vector<GpuAdapterInfo> Dx12Context::EnumerateAdapters() {
    std::vector<GpuAdapterInfo> result;
    ComPtr<IDXGIFactory6> factory;
    if (FAILED(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory)))) {
        return result;
    }

    for (UINT i = 0;; ++i) {
        ComPtr<IDXGIAdapter1> adapter;
        if (factory->EnumAdapters1(i, &adapter) == DXGI_ERROR_NOT_FOUND) break;
        DXGI_ADAPTER_DESC1 desc{};
        if (FAILED(adapter->GetDesc1(&desc))) continue;
        if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) continue;

        GpuAdapterInfo info;
        info.adapter_index = i;
        info.name = desc.Description;
        info.dedicated_vram_mb = desc.DedicatedVideoMemory / (1024ull * 1024ull);
        info.shared_mem_mb = desc.SharedSystemMemory / (1024ull * 1024ull);
        info.vendor_id = desc.VendorId;
        info.luid = desc.AdapterLuid;
        // Heuristic: dedicated VRAM >= 2GB or NVIDIA vendor usually indicates discrete GPU
        info.is_discrete = (info.dedicated_vram_mb >= 2048) || (info.vendor_id == 0x10DE);
        result.push_back(std::move(info));
    }
    return result;
}

GpuProfile Dx12Context::DetectProfile(const GpuAdapterInfo& adapter) {
    if (adapter.dedicated_vram_mb >= 6144) return GpuProfile::HighEnd;
    if (adapter.dedicated_vram_mb >= 2048) return GpuProfile::Balanced;
    return GpuProfile::LaptopEco;
}

bool Dx12Context::Initialize(HWND hwnd, uint32_t width, uint32_t height, int preferred_adapter_index) {
    hwnd_ = hwnd;
    width_ = (std::max)(1u, width);
    height_ = (std::max)(1u, height);

    if (FAILED(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory_)))) {
        KOMA_LOG_ERROR("DX12", "CreateDXGIFactory2 failed");
        return false;
    }

    adapters_ = EnumerateAdapters();
    if (adapters_.empty()) {
        KOMA_LOG_ERROR("DX12", "No hardware DXGI adapters found");
        return false;
    }

    for (const auto& a : adapters_) {
        KOMA_LOG_INFO("DX12", "Found GPU[%u]: %s (VRAM=%llu MB, discrete=%d)",
                      a.adapter_index, WideToUtf8(a.name).c_str(), a.dedicated_vram_mb, a.is_discrete ? 1 : 0);
    }

    // Pick preferred adapter, or highest-VRAM discrete GPU (e.g., RTX 5070 12GB) by default
    size_t chosen = 0;
    if (preferred_adapter_index >= 0) {
        for (size_t i = 0; i < adapters_.size(); ++i) {
            if (static_cast<int>(adapters_[i].adapter_index) == preferred_adapter_index) {
                chosen = i;
                break;
            }
        }
    } else {
        uint64_t best_vram = 0;
        for (size_t i = 0; i < adapters_.size(); ++i) {
            if (adapters_[i].dedicated_vram_mb > best_vram) {
                best_vram = adapters_[i].dedicated_vram_mb;
                chosen = i;
            }
        }
    }
    active_adapter_ = adapters_[chosen];
    KOMA_LOG_INFO("DX12", "Selected DX12 render GPU[%u]: %s",
                  active_adapter_.adapter_index, WideToUtf8(active_adapter_.name).c_str());

    ComPtr<IDXGIAdapter1> adapter;
    if (FAILED(factory_->EnumAdapters1(active_adapter_.adapter_index, &adapter))) {
        KOMA_LOG_ERROR("DX12", "Failed to acquire selected adapter");
        return false;
    }

    if (FAILED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device_)))) {
        KOMA_LOG_ERROR("DX12", "D3D12CreateDevice failed");
        return false;
    }

    D3D12_COMMAND_QUEUE_DESC qdesc{};
    qdesc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    qdesc.Flags = D3D12_COMMAND_QUEUE_FLAG_NONE;
    if (FAILED(device_->CreateCommandQueue(&qdesc, IID_PPV_ARGS(&cmd_queue_)))) {
        KOMA_LOG_ERROR("DX12", "CreateCommandQueue failed");
        return false;
    }

    DXGI_SWAP_CHAIN_DESC1 sc_desc{};
    sc_desc.BufferCount = kFrameCount;
    sc_desc.Width = width_;
    sc_desc.Height = height_;
    sc_desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sc_desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sc_desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    sc_desc.SampleDesc.Count = 1;
    sc_desc.Flags = DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING;

    ComPtr<IDXGISwapChain1> sc1;
    HRESULT hr = factory_->CreateSwapChainForHwnd(cmd_queue_.Get(), hwnd_, &sc_desc, nullptr, nullptr, &sc1);
    if (FAILED(hr)) {
        // Fallback without ALLOW_TEARING
        sc_desc.Flags = 0;
        hr = factory_->CreateSwapChainForHwnd(cmd_queue_.Get(), hwnd_, &sc_desc, nullptr, nullptr, &sc1);
    }
    if (FAILED(hr) || FAILED(sc1.As(&swap_chain_))) {
        KOMA_LOG_ERROR("DX12", "CreateSwapChainForHwnd failed (hr=0x%08lX)", hr);
        return false;
    }
    factory_->MakeWindowAssociation(hwnd_, DXGI_MWA_NO_ALT_ENTER);
    frame_index_ = swap_chain_->GetCurrentBackBufferIndex();

    // RTV heap
    D3D12_DESCRIPTOR_HEAP_DESC rtv_desc{};
    rtv_desc.NumDescriptors = kFrameCount;
    rtv_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    if (FAILED(device_->CreateDescriptorHeap(&rtv_desc, IID_PPV_ARGS(&rtv_heap_)))) return false;
    rtv_descriptor_size_ = device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);

    // Shader-visible SRV heap
    D3D12_DESCRIPTOR_HEAP_DESC srv_desc{};
    srv_desc.NumDescriptors = kMaxSrvDescriptors;
    srv_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    srv_desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    if (FAILED(device_->CreateDescriptorHeap(&srv_desc, IID_PPV_ARGS(&srv_heap_)))) return false;
    srv_descriptor_size_ = device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);

    CreateRenderTargetViews();

    for (uint32_t i = 0; i < kFrameCount; ++i) {
        if (FAILED(device_->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&cmd_allocators_[i])))) {
            return false;
        }
    }

    if (FAILED(device_->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, cmd_allocators_[0].Get(), nullptr, IID_PPV_ARGS(&cmd_list_)))) {
        return false;
    }
    cmd_list_->Close();

    if (FAILED(device_->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence_)))) return false;
    fence_event_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    fence_value_ = 1;

    KOMA_LOG_INFO("DX12", "DirectX 12 initialized (%ux%u)", width_, height_);
    return true;
}

void Dx12Context::Shutdown() {
    if (device_) {
        WaitForGpu();
    }
    ReleaseRenderTargetViews();
    if (fence_event_) {
        CloseHandle(fence_event_);
        fence_event_ = nullptr;
    }
    fence_.Reset();
    cmd_list_.Reset();
    for (auto& a : cmd_allocators_) a.Reset();
    srv_heap_.Reset();
    rtv_heap_.Reset();
    swap_chain_.Reset();
    cmd_queue_.Reset();
    device_.Reset();
    factory_.Reset();
}

void Dx12Context::CreateRenderTargetViews() {
    D3D12_CPU_DESCRIPTOR_HANDLE handle = rtv_heap_->GetCPUDescriptorHandleForHeapStart();
    for (uint32_t i = 0; i < kFrameCount; ++i) {
        swap_chain_->GetBuffer(i, IID_PPV_ARGS(&render_targets_[i]));
        device_->CreateRenderTargetView(render_targets_[i].Get(), nullptr, handle);
        handle.ptr += rtv_descriptor_size_;
    }
}

void Dx12Context::ReleaseRenderTargetViews() {
    for (auto& rt : render_targets_) rt.Reset();
}

void Dx12Context::Resize(uint32_t width, uint32_t height) {
    if (!swap_chain_ || width == 0 || height == 0) return;
    if (width == width_ && height == height_) return;

    WaitForGpu();
    ReleaseRenderTargetViews();

    DXGI_SWAP_CHAIN_DESC desc{};
    swap_chain_->GetDesc(&desc);
    HRESULT hr = swap_chain_->ResizeBuffers(kFrameCount, width, height, desc.BufferDesc.Format, desc.Flags);
    if (SUCCEEDED(hr)) {
        width_ = width;
        height_ = height;
        frame_index_ = swap_chain_->GetCurrentBackBufferIndex();
        CreateRenderTargetViews();
    } else {
        KOMA_LOG_ERROR("DX12", "ResizeBuffers failed (hr=0x%08lX)", hr);
    }
}

void Dx12Context::BeginFrame(const float clear_color[4]) {
    // Wait if this frame's allocator is still in flight on GPU
    uint64_t wait_val = fence_values_[frame_index_];
    if (wait_val != 0 && fence_->GetCompletedValue() < wait_val) {
        fence_->SetEventOnCompletion(wait_val, fence_event_);
        WaitForSingleObject(fence_event_, INFINITE);
    }

    cmd_allocators_[frame_index_]->Reset();
    cmd_list_->Reset(cmd_allocators_[frame_index_].Get(), nullptr);

    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition.pResource = render_targets_[frame_index_].Get();
    barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT;
    barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    cmd_list_->ResourceBarrier(1, &barrier);

    D3D12_CPU_DESCRIPTOR_HANDLE rtv = rtv_heap_->GetCPUDescriptorHandleForHeapStart();
    rtv.ptr += static_cast<size_t>(frame_index_) * rtv_descriptor_size_;
    cmd_list_->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
    cmd_list_->ClearRenderTargetView(rtv, clear_color, 0, nullptr);

    D3D12_VIEWPORT vp{0.0f, 0.0f, static_cast<float>(width_), static_cast<float>(height_), 0.0f, 1.0f};
    D3D12_RECT scissor{0, 0, static_cast<LONG>(width_), static_cast<LONG>(height_)};
    cmd_list_->RSSetViewports(1, &vp);
    cmd_list_->RSSetScissorRects(1, &scissor);

    ID3D12DescriptorHeap* heaps[] = {srv_heap_.Get()};
    cmd_list_->SetDescriptorHeaps(1, heaps);
}

void Dx12Context::EndFrame(bool vsync) {
    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition.pResource = render_targets_[frame_index_].Get();
    barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
    barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_PRESENT;
    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    cmd_list_->ResourceBarrier(1, &barrier);

    cmd_list_->Close();
    ID3D12CommandList* lists[] = {cmd_list_.Get()};
    cmd_queue_->ExecuteCommandLists(1, lists);

    swap_chain_->Present(vsync ? 1 : 0, 0);

    const uint64_t signal_val = fence_value_++;
    cmd_queue_->Signal(fence_.Get(), signal_val);
    fence_values_[frame_index_] = signal_val;
    frame_index_ = swap_chain_->GetCurrentBackBufferIndex();
}

void Dx12Context::WaitForGpu() {
    if (!cmd_queue_ || !fence_) return;
    const uint64_t signal_val = fence_value_++;
    cmd_queue_->Signal(fence_.Get(), signal_val);
    if (fence_->GetCompletedValue() < signal_val) {
        fence_->SetEventOnCompletion(signal_val, fence_event_);
        WaitForSingleObject(fence_event_, INFINITE);
    }
}

uint64_t Dx12Context::CompletedFenceValue() const {
    return fence_ ? fence_->GetCompletedValue() : 0;
}

uint32_t Dx12Context::AllocateSrvSlot() {
    std::lock_guard<std::mutex> lock(srv_mutex_);
    if (!free_srv_slots_.empty()) {
        uint32_t slot = free_srv_slots_.back();
        free_srv_slots_.pop_back();
        return slot;
    }
    if (next_srv_slot_ < kMaxSrvDescriptors) {
        return next_srv_slot_++;
    }
    return UINT32_MAX;
}

void Dx12Context::FreeSrvSlot(uint32_t slot) {
    if (slot == 0 || slot >= kMaxSrvDescriptors) return;
    std::lock_guard<std::mutex> lock(srv_mutex_);
    free_srv_slots_.push_back(slot);
}

D3D12_CPU_DESCRIPTOR_HANDLE Dx12Context::GetSrvCpuHandle(uint32_t slot) const {
    D3D12_CPU_DESCRIPTOR_HANDLE h = srv_heap_->GetCPUDescriptorHandleForHeapStart();
    h.ptr += static_cast<size_t>(slot) * srv_descriptor_size_;
    return h;
}

D3D12_GPU_DESCRIPTOR_HANDLE Dx12Context::GetSrvGpuHandle(uint32_t slot) const {
    D3D12_GPU_DESCRIPTOR_HANDLE h = srv_heap_->GetGPUDescriptorHandleForHeapStart();
    h.ptr += static_cast<size_t>(slot) * srv_descriptor_size_;
    return h;
}

} // namespace koma
