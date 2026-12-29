#pragma once

#include "app/sample_registry.h"
#include "core/sample.h"

#include <d3d12.h>
#include <wrl/client.h>

#include <string>

namespace gfxbox {

class HelloTriangleSample final : public ISample {
public:
    bool OnInit(GfxContext& gfx) override;
    void OnShutdown(GfxContext& gfx) override;
    void OnUpdate(const FrameContext& frame) override;
    void OnRender(GfxContext& gfx, const FrameContext& frame) override;
    void OnGui(GfxContext& gfx) override;

private:
    bool BuildPipeline(GfxContext& gfx);

    Microsoft::WRL::ComPtr<ID3D12RootSignature> rootSignature_;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> pipelineState_;
    Microsoft::WRL::ComPtr<ID3D12Resource> vertexBuffer_;
    D3D12_VERTEX_BUFFER_VIEW vertexBufferView_{};

    bool autoRotate_ = true;
    float rotationSpeed_ = 0.8f;
    float angle_ = 0.0f;
    float scale_ = 0.75f;
    float tint_[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
    float backgroundColor_[4] = { 0.08f, 0.09f, 0.12f, 1.0f };
    std::string lastShaderError_;
};

SampleEntry MakeHelloTriangleSample();

} // namespace gfxbox
