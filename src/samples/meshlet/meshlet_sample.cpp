#include "samples/meshlet/meshlet_sample.h"

#include "core/gfx_context.h"
#include "core/shader_compiler.h"

#include <imgui.h>

#include <algorithm>
#include <cfloat>
#include <cstring>
#include <cstdio>
#include <vector>

namespace gfxbox {

using namespace DirectX;
using Microsoft::WRL::ComPtr;

namespace {

#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4324) // Intentional 8-byte alignment padding required by D3D12 PSO stream subobjects
#endif
template <D3D12_PIPELINE_STATE_SUBOBJECT_TYPE SubobjectType, typename T>
struct alignas(void*) PsoSubobject {
    D3D12_PIPELINE_STATE_SUBOBJECT_TYPE type = SubobjectType;
    T value{};
};
#if defined(_MSC_VER)
#pragma warning(pop)
#endif

struct MeshPipelineStateStream {
    PsoSubobject<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_ROOT_SIGNATURE, ID3D12RootSignature*> rootSignature;
    PsoSubobject<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_AS, D3D12_SHADER_BYTECODE> amplificationShader;
    PsoSubobject<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_MS, D3D12_SHADER_BYTECODE> meshShader;
    PsoSubobject<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_PS, D3D12_SHADER_BYTECODE> pixelShader;
    PsoSubobject<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_RASTERIZER, D3D12_RASTERIZER_DESC> rasterizer;
    PsoSubobject<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_BLEND, D3D12_BLEND_DESC> blend;
    PsoSubobject<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_DEPTH_STENCIL, D3D12_DEPTH_STENCIL_DESC> depthStencil;
    PsoSubobject<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_RENDER_TARGET_FORMATS, D3D12_RT_FORMAT_ARRAY> rtvFormats;
    PsoSubobject<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_DEPTH_STENCIL_FORMAT, DXGI_FORMAT> dsvFormat;
    PsoSubobject<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_SAMPLE_DESC, DXGI_SAMPLE_DESC> sampleDesc;
};

struct SceneConstantsGpu {
    XMFLOAT4X4 viewProj;
    XMFLOAT4 cameraPos;
    XMFLOAT4 cullCameraPos;
    XMFLOAT4 cullFrustumPlanes[6];
    uint32_t meshletCount;
    uint32_t instanceCount;
    uint32_t vizMode;
    uint32_t enableFrustumCull;
    uint32_t enableBackfaceCull;
    uint32_t wireframeUseMeshletColor;
    uint32_t pad0[2];
};
static_assert(sizeof(SceneConstantsGpu) == 224);
constexpr UINT64 kSceneCbAlignedSize = (sizeof(SceneConstantsGpu) + 255ull) & ~255ull;
constexpr UINT64 kStatsByteSize = 32ull;

struct TraditionalSceneConstantsGpu {
    XMFLOAT4X4 viewProj;
    XMFLOAT4 cameraPos;
    uint32_t wireframeMode;
    uint32_t pad[3];
};
static_assert(sizeof(TraditionalSceneConstantsGpu) == 96);
constexpr UINT64 kTraditionalCbAlignedSize = (sizeof(TraditionalSceneConstantsGpu) + 255ull) & ~255ull;

struct FrustumLineConstants {
    XMFLOAT4X4 viewProj;
    XMFLOAT4 lineColor;
};
static_assert(sizeof(FrustumLineConstants) == 80);

constexpr uint32_t kFrustumLineVertexCount = 24;

bool CreateDefaultStructuredBuffer(
    GfxContext& gfx,
    const void* initialData,
    UINT64 byteSize,
    D3D12_RESOURCE_STATES finalState,
    ComPtr<ID3D12Resource>& outResource) {
    outResource.Reset();
    if (byteSize == 0 || !initialData) {
        return false;
    }

    D3D12_HEAP_PROPERTIES defaultHeap{};
    defaultHeap.Type = D3D12_HEAP_TYPE_DEFAULT;

    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    desc.Width = byteSize;
    desc.Height = 1;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.SampleDesc.Count = 1;
    desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

    HRESULT hr = gfx.Device()->CreateCommittedResource(
        &defaultHeap,
        D3D12_HEAP_FLAG_NONE,
        &desc,
        D3D12_RESOURCE_STATE_COMMON,
        nullptr,
        IID_PPV_ARGS(&outResource)
    );
    if (FAILED(hr) || !outResource) {
        return false;
    }

    D3D12_HEAP_PROPERTIES uploadHeap{};
    uploadHeap.Type = D3D12_HEAP_TYPE_UPLOAD;

    ComPtr<ID3D12Resource> uploadBuffer;
    hr = gfx.Device()->CreateCommittedResource(
        &uploadHeap,
        D3D12_HEAP_FLAG_NONE,
        &desc,
        D3D12_RESOURCE_STATE_GENERIC_READ,
        nullptr,
        IID_PPV_ARGS(&uploadBuffer)
    );
    if (FAILED(hr) || !uploadBuffer) {
        outResource.Reset();
        return false;
    }

    void* mapped = nullptr;
    const D3D12_RANGE emptyRead{ 0, 0 };
    hr = uploadBuffer->Map(0, &emptyRead, &mapped);
    if (FAILED(hr) || !mapped) {
        outResource.Reset();
        return false;
    }
    std::memcpy(mapped, initialData, static_cast<size_t>(byteSize));
    uploadBuffer->Unmap(0, nullptr);

    const bool ok = gfx.ExecuteImmediate([&](ID3D12GraphicsCommandList* cmd) {
        D3D12_RESOURCE_BARRIER toCopy{};
        toCopy.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        toCopy.Transition.pResource = outResource.Get();
        toCopy.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        toCopy.Transition.StateBefore = D3D12_RESOURCE_STATE_COMMON;
        toCopy.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_DEST;
        cmd->ResourceBarrier(1, &toCopy);

        cmd->CopyBufferRegion(outResource.Get(), 0, uploadBuffer.Get(), 0, byteSize);

        D3D12_RESOURCE_BARRIER toFinal{};
        toFinal.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        toFinal.Transition.pResource = outResource.Get();
        toFinal.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        toFinal.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
        toFinal.Transition.StateAfter = finalState;
        cmd->ResourceBarrier(1, &toFinal);
        return true;
    });

    if (!ok) {
        outResource.Reset();
        return false;
    }
    return true;
}

} // namespace

bool MeshletSample::OnInit(GfxContext& gfx) {
    RefreshExternalModelList();

    if (!CheckMeshShaderSupport(gfx)) {
        renderPath_ = RenderPath::Traditional;
    } else {
        if (!BuildMeshletPipelines(gfx)) {
            return false;
        }
    }

    if (!BuildTraditionalPipelines(gfx)) {
        return false;
    }
    if (!BuildFrustumLinePipeline(gfx)) {
        return false;
    }
    if (!CreateDepthResources(gfx, gfx.Width(), gfx.Height())) {
        return false;
    }
    if (!CreateFrameAndStatsResources(gfx)) {
        return false;
    }

    gpuProfiler_.Initialize(gfx.Device(), gfx.CommandQueue(), GfxContext::kBackBufferCount, 1);

    if (!LoadProceduralIcosphere(gfx, static_cast<uint32_t>(icosphereSubdiv_), true)) {
        return false;
    }

    SnapCullingCamera();
    return true;
}

void MeshletSample::OnShutdown(GfxContext& /*gfx*/) {
    gpuProfiler_.Shutdown();

    for (auto& cb : sceneConstantBuffers_) cb.Reset();
    for (auto& cb : traditionalConstantBuffers_) cb.Reset();
    for (auto& rb : statsReadbackBuffers_) rb.Reset();
    for (auto& vb : lineVertexBuffers_) vb.Reset();

    statsZeroUploadBuffer_.Reset();
    statsBuffer_.Reset();
    instanceBuffer_.Reset();
    boundsBuffer_.Reset();
    packedTriangleBuffer_.Reset();
    meshletVertexBuffer_.Reset();
    meshletBuffer_.Reset();
    indexBuffer_.Reset();
    vertexBuffer_.Reset();

    depthBuffer_.Reset();
    dsvHeap_.Reset();

    linePso_.Reset();
    lineRootSig_.Reset();
    traditionalWireframePso_.Reset();
    traditionalSolidPso_.Reset();
    traditionalRootSig_.Reset();
    meshWireframePso_.Reset();
    meshSolidPso_.Reset();
    meshRootSig_.Reset();

    meshletCache_.clear();
}

bool MeshletSample::CheckMeshShaderSupport(GfxContext& gfx) {
    D3D12_FEATURE_DATA_D3D12_OPTIONS7 options7{};
    const HRESULT optHr = gfx.Device()->CheckFeatureSupport(
        D3D12_FEATURE_D3D12_OPTIONS7,
        &options7,
        sizeof(options7)
    );
    if (FAILED(optHr)) {
        meshShaderSupported_ = false;
        meshShaderTier_ = D3D12_MESH_SHADER_TIER_NOT_SUPPORTED;
        supportMessage_ = "Adapter does not support D3D12_FEATURE_D3D12_OPTIONS7 query.";
        std::fprintf(stderr, "[MeshletSample] %s\n", supportMessage_.c_str());
        return false;
    }

    meshShaderTier_ = options7.MeshShaderTier;
    if (meshShaderTier_ < D3D12_MESH_SHADER_TIER_1) {
        meshShaderSupported_ = false;
        supportMessage_ = "Adapter '" + gfx.AdapterName() + "' reports MeshShaderTier = NOT_SUPPORTED.";
        std::fprintf(stderr, "[MeshletSample] %s\n", supportMessage_.c_str());
        return false;
    }

    ComPtr<ID3D12Device2> dev2;
    if (FAILED(gfx.Device()->QueryInterface(IID_PPV_ARGS(&dev2))) || !dev2) {
        meshShaderSupported_ = false;
        supportMessage_ = "ID3D12Device2 is unavailable on this device.";
        return false;
    }

    meshShaderSupported_ = true;
    supportMessage_.clear();
    return true;
}

bool MeshletSample::BuildMeshletPipelines(GfxContext& gfx) {
    ShaderCompiler compiler;

    ShaderCompileDesc asDesc{};
    asDesc.sourcePath = "meshlet/meshlet.hlsl";
    asDesc.entryPoint = "ASMain";
    asDesc.targetProfile = "as_6_5";
    const ShaderCompileResult asRes = compiler.CompileFromFile(asDesc);
    if (!asRes.success) {
        shaderError_ = asRes.errorMessage;
        return false;
    }

    ShaderCompileDesc msDesc{};
    msDesc.sourcePath = "meshlet/meshlet.hlsl";
    msDesc.entryPoint = "MSMain";
    msDesc.targetProfile = "ms_6_5";
    const ShaderCompileResult msRes = compiler.CompileFromFile(msDesc);
    if (!msRes.success) {
        shaderError_ = msRes.errorMessage;
        return false;
    }

    ShaderCompileDesc psDesc{};
    psDesc.sourcePath = "meshlet/meshlet.hlsl";
    psDesc.entryPoint = "PSMain";
    psDesc.targetProfile = "ps_6_5";
    const ShaderCompileResult psRes = compiler.CompileFromFile(psDesc);
    if (!psRes.success) {
        shaderError_ = psRes.errorMessage;
        return false;
    }

    // Root Signature: b0 (CBV), t0..t5 (SRVs), u0 (UAV)
    D3D12_ROOT_PARAMETER params[8]{};
    params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
    params[0].Descriptor.ShaderRegister = 0;
    params[0].Descriptor.RegisterSpace = 0;
    params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

    for (UINT i = 0; i < 6; ++i) {
        params[1 + i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
        params[1 + i].Descriptor.ShaderRegister = i;
        params[1 + i].Descriptor.RegisterSpace = 0;
        params[1 + i].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
    }

    params[7].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
    params[7].Descriptor.ShaderRegister = 0;
    params[7].Descriptor.RegisterSpace = 0;
    params[7].ShaderVisibility = D3D12_SHADER_VISIBILITY_AMPLIFICATION;

    D3D12_ROOT_SIGNATURE_DESC rsDesc{};
    rsDesc.NumParameters = _countof(params);
    rsDesc.pParameters = params;
    rsDesc.Flags = D3D12_ROOT_SIGNATURE_FLAG_NONE;

    ComPtr<ID3DBlob> sigBlob;
    ComPtr<ID3DBlob> errBlob;
    HRESULT hr = D3D12SerializeRootSignature(&rsDesc, D3D_ROOT_SIGNATURE_VERSION_1, &sigBlob, &errBlob);
    if (FAILED(hr) || !sigBlob) {
        shaderError_ = errBlob
            ? std::string(static_cast<const char*>(errBlob->GetBufferPointer()), errBlob->GetBufferSize())
            : "D3D12SerializeRootSignature failed for meshlet pipeline.";
        return false;
    }

    ComPtr<ID3D12RootSignature> newRootSig;
    hr = gfx.Device()->CreateRootSignature(
        0,
        sigBlob->GetBufferPointer(),
        sigBlob->GetBufferSize(),
        IID_PPV_ARGS(&newRootSig)
    );
    if (FAILED(hr) || !newRootSig) {
        shaderError_ = "CreateRootSignature failed for meshlet pipeline.";
        return false;
    }

    ComPtr<ID3D12Device2> device2;
    if (FAILED(gfx.Device()->QueryInterface(IID_PPV_ARGS(&device2))) || !device2) {
        shaderError_ = "QueryInterface(ID3D12Device2) failed.";
        return false;
    }

    auto makeStream = [&](D3D12_FILL_MODE fillMode, D3D12_CULL_MODE cullMode) {
        MeshPipelineStateStream stream{};
        stream.rootSignature.value = newRootSig.Get();
        stream.amplificationShader.value = { asRes.bytecode->GetBufferPointer(), asRes.bytecode->GetBufferSize() };
        stream.meshShader.value = { msRes.bytecode->GetBufferPointer(), msRes.bytecode->GetBufferSize() };
        stream.pixelShader.value = { psRes.bytecode->GetBufferPointer(), psRes.bytecode->GetBufferSize() };

        D3D12_RASTERIZER_DESC rast{};
        rast.FillMode = fillMode;
        rast.CullMode = cullMode;
        rast.FrontCounterClockwise = TRUE;
        rast.DepthClipEnable = TRUE;
        stream.rasterizer.value = rast;

        D3D12_BLEND_DESC blend{};
        blend.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        stream.blend.value = blend;

        D3D12_DEPTH_STENCIL_DESC ds{};
        ds.DepthEnable = TRUE;
        ds.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
        ds.DepthFunc = D3D12_COMPARISON_FUNC_LESS;
        stream.depthStencil.value = ds;

        D3D12_RT_FORMAT_ARRAY rtvs{};
        rtvs.NumRenderTargets = 1;
        rtvs.RTFormats[0] = gfx.BackBufferFormat();
        stream.rtvFormats.value = rtvs;

        stream.dsvFormat.value = DXGI_FORMAT_D32_FLOAT;
        stream.sampleDesc.value = { 1, 0 };
        return stream;
    };

    MeshPipelineStateStream solidStream = makeStream(D3D12_FILL_MODE_SOLID, D3D12_CULL_MODE_BACK);
    D3D12_PIPELINE_STATE_STREAM_DESC solidDesc{ sizeof(solidStream), &solidStream };
    ComPtr<ID3D12PipelineState> newSolidPso;
    hr = device2->CreatePipelineState(&solidDesc, IID_PPV_ARGS(&newSolidPso));
    if (FAILED(hr) || !newSolidPso) {
        shaderError_ = "CreatePipelineState (Solid Mesh Shader) failed.";
        return false;
    }

    MeshPipelineStateStream wireStream = makeStream(D3D12_FILL_MODE_WIREFRAME, D3D12_CULL_MODE_NONE);
    D3D12_PIPELINE_STATE_STREAM_DESC wireDesc{ sizeof(wireStream), &wireStream };
    ComPtr<ID3D12PipelineState> newWirePso;
    hr = device2->CreatePipelineState(&wireDesc, IID_PPV_ARGS(&newWirePso));
    if (FAILED(hr) || !newWirePso) {
        shaderError_ = "CreatePipelineState (Wireframe Mesh Shader) failed.";
        return false;
    }

    meshRootSig_ = std::move(newRootSig);
    meshSolidPso_ = std::move(newSolidPso);
    meshWireframePso_ = std::move(newWirePso);
    shaderError_.clear();
    return true;
}

bool MeshletSample::BuildTraditionalPipelines(GfxContext& gfx) {
    ShaderCompiler compiler;

    ShaderCompileDesc vsDesc{};
    vsDesc.sourcePath = "utils/traditional_mesh.hlsl";
    vsDesc.entryPoint = "VSMain";
    vsDesc.targetProfile = "vs_6_0";
    const ShaderCompileResult vsRes = compiler.CompileFromFile(vsDesc);
    if (!vsRes.success) {
        shaderError_ = vsRes.errorMessage;
        return false;
    }

    ShaderCompileDesc psDesc{};
    psDesc.sourcePath = "utils/traditional_mesh.hlsl";
    psDesc.entryPoint = "PSMain";
    psDesc.targetProfile = "ps_6_0";
    const ShaderCompileResult psRes = compiler.CompileFromFile(psDesc);
    if (!psRes.success) {
        shaderError_ = psRes.errorMessage;
        return false;
    }

    D3D12_ROOT_PARAMETER rootParams[2]{};
    rootParams[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
    rootParams[0].Descriptor.ShaderRegister = 0;
    rootParams[0].Descriptor.RegisterSpace = 0;
    rootParams[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

    rootParams[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
    rootParams[1].Descriptor.ShaderRegister = 0;
    rootParams[1].Descriptor.RegisterSpace = 0;
    rootParams[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_VERTEX;

    D3D12_ROOT_SIGNATURE_DESC rsDesc{};
    rsDesc.NumParameters = _countof(rootParams);
    rsDesc.pParameters = rootParams;
    rsDesc.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;

    ComPtr<ID3DBlob> sigBlob;
    ComPtr<ID3DBlob> errBlob;
    if (FAILED(D3D12SerializeRootSignature(&rsDesc, D3D_ROOT_SIGNATURE_VERSION_1, &sigBlob, &errBlob)) || !sigBlob) {
        shaderError_ = "D3D12SerializeRootSignature failed (Traditional).";
        return false;
    }

    ComPtr<ID3D12RootSignature> newRootSig;
    if (FAILED(gfx.Device()->CreateRootSignature(0, sigBlob->GetBufferPointer(), sigBlob->GetBufferSize(),
            IID_PPV_ARGS(&newRootSig)))) {
        shaderError_ = "CreateRootSignature failed (Traditional).";
        return false;
    }

    const D3D12_INPUT_ELEMENT_DESC inputLayout[] = {
        { "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
        { "NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
    };

    auto makePso = [&](D3D12_FILL_MODE fillMode, D3D12_CULL_MODE cullMode) {
        D3D12_RASTERIZER_DESC rast{};
        rast.FillMode = fillMode;
        rast.CullMode = cullMode;
        rast.FrontCounterClockwise = TRUE;
        rast.DepthClipEnable = TRUE;

        D3D12_BLEND_DESC blend{};
        blend.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;

        D3D12_DEPTH_STENCIL_DESC ds{};
        ds.DepthEnable = TRUE;
        ds.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
        ds.DepthFunc = D3D12_COMPARISON_FUNC_LESS;

        D3D12_GRAPHICS_PIPELINE_STATE_DESC psoDesc{};
        psoDesc.pRootSignature = newRootSig.Get();
        psoDesc.VS = { vsRes.bytecode->GetBufferPointer(), vsRes.bytecode->GetBufferSize() };
        psoDesc.PS = { psRes.bytecode->GetBufferPointer(), psRes.bytecode->GetBufferSize() };
        psoDesc.BlendState = blend;
        psoDesc.SampleMask = UINT_MAX;
        psoDesc.RasterizerState = rast;
        psoDesc.DepthStencilState = ds;
        psoDesc.InputLayout = { inputLayout, _countof(inputLayout) };
        psoDesc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        psoDesc.NumRenderTargets = 1;
        psoDesc.RTVFormats[0] = gfx.BackBufferFormat();
        psoDesc.DSVFormat = DXGI_FORMAT_D32_FLOAT;
        psoDesc.SampleDesc.Count = 1;

        ComPtr<ID3D12PipelineState> pso;
        gfx.Device()->CreateGraphicsPipelineState(&psoDesc, IID_PPV_ARGS(&pso));
        return pso;
    };

    ComPtr<ID3D12PipelineState> newSolidPso = makePso(D3D12_FILL_MODE_SOLID, D3D12_CULL_MODE_BACK);
    ComPtr<ID3D12PipelineState> newWirePso = makePso(D3D12_FILL_MODE_WIREFRAME, D3D12_CULL_MODE_NONE);
    if (!newSolidPso || !newWirePso) {
        shaderError_ = "CreateGraphicsPipelineState failed (Traditional).";
        return false;
    }

    traditionalRootSig_ = std::move(newRootSig);
    traditionalSolidPso_ = std::move(newSolidPso);
    traditionalWireframePso_ = std::move(newWirePso);
    return true;
}

bool MeshletSample::BuildFrustumLinePipeline(GfxContext& gfx) {
    ShaderCompiler compiler;

    ShaderCompileDesc vsDesc{};
    vsDesc.sourcePath = "meshlet/frustum_lines.hlsl";
    vsDesc.entryPoint = "VSMain";
    vsDesc.targetProfile = "vs_6_0";
    const ShaderCompileResult vsRes = compiler.CompileFromFile(vsDesc);
    if (!vsRes.success) {
        return false;
    }

    ShaderCompileDesc psDesc{};
    psDesc.sourcePath = "meshlet/frustum_lines.hlsl";
    psDesc.entryPoint = "PSMain";
    psDesc.targetProfile = "ps_6_0";
    const ShaderCompileResult psRes = compiler.CompileFromFile(psDesc);
    if (!psRes.success) {
        return false;
    }

    D3D12_ROOT_PARAMETER rootParam{};
    rootParam.ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    rootParam.Constants.ShaderRegister = 0;
    rootParam.Constants.RegisterSpace = 0;
    rootParam.Constants.Num32BitValues = sizeof(FrustumLineConstants) / 4;
    rootParam.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

    D3D12_ROOT_SIGNATURE_DESC rsDesc{};
    rsDesc.NumParameters = 1;
    rsDesc.pParameters = &rootParam;
    rsDesc.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;

    ComPtr<ID3DBlob> sigBlob;
    ComPtr<ID3DBlob> errBlob;
    if (FAILED(D3D12SerializeRootSignature(&rsDesc, D3D_ROOT_SIGNATURE_VERSION_1, &sigBlob, &errBlob))) {
        return false;
    }
    if (FAILED(gfx.Device()->CreateRootSignature(0, sigBlob->GetBufferPointer(), sigBlob->GetBufferSize(),
            IID_PPV_ARGS(&lineRootSig_)))) {
        return false;
    }

    const D3D12_INPUT_ELEMENT_DESC inputLayout[] = {
        { "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
    };

    D3D12_RASTERIZER_DESC rast{};
    rast.FillMode = D3D12_FILL_MODE_SOLID;
    rast.CullMode = D3D12_CULL_MODE_NONE;
    rast.DepthClipEnable = TRUE;

    D3D12_BLEND_DESC blend{};
    blend.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;

    D3D12_DEPTH_STENCIL_DESC ds{};
    ds.DepthEnable = TRUE;
    ds.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
    ds.DepthFunc = D3D12_COMPARISON_FUNC_LESS_EQUAL;

    D3D12_GRAPHICS_PIPELINE_STATE_DESC psoDesc{};
    psoDesc.pRootSignature = lineRootSig_.Get();
    psoDesc.VS = { vsRes.bytecode->GetBufferPointer(), vsRes.bytecode->GetBufferSize() };
    psoDesc.PS = { psRes.bytecode->GetBufferPointer(), psRes.bytecode->GetBufferSize() };
    psoDesc.BlendState = blend;
    psoDesc.SampleMask = UINT_MAX;
    psoDesc.RasterizerState = rast;
    psoDesc.DepthStencilState = ds;
    psoDesc.InputLayout = { inputLayout, _countof(inputLayout) };
    psoDesc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_LINE;
    psoDesc.NumRenderTargets = 1;
    psoDesc.RTVFormats[0] = gfx.BackBufferFormat();
    psoDesc.DSVFormat = DXGI_FORMAT_D32_FLOAT;
    psoDesc.SampleDesc.Count = 1;

    return SUCCEEDED(gfx.Device()->CreateGraphicsPipelineState(&psoDesc, IID_PPV_ARGS(&linePso_)));
}

bool MeshletSample::CreateDepthResources(GfxContext& gfx, uint32_t width, uint32_t height) {
    if (width == 0 || height == 0) {
        return true;
    }

    if (!dsvHeap_) {
        D3D12_DESCRIPTOR_HEAP_DESC heapDesc{};
        heapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
        heapDesc.NumDescriptors = 1;
        heapDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
        if (FAILED(gfx.Device()->CreateDescriptorHeap(&heapDesc, IID_PPV_ARGS(&dsvHeap_)))) {
            return false;
        }
    }

    depthBuffer_.Reset();

    D3D12_HEAP_PROPERTIES defaultHeap{};
    defaultHeap.Type = D3D12_HEAP_TYPE_DEFAULT;

    D3D12_RESOURCE_DESC depthDesc{};
    depthDesc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    depthDesc.Width = width;
    depthDesc.Height = height;
    depthDesc.DepthOrArraySize = 1;
    depthDesc.MipLevels = 1;
    depthDesc.Format = DXGI_FORMAT_D32_FLOAT;
    depthDesc.SampleDesc.Count = 1;
    depthDesc.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;

    D3D12_CLEAR_VALUE clearVal{};
    clearVal.Format = DXGI_FORMAT_D32_FLOAT;
    clearVal.DepthStencil.Depth = 1.0f;

    if (FAILED(gfx.Device()->CreateCommittedResource(
            &defaultHeap,
            D3D12_HEAP_FLAG_NONE,
            &depthDesc,
            D3D12_RESOURCE_STATE_DEPTH_WRITE,
            &clearVal,
            IID_PPV_ARGS(&depthBuffer_)))) {
        return false;
    }

    D3D12_DEPTH_STENCIL_VIEW_DESC dsvDesc{};
    dsvDesc.Format = DXGI_FORMAT_D32_FLOAT;
    dsvDesc.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
    gfx.Device()->CreateDepthStencilView(
        depthBuffer_.Get(),
        &dsvDesc,
        dsvHeap_->GetCPUDescriptorHandleForHeapStart()
    );
    return true;
}

bool MeshletSample::CreateFrameAndStatsResources(GfxContext& gfx) {
    D3D12_HEAP_PROPERTIES uploadHeap{};
    uploadHeap.Type = D3D12_HEAP_TYPE_UPLOAD;

    D3D12_HEAP_PROPERTIES defaultHeap{};
    defaultHeap.Type = D3D12_HEAP_TYPE_DEFAULT;

    D3D12_HEAP_PROPERTIES readbackHeap{};
    readbackHeap.Type = D3D12_HEAP_TYPE_READBACK;

    D3D12_RESOURCE_DESC cbDesc{};
    cbDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    cbDesc.Width = kSceneCbAlignedSize;
    cbDesc.Height = 1;
    cbDesc.DepthOrArraySize = 1;
    cbDesc.MipLevels = 1;
    cbDesc.SampleDesc.Count = 1;
    cbDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

    D3D12_RESOURCE_DESC tradCbDesc = cbDesc;
    tradCbDesc.Width = kTraditionalCbAlignedSize;

    D3D12_RESOURCE_DESC lineVbDesc = cbDesc;
    lineVbDesc.Width = kFrustumLineVertexCount * sizeof(XMFLOAT3);

    D3D12_RESOURCE_DESC statsRbDesc = cbDesc;
    statsRbDesc.Width = kStatsByteSize;

    for (uint32_t i = 0; i < GfxContext::kBackBufferCount; ++i) {
        if (FAILED(gfx.Device()->CreateCommittedResource(
                &uploadHeap, D3D12_HEAP_FLAG_NONE, &cbDesc,
                D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                IID_PPV_ARGS(&sceneConstantBuffers_[i])))) {
            return false;
        }
        if (FAILED(gfx.Device()->CreateCommittedResource(
                &uploadHeap, D3D12_HEAP_FLAG_NONE, &tradCbDesc,
                D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                IID_PPV_ARGS(&traditionalConstantBuffers_[i])))) {
            return false;
        }
        if (FAILED(gfx.Device()->CreateCommittedResource(
                &uploadHeap, D3D12_HEAP_FLAG_NONE, &lineVbDesc,
                D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                IID_PPV_ARGS(&lineVertexBuffers_[i])))) {
            return false;
        }
        if (FAILED(gfx.Device()->CreateCommittedResource(
                &readbackHeap, D3D12_HEAP_FLAG_NONE, &statsRbDesc,
                D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                IID_PPV_ARGS(&statsReadbackBuffers_[i])))) {
            return false;
        }
        statsRecorded_[i] = false;
    }

    D3D12_RESOURCE_DESC statsDesc = statsRbDesc;
    statsDesc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    if (FAILED(gfx.Device()->CreateCommittedResource(
            &defaultHeap, D3D12_HEAP_FLAG_NONE, &statsDesc,
            D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
            IID_PPV_ARGS(&statsBuffer_)))) {
        return false;
    }
    statsBufferState_ = D3D12_RESOURCE_STATE_COPY_DEST;

    if (FAILED(gfx.Device()->CreateCommittedResource(
            &uploadHeap, D3D12_HEAP_FLAG_NONE, &statsRbDesc,
            D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
            IID_PPV_ARGS(&statsZeroUploadBuffer_)))) {
        return false;
    }

    void* mapped = nullptr;
    const D3D12_RANGE emptyRead{ 0, 0 };
    if (FAILED(statsZeroUploadBuffer_->Map(0, &emptyRead, &mapped)) || !mapped) {
        return false;
    }
    std::memset(mapped, 0, static_cast<size_t>(kStatsByteSize));
    statsZeroUploadBuffer_->Unmap(0, nullptr);

    return true;
}

bool MeshletSample::SetIcosphereSubdivision(GfxContext& gfx, uint32_t subdivisions) {
    const uint32_t clamped = std::clamp<uint32_t>(subdivisions, 1u, 6u);
    icosphereSubdiv_ = static_cast<int>(clamped);
    pendingSubdiv_ = icosphereSubdiv_;
    return LoadProceduralIcosphere(gfx, clamped, false);
}

bool MeshletSample::SetGridConfig(GfxContext& gfx, uint32_t gridSize, float spacing) {
    gridSize_ = static_cast<int>(std::clamp(gridSize, kMinGridSize, kMaxGridSize));
    gridSpacing_ = std::clamp(spacing, kMinGridSpacing, kMaxGridSpacing);
    return RebuildInstanceBuffer(gfx, true);
}

bool MeshletSample::RebuildInstanceBuffer(GfxContext& gfx, bool updateCameraClipPlanes) {
    const GridLayoutResult grid = BuildGridInstances(
        static_cast<uint32_t>(gridSize_),
        gridSpacing_,
        activeBoundsCenter_,
        activeBoundsRadius_
    );

    gfx.WaitForGpuIdle();

    if (!CreateDefaultStructuredBuffer(gfx, grid.instances.data(),
            grid.instances.size() * sizeof(GpuInstanceData),
            D3D12_RESOURCE_STATE_GENERIC_READ, instanceBuffer_)) {
        return false;
    }

    instanceCount_ = static_cast<uint32_t>(grid.instances.size());
    gridBoundsCenter_ = grid.boundsCenter;
    gridBoundsRadius_ = grid.boundsRadius;

    if (updateCameraClipPlanes) {
        const float minFar = std::max(50.0f, gridBoundsRadius_ * 120.0f);
        if (camera_.FarZ() < minFar) {
            camera_.SetClipPlanes(camera_.NearZ(), minFar);
        }
    }

    statsRecorded_.fill(false);
    statsVisibleMeshlets_ = totalMeshlets_ * instanceCount_;
    statsFrustumCulled_ = 0;
    statsBackfaceCulled_ = 0;
    statsVisibleTriangles_ = totalTriangles_ * instanceCount_;
    statsInstancesCulled_ = 0;

    gpuProfiler_.ResetHistory();
    abBenchmark_.ClearSnapshots();
    liveSnapshot_ = {};
    return true;
}

bool MeshletSample::LoadProceduralIcosphere(GfxContext& gfx, uint32_t subdivisions, bool resetCamera) {
    const std::string key = "procedural:icosphere:" + std::to_string(subdivisions);
    auto it = meshletCache_.find(key);
    if (it == meshletCache_.end()) {
        const MeshData mesh = MeshLoader::GenerateIcosphere(subdivisions);
        CachedMeshEntry entry{};
        entry.built = MeshletBuilder::Build(mesh);
        entry.boundsCenter = mesh.boundsCenter;
        entry.boundsRadius = mesh.boundsRadius;
        entry.label = mesh.sourceLabel;
        it = meshletCache_.emplace(key, std::move(entry)).first;
    }

    const CachedMeshEntry& cached = it->second;
    if (!UploadMeshletsToGpu(gfx, cached.built)) {
        modelError_ = "Failed to upload procedural icosphere meshlets to GPU.";
        return false;
    }

    usingExternalModel_ = false;
    activeModelLabel_ = cached.label;
    activeBoundsCenter_ = cached.boundsCenter;
    activeBoundsRadius_ = cached.boundsRadius;
    meshletBuildMs_ = cached.built.buildTimeMs;
    modelError_.clear();

    if (!RebuildInstanceBuffer(gfx, true)) {
        modelError_ = "Failed to build grid instance buffer.";
        return false;
    }

    if (resetCamera) {
        camera_.FrameBounds(gridBoundsCenter_, gridBoundsRadius_);
        SnapCullingCamera();
    }
    return true;
}

bool MeshletSample::LoadExternalModel(GfxContext& gfx, const std::filesystem::path& path, bool resetCamera) {
    std::error_code ec;
    const std::filesystem::path canonical = std::filesystem::weakly_canonical(path, ec);
    const std::string key = "file:" + (ec ? path.string() : canonical.string());
    const auto mtime = std::filesystem::last_write_time(path, ec);
    const bool hasTime = !ec;

    auto it = meshletCache_.find(key);
    const bool cacheHit = (it != meshletCache_.end()) &&
        (!hasTime || (it->second.hasFileTime && it->second.fileTime == mtime));

    if (!cacheHit) {
        MeshData mesh{};
        std::string loadErr;
        if (!MeshLoader::LoadFromFile(path, mesh, true, &loadErr)) {
            modelError_ = loadErr;
            return false;
        }
        CachedMeshEntry entry{};
        entry.built = MeshletBuilder::Build(mesh);
        if (entry.built.meshlets.empty()) {
            modelError_ = "MeshletBuilder produced 0 meshlets for: " + path.string();
            return false;
        }
        entry.boundsCenter = mesh.boundsCenter;
        entry.boundsRadius = mesh.boundsRadius;
        entry.label = mesh.sourceLabel;
        entry.fileTime = mtime;
        entry.hasFileTime = hasTime;
        it = meshletCache_.insert_or_assign(key, std::move(entry)).first;
    }

    const CachedMeshEntry& cached = it->second;
    if (!UploadMeshletsToGpu(gfx, cached.built)) {
        modelError_ = "Failed to upload external model meshlets to GPU.";
        return false;
    }

    usingExternalModel_ = true;
    activeModelLabel_ = cached.label;
    activeBoundsCenter_ = cached.boundsCenter;
    activeBoundsRadius_ = cached.boundsRadius;
    meshletBuildMs_ = cached.built.buildTimeMs;
    modelError_.clear();

    if (!RebuildInstanceBuffer(gfx, true)) {
        modelError_ = "Failed to build grid instance buffer.";
        return false;
    }

    if (resetCamera) {
        camera_.FrameBounds(gridBoundsCenter_, gridBoundsRadius_);
        SnapCullingCamera();
    }
    return true;
}

bool MeshletSample::UploadMeshletsToGpu(GfxContext& gfx, const MeshletBuildResult& built) {
    if (built.vertices.empty() || built.indices.empty() || built.meshlets.empty() ||
        built.meshletVertices.empty() || built.packedTriangles.empty() || built.bounds.empty()) {
        return false;
    }

    gfx.WaitForGpuIdle();

    if (!CreateDefaultStructuredBuffer(gfx, built.vertices.data(),
            built.vertices.size() * sizeof(GpuVertex),
            D3D12_RESOURCE_STATE_GENERIC_READ, vertexBuffer_)) {
        return false;
    }
    if (!CreateDefaultStructuredBuffer(gfx, built.indices.data(),
            built.indices.size() * sizeof(uint32_t),
            D3D12_RESOURCE_STATE_GENERIC_READ, indexBuffer_)) {
        return false;
    }
    if (!CreateDefaultStructuredBuffer(gfx, built.meshlets.data(),
            built.meshlets.size() * sizeof(GpuMeshlet),
            D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, meshletBuffer_)) {
        return false;
    }
    if (!CreateDefaultStructuredBuffer(gfx, built.meshletVertices.data(),
            built.meshletVertices.size() * sizeof(uint32_t),
            D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, meshletVertexBuffer_)) {
        return false;
    }
    if (!CreateDefaultStructuredBuffer(gfx, built.packedTriangles.data(),
            built.packedTriangles.size() * sizeof(uint32_t),
            D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, packedTriangleBuffer_)) {
        return false;
    }
    if (!CreateDefaultStructuredBuffer(gfx, built.bounds.data(),
            built.bounds.size() * sizeof(GpuMeshletBounds),
            D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, boundsBuffer_)) {
        return false;
    }

    totalVertices_ = static_cast<uint32_t>(built.vertices.size());
    totalIndices_ = static_cast<uint32_t>(built.indices.size());
    totalTriangles_ = built.totalTriangles;
    totalMeshlets_ = static_cast<uint32_t>(built.meshlets.size());
    statsRecorded_.fill(false);
    statsVisibleMeshlets_ = totalMeshlets_;
    statsFrustumCulled_ = 0;
    statsBackfaceCulled_ = 0;
    statsVisibleTriangles_ = totalTriangles_;

    gpuProfiler_.ResetHistory();
    abBenchmark_.ClearSnapshots();
    liveSnapshot_ = {};
    return true;
}

void MeshletSample::RefreshExternalModelList() {
    externalModelPaths_ = MeshLoader::ScanExternalModels();
    if (externalModelPaths_.empty()) {
        selectedExternalIndex_ = -1;
    } else if (selectedExternalIndex_ >= static_cast<int>(externalModelPaths_.size())) {
        selectedExternalIndex_ = 0;
    }
}

void MeshletSample::SetRenderPath(RenderPath path) {
    if (path == RenderPath::Meshlet && !meshShaderSupported_) {
        return;
    }
    if (path == renderPath_) {
        return;
    }

    if (liveSnapshot_.valid) {
        if (renderPath_ == RenderPath::Meshlet) {
            abBenchmark_.snapshotA = liveSnapshot_;
        } else {
            abBenchmark_.snapshotB = liveSnapshot_;
        }
    }

    renderPath_ = path;
    gpuProfiler_.ResetHistory();
    statsRecorded_.fill(false);
    liveSnapshot_ = {};
}

GpuPathSnapshot MeshletSample::BuildLiveSnapshot() const {
    const GpuPassMetrics& m = gpuProfiler_.Metrics(0);
    GpuPathSnapshot s{};
    s.valid = m.valid;
    s.gpuLastMs = m.lastMs;
    s.gpuTotalMs = m.avgMs;
    s.gpuSubPass0Ms = m.avgMs;
    s.cInvocations = m.cInvocations;
    s.cPrimitives = m.cPrimitives;
    s.vsInvocations = m.vsInvocations;
    s.asInvocations = m.asInvocations;
    s.msInvocations = m.msInvocations;
    s.psInvocations = m.psInvocations;
    s.cameraHash = ComputeCameraPoseHash(camera_.Position(), camera_.Forward());

    if (renderPath_ == RenderPath::Meshlet) {
        if (gpuProfiler_.IsMeshShaderStatsSupported()) {
            s.emittedPrimitives = m.msPrimitives;
            s.emittedFromShaderFallback = false;
        } else {
            s.emittedPrimitives = statsVisibleTriangles_;
            s.emittedFromShaderFallback = true;
        }
    } else {
        s.emittedPrimitives = m.iaPrimitives;
        s.emittedFromShaderFallback = false;
    }
    return s;
}

void MeshletSample::SnapCullingCamera() {
    frozenCameraPos_ = camera_.Position();
    frozenFrustum_ = camera_.ExtractFrustum();
}

void MeshletSample::OnResize(GfxContext& gfx, uint32_t width, uint32_t height) {
    CreateDepthResources(gfx, width, height);
    if (height > 0) {
        camera_.SetAspectRatio(static_cast<float>(width) / static_cast<float>(height));
    }
}

void MeshletSample::OnUpdate(const FrameContext& frame) {
    if (!abBenchmark_.IsRunning()) {
        camera_.UpdateFromImGui(frame.deltaSeconds, frame.width, frame.height);
    }

    if (renderPath_ == RenderPath::Meshlet &&
        ImGui::GetCurrentContext() != nullptr &&
        !ImGui::GetIO().WantCaptureKeyboard) {
        if (ImGui::IsKeyPressed(ImGuiKey_F, false)) {
            freezeCullingCamera_ = !freezeCullingCamera_;
            if (freezeCullingCamera_) {
                SnapCullingCamera();
            }
        }
    }
}

void MeshletSample::OnRender(GfxContext& /*gfx*/, const FrameContext& frame) {
    const uint32_t fi = frame.frameIndex % GfxContext::kBackBufferCount;

    // 1. Resolve completed GPU profiler timestamp & pipeline statistics (zero CPU stall).
    gpuProfiler_.ResolveCompletedFrame(fi);

    // 2. Read completed AS shader culling counters from previous slot submission.
    if (statsRecorded_[fi] && statsReadbackBuffers_[fi]) {
        const D3D12_RANGE readRange{ 0, static_cast<SIZE_T>(kStatsByteSize) };
        void* mapped = nullptr;
        if (SUCCEEDED(statsReadbackBuffers_[fi]->Map(0, &readRange, &mapped)) && mapped) {
            const auto* counters = static_cast<const uint32_t*>(mapped);
            statsVisibleMeshlets_ = counters[0];
            statsFrustumCulled_ = counters[1];
            statsBackfaceCulled_ = counters[2];
            statsVisibleTriangles_ = counters[3];
            statsInstancesCulled_ = counters[4];
            const D3D12_RANGE emptyWrite{ 0, 0 };
            statsReadbackBuffers_[fi]->Unmap(0, &emptyWrite);
        }
    }

    liveSnapshot_ = BuildLiveSnapshot();
    if (abBenchmark_.IsRunning()) {
        bool pathChanged = false;
        const uint32_t nextPath = abBenchmark_.Tick(
            static_cast<uint32_t>(renderPath_), liveSnapshot_, gpuProfiler_, pathChanged);
        if (pathChanged) {
            renderPath_ = static_cast<RenderPath>(nextPath);
            statsRecorded_.fill(false);
            liveSnapshot_ = {};
        }
    } else if (liveSnapshot_.valid) {
        if (renderPath_ == RenderPath::Meshlet) {
            abBenchmark_.snapshotA = liveSnapshot_;
        } else {
            abBenchmark_.snapshotB = liveSnapshot_;
        }
    }

    const XMMATRIX viewProj = camera_.ViewProjectionMatrix();
    const XMFLOAT3 camPos = camera_.Position();

    constexpr float kClearColor[4] = { 0.08f, 0.09f, 0.12f, 1.0f };
    const D3D12_CPU_DESCRIPTOR_HANDLE dsv = dsvHeap_->GetCPUDescriptorHandleForHeapStart();

    frame.cmdList->ClearRenderTargetView(frame.backBufferRtv, kClearColor, 0, nullptr);
    frame.cmdList->ClearDepthStencilView(dsv, D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0, 0, nullptr);

    D3D12_VIEWPORT viewport{
        0.0f,
        0.0f,
        static_cast<float>(frame.width),
        static_cast<float>(frame.height),
        0.0f,
        1.0f
    };
    D3D12_RECT scissor{ 0, 0, static_cast<LONG>(frame.width), static_cast<LONG>(frame.height) };
    frame.cmdList->RSSetViewports(1, &viewport);
    frame.cmdList->RSSetScissorRects(1, &scissor);
    frame.cmdList->OMSetRenderTargets(1, &frame.backBufferRtv, FALSE, &dsv);

    if (renderPath_ == RenderPath::Meshlet && meshShaderSupported_) {
        const FrustumData activeCullFrustum = freezeCullingCamera_ ? frozenFrustum_ : camera_.ExtractFrustum();
        const XMFLOAT3 activeCullPos = freezeCullingCamera_ ? frozenCameraPos_ : camPos;

        SceneConstantsGpu cb{};
        XMStoreFloat4x4(&cb.viewProj, viewProj);
        cb.cameraPos = { camPos.x, camPos.y, camPos.z, 1.0f };
        cb.cullCameraPos = { activeCullPos.x, activeCullPos.y, activeCullPos.z, 1.0f };
        for (size_t p = 0; p < 6; ++p) {
            cb.cullFrustumPlanes[p] = activeCullFrustum.planes[p];
        }
        cb.meshletCount = totalMeshlets_;
        cb.instanceCount = instanceCount_;
        cb.vizMode = static_cast<uint32_t>(vizMode_);
        cb.enableFrustumCull = enableFrustumCull_ ? 1u : 0u;
        cb.enableBackfaceCull = enableBackfaceCull_ ? 1u : 0u;
        cb.wireframeUseMeshletColor = wireframeMeshletColor_ ? 1u : 0u;

        void* mapped = nullptr;
        const D3D12_RANGE emptyRead{ 0, 0 };
        if (SUCCEEDED(sceneConstantBuffers_[fi]->Map(0, &emptyRead, &mapped)) && mapped) {
            std::memcpy(mapped, &cb, sizeof(cb));
            sceneConstantBuffers_[fi]->Unmap(0, nullptr);
        }

        if (statsBufferState_ != D3D12_RESOURCE_STATE_COPY_DEST) {
            D3D12_RESOURCE_BARRIER toCopyDest{};
            toCopyDest.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            toCopyDest.Transition.pResource = statsBuffer_.Get();
            toCopyDest.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            toCopyDest.Transition.StateBefore = statsBufferState_;
            toCopyDest.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_DEST;
            frame.cmdList->ResourceBarrier(1, &toCopyDest);
        }
        frame.cmdList->CopyBufferRegion(statsBuffer_.Get(), 0, statsZeroUploadBuffer_.Get(), 0, kStatsByteSize);

        D3D12_RESOURCE_BARRIER toUav{};
        toUav.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        toUav.Transition.pResource = statsBuffer_.Get();
        toUav.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        toUav.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
        toUav.Transition.StateAfter = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        frame.cmdList->ResourceBarrier(1, &toUav);
        statsBufferState_ = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;

        ComPtr<ID3D12GraphicsCommandList6> cmd6;
        if (totalMeshlets_ > 0 && instanceCount_ > 0 && instanceBuffer_ &&
            SUCCEEDED(frame.cmdList->QueryInterface(IID_PPV_ARGS(&cmd6))) && cmd6) {
            gpuProfiler_.BeginPass(frame.cmdList, fi, 0);

            ID3D12PipelineState* pso = (vizMode_ == VizMode::Wireframe)
                ? meshWireframePso_.Get()
                : meshSolidPso_.Get();
            frame.cmdList->SetGraphicsRootSignature(meshRootSig_.Get());
            frame.cmdList->SetPipelineState(pso);

            frame.cmdList->SetGraphicsRootConstantBufferView(0, sceneConstantBuffers_[fi]->GetGPUVirtualAddress());
            frame.cmdList->SetGraphicsRootShaderResourceView(1, vertexBuffer_->GetGPUVirtualAddress());
            frame.cmdList->SetGraphicsRootShaderResourceView(2, meshletBuffer_->GetGPUVirtualAddress());
            frame.cmdList->SetGraphicsRootShaderResourceView(3, meshletVertexBuffer_->GetGPUVirtualAddress());
            frame.cmdList->SetGraphicsRootShaderResourceView(4, packedTriangleBuffer_->GetGPUVirtualAddress());
            frame.cmdList->SetGraphicsRootShaderResourceView(5, boundsBuffer_->GetGPUVirtualAddress());
            frame.cmdList->SetGraphicsRootShaderResourceView(6, instanceBuffer_->GetGPUVirtualAddress());
            frame.cmdList->SetGraphicsRootUnorderedAccessView(7, statsBuffer_->GetGPUVirtualAddress());

            const UINT asGroupsX = (totalMeshlets_ + 31u) / 32u;
            cmd6->DispatchMesh(asGroupsX, instanceCount_, 1);

            gpuProfiler_.EndPass(frame.cmdList, fi, 0);
        }

        D3D12_RESOURCE_BARRIER toCopySrc{};
        toCopySrc.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        toCopySrc.Transition.pResource = statsBuffer_.Get();
        toCopySrc.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        toCopySrc.Transition.StateBefore = statsBufferState_;
        toCopySrc.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
        frame.cmdList->ResourceBarrier(1, &toCopySrc);
        statsBufferState_ = D3D12_RESOURCE_STATE_COPY_SOURCE;

        frame.cmdList->CopyBufferRegion(statsReadbackBuffers_[fi].Get(), 0, statsBuffer_.Get(), 0, kStatsByteSize);
        statsRecorded_[fi] = true;
    } else if (totalIndices_ > 0 && instanceCount_ > 0 && instanceBuffer_ &&
               traditionalRootSig_ && traditionalSolidPso_) {
        TraditionalSceneConstantsGpu cb{};
        XMStoreFloat4x4(&cb.viewProj, viewProj);
        cb.cameraPos = { camPos.x, camPos.y, camPos.z, 1.0f };
        cb.wireframeMode = (vizMode_ == VizMode::Wireframe) ? 1u : 0u;

        void* mapped = nullptr;
        const D3D12_RANGE emptyRead{ 0, 0 };
        if (SUCCEEDED(traditionalConstantBuffers_[fi]->Map(0, &emptyRead, &mapped)) && mapped) {
            std::memcpy(mapped, &cb, sizeof(cb));
            traditionalConstantBuffers_[fi]->Unmap(0, nullptr);
        }

        ID3D12PipelineState* pso = (vizMode_ == VizMode::Wireframe)
            ? traditionalWireframePso_.Get()
            : traditionalSolidPso_.Get();

        D3D12_VERTEX_BUFFER_VIEW vbv{};
        vbv.BufferLocation = vertexBuffer_->GetGPUVirtualAddress();
        vbv.SizeInBytes = totalVertices_ * sizeof(GpuVertex);
        vbv.StrideInBytes = sizeof(GpuVertex);

        D3D12_INDEX_BUFFER_VIEW ibv{};
        ibv.BufferLocation = indexBuffer_->GetGPUVirtualAddress();
        ibv.SizeInBytes = totalIndices_ * sizeof(uint32_t);
        ibv.Format = DXGI_FORMAT_R32_UINT;

        frame.cmdList->SetGraphicsRootSignature(traditionalRootSig_.Get());
        frame.cmdList->SetPipelineState(pso);
        frame.cmdList->SetGraphicsRootConstantBufferView(0, traditionalConstantBuffers_[fi]->GetGPUVirtualAddress());
        frame.cmdList->SetGraphicsRootShaderResourceView(1, instanceBuffer_->GetGPUVirtualAddress());
        frame.cmdList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        frame.cmdList->IASetVertexBuffers(0, 1, &vbv);
        frame.cmdList->IASetIndexBuffer(&ibv);

        gpuProfiler_.BeginPass(frame.cmdList, fi, 0);
        frame.cmdList->DrawIndexedInstanced(totalIndices_, instanceCount_, 0, 0, 0);
        gpuProfiler_.EndPass(frame.cmdList, fi, 0);
    }

    // Optional frozen frustum wireframe overlay (outside profiled geometry pass)
    if (renderPath_ == RenderPath::Meshlet && meshShaderSupported_ &&
        freezeCullingCamera_ && showFrozenFrustum_ && lineRootSig_ && linePso_) {
        const auto& c = frozenFrustum_.corners;
        const XMFLOAT3 lineVerts[kFrustumLineVertexCount] = {
            c[0], c[1],  c[1], c[2],  c[2], c[3],  c[3], c[0], // Near plane
            c[4], c[5],  c[5], c[6],  c[6], c[7],  c[7], c[4], // Far plane
            c[0], c[4],  c[1], c[5],  c[2], c[6],  c[3], c[7], // Connecting edges
        };

        void* mapped = nullptr;
        const D3D12_RANGE emptyRead{ 0, 0 };
        if (SUCCEEDED(lineVertexBuffers_[fi]->Map(0, &emptyRead, &mapped)) && mapped) {
            std::memcpy(mapped, lineVerts, sizeof(lineVerts));
            lineVertexBuffers_[fi]->Unmap(0, nullptr);
        }

        FrustumLineConstants lc{};
        XMStoreFloat4x4(&lc.viewProj, viewProj);
        lc.lineColor = { 1.0f, 0.78f, 0.15f, 1.0f };

        D3D12_VERTEX_BUFFER_VIEW vbv{};
        vbv.BufferLocation = lineVertexBuffers_[fi]->GetGPUVirtualAddress();
        vbv.StrideInBytes = sizeof(XMFLOAT3);
        vbv.SizeInBytes = sizeof(lineVerts);

        frame.cmdList->SetGraphicsRootSignature(lineRootSig_.Get());
        frame.cmdList->SetPipelineState(linePso_.Get());
        frame.cmdList->SetGraphicsRoot32BitConstants(0, sizeof(FrustumLineConstants) / 4, &lc, 0);
        frame.cmdList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_LINELIST);
        frame.cmdList->IASetVertexBuffers(0, 1, &vbv);
        frame.cmdList->DrawInstanced(kFrustumLineVertexCount, 1, 0, 0);
    }
}

void MeshletSample::OnGui(GfxContext& gfx) {
    const float em = ImGui::GetFontSize();
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(ImVec2(em * 0.75f, em * 4.6f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(em * 24.0f, 0.0f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSizeConstraints(
        ImVec2(em * 22.0f, 0.0f),
        ImVec2(em * 48.0f, std::max(em * 12.0f, viewport->WorkSize.y - em * 5.2f))
    );

    if (!ImGui::Begin("Meshlet Controls")) {
        ImGui::End();
        return;
    }

    if (!meshShaderSupported_) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.55f, 0.35f, 1.0f));
        ImGui::TextWrapped("Mesh Shaders are not supported on the active adapter - running Traditional (VS+IB).");
        ImGui::PopStyleColor();
        ImGui::TextWrapped("%s", supportMessage_.c_str());
        ImGui::Separator();
    }

    const bool isTraditional = (renderPath_ == RenderPath::Traditional);

    // 0. Render Path Selector
    if (ImGui::CollapsingHeader("Render Path", ImGuiTreeNodeFlags_DefaultOpen)) {
        int pathIdx = static_cast<int>(renderPath_);
        ImGui::BeginDisabled(!meshShaderSupported_ || abBenchmark_.IsRunning());
        if (ImGui::RadioButton("Meshlet (AS+MS)", &pathIdx, 0)) {
            SetRenderPath(RenderPath::Meshlet);
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(abBenchmark_.IsRunning());
        if (ImGui::RadioButton("Traditional (VS+IB)", &pathIdx, 1)) {
            SetRenderPath(RenderPath::Traditional);
        }
        ImGui::EndDisabled();
    }

    // 1. Visualization Mode
    if (ImGui::CollapsingHeader("Visualization", ImGuiTreeNodeFlags_DefaultOpen)) {
        auto vizRadio = [&](const char* label, VizMode mode, bool meshletOnly) {
            const bool disabled = isTraditional && meshletOnly;
            ImGui::BeginDisabled(disabled);
            int cur = static_cast<int>(vizMode_);
            if (ImGui::RadioButton(label, &cur, static_cast<int>(mode))) {
                vizMode_ = mode;
            }
            ImGui::EndDisabled();
        };

        vizRadio("Shaded", VizMode::Shaded, false);
        ImGui::SameLine();
        vizRadio("Wireframe", VizMode::Wireframe, false);
        vizRadio("Meshlet ID", VizMode::MeshletId, true);
        ImGui::SameLine();
        vizRadio("Primitive ID", VizMode::PrimitiveId, true);

        if (isTraditional && (vizMode_ == VizMode::MeshletId || vizMode_ == VizMode::PrimitiveId)) {
            ImGui::TextColored(ImVec4(0.98f, 0.78f, 0.25f, 1.0f),
                "Meshlet/Primitive ID modes require Mesh Shader -> rendering as Shaded.");
        }
        if (!isTraditional && vizMode_ == VizMode::Wireframe) {
            ImGui::Checkbox("Color by Meshlet ID", &wireframeMeshletColor_);
        }
    }

    // 2. Amplification Shader Culling
    if (ImGui::CollapsingHeader("AS Culling", ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::BeginDisabled(isTraditional);
        ImGui::Checkbox("Frustum Culling", &enableFrustumCull_);
        ImGui::Checkbox("Backface Cone Culling", &enableBackfaceCull_);

        if (ImGui::Checkbox("Freeze Culling Camera (F)", &freezeCullingCamera_)) {
            if (freezeCullingCamera_) {
                SnapCullingCamera();
            }
        }
        if (freezeCullingCamera_) {
            ImGui::SameLine();
            if (ImGui::SmallButton("Snap")) {
                SnapCullingCamera();
            }
            ImGui::Checkbox("Show Frozen Frustum", &showFrozenFrustum_);
        }
        ImGui::EndDisabled();
        if (isTraditional) {
            ImGui::TextDisabled("AS culling options only apply to Meshlet (AS+MS) path.");
        }
    }

    // 3. Camera
    if (ImGui::CollapsingHeader("Camera", ImGuiTreeNodeFlags_DefaultOpen)) {
        int camMode = static_cast<int>(camera_.Mode());
        if (ImGui::RadioButton("Orbit", &camMode, 0)) {
            camera_.SetMode(CameraMode::Orbit);
        }
        ImGui::SameLine();
        if (ImGui::RadioButton("Fly (WASD/QE)", &camMode, 1)) {
            camera_.SetMode(CameraMode::Fly);
        }
        ImGui::SameLine();
        if (ImGui::Button("Reset")) {
            camera_.FrameBounds(gridBoundsCenter_, gridBoundsRadius_);
            if (freezeCullingCamera_) {
                SnapCullingCamera();
            }
        }
        if (camera_.Mode() == CameraMode::Orbit) {
            ImGui::TextDisabled("LMB: Orbit | Shift+LMB / MMB: Pan | Wheel: Zoom");
        } else {
            ImGui::TextDisabled("RMB/LMB: Look | WASD/QE: Move | Shift: Fast");
        }
    }

    // 3.5 Grid Instancing (N x N)
    if (ImGui::CollapsingHeader("Grid Instancing", ImGuiTreeNodeFlags_DefaultOpen)) {
        bool gridChanged = false;
        ImGui::BeginDisabled(abBenchmark_.IsRunning());
        if (ImGui::SliderInt("Grid Size (N x N)", &gridSize_,
                static_cast<int>(kMinGridSize), static_cast<int>(kMaxGridSize))) {
            gridChanged = true;
        }
        if (ImGui::SliderFloat("Instance Spacing", &gridSpacing_, kMinGridSpacing, kMaxGridSpacing, "%.2fx")) {
            gridChanged = true;
        }
        ImGui::EndDisabled();

        ImGui::Text("Instances: %ux%u = %u", gridSize_, gridSize_, instanceCount_);
        ImGui::SameLine();
        if (ImGui::SmallButton("Frame Grid")) {
            camera_.FrameBounds(gridBoundsCenter_, gridBoundsRadius_);
            if (freezeCullingCamera_) {
                SnapCullingCamera();
            }
        }
        if (gridChanged) {
            RebuildInstanceBuffer(gfx, true);
        }
    }

    // 4. Model Source & External Assets
    if (ImGui::CollapsingHeader("Model Source", ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::Text("Active: %s", activeModelLabel_.c_str());

        if (ImGui::SliderInt("Icosphere Subdiv", &pendingSubdiv_, 1, 6)) {
            if (!usingExternalModel_ && pendingSubdiv_ != icosphereSubdiv_) {
                icosphereSubdiv_ = pendingSubdiv_;
                LoadProceduralIcosphere(gfx, static_cast<uint32_t>(icosphereSubdiv_), false);
            }
        }
        if (usingExternalModel_) {
            if (ImGui::Button("Use Procedural Icosphere")) {
                icosphereSubdiv_ = pendingSubdiv_;
                LoadProceduralIcosphere(gfx, static_cast<uint32_t>(icosphereSubdiv_), true);
            }
        }

        ImGui::Separator();
        const std::string comboPreviewStr = (selectedExternalIndex_ >= 0 &&
            selectedExternalIndex_ < static_cast<int>(externalModelPaths_.size()))
            ? externalModelPaths_[static_cast<size_t>(selectedExternalIndex_)].filename().string()
            : std::string("(select from assets/external/)");
        const char* comboPreview = comboPreviewStr.c_str();

        ImGui::SetNextItemWidth(em * 15.0f);
        if (ImGui::BeginCombo("##ExternalModels", comboPreview)) {
            if (externalModelPaths_.empty()) {
                ImGui::TextDisabled("No .glb/.gltf/.obj found in assets/external/");
            } else {
                for (int i = 0; i < static_cast<int>(externalModelPaths_.size()); ++i) {
                    const std::string name = externalModelPaths_[static_cast<size_t>(i)].filename().string();
                    const bool selected = (i == selectedExternalIndex_);
                    if (ImGui::Selectable(name.c_str(), selected)) {
                        selectedExternalIndex_ = i;
                        LoadExternalModel(gfx, externalModelPaths_[static_cast<size_t>(i)], true);
                    }
                    if (selected) {
                        ImGui::SetItemDefaultFocus();
                    }
                }
            }
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        if (ImGui::Button("Rescan")) {
            RefreshExternalModelList();
        }

        ImGui::SetNextItemWidth(em * 15.0f);
        ImGui::InputTextWithHint("##CustomModelPath", "Path to .glb / .gltf / .obj...",
            customPathBuf_, sizeof(customPathBuf_));
        ImGui::SameLine();
        if (ImGui::Button("Load")) {
            if (customPathBuf_[0] != '\0') {
                LoadExternalModel(gfx, std::filesystem::path(customPathBuf_), true);
            }
        }

        if (!modelError_.empty()) {
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.45f, 0.45f, 1.0f));
            ImGui::TextWrapped("%s", modelError_.c_str());
            ImGui::PopStyleColor();
        }
    }

    // 5. Meshlet Statistics & GPU A/B Comparison
    if (ImGui::CollapsingHeader("Statistics & A/B Compare", ImGuiTreeNodeFlags_DefaultOpen)) {
        const uint64_t totalSceneMeshlets = static_cast<uint64_t>(totalMeshlets_) * instanceCount_;
        const uint64_t totalSceneTris = static_cast<uint64_t>(totalTriangles_) * instanceCount_;
        const float avgTris = (totalMeshlets_ > 0)
            ? static_cast<float>(totalTriangles_) / static_cast<float>(totalMeshlets_)
            : 0.0f;
        const float passPct = (totalSceneMeshlets > 0)
            ? (static_cast<float>(statsVisibleMeshlets_) / static_cast<float>(totalSceneMeshlets)) * 100.0f
            : 0.0f;
        const uint64_t drawnTris = (renderPath_ == RenderPath::Meshlet)
            ? (liveSnapshot_.valid ? liveSnapshot_.emittedPrimitives : static_cast<uint64_t>(statsVisibleTriangles_))
            : totalSceneTris;
        const float sceneTriPct = (totalSceneTris > 0)
            ? (static_cast<float>(drawnTris) / static_cast<float>(totalSceneTris)) * 100.0f
            : 0.0f;

        ImGui::Text("Base Mesh: %uV  |  %uT  |  %u Meshlets", totalVertices_, totalTriangles_, totalMeshlets_);
        ImGui::Text("Scene (%u inst): %llu Tris  |  Drawn: %llu (%.1f%%)",
            instanceCount_,
            static_cast<unsigned long long>(totalSceneTris),
            static_cast<unsigned long long>(drawnTris),
            sceneTriPct);
        if (!isTraditional) {
            ImGui::Text("AS Visible: %u / %llu (%.1f%%)  |  Avg %.1f tris",
                statsVisibleMeshlets_, static_cast<unsigned long long>(totalSceneMeshlets), passPct, avgTris);
            ImGui::Text("Inst Frustum Culled: %u / %u  |  Meshlet F: %u  B: %u",
                statsInstancesCulled_, instanceCount_, statsFrustumCulled_, statsBackfaceCulled_);
        }
        ImGui::TextDisabled("Meshlet build: %.2f ms", meshletBuildMs_);
        ImGui::Separator();

        GpuAbUiDesc uiDesc{};
        uiDesc.pathALabel = "Meshlet (AS+MS)";
        uiDesc.pathBLabel = "Traditional (VS+IB)";
        uiDesc.pathASupported = meshShaderSupported_;
        uiDesc.showComputeSubPass = false;
        uiDesc.currentPathIndex = static_cast<uint32_t>(renderPath_);
        uiDesc.liveCameraHash = ComputeCameraPoseHash(camera_.Position(), camera_.Forward());
        DrawGpuAbCompareUi(uiDesc, gpuProfiler_, abBenchmark_, liveSnapshot_);
    }

    // 6. Shaders
    if (ImGui::Button("Reload Shaders")) {
        gfx.WaitForGpuIdle();
        if (meshShaderSupported_) {
            BuildMeshletPipelines(gfx);
        }
        BuildTraditionalPipelines(gfx);
    }
    if (!shaderError_.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.45f, 0.45f, 1.0f));
        ImGui::TextWrapped("%s", shaderError_.c_str());
        ImGui::PopStyleColor();
    }

    ImGui::End();
}

SampleEntry MakeMeshletSample() {
    SampleEntry entry{};
    entry.info.id = "meshlet";
    entry.info.name = "Meshlet Rendering";
    entry.info.description =
        "D3D12 Amplification + Mesh Shader pipeline with meshoptimizer clustering, GPU culling, and frozen frustum inspection.";
    entry.info.tags = { "Phase2", "MeshShader", "Culling" };
    entry.factory = []() { return std::make_unique<MeshletSample>(); };
    return entry;
}

} // namespace gfxbox
