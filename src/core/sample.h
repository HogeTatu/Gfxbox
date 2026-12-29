#pragma once

#include <d3d12.h>

#include <cstdint>
#include <string>
#include <vector>

namespace gfxbox {

class GfxContext;

struct SampleInfo {
    std::string id;
    std::string name;
    std::string description;
    std::vector<std::string> tags;
};

struct FrameContext {
    ID3D12GraphicsCommandList* cmdList = nullptr;
    ID3D12Resource* backBuffer = nullptr;
    D3D12_CPU_DESCRIPTOR_HANDLE backBufferRtv{};
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t frameIndex = 0;
    uint64_t sampleFrameCount = 0;
    float deltaSeconds = 0.0f;
    float elapsedSeconds = 0.0f;
};

// Minimal contract between the thin core and each independent graphics experiment.
// Backbuffer contract: OnRender receives `frame.backBuffer` in D3D12_RESOURCE_STATE_RENDER_TARGET
// and must leave it in D3D12_RESOURCE_STATE_RENDER_TARGET before returning.
class ISample {
public:
    virtual ~ISample() = default;

    virtual bool OnInit(GfxContext& gfx) = 0;
    virtual void OnShutdown(GfxContext& /*gfx*/) {}
    virtual void OnResize(GfxContext& /*gfx*/, uint32_t /*width*/, uint32_t /*height*/) {}
    virtual void OnUpdate(const FrameContext& /*frame*/) {}
    virtual void OnRender(GfxContext& gfx, const FrameContext& frame) = 0;
    virtual void OnGui(GfxContext& /*gfx*/) {}
};

} // namespace gfxbox
