#include "core/gfx_context.h"

#include "core/screen_capture.h"

#include <algorithm>
#include <cstdio>

namespace gfxbox {

using Microsoft::WRL::ComPtr;

namespace {

std::string WideToUtf8(const wchar_t* wide) {
    if (!wide || *wide == L'\0') {
        return {};
    }
    const int len = WideCharToMultiByte(CP_UTF8, 0, wide, -1, nullptr, 0, nullptr, nullptr);
    if (len <= 1) {
        return {};
    }
    std::string result(static_cast<size_t>(len - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide, -1, result.data(), len, nullptr, nullptr);
    return result;
}

} // namespace

GfxContext::~GfxContext() {
    Shutdown();
}

bool GfxContext::Initialize(HWND hwnd, uint32_t width, uint32_t height, const GfxContextOptions& options) {
    Shutdown();

    if (!hwnd) {
        std::fprintf(stderr, "[GfxContext] Invalid HWND.\n");
        return false;
    }

    width_ = std::max<uint32_t>(1, width);
    height_ = std::max<uint32_t>(1, height);

    if (!diagnostics_.EnableDebugLayer(options.enableDebugLayer, options.strictD3D12)) {
        return false;
    }

    UINT dxgiFactoryFlags = 0;
    if (diagnostics_.IsDebugLayerEnabled()) {
        dxgiFactoryFlags |= DXGI_CREATE_FACTORY_DEBUG;
    }

    HRESULT hr = CreateDXGIFactory2(dxgiFactoryFlags, IID_PPV_ARGS(&factory_));
    if (FAILED(hr)) {
        std::fprintf(stderr, "[GfxContext] CreateDXGIFactory2 failed (hr=0x%08X).\n", static_cast<unsigned>(hr));
        Shutdown();
        return false;
    }

    BOOL tearingSupported = FALSE;
    if (SUCCEEDED(factory_->CheckFeatureSupport(
            DXGI_FEATURE_PRESENT_ALLOW_TEARING,
            &tearingSupported,
            sizeof(tearingSupported)))) {
        allowTearing_ = (tearingSupported == TRUE);
    } else {
        allowTearing_ = false;
    }

    ComPtr<IDXGIAdapter1> adapter;
    if (options.useWarp) {
        hr = factory_->EnumWarpAdapter(IID_PPV_ARGS(&adapter));
        if (FAILED(hr) || !adapter) {
            std::fprintf(stderr, "[GfxContext] EnumWarpAdapter failed (hr=0x%08X).\n", static_cast<unsigned>(hr));
            Shutdown();
            return false;
        }
        isWarp_ = true;
    } else {
        for (UINT idx = 0;
             factory_->EnumAdapterByGpuPreference(idx, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&adapter)) != DXGI_ERROR_NOT_FOUND;
             ++idx) {
            DXGI_ADAPTER_DESC1 desc{};
            adapter->GetDesc1(&desc);
            if ((desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0) {
                adapter.Reset();
                continue;
            }
            if (SUCCEEDED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, __uuidof(ID3D12Device), nullptr))) {
                break;
            }
            adapter.Reset();
        }
        if (!adapter) {
            std::fprintf(stderr, "[GfxContext] No compatible hardware D3D12 adapter found; falling back to WARP.\n");
            hr = factory_->EnumWarpAdapter(IID_PPV_ARGS(&adapter));
            if (FAILED(hr) || !adapter) {
                std::fprintf(stderr, "[GfxContext] EnumWarpAdapter fallback failed (hr=0x%08X).\n",
                    static_cast<unsigned>(hr));
                Shutdown();
                return false;
            }
            isWarp_ = true;
        } else {
            isWarp_ = false;
        }
    }

    DXGI_ADAPTER_DESC1 adapterDesc{};
    if (SUCCEEDED(adapter->GetDesc1(&adapterDesc))) {
        adapterName_ = WideToUtf8(adapterDesc.Description);
    }

    hr = D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&device_));
    if (FAILED(hr)) {
        hr = D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device_));
    }
    if (FAILED(hr) || !device_) {
        std::fprintf(stderr, "[GfxContext] D3D12CreateDevice failed (hr=0x%08X).\n", static_cast<unsigned>(hr));
        Shutdown();
        return false;
    }

    diagnostics_.AttachDevice(device_.Get());

    D3D12_COMMAND_QUEUE_DESC queueDesc{};
    queueDesc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    queueDesc.Priority = D3D12_COMMAND_QUEUE_PRIORITY_NORMAL;
    queueDesc.Flags = D3D12_COMMAND_QUEUE_FLAG_NONE;
    hr = device_->CreateCommandQueue(&queueDesc, IID_PPV_ARGS(&commandQueue_));
    if (FAILED(hr)) {
        std::fprintf(stderr, "[GfxContext] CreateCommandQueue failed (hr=0x%08X).\n", static_cast<unsigned>(hr));
        Shutdown();
        return false;
    }

    DXGI_SWAP_CHAIN_DESC1 swapDesc{};
    swapDesc.Width = width_;
    swapDesc.Height = height_;
    swapDesc.Format = kBackBufferFormat;
    swapDesc.SampleDesc.Count = 1;
    swapDesc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    swapDesc.BufferCount = kBackBufferCount;
    swapDesc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    swapDesc.Flags = allowTearing_ ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0;

    ComPtr<IDXGISwapChain1> swapChain1;
    hr = factory_->CreateSwapChainForHwnd(
        commandQueue_.Get(),
        hwnd,
        &swapDesc,
        nullptr,
        nullptr,
        &swapChain1
    );
    if (FAILED(hr) || !swapChain1) {
        std::fprintf(stderr, "[GfxContext] CreateSwapChainForHwnd failed (hr=0x%08X).\n", static_cast<unsigned>(hr));
        Shutdown();
        return false;
    }

    factory_->MakeWindowAssociation(hwnd, DXGI_MWA_NO_ALT_ENTER);

    hr = swapChain1.As(&swapChain_);
    if (FAILED(hr)) {
        std::fprintf(stderr, "[GfxContext] QueryInterface(IDXGISwapChain4) failed (hr=0x%08X).\n",
            static_cast<unsigned>(hr));
        Shutdown();
        return false;
    }
    frameIndex_ = swapChain_->GetCurrentBackBufferIndex();

    D3D12_DESCRIPTOR_HEAP_DESC rtvHeapDesc{};
    rtvHeapDesc.NumDescriptors = kBackBufferCount;
    rtvHeapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    rtvHeapDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
    hr = device_->CreateDescriptorHeap(&rtvHeapDesc, IID_PPV_ARGS(&rtvHeap_));
    if (FAILED(hr)) {
        std::fprintf(stderr, "[GfxContext] CreateDescriptorHeap(RTV) failed (hr=0x%08X).\n",
            static_cast<unsigned>(hr));
        Shutdown();
        return false;
    }
    rtvDescriptorSize_ = device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);

    if (!CreateSwapChainResources()) {
        Shutdown();
        return false;
    }

    for (uint32_t i = 0; i < kBackBufferCount; ++i) {
        hr = device_->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&commandAllocators_[i]));
        if (FAILED(hr)) {
            std::fprintf(stderr, "[GfxContext] CreateCommandAllocator failed (hr=0x%08X).\n",
                static_cast<unsigned>(hr));
            Shutdown();
            return false;
        }
        frameFenceValues_[i] = 0;
    }

    hr = device_->CreateCommandList(
        0,
        D3D12_COMMAND_LIST_TYPE_DIRECT,
        commandAllocators_[frameIndex_].Get(),
        nullptr,
        IID_PPV_ARGS(&commandList_)
    );
    if (FAILED(hr)) {
        std::fprintf(stderr, "[GfxContext] CreateCommandList failed (hr=0x%08X).\n", static_cast<unsigned>(hr));
        Shutdown();
        return false;
    }
    commandList_->Close();

    hr = device_->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&immediateAllocator_));
    if (FAILED(hr)) {
        Shutdown();
        return false;
    }
    hr = device_->CreateCommandList(
        0,
        D3D12_COMMAND_LIST_TYPE_DIRECT,
        immediateAllocator_.Get(),
        nullptr,
        IID_PPV_ARGS(&immediateCommandList_)
    );
    if (FAILED(hr)) {
        Shutdown();
        return false;
    }
    immediateCommandList_->Close();

    hr = device_->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence_));
    if (FAILED(hr)) {
        std::fprintf(stderr, "[GfxContext] CreateFence failed (hr=0x%08X).\n", static_cast<unsigned>(hr));
        Shutdown();
        return false;
    }

    fenceEvent_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!fenceEvent_) {
        std::fprintf(stderr, "[GfxContext] CreateEventW failed.\n");
        Shutdown();
        return false;
    }

    nextFenceValue_ = 1;
    initialized_ = true;
    diagnostics_.PollMessages(device_.Get());
    return true;
}

void GfxContext::Shutdown() {
    if (initialized_ && commandQueue_ && fence_ && fenceEvent_) {
        WaitForGpuIdle();
    }

    diagnostics_.PollMessages(device_.Get());
    diagnostics_.DetachDevice();

    if (fenceEvent_) {
        CloseHandle(fenceEvent_);
        fenceEvent_ = nullptr;
    }

    fence_.Reset();
    immediateCommandList_.Reset();
    immediateAllocator_.Reset();
    commandList_.Reset();
    for (auto& alloc : commandAllocators_) {
        alloc.Reset();
    }
    for (auto& bb : backBuffers_) {
        bb.Reset();
    }
    rtvHeap_.Reset();
    swapChain_.Reset();
    commandQueue_.Reset();
    device_.Reset();
    factory_.Reset();

    frameFenceValues_.fill(0);
    width_ = 0;
    height_ = 0;
    frameIndex_ = 0;
    isWarp_ = false;
    allowTearing_ = false;
    initialized_ = false;
}

bool GfxContext::CreateSwapChainResources() {
    D3D12_CPU_DESCRIPTOR_HANDLE rtvHandle = rtvHeap_->GetCPUDescriptorHandleForHeapStart();
    for (uint32_t i = 0; i < kBackBufferCount; ++i) {
        const HRESULT hr = swapChain_->GetBuffer(i, IID_PPV_ARGS(&backBuffers_[i]));
        if (FAILED(hr)) {
            std::fprintf(stderr, "[GfxContext] IDXGISwapChain::GetBuffer(%u) failed (hr=0x%08X).\n",
                i, static_cast<unsigned>(hr));
            return false;
        }
        device_->CreateRenderTargetView(backBuffers_[i].Get(), nullptr, rtvHandle);
        rtvHandle.ptr += rtvDescriptorSize_;
    }
    return true;
}

bool GfxContext::WaitForFenceValue(UINT64 fenceValue) {
    if (!fence_ || !fenceEvent_ || fenceValue == 0) {
        return true;
    }
    if (fence_->GetCompletedValue() >= fenceValue) {
        return true;
    }
    const HRESULT hr = fence_->SetEventOnCompletion(fenceValue, fenceEvent_);
    if (FAILED(hr)) {
        std::fprintf(stderr, "[GfxContext] ID3D12Fence::SetEventOnCompletion failed (hr=0x%08X).\n",
            static_cast<unsigned>(hr));
        return false;
    }
    WaitForSingleObject(fenceEvent_, INFINITE);
    return true;
}

bool GfxContext::WaitForGpuIdle() {
    if (!commandQueue_ || !fence_ || !fenceEvent_) {
        return false;
    }
    const UINT64 signalValue = nextFenceValue_++;
    const HRESULT hr = commandQueue_->Signal(fence_.Get(), signalValue);
    if (FAILED(hr)) {
        diagnostics_.PollMessages(device_.Get());
        return false;
    }
    const bool ok = WaitForFenceValue(signalValue);
    diagnostics_.PollMessages(device_.Get());
    return ok;
}

bool GfxContext::Resize(uint32_t width, uint32_t height) {
    if (!initialized_ || width == 0 || height == 0) {
        return true;
    }
    if (width == width_ && height == height_) {
        return true;
    }

    if (!WaitForGpuIdle()) {
        return false;
    }

    for (auto& bb : backBuffers_) {
        bb.Reset();
    }

    const UINT swapFlags = allowTearing_ ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0;
    const HRESULT hr = swapChain_->ResizeBuffers(
        kBackBufferCount,
        width,
        height,
        kBackBufferFormat,
        swapFlags
    );
    if (FAILED(hr)) {
        std::fprintf(stderr, "[GfxContext] ResizeBuffers(%ux%u) failed (hr=0x%08X).\n",
            width, height, static_cast<unsigned>(hr));
        diagnostics_.PollMessages(device_.Get());
        return false;
    }

    width_ = width;
    height_ = height;
    frameIndex_ = swapChain_->GetCurrentBackBufferIndex();
    frameFenceValues_.fill(0);

    const bool ok = CreateSwapChainResources();
    diagnostics_.PollMessages(device_.Get());
    return ok;
}

bool GfxContext::ExecuteImmediate(const std::function<bool(ID3D12GraphicsCommandList*)>& recordFn) {
    if (!initialized_ || !recordFn) {
        return false;
    }

    HRESULT hr = immediateAllocator_->Reset();
    if (FAILED(hr)) {
        return false;
    }
    hr = immediateCommandList_->Reset(immediateAllocator_.Get(), nullptr);
    if (FAILED(hr)) {
        return false;
    }

    const bool userOk = recordFn(immediateCommandList_.Get());
    hr = immediateCommandList_->Close();
    if (FAILED(hr) || !userOk) {
        diagnostics_.PollMessages(device_.Get());
        return false;
    }

    ID3D12CommandList* lists[] = { immediateCommandList_.Get() };
    commandQueue_->ExecuteCommandLists(1, lists);
    return WaitForGpuIdle();
}

bool GfxContext::BeginFrame(FrameContext& outFrame) {
    if (!initialized_) {
        return false;
    }

    if (!WaitForFenceValue(frameFenceValues_[frameIndex_])) {
        return false;
    }

    HRESULT hr = commandAllocators_[frameIndex_]->Reset();
    if (FAILED(hr)) {
        return false;
    }

    hr = commandList_->Reset(commandAllocators_[frameIndex_].Get(), nullptr);
    if (FAILED(hr)) {
        return false;
    }

    ID3D12Resource* backBuffer = backBuffers_[frameIndex_].Get();

    D3D12_RESOURCE_BARRIER toRenderTarget{};
    toRenderTarget.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    toRenderTarget.Transition.pResource = backBuffer;
    toRenderTarget.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    toRenderTarget.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT;
    toRenderTarget.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
    commandList_->ResourceBarrier(1, &toRenderTarget);

    D3D12_CPU_DESCRIPTOR_HANDLE rtv = rtvHeap_->GetCPUDescriptorHandleForHeapStart();
    rtv.ptr += static_cast<SIZE_T>(frameIndex_) * rtvDescriptorSize_;

    outFrame.cmdList = commandList_.Get();
    outFrame.backBuffer = backBuffer;
    outFrame.backBufferRtv = rtv;
    outFrame.width = width_;
    outFrame.height = height_;
    outFrame.frameIndex = frameIndex_;
    return true;
}

bool GfxContext::EndFrame(
    bool vsync,
    const std::filesystem::path* screenshotPath,
    std::string* outCaptureError) {
    if (!initialized_) {
        return false;
    }

    ID3D12Resource* backBuffer = backBuffers_[frameIndex_].Get();
    bool captureOk = true;

    if (screenshotPath != nullptr) {
        captureOk = ScreenCapture::CaptureBackBufferAndPresent(
            device_.Get(),
            commandQueue_.Get(),
            commandList_.Get(),
            backBuffer,
            [this]() { return WaitForGpuIdle(); },
            *screenshotPath,
            outCaptureError
        );
    } else {
        D3D12_RESOURCE_BARRIER toPresent{};
        toPresent.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        toPresent.Transition.pResource = backBuffer;
        toPresent.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        toPresent.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
        toPresent.Transition.StateAfter = D3D12_RESOURCE_STATE_PRESENT;
        commandList_->ResourceBarrier(1, &toPresent);

        const HRESULT closeHr = commandList_->Close();
        if (FAILED(closeHr)) {
            diagnostics_.PollMessages(device_.Get());
            return false;
        }

        ID3D12CommandList* lists[] = { commandList_.Get() };
        commandQueue_->ExecuteCommandLists(1, lists);
    }

    const UINT syncInterval = vsync ? 1u : 0u;
    const UINT presentFlags = (!vsync && allowTearing_) ? DXGI_PRESENT_ALLOW_TEARING : 0u;
    const HRESULT presentHr = swapChain_->Present(syncInterval, presentFlags);
    if (FAILED(presentHr)) {
        std::fprintf(stderr, "[GfxContext] Present failed (hr=0x%08X).\n", static_cast<unsigned>(presentHr));
        diagnostics_.PollMessages(device_.Get());
        return false;
    }

    const UINT64 fenceValue = nextFenceValue_++;
    const HRESULT signalHr = commandQueue_->Signal(fence_.Get(), fenceValue);
    if (FAILED(signalHr)) {
        diagnostics_.PollMessages(device_.Get());
        return false;
    }
    frameFenceValues_[frameIndex_] = fenceValue;
    frameIndex_ = swapChain_->GetCurrentBackBufferIndex();

    diagnostics_.PollMessages(device_.Get());
    return captureOk;
}

} // namespace gfxbox
