#pragma once

#include "core/d3d12_diagnostics.h"
#include "core/sample.h"

#include <Windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>

namespace gfxbox {

struct GfxContextOptions {
    bool enableDebugLayer = false;
    bool strictD3D12 = false;
    bool useWarp = false;
};

class GfxContext {
public:
    static constexpr uint32_t kBackBufferCount = 2;
    static constexpr DXGI_FORMAT kBackBufferFormat = DXGI_FORMAT_R8G8B8A8_UNORM;

    GfxContext() = default;
    ~GfxContext();

    GfxContext(const GfxContext&) = delete;
    GfxContext& operator=(const GfxContext&) = delete;

    bool Initialize(HWND hwnd, uint32_t width, uint32_t height, const GfxContextOptions& options);
    void Shutdown();

    bool Resize(uint32_t width, uint32_t height);
    bool WaitForGpuIdle();

    // Executes a short synchronous command list (e.g., uploading initial vertex/texture buffers).
    bool ExecuteImmediate(const std::function<bool(ID3D12GraphicsCommandList*)>& recordFn);

    bool BeginFrame(FrameContext& outFrame);
    bool EndFrame(
        bool vsync,
        const std::filesystem::path* screenshotPath = nullptr,
        std::string* outCaptureError = nullptr
    );

    ID3D12Device* Device() const { return device_.Get(); }
    ID3D12CommandQueue* CommandQueue() const { return commandQueue_.Get(); }
    DXGI_FORMAT BackBufferFormat() const { return kBackBufferFormat; }
    uint32_t Width() const { return width_; }
    uint32_t Height() const { return height_; }
    uint32_t CurrentBackBufferIndex() const { return frameIndex_; }
    const std::string& AdapterName() const { return adapterName_; }
    bool IsWarp() const { return isWarp_; }
    bool IsAllowTearingSupported() const { return allowTearing_; }
    bool IsDebugLayerEnabled() const { return diagnostics_.IsDebugLayerEnabled(); }
    D3D12Diagnostics& Diagnostics() { return diagnostics_; }
    const D3D12Diagnostics& Diagnostics() const { return diagnostics_; }

private:
    bool CreateSwapChainResources();
    bool WaitForFenceValue(UINT64 fenceValue);

    D3D12Diagnostics diagnostics_;

    Microsoft::WRL::ComPtr<IDXGIFactory6> factory_;
    Microsoft::WRL::ComPtr<ID3D12Device> device_;
    Microsoft::WRL::ComPtr<ID3D12CommandQueue> commandQueue_;
    Microsoft::WRL::ComPtr<IDXGISwapChain4> swapChain_;
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> rtvHeap_;
    UINT rtvDescriptorSize_ = 0;

    std::array<Microsoft::WRL::ComPtr<ID3D12Resource>, kBackBufferCount> backBuffers_{};
    std::array<Microsoft::WRL::ComPtr<ID3D12CommandAllocator>, kBackBufferCount> commandAllocators_{};
    std::array<UINT64, kBackBufferCount> frameFenceValues_{};

    Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> commandList_;
    Microsoft::WRL::ComPtr<ID3D12CommandAllocator> immediateAllocator_;
    Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> immediateCommandList_;

    Microsoft::WRL::ComPtr<ID3D12Fence> fence_;
    HANDLE fenceEvent_ = nullptr;
    UINT64 nextFenceValue_ = 1;

    uint32_t width_ = 0;
    uint32_t height_ = 0;
    uint32_t frameIndex_ = 0;
    std::string adapterName_;
    bool isWarp_ = false;
    bool allowTearing_ = false;
    bool initialized_ = false;
};

} // namespace gfxbox
