#include "samples/meshlet_lod/meshlet_lod_sample.h"

#include "core/gfx_context.h"
#include "core/shader_compiler.h"

#include <imgui.h>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace gfxbox {

using namespace DirectX;
using Microsoft::WRL::ComPtr;

namespace {

#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4324) // Intentional 8-byte alignment padding required by D3D12 PSO stream subobjects
#endif
template <D3D12_PIPELINE_STATE_SUBOBJECT_TYPE SubobjectType, typename T>
struct alignas(void*) LodPsoSubobject {
    D3D12_PIPELINE_STATE_SUBOBJECT_TYPE type = SubobjectType;
    T value{};
};
#if defined(_MSC_VER)
#pragma warning(pop)
#endif

struct MeshRenderPsoStream {
    LodPsoSubobject<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_ROOT_SIGNATURE, ID3D12RootSignature*> rootSignature;
    LodPsoSubobject<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_MS, D3D12_SHADER_BYTECODE> meshShader;
    LodPsoSubobject<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_PS, D3D12_SHADER_BYTECODE> pixelShader;
    LodPsoSubobject<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_RASTERIZER, D3D12_RASTERIZER_DESC> rasterizer;
    LodPsoSubobject<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_BLEND, D3D12_BLEND_DESC> blend;
    LodPsoSubobject<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_DEPTH_STENCIL, D3D12_DEPTH_STENCIL_DESC> depthStencil;
    LodPsoSubobject<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_RENDER_TARGET_FORMATS, D3D12_RT_FORMAT_ARRAY> rtvFormats;
    LodPsoSubobject<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_DEPTH_STENCIL_FORMAT, DXGI_FORMAT> dsvFormat;
    LodPsoSubobject<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_SAMPLE_DESC, DXGI_SAMPLE_DESC> sampleDesc;
};

struct LodSceneConstantsGpu {
    XMFLOAT4X4 viewProj;
    XMFLOAT4 cameraPos;
    XMFLOAT4 cullCameraPos;
    XMFLOAT4 cullFrustumPlanes[6];
    float cotHalfFovY;
    float nearZ;
    float screenHeight;
    float errorThresholdPx;
    uint32_t totalClusterCount;
    uint32_t instanceCount;
    uint32_t maxLodLevel;
    int32_t forceLodLevel;
    uint32_t vizMode;
    uint32_t enableFrustumCull;
    uint32_t enableBackfaceCull;
    uint32_t wireframeColorMode;
    uint32_t maxVisibleClusters;
    uint32_t pad0[3];
};
static_assert(sizeof(LodSceneConstantsGpu) == 256);
constexpr UINT64 kLodSceneCbAlignedSize = (sizeof(LodSceneConstantsGpu) + 255ull) & ~255ull;
constexpr UINT64 kStatsByteSize = 160ull;
constexpr uint32_t kMaxVisibleClustersCap = 1048576u; // 1M clusters (~8 MB UAV)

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

bool CreateDefaultBufferWithUpload(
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

ImVec4 LodSwatchColor(uint32_t lodLevel) {
    static constexpr ImVec4 kPalette[8] = {
        { 0.22f, 0.56f, 0.98f, 1.0f },
        { 0.14f, 0.80f, 0.86f, 1.0f },
        { 0.20f, 0.82f, 0.44f, 1.0f },
        { 0.68f, 0.88f, 0.22f, 1.0f },
        { 0.98f, 0.82f, 0.20f, 1.0f },
        { 0.98f, 0.50f, 0.18f, 1.0f },
        { 0.92f, 0.24f, 0.30f, 1.0f },
        { 0.80f, 0.34f, 0.90f, 1.0f },
    };
    return kPalette[std::min<uint32_t>(lodLevel, 7u)];
}

} // namespace

bool MeshletLodSample::OnInit(GfxContext& gfx) {
    RefreshExternalModelList();

    if (!CheckMeshShaderSupport(gfx)) {
        renderPath_ = RenderPath::Traditional;
    } else {
        if (!BuildPipelines(gfx)) {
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

    gpuProfiler_.Initialize(gfx.Device(), gfx.CommandQueue(), GfxContext::kBackBufferCount, 2);

    if (!LoadProceduralIcosphere(gfx, static_cast<uint32_t>(icosphereSubdiv_), true)) {
        return false;
    }

    SnapFrozenCamera();
    return true;
}

void MeshletLodSample::OnShutdown(GfxContext& /*gfx*/) {
    gpuProfiler_.Shutdown();

    for (auto& cb : sceneConstantBuffers_) cb.Reset();
    for (auto& cb : traditionalConstantBuffers_) cb.Reset();
    for (auto& rb : statsReadbackBuffers_) rb.Reset();
    for (auto& vb : lineVertexBuffers_) vb.Reset();

    statsZeroUploadBuffer_.Reset();
    statsBuffer_.Reset();
    indirectResetUploadBuffer_.Reset();
    indirectArgsBuffer_.Reset();

    visibleClustersBuffer_.Reset();
    instanceBuffer_.Reset();
    packedTriangleBuffer_.Reset();
    meshletVertexBuffer_.Reset();
    cullDataBuffer_.Reset();
    clusterBuffer_.Reset();
    indexBuffer_.Reset();
    vertexBuffer_.Reset();

    depthBuffer_.Reset();
    dsvHeap_.Reset();

    linePso_.Reset();
    lineRootSig_.Reset();
    traditionalWireframePso_.Reset();
    traditionalSolidPso_.Reset();
    traditionalRootSig_.Reset();
    commandSignature_.Reset();
    meshWireframePso_.Reset();
    meshSolidPso_.Reset();
    meshRootSig_.Reset();
    finalizeIndirectPso_.Reset();
    cullPso_.Reset();
    cullRootSig_.Reset();

    memoryCache_.clear();
}

bool MeshletLodSample::CheckMeshShaderSupport(GfxContext& gfx) {
    D3D12_FEATURE_DATA_D3D12_OPTIONS7 options7{};
    if (FAILED(gfx.Device()->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS7, &options7, sizeof(options7)))) {
        meshShaderSupported_ = false;
        supportMessage_ = "Adapter does not support D3D12_FEATURE_D3D12_OPTIONS7.";
        std::fprintf(stderr, "[MeshletLodSample] %s\n", supportMessage_.c_str());
        return false;
    }

    if (options7.MeshShaderTier < D3D12_MESH_SHADER_TIER_1) {
        meshShaderSupported_ = false;
        supportMessage_ = "Adapter '" + gfx.AdapterName() + "' reports MeshShaderTier = NOT_SUPPORTED.";
        std::fprintf(stderr, "[MeshletLodSample] %s\n", supportMessage_.c_str());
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

bool MeshletLodSample::BuildPipelines(GfxContext& gfx) {
    ShaderCompiler compiler;

    // 1. Compute culling shaders (cs_6_5)
    ShaderCompileDesc csDesc{};
    csDesc.sourcePath = "meshlet_lod/meshlet_lod_cull.hlsl";
    csDesc.entryPoint = "CSMain";
    csDesc.targetProfile = "cs_6_5";
    const ShaderCompileResult csRes = compiler.CompileFromFile(csDesc);
    if (!csRes.success) {
        shaderError_ = csRes.errorMessage;
        return false;
    }

    ShaderCompileDesc finalizeCsDesc{};
    finalizeCsDesc.sourcePath = "meshlet_lod/meshlet_lod_cull.hlsl";
    finalizeCsDesc.entryPoint = "CSFinalizeIndirectArgs";
    finalizeCsDesc.targetProfile = "cs_6_5";
    const ShaderCompileResult finalizeCsRes = compiler.CompileFromFile(finalizeCsDesc);
    if (!finalizeCsRes.success) {
        shaderError_ = finalizeCsRes.errorMessage;
        return false;
    }

    // 2. Mesh render shaders (ms_6_5, ps_6_5)
    ShaderCompileDesc msDesc{};
    msDesc.sourcePath = "meshlet_lod/meshlet_lod_render.hlsl";
    msDesc.entryPoint = "MSMain";
    msDesc.targetProfile = "ms_6_5";
    const ShaderCompileResult msRes = compiler.CompileFromFile(msDesc);
    if (!msRes.success) {
        shaderError_ = msRes.errorMessage;
        return false;
    }

    ShaderCompileDesc psDesc{};
    psDesc.sourcePath = "meshlet_lod/meshlet_lod_render.hlsl";
    psDesc.entryPoint = "PSMain";
    psDesc.targetProfile = "ps_6_5";
    const ShaderCompileResult psRes = compiler.CompileFromFile(psDesc);
    if (!psRes.success) {
        shaderError_ = psRes.errorMessage;
        return false;
    }

    // Compute Root Signature: b0 (CBV), t0..t2 (SRVs), u0..u2 (UAVs)
    D3D12_ROOT_PARAMETER cullParams[7]{};
    cullParams[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
    cullParams[0].Descriptor.ShaderRegister = 0;
    cullParams[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

    for (UINT i = 0; i < 3; ++i) {
        cullParams[1 + i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
        cullParams[1 + i].Descriptor.ShaderRegister = i;
        cullParams[1 + i].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
    }
    for (UINT i = 0; i < 3; ++i) {
        cullParams[4 + i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
        cullParams[4 + i].Descriptor.ShaderRegister = i;
        cullParams[4 + i].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
    }

    D3D12_ROOT_SIGNATURE_DESC cullRsDesc{};
    cullRsDesc.NumParameters = _countof(cullParams);
    cullRsDesc.pParameters = cullParams;

    ComPtr<ID3DBlob> sigBlob;
    ComPtr<ID3DBlob> errBlob;
    HRESULT hr = D3D12SerializeRootSignature(&cullRsDesc, D3D_ROOT_SIGNATURE_VERSION_1, &sigBlob, &errBlob);
    if (FAILED(hr) || !sigBlob) {
        shaderError_ = errBlob
            ? std::string(static_cast<const char*>(errBlob->GetBufferPointer()), errBlob->GetBufferSize())
            : "D3D12SerializeRootSignature failed (compute cull).";
        return false;
    }

    ComPtr<ID3D12RootSignature> newCullRootSig;
    if (FAILED(gfx.Device()->CreateRootSignature(0, sigBlob->GetBufferPointer(), sigBlob->GetBufferSize(),
            IID_PPV_ARGS(&newCullRootSig)))) {
        shaderError_ = "CreateRootSignature failed (compute cull).";
        return false;
    }

    D3D12_COMPUTE_PIPELINE_STATE_DESC computePsoDesc{};
    computePsoDesc.pRootSignature = newCullRootSig.Get();
    computePsoDesc.CS = { csRes.bytecode->GetBufferPointer(), csRes.bytecode->GetBufferSize() };
    ComPtr<ID3D12PipelineState> newCullPso;
    if (FAILED(gfx.Device()->CreateComputePipelineState(&computePsoDesc, IID_PPV_ARGS(&newCullPso)))) {
        shaderError_ = "CreateComputePipelineState failed (meshlet_lod_cull).";
        return false;
    }

    computePsoDesc.CS = { finalizeCsRes.bytecode->GetBufferPointer(), finalizeCsRes.bytecode->GetBufferSize() };
    ComPtr<ID3D12PipelineState> newFinalizePso;
    if (FAILED(gfx.Device()->CreateComputePipelineState(&computePsoDesc, IID_PPV_ARGS(&newFinalizePso)))) {
        shaderError_ = "CreateComputePipelineState failed (CSFinalizeIndirectArgs).";
        return false;
    }

    // Mesh Render Root Signature: b0 (CBV), t0..t6 (SRVs)
    D3D12_ROOT_PARAMETER meshParams[8]{};
    meshParams[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
    meshParams[0].Descriptor.ShaderRegister = 0;
    meshParams[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

    for (UINT i = 0; i < 7; ++i) {
        meshParams[1 + i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
        meshParams[1 + i].Descriptor.ShaderRegister = i;
        meshParams[1 + i].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
    }

    D3D12_ROOT_SIGNATURE_DESC meshRsDesc{};
    meshRsDesc.NumParameters = _countof(meshParams);
    meshRsDesc.pParameters = meshParams;

    sigBlob.Reset();
    errBlob.Reset();
    hr = D3D12SerializeRootSignature(&meshRsDesc, D3D_ROOT_SIGNATURE_VERSION_1, &sigBlob, &errBlob);
    if (FAILED(hr) || !sigBlob) {
        shaderError_ = errBlob
            ? std::string(static_cast<const char*>(errBlob->GetBufferPointer()), errBlob->GetBufferSize())
            : "D3D12SerializeRootSignature failed (mesh render).";
        return false;
    }

    ComPtr<ID3D12RootSignature> newMeshRootSig;
    if (FAILED(gfx.Device()->CreateRootSignature(0, sigBlob->GetBufferPointer(), sigBlob->GetBufferSize(),
            IID_PPV_ARGS(&newMeshRootSig)))) {
        shaderError_ = "CreateRootSignature failed (mesh render).";
        return false;
    }

    ComPtr<ID3D12Device2> device2;
    if (FAILED(gfx.Device()->QueryInterface(IID_PPV_ARGS(&device2))) || !device2) {
        shaderError_ = "QueryInterface(ID3D12Device2) failed.";
        return false;
    }

    auto makeStream = [&](D3D12_FILL_MODE fillMode, D3D12_CULL_MODE cullMode) {
        MeshRenderPsoStream stream{};
        stream.rootSignature.value = newMeshRootSig.Get();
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

    MeshRenderPsoStream solidStream = makeStream(D3D12_FILL_MODE_SOLID, D3D12_CULL_MODE_BACK);
    D3D12_PIPELINE_STATE_STREAM_DESC solidDesc{ sizeof(solidStream), &solidStream };
    ComPtr<ID3D12PipelineState> newSolidPso;
    if (FAILED(device2->CreatePipelineState(&solidDesc, IID_PPV_ARGS(&newSolidPso)))) {
        shaderError_ = "CreatePipelineState (Solid Mesh Shader) failed.";
        return false;
    }

    MeshRenderPsoStream wireStream = makeStream(D3D12_FILL_MODE_WIREFRAME, D3D12_CULL_MODE_NONE);
    D3D12_PIPELINE_STATE_STREAM_DESC wireDesc{ sizeof(wireStream), &wireStream };
    ComPtr<ID3D12PipelineState> newWirePso;
    if (FAILED(device2->CreatePipelineState(&wireDesc, IID_PPV_ARGS(&newWirePso)))) {
        shaderError_ = "CreatePipelineState (Wireframe Mesh Shader) failed.";
        return false;
    }

    if (!commandSignature_) {
        D3D12_INDIRECT_ARGUMENT_DESC argDesc{};
        argDesc.Type = D3D12_INDIRECT_ARGUMENT_TYPE_DISPATCH_MESH;

        D3D12_COMMAND_SIGNATURE_DESC sigDesc{};
        sigDesc.ByteStride = sizeof(D3D12_DISPATCH_MESH_ARGUMENTS);
        sigDesc.NumArgumentDescs = 1;
        sigDesc.pArgumentDescs = &argDesc;

        if (FAILED(gfx.Device()->CreateCommandSignature(&sigDesc, nullptr, IID_PPV_ARGS(&commandSignature_)))) {
            shaderError_ = "CreateCommandSignature(DISPATCH_MESH) failed.";
            return false;
        }
    }

    cullRootSig_ = std::move(newCullRootSig);
    cullPso_ = std::move(newCullPso);
    finalizeIndirectPso_ = std::move(newFinalizePso);
    meshRootSig_ = std::move(newMeshRootSig);
    meshSolidPso_ = std::move(newSolidPso);
    meshWireframePso_ = std::move(newWirePso);
    shaderError_.clear();
    return true;
}

bool MeshletLodSample::BuildTraditionalPipelines(GfxContext& gfx) {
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

bool MeshletLodSample::BuildFrustumLinePipeline(GfxContext& gfx) {
    ShaderCompiler compiler;

    ShaderCompileDesc vsDesc{};
    vsDesc.sourcePath = "meshlet_lod/frustum_lines.hlsl";
    vsDesc.entryPoint = "VSMain";
    vsDesc.targetProfile = "vs_6_0";
    const ShaderCompileResult vsRes = compiler.CompileFromFile(vsDesc);
    if (!vsRes.success) {
        return false;
    }

    ShaderCompileDesc psDesc{};
    psDesc.sourcePath = "meshlet_lod/frustum_lines.hlsl";
    psDesc.entryPoint = "PSMain";
    psDesc.targetProfile = "ps_6_0";
    const ShaderCompileResult psRes = compiler.CompileFromFile(psDesc);
    if (!psRes.success) {
        return false;
    }

    D3D12_ROOT_PARAMETER rootParam{};
    rootParam.ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    rootParam.Constants.ShaderRegister = 0;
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

bool MeshletLodSample::CreateDepthResources(GfxContext& gfx, uint32_t width, uint32_t height) {
    if (width == 0 || height == 0) {
        return true;
    }

    if (!dsvHeap_) {
        D3D12_DESCRIPTOR_HEAP_DESC heapDesc{};
        heapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
        heapDesc.NumDescriptors = 1;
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

bool MeshletLodSample::CreateFrameAndStatsResources(GfxContext& gfx) {
    D3D12_HEAP_PROPERTIES uploadHeap{};
    uploadHeap.Type = D3D12_HEAP_TYPE_UPLOAD;

    D3D12_HEAP_PROPERTIES defaultHeap{};
    defaultHeap.Type = D3D12_HEAP_TYPE_DEFAULT;

    D3D12_HEAP_PROPERTIES readbackHeap{};
    readbackHeap.Type = D3D12_HEAP_TYPE_READBACK;

    D3D12_RESOURCE_DESC baseDesc{};
    baseDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    baseDesc.Height = 1;
    baseDesc.DepthOrArraySize = 1;
    baseDesc.MipLevels = 1;
    baseDesc.SampleDesc.Count = 1;
    baseDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

    D3D12_RESOURCE_DESC cbDesc = baseDesc;
    cbDesc.Width = kLodSceneCbAlignedSize;

    D3D12_RESOURCE_DESC tradCbDesc = baseDesc;
    tradCbDesc.Width = kTraditionalCbAlignedSize;

    D3D12_RESOURCE_DESC lineVbDesc = baseDesc;
    lineVbDesc.Width = kFrustumLineVertexCount * sizeof(XMFLOAT3);

    D3D12_RESOURCE_DESC statsRbDesc = baseDesc;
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

    D3D12_RESOURCE_DESC indirectDesc = baseDesc;
    indirectDesc.Width = 16;
    indirectDesc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    if (FAILED(gfx.Device()->CreateCommittedResource(
            &defaultHeap, D3D12_HEAP_FLAG_NONE, &indirectDesc,
            D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
            IID_PPV_ARGS(&indirectArgsBuffer_)))) {
        return false;
    }
    indirectArgsState_ = D3D12_RESOURCE_STATE_COPY_DEST;

    D3D12_RESOURCE_DESC indirectResetDesc = baseDesc;
    indirectResetDesc.Width = 16;
    if (FAILED(gfx.Device()->CreateCommittedResource(
            &uploadHeap, D3D12_HEAP_FLAG_NONE, &indirectResetDesc,
            D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
            IID_PPV_ARGS(&indirectResetUploadBuffer_)))) {
        return false;
    }
    {
        void* mapped = nullptr;
        const D3D12_RANGE emptyRead{ 0, 0 };
        if (FAILED(indirectResetUploadBuffer_->Map(0, &emptyRead, &mapped)) || !mapped) {
            return false;
        }
        const uint32_t resetArgs[4] = { 0u, 1u, 1u, 0u };
        std::memcpy(mapped, resetArgs, sizeof(resetArgs));
        indirectResetUploadBuffer_->Unmap(0, nullptr);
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
    {
        void* mapped = nullptr;
        const D3D12_RANGE emptyRead{ 0, 0 };
        if (FAILED(statsZeroUploadBuffer_->Map(0, &emptyRead, &mapped)) || !mapped) {
            return false;
        }
        std::memset(mapped, 0, static_cast<size_t>(kStatsByteSize));
        statsZeroUploadBuffer_->Unmap(0, nullptr);
    }

    return true;
}

bool MeshletLodSample::SetGridConfig(GfxContext& gfx, uint32_t gridSize, float spacing) {
    gridSize_ = static_cast<int>(std::clamp(gridSize, kMinGridSize, kMaxGridSize));
    gridSpacing_ = std::clamp(spacing, kMinGridSpacing, kMaxGridSpacing);
    return RebuildInstanceAndVisibilityBuffers(gfx, true);
}

bool MeshletLodSample::RebuildInstanceAndVisibilityBuffers(GfxContext& gfx, bool updateCameraClipPlanes) {
    const GridLayoutResult grid = BuildGridInstances(
        static_cast<uint32_t>(gridSize_),
        gridSpacing_,
        activeBoundsCenter_,
        activeBoundsRadius_
    );

    gfx.WaitForGpuIdle();

    if (!CreateDefaultBufferWithUpload(gfx, grid.instances.data(),
            grid.instances.size() * sizeof(GpuInstanceData),
            D3D12_RESOURCE_STATE_GENERIC_READ, instanceBuffer_)) {
        return false;
    }

    instanceCount_ = static_cast<uint32_t>(grid.instances.size());
    gridBoundsCenter_ = grid.boundsCenter;
    gridBoundsRadius_ = grid.boundsRadius;

    const uint64_t desiredVisible = std::clamp<uint64_t>(
        static_cast<uint64_t>(totalClusters_) * instanceCount_,
        1ull,
        static_cast<uint64_t>(kMaxVisibleClustersCap)
    );
    const uint32_t targetMaxVisible = static_cast<uint32_t>(desiredVisible);

    if (!visibleClustersBuffer_ || targetMaxVisible != maxVisibleClusters_) {
        visibleClustersBuffer_.Reset();
        D3D12_HEAP_PROPERTIES defaultHeap{};
        defaultHeap.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC visDesc{};
        visDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        visDesc.Width = static_cast<UINT64>(targetMaxVisible) * 8ull; // sizeof(VisibleClusterItem) == 8
        visDesc.Height = 1;
        visDesc.DepthOrArraySize = 1;
        visDesc.MipLevels = 1;
        visDesc.SampleDesc.Count = 1;
        visDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        visDesc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;

        if (FAILED(gfx.Device()->CreateCommittedResource(
                &defaultHeap,
                D3D12_HEAP_FLAG_NONE,
                &visDesc,
                D3D12_RESOURCE_STATE_COMMON,
                nullptr,
                IID_PPV_ARGS(&visibleClustersBuffer_)))) {
            return false;
        }
        visibleClustersState_ = D3D12_RESOURCE_STATE_COMMON;
        maxVisibleClusters_ = targetMaxVisible;
    }

    if (updateCameraClipPlanes) {
        const float minFar = std::max(50.0f, gridBoundsRadius_ * 120.0f);
        if (camera_.FarZ() < minFar) {
            camera_.SetClipPlanes(camera_.NearZ(), minFar);
        }
    }

    statsRecorded_.fill(false);
    statsCutClusters_ = 0;
    statsVisibleClusters_ = 0;
    statsVisibleTriangles_ = 0;
    statsFrustumCulled_ = 0;
    statsBackfaceCulled_ = 0;
    statsOverflowClusters_ = 0;
    statsInstancesCulled_ = 0;
    statsLodClusters_.fill(0);
    statsLodTriangles_.fill(0);

    gpuProfiler_.ResetHistory();
    abBenchmark_.ClearSnapshots();
    liveSnapshot_ = {};
    return true;
}

bool MeshletLodSample::LoadProceduralIcosphere(GfxContext& gfx, uint32_t subdivisions, bool resetCamera) {
    const std::string key = "procedural:icosphere:" + std::to_string(subdivisions);
    auto it = memoryCache_.find(key);
    if (it == memoryCache_.end()) {
        const MeshData mesh = MeshLoader::GenerateIcosphere(subdivisions);
        CachedModelEntry entry{};
        entry.lodData = ClusterLodBuilder::Build(mesh);
        entry.boundsCenter = mesh.boundsCenter;
        entry.boundsRadius = mesh.boundsRadius;
        entry.label = mesh.sourceLabel;
        it = memoryCache_.emplace(key, std::move(entry)).first;
    }

    const CachedModelEntry& cached = it->second;
    if (!UploadClusterLodToGpu(gfx, cached.lodData)) {
        modelError_ = "Failed to upload procedural icosphere Cluster LOD buffers.";
        return false;
    }

    usingExternalModel_ = false;
    activeExternalPath_.clear();
    activeModelLabel_ = cached.label;
    activeBoundsCenter_ = cached.boundsCenter;
    activeBoundsRadius_ = cached.boundsRadius;
    dagBuildMs_ = cached.lodData.buildTimeMs;
    loadedFromDiskCache_ = false;
    buildThreadsUsed_ = cached.lodData.workerThreadsUsed;
    modelError_.clear();

    if (!RebuildInstanceAndVisibilityBuffers(gfx, true)) {
        modelError_ = "Failed to allocate grid instance/visibility buffers.";
        return false;
    }

    if (resetCamera) {
        camera_.FrameBounds(gridBoundsCenter_, gridBoundsRadius_);
        SnapFrozenCamera();
    }
    return true;
}

bool MeshletLodSample::LoadExternalModel(
    GfxContext& gfx,
    const std::filesystem::path& path,
    bool resetCamera,
    bool bypassDiskCache) {
    std::error_code ec;
    const std::filesystem::path canonical = std::filesystem::weakly_canonical(path, ec);
    const std::string key = "file:" + (ec ? path.string() : canonical.string());

    const uint64_t fileSize = std::filesystem::file_size(path, ec);
    if (ec) {
        modelError_ = "Model file not found: " + path.string();
        return false;
    }
    const auto fileTime = std::filesystem::last_write_time(path, ec);
    const bool hasTime = !ec;
    const int64_t mtimeTicks = hasTime ? fileTime.time_since_epoch().count() : 0;

    auto it = memoryCache_.find(key);
    const bool memHit = !bypassDiskCache &&
        (it != memoryCache_.end()) &&
        (!hasTime || (it->second.hasFileTime && it->second.fileTime == fileTime));

    if (!memHit) {
        CachedModelEntry entry{};
        entry.fileTime = fileTime;
        entry.hasFileTime = hasTime;
        entry.boundsCenter = { 0.0f, 0.0f, 0.0f };
        entry.boundsRadius = 1.0f;
        entry.label = path.filename().string();

        const std::filesystem::path cachePath = ClusterLodBuilder::MakeCachePath(path);
        const bool diskHit = !bypassDiskCache &&
            ClusterLodBuilder::TryLoadCache(cachePath, fileSize, mtimeTicks, entry.lodData);

        if (!diskHit) {
            MeshData mesh{};
            std::string loadErr;
            if (!MeshLoader::LoadFromFile(path, mesh, true, &loadErr)) {
                modelError_ = loadErr;
                return false;
            }
            entry.lodData = ClusterLodBuilder::Build(mesh);
            if (entry.lodData.clusters.empty()) {
                modelError_ = "ClusterLodBuilder produced 0 clusters for: " + path.string();
                return false;
            }
            entry.boundsCenter = mesh.boundsCenter;
            entry.boundsRadius = mesh.boundsRadius;
            entry.label = mesh.sourceLabel;
            ClusterLodBuilder::SaveCache(cachePath, fileSize, mtimeTicks, entry.lodData);
        }

        it = memoryCache_.insert_or_assign(key, std::move(entry)).first;
    }

    const CachedModelEntry& cached = it->second;
    if (!UploadClusterLodToGpu(gfx, cached.lodData)) {
        modelError_ = "Failed to upload external Cluster LOD buffers to GPU.";
        return false;
    }

    usingExternalModel_ = true;
    activeExternalPath_ = path;
    activeModelLabel_ = cached.label;
    activeBoundsCenter_ = cached.boundsCenter;
    activeBoundsRadius_ = cached.boundsRadius;
    dagBuildMs_ = cached.lodData.buildTimeMs;
    loadedFromDiskCache_ = cached.lodData.loadedFromCache;
    buildThreadsUsed_ = cached.lodData.workerThreadsUsed;
    modelError_.clear();

    if (!RebuildInstanceAndVisibilityBuffers(gfx, true)) {
        modelError_ = "Failed to allocate grid instance/visibility buffers.";
        return false;
    }

    if (resetCamera) {
        camera_.FrameBounds(gridBoundsCenter_, gridBoundsRadius_);
        SnapFrozenCamera();
    }
    return true;
}

bool MeshletLodSample::UploadClusterLodToGpu(GfxContext& gfx, const ClusterLodData& data) {
    if (data.vertices.empty() || data.indices.empty() || data.clusters.empty() ||
        data.cullData.empty() || data.meshletVertices.empty() || data.packedTriangles.empty()) {
        return false;
    }

    gfx.WaitForGpuIdle();

    if (!CreateDefaultBufferWithUpload(gfx, data.vertices.data(),
            data.vertices.size() * sizeof(LodGpuVertex),
            D3D12_RESOURCE_STATE_GENERIC_READ, vertexBuffer_)) {
        return false;
    }
    if (!CreateDefaultBufferWithUpload(gfx, data.indices.data(),
            data.indices.size() * sizeof(uint32_t),
            D3D12_RESOURCE_STATE_GENERIC_READ, indexBuffer_)) {
        return false;
    }
    if (!CreateDefaultBufferWithUpload(gfx, data.clusters.data(),
            data.clusters.size() * sizeof(LodGpuCluster),
            D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, clusterBuffer_)) {
        return false;
    }
    if (!CreateDefaultBufferWithUpload(gfx, data.cullData.data(),
            data.cullData.size() * sizeof(LodGpuClusterCullData),
            D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, cullDataBuffer_)) {
        return false;
    }
    if (!CreateDefaultBufferWithUpload(gfx, data.meshletVertices.data(),
            data.meshletVertices.size() * sizeof(uint32_t),
            D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, meshletVertexBuffer_)) {
        return false;
    }
    if (!CreateDefaultBufferWithUpload(gfx, data.packedTriangles.data(),
            data.packedTriangles.size() * sizeof(uint32_t),
            D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, packedTriangleBuffer_)) {
        return false;
    }

    visibleClustersBuffer_.Reset();

    originalTriangles_ = data.originalTriangleCount;
    originalIndexCount_ = static_cast<uint32_t>(data.indices.size());
    totalVertices_ = static_cast<uint32_t>(data.vertices.size());
    totalClusters_ = static_cast<uint32_t>(data.clusters.size());
    maxLodLevel_ = data.maxLodLevel;
    totalClustersPerLod_ = data.clustersPerLod;
    totalTrianglesPerLod_ = data.trianglesPerLod;
    forcedLodLevel_ = std::min(forcedLodLevel_, static_cast<int>(maxLodLevel_));

    statsRecorded_.fill(false);
    statsCutClusters_ = 0;
    statsVisibleClusters_ = 0;
    statsVisibleTriangles_ = 0;
    statsFrustumCulled_ = 0;
    statsBackfaceCulled_ = 0;
    statsOverflowClusters_ = 0;
    statsInstancesCulled_ = 0;
    statsLodClusters_.fill(0);
    statsLodTriangles_.fill(0);

    gpuProfiler_.ResetHistory();
    abBenchmark_.ClearSnapshots();
    liveSnapshot_ = {};
    return true;
}

void MeshletLodSample::RefreshExternalModelList() {
    externalModelPaths_ = MeshLoader::ScanExternalModels();
    if (externalModelPaths_.empty()) {
        selectedExternalIndex_ = -1;
    } else if (selectedExternalIndex_ >= static_cast<int>(externalModelPaths_.size())) {
        selectedExternalIndex_ = 0;
    }
}

void MeshletLodSample::SetRenderPath(RenderPath path) {
    if (path == RenderPath::ClusterLod && !meshShaderSupported_) {
        return;
    }
    if (path == renderPath_) {
        return;
    }

    if (liveSnapshot_.valid) {
        if (renderPath_ == RenderPath::ClusterLod) {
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

GpuPathSnapshot MeshletLodSample::BuildLiveSnapshot() const {
    const GpuPassMetrics& m0 = gpuProfiler_.Metrics(0);
    const GpuPassMetrics& m1 = gpuProfiler_.Metrics(1);

    GpuPathSnapshot s{};
    s.cameraHash = ComputeCameraPoseHash(camera_.Position(), camera_.Forward());

    if (renderPath_ == RenderPath::ClusterLod) {
        s.valid = m1.valid;
        s.gpuLastMs = m0.lastMs + m1.lastMs;
        s.gpuSubPass0Ms = m0.avgMs;
        s.gpuSubPass1Ms = m1.avgMs;
        s.gpuTotalMs = m0.avgMs + m1.avgMs;
        s.csInvocations = m0.csInvocations;
        s.cInvocations = m1.cInvocations;
        s.cPrimitives = m1.cPrimitives;
        s.msInvocations = m1.msInvocations;
        s.psInvocations = m1.psInvocations;
        if (gpuProfiler_.IsMeshShaderStatsSupported()) {
            s.emittedPrimitives = m1.msPrimitives;
            s.emittedFromShaderFallback = false;
        } else {
            s.emittedPrimitives = statsVisibleTriangles_;
            s.emittedFromShaderFallback = true;
        }
    } else {
        s.valid = m1.valid;
        s.gpuLastMs = m1.lastMs;
        s.gpuSubPass0Ms = 0.0;
        s.gpuSubPass1Ms = m1.avgMs;
        s.gpuTotalMs = m1.avgMs;
        s.cInvocations = m1.cInvocations;
        s.cPrimitives = m1.cPrimitives;
        s.vsInvocations = m1.vsInvocations;
        s.psInvocations = m1.psInvocations;
        s.emittedPrimitives = m1.iaPrimitives;
        s.emittedFromShaderFallback = false;
    }
    return s;
}

void MeshletLodSample::SnapFrozenCamera() {
    frozenCameraPos_ = camera_.Position();
    frozenCotHalfFovY_ = 1.0f / std::tan(camera_.FovYRadians() * 0.5f);
    frozenNearZ_ = camera_.NearZ();
    frozenFrustum_ = camera_.ExtractFrustum();
}

void MeshletLodSample::OnResize(GfxContext& gfx, uint32_t width, uint32_t height) {
    CreateDepthResources(gfx, width, height);
    if (height > 0) {
        camera_.SetAspectRatio(static_cast<float>(width) / static_cast<float>(height));
    }
}

void MeshletLodSample::OnUpdate(const FrameContext& frame) {
    if (!abBenchmark_.IsRunning()) {
        camera_.UpdateFromImGui(frame.deltaSeconds, frame.width, frame.height);
    }

    if (renderPath_ == RenderPath::ClusterLod &&
        ImGui::GetCurrentContext() != nullptr &&
        !ImGui::GetIO().WantCaptureKeyboard) {
        if (ImGui::IsKeyPressed(ImGuiKey_F, false)) {
            freezeLodCamera_ = !freezeLodCamera_;
            if (freezeLodCamera_) {
                SnapFrozenCamera();
            }
        }
    }
}

void MeshletLodSample::OnRender(GfxContext& /*gfx*/, const FrameContext& frame) {
    const uint32_t fi = frame.frameIndex % GfxContext::kBackBufferCount;

    // 1. Resolve completed GPU profiler timestamp & pipeline statistics (zero CPU stall).
    gpuProfiler_.ResolveCompletedFrame(fi);

    // 2. Read completed GPU culling + LOD breakdown stats from previous slot submission.
    if (statsRecorded_[fi] && statsReadbackBuffers_[fi]) {
        const D3D12_RANGE readRange{ 0, static_cast<SIZE_T>(kStatsByteSize) };
        void* mapped = nullptr;
        if (SUCCEEDED(statsReadbackBuffers_[fi]->Map(0, &readRange, &mapped)) && mapped) {
            const auto* s = static_cast<const uint32_t*>(mapped);
            statsCutClusters_ = s[0];
            statsVisibleClusters_ = s[1];
            statsVisibleTriangles_ = s[2];
            statsFrustumCulled_ = s[3];
            statsBackfaceCulled_ = s[4];
            for (uint32_t l = 0; l < kMaxLodLevels; ++l) {
                statsLodClusters_[l] = s[5 + l];
                statsLodTriangles_[l] = s[21 + l];
            }
            statsOverflowClusters_ = s[37];
            statsInstancesCulled_ = s[38];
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
        if (renderPath_ == RenderPath::ClusterLod) {
            abBenchmark_.snapshotA = liveSnapshot_;
        } else {
            abBenchmark_.snapshotB = liveSnapshot_;
        }
    }

    const XMMATRIX viewProj = camera_.ViewProjectionMatrix();
    const XMFLOAT3 camPos = camera_.Position();

    if (renderPath_ == RenderPath::ClusterLod && meshShaderSupported_) {
        const XMFLOAT3 evalCamPos = freezeLodCamera_ ? frozenCameraPos_ : camPos;
        const FrustumData evalFrustum = freezeLodCamera_ ? frozenFrustum_ : camera_.ExtractFrustum();
        const float evalCotHalfFovY = freezeLodCamera_
            ? frozenCotHalfFovY_
            : (1.0f / std::tan(camera_.FovYRadians() * 0.5f));
        const float evalNearZ = freezeLodCamera_ ? frozenNearZ_ : camera_.NearZ();

        {
            LodSceneConstantsGpu cb{};
            XMStoreFloat4x4(&cb.viewProj, viewProj);
            cb.cameraPos = { camPos.x, camPos.y, camPos.z, 1.0f };
            cb.cullCameraPos = { evalCamPos.x, evalCamPos.y, evalCamPos.z, 1.0f };
            for (size_t p = 0; p < 6; ++p) {
                cb.cullFrustumPlanes[p] = evalFrustum.planes[p];
            }
            cb.cotHalfFovY = evalCotHalfFovY;
            cb.nearZ = evalNearZ;
            cb.screenHeight = static_cast<float>(std::max<uint32_t>(1, frame.height));
            cb.errorThresholdPx = errorThresholdPx_;
            cb.totalClusterCount = totalClusters_;
            cb.instanceCount = instanceCount_;
            cb.maxLodLevel = maxLodLevel_;
            cb.forceLodLevel = forceLodEnabled_ ? forcedLodLevel_ : -1;
            cb.vizMode = static_cast<uint32_t>(vizMode_);
            cb.enableFrustumCull = enableFrustumCull_ ? 1u : 0u;
            cb.enableBackfaceCull = enableBackfaceCull_ ? 1u : 0u;
            cb.wireframeColorMode = static_cast<uint32_t>(wireframeColorMode_);
            cb.maxVisibleClusters = maxVisibleClusters_;

            void* mapped = nullptr;
            const D3D12_RANGE emptyRead{ 0, 0 };
            if (SUCCEEDED(sceneConstantBuffers_[fi]->Map(0, &emptyRead, &mapped)) && mapped) {
                std::memcpy(mapped, &cb, sizeof(cb));
                sceneConstantBuffers_[fi]->Unmap(0, nullptr);
            }
        }

        auto transition = [&](ID3D12Resource* res, D3D12_RESOURCE_STATES& state, D3D12_RESOURCE_STATES target) {
            if (state == target) {
                return;
            }
            D3D12_RESOURCE_BARRIER b{};
            b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            b.Transition.pResource = res;
            b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            b.Transition.StateBefore = state;
            b.Transition.StateAfter = target;
            frame.cmdList->ResourceBarrier(1, &b);
            state = target;
        };

        transition(indirectArgsBuffer_.Get(), indirectArgsState_, D3D12_RESOURCE_STATE_COPY_DEST);
        transition(statsBuffer_.Get(), statsBufferState_, D3D12_RESOURCE_STATE_COPY_DEST);

        frame.cmdList->CopyBufferRegion(indirectArgsBuffer_.Get(), 0, indirectResetUploadBuffer_.Get(), 0, 16);
        frame.cmdList->CopyBufferRegion(statsBuffer_.Get(), 0, statsZeroUploadBuffer_.Get(), 0, kStatsByteSize);

        transition(indirectArgsBuffer_.Get(), indirectArgsState_, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        transition(statsBuffer_.Get(), statsBufferState_, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        if (visibleClustersBuffer_) {
            transition(visibleClustersBuffer_.Get(), visibleClustersState_, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        }

        if (totalClusters_ > 0 && instanceCount_ > 0 && instanceBuffer_ && visibleClustersBuffer_) {
            gpuProfiler_.BeginPass(frame.cmdList, fi, 0);

            frame.cmdList->SetComputeRootSignature(cullRootSig_.Get());
            frame.cmdList->SetPipelineState(cullPso_.Get());
            frame.cmdList->SetComputeRootConstantBufferView(0, sceneConstantBuffers_[fi]->GetGPUVirtualAddress());
            frame.cmdList->SetComputeRootShaderResourceView(1, clusterBuffer_->GetGPUVirtualAddress());
            frame.cmdList->SetComputeRootShaderResourceView(2, cullDataBuffer_->GetGPUVirtualAddress());
            frame.cmdList->SetComputeRootShaderResourceView(3, instanceBuffer_->GetGPUVirtualAddress());
            frame.cmdList->SetComputeRootUnorderedAccessView(4, visibleClustersBuffer_->GetGPUVirtualAddress());
            frame.cmdList->SetComputeRootUnorderedAccessView(5, indirectArgsBuffer_->GetGPUVirtualAddress());
            frame.cmdList->SetComputeRootUnorderedAccessView(6, statsBuffer_->GetGPUVirtualAddress());

            const UINT csGroupsX = (totalClusters_ + 63u) / 64u;
            frame.cmdList->Dispatch(csGroupsX, instanceCount_, 1);

            D3D12_RESOURCE_BARRIER uavBarriers[2]{};
            uavBarriers[0].Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
            uavBarriers[0].UAV.pResource = indirectArgsBuffer_.Get();
            uavBarriers[1].Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
            uavBarriers[1].UAV.pResource = statsBuffer_.Get();
            frame.cmdList->ResourceBarrier(2, uavBarriers);

            frame.cmdList->SetPipelineState(finalizeIndirectPso_.Get());
            frame.cmdList->Dispatch(1, 1, 1);

            gpuProfiler_.EndPass(frame.cmdList, fi, 0);
        }

        transition(
            indirectArgsBuffer_.Get(),
            indirectArgsState_,
            D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE
        );
        if (visibleClustersBuffer_) {
            transition(visibleClustersBuffer_.Get(), visibleClustersState_, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        }
        transition(statsBuffer_.Get(), statsBufferState_, D3D12_RESOURCE_STATE_COPY_SOURCE);
        frame.cmdList->CopyBufferRegion(statsReadbackBuffers_[fi].Get(), 0, statsBuffer_.Get(), 0, kStatsByteSize);
        statsRecorded_[fi] = true;
    }

    // Render pass (shared Clear -> Viewport/RTV/DSV -> Pass 1 Render)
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

    if (renderPath_ == RenderPath::ClusterLod && meshShaderSupported_) {
        if (totalClusters_ > 0 && instanceCount_ > 0 && instanceBuffer_ &&
            visibleClustersBuffer_ && commandSignature_) {
            gpuProfiler_.BeginPass(frame.cmdList, fi, 1);

            ID3D12PipelineState* pso = (vizMode_ == VizMode::Wireframe)
                ? meshWireframePso_.Get()
                : meshSolidPso_.Get();
            frame.cmdList->SetGraphicsRootSignature(meshRootSig_.Get());
            frame.cmdList->SetPipelineState(pso);

            frame.cmdList->SetGraphicsRootConstantBufferView(0, sceneConstantBuffers_[fi]->GetGPUVirtualAddress());
            frame.cmdList->SetGraphicsRootShaderResourceView(1, vertexBuffer_->GetGPUVirtualAddress());
            frame.cmdList->SetGraphicsRootShaderResourceView(2, clusterBuffer_->GetGPUVirtualAddress());
            frame.cmdList->SetGraphicsRootShaderResourceView(3, meshletVertexBuffer_->GetGPUVirtualAddress());
            frame.cmdList->SetGraphicsRootShaderResourceView(4, packedTriangleBuffer_->GetGPUVirtualAddress());
            frame.cmdList->SetGraphicsRootShaderResourceView(5, visibleClustersBuffer_->GetGPUVirtualAddress());
            frame.cmdList->SetGraphicsRootShaderResourceView(6, instanceBuffer_->GetGPUVirtualAddress());
            frame.cmdList->SetGraphicsRootShaderResourceView(7, indirectArgsBuffer_->GetGPUVirtualAddress());

            frame.cmdList->ExecuteIndirect(
                commandSignature_.Get(),
                1,
                indirectArgsBuffer_.Get(),
                0,
                nullptr,
                0
            );

            gpuProfiler_.EndPass(frame.cmdList, fi, 1);
        }
    } else if (originalIndexCount_ > 0 && instanceCount_ > 0 && instanceBuffer_ &&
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
        vbv.SizeInBytes = totalVertices_ * sizeof(LodGpuVertex);
        vbv.StrideInBytes = sizeof(LodGpuVertex);

        D3D12_INDEX_BUFFER_VIEW ibv{};
        ibv.BufferLocation = indexBuffer_->GetGPUVirtualAddress();
        ibv.SizeInBytes = originalIndexCount_ * sizeof(uint32_t);
        ibv.Format = DXGI_FORMAT_R32_UINT;

        frame.cmdList->SetGraphicsRootSignature(traditionalRootSig_.Get());
        frame.cmdList->SetPipelineState(pso);
        frame.cmdList->SetGraphicsRootConstantBufferView(0, traditionalConstantBuffers_[fi]->GetGPUVirtualAddress());
        frame.cmdList->SetGraphicsRootShaderResourceView(1, instanceBuffer_->GetGPUVirtualAddress());
        frame.cmdList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        frame.cmdList->IASetVertexBuffers(0, 1, &vbv);
        frame.cmdList->IASetIndexBuffer(&ibv);

        gpuProfiler_.BeginPass(frame.cmdList, fi, 1);
        frame.cmdList->DrawIndexedInstanced(originalIndexCount_, instanceCount_, 0, 0, 0);
        gpuProfiler_.EndPass(frame.cmdList, fi, 1);
    }

    // 5. Frozen LOD & Culling Camera frustum wireframe overlay (outside profiled geometry pass).
    if (renderPath_ == RenderPath::ClusterLod && meshShaderSupported_ &&
        freezeLodCamera_ && showFrozenFrustum_ && lineRootSig_ && linePso_) {
        const auto& c = frozenFrustum_.corners;
        const XMFLOAT3 lineVerts[kFrustumLineVertexCount] = {
            c[0], c[1],  c[1], c[2],  c[2], c[3],  c[3], c[0],
            c[4], c[5],  c[5], c[6],  c[6], c[7],  c[7], c[4],
            c[0], c[4],  c[1], c[5],  c[2], c[6],  c[3], c[7],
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

void MeshletLodSample::OnGui(GfxContext& gfx) {
    const float em = ImGui::GetFontSize();
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(ImVec2(em * 0.75f, em * 4.6f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(em * 25.5f, 0.0f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSizeConstraints(
        ImVec2(em * 22.0f, 0.0f),
        ImVec2(em * 48.0f, std::max(em * 12.0f, viewport->WorkSize.y - em * 5.2f))
    );

    if (!ImGui::Begin("Meshlet LOD Controls")) {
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
        if (ImGui::RadioButton("Cluster LOD (Mesh Shader)", &pathIdx, 0)) {
            SetRenderPath(RenderPath::ClusterLod);
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(abBenchmark_.IsRunning());
        if (ImGui::RadioButton("Traditional (VS+IB)", &pathIdx, 1)) {
            SetRenderPath(RenderPath::Traditional);
        }
        ImGui::EndDisabled();
    }

    // 1. Visualization
    if (ImGui::CollapsingHeader("Visualization", ImGuiTreeNodeFlags_DefaultOpen)) {
        auto vizRadio = [&](const char* label, VizMode mode, bool clusterOnly) {
            const bool disabled = isTraditional && clusterOnly;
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
        vizRadio("LOD Level", VizMode::LodLevel, true);
        ImGui::SameLine();
        vizRadio("Meshlet ID", VizMode::MeshletId, true);
        ImGui::SameLine();
        vizRadio("LOD Group", VizMode::LodGroupId, true);

        if (isTraditional &&
            (vizMode_ == VizMode::LodLevel || vizMode_ == VizMode::MeshletId || vizMode_ == VizMode::LodGroupId)) {
            ImGui::TextColored(ImVec4(0.98f, 0.78f, 0.25f, 1.0f),
                "LOD/Meshlet modes require Cluster LOD -> rendering as Shaded.");
        }
        if (!isTraditional && vizMode_ == VizMode::Wireframe) {
            const char* wireModes[] = { "LOD Level", "Meshlet ID", "Solid Cyan" };
            ImGui::Combo("Wire Color", &wireframeColorMode_, wireModes, _countof(wireModes));
        }
    }

    // 2. Cluster LOD
    if (ImGui::CollapsingHeader("Cluster LOD", ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::BeginDisabled(isTraditional);
        ImGui::Checkbox("Force Fixed LOD", &forceLodEnabled_);
        if (forceLodEnabled_) {
            ImGui::SliderInt("LOD Level", &forcedLodLevel_, 0, static_cast<int>(maxLodLevel_));
        } else {
            ImGui::SliderFloat(
                "Error Threshold (px)",
                &errorThresholdPx_,
                0.25f,
                32.0f,
                "%.2f px",
                ImGuiSliderFlags_Logarithmic
            );
        }
        ImGui::EndDisabled();
        if (isTraditional) {
            const uint64_t sceneTris = static_cast<uint64_t>(originalTriangles_) * instanceCount_;
            ImGui::TextDisabled("Traditional (VS+IB) always draws full LOD0 (%llu tris).",
                static_cast<unsigned long long>(sceneTris));
        }
    }

    // 3. Culling & Freeze
    if (ImGui::CollapsingHeader("Culling & Freeze", ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::BeginDisabled(isTraditional);
        ImGui::Checkbox("Frustum Culling", &enableFrustumCull_);
        ImGui::SameLine();
        ImGui::Checkbox("Backface Cone Culling", &enableBackfaceCull_);

        if (ImGui::Checkbox("Freeze LOD & Culling Camera (F)", &freezeLodCamera_)) {
            if (freezeLodCamera_) {
                SnapFrozenCamera();
            }
        }
        if (freezeLodCamera_) {
            ImGui::SameLine();
            if (ImGui::SmallButton("Snap")) {
                SnapFrozenCamera();
            }
            ImGui::Checkbox("Show Frozen Frustum", &showFrozenFrustum_);
        }
        ImGui::EndDisabled();
    }

    // 4. Camera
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
            if (freezeLodCamera_) {
                SnapFrozenCamera();
            }
        }
    }

    // 4.5 Grid Instancing (N x N)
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
            if (freezeLodCamera_) {
                SnapFrozenCamera();
            }
        }
        if (gridChanged) {
            RebuildInstanceAndVisibilityBuffers(gfx, true);
        }
    }

    // 5. Model Source
    if (ImGui::CollapsingHeader("Model Source", ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::Text("Active: %s", activeModelLabel_.c_str());

        if (ImGui::SliderInt("Icosphere Subdiv", &pendingSubdiv_, 3, 6)) {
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
            ImGui::SameLine();
            if (ImGui::Button("Rebuild (Bypass Cache)")) {
                LoadExternalModel(gfx, activeExternalPath_, false, true);
            }
        }

        const std::string comboPreviewStr = (selectedExternalIndex_ >= 0 &&
            selectedExternalIndex_ < static_cast<int>(externalModelPaths_.size()))
            ? externalModelPaths_[static_cast<size_t>(selectedExternalIndex_)].filename().string()
            : std::string("(select from assets/external/)");

        ImGui::SetNextItemWidth(em * 16.0f);
        if (ImGui::BeginCombo("##ExternalModels", comboPreviewStr.c_str())) {
            if (externalModelPaths_.empty()) {
                ImGui::TextDisabled("No .glb/.gltf/.obj found in assets/external/");
            } else {
                for (int i = 0; i < static_cast<int>(externalModelPaths_.size()); ++i) {
                    const std::string name = externalModelPaths_[static_cast<size_t>(i)].filename().string();
                    const bool selected = (i == selectedExternalIndex_);
                    if (ImGui::Selectable(name.c_str(), selected)) {
                        selectedExternalIndex_ = i;
                        LoadExternalModel(gfx, externalModelPaths_[static_cast<size_t>(i)], true, false);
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

        ImGui::SetNextItemWidth(em * 16.0f);
        ImGui::InputTextWithHint("##CustomModelPath", "Path to .glb / .gltf / .obj...",
            customPathBuf_, sizeof(customPathBuf_));
        ImGui::SameLine();
        if (ImGui::Button("Load")) {
            if (customPathBuf_[0] != '\0') {
                LoadExternalModel(gfx, std::filesystem::path(customPathBuf_), true, false);
            }
        }

        if (!modelError_.empty()) {
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.45f, 0.45f, 1.0f));
            ImGui::TextWrapped("%s", modelError_.c_str());
            ImGui::PopStyleColor();
        }
    }

    // 6. Statistics, A/B Compare & Per-LOD Breakdown
    if (ImGui::CollapsingHeader("Statistics & A/B Compare", ImGuiTreeNodeFlags_DefaultOpen)) {
        const uint64_t totalSceneTris = static_cast<uint64_t>(originalTriangles_) * instanceCount_;
        const uint64_t drawnTris = (renderPath_ == RenderPath::ClusterLod)
            ? static_cast<uint64_t>(statsVisibleTriangles_)
            : totalSceneTris;
        const float triPct = (totalSceneTris > 0)
            ? (static_cast<float>(drawnTris) / static_cast<float>(totalSceneTris)) * 100.0f
            : 0.0f;

        ImGui::Text("Base Tris: %u  |  DAG Clusters: %u (LOD 0..%u)",
            originalTriangles_, totalClusters_, maxLodLevel_);
        ImGui::Text("Scene (%u inst): %llu Tris  |  Drawn: %llu (%.2f%%)",
            instanceCount_,
            static_cast<unsigned long long>(totalSceneTris),
            static_cast<unsigned long long>(drawnTris),
            triPct);
        if (loadedFromDiskCache_) {
            ImGui::TextDisabled("DAG loaded from disk cache (%s)",
                ClusterLodBuilder::MakeCachePath(activeExternalPath_).filename().string().c_str());
        } else {
            ImGui::TextDisabled("DAG build: %.1f ms (%u threads)", dagBuildMs_, buildThreadsUsed_);
        }

        if (!isTraditional) {
            ImGui::Text("DAG Cut: %u  |  Visible Meshlets: %u / %u",
                statsCutClusters_, statsVisibleClusters_, maxVisibleClusters_);
            ImGui::Text("Inst Frustum Culled: %u / %u  |  Cluster F: %u  B: %u",
                statsInstancesCulled_, instanceCount_, statsFrustumCulled_, statsBackfaceCulled_);
            if (statsOverflowClusters_ > 0) {
                ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.35f, 0.35f, 1.0f));
                ImGui::TextWrapped("WARNING: Visible cluster buffer saturated (+%u clusters dropped).",
                    statsOverflowClusters_);
                ImGui::PopStyleColor();
            }
        }

        ImGui::Separator();

        GpuAbUiDesc uiDesc{};
        uiDesc.pathALabel = "Cluster LOD";
        uiDesc.pathBLabel = "Traditional (VS+IB)";
        uiDesc.pathASupported = meshShaderSupported_;
        uiDesc.showComputeSubPass = true;
        uiDesc.currentPathIndex = static_cast<uint32_t>(renderPath_);
        uiDesc.liveCameraHash = ComputeCameraPoseHash(camera_.Position(), camera_.Forward());
        DrawGpuAbCompareUi(uiDesc, gpuProfiler_, abBenchmark_, liveSnapshot_);

        if (!isTraditional) {
            ImGui::Spacing();
            if (ImGui::BeginTable("LodBreakdown", 4, ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_SizingStretchProp)) {
                ImGui::TableSetupColumn("LOD", ImGuiTableColumnFlags_WidthFixed, em * 4.5f);
                ImGui::TableSetupColumn("Visible", ImGuiTableColumnFlags_WidthStretch);
                ImGui::TableSetupColumn("Vis Tris", ImGuiTableColumnFlags_WidthStretch);
                ImGui::TableSetupColumn("DAG Total", ImGuiTableColumnFlags_WidthStretch);
                ImGui::TableHeadersRow();

                for (uint32_t l = 0; l <= maxLodLevel_ && l < kMaxLodLevels; ++l) {
                    ImGui::TableNextRow();
                    ImGui::TableSetColumnIndex(0);
                    ImGui::ColorButton("##swatch", LodSwatchColor(l),
                        ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_NoDragDrop,
                        ImVec2(em * 0.75f, em * 0.75f));
                    ImGui::SameLine();
                    ImGui::Text("L%u", l);

                    ImGui::TableSetColumnIndex(1);
                    ImGui::Text("%u", statsLodClusters_[l]);

                    ImGui::TableSetColumnIndex(2);
                    ImGui::Text("%u", statsLodTriangles_[l]);

                    ImGui::TableSetColumnIndex(3);
                    ImGui::Text("%u (%uT)", totalClustersPerLod_[l], totalTrianglesPerLod_[l]);
                }
                ImGui::EndTable();
            }
        }
    }

    // 7. Shaders
    if (ImGui::Button("Reload Shaders")) {
        gfx.WaitForGpuIdle();
        if (meshShaderSupported_) {
            BuildPipelines(gfx);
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

SampleEntry MakeMeshletLodSample() {
    SampleEntry entry{};
    entry.info.id = "meshlet_lod";
    entry.info.name = "Meshlet Cluster LOD";
    entry.info.description =
        "Nanite-style Cluster LOD DAG with meshoptimizer hierarchy, GPU compute cut+culling, and ExecuteIndirect Mesh Shader rendering.";
    entry.info.tags = { "Phase2", "MeshShader", "LOD", "DAG" };
    entry.factory = []() { return std::make_unique<MeshletLodSample>(); };
    return entry;
}

} // namespace gfxbox
