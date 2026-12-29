#include "samples/hello_triangle/hello_triangle_sample.h"

#include "core/gfx_context.h"
#include "core/shader_compiler.h"

#include <imgui.h>

#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace gfxbox {

using Microsoft::WRL::ComPtr;

namespace {

struct Vertex {
    float x, y;
    float r, g, b;
};

struct TriangleConstants {
    float angle;
    float scale;
    float aspect;
    float pad0;
    float tint[4];
};

static_assert(sizeof(TriangleConstants) == 32);

} // namespace

bool HelloTriangleSample::OnInit(GfxContext& gfx) {
    if (!BuildPipeline(gfx)) {
        return false;
    }

    constexpr std::array<Vertex, 3> kVertices = {{
        {  0.0000f,  0.65f, 1.0f, 0.15f, 0.15f },
        {  0.5629f, -0.325f, 0.15f, 1.0f, 0.25f },
        { -0.5629f, -0.325f, 0.20f, 0.45f, 1.0f },
    }};

    const UINT64 vbSize = sizeof(kVertices);

    D3D12_HEAP_PROPERTIES defaultHeap{};
    defaultHeap.Type = D3D12_HEAP_TYPE_DEFAULT;

    D3D12_RESOURCE_DESC vbDesc{};
    vbDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    vbDesc.Width = vbSize;
    vbDesc.Height = 1;
    vbDesc.DepthOrArraySize = 1;
    vbDesc.MipLevels = 1;
    vbDesc.SampleDesc.Count = 1;
    vbDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

    HRESULT hr = gfx.Device()->CreateCommittedResource(
        &defaultHeap,
        D3D12_HEAP_FLAG_NONE,
        &vbDesc,
        D3D12_RESOURCE_STATE_COMMON,
        nullptr,
        IID_PPV_ARGS(&vertexBuffer_)
    );
    if (FAILED(hr)) {
        std::fprintf(stderr, "[HelloTriangle] CreateCommittedResource(VB) failed (hr=0x%08X).\n",
            static_cast<unsigned>(hr));
        return false;
    }

    D3D12_HEAP_PROPERTIES uploadHeap{};
    uploadHeap.Type = D3D12_HEAP_TYPE_UPLOAD;

    ComPtr<ID3D12Resource> uploadBuffer;
    hr = gfx.Device()->CreateCommittedResource(
        &uploadHeap,
        D3D12_HEAP_FLAG_NONE,
        &vbDesc,
        D3D12_RESOURCE_STATE_GENERIC_READ,
        nullptr,
        IID_PPV_ARGS(&uploadBuffer)
    );
    if (FAILED(hr)) {
        std::fprintf(stderr, "[HelloTriangle] CreateCommittedResource(Upload) failed (hr=0x%08X).\n",
            static_cast<unsigned>(hr));
        return false;
    }

    void* mapped = nullptr;
    const D3D12_RANGE emptyRead{ 0, 0 };
    hr = uploadBuffer->Map(0, &emptyRead, &mapped);
    if (FAILED(hr) || !mapped) {
        return false;
    }
    std::memcpy(mapped, kVertices.data(), vbSize);
    uploadBuffer->Unmap(0, nullptr);

    const bool uploaded = gfx.ExecuteImmediate([&](ID3D12GraphicsCommandList* cmd) {
        D3D12_RESOURCE_BARRIER toCopy{};
        toCopy.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        toCopy.Transition.pResource = vertexBuffer_.Get();
        toCopy.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        toCopy.Transition.StateBefore = D3D12_RESOURCE_STATE_COMMON;
        toCopy.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_DEST;
        cmd->ResourceBarrier(1, &toCopy);

        cmd->CopyBufferRegion(vertexBuffer_.Get(), 0, uploadBuffer.Get(), 0, vbSize);

        D3D12_RESOURCE_BARRIER toVb{};
        toVb.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        toVb.Transition.pResource = vertexBuffer_.Get();
        toVb.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        toVb.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
        toVb.Transition.StateAfter = D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER;
        cmd->ResourceBarrier(1, &toVb);
        return true;
    });

    if (!uploaded) {
        return false;
    }

    vertexBufferView_.BufferLocation = vertexBuffer_->GetGPUVirtualAddress();
    vertexBufferView_.StrideInBytes = sizeof(Vertex);
    vertexBufferView_.SizeInBytes = static_cast<UINT>(vbSize);
    return true;
}

bool HelloTriangleSample::BuildPipeline(GfxContext& gfx) {
    ShaderCompiler compiler;

    ShaderCompileDesc vsDesc{};
    vsDesc.sourcePath = "hello_triangle/hello_triangle.hlsl";
    vsDesc.entryPoint = "VSMain";
    vsDesc.targetProfile = "vs_6_0";
    const ShaderCompileResult vsRes = compiler.CompileFromFile(vsDesc);
    if (!vsRes.success) {
        lastShaderError_ = vsRes.errorMessage;
        return false;
    }

    ShaderCompileDesc psDesc{};
    psDesc.sourcePath = "hello_triangle/hello_triangle.hlsl";
    psDesc.entryPoint = "PSMain";
    psDesc.targetProfile = "ps_6_0";
    const ShaderCompileResult psRes = compiler.CompileFromFile(psDesc);
    if (!psRes.success) {
        lastShaderError_ = psRes.errorMessage;
        return false;
    }

    D3D12_ROOT_PARAMETER rootParam{};
    rootParam.ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    rootParam.Constants.ShaderRegister = 0;
    rootParam.Constants.RegisterSpace = 0;
    rootParam.Constants.Num32BitValues = sizeof(TriangleConstants) / 4;
    rootParam.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

    D3D12_ROOT_SIGNATURE_DESC rsDesc{};
    rsDesc.NumParameters = 1;
    rsDesc.pParameters = &rootParam;
    rsDesc.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;

    ComPtr<ID3DBlob> sigBlob;
    ComPtr<ID3DBlob> errBlob;
    HRESULT hr = D3D12SerializeRootSignature(&rsDesc, D3D_ROOT_SIGNATURE_VERSION_1, &sigBlob, &errBlob);
    if (FAILED(hr)) {
        lastShaderError_ = errBlob
            ? std::string(static_cast<const char*>(errBlob->GetBufferPointer()), errBlob->GetBufferSize())
            : "D3D12SerializeRootSignature failed.";
        std::fprintf(stderr, "[HelloTriangle] %s\n", lastShaderError_.c_str());
        return false;
    }

    ComPtr<ID3D12RootSignature> newRootSig;
    hr = gfx.Device()->CreateRootSignature(
        0,
        sigBlob->GetBufferPointer(),
        sigBlob->GetBufferSize(),
        IID_PPV_ARGS(&newRootSig)
    );
    if (FAILED(hr)) {
        lastShaderError_ = "CreateRootSignature failed.";
        return false;
    }

    const D3D12_INPUT_ELEMENT_DESC inputLayout[] = {
        { "POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
        { "COLOR", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 8, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
    };

    D3D12_RASTERIZER_DESC raster{};
    raster.FillMode = D3D12_FILL_MODE_SOLID;
    raster.CullMode = D3D12_CULL_MODE_NONE;
    raster.FrontCounterClockwise = FALSE;
    raster.DepthClipEnable = TRUE;

    D3D12_BLEND_DESC blend{};
    blend.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;

    D3D12_GRAPHICS_PIPELINE_STATE_DESC psoDesc{};
    psoDesc.pRootSignature = newRootSig.Get();
    psoDesc.VS = { vsRes.bytecode->GetBufferPointer(), vsRes.bytecode->GetBufferSize() };
    psoDesc.PS = { psRes.bytecode->GetBufferPointer(), psRes.bytecode->GetBufferSize() };
    psoDesc.BlendState = blend;
    psoDesc.SampleMask = UINT_MAX;
    psoDesc.RasterizerState = raster;
    psoDesc.InputLayout = { inputLayout, _countof(inputLayout) };
    psoDesc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    psoDesc.NumRenderTargets = 1;
    psoDesc.RTVFormats[0] = gfx.BackBufferFormat();
    psoDesc.SampleDesc.Count = 1;

    ComPtr<ID3D12PipelineState> newPso;
    hr = gfx.Device()->CreateGraphicsPipelineState(&psoDesc, IID_PPV_ARGS(&newPso));
    if (FAILED(hr)) {
        lastShaderError_ = "CreateGraphicsPipelineState failed.";
        return false;
    }

    rootSignature_ = std::move(newRootSig);
    pipelineState_ = std::move(newPso);
    lastShaderError_.clear();
    return true;
}

void HelloTriangleSample::OnShutdown(GfxContext& /*gfx*/) {
    vertexBuffer_.Reset();
    pipelineState_.Reset();
    rootSignature_.Reset();
}

void HelloTriangleSample::OnUpdate(const FrameContext& frame) {
    if (autoRotate_) {
        angle_ += rotationSpeed_ * frame.deltaSeconds;
        constexpr float kTwoPi = 6.28318530718f;
        angle_ = std::fmod(angle_, kTwoPi);
    }
}

void HelloTriangleSample::OnRender(GfxContext& /*gfx*/, const FrameContext& frame) {
    frame.cmdList->ClearRenderTargetView(frame.backBufferRtv, backgroundColor_, 0, nullptr);

    D3D12_VIEWPORT viewport{};
    viewport.TopLeftX = 0.0f;
    viewport.TopLeftY = 0.0f;
    viewport.Width = static_cast<float>(frame.width);
    viewport.Height = static_cast<float>(frame.height);
    viewport.MinDepth = 0.0f;
    viewport.MaxDepth = 1.0f;

    D3D12_RECT scissor{ 0, 0, static_cast<LONG>(frame.width), static_cast<LONG>(frame.height) };

    frame.cmdList->RSSetViewports(1, &viewport);
    frame.cmdList->RSSetScissorRects(1, &scissor);
    frame.cmdList->OMSetRenderTargets(1, &frame.backBufferRtv, FALSE, nullptr);

    frame.cmdList->SetGraphicsRootSignature(rootSignature_.Get());
    frame.cmdList->SetPipelineState(pipelineState_.Get());

    TriangleConstants constants{};
    constants.angle = angle_;
    constants.scale = scale_;
    constants.aspect = (frame.height > 0)
        ? static_cast<float>(frame.width) / static_cast<float>(frame.height)
        : 1.0f;
    constants.tint[0] = tint_[0];
    constants.tint[1] = tint_[1];
    constants.tint[2] = tint_[2];
    constants.tint[3] = tint_[3];

    frame.cmdList->SetGraphicsRoot32BitConstants(0, sizeof(TriangleConstants) / 4, &constants, 0);
    frame.cmdList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    frame.cmdList->IASetVertexBuffers(0, 1, &vertexBufferView_);
    frame.cmdList->DrawInstanced(3, 1, 0, 0);
}

void HelloTriangleSample::OnGui(GfxContext& gfx) {
    const float em = ImGui::GetFontSize();
    ImGui::SetNextWindowPos(ImVec2(em * 0.75f, em * 4.6f), ImGuiCond_FirstUseEver);
    if (ImGui::Begin("Hello Triangle Controls", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::Checkbox("Auto Rotate", &autoRotate_);
        ImGui::SliderFloat("Rotation Speed", &rotationSpeed_, -4.0f, 4.0f, "%.2f rad/s");
        ImGui::SliderFloat("Angle", &angle_, -3.14159f, 3.14159f, "%.3f rad");
        ImGui::SliderFloat("Scale", &scale_, 0.1f, 1.5f, "%.2f");
        ImGui::ColorEdit4("Tint", tint_);
        ImGui::ColorEdit4("Background", backgroundColor_);

        ImGui::Separator();
        if (ImGui::Button("Reload Shader")) {
            gfx.WaitForGpuIdle();
            BuildPipeline(gfx);
        }
        if (!lastShaderError_.empty()) {
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.45f, 0.45f, 1.0f));
            ImGui::TextWrapped("%s", lastShaderError_.c_str());
            ImGui::PopStyleColor();
        }
    }
    ImGui::End();
}

SampleEntry MakeHelloTriangleSample() {
    SampleEntry entry{};
    entry.info.id = "hello_triangle";
    entry.info.name = "Hello Triangle";
    entry.info.description = "DXC-compiled HLSL vertex/pixel shaders rendering an RGB triangle with interactive controls.";
    entry.info.tags = { "Phase1", "Raster", "HLSL" };
    entry.factory = []() { return std::make_unique<HelloTriangleSample>(); };
    return entry;
}

} // namespace gfxbox
