#include "samples/impostor/impostor_sample.h"

#include "core/gfx_context.h"
#include "core/shader_compiler.h"

#include <imgui.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace gfxbox {

using namespace DirectX;
using Microsoft::WRL::ComPtr;

namespace {

constexpr uint32_t kAtlasGridChoices[] = { 4u, 6u, 8u, 12u, 16u };
constexpr const char* kAtlasGridLabels[] = { "4x4 (16)", "6x6 (36)", "8x8 (64)", "12x12 (144)", "16x16 (256)" };
constexpr uint32_t kTileResChoices[] = { 64u, 128u, 256u };
constexpr const char* kTileResLabels[] = { "64 px", "128 px", "256 px" };

struct BakeConstantsGpu {
    XMFLOAT4X4 viewProj;
    XMFLOAT4 baseColorFactor{ 1.0f, 1.0f, 1.0f, 1.0f };
    float alphaCutoff = 0.5f;
    uint32_t useAlphaMask = 0u;
    uint32_t pad[2]{};
};
static_assert(sizeof(BakeConstantsGpu) == 96);

struct MeshMaterialConstantsGpu {
    XMFLOAT4 baseColorFactor{ 1.0f, 1.0f, 1.0f, 1.0f };
    float alphaCutoff = 0.5f;
    uint32_t useAlphaMask = 0u;
    uint32_t pad[2]{};
};
static_assert(sizeof(MeshMaterialConstantsGpu) == 32);

struct PreprocessConstantsGpu {
    uint32_t atlasGrid;
    uint32_t tileRes;
    float alphaThreshold;
    uint32_t pad0;
};
static_assert(sizeof(PreprocessConstantsGpu) == 16);

struct ImpostorSceneConstantsGpu {
    XMFLOAT4X4 viewProj;
    XMFLOAT4 cameraPos;
    XMFLOAT4 lightDir;
    XMFLOAT4 modelCenterRadius;
    uint32_t atlasGrid;
    uint32_t tileRes;
    uint32_t renderPath;
    uint32_t blendMode;
    uint32_t geomMode;
    uint32_t vizMode;
    uint32_t billboardYLocked;
    uint32_t atlasChannel;
    float alphaCutoff;
    float parallaxStrength;
    uint32_t showAtlasStrips;
    uint32_t pad0;
};
static_assert(sizeof(ImpostorSceneConstantsGpu) == 160);
constexpr UINT64 kSceneCbAlignedSize = (sizeof(ImpostorSceneConstantsGpu) + 255ull) & ~255ull;

bool CreateDefaultBufferWithUpload(
    GfxContext& gfx,
    const void* data,
    UINT64 byteSize,
    D3D12_RESOURCE_STATES finalState,
    ComPtr<ID3D12Resource>& outBuffer) {
    outBuffer.Reset();
    if (!data || byteSize == 0) {
        return false;
    }

    D3D12_HEAP_PROPERTIES defaultHeap{};
    defaultHeap.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_HEAP_PROPERTIES uploadHeap{};
    uploadHeap.Type = D3D12_HEAP_TYPE_UPLOAD;

    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    desc.Width = byteSize;
    desc.Height = 1;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.SampleDesc.Count = 1;
    desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

    if (FAILED(gfx.Device()->CreateCommittedResource(
            &defaultHeap, D3D12_HEAP_FLAG_NONE, &desc,
            D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&outBuffer)))) {
        return false;
    }

    ComPtr<ID3D12Resource> upload;
    if (FAILED(gfx.Device()->CreateCommittedResource(
            &uploadHeap, D3D12_HEAP_FLAG_NONE, &desc,
            D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&upload)))) {
        outBuffer.Reset();
        return false;
    }

    void* mapped = nullptr;
    const D3D12_RANGE emptyRead{ 0, 0 };
    if (FAILED(upload->Map(0, &emptyRead, &mapped)) || !mapped) {
        outBuffer.Reset();
        return false;
    }
    std::memcpy(mapped, data, static_cast<size_t>(byteSize));
    upload->Unmap(0, nullptr);

    const bool ok = gfx.ExecuteImmediate([&](ID3D12GraphicsCommandList* cmd) {
        D3D12_RESOURCE_BARRIER b0{};
        b0.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b0.Transition.pResource = outBuffer.Get();
        b0.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        b0.Transition.StateBefore = D3D12_RESOURCE_STATE_COMMON;
        b0.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_DEST;
        cmd->ResourceBarrier(1, &b0);

        cmd->CopyBufferRegion(outBuffer.Get(), 0, upload.Get(), 0, byteSize);

        D3D12_RESOURCE_BARRIER b1{};
        b1.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b1.Transition.pResource = outBuffer.Get();
        b1.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        b1.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
        b1.Transition.StateAfter = finalState;
        cmd->ResourceBarrier(1, &b1);
        return true;
    });

    if (!ok) {
        outBuffer.Reset();
        return false;
    }
    return true;
}

void TransitionBarrier(
    ID3D12GraphicsCommandList* cmd,
    ID3D12Resource* res,
    D3D12_RESOURCE_STATES before,
    D3D12_RESOURCE_STATES after) {
    if (before == after) {
        return;
    }
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = res;
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    b.Transition.StateBefore = before;
    b.Transition.StateAfter = after;
    cmd->ResourceBarrier(1, &b);
}

XMFLOAT3 GetTileBakeDirection(uint32_t tileIdx, uint32_t atlasGrid, ImpostorSample::RenderPath mapping) {
    if (mapping == ImpostorSample::RenderPath::Billboard) {
        return { 0.0f, 0.0f, 1.0f };
    }
    if (mapping == ImpostorSample::RenderPath::Cylindrical) {
        return CylindricalDecode(tileIdx, atlasGrid * atlasGrid);
    }
    const uint32_t tx = tileIdx % atlasGrid;
    const uint32_t ty = tileIdx / atlasGrid;
    const float denom = static_cast<float>(std::max(1u, atlasGrid - 1u));
    const XMFLOAT2 uv{
        static_cast<float>(tx) / denom,
        static_cast<float>(ty) / denom
    };
    if (mapping == ImpostorSample::RenderPath::HemiOctahedral) {
        return HemiOctahedralDecode(uv);
    }
    return OctahedralDecode(uv);
}

D3D12_STATIC_SAMPLER_DESC MakeStaticSampler(
    UINT reg,
    D3D12_FILTER filter,
    D3D12_TEXTURE_ADDRESS_MODE addressMode = D3D12_TEXTURE_ADDRESS_MODE_CLAMP,
    D3D12_SHADER_VISIBILITY visibility = D3D12_SHADER_VISIBILITY_ALL) {
    D3D12_STATIC_SAMPLER_DESC s{};
    s.Filter = filter;
    s.AddressU = addressMode;
    s.AddressV = addressMode;
    s.AddressW = addressMode;
    s.ComparisonFunc = D3D12_COMPARISON_FUNC_ALWAYS;
    s.MaxLOD = D3D12_FLOAT32_MAX;
    s.ShaderRegister = reg;
    s.ShaderVisibility = visibility;
    return s;
}

} // namespace

bool ImpostorSample::OnInit(GfxContext& gfx) {
    RefreshExternalModelList();

    if (!CreateDescriptorHeaps(gfx)) {
        return false;
    }
    if (!BuildPipelines(gfx)) {
        return false;
    }
    if (!CreateConstantBuffers(gfx)) {
        return false;
    }
    if (!CreateScreenResources(gfx, gfx.Width(), gfx.Height())) {
        return false;
    }

    gpuProfiler_.Initialize(gfx.Device(), gfx.CommandQueue(), GfxContext::kBackBufferCount, 2);

    ImpostorTextureData whiteTex{};
    whiteTex.width = 1;
    whiteTex.height = 1;
    whiteTex.rgba = { 255, 255, 255, 255 };
    if (!CreateTexture2DWithUpload(gfx, whiteTex, fallbackWhiteTex_, kSlotFallbackWhiteSrv)) {
        return false;
    }

    const std::filesystem::path defaultTreePath =
        MeshLoader::ResolveExternalAssetsDirectory() / "trees" / "quiver_tree_01" / "quiver_tree_01_1k.gltf";
    std::error_code ec;
    if (std::filesystem::exists(defaultTreePath, ec) && LoadExternalModel(gfx, defaultTreePath, true)) {
        return true;
    }

    if (!LoadModelPreset(gfx, ModelPreset::PalmTree, true)) {
        return false;
    }

    return EnsureAtlasUpToDate(gfx);
}

void ImpostorSample::OnShutdown(GfxContext& /*gfx*/) {
    gpuProfiler_.Shutdown();

    for (auto& cb : sceneConstantBuffers_) cb.Reset();
    modelSubmeshes_.clear();
    modelMaterials_.clear();
    modelTextures_.clear();
    fallbackWhiteTex_.Reset();
    instanceBuffer_.Reset();
    indexBuffer_.Reset();
    vertexBuffer_.Reset();

    stripBuffer_.Reset();
    bakeDepthBuffer_.Reset();
    depthAtlas_.Reset();
    normalAtlas_.Reset();
    albedoAtlas_.Reset();
    srcNormalTex_.Reset();
    srcAlbedoTex_.Reset();

    overdrawTex_.Reset();
    mainDepthBuffer_.Reset();

    dsvHeap_.Reset();
    rtvHeap_.Reset();
    srvUavHeap_.Reset();

    overdrawResolvePso_.Reset();
    atlasPreviewPso_.Reset();
    overlayRootSig_.Reset();

    cardOverdrawPso_.Reset();
    cardWireframePso_.Reset();
    cardDepthOnlyPso_.Reset();
    cardDepthOutPrepassPso_.Reset();
    cardDepthOutPso_.Reset();
    cardSolidPrepassPso_.Reset();
    cardSolidPso_.Reset();
    cardRootSig_.Reset();

    meshOverdrawPso_.Reset();
    meshWireframePso_.Reset();
    meshSolidPso_.Reset();
    meshRootSig_.Reset();

    extractStripsPso_.Reset();
    dilationPso_.Reset();
    preprocessRootSig_.Reset();

    bakePso_.Reset();
    bakeRootSig_.Reset();
}

bool ImpostorSample::CreateDescriptorHeaps(GfxContext& gfx) {
    D3D12_DESCRIPTOR_HEAP_DESC srvDesc{};
    srvDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    srvDesc.NumDescriptors = kSrvUavCount;
    srvDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    if (FAILED(gfx.Device()->CreateDescriptorHeap(&srvDesc, IID_PPV_ARGS(&srvUavHeap_)))) {
        return false;
    }
    srvUavDescSize_ = gfx.Device()->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);

    D3D12_DESCRIPTOR_HEAP_DESC rtvDesc{};
    rtvDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    rtvDesc.NumDescriptors = 4;
    if (FAILED(gfx.Device()->CreateDescriptorHeap(&rtvDesc, IID_PPV_ARGS(&rtvHeap_)))) {
        return false;
    }

    D3D12_DESCRIPTOR_HEAP_DESC dsvDesc{};
    dsvDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
    dsvDesc.NumDescriptors = 2;
    if (FAILED(gfx.Device()->CreateDescriptorHeap(&dsvDesc, IID_PPV_ARGS(&dsvHeap_)))) {
        return false;
    }

    return true;
}

bool ImpostorSample::CreateConstantBuffers(GfxContext& gfx) {
    D3D12_HEAP_PROPERTIES uploadHeap{};
    uploadHeap.Type = D3D12_HEAP_TYPE_UPLOAD;

    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    desc.Width = kSceneCbAlignedSize;
    desc.Height = 1;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.SampleDesc.Count = 1;
    desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

    for (uint32_t i = 0; i < GfxContext::kBackBufferCount; ++i) {
        if (FAILED(gfx.Device()->CreateCommittedResource(
                &uploadHeap, D3D12_HEAP_FLAG_NONE, &desc,
                D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                IID_PPV_ARGS(&sceneConstantBuffers_[i])))) {
            return false;
        }
    }
    return true;
}

bool ImpostorSample::BuildPipelines(GfxContext& gfx) {
    ShaderCompiler compiler;
    auto compile = [&](const char* path, const char* entry, const char* profile, ShaderCompileResult& out) {
        ShaderCompileDesc desc{};
        desc.sourcePath = path;
        desc.entryPoint = entry;
        desc.targetProfile = profile;
        out = compiler.CompileFromFile(desc);
        if (!out.success) {
            shaderError_ = out.errorMessage;
        }
        return out.success;
    };

    ShaderCompileResult bakeVs, bakePs;
    ShaderCompileResult dilationCs, extractCs;
    ShaderCompileResult meshVs, meshPs, meshOverdrawPs;
    ShaderCompileResult cardVs, cardPs, cardDepthOutPs, cardOverdrawPs, cardDepthOnlyPs;
    ShaderCompileResult overlayVs, atlasPs, overdrawResolvePs;

    if (!compile("impostor/impostor_bake.hlsl", "VSMain", "vs_6_0", bakeVs) ||
        !compile("impostor/impostor_bake.hlsl", "PSMain", "ps_6_0", bakePs) ||
        !compile("impostor/impostor_preprocess.hlsl", "CSDilation", "cs_6_0", dilationCs) ||
        !compile("impostor/impostor_preprocess.hlsl", "CSExtract8Strips", "cs_6_0", extractCs) ||
        !compile("impostor/impostor_mesh.hlsl", "VSMain", "vs_6_0", meshVs) ||
        !compile("impostor/impostor_mesh.hlsl", "PSMain", "ps_6_0", meshPs) ||
        !compile("impostor/impostor_mesh.hlsl", "PSOverdraw", "ps_6_0", meshOverdrawPs) ||
        !compile("impostor/impostor_card.hlsl", "VSMain", "vs_6_0", cardVs) ||
        !compile("impostor/impostor_card.hlsl", "PSMain", "ps_6_0", cardPs) ||
        !compile("impostor/impostor_card.hlsl", "PSMainDepthOut", "ps_6_0", cardDepthOutPs) ||
        !compile("impostor/impostor_card.hlsl", "PSOverdraw", "ps_6_0", cardOverdrawPs) ||
        !compile("impostor/impostor_card.hlsl", "PSDepthOnly", "ps_6_0", cardDepthOnlyPs) ||
        !compile("impostor/impostor_overlay.hlsl", "VSMain", "vs_6_0", overlayVs) ||
        !compile("impostor/impostor_overlay.hlsl", "PSAtlasPreview", "ps_6_0", atlasPs) ||
        !compile("impostor/impostor_overlay.hlsl", "PSOverdrawResolve", "ps_6_0", overdrawResolvePs)) {
        return false;
    }

    auto createRs = [&](const D3D12_ROOT_SIGNATURE_DESC& desc, ComPtr<ID3D12RootSignature>& outRs) {
        ComPtr<ID3DBlob> sig, err;
        if (FAILED(D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, &sig, &err)) || !sig) {
            shaderError_ = err
                ? std::string(static_cast<const char*>(err->GetBufferPointer()), err->GetBufferSize())
                : "D3D12SerializeRootSignature failed.";
            return false;
        }
        return SUCCEEDED(gfx.Device()->CreateRootSignature(
            0, sig->GetBufferPointer(), sig->GetBufferSize(), IID_PPV_ARGS(&outRs)));
    };

    const D3D12_INPUT_ELEMENT_DESC meshLayout[] = {
        { "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
        { "NORMAL",   0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
        { "COLOR",    0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 24, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
        { "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT,    0, 36, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
    };

    // 1. Bake RootSig & PSO (MRT: R8G8B8A8, R8G8B8A8, R16_UNORM + D32_FLOAT)
    {
        D3D12_DESCRIPTOR_RANGE srvRange{};
        srvRange.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        srvRange.NumDescriptors = 1;
        srvRange.BaseShaderRegister = 0;

        D3D12_ROOT_PARAMETER params[2]{};
        params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        params[0].Constants.ShaderRegister = 0;
        params[0].Constants.Num32BitValues = sizeof(BakeConstantsGpu) / 4;
        params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

        params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[1].DescriptorTable = { 1, &srvRange };
        params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

        const D3D12_STATIC_SAMPLER_DESC sampler = MakeStaticSampler(
            0, D3D12_FILTER_MIN_MAG_MIP_LINEAR, D3D12_TEXTURE_ADDRESS_MODE_WRAP, D3D12_SHADER_VISIBILITY_PIXEL);

        D3D12_ROOT_SIGNATURE_DESC rsDesc{};
        rsDesc.NumParameters = _countof(params);
        rsDesc.pParameters = params;
        rsDesc.NumStaticSamplers = 1;
        rsDesc.pStaticSamplers = &sampler;
        rsDesc.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
        if (!createRs(rsDesc, bakeRootSig_)) {
            return false;
        }

        D3D12_GRAPHICS_PIPELINE_STATE_DESC pd{};
        pd.pRootSignature = bakeRootSig_.Get();
        pd.VS = { bakeVs.bytecode->GetBufferPointer(), bakeVs.bytecode->GetBufferSize() };
        pd.PS = { bakePs.bytecode->GetBufferPointer(), bakePs.bytecode->GetBufferSize() };
        pd.SampleMask = UINT_MAX;
        pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        pd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE; // Keep double-sided leaves & thin external meshes intact
        pd.RasterizerState.FrontCounterClockwise = TRUE;
        pd.RasterizerState.DepthClipEnable = TRUE;
        for (int i = 0; i < 3; ++i) {
            pd.BlendState.RenderTarget[i].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        }
        pd.DepthStencilState.DepthEnable = TRUE;
        pd.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
        pd.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS;
        pd.InputLayout = { meshLayout, _countof(meshLayout) };
        pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        pd.NumRenderTargets = 3;
        pd.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
        pd.RTVFormats[1] = DXGI_FORMAT_R8G8B8A8_UNORM;
        pd.RTVFormats[2] = DXGI_FORMAT_R16_UNORM;
        pd.DSVFormat = DXGI_FORMAT_D32_FLOAT;
        pd.SampleDesc.Count = 1;
        if (FAILED(gfx.Device()->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(&bakePso_)))) {
            return false;
        }
    }

    // 2. Preprocess RootSig & Compute PSOs (b0 constants, t0..t1 table, u0..u2 table)
    {
        D3D12_DESCRIPTOR_RANGE srvRange{};
        srvRange.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        srvRange.NumDescriptors = 2;
        srvRange.BaseShaderRegister = 0;

        D3D12_DESCRIPTOR_RANGE uavRange{};
        uavRange.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
        uavRange.NumDescriptors = 3;
        uavRange.BaseShaderRegister = 0;

        D3D12_ROOT_PARAMETER params[3]{};
        params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        params[0].Constants.ShaderRegister = 0;
        params[0].Constants.Num32BitValues = sizeof(PreprocessConstantsGpu) / 4;
        params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

        params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[1].DescriptorTable = { 1, &srvRange };
        params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

        params[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[2].DescriptorTable = { 1, &uavRange };
        params[2].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

        D3D12_ROOT_SIGNATURE_DESC rsDesc{};
        rsDesc.NumParameters = _countof(params);
        rsDesc.pParameters = params;
        if (!createRs(rsDesc, preprocessRootSig_)) {
            return false;
        }

        D3D12_COMPUTE_PIPELINE_STATE_DESC cd{};
        cd.pRootSignature = preprocessRootSig_.Get();
        cd.CS = { dilationCs.bytecode->GetBufferPointer(), dilationCs.bytecode->GetBufferSize() };
        if (FAILED(gfx.Device()->CreateComputePipelineState(&cd, IID_PPV_ARGS(&dilationPso_)))) {
            return false;
        }
        cd.CS = { extractCs.bytecode->GetBufferPointer(), extractCs.bytecode->GetBufferSize() };
        if (FAILED(gfx.Device()->CreateComputePipelineState(&cd, IID_PPV_ARGS(&extractStripsPso_)))) {
            return false;
        }
    }

    // 3. Original Mesh RootSig & PSOs (b0 CBV, t0 root SRV, b1 material constants, t1 albedo SRV table)
    {
        D3D12_DESCRIPTOR_RANGE srvRange{};
        srvRange.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        srvRange.NumDescriptors = 1;
        srvRange.BaseShaderRegister = 1;

        D3D12_ROOT_PARAMETER params[4]{};
        params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
        params[0].Descriptor.ShaderRegister = 0;
        params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
        params[1].Descriptor.ShaderRegister = 0;
        params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_VERTEX;
        params[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        params[2].Constants.ShaderRegister = 1;
        params[2].Constants.Num32BitValues = sizeof(MeshMaterialConstantsGpu) / 4;
        params[2].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        params[3].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[3].DescriptorTable = { 1, &srvRange };
        params[3].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

        const D3D12_STATIC_SAMPLER_DESC sampler = MakeStaticSampler(
            0, D3D12_FILTER_MIN_MAG_MIP_LINEAR, D3D12_TEXTURE_ADDRESS_MODE_WRAP, D3D12_SHADER_VISIBILITY_PIXEL);

        D3D12_ROOT_SIGNATURE_DESC rsDesc{};
        rsDesc.NumParameters = _countof(params);
        rsDesc.pParameters = params;
        rsDesc.NumStaticSamplers = 1;
        rsDesc.pStaticSamplers = &sampler;
        rsDesc.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
        if (!createRs(rsDesc, meshRootSig_)) {
            return false;
        }

        auto makeMeshPso = [&](IDxcBlob* psBlob, D3D12_FILL_MODE fill, D3D12_CULL_MODE cull,
                               DXGI_FORMAT rtvFmt, bool additive, bool depthWrite,
                               ComPtr<ID3D12PipelineState>& outPso) {
            D3D12_GRAPHICS_PIPELINE_STATE_DESC pd{};
            pd.pRootSignature = meshRootSig_.Get();
            pd.VS = { meshVs.bytecode->GetBufferPointer(), meshVs.bytecode->GetBufferSize() };
            pd.PS = { psBlob->GetBufferPointer(), psBlob->GetBufferSize() };
            pd.SampleMask = UINT_MAX;
            pd.RasterizerState.FillMode = fill;
            pd.RasterizerState.CullMode = cull;
            pd.RasterizerState.FrontCounterClockwise = TRUE;
            pd.RasterizerState.DepthClipEnable = TRUE;

            D3D12_RENDER_TARGET_BLEND_DESC& rt = pd.BlendState.RenderTarget[0];
            rt.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
            if (additive) {
                rt.BlendEnable = TRUE;
                rt.SrcBlend = D3D12_BLEND_ONE;
                rt.DestBlend = D3D12_BLEND_ONE;
                rt.BlendOp = D3D12_BLEND_OP_ADD;
                rt.SrcBlendAlpha = D3D12_BLEND_ONE;
                rt.DestBlendAlpha = D3D12_BLEND_ONE;
                rt.BlendOpAlpha = D3D12_BLEND_OP_ADD;
            }
            pd.DepthStencilState.DepthEnable = depthWrite ? TRUE : FALSE;
            pd.DepthStencilState.DepthWriteMask = depthWrite ? D3D12_DEPTH_WRITE_MASK_ALL : D3D12_DEPTH_WRITE_MASK_ZERO;
            pd.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS;
            pd.InputLayout = { meshLayout, _countof(meshLayout) };
            pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
            pd.NumRenderTargets = 1;
            pd.RTVFormats[0] = rtvFmt;
            pd.DSVFormat = depthWrite ? DXGI_FORMAT_D32_FLOAT : DXGI_FORMAT_UNKNOWN;
            pd.SampleDesc.Count = 1;
            return SUCCEEDED(gfx.Device()->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(&outPso)));
        };

        if (!makeMeshPso(meshPs.bytecode.Get(), D3D12_FILL_MODE_SOLID, D3D12_CULL_MODE_NONE,
                gfx.BackBufferFormat(), false, true, meshSolidPso_) ||
            !makeMeshPso(meshPs.bytecode.Get(), D3D12_FILL_MODE_WIREFRAME, D3D12_CULL_MODE_NONE,
                gfx.BackBufferFormat(), false, true, meshWireframePso_) ||
            !makeMeshPso(meshOverdrawPs.bytecode.Get(), D3D12_FILL_MODE_SOLID, D3D12_CULL_MODE_NONE,
                DXGI_FORMAT_R16_FLOAT, true, false, meshOverdrawPso_)) {
            return false;
        }
    }

    // 4. Impostor Card RootSig & PSOs (b0 CBV, t0..t3 table, t4 root SRV, s0/s1 static samplers)
    {
        D3D12_DESCRIPTOR_RANGE srvRange{};
        srvRange.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        srvRange.NumDescriptors = 4;
        srvRange.BaseShaderRegister = 0;

        D3D12_ROOT_PARAMETER params[3]{};
        params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
        params[0].Descriptor.ShaderRegister = 0;
        params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

        params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[1].DescriptorTable = { 1, &srvRange };
        params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

        params[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
        params[2].Descriptor.ShaderRegister = 4;
        params[2].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

        const D3D12_STATIC_SAMPLER_DESC samplers[2] = {
            MakeStaticSampler(0, D3D12_FILTER_MIN_MAG_MIP_LINEAR),
            MakeStaticSampler(1, D3D12_FILTER_MIN_MAG_MIP_POINT),
        };

        D3D12_ROOT_SIGNATURE_DESC rsDesc{};
        rsDesc.NumParameters = _countof(params);
        rsDesc.pParameters = params;
        rsDesc.NumStaticSamplers = _countof(samplers);
        rsDesc.pStaticSamplers = samplers;
        if (!createRs(rsDesc, cardRootSig_)) {
            return false;
        }

        auto makeCardPso = [&](IDxcBlob* psBlob, D3D12_FILL_MODE fill, DXGI_FORMAT rtvFmt,
                               bool hasRtv, bool additive, bool depthEnable, bool depthWrite,
                               D3D12_COMPARISON_FUNC depthFunc, ComPtr<ID3D12PipelineState>& outPso) {
            D3D12_GRAPHICS_PIPELINE_STATE_DESC pd{};
            pd.pRootSignature = cardRootSig_.Get();
            pd.VS = { cardVs.bytecode->GetBufferPointer(), cardVs.bytecode->GetBufferSize() };
            pd.PS = { psBlob->GetBufferPointer(), psBlob->GetBufferSize() };
            pd.SampleMask = UINT_MAX;
            pd.RasterizerState.FillMode = fill;
            pd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
            pd.RasterizerState.FrontCounterClockwise = TRUE;
            pd.RasterizerState.DepthClipEnable = TRUE;

            D3D12_RENDER_TARGET_BLEND_DESC& rt = pd.BlendState.RenderTarget[0];
            rt.RenderTargetWriteMask = hasRtv ? D3D12_COLOR_WRITE_ENABLE_ALL : 0;
            if (additive && hasRtv) {
                rt.BlendEnable = TRUE;
                rt.SrcBlend = D3D12_BLEND_ONE;
                rt.DestBlend = D3D12_BLEND_ONE;
                rt.BlendOp = D3D12_BLEND_OP_ADD;
                rt.SrcBlendAlpha = D3D12_BLEND_ONE;
                rt.DestBlendAlpha = D3D12_BLEND_ONE;
                rt.BlendOpAlpha = D3D12_BLEND_OP_ADD;
            }
            pd.DepthStencilState.DepthEnable = depthEnable ? TRUE : FALSE;
            pd.DepthStencilState.DepthWriteMask = depthWrite ? D3D12_DEPTH_WRITE_MASK_ALL : D3D12_DEPTH_WRITE_MASK_ZERO;
            pd.DepthStencilState.DepthFunc = depthFunc;
            pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
            pd.NumRenderTargets = hasRtv ? 1u : 0u;
            pd.RTVFormats[0] = hasRtv ? rtvFmt : DXGI_FORMAT_UNKNOWN;
            pd.DSVFormat = depthEnable ? DXGI_FORMAT_D32_FLOAT : DXGI_FORMAT_UNKNOWN;
            pd.SampleDesc.Count = 1;
            return SUCCEEDED(gfx.Device()->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(&outPso)));
        };

        const DXGI_FORMAT fmt = gfx.BackBufferFormat();
        if (!makeCardPso(cardPs.bytecode.Get(), D3D12_FILL_MODE_SOLID, fmt, true, false, true, true,
                D3D12_COMPARISON_FUNC_LESS, cardSolidPso_) ||
            !makeCardPso(cardPs.bytecode.Get(), D3D12_FILL_MODE_SOLID, fmt, true, false, true, false,
                D3D12_COMPARISON_FUNC_LESS_EQUAL, cardSolidPrepassPso_) ||
            !makeCardPso(cardDepthOutPs.bytecode.Get(), D3D12_FILL_MODE_SOLID, fmt, true, false, true, true,
                D3D12_COMPARISON_FUNC_LESS, cardDepthOutPso_) ||
            !makeCardPso(cardDepthOutPs.bytecode.Get(), D3D12_FILL_MODE_SOLID, fmt, true, false, true, false,
                D3D12_COMPARISON_FUNC_LESS_EQUAL, cardDepthOutPrepassPso_) ||
            !makeCardPso(cardDepthOnlyPs.bytecode.Get(), D3D12_FILL_MODE_SOLID, DXGI_FORMAT_UNKNOWN, false, false, true, true,
                D3D12_COMPARISON_FUNC_LESS, cardDepthOnlyPso_) ||
            !makeCardPso(cardPs.bytecode.Get(), D3D12_FILL_MODE_WIREFRAME, fmt, true, false, true, true,
                D3D12_COMPARISON_FUNC_LESS, cardWireframePso_) ||
            !makeCardPso(cardOverdrawPs.bytecode.Get(), D3D12_FILL_MODE_SOLID, DXGI_FORMAT_R16_FLOAT, true, true, false, false,
                D3D12_COMPARISON_FUNC_ALWAYS, cardOverdrawPso_)) {
            return false;
        }
    }

    // 5. Overlay RootSig & PSOs (Atlas Preview & Overdraw Resolve)
    {
        D3D12_DESCRIPTOR_RANGE srvRange{};
        srvRange.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        srvRange.NumDescriptors = 5;
        srvRange.BaseShaderRegister = 0;

        D3D12_ROOT_PARAMETER params[2]{};
        params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
        params[0].Descriptor.ShaderRegister = 0;
        params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

        params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[1].DescriptorTable = { 1, &srvRange };
        params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

        const D3D12_STATIC_SAMPLER_DESC samplers[2] = {
            MakeStaticSampler(0, D3D12_FILTER_MIN_MAG_MIP_LINEAR),
            MakeStaticSampler(1, D3D12_FILTER_MIN_MAG_MIP_POINT),
        };

        D3D12_ROOT_SIGNATURE_DESC rsDesc{};
        rsDesc.NumParameters = _countof(params);
        rsDesc.pParameters = params;
        rsDesc.NumStaticSamplers = _countof(samplers);
        rsDesc.pStaticSamplers = samplers;
        if (!createRs(rsDesc, overlayRootSig_)) {
            return false;
        }

        auto makeOverlayPso = [&](IDxcBlob* psBlob, ComPtr<ID3D12PipelineState>& outPso) {
            D3D12_GRAPHICS_PIPELINE_STATE_DESC pd{};
            pd.pRootSignature = overlayRootSig_.Get();
            pd.VS = { overlayVs.bytecode->GetBufferPointer(), overlayVs.bytecode->GetBufferSize() };
            pd.PS = { psBlob->GetBufferPointer(), psBlob->GetBufferSize() };
            pd.SampleMask = UINT_MAX;
            pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
            pd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
            pd.RasterizerState.DepthClipEnable = TRUE;
            pd.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
            pd.DepthStencilState.DepthEnable = FALSE;
            pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
            pd.NumRenderTargets = 1;
            pd.RTVFormats[0] = gfx.BackBufferFormat();
            pd.SampleDesc.Count = 1;
            return SUCCEEDED(gfx.Device()->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(&outPso)));
        };

        if (!makeOverlayPso(atlasPs.bytecode.Get(), atlasPreviewPso_) ||
            !makeOverlayPso(overdrawResolvePs.bytecode.Get(), overdrawResolvePso_)) {
            return false;
        }
    }

    shaderError_.clear();
    return true;
}

bool ImpostorSample::CreateScreenResources(GfxContext& gfx, uint32_t width, uint32_t height) {
    if (width == 0 || height == 0) {
        return true;
    }

    mainDepthBuffer_.Reset();
    overdrawTex_.Reset();

    D3D12_HEAP_PROPERTIES defaultHeap{};
    defaultHeap.Type = D3D12_HEAP_TYPE_DEFAULT;

    // Main D32 depth buffer (DSV slot 0)
    D3D12_RESOURCE_DESC depthDesc{};
    depthDesc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    depthDesc.Width = width;
    depthDesc.Height = height;
    depthDesc.DepthOrArraySize = 1;
    depthDesc.MipLevels = 1;
    depthDesc.Format = DXGI_FORMAT_D32_FLOAT;
    depthDesc.SampleDesc.Count = 1;
    depthDesc.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;

    D3D12_CLEAR_VALUE depthClear{};
    depthClear.Format = DXGI_FORMAT_D32_FLOAT;
    depthClear.DepthStencil.Depth = 1.0f;

    if (FAILED(gfx.Device()->CreateCommittedResource(
            &defaultHeap, D3D12_HEAP_FLAG_NONE, &depthDesc,
            D3D12_RESOURCE_STATE_DEPTH_WRITE, &depthClear,
            IID_PPV_ARGS(&mainDepthBuffer_)))) {
        return false;
    }

    D3D12_DEPTH_STENCIL_VIEW_DESC dsvDesc{};
    dsvDesc.Format = DXGI_FORMAT_D32_FLOAT;
    dsvDesc.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
    gfx.Device()->CreateDepthStencilView(
        mainDepthBuffer_.Get(), &dsvDesc, dsvHeap_->GetCPUDescriptorHandleForHeapStart());

    // Overdraw R16_FLOAT accumulation texture (RTV slot 3, SRV slot kSlotOverdrawSrv)
    D3D12_RESOURCE_DESC odDesc{};
    odDesc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    odDesc.Width = width;
    odDesc.Height = height;
    odDesc.DepthOrArraySize = 1;
    odDesc.MipLevels = 1;
    odDesc.Format = DXGI_FORMAT_R16_FLOAT;
    odDesc.SampleDesc.Count = 1;
    odDesc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;

    D3D12_CLEAR_VALUE odClear{};
    odClear.Format = DXGI_FORMAT_R16_FLOAT;
    odClear.Color[0] = 0.0f;

    if (FAILED(gfx.Device()->CreateCommittedResource(
            &defaultHeap, D3D12_HEAP_FLAG_NONE, &odDesc,
            D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, &odClear,
            IID_PPV_ARGS(&overdrawTex_)))) {
        return false;
    }
    overdrawState_ = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;

    const UINT rtvStep = gfx.Device()->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    D3D12_CPU_DESCRIPTOR_HANDLE odRtv = rtvHeap_->GetCPUDescriptorHandleForHeapStart();
    odRtv.ptr += static_cast<SIZE_T>(3) * rtvStep;
    gfx.Device()->CreateRenderTargetView(overdrawTex_.Get(), nullptr, odRtv);

    D3D12_CPU_DESCRIPTOR_HANDLE odSrv = srvUavHeap_->GetCPUDescriptorHandleForHeapStart();
    odSrv.ptr += static_cast<SIZE_T>(kSlotOverdrawSrv) * srvUavDescSize_;
    D3D12_SHADER_RESOURCE_VIEW_DESC srvDesc{};
    srvDesc.Format = DXGI_FORMAT_R16_FLOAT;
    srvDesc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    srvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    srvDesc.Texture2D.MipLevels = 1;
    gfx.Device()->CreateShaderResourceView(overdrawTex_.Get(), &srvDesc, odSrv);

    return true;
}

bool ImpostorSample::CreateAtlasResources(GfxContext& gfx, uint32_t grid, uint32_t tileRes) {
    const uint32_t safeTile = std::min(tileRes, kMaxAtlasDim / std::max(1u, grid));
    const uint32_t atlasSize = std::max(16u, grid * safeTile);

    srcAlbedoTex_.Reset();
    srcNormalTex_.Reset();
    albedoAtlas_.Reset();
    normalAtlas_.Reset();
    depthAtlas_.Reset();
    bakeDepthBuffer_.Reset();
    stripBuffer_.Reset();

    D3D12_HEAP_PROPERTIES defaultHeap{};
    defaultHeap.Type = D3D12_HEAP_TYPE_DEFAULT;

    auto makeTex2D = [&](DXGI_FORMAT fmt, D3D12_RESOURCE_FLAGS flags,
                         D3D12_RESOURCE_STATES initState, const D3D12_CLEAR_VALUE* clearVal,
                         ComPtr<ID3D12Resource>& outTex) {
        D3D12_RESOURCE_DESC d{};
        d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        d.Width = atlasSize;
        d.Height = atlasSize;
        d.DepthOrArraySize = 1;
        d.MipLevels = 1;
        d.Format = fmt;
        d.SampleDesc.Count = 1;
        d.Flags = flags;
        return SUCCEEDED(gfx.Device()->CreateCommittedResource(
            &defaultHeap, D3D12_HEAP_FLAG_NONE, &d, initState, clearVal, IID_PPV_ARGS(&outTex)));
    };

    D3D12_CLEAR_VALUE clearZero{};
    clearZero.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    D3D12_CLEAR_VALUE clearDepthRt{};
    clearDepthRt.Format = DXGI_FORMAT_R16_UNORM;
    clearDepthRt.Color[0] = 1.0f;
    D3D12_CLEAR_VALUE clearDsv{};
    clearDsv.Format = DXGI_FORMAT_D32_FLOAT;
    clearDsv.DepthStencil.Depth = 1.0f;

    if (!makeTex2D(DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET,
            D3D12_RESOURCE_STATE_RENDER_TARGET, &clearZero, srcAlbedoTex_) ||
        !makeTex2D(DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET,
            D3D12_RESOURCE_STATE_RENDER_TARGET, &clearZero, srcNormalTex_) ||
        !makeTex2D(DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
            D3D12_RESOURCE_STATE_UNORDERED_ACCESS, nullptr, albedoAtlas_) ||
        !makeTex2D(DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
            D3D12_RESOURCE_STATE_UNORDERED_ACCESS, nullptr, normalAtlas_) ||
        !makeTex2D(DXGI_FORMAT_R16_UNORM, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET,
            D3D12_RESOURCE_STATE_RENDER_TARGET, &clearDepthRt, depthAtlas_) ||
        !makeTex2D(DXGI_FORMAT_D32_FLOAT, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL,
            D3D12_RESOURCE_STATE_DEPTH_WRITE, &clearDsv, bakeDepthBuffer_)) {
        return false;
    }

    const uint32_t tileCount = grid * grid;
    D3D12_RESOURCE_DESC stripDesc{};
    stripDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    stripDesc.Width = static_cast<UINT64>(tileCount) * sizeof(Packed8Strips);
    stripDesc.Height = 1;
    stripDesc.DepthOrArraySize = 1;
    stripDesc.MipLevels = 1;
    stripDesc.SampleDesc.Count = 1;
    stripDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    stripDesc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;

    if (FAILED(gfx.Device()->CreateCommittedResource(
            &defaultHeap, D3D12_HEAP_FLAG_NONE, &stripDesc,
            D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&stripBuffer_)))) {
        return false;
    }

    // Populate RTVs (slots 0..2) and bake DSV (slot 1)
    const UINT rtvStep = gfx.Device()->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    D3D12_CPU_DESCRIPTOR_HANDLE rtvBase = rtvHeap_->GetCPUDescriptorHandleForHeapStart();
    gfx.Device()->CreateRenderTargetView(srcAlbedoTex_.Get(), nullptr, { rtvBase.ptr + 0 * rtvStep });
    gfx.Device()->CreateRenderTargetView(srcNormalTex_.Get(), nullptr, { rtvBase.ptr + 1 * rtvStep });
    gfx.Device()->CreateRenderTargetView(depthAtlas_.Get(), nullptr, { rtvBase.ptr + 2 * rtvStep });

    const UINT dsvStep = gfx.Device()->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_DSV);
    D3D12_CPU_DESCRIPTOR_HANDLE bakeDsv = { dsvHeap_->GetCPUDescriptorHandleForHeapStart().ptr + dsvStep };
    D3D12_DEPTH_STENCIL_VIEW_DESC dsvDesc{};
    dsvDesc.Format = DXGI_FORMAT_D32_FLOAT;
    dsvDesc.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
    gfx.Device()->CreateDepthStencilView(bakeDepthBuffer_.Get(), &dsvDesc, bakeDsv);

    // Populate SRV/UAV descriptors
    auto slotCpu = [&](uint32_t slot) {
        return D3D12_CPU_DESCRIPTOR_HANDLE{
            srvUavHeap_->GetCPUDescriptorHandleForHeapStart().ptr + static_cast<SIZE_T>(slot) * srvUavDescSize_
        };
    };

    auto createTexSrv = [&](ID3D12Resource* res, DXGI_FORMAT fmt, uint32_t slot) {
        D3D12_SHADER_RESOURCE_VIEW_DESC d{};
        d.Format = fmt;
        d.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        d.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        d.Texture2D.MipLevels = 1;
        gfx.Device()->CreateShaderResourceView(res, &d, slotCpu(slot));
    };

    auto createTexUav = [&](ID3D12Resource* res, DXGI_FORMAT fmt, uint32_t slot) {
        D3D12_UNORDERED_ACCESS_VIEW_DESC d{};
        d.Format = fmt;
        d.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
        gfx.Device()->CreateUnorderedAccessView(res, nullptr, &d, slotCpu(slot));
    };

    createTexSrv(srcAlbedoTex_.Get(), DXGI_FORMAT_R8G8B8A8_UNORM, kSlotSrcAlbedoSrv);
    createTexSrv(srcNormalTex_.Get(), DXGI_FORMAT_R8G8B8A8_UNORM, kSlotSrcNormalSrv);
    createTexUav(albedoAtlas_.Get(), DXGI_FORMAT_R8G8B8A8_UNORM, kSlotDstAlbedoUav);
    createTexUav(normalAtlas_.Get(), DXGI_FORMAT_R8G8B8A8_UNORM, kSlotDstNormalUav);

    {
        D3D12_UNORDERED_ACCESS_VIEW_DESC uav{};
        uav.Format = DXGI_FORMAT_UNKNOWN;
        uav.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
        uav.Buffer.NumElements = tileCount;
        uav.Buffer.StructureByteStride = sizeof(Packed8Strips);
        gfx.Device()->CreateUnorderedAccessView(stripBuffer_.Get(), nullptr, &uav, slotCpu(kSlotStripsUav));
    }

    createTexSrv(albedoAtlas_.Get(), DXGI_FORMAT_R8G8B8A8_UNORM, kSlotAlbedoSrv);
    createTexSrv(normalAtlas_.Get(), DXGI_FORMAT_R8G8B8A8_UNORM, kSlotNormalSrv);
    createTexSrv(depthAtlas_.Get(), DXGI_FORMAT_R16_UNORM, kSlotDepthSrv);

    {
        D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
        srv.Format = DXGI_FORMAT_UNKNOWN;
        srv.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
        srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        srv.Buffer.NumElements = tileCount;
        srv.Buffer.StructureByteStride = sizeof(Packed8Strips);
        gfx.Device()->CreateShaderResourceView(stripBuffer_.Get(), &srv, slotCpu(kSlotStripsSrv));
    }

    bakedGrid_ = grid;
    bakedTileRes_ = safeTile;
    return true;
}

bool ImpostorSample::LoadModelPreset(GfxContext& gfx, ModelPreset preset, bool resetCamera) {
    ColoredMeshData mesh{};
    switch (preset) {
    case ModelPreset::PalmTree:
        mesh = GenerateProceduralPalmTree();
        break;
    case ModelPreset::ConiferTree:
        mesh = GenerateProceduralConiferTree();
        break;
    case ModelPreset::Icosphere:
        mesh = ConvertMeshDataToColored(MeshLoader::GenerateIcosphere(4));
        break;
    default:
        return false;
    }

    if (!UploadModelToGpu(gfx, mesh)) {
        modelError_ = "Failed to upload procedural model buffers.";
        return false;
    }

    modelPreset_ = preset;
    activeModelLabel_ = mesh.sourceLabel;
    modelBoundsCenter_ = mesh.boundsCenter;
    modelBoundsRadius_ = mesh.boundsRadius;
    bakeRadius_ = modelBoundsRadius_ * 1.05f;
    atlasDirty_ = true;
    modelError_.clear();

    if (!RebuildInstances(gfx, true)) {
        modelError_ = "Failed to build forest grid instance buffer.";
        return false;
    }

    if (resetCamera) {
        camera_.FrameBounds(gridBoundsCenter_, gridBoundsRadius_);
    }
    return EnsureAtlasUpToDate(gfx);
}

bool ImpostorSample::CreateTexture2DWithUpload(
    GfxContext& gfx,
    const ImpostorTextureData& texData,
    ComPtr<ID3D12Resource>& outTex,
    uint32_t srvSlot) {
    outTex.Reset();
    if (texData.width == 0 || texData.height == 0 || texData.rgba.empty() || srvSlot >= kSrvUavCount) {
        return false;
    }

    D3D12_HEAP_PROPERTIES defaultHeap{};
    defaultHeap.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_HEAP_PROPERTIES uploadHeap{};
    uploadHeap.Type = D3D12_HEAP_TYPE_UPLOAD;

    D3D12_RESOURCE_DESC texDesc{};
    texDesc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    texDesc.Width = texData.width;
    texDesc.Height = texData.height;
    texDesc.DepthOrArraySize = 1;
    texDesc.MipLevels = 1;
    texDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    texDesc.SampleDesc.Count = 1;

    if (FAILED(gfx.Device()->CreateCommittedResource(
            &defaultHeap, D3D12_HEAP_FLAG_NONE, &texDesc,
            D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&outTex)))) {
        return false;
    }

    D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
    UINT numRows = 0;
    UINT64 rowSizeInBytes = 0;
    UINT64 totalBytes = 0;
    gfx.Device()->GetCopyableFootprints(&texDesc, 0, 1, 0, &footprint, &numRows, &rowSizeInBytes, &totalBytes);

    D3D12_RESOURCE_DESC uploadDesc{};
    uploadDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    uploadDesc.Width = totalBytes;
    uploadDesc.Height = 1;
    uploadDesc.DepthOrArraySize = 1;
    uploadDesc.MipLevels = 1;
    uploadDesc.SampleDesc.Count = 1;
    uploadDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

    ComPtr<ID3D12Resource> upload;
    if (FAILED(gfx.Device()->CreateCommittedResource(
            &uploadHeap, D3D12_HEAP_FLAG_NONE, &uploadDesc,
            D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&upload)))) {
        outTex.Reset();
        return false;
    }

    uint8_t* mapped = nullptr;
    const D3D12_RANGE emptyRead{ 0, 0 };
    if (FAILED(upload->Map(0, &emptyRead, reinterpret_cast<void**>(&mapped))) || !mapped) {
        outTex.Reset();
        return false;
    }
    const size_t srcRowPitch = static_cast<size_t>(texData.width) * 4u;
    const size_t copyBytes = std::min(srcRowPitch, static_cast<size_t>(rowSizeInBytes));
    for (UINT row = 0; row < numRows; ++row) {
        const size_t srcOff = static_cast<size_t>(row) * srcRowPitch;
        if (srcOff + copyBytes > texData.rgba.size()) {
            break;
        }
        std::memcpy(
            mapped + footprint.Offset + static_cast<UINT64>(row) * footprint.Footprint.RowPitch,
            texData.rgba.data() + srcOff,
            copyBytes);
    }
    upload->Unmap(0, nullptr);

    const bool ok = gfx.ExecuteImmediate([&](ID3D12GraphicsCommandList* cmd) {
        TransitionBarrier(cmd, outTex.Get(),
            D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST);

        D3D12_TEXTURE_COPY_LOCATION dstLoc{};
        dstLoc.pResource = outTex.Get();
        dstLoc.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        dstLoc.SubresourceIndex = 0;

        D3D12_TEXTURE_COPY_LOCATION srcLoc{};
        srcLoc.pResource = upload.Get();
        srcLoc.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        srcLoc.PlacedFootprint = footprint;

        cmd->CopyTextureRegion(&dstLoc, 0, 0, 0, &srcLoc, nullptr);

        TransitionBarrier(cmd, outTex.Get(),
            D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        return true;
    });

    if (!ok) {
        outTex.Reset();
        return false;
    }

    D3D12_SHADER_RESOURCE_VIEW_DESC srvDesc{};
    srvDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    srvDesc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    srvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    srvDesc.Texture2D.MipLevels = 1;
    const D3D12_CPU_DESCRIPTOR_HANDLE cpuHandle{
        srvUavHeap_->GetCPUDescriptorHandleForHeapStart().ptr + static_cast<SIZE_T>(srvSlot) * srvUavDescSize_
    };
    gfx.Device()->CreateShaderResourceView(outTex.Get(), &srvDesc, cpuHandle);
    return true;
}

uint32_t ImpostorSample::ResolveMaterialAlbedoSlot(uint32_t materialIndex) const {
    if (materialIndex < modelMaterials_.size()) {
        const int32_t texIdx = modelMaterials_[materialIndex].albedoTextureIndex;
        if (texIdx >= 0 && static_cast<size_t>(texIdx) < modelTextures_.size() &&
            modelTextures_[static_cast<size_t>(texIdx)]) {
            return kSlotModelTexBase + static_cast<uint32_t>(texIdx);
        }
    }
    return kSlotFallbackWhiteSrv;
}

bool ImpostorSample::LoadExternalModel(GfxContext& gfx, const std::filesystem::path& path, bool resetCamera) {
    ColoredMeshData mesh{};
    std::string err;
    if (!LoadImpostorModelFromFile(path, mesh, &err)) {
        modelError_ = err;
        return false;
    }
    if (!UploadModelToGpu(gfx, mesh)) {
        modelError_ = "Failed to upload external model buffers.";
        return false;
    }

    modelPreset_ = ModelPreset::External;
    activeModelLabel_ = mesh.sourceLabel;
    modelBoundsCenter_ = mesh.boundsCenter;
    modelBoundsRadius_ = mesh.boundsRadius;
    bakeRadius_ = modelBoundsRadius_ * 1.05f;
    atlasDirty_ = true;
    modelError_.clear();

    if (!RebuildInstances(gfx, true)) {
        modelError_ = "Failed to build forest grid instance buffer.";
        return false;
    }

    if (resetCamera) {
        camera_.FrameBounds(gridBoundsCenter_, gridBoundsRadius_);
    }
    return EnsureAtlasUpToDate(gfx);
}

bool ImpostorSample::UploadModelToGpu(GfxContext& gfx, const ColoredMeshData& mesh) {
    if (mesh.vertices.empty() || mesh.indices.empty()) {
        return false;
    }

    gfx.WaitForGpuIdle();

    if (!CreateDefaultBufferWithUpload(gfx, mesh.vertices.data(),
            mesh.vertices.size() * sizeof(ImpostorVertex),
            D3D12_RESOURCE_STATE_GENERIC_READ, vertexBuffer_) ||
        !CreateDefaultBufferWithUpload(gfx, mesh.indices.data(),
            mesh.indices.size() * sizeof(uint32_t),
            D3D12_RESOURCE_STATE_GENERIC_READ, indexBuffer_)) {
        return false;
    }

    modelTextures_.clear();
    const size_t texCount = std::min(mesh.textures.size(), static_cast<size_t>(kMaxModelTextures));
    modelTextures_.reserve(texCount);
    for (size_t i = 0; i < texCount; ++i) {
        ComPtr<ID3D12Resource> texRes;
        if (CreateTexture2DWithUpload(gfx, mesh.textures[i], texRes, kSlotModelTexBase + static_cast<uint32_t>(i))) {
            modelTextures_.push_back(std::move(texRes));
        } else {
            modelTextures_.emplace_back();
        }
    }

    modelMaterials_ = mesh.materials;
    if (modelMaterials_.empty()) {
        modelMaterials_.push_back(ImpostorMaterialData{});
    }
    modelSubmeshes_ = mesh.submeshes;
    if (modelSubmeshes_.empty()) {
        modelSubmeshes_.push_back({ 0u, static_cast<uint32_t>(mesh.indices.size()), 0u });
    }

    totalVertices_ = static_cast<uint32_t>(mesh.vertices.size());
    totalIndices_ = static_cast<uint32_t>(mesh.indices.size());
    totalTriangles_ = totalIndices_ / 3u;
    gpuProfiler_.ResetHistory();
    abBenchmark_.ClearSnapshots();
    liveSnapshot_ = {};
    return true;
}

bool ImpostorSample::RebuildInstances(GfxContext& gfx, bool updateClipPlanes) {
    std::vector<ImpostorGpuInstance> instances;
    BuildForestGridInstances(
        static_cast<uint32_t>(gridSize_),
        gridSpacing_,
        randomYRotation_,
        modelBoundsCenter_,
        modelBoundsRadius_,
        instances,
        gridBoundsCenter_,
        gridBoundsRadius_
    );

    gfx.WaitForGpuIdle();
    if (!CreateDefaultBufferWithUpload(gfx, instances.data(),
            instances.size() * sizeof(ImpostorGpuInstance),
            D3D12_RESOURCE_STATE_GENERIC_READ, instanceBuffer_)) {
        return false;
    }

    instanceCount_ = static_cast<uint32_t>(instances.size());
    if (updateClipPlanes) {
        const float minFar = std::max(50.0f, gridBoundsRadius_ * 120.0f);
        if (camera_.FarZ() < minFar) {
            camera_.SetClipPlanes(camera_.NearZ(), minFar);
        }
    }

    gpuProfiler_.ResetHistory();
    abBenchmark_.ClearSnapshots();
    liveSnapshot_ = {};
    return true;
}

bool ImpostorSample::EnsureAtlasUpToDate(GfxContext& gfx) {
    const uint32_t desiredGrid = kAtlasGridChoices[std::clamp(atlasGridIndex_, 0, 4)];
    const uint32_t desiredTile = std::min(kTileResChoices[std::clamp(tileResIndex_, 0, 2)], kMaxAtlasDim / desiredGrid);
    const RenderPath targetMapping = (renderPath_ == RenderPath::OriginalMesh)
        ? bakedMappingKind_
        : renderPath_;

    if (!atlasDirty_ &&
        albedoAtlas_ &&
        bakedGrid_ == desiredGrid &&
        bakedTileRes_ == desiredTile &&
        bakedMappingKind_ == targetMapping) {
        return true;
    }

    bakedMappingKind_ = targetMapping;
    return BakeAtlas(gfx);
}

bool ImpostorSample::BakeAtlas(GfxContext& gfx) {
    if (!vertexBuffer_ || !indexBuffer_ || totalIndices_ == 0) {
        return false;
    }

    const auto tStart = std::chrono::steady_clock::now();
    gfx.WaitForGpuIdle();

    const uint32_t desiredGrid = kAtlasGridChoices[std::clamp(atlasGridIndex_, 0, 4)];
    const uint32_t desiredTile = std::min(kTileResChoices[std::clamp(tileResIndex_, 0, 2)], kMaxAtlasDim / desiredGrid);
    if (!CreateAtlasResources(gfx, desiredGrid, desiredTile)) {
        return false;
    }

    const uint32_t grid = bakedGrid_;
    const uint32_t tileRes = bakedTileRes_;
    const uint32_t atlasSize = grid * tileRes;
    const UINT rtvStep = gfx.Device()->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    const UINT dsvStep = gfx.Device()->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_DSV);
    const D3D12_CPU_DESCRIPTOR_HANDLE rtvBase = rtvHeap_->GetCPUDescriptorHandleForHeapStart();
    const D3D12_CPU_DESCRIPTOR_HANDLE rtvs[3] = {
        { rtvBase.ptr + 0 * rtvStep },
        { rtvBase.ptr + 1 * rtvStep },
        { rtvBase.ptr + 2 * rtvStep },
    };
    const D3D12_CPU_DESCRIPTOR_HANDLE bakeDsv = { dsvHeap_->GetCPUDescriptorHandleForHeapStart().ptr + dsvStep };

    const bool ok = gfx.ExecuteImmediate([&](ID3D12GraphicsCommandList* cmd) {
        // 1. Clear MRT atlases & depth
        const float clearZero[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
        const float clearDepthRt[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
        cmd->ClearRenderTargetView(rtvs[0], clearZero, 0, nullptr);
        cmd->ClearRenderTargetView(rtvs[1], clearZero, 0, nullptr);
        cmd->ClearRenderTargetView(rtvs[2], clearDepthRt, 0, nullptr);
        cmd->ClearDepthStencilView(bakeDsv, D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0, 0, nullptr);

        ID3D12DescriptorHeap* heaps[] = { srvUavHeap_.Get() };
        cmd->SetDescriptorHeaps(1, heaps);
        const D3D12_GPU_DESCRIPTOR_HANDLE gpuBase = srvUavHeap_->GetGPUDescriptorHandleForHeapStart();

        cmd->SetGraphicsRootSignature(bakeRootSig_.Get());
        cmd->SetPipelineState(bakePso_.Get());
        cmd->OMSetRenderTargets(3, rtvs, FALSE, &bakeDsv);

        D3D12_VERTEX_BUFFER_VIEW vbv{};
        vbv.BufferLocation = vertexBuffer_->GetGPUVirtualAddress();
        vbv.SizeInBytes = totalVertices_ * sizeof(ImpostorVertex);
        vbv.StrideInBytes = sizeof(ImpostorVertex);

        D3D12_INDEX_BUFFER_VIEW ibv{};
        ibv.BufferLocation = indexBuffer_->GetGPUVirtualAddress();
        ibv.SizeInBytes = totalIndices_ * sizeof(uint32_t);
        ibv.Format = DXGI_FORMAT_R32_UINT;

        cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        cmd->IASetVertexBuffers(0, 1, &vbv);
        cmd->IASetIndexBuffer(&ibv);

        const XMVECTOR centerV = XMLoadFloat3(&modelBoundsCenter_);
        const XMMATRIX proj = XMMatrixOrthographicRH(
            2.0f * bakeRadius_, 2.0f * bakeRadius_, bakeRadius_, bakeRadius_ * 3.0f);

        const uint32_t totalTiles = grid * grid;
        for (uint32_t tileIdx = 0; tileIdx < totalTiles; ++tileIdx) {
            const uint32_t tx = tileIdx % grid;
            const uint32_t ty = tileIdx / grid;

            const D3D12_VIEWPORT vp{
                static_cast<float>(tx * tileRes),
                static_cast<float>(ty * tileRes),
                static_cast<float>(tileRes),
                static_cast<float>(tileRes),
                0.0f,
                1.0f
            };
            const D3D12_RECT sc{
                static_cast<LONG>(tx * tileRes),
                static_cast<LONG>(ty * tileRes),
                static_cast<LONG>((tx + 1u) * tileRes),
                static_cast<LONG>((ty + 1u) * tileRes)
            };
            cmd->RSSetViewports(1, &vp);
            cmd->RSSetScissorRects(1, &sc);

            const XMFLOAT3 dir = GetTileBakeDirection(tileIdx, grid, bakedMappingKind_);
            XMFLOAT3 right{}, up{};
            BuildOrthonormalBasis(dir, right, up);
            const XMVECTOR dirV = XMLoadFloat3(&dir);
            const XMVECTOR upV = XMLoadFloat3(&up);
            const XMVECTOR eyeV = centerV + dirV * (bakeRadius_ * 2.0f);
            const XMMATRIX view = XMMatrixLookAtRH(eyeV, centerV, upV);
            const XMMATRIX vpMat = XMMatrixMultiply(view, proj);

            for (const ImpostorSubmesh& sub : modelSubmeshes_) {
                if (sub.indexCount == 0) {
                    continue;
                }
                const ImpostorMaterialData& mat =
                    (sub.materialIndex < modelMaterials_.size())
                        ? modelMaterials_[sub.materialIndex]
                        : modelMaterials_[0];
                const uint32_t texSlot = ResolveMaterialAlbedoSlot(sub.materialIndex);

                BakeConstantsGpu bc{};
                XMStoreFloat4x4(&bc.viewProj, vpMat);
                bc.baseColorFactor = {
                    mat.baseColorFactor[0], mat.baseColorFactor[1],
                    mat.baseColorFactor[2], mat.baseColorFactor[3]
                };
                bc.alphaCutoff = mat.alphaCutoff;
                bc.useAlphaMask = mat.alphaMask ? 1u : 0u;
                cmd->SetGraphicsRoot32BitConstants(0, sizeof(BakeConstantsGpu) / 4, &bc, 0);
                cmd->SetGraphicsRootDescriptorTable(
                    1, { gpuBase.ptr + static_cast<SIZE_T>(texSlot) * srvUavDescSize_ });
                cmd->DrawIndexedInstanced(sub.indexCount, 1, sub.indexOffset, 0, 0);
            }
        }

        // 2. Transition source atlases for Compute dilation & 8-Strip extraction
        TransitionBarrier(cmd, srcAlbedoTex_.Get(),
            D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        TransitionBarrier(cmd, srcNormalTex_.Get(),
            D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        TransitionBarrier(cmd, depthAtlas_.Get(),
            D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        TransitionBarrier(cmd, stripBuffer_.Get(),
            D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);

        cmd->SetComputeRootSignature(preprocessRootSig_.Get());

        const PreprocessConstantsGpu pc{ grid, tileRes, alphaCutoff_, 0u };
        cmd->SetComputeRoot32BitConstants(0, sizeof(PreprocessConstantsGpu) / 4, &pc, 0);
        cmd->SetComputeRootDescriptorTable(1, { gpuBase.ptr + kSlotSrcAlbedoSrv * srvUavDescSize_ });
        cmd->SetComputeRootDescriptorTable(2, { gpuBase.ptr + kSlotDstAlbedoUav * srvUavDescSize_ });

        cmd->SetPipelineState(dilationPso_.Get());
        cmd->Dispatch((atlasSize + 7u) / 8u, (atlasSize + 7u) / 8u, 1u);

        cmd->SetPipelineState(extractStripsPso_.Get());
        cmd->Dispatch(grid, grid, 1u);

        // 3. Transition final atlases & strip buffer for rendering
        TransitionBarrier(cmd, albedoAtlas_.Get(),
            D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        TransitionBarrier(cmd, normalAtlas_.Get(),
            D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        TransitionBarrier(cmd, stripBuffer_.Get(),
            D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
            D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        return true;
    });

    if (ok) {
        atlasDirty_ = false;
        const auto tEnd = std::chrono::steady_clock::now();
        lastBakeMs_ = std::chrono::duration<double, std::milli>(tEnd - tStart).count();
    }
    return ok;
}

void ImpostorSample::RefreshExternalModelList() {
    externalModelPaths_ = MeshLoader::ScanExternalModels();
    if (externalModelPaths_.empty()) {
        selectedExternalIndex_ = -1;
    } else if (selectedExternalIndex_ >= static_cast<int>(externalModelPaths_.size())) {
        selectedExternalIndex_ = 0;
    }
}

void ImpostorSample::SetRenderPath(RenderPath path) {
    if (path == renderPath_) {
        return;
    }
    renderPath_ = path;
    if (path != RenderPath::OriginalMesh && path != bakedMappingKind_) {
        atlasDirty_ = true;
    }
    gpuProfiler_.ResetHistory();
    liveSnapshot_ = {};
}

bool ImpostorSample::SetGridConfig(GfxContext& gfx, uint32_t gridSize, float spacing, bool randomYRot) {
    gridSize_ = static_cast<int>(std::clamp(gridSize, 1u, 32u));
    gridSpacing_ = std::clamp(spacing, 0.5f, 4.0f);
    randomYRotation_ = randomYRot;
    return RebuildInstances(gfx, true);
}

XMFLOAT3 ImpostorSample::ComputeLightDir() const {
    const float az = XMConvertToRadians(lightAzimuthDeg_);
    const float el = XMConvertToRadians(lightElevationDeg_);
    const float ce = std::cos(el);
    return { ce * std::sin(az), std::sin(el), ce * std::cos(az) };
}

GpuPathSnapshot ImpostorSample::BuildLiveSnapshot(bool prepassRan) const {
    const GpuPassMetrics& m0 = gpuProfiler_.Metrics(0);
    const GpuPassMetrics& m1 = gpuProfiler_.Metrics(1);

    GpuPathSnapshot s{};
    s.valid = m1.valid;
    s.cameraHash = ComputeCameraPoseHash(camera_.Position(), camera_.Forward());

    if (prepassRan && m0.valid) {
        s.gpuLastMs = m0.lastMs + m1.lastMs;
        s.gpuSubPass0Ms = m0.avgMs;
        s.gpuSubPass1Ms = m1.avgMs;
        s.gpuTotalMs = m0.avgMs + m1.avgMs;
        s.emittedPrimitives = m1.iaPrimitives;
        s.cInvocations = m0.cInvocations + m1.cInvocations;
        s.cPrimitives = m0.cPrimitives + m1.cPrimitives;
        s.vsInvocations = m0.vsInvocations + m1.vsInvocations;
        s.psInvocations = m0.psInvocations + m1.psInvocations;
    } else {
        s.gpuLastMs = m1.lastMs;
        s.gpuSubPass0Ms = 0.0;
        s.gpuSubPass1Ms = m1.avgMs;
        s.gpuTotalMs = m1.avgMs;
        s.emittedPrimitives = m1.iaPrimitives;
        s.cInvocations = m1.cInvocations;
        s.cPrimitives = m1.cPrimitives;
        s.vsInvocations = m1.vsInvocations;
        s.psInvocations = m1.psInvocations;
    }
    return s;
}

void ImpostorSample::ApplyAbConfigForSlot(uint32_t slot) {
    if (abPreset_ == AbComparePreset::ImpostorVsOriginal) {
        renderPath_ = (slot == 0u) ? abImpostorPath_ : RenderPath::OriginalMesh;
        geomMode_ = savedConfigBeforeAb_.geomMode;
        blendMode_ = savedConfigBeforeAb_.blendMode;
    } else if (abPreset_ == AbComparePreset::EightStripVsQuad) {
        renderPath_ = abImpostorPath_;
        geomMode_ = (slot == 0u) ? CardGeomMode::EightStrip : CardGeomMode::Quad;
        blendMode_ = savedConfigBeforeAb_.blendMode;
    } else {
        renderPath_ = abImpostorPath_;
        geomMode_ = savedConfigBeforeAb_.geomMode;
        blendMode_ = (slot == 0u) ? BlendMode::ThreeFrameParallax : BlendMode::ThreeFrame;
    }
}

void ImpostorSample::StartAbBenchmark() {
    savedConfigBeforeAb_ = { renderPath_, blendMode_, geomMode_ };
    abImpostorPath_ = (renderPath_ == RenderPath::OriginalMesh)
        ? bakedMappingKind_
        : renderPath_;
    abWasRunning_ = true;
    abBenchmark_.Start(0u, gpuProfiler_);
    ApplyAbConfigForSlot(0u);
    liveSnapshot_ = {};
}

void ImpostorSample::OnResize(GfxContext& gfx, uint32_t width, uint32_t height) {
    CreateScreenResources(gfx, width, height);
    if (height > 0) {
        camera_.SetAspectRatio(static_cast<float>(width) / static_cast<float>(height));
    }
}

void ImpostorSample::OnUpdate(const FrameContext& frame) {
    if (!abBenchmark_.IsRunning()) {
        camera_.UpdateFromImGui(frame.deltaSeconds, frame.width, frame.height);
    }
}

void ImpostorSample::OnRender(GfxContext& gfx, const FrameContext& frame) {
    if (renderPath_ != RenderPath::OriginalMesh) {
        EnsureAtlasUpToDate(gfx);
    }

    const uint32_t fi = frame.frameIndex % GfxContext::kBackBufferCount;
    gpuProfiler_.ResolveCompletedFrame(fi);
    liveSnapshot_ = BuildLiveSnapshot(lastFramePrepassRan_);

    if (abBenchmark_.IsRunning()) {
        const uint32_t curSlot = (abBenchmark_.phase == GpuAbPhase::WarmupA ||
                                  abBenchmark_.phase == GpuAbPhase::SampleA) ? 0u : 1u;
        bool pathChanged = false;
        const uint32_t nextSlot = abBenchmark_.Tick(curSlot, liveSnapshot_, gpuProfiler_, pathChanged);
        if (!abBenchmark_.IsRunning()) {
            // Finished: restore user's original config
            renderPath_ = savedConfigBeforeAb_.renderPath;
            blendMode_ = savedConfigBeforeAb_.blendMode;
            geomMode_ = savedConfigBeforeAb_.geomMode;
            abWasRunning_ = false;
            liveSnapshot_ = {};
        } else if (pathChanged) {
            ApplyAbConfigForSlot(nextSlot);
            liveSnapshot_ = {};
        }
    }

    const XMMATRIX viewProj = camera_.ViewProjectionMatrix();
    const XMFLOAT3 camPos = camera_.Position();
    const XMFLOAT3 lightDir = ComputeLightDir();
    const float aspect = (frame.height > 0)
        ? (static_cast<float>(frame.width) / static_cast<float>(frame.height))
        : (16.0f / 9.0f);

    // Update scene CB
    {
        ImpostorSceneConstantsGpu cb{};
        XMStoreFloat4x4(&cb.viewProj, viewProj);
        cb.cameraPos = { camPos.x, camPos.y, camPos.z, aspect };
        cb.lightDir = { lightDir.x, lightDir.y, lightDir.z, 0.0f };
        cb.modelCenterRadius = { modelBoundsCenter_.x, modelBoundsCenter_.y, modelBoundsCenter_.z, bakeRadius_ };
        cb.atlasGrid = bakedGrid_;
        cb.tileRes = bakedTileRes_;
        cb.renderPath = static_cast<uint32_t>(renderPath_);
        cb.blendMode = static_cast<uint32_t>(blendMode_);
        cb.geomMode = static_cast<uint32_t>(geomMode_);
        cb.vizMode = static_cast<uint32_t>(vizMode_);
        cb.billboardYLocked = billboardYLocked_ ? 1u : 0u;
        cb.atlasChannel = atlasChannel_;
        cb.alphaCutoff = alphaCutoff_;
        cb.parallaxStrength = parallaxStrength_;
        cb.showAtlasStrips = showAtlasStrips_ ? 1u : 0u;

        void* mapped = nullptr;
        const D3D12_RANGE emptyRead{ 0, 0 };
        if (SUCCEEDED(sceneConstantBuffers_[fi]->Map(0, &emptyRead, &mapped)) && mapped) {
            std::memcpy(mapped, &cb, sizeof(cb));
            sceneConstantBuffers_[fi]->Unmap(0, nullptr);
        }
    }

    ID3D12DescriptorHeap* heaps[] = { srvUavHeap_.Get() };
    frame.cmdList->SetDescriptorHeaps(1, heaps);

    const D3D12_VIEWPORT vp{
        0.0f, 0.0f, static_cast<float>(frame.width), static_cast<float>(frame.height), 0.0f, 1.0f
    };
    const D3D12_RECT sc{ 0, 0, static_cast<LONG>(frame.width), static_cast<LONG>(frame.height) };
    frame.cmdList->RSSetViewports(1, &vp);
    frame.cmdList->RSSetScissorRects(1, &sc);

    const D3D12_GPU_DESCRIPTOR_HANDLE gpuBase = srvUavHeap_->GetGPUDescriptorHandleForHeapStart();
    const D3D12_CPU_DESCRIPTOR_HANDLE mainDsv = dsvHeap_->GetCPUDescriptorHandleForHeapStart();
    const UINT rtvStep = gfx.Device()->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);

    // 1. Atlas Preview mode (fullscreen overlay)
    if (vizMode_ == VizMode::AtlasPreview) {
        const float clearCol[4] = { 0.07f, 0.08f, 0.11f, 1.0f };
        frame.cmdList->ClearRenderTargetView(frame.backBufferRtv, clearCol, 0, nullptr);
        frame.cmdList->OMSetRenderTargets(1, &frame.backBufferRtv, FALSE, nullptr);
        frame.cmdList->SetGraphicsRootSignature(overlayRootSig_.Get());
        frame.cmdList->SetPipelineState(atlasPreviewPso_.Get());
        frame.cmdList->SetGraphicsRootConstantBufferView(0, sceneConstantBuffers_[fi]->GetGPUVirtualAddress());
        frame.cmdList->SetGraphicsRootDescriptorTable(1, { gpuBase.ptr + kSlotAlbedoSrv * srvUavDescSize_ });
        frame.cmdList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        frame.cmdList->DrawInstanced(3, 1, 0, 0);
        lastFramePrepassRan_ = false;
        return;
    }

    // 2. Overdraw Heatmap mode (additive into R16_FLOAT, then resolve to backbuffer)
    if (vizMode_ == VizMode::Overdraw && overdrawTex_) {
        TransitionBarrier(frame.cmdList, overdrawTex_.Get(), overdrawState_, D3D12_RESOURCE_STATE_RENDER_TARGET);
        overdrawState_ = D3D12_RESOURCE_STATE_RENDER_TARGET;

        const D3D12_CPU_DESCRIPTOR_HANDLE odRtv = {
            rtvHeap_->GetCPUDescriptorHandleForHeapStart().ptr + static_cast<SIZE_T>(3) * rtvStep
        };
        const float zero[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
        frame.cmdList->ClearRenderTargetView(odRtv, zero, 0, nullptr);
        frame.cmdList->OMSetRenderTargets(1, &odRtv, FALSE, nullptr);

        gpuProfiler_.BeginPass(frame.cmdList, fi, 1);
        if (renderPath_ == RenderPath::OriginalMesh) {
            D3D12_VERTEX_BUFFER_VIEW vbv{
                vertexBuffer_->GetGPUVirtualAddress(), totalVertices_ * sizeof(ImpostorVertex), sizeof(ImpostorVertex)
            };
            D3D12_INDEX_BUFFER_VIEW ibv{
                indexBuffer_->GetGPUVirtualAddress(), totalIndices_ * sizeof(uint32_t), DXGI_FORMAT_R32_UINT
            };
            frame.cmdList->SetGraphicsRootSignature(meshRootSig_.Get());
            frame.cmdList->SetPipelineState(meshOverdrawPso_.Get());
            frame.cmdList->SetGraphicsRootConstantBufferView(0, sceneConstantBuffers_[fi]->GetGPUVirtualAddress());
            frame.cmdList->SetGraphicsRootShaderResourceView(1, instanceBuffer_->GetGPUVirtualAddress());
            frame.cmdList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            frame.cmdList->IASetVertexBuffers(0, 1, &vbv);
            frame.cmdList->IASetIndexBuffer(&ibv);
            for (const ImpostorSubmesh& sub : modelSubmeshes_) {
                if (sub.indexCount == 0) continue;
                const ImpostorMaterialData& mat =
                    (sub.materialIndex < modelMaterials_.size())
                        ? modelMaterials_[sub.materialIndex]
                        : modelMaterials_[0];
                const uint32_t texSlot = ResolveMaterialAlbedoSlot(sub.materialIndex);
                MeshMaterialConstantsGpu mc{};
                mc.baseColorFactor = {
                    mat.baseColorFactor[0], mat.baseColorFactor[1],
                    mat.baseColorFactor[2], mat.baseColorFactor[3]
                };
                mc.alphaCutoff = mat.alphaCutoff;
                mc.useAlphaMask = mat.alphaMask ? 1u : 0u;
                frame.cmdList->SetGraphicsRoot32BitConstants(2, sizeof(MeshMaterialConstantsGpu) / 4, &mc, 0);
                frame.cmdList->SetGraphicsRootDescriptorTable(
                    3, { gpuBase.ptr + static_cast<SIZE_T>(texSlot) * srvUavDescSize_ });
                frame.cmdList->DrawIndexedInstanced(sub.indexCount, instanceCount_, sub.indexOffset, 0, 0);
            }
        } else {
            const UINT vertCount = (geomMode_ == CardGeomMode::EightStrip) ? 48u : 6u;
            frame.cmdList->SetGraphicsRootSignature(cardRootSig_.Get());
            frame.cmdList->SetPipelineState(cardOverdrawPso_.Get());
            frame.cmdList->SetGraphicsRootConstantBufferView(0, sceneConstantBuffers_[fi]->GetGPUVirtualAddress());
            frame.cmdList->SetGraphicsRootDescriptorTable(1, { gpuBase.ptr + kSlotAlbedoSrv * srvUavDescSize_ });
            frame.cmdList->SetGraphicsRootShaderResourceView(2, instanceBuffer_->GetGPUVirtualAddress());
            frame.cmdList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            frame.cmdList->DrawInstanced(vertCount, instanceCount_, 0, 0);
        }
        gpuProfiler_.EndPass(frame.cmdList, fi, 1);

        TransitionBarrier(frame.cmdList, overdrawTex_.Get(), overdrawState_, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        overdrawState_ = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;

        frame.cmdList->OMSetRenderTargets(1, &frame.backBufferRtv, FALSE, nullptr);
        frame.cmdList->SetGraphicsRootSignature(overlayRootSig_.Get());
        frame.cmdList->SetPipelineState(overdrawResolvePso_.Get());
        frame.cmdList->SetGraphicsRootConstantBufferView(0, sceneConstantBuffers_[fi]->GetGPUVirtualAddress());
        frame.cmdList->SetGraphicsRootDescriptorTable(1, { gpuBase.ptr + kSlotAlbedoSrv * srvUavDescSize_ });
        frame.cmdList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        frame.cmdList->DrawInstanced(3, 1, 0, 0);
        lastFramePrepassRan_ = false;
        return;
    }

    // 3. Standard Shaded / Wireframe / Normal / Depth rendering
    const float clearColor[4] = { 0.08f, 0.10f, 0.14f, 1.0f };
    frame.cmdList->ClearRenderTargetView(frame.backBufferRtv, clearColor, 0, nullptr);
    frame.cmdList->ClearDepthStencilView(mainDsv, D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0, 0, nullptr);
    frame.cmdList->OMSetRenderTargets(1, &frame.backBufferRtv, FALSE, &mainDsv);

    bool ranPrepass = false;
    if (renderPath_ == RenderPath::OriginalMesh) {
        D3D12_VERTEX_BUFFER_VIEW vbv{
            vertexBuffer_->GetGPUVirtualAddress(), totalVertices_ * sizeof(ImpostorVertex), sizeof(ImpostorVertex)
        };
        D3D12_INDEX_BUFFER_VIEW ibv{
            indexBuffer_->GetGPUVirtualAddress(), totalIndices_ * sizeof(uint32_t), DXGI_FORMAT_R32_UINT
        };
        ID3D12PipelineState* pso = (vizMode_ == VizMode::Wireframe) ? meshWireframePso_.Get() : meshSolidPso_.Get();
        frame.cmdList->SetGraphicsRootSignature(meshRootSig_.Get());
        frame.cmdList->SetPipelineState(pso);
        frame.cmdList->SetGraphicsRootConstantBufferView(0, sceneConstantBuffers_[fi]->GetGPUVirtualAddress());
        frame.cmdList->SetGraphicsRootShaderResourceView(1, instanceBuffer_->GetGPUVirtualAddress());
        frame.cmdList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        frame.cmdList->IASetVertexBuffers(0, 1, &vbv);
        frame.cmdList->IASetIndexBuffer(&ibv);

        gpuProfiler_.BeginPass(frame.cmdList, fi, 1);
        for (const ImpostorSubmesh& sub : modelSubmeshes_) {
            if (sub.indexCount == 0) continue;
            const ImpostorMaterialData& mat =
                (sub.materialIndex < modelMaterials_.size())
                    ? modelMaterials_[sub.materialIndex]
                    : modelMaterials_[0];
            const uint32_t texSlot = ResolveMaterialAlbedoSlot(sub.materialIndex);
            MeshMaterialConstantsGpu mc{};
            mc.baseColorFactor = {
                mat.baseColorFactor[0], mat.baseColorFactor[1],
                mat.baseColorFactor[2], mat.baseColorFactor[3]
            };
            mc.alphaCutoff = mat.alphaCutoff;
            mc.useAlphaMask = mat.alphaMask ? 1u : 0u;
            frame.cmdList->SetGraphicsRoot32BitConstants(2, sizeof(MeshMaterialConstantsGpu) / 4, &mc, 0);
            frame.cmdList->SetGraphicsRootDescriptorTable(
                3, { gpuBase.ptr + static_cast<SIZE_T>(texSlot) * srvUavDescSize_ });
            frame.cmdList->DrawIndexedInstanced(sub.indexCount, instanceCount_, sub.indexOffset, 0, 0);
        }
        gpuProfiler_.EndPass(frame.cmdList, fi, 1);
    } else {
        const UINT vertCount = (geomMode_ == CardGeomMode::EightStrip) ? 48u : 6u;
        frame.cmdList->SetGraphicsRootSignature(cardRootSig_.Get());
        frame.cmdList->SetGraphicsRootConstantBufferView(0, sceneConstantBuffers_[fi]->GetGPUVirtualAddress());
        frame.cmdList->SetGraphicsRootDescriptorTable(1, { gpuBase.ptr + kSlotAlbedoSrv * srvUavDescSize_ });
        frame.cmdList->SetGraphicsRootShaderResourceView(2, instanceBuffer_->GetGPUVirtualAddress());
        frame.cmdList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

        if (enableDepthPrepass_ && !enableConservativeDepthOut_ && vizMode_ != VizMode::Wireframe) {
            ranPrepass = true;
            frame.cmdList->OMSetRenderTargets(0, nullptr, FALSE, &mainDsv);
            frame.cmdList->SetPipelineState(cardDepthOnlyPso_.Get());
            gpuProfiler_.BeginPass(frame.cmdList, fi, 0);
            frame.cmdList->DrawInstanced(vertCount, instanceCount_, 0, 0);
            gpuProfiler_.EndPass(frame.cmdList, fi, 0);
            frame.cmdList->OMSetRenderTargets(1, &frame.backBufferRtv, FALSE, &mainDsv);
        }

        ID3D12PipelineState* pso = cardSolidPso_.Get();
        if (vizMode_ == VizMode::Wireframe) {
            pso = cardWireframePso_.Get();
        } else if (enableConservativeDepthOut_) {
            pso = ranPrepass ? cardDepthOutPrepassPso_.Get() : cardDepthOutPso_.Get();
        } else if (ranPrepass) {
            pso = cardSolidPrepassPso_.Get();
        }

        frame.cmdList->SetPipelineState(pso);
        gpuProfiler_.BeginPass(frame.cmdList, fi, 1);
        frame.cmdList->DrawInstanced(vertCount, instanceCount_, 0, 0);
        gpuProfiler_.EndPass(frame.cmdList, fi, 1);
    }

    lastFramePrepassRan_ = ranPrepass;
}

void ImpostorSample::OnGui(GfxContext& gfx) {
    const float em = ImGui::GetFontSize();
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(ImVec2(em * 0.75f, em * 4.6f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(em * 25.5f, 0.0f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSizeConstraints(
        ImVec2(em * 22.0f, 0.0f),
        ImVec2(em * 48.0f, std::max(em * 12.0f, viewport->WorkSize.y - em * 5.2f))
    );

    if (!ImGui::Begin("Impostor Controls")) {
        ImGui::End();
        return;
    }

    const bool runningAb = abBenchmark_.IsRunning();
    const bool isOriginal = (renderPath_ == RenderPath::OriginalMesh);
    const bool isOct = (renderPath_ == RenderPath::HemiOctahedral || renderPath_ == RenderPath::FullOctahedral);

    // 1. Render Path
    if (ImGui::CollapsingHeader("Render Path", ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::BeginDisabled(runningAb);
        int rp = static_cast<int>(renderPath_);
        const char* rpNames[] = {
            "Original Mesh",
            "Billboard (Single View)",
            "Cylindrical / Turntable",
            "Hemi-Octahedral Impostor",
            "Full Octahedral Impostor",
        };
        if (ImGui::Combo("Path", &rp, rpNames, _countof(rpNames))) {
            SetRenderPath(static_cast<RenderPath>(rp));
        }
        ImGui::EndDisabled();
    }

    // 2. Impostor Options
    if (ImGui::CollapsingHeader("Impostor Options", ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::BeginDisabled(isOriginal || runningAb);
        int gm = static_cast<int>(geomMode_);
        if (ImGui::RadioButton("1 Quad (2T)", &gm, 0)) {
            geomMode_ = CardGeomMode::Quad;
        }
        ImGui::SameLine();
        if (ImGui::RadioButton("8-Strip (16T)", &gm, 1)) {
            geomMode_ = CardGeomMode::EightStrip;
        }

        if (renderPath_ == RenderPath::Billboard) {
            ImGui::Checkbox("Y-Axis Locked Billboard", &billboardYLocked_);
        }

        ImGui::BeginDisabled(!isOct && renderPath_ != RenderPath::Cylindrical);
        int bm = static_cast<int>(blendMode_);
        const char* bmNames[] = { "Nearest (1 Frame)", "3-Frame Barycentric Blend", "3-Frame + Depth Parallax" };
        if (ImGui::Combo("Sampling", &bm, bmNames, _countof(bmNames))) {
            blendMode_ = static_cast<BlendMode>(bm);
        }
        if (blendMode_ == BlendMode::ThreeFrameParallax && isOct) {
            ImGui::SliderFloat("Parallax Strength", &parallaxStrength_, 0.0f, 1.5f, "%.2f");
        }
        ImGui::EndDisabled();

        ImGui::SliderFloat("Alpha Cutoff", &alphaCutoff_, 0.05f, 0.95f, "%.2f");
        ImGui::Checkbox("Depth Prepass (Z-Prepass)", &enableDepthPrepass_);
        ImGui::Checkbox("Conservative SV_Depth Output", &enableConservativeDepthOut_);
        ImGui::EndDisabled();
    }

    // 3. Atlas Bake
    if (ImGui::CollapsingHeader("Atlas Bake")) {
        ImGui::BeginDisabled(runningAb);
        if (ImGui::Combo("Atlas Grid", &atlasGridIndex_, kAtlasGridLabels, _countof(kAtlasGridLabels))) {
            atlasDirty_ = true;
        }
        if (ImGui::Combo("Tile Res", &tileResIndex_, kTileResLabels, _countof(kTileResLabels))) {
            atlasDirty_ = true;
        }
        if (ImGui::Button("Rebake Now")) {
            atlasDirty_ = true;
            EnsureAtlasUpToDate(gfx);
        }
        ImGui::SameLine();
        const uint32_t atlasPx = bakedGrid_ * bakedTileRes_;
        const double atlasMb = (static_cast<double>(atlasPx) * atlasPx * 10.0) / (1024.0 * 1024.0);
        ImGui::TextDisabled("%ux%u | %.1f MB | %.2f ms", atlasPx, atlasPx, atlasMb, lastBakeMs_);
        ImGui::EndDisabled();
    }

    // 4. Visualization & Lighting
    if (ImGui::CollapsingHeader("Visualization", ImGuiTreeNodeFlags_DefaultOpen)) {
        int vm = static_cast<int>(vizMode_);
        const char* vmNames[] = {
            "Shaded (Dynamic Light)",
            "Wireframe",
            "Overdraw Heatmap",
            "Normal",
            "Depth",
            "Atlas Preview",
        };
        if (ImGui::Combo("Mode", &vm, vmNames, _countof(vmNames))) {
            vizMode_ = static_cast<VizMode>(vm);
        }
        if (vizMode_ == VizMode::AtlasPreview) {
            int ch = static_cast<int>(atlasChannel_);
            const char* chNames[] = { "Albedo + Alpha", "Object Normal", "Linear Depth" };
            if (ImGui::Combo("Channel", &ch, chNames, _countof(chNames))) {
                atlasChannel_ = static_cast<uint32_t>(ch);
            }
            ImGui::Checkbox("Show 8-Strip Overlay", &showAtlasStrips_);
        } else if (vizMode_ == VizMode::Shaded) {
            ImGui::SliderFloat("Light Azimuth", &lightAzimuthDeg_, 0.0f, 360.0f, "%.0f deg");
            ImGui::SliderFloat("Light Elevation", &lightElevationDeg_, 5.0f, 89.0f, "%.0f deg");
        }
    }

    // 5. Camera & Forest Grid
    if (ImGui::CollapsingHeader("Forest Grid & Camera", ImGuiTreeNodeFlags_DefaultOpen)) {
        int camMode = static_cast<int>(camera_.Mode());
        if (ImGui::RadioButton("Orbit", &camMode, 0)) camera_.SetMode(CameraMode::Orbit);
        ImGui::SameLine();
        if (ImGui::RadioButton("Fly", &camMode, 1)) camera_.SetMode(CameraMode::Fly);
        ImGui::SameLine();
        if (ImGui::Button("Frame Grid")) camera_.FrameBounds(gridBoundsCenter_, gridBoundsRadius_);

        bool gridChanged = false;
        ImGui::BeginDisabled(runningAb);
        gridChanged |= ImGui::SliderInt("Grid Size (N x N)", &gridSize_, 1, 32);
        gridChanged |= ImGui::SliderFloat("Spacing", &gridSpacing_, 0.5f, 4.0f, "%.2fx");
        gridChanged |= ImGui::Checkbox("Random Y Rotation", &randomYRotation_);
        ImGui::EndDisabled();
        ImGui::Text("Instances: %ux%u = %u", gridSize_, gridSize_, instanceCount_);
        if (gridChanged) {
            RebuildInstances(gfx, true);
        }
    }

    // 6. Model Source
    if (ImGui::CollapsingHeader("Model Source")) {
        ImGui::Text("Active: %s (%u tris, %zu sub, %zu tex)",
            activeModelLabel_.c_str(), totalTriangles_, modelSubmeshes_.size(), modelTextures_.size());
        ImGui::BeginDisabled(runningAb);
        const std::filesystem::path treesDir = MeshLoader::ResolveExternalAssetsDirectory() / "trees";
        const std::filesystem::path q1 = treesDir / "quiver_tree_01" / "quiver_tree_01_1k.gltf";
        const std::filesystem::path q2 = treesDir / "quiver_tree_02" / "quiver_tree_02_1k.gltf";
        std::error_code ec;
        const bool hasQ1 = std::filesystem::exists(q1, ec);
        const bool hasQ2 = std::filesystem::exists(q2, ec);
        if (hasQ1 || hasQ2) {
            if (hasQ1 && ImGui::Button("Quiver Tree 01")) LoadExternalModel(gfx, q1, true);
            if (hasQ1 && hasQ2) ImGui::SameLine();
            if (hasQ2 && ImGui::Button("Quiver Tree 02")) LoadExternalModel(gfx, q2, true);
        }
        if (ImGui::Button("Palm Tree")) LoadModelPreset(gfx, ModelPreset::PalmTree, true);
        ImGui::SameLine();
        if (ImGui::Button("Conifer")) LoadModelPreset(gfx, ModelPreset::ConiferTree, true);
        ImGui::SameLine();
        if (ImGui::Button("Icosphere")) LoadModelPreset(gfx, ModelPreset::Icosphere, true);

        const std::string comboPreviewStr = (selectedExternalIndex_ >= 0 &&
            selectedExternalIndex_ < static_cast<int>(externalModelPaths_.size()))
            ? externalModelPaths_[static_cast<size_t>(selectedExternalIndex_)].filename().string()
            : std::string("(select from assets/external/)");
        ImGui::SetNextItemWidth(em * 15.0f);
        if (ImGui::BeginCombo("##ExtImpostorModels", comboPreviewStr.c_str())) {
            for (int i = 0; i < static_cast<int>(externalModelPaths_.size()); ++i) {
                const std::string name = externalModelPaths_[static_cast<size_t>(i)].filename().string();
                const bool sel = (i == selectedExternalIndex_);
                if (ImGui::Selectable(name.c_str(), sel)) {
                    selectedExternalIndex_ = i;
                    LoadExternalModel(gfx, externalModelPaths_[static_cast<size_t>(i)], true);
                }
            }
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        if (ImGui::Button("Rescan")) RefreshExternalModelList();

        ImGui::SetNextItemWidth(em * 15.0f);
        ImGui::InputTextWithHint("##CustomImpostorPath", "Path to .glb/.gltf/.obj...",
            customPathBuf_, sizeof(customPathBuf_));
        ImGui::SameLine();
        if (ImGui::Button("Load") && customPathBuf_[0] != '\0') {
            LoadExternalModel(gfx, std::filesystem::path(customPathBuf_), true);
        }
        ImGui::EndDisabled();
        if (!modelError_.empty()) {
            ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.45f, 1.0f), "%s", modelError_.c_str());
        }
    }

    // 7. Statistics & A/B Compare
    if (ImGui::CollapsingHeader("Statistics & A/B Compare", ImGuiTreeNodeFlags_DefaultOpen)) {
        const char* presetLabels[] = {
            "Current Impostor vs Original",
            "8-Strip vs 1 Quad",
            "Depth Parallax vs 3-Frame Blend",
        };
        int presetIdx = static_cast<int>(abPreset_);
        ImGui::BeginDisabled(runningAb);
        if (ImGui::Combo("Compare Preset", &presetIdx, presetLabels, _countof(presetLabels))) {
            abPreset_ = static_cast<AbComparePreset>(presetIdx);
            abBenchmark_.ClearSnapshots();
        }
        ImGui::EndDisabled();

        GpuAbUiDesc desc{};
        if (abPreset_ == AbComparePreset::ImpostorVsOriginal) {
            desc.pathALabel = "Impostor";
            desc.pathBLabel = "Original Mesh";
        } else if (abPreset_ == AbComparePreset::EightStripVsQuad) {
            desc.pathALabel = "8-Strip (16T)";
            desc.pathBLabel = "1 Quad (2T)";
        } else {
            desc.pathALabel = "Parallax";
            desc.pathBLabel = "3-Frame Blend";
        }
        desc.pathASupported = true;
        desc.showComputeSubPass = false;
        desc.vsOnlyComparison = true;
        desc.hideCaptureButton = true;
        desc.currentPathIndex = 0u;
        desc.liveCameraHash = ComputeCameraPoseHash(camera_.Position(), camera_.Forward());

        if (lastFramePrepassRan_ && gpuProfiler_.IsTimestampSupported()) {
            ImGui::TextDisabled("Depth Prepass: %.3f ms  +  Color: %.3f ms",
                liveSnapshot_.gpuSubPass0Ms, liveSnapshot_.gpuSubPass1Ms);
        }

        // Custom Capture trigger using preset state machine
        ImGui::BeginDisabled(runningAb);
        if (ImGui::Button("Run Preset A/B (Same Camera)")) {
            StartAbBenchmark();
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(runningAb || (!abBenchmark_.snapshotA.valid && !abBenchmark_.snapshotB.valid));
        if (ImGui::SmallButton("Clear A/B")) {
            abBenchmark_.ClearSnapshots();
        }
        ImGui::EndDisabled();

        DrawGpuAbCompareUi(desc, gpuProfiler_, abBenchmark_, liveSnapshot_);
    }

    if (!shaderError_.empty()) {
        ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.45f, 1.0f), "%s", shaderError_.c_str());
    }

    ImGui::End();
}

SampleEntry MakeImpostorSample() {
    SampleEntry entry{};
    entry.info.id = "impostor";
    entry.info.name = "Impostor & 8-Strip Comparison";
    entry.info.description =
        "Runtime GPU-baked impostors (Billboard, Cylindrical, Hemi-Oct, Full-Oct) with 3-frame blending, depth parallax, and 8-Strip silhouette optimization.";
    entry.info.tags = { "Phase2", "Impostor", "Overdraw", "LOD" };
    entry.factory = []() { return std::make_unique<ImpostorSample>(); };
    return entry;
}

} // namespace gfxbox
