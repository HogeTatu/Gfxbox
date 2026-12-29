#include "core/imgui_layer.h"

#include <imgui.h>
#include <imgui_impl_dx12.h>
#include <imgui_impl_win32.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>

namespace gfxbox {

ImGuiLayer::~ImGuiLayer() {
    Shutdown();
}

bool ImGuiLayer::Initialize(HWND hwnd, GfxContext& gfx, bool disableIniFile) {
    Shutdown();

    D3D12_DESCRIPTOR_HEAP_DESC heapDesc{};
    heapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    heapDesc.NumDescriptors = kDescriptorCapacity;
    heapDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;

    const HRESULT hr = gfx.Device()->CreateDescriptorHeap(&heapDesc, IID_PPV_ARGS(&srvHeap_));
    if (FAILED(hr) || !srvHeap_) {
        std::fprintf(stderr, "[ImGuiLayer] Failed to create SRV descriptor heap (hr=0x%08X).\n",
            static_cast<unsigned>(hr));
        return false;
    }

    descriptorIncrementSize_ = gfx.Device()->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    freeIndices_.clear();
    freeIndices_.reserve(kDescriptorCapacity);
    for (uint32_t i = kDescriptorCapacity; i > 0; --i) {
        freeIndices_.push_back(i - 1);
    }

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();

    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    if (disableIniFile) {
        io.IniFilename = nullptr;
    }

    ImGui::StyleColorsDark();

    const float rawDpiScale = ImGui_ImplWin32_GetDpiScaleForHwnd(hwnd);
    const float dpiScale = std::clamp(rawDpiScale, 1.0f, 3.0f);
    const float fontSizePx = std::round(16.0f * dpiScale);

    constexpr const char* kSegoeUiPath = "C:\\Windows\\Fonts\\segoeui.ttf";
    std::error_code ec;
    if (std::filesystem::exists(kSegoeUiPath, ec)) {
        io.Fonts->AddFontFromFileTTF(kSegoeUiPath, fontSizePx);
    } else {
        ImFontConfig fontCfg{};
        fontCfg.SizePixels = fontSizePx;
        io.Fonts->AddFontDefault(&fontCfg);
    }

    ImGuiStyle& style = ImGui::GetStyle();
    style.WindowPadding = ImVec2(16.0f, 14.0f);
    style.FramePadding = ImVec2(10.0f, 6.0f);
    style.ItemSpacing = ImVec2(10.0f, 8.0f);
    style.WindowRounding = 6.0f;
    style.ChildRounding = 6.0f;
    style.FrameRounding = 4.0f;
    style.GrabRounding = 4.0f;
    style.ScaleAllSizes(dpiScale);

    if (!ImGui_ImplWin32_Init(hwnd)) {
        std::fprintf(stderr, "[ImGuiLayer] ImGui_ImplWin32_Init failed.\n");
        Shutdown();
        return false;
    }

    ImGui_ImplDX12_InitInfo initInfo{};
    initInfo.Device = gfx.Device();
    initInfo.CommandQueue = gfx.CommandQueue();
    initInfo.NumFramesInFlight = static_cast<int>(GfxContext::kBackBufferCount);
    initInfo.RTVFormat = gfx.BackBufferFormat();
    initInfo.DSVFormat = DXGI_FORMAT_UNKNOWN;
    initInfo.UserData = this;
    initInfo.SrvDescriptorHeap = srvHeap_.Get();
    initInfo.SrvDescriptorAllocFn = &ImGuiLayer::AllocateDescriptor;
    initInfo.SrvDescriptorFreeFn = &ImGuiLayer::FreeDescriptor;

    if (!ImGui_ImplDX12_Init(&initInfo)) {
        std::fprintf(stderr, "[ImGuiLayer] ImGui_ImplDX12_Init failed.\n");
        ImGui_ImplWin32_Shutdown();
        Shutdown();
        return false;
    }

    initialized_ = true;
    return true;
}

void ImGuiLayer::Shutdown() {
    if (initialized_) {
        ImGui_ImplDX12_Shutdown();
        ImGui_ImplWin32_Shutdown();
        ImGui::DestroyContext();
        initialized_ = false;
    } else if (ImGui::GetCurrentContext() != nullptr) {
        ImGui::DestroyContext();
    }

    freeIndices_.clear();
    srvHeap_.Reset();
    descriptorIncrementSize_ = 0;
}

void ImGuiLayer::BeginFrame() {
    if (!initialized_) {
        return;
    }
    ImGui_ImplDX12_NewFrame();
    ImGui_ImplWin32_NewFrame();
    ImGui::NewFrame();
}

void ImGuiLayer::Render(ID3D12GraphicsCommandList* cmdList, D3D12_CPU_DESCRIPTOR_HANDLE backBufferRtv) {
    if (!initialized_) {
        return;
    }

    ImGui::Render();

    cmdList->OMSetRenderTargets(1, &backBufferRtv, FALSE, nullptr);
    ID3D12DescriptorHeap* heaps[] = { srvHeap_.Get() };
    cmdList->SetDescriptorHeaps(1, heaps);
    ImGui_ImplDX12_RenderDrawData(ImGui::GetDrawData(), cmdList);
}

void ImGuiLayer::AllocateDescriptor(
    ImGui_ImplDX12_InitInfo* info,
    D3D12_CPU_DESCRIPTOR_HANDLE* outCpuHandle,
    D3D12_GPU_DESCRIPTOR_HANDLE* outGpuHandle) {
    auto* self = static_cast<ImGuiLayer*>(info->UserData);
    if (!self || self->freeIndices_.empty()) {
        *outCpuHandle = {};
        *outGpuHandle = {};
        return;
    }

    const uint32_t idx = self->freeIndices_.back();
    self->freeIndices_.pop_back();

    outCpuHandle->ptr = self->srvHeap_->GetCPUDescriptorHandleForHeapStart().ptr +
                        static_cast<SIZE_T>(idx) * self->descriptorIncrementSize_;
    outGpuHandle->ptr = self->srvHeap_->GetGPUDescriptorHandleForHeapStart().ptr +
                        static_cast<UINT64>(idx) * self->descriptorIncrementSize_;
}

void ImGuiLayer::FreeDescriptor(
    ImGui_ImplDX12_InitInfo* info,
    D3D12_CPU_DESCRIPTOR_HANDLE cpuHandle,
    D3D12_GPU_DESCRIPTOR_HANDLE /*gpuHandle*/) {
    auto* self = static_cast<ImGuiLayer*>(info->UserData);
    if (!self || !self->srvHeap_ || self->descriptorIncrementSize_ == 0) {
        return;
    }

    const SIZE_T basePtr = self->srvHeap_->GetCPUDescriptorHandleForHeapStart().ptr;
    if (cpuHandle.ptr < basePtr) {
        return;
    }
    const uint32_t idx = static_cast<uint32_t>((cpuHandle.ptr - basePtr) / self->descriptorIncrementSize_);
    if (idx < kDescriptorCapacity) {
        self->freeIndices_.push_back(idx);
    }
}

} // namespace gfxbox
