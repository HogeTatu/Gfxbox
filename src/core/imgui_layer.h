#pragma once

#include "core/gfx_context.h"

#include <Windows.h>
#include <d3d12.h>
#include <wrl/client.h>

#include <cstdint>
#include <vector>

struct ImGui_ImplDX12_InitInfo;

namespace gfxbox {

class ImGuiLayer {
public:
    static constexpr uint32_t kDescriptorCapacity = 32;

    ImGuiLayer() = default;
    ~ImGuiLayer();

    ImGuiLayer(const ImGuiLayer&) = delete;
    ImGuiLayer& operator=(const ImGuiLayer&) = delete;

    bool Initialize(HWND hwnd, GfxContext& gfx, bool disableIniFile);
    void Shutdown();

    void BeginFrame();
    void Render(ID3D12GraphicsCommandList* cmdList, D3D12_CPU_DESCRIPTOR_HANDLE backBufferRtv);

private:
    static void AllocateDescriptor(
        ImGui_ImplDX12_InitInfo* info,
        D3D12_CPU_DESCRIPTOR_HANDLE* outCpuHandle,
        D3D12_GPU_DESCRIPTOR_HANDLE* outGpuHandle
    );
    static void FreeDescriptor(
        ImGui_ImplDX12_InitInfo* info,
        D3D12_CPU_DESCRIPTOR_HANDLE cpuHandle,
        D3D12_GPU_DESCRIPTOR_HANDLE gpuHandle
    );

    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> srvHeap_;
    UINT descriptorIncrementSize_ = 0;
    std::vector<uint32_t> freeIndices_;
    bool initialized_ = false;
};

} // namespace gfxbox
