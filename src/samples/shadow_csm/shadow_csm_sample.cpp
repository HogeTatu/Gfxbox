#include "samples/shadow_csm/shadow_csm_sample.h"

#include "core/gfx_context.h"
#include "core/shader_compiler.h"
#include "utils/mesh_loader.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace gfxbox {

using namespace DirectX;
using Microsoft::WRL::ComPtr;

namespace {

constexpr uint32_t kShadowResChoices[] = { 512u, 1024u, 2048u };
constexpr const char* kShadowResLabels[] = { "512 x 512", "1024 x 1024", "2048 x 2048" };
constexpr uint32_t kPcfSampleChoices[] = { 16u, 32u };
constexpr const char* kPcfSampleLabels[] = { "16 taps", "32 taps" };
constexpr uint32_t kBlockerSampleChoices[] = { 8u, 16u };
constexpr const char* kBlockerSampleLabels[] = { "8 taps", "16 taps" };

constexpr uint32_t kSrvSlotShadowMap = 0u;
constexpr uint32_t kSrvSlotEvsmMoments = 1u;
constexpr uint32_t kSrvSlotEvsmTemp = 2u;
constexpr uint32_t kUavSlotEvsmTemp = 3u;
constexpr uint32_t kUavSlotEvsmMoments = 4u;
constexpr uint32_t kSrvUavHeapCount = 5u;

constexpr D3D12_RESOURCE_STATES kShadowReadState =
    D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;

DXGI_FORMAT EvsmDxgiFormat(EvsmFormat format) {
    return (format == EvsmFormat::Float16)
        ? DXGI_FORMAT_R16G16B16A16_FLOAT
        : DXGI_FORMAT_R32G32B32A32_FLOAT;
}

double EstimateEvsmVramMB(uint32_t resolution, EvsmFormat format) {
    const double bytesPerPixel = (format == EvsmFormat::Float16) ? 8.0 : 16.0;
    const double totalBytes = 2.0 * static_cast<double>(kShadowCsmMaxCascades)
        * static_cast<double>(resolution) * static_cast<double>(resolution) * bytesPerPixel;
    return totalBytes / (1024.0 * 1024.0);
}

struct CascadeGpu {
    XMFLOAT4X4 lightViewProj{};
    XMFLOAT4 splitParams{};
};
static_assert(sizeof(CascadeGpu) == 80);

struct ShadowCsmSceneCB {
    XMFLOAT4X4 cameraView{};
    XMFLOAT4X4 cameraViewProj{};
    CascadeGpu cascades[kShadowCsmMaxCascades]{};

    XMFLOAT4 cameraPos{};
    XMFLOAT4 lightDir{};

    uint32_t cascadeCount = 4;
    uint32_t filterMethod = 2;
    uint32_t vizMode = 0;
    uint32_t shadowMapResolution = 1024;

    float constantBias = 0.0005f;
    float slopeScaledBias = 0.0018f;
    float normalOffsetBias = 0.75f;
    uint32_t enableCascadeBlend = 1;

    float cascadeBlendWidth = 0.15f;
    float pcfFilterRadius = 2.5f;
    uint32_t pcfSampleCount = 16;
    uint32_t enableIgnRotation = 1;

    float pcssLightSize = 0.65f;
    float pcssMinPenumbra = 1.0f;
    uint32_t pcssBlockerSamples = 16;
    uint32_t pcssFilterSamples = 32;

    float evsmPosExponent = 40.0f;
    float evsmNegExponent = 5.0f;
    float evsmMinVariance = 0.0001f;
    float evsmLightBleedReduction = 0.20f;

    uint32_t evsmBlurRadius = 3;
    uint32_t previewChannel = 0;
    uint32_t evsmFormat = 0;
    uint32_t evsmPad0 = 0;
};
static_assert(sizeof(ShadowCsmSceneCB) == 576);
constexpr UINT64 kSceneCbAlignedSize = (sizeof(ShadowCsmSceneCB) + 255ull) & ~255ull;

struct EvsmBlurConstants {
    uint32_t resolution = 1024;
    uint32_t cascadeCount = 4;
    int32_t blurRadius = 3;
    float posExponent = 40.0f;
    float negExponent = 5.0f;
    float pad0 = 0.0f;
    float pad1 = 0.0f;
    float pad2 = 0.0f;
};
static_assert(sizeof(EvsmBlurConstants) == 32);

struct ObjectDrawConstants {
    XMFLOAT4X4 world{};
    uint32_t cascadeIndex = 0;
    uint32_t pad0 = 0;
    uint32_t pad1 = 0;
    uint32_t pad2 = 0;
};
static_assert(sizeof(ObjectDrawConstants) == 80);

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
        TransitionBarrier(cmd, outBuffer.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST);
        cmd->CopyBufferRegion(outBuffer.Get(), 0, upload.Get(), 0, byteSize);
        TransitionBarrier(cmd, outBuffer.Get(), D3D12_RESOURCE_STATE_COPY_DEST, finalState);
        return true;
    });

    if (!ok) {
        outBuffer.Reset();
        return false;
    }
    return true;
}

D3D12_STATIC_SAMPLER_DESC MakeStaticShadowCmpSampler(UINT reg) {
    D3D12_STATIC_SAMPLER_DESC s{};
    s.Filter = D3D12_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT;
    s.AddressU = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    s.AddressV = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    s.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    s.ComparisonFunc = D3D12_COMPARISON_FUNC_LESS_EQUAL;
    s.BorderColor = D3D12_STATIC_BORDER_COLOR_OPAQUE_WHITE;
    s.MaxLOD = D3D12_FLOAT32_MAX;
    s.ShaderRegister = reg;
    s.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    return s;
}

D3D12_STATIC_SAMPLER_DESC MakeStaticPointClampSampler(UINT reg) {
    D3D12_STATIC_SAMPLER_DESC s{};
    s.Filter = D3D12_FILTER_MIN_MAG_MIP_POINT;
    s.AddressU = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    s.AddressV = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    s.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    s.ComparisonFunc = D3D12_COMPARISON_FUNC_ALWAYS;
    s.MaxLOD = D3D12_FLOAT32_MAX;
    s.ShaderRegister = reg;
    s.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    return s;
}

D3D12_STATIC_SAMPLER_DESC MakeStaticLinearClampSampler(UINT reg) {
    D3D12_STATIC_SAMPLER_DESC s{};
    s.Filter = D3D12_FILTER_MIN_MAG_LINEAR_MIP_POINT;
    s.AddressU = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    s.AddressV = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    s.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    s.ComparisonFunc = D3D12_COMPARISON_FUNC_ALWAYS;
    s.MaxLOD = D3D12_FLOAT32_MAX;
    s.ShaderRegister = reg;
    s.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    return s;
}

} // namespace

bool ShadowCsmSample::OnInit(GfxContext& gfx) {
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
    if (!CreateMainDepthBuffer(gfx, gfx.Width(), gfx.Height())) {
        return false;
    }
    if (!CreateShadowResources(gfx, shadowMapResolution_)) {
        return false;
    }

    const ShadowSceneMesh scene = GenerateShadowTestScene();
    sceneBoundsMin_ = scene.boundsMin;
    sceneBoundsMax_ = scene.boundsMax;
    if (!UploadMesh(gfx, scene, sceneMesh_)) {
        return false;
    }

    const ShadowSceneMesh caster = GenerateFloatingCasterMesh();
    if (!UploadMesh(gfx, caster, casterMesh_)) {
        return false;
    }

    if (!LoadHeroIcosphere(gfx)) {
        return false;
    }

    // Frame the hero & courtyard nicely from an elevated three-quarter angle
    camera_.FrameBounds({ 0.0f, 1.5f, 0.0f }, 5.2f);
    camera_.SetClipPlanes(0.1f, 120.0f);
    if (gfx.Height() > 0) {
        camera_.SetAspectRatio(static_cast<float>(gfx.Width()) / static_cast<float>(gfx.Height()));
    }

    gpuProfiler_.Initialize(gfx.Device(), gfx.CommandQueue(), GfxContext::kBackBufferCount, 3);
    return true;
}

void ShadowCsmSample::OnShutdown(GfxContext& /*gfx*/) {
    gpuProfiler_.Shutdown();

    for (auto& cb : sceneConstantBuffers_) cb.Reset();
    heroMesh_ = {};
    casterMesh_ = {};
    sceneMesh_ = {};

    evsmMoments_.Reset();
    evsmTempMoments_.Reset();
    shadowMapArray_.Reset();
    mainDepthBuffer_.Reset();
    dsvHeap_.Reset();
    srvHeap_.Reset();

    overlayPso_.Reset();
    overlayRootSig_.Reset();
    mainPso_.Reset();
    mainRootSig_.Reset();
    evsmVPso_.Reset();
    evsmVRootSig_.Reset();
    evsmHPso_.Reset();
    evsmHRootSig_.Reset();
    depthPso_.Reset();
    depthRootSig_.Reset();
}

bool ShadowCsmSample::CreateDescriptorHeaps(GfxContext& gfx) {
    D3D12_DESCRIPTOR_HEAP_DESC srvDesc{};
    srvDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    srvDesc.NumDescriptors = kSrvUavHeapCount;
    srvDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    if (FAILED(gfx.Device()->CreateDescriptorHeap(&srvDesc, IID_PPV_ARGS(&srvHeap_)))) {
        return false;
    }
    srvDescSize_ = gfx.Device()->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);

    D3D12_DESCRIPTOR_HEAP_DESC dsvDesc{};
    dsvDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
    dsvDesc.NumDescriptors = 1 + kShadowCsmMaxCascades;
    if (FAILED(gfx.Device()->CreateDescriptorHeap(&dsvDesc, IID_PPV_ARGS(&dsvHeap_)))) {
        return false;
    }
    dsvDescSize_ = gfx.Device()->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_DSV);
    return true;
}

bool ShadowCsmSample::BuildPipelines(GfxContext& gfx) {
    shaderError_.clear();

    ShaderCompiler compiler;
    if (!compiler.Initialize()) {
        shaderError_ = "Failed to initialize DXC shader compiler.";
        return false;
    }

    auto compile = [&](const char* path, const char* entry, const char* profile) {
        ShaderCompileDesc desc{};
        desc.sourcePath = path;
        desc.entryPoint = entry;
        desc.targetProfile = profile;
        ShaderCompileResult res = compiler.CompileFromFile(desc);
        if (!res.success) {
            shaderError_ = res.errorMessage;
        }
        return res;
    };

    const ShaderCompileResult depthVs = compile("shadow_csm/shadow_csm_depth.hlsl", "VSMain", "vs_6_0");
    const ShaderCompileResult evsmHCs = compile("shadow_csm/shadow_csm_evsm.hlsl", "CSConvertAndBlurH", "cs_6_0");
    const ShaderCompileResult evsmVCs = compile("shadow_csm/shadow_csm_evsm.hlsl", "CSBlurV", "cs_6_0");
    const ShaderCompileResult mainVs = compile("shadow_csm/shadow_csm_main.hlsl", "VSMain", "vs_6_0");
    const ShaderCompileResult mainPs = compile("shadow_csm/shadow_csm_main.hlsl", "PSMain", "ps_6_0");
    const ShaderCompileResult overlayVs = compile("shadow_csm/shadow_csm_overlay.hlsl", "VSMain", "vs_6_0");
    const ShaderCompileResult overlayPs = compile("shadow_csm/shadow_csm_overlay.hlsl", "PSCascadePreview", "ps_6_0");

    if (!depthVs.success || !evsmHCs.success || !evsmVCs.success ||
        !mainVs.success || !mainPs.success || !overlayVs.success || !overlayPs.success) {
        return false;
    }

    auto createRs = [&](const D3D12_ROOT_SIGNATURE_DESC& rsDesc, ComPtr<ID3D12RootSignature>& outRs) {
        ComPtr<ID3DBlob> sigBlob;
        ComPtr<ID3DBlob> errBlob;
        if (FAILED(D3D12SerializeRootSignature(&rsDesc, D3D_ROOT_SIGNATURE_VERSION_1, &sigBlob, &errBlob))) {
            if (errBlob) {
                shaderError_.assign(static_cast<const char*>(errBlob->GetBufferPointer()), errBlob->GetBufferSize());
            }
            return false;
        }
        return SUCCEEDED(gfx.Device()->CreateRootSignature(
            0, sigBlob->GetBufferPointer(), sigBlob->GetBufferSize(), IID_PPV_ARGS(&outRs)));
    };

    const D3D12_INPUT_ELEMENT_DESC inputLayout[] = {
        { "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0,  D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
        { "NORMAL",   0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
        { "COLOR",    0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 24, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
        { "TEXCOORD", 0, DXGI_FORMAT_R32_UINT,        0, 36, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
    };

    // 1. Shadow Depth Pass RootSig & PSO (no PS, DepthClipEnable = FALSE for pancaking)
    {
        D3D12_ROOT_PARAMETER params[2]{};
        params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
        params[0].Descriptor = { 0, 0 };
        params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_VERTEX;

        params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        params[1].Constants.ShaderRegister = 1;
        params[1].Constants.Num32BitValues = sizeof(ObjectDrawConstants) / 4;
        params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_VERTEX;

        D3D12_ROOT_SIGNATURE_DESC rsDesc{};
        rsDesc.NumParameters = _countof(params);
        rsDesc.pParameters = params;
        rsDesc.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
        if (!createRs(rsDesc, depthRootSig_)) {
            return false;
        }

        D3D12_GRAPHICS_PIPELINE_STATE_DESC pd{};
        pd.pRootSignature = depthRootSig_.Get();
        pd.VS = { depthVs.bytecode->GetBufferPointer(), depthVs.bytecode->GetBufferSize() };
        pd.SampleMask = UINT_MAX;
        pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        pd.RasterizerState.CullMode = D3D12_CULL_MODE_BACK;
        pd.RasterizerState.FrontCounterClockwise = TRUE;
        pd.RasterizerState.DepthClipEnable = FALSE; // Required for pancaking
        pd.DepthStencilState.DepthEnable = TRUE;
        pd.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
        pd.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS;
        pd.InputLayout = { inputLayout, _countof(inputLayout) };
        pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        pd.NumRenderTargets = 0;
        pd.DSVFormat = DXGI_FORMAT_D32_FLOAT;
        pd.SampleDesc.Count = 1;
        if (FAILED(gfx.Device()->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(&depthPso_)))) {
            return false;
        }
    }

    // 2. EVSM4 Compute Prefilter RootSig & PSOs (Convert + Horizontal Blur, Vertical Blur)
    {
        auto createEvsmCompute = [&](UINT srvReg, const ShaderCompileResult& cs,
                                     ComPtr<ID3D12RootSignature>& outRs, ComPtr<ID3D12PipelineState>& outPso) {
            D3D12_DESCRIPTOR_RANGE srvRange{};
            srvRange.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
            srvRange.NumDescriptors = 1;
            srvRange.BaseShaderRegister = srvReg;

            D3D12_DESCRIPTOR_RANGE uavRange{};
            uavRange.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
            uavRange.NumDescriptors = 1;
            uavRange.BaseShaderRegister = 0;

            D3D12_ROOT_PARAMETER params[3]{};
            params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
            params[0].Constants.ShaderRegister = 0;
            params[0].Constants.Num32BitValues = sizeof(EvsmBlurConstants) / 4;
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
            if (!createRs(rsDesc, outRs)) {
                return false;
            }

            D3D12_COMPUTE_PIPELINE_STATE_DESC cd{};
            cd.pRootSignature = outRs.Get();
            cd.CS = { cs.bytecode->GetBufferPointer(), cs.bytecode->GetBufferSize() };
            return SUCCEEDED(gfx.Device()->CreateComputePipelineState(&cd, IID_PPV_ARGS(&outPso)));
        };

        if (!createEvsmCompute(0u, evsmHCs, evsmHRootSig_, evsmHPso_) ||
            !createEvsmCompute(1u, evsmVCs, evsmVRootSig_, evsmVPso_)) {
            return false;
        }
    }

    // 3. Main Shading Pass RootSig & PSO
    {
        D3D12_DESCRIPTOR_RANGE srvRange{};
        srvRange.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        srvRange.NumDescriptors = 2; // t0: depth shadow map, t1: EVSM4 moments
        srvRange.BaseShaderRegister = 0;

        D3D12_ROOT_PARAMETER params[3]{};
        params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
        params[0].Descriptor = { 0, 0 };
        params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

        params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        params[1].Constants.ShaderRegister = 1;
        params[1].Constants.Num32BitValues = sizeof(ObjectDrawConstants) / 4;
        params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_VERTEX;

        params[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[2].DescriptorTable = { 1, &srvRange };
        params[2].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

        const D3D12_STATIC_SAMPLER_DESC samplers[3] = {
            MakeStaticShadowCmpSampler(0),
            MakeStaticPointClampSampler(1),
            MakeStaticLinearClampSampler(2),
        };

        D3D12_ROOT_SIGNATURE_DESC rsDesc{};
        rsDesc.NumParameters = _countof(params);
        rsDesc.pParameters = params;
        rsDesc.NumStaticSamplers = _countof(samplers);
        rsDesc.pStaticSamplers = samplers;
        rsDesc.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
        if (!createRs(rsDesc, mainRootSig_)) {
            return false;
        }

        D3D12_GRAPHICS_PIPELINE_STATE_DESC pd{};
        pd.pRootSignature = mainRootSig_.Get();
        pd.VS = { mainVs.bytecode->GetBufferPointer(), mainVs.bytecode->GetBufferSize() };
        pd.PS = { mainPs.bytecode->GetBufferPointer(), mainPs.bytecode->GetBufferSize() };
        pd.SampleMask = UINT_MAX;
        pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        pd.RasterizerState.CullMode = D3D12_CULL_MODE_BACK;
        pd.RasterizerState.FrontCounterClockwise = TRUE;
        pd.RasterizerState.DepthClipEnable = TRUE;
        pd.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        pd.DepthStencilState.DepthEnable = TRUE;
        pd.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
        pd.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS;
        pd.InputLayout = { inputLayout, _countof(inputLayout) };
        pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        pd.NumRenderTargets = 1;
        pd.RTVFormats[0] = gfx.BackBufferFormat();
        pd.DSVFormat = DXGI_FORMAT_D32_FLOAT;
        pd.SampleDesc.Count = 1;
        if (FAILED(gfx.Device()->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(&mainPso_)))) {
            return false;
        }
    }

    // 4. Overlay Preview RootSig & PSO (2x2 cascade tile preview)
    {
        D3D12_DESCRIPTOR_RANGE srvRange{};
        srvRange.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        srvRange.NumDescriptors = 2; // t0: depth shadow map, t1: EVSM4 moments
        srvRange.BaseShaderRegister = 0;

        D3D12_ROOT_PARAMETER params[2]{};
        params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
        params[0].Descriptor = { 0, 0 };
        params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

        params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[1].DescriptorTable = { 1, &srvRange };
        params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

        const D3D12_STATIC_SAMPLER_DESC sampler = MakeStaticPointClampSampler(1);

        D3D12_ROOT_SIGNATURE_DESC rsDesc{};
        rsDesc.NumParameters = _countof(params);
        rsDesc.pParameters = params;
        rsDesc.NumStaticSamplers = 1;
        rsDesc.pStaticSamplers = &sampler;
        if (!createRs(rsDesc, overlayRootSig_)) {
            return false;
        }

        D3D12_GRAPHICS_PIPELINE_STATE_DESC pd{};
        pd.pRootSignature = overlayRootSig_.Get();
        pd.VS = { overlayVs.bytecode->GetBufferPointer(), overlayVs.bytecode->GetBufferSize() };
        pd.PS = { overlayPs.bytecode->GetBufferPointer(), overlayPs.bytecode->GetBufferSize() };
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
        if (FAILED(gfx.Device()->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(&overlayPso_)))) {
            return false;
        }
    }

    return true;
}

bool ShadowCsmSample::CreateConstantBuffers(GfxContext& gfx) {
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

    for (uint32_t i = 0; i < kMaxFrames; ++i) {
        if (FAILED(gfx.Device()->CreateCommittedResource(
                &uploadHeap, D3D12_HEAP_FLAG_NONE, &desc,
                D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&sceneConstantBuffers_[i])))) {
            return false;
        }
    }
    return true;
}

bool ShadowCsmSample::CreateMainDepthBuffer(GfxContext& gfx, uint32_t width, uint32_t height) {
    mainDepthBuffer_.Reset();
    if (width == 0 || height == 0) {
        return true;
    }

    D3D12_HEAP_PROPERTIES defaultHeap{};
    defaultHeap.Type = D3D12_HEAP_TYPE_DEFAULT;

    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = width;
    desc.Height = height;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.Format = DXGI_FORMAT_D32_FLOAT;
    desc.SampleDesc.Count = 1;
    desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;

    D3D12_CLEAR_VALUE clearVal{};
    clearVal.Format = DXGI_FORMAT_D32_FLOAT;
    clearVal.DepthStencil.Depth = 1.0f;

    if (FAILED(gfx.Device()->CreateCommittedResource(
            &defaultHeap, D3D12_HEAP_FLAG_NONE, &desc,
            D3D12_RESOURCE_STATE_DEPTH_WRITE, &clearVal, IID_PPV_ARGS(&mainDepthBuffer_)))) {
        return false;
    }

    D3D12_DEPTH_STENCIL_VIEW_DESC dsv{};
    dsv.Format = DXGI_FORMAT_D32_FLOAT;
    dsv.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
    gfx.Device()->CreateDepthStencilView(
        mainDepthBuffer_.Get(), &dsv, dsvHeap_->GetCPUDescriptorHandleForHeapStart());
    return true;
}

bool ShadowCsmSample::CreateShadowResources(GfxContext& gfx, uint32_t resolution) {
    resolution = std::clamp(resolution, 256u, 4096u);
    shadowMapArray_.Reset();

    D3D12_HEAP_PROPERTIES defaultHeap{};
    defaultHeap.Type = D3D12_HEAP_TYPE_DEFAULT;

    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = resolution;
    desc.Height = resolution;
    desc.DepthOrArraySize = static_cast<UINT16>(kShadowCsmMaxCascades);
    desc.MipLevels = 1;
    desc.Format = DXGI_FORMAT_R32_TYPELESS;
    desc.SampleDesc.Count = 1;
    desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;

    D3D12_CLEAR_VALUE clearVal{};
    clearVal.Format = DXGI_FORMAT_D32_FLOAT;
    clearVal.DepthStencil.Depth = 1.0f;

    if (FAILED(gfx.Device()->CreateCommittedResource(
            &defaultHeap, D3D12_HEAP_FLAG_NONE, &desc,
            kShadowReadState, &clearVal, IID_PPV_ARGS(&shadowMapArray_)))) {
        return false;
    }
    shadowMapState_ = kShadowReadState;

    const D3D12_CPU_DESCRIPTOR_HANDLE dsvBase = dsvHeap_->GetCPUDescriptorHandleForHeapStart();
    for (uint32_t i = 0; i < kShadowCsmMaxCascades; ++i) {
        D3D12_DEPTH_STENCIL_VIEW_DESC dsv{};
        dsv.Format = DXGI_FORMAT_D32_FLOAT;
        dsv.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2DARRAY;
        dsv.Texture2DArray.MipSlice = 0;
        dsv.Texture2DArray.FirstArraySlice = i;
        dsv.Texture2DArray.ArraySize = 1;
        const D3D12_CPU_DESCRIPTOR_HANDLE handle{ dsvBase.ptr + static_cast<SIZE_T>(1 + i) * dsvDescSize_ };
        gfx.Device()->CreateDepthStencilView(shadowMapArray_.Get(), &dsv, handle);
    }

    D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
    srv.Format = DXGI_FORMAT_R32_FLOAT;
    srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
    srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    srv.Texture2DArray.MostDetailedMip = 0;
    srv.Texture2DArray.MipLevels = 1;
    srv.Texture2DArray.FirstArraySlice = 0;
    srv.Texture2DArray.ArraySize = kShadowCsmMaxCascades;
    const D3D12_CPU_DESCRIPTOR_HANDLE srvHandle{
        srvHeap_->GetCPUDescriptorHandleForHeapStart().ptr + static_cast<SIZE_T>(kSrvSlotShadowMap) * srvDescSize_
    };
    gfx.Device()->CreateShaderResourceView(shadowMapArray_.Get(), &srv, srvHandle);

    shadowMapResolution_ = resolution;
    return CreateEvsmResources(gfx, resolution, evsmFormat_);
}

bool ShadowCsmSample::CreateEvsmResources(GfxContext& gfx, uint32_t resolution, EvsmFormat format) {
    evsmMoments_.Reset();
    evsmTempMoments_.Reset();

    const DXGI_FORMAT dxgiFmt = EvsmDxgiFormat(format);

    D3D12_HEAP_PROPERTIES defaultHeap{};
    defaultHeap.Type = D3D12_HEAP_TYPE_DEFAULT;

    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = resolution;
    desc.Height = resolution;
    desc.DepthOrArraySize = static_cast<UINT16>(kShadowCsmMaxCascades);
    desc.MipLevels = 1;
    desc.Format = dxgiFmt;
    desc.SampleDesc.Count = 1;
    desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;

    if (FAILED(gfx.Device()->CreateCommittedResource(
            &defaultHeap, D3D12_HEAP_FLAG_NONE, &desc,
            D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, nullptr, IID_PPV_ARGS(&evsmTempMoments_)))) {
        return false;
    }
    evsmTempState_ = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;

    if (FAILED(gfx.Device()->CreateCommittedResource(
            &defaultHeap, D3D12_HEAP_FLAG_NONE, &desc,
            D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, nullptr, IID_PPV_ARGS(&evsmMoments_)))) {
        evsmTempMoments_.Reset();
        return false;
    }
    evsmMomentsState_ = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;

    const D3D12_CPU_DESCRIPTOR_HANDLE srvBase = srvHeap_->GetCPUDescriptorHandleForHeapStart();
    auto slotCpu = [&](uint32_t slot) {
        return D3D12_CPU_DESCRIPTOR_HANDLE{ srvBase.ptr + static_cast<SIZE_T>(slot) * srvDescSize_ };
    };

    D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
    srv.Format = dxgiFmt;
    srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
    srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    srv.Texture2DArray.MostDetailedMip = 0;
    srv.Texture2DArray.MipLevels = 1;
    srv.Texture2DArray.FirstArraySlice = 0;
    srv.Texture2DArray.ArraySize = kShadowCsmMaxCascades;
    gfx.Device()->CreateShaderResourceView(evsmMoments_.Get(), &srv, slotCpu(kSrvSlotEvsmMoments));
    gfx.Device()->CreateShaderResourceView(evsmTempMoments_.Get(), &srv, slotCpu(kSrvSlotEvsmTemp));

    D3D12_UNORDERED_ACCESS_VIEW_DESC uav{};
    uav.Format = dxgiFmt;
    uav.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2DARRAY;
    uav.Texture2DArray.MipSlice = 0;
    uav.Texture2DArray.FirstArraySlice = 0;
    uav.Texture2DArray.ArraySize = kShadowCsmMaxCascades;
    gfx.Device()->CreateUnorderedAccessView(evsmTempMoments_.Get(), nullptr, &uav, slotCpu(kUavSlotEvsmTemp));
    gfx.Device()->CreateUnorderedAccessView(evsmMoments_.Get(), nullptr, &uav, slotCpu(kUavSlotEvsmMoments));

    evsmFormat_ = format;
    return true;
}

bool ShadowCsmSample::UploadMesh(GfxContext& gfx, const ShadowSceneMesh& mesh, GpuMeshBuffer& outBuf) {
    outBuf = {};
    if (mesh.vertices.empty() || mesh.indices.empty()) {
        return false;
    }

    const UINT64 vbBytes = static_cast<UINT64>(mesh.vertices.size()) * sizeof(ShadowSceneVertex);
    const UINT64 ibBytes = static_cast<UINT64>(mesh.indices.size()) * sizeof(uint32_t);
    if (!CreateDefaultBufferWithUpload(gfx, mesh.vertices.data(), vbBytes,
            D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER, outBuf.vb)) {
        return false;
    }
    if (!CreateDefaultBufferWithUpload(gfx, mesh.indices.data(), ibBytes,
            D3D12_RESOURCE_STATE_INDEX_BUFFER, outBuf.ib)) {
        outBuf.vb.Reset();
        return false;
    }

    outBuf.vertexCount = static_cast<uint32_t>(mesh.vertices.size());
    outBuf.indexCount = static_cast<uint32_t>(mesh.indices.size());
    outBuf.vbv.BufferLocation = outBuf.vb->GetGPUVirtualAddress();
    outBuf.vbv.SizeInBytes = static_cast<UINT>(vbBytes);
    outBuf.vbv.StrideInBytes = sizeof(ShadowSceneVertex);
    outBuf.ibv.BufferLocation = outBuf.ib->GetGPUVirtualAddress();
    outBuf.ibv.SizeInBytes = static_cast<UINT>(ibBytes);
    outBuf.ibv.Format = DXGI_FORMAT_R32_UINT;
    return true;
}

bool ShadowCsmSample::LoadHeroIcosphere(GfxContext& gfx) {
    modelError_.clear();
    const MeshData ico = MeshLoader::GenerateIcosphere(4);
    const ShadowSceneMesh hero = BuildHeroMeshFromMeshData(ico, 2.6f, { 0.0f, 0.02f, 0.0f });
    gfx.WaitForGpuIdle();
    if (!UploadMesh(gfx, hero, heroMesh_)) {
        modelError_ = "Failed to upload procedural Icosphere hero mesh.";
        return false;
    }
    activeHeroLabel_ = "Icosphere (subdiv 4)";
    heroTriangles_ = heroMesh_.indexCount / 3u;
    return true;
}

bool ShadowCsmSample::LoadHeroExternal(GfxContext& gfx, const std::filesystem::path& path) {
    modelError_.clear();
    MeshData loaded{};
    std::string err;
    if (!MeshLoader::LoadFromFile(path, loaded, false, &err)) {
        modelError_ = err.empty() ? "Failed to load external model." : err;
        return false;
    }
    const ShadowSceneMesh hero = BuildHeroMeshFromMeshData(loaded, 2.8f, { 0.0f, 0.02f, 0.0f });
    if (hero.vertices.empty() || hero.indices.empty()) {
        modelError_ = "External model contains no triangle geometry.";
        return false;
    }
    gfx.WaitForGpuIdle();
    if (!UploadMesh(gfx, hero, heroMesh_)) {
        modelError_ = "Failed to upload external hero mesh to GPU.";
        return false;
    }
    activeHeroLabel_ = path.filename().string();
    heroTriangles_ = heroMesh_.indexCount / 3u;
    return true;
}

void ShadowCsmSample::RefreshExternalModelList() {
    externalModelPaths_ = MeshLoader::ScanExternalModels();
    if (externalModelPaths_.empty()) {
        selectedExternalIndex_ = -1;
    } else if (selectedExternalIndex_ >= static_cast<int>(externalModelPaths_.size())) {
        selectedExternalIndex_ = 0;
    }
}

void ShadowCsmSample::SetFilterMethod(ShadowFilterMethod method) {
    if (filterMethod_ == method) {
        return;
    }
    filterMethod_ = method;
    gpuProfiler_.ResetHistory();
    liveSnapshot_ = {};
}

bool ShadowCsmSample::SetShadowMapResolution(GfxContext& gfx, uint32_t resolution) {
    gfx.WaitForGpuIdle();
    const bool ok = CreateShadowResources(gfx, resolution);
    if (ok) {
        for (int i = 0; i < static_cast<int>(_countof(kShadowResChoices)); ++i) {
            if (kShadowResChoices[i] == shadowMapResolution_) {
                shadowResIndex_ = i;
                break;
            }
        }
        gpuProfiler_.ResetHistory();
        liveSnapshot_ = {};
    }
    return ok;
}

void ShadowCsmSample::SetCascadeCount(uint32_t count) {
    cascadeCount_ = std::clamp(count, 1u, kShadowCsmMaxCascades);
    gpuProfiler_.ResetHistory();
    liveSnapshot_ = {};
}

bool ShadowCsmSample::SetEvsmFormat(GfxContext& gfx, EvsmFormat format) {
    if (evsmFormat_ == format && evsmMoments_ && evsmTempMoments_) {
        return true;
    }
    gfx.WaitForGpuIdle();
    const bool ok = CreateEvsmResources(gfx, shadowMapResolution_, format);
    if (ok) {
        gpuProfiler_.ResetHistory();
        liveSnapshot_ = {};
    }
    return ok;
}

void ShadowCsmSample::SetEvsmBlurRadius(int radius) {
    evsmBlurRadius_ = std::clamp(radius, 0, 8);
}

void ShadowCsmSample::SetPreviewChannel(ShadowPreviewChannel channel) {
    previewChannel_ = channel;
}

XMFLOAT3 ShadowCsmSample::ComputeLightDirTowardLight() const {
    const float az = XMConvertToRadians(lightAzimuthDeg_);
    const float el = XMConvertToRadians(lightElevationDeg_);
    const float ce = std::cos(el);
    return { ce * std::sin(az), std::sin(el), ce * std::cos(az) };
}

GpuPathSnapshot ShadowCsmSample::BuildLiveSnapshot() const {
    const GpuPassMetrics& m0 = gpuProfiler_.Metrics(0);
    const GpuPassMetrics& m1 = gpuProfiler_.Metrics(1);
    const GpuPassMetrics& m2 = gpuProfiler_.Metrics(2);

    const bool includeEvsm = lastFrameEvsmRan_ && m1.valid;
    const double p0Ms = m0.valid ? m0.avgMs : 0.0;
    const double p1Ms = includeEvsm ? m1.avgMs : 0.0;
    const double p2Ms = m2.valid ? m2.avgMs : 0.0;

    GpuPathSnapshot s{};
    s.valid = m0.valid && m2.valid;
    s.cameraHash = ComputeCameraPoseHash(camera_.Position(), camera_.Forward());
    s.gpuLastMs = (m0.valid ? m0.lastMs : 0.0) + (includeEvsm ? m1.lastMs : 0.0) + (m2.valid ? m2.lastMs : 0.0);
    s.gpuSubPass0Ms = p0Ms;
    s.gpuSubPass1Ms = p1Ms;
    s.gpuTotalMs = p0Ms + p1Ms + p2Ms;
    s.emittedPrimitives = m0.iaPrimitives + m2.iaPrimitives;
    s.cInvocations = m0.cInvocations + m2.cInvocations;
    s.cPrimitives = m0.cPrimitives + m2.cPrimitives;
    s.vsInvocations = m0.vsInvocations + m2.vsInvocations;
    s.csInvocations = includeEvsm ? m1.csInvocations : 0ull;
    s.psInvocations = m2.psInvocations;
    return s;
}

void ShadowCsmSample::ApplyAbConfigForSlot(GfxContext& gfx, uint32_t slot) {
    switch (abPreset_) {
    case AbComparePreset::PcssVsPcf:
        filterMethod_ = (slot == 0u) ? ShadowFilterMethod::Pcss : ShadowFilterMethod::Pcf;
        break;
    case AbComparePreset::PcfVsHard:
        filterMethod_ = (slot == 0u) ? ShadowFilterMethod::Pcf : ShadowFilterMethod::Hard;
        break;
    case AbComparePreset::Evsm4VsPcss:
        filterMethod_ = (slot == 0u) ? ShadowFilterMethod::Evsm4 : ShadowFilterMethod::Pcss;
        break;
    case AbComparePreset::Evsm4VsPcf:
        filterMethod_ = (slot == 0u) ? ShadowFilterMethod::Evsm4 : ShadowFilterMethod::Pcf;
        break;
    case AbComparePreset::Evsm4Fp32VsFp16:
        filterMethod_ = ShadowFilterMethod::Evsm4;
        SetEvsmFormat(gfx, (slot == 0u) ? EvsmFormat::Float32 : EvsmFormat::Float16);
        break;
    }
}

void ShadowCsmSample::StartAbBenchmark(GfxContext& gfx) {
    savedFilterBeforeAb_ = filterMethod_;
    savedEvsmFormatBeforeAb_ = evsmFormat_;
    abBenchmark_.Start(0u, gpuProfiler_);
    ApplyAbConfigForSlot(gfx, 0u);
    liveSnapshot_ = {};
}

void ShadowCsmSample::OnResize(GfxContext& gfx, uint32_t width, uint32_t height) {
    CreateMainDepthBuffer(gfx, width, height);
    if (height > 0) {
        camera_.SetAspectRatio(static_cast<float>(width) / static_cast<float>(height));
    }
}

void ShadowCsmSample::OnUpdate(const FrameContext& frame) {
    if (!abBenchmark_.IsRunning()) {
        camera_.UpdateFromImGui(frame.deltaSeconds, frame.width, frame.height);
    }
    if (!pauseAnimation_) {
        animationTime_ += frame.deltaSeconds;
    }
}

void ShadowCsmSample::OnRender(GfxContext& gfx, const FrameContext& frame) {
    if (!mainDepthBuffer_ || !shadowMapArray_ || !evsmMoments_ || !evsmTempMoments_) {
        return;
    }

    const uint32_t fi = frame.frameIndex % GfxContext::kBackBufferCount;
    gpuProfiler_.ResolveCompletedFrame(fi);
    liveSnapshot_ = BuildLiveSnapshot();
    lastPass0Ms_ = gpuProfiler_.Metrics(0).valid ? gpuProfiler_.Metrics(0).avgMs : 0.0;
    lastPass1Ms_ = (lastFrameEvsmRan_ && gpuProfiler_.Metrics(1).valid) ? gpuProfiler_.Metrics(1).avgMs : 0.0;
    lastPass2Ms_ = gpuProfiler_.Metrics(2).valid ? gpuProfiler_.Metrics(2).avgMs : 0.0;

    if (abBenchmark_.IsRunning()) {
        const uint32_t curSlot = (abBenchmark_.phase == GpuAbPhase::WarmupA ||
                                  abBenchmark_.phase == GpuAbPhase::SampleA) ? 0u : 1u;
        bool pathChanged = false;
        const uint32_t nextSlot = abBenchmark_.Tick(curSlot, liveSnapshot_, gpuProfiler_, pathChanged);
        if (!abBenchmark_.IsRunning()) {
            filterMethod_ = savedFilterBeforeAb_;
            if (evsmFormat_ != savedEvsmFormatBeforeAb_) {
                SetEvsmFormat(gfx, savedEvsmFormatBeforeAb_);
            }
            liveSnapshot_ = {};
        } else if (pathChanged) {
            ApplyAbConfigForSlot(gfx, nextSlot);
            liveSnapshot_ = {};
        }
    }

    const XMMATRIX camView = camera_.ViewMatrix();
    const XMMATRIX camProj = camera_.ProjectionMatrix();
    const XMMATRIX camViewProj = XMMatrixMultiply(camView, camProj);
    const XMFLOAT3 camPos = camera_.Position();
    const XMFLOAT3 lightDir = ComputeLightDirTowardLight();
    const float aspect = (frame.height > 0)
        ? (static_cast<float>(frame.width) / static_cast<float>(frame.height))
        : (16.0f / 9.0f);

    CsmComputeParams csmParams{};
    XMStoreFloat4x4(&csmParams.cameraView, camView);
    XMStoreFloat4x4(&csmParams.cameraProj, camProj);
    csmParams.cameraNear = camera_.NearZ();
    csmParams.cameraFar = camera_.FarZ();
    csmParams.maxShadowDistance = maxShadowDistance_;
    csmParams.splitLambda = splitLambda_;
    csmParams.cascadeCount = cascadeCount_;
    csmParams.shadowMapResolution = shadowMapResolution_;
    csmParams.lightDirTowardLight = lightDir;
    csmParams.sceneBoundsMin = sceneBoundsMin_;
    csmParams.sceneBoundsMax = sceneBoundsMax_;
    csmParams.enableTexelSnapping = enableTexelSnapping_;
    lastCascades_ = ComputeCsmCascades(csmParams);

    const EvsmExponents clampedExp = ClampEvsmExponents(evsmPosExponent_, evsmNegExponent_, evsmFormat_);

    // Update scene constant buffer
    {
        ShadowCsmSceneCB cb{};
        XMStoreFloat4x4(&cb.cameraView, camView);
        XMStoreFloat4x4(&cb.cameraViewProj, camViewProj);
        for (uint32_t i = 0; i < kShadowCsmMaxCascades; ++i) {
            cb.cascades[i].lightViewProj = lastCascades_[i].lightViewProj;
            cb.cascades[i].splitParams = {
                lastCascades_[i].splitNear,
                lastCascades_[i].splitFar,
                lastCascades_[i].texelWorldSize,
                lastCascades_[i].orthoWidth,
            };
        }
        cb.cameraPos = { camPos.x, camPos.y, camPos.z, aspect };
        cb.lightDir = { lightDir.x, lightDir.y, lightDir.z, maxShadowDistance_ };
        cb.cascadeCount = cascadeCount_;
        cb.filterMethod = static_cast<uint32_t>(filterMethod_);
        cb.vizMode = static_cast<uint32_t>(vizMode_);
        cb.shadowMapResolution = shadowMapResolution_;
        cb.constantBias = constantBias_;
        cb.slopeScaledBias = slopeScaledBias_;
        cb.normalOffsetBias = normalOffsetBias_;
        cb.enableCascadeBlend = enableCascadeBlend_ ? 1u : 0u;
        cb.cascadeBlendWidth = cascadeBlendWidth_;
        cb.pcfFilterRadius = pcfFilterRadius_;
        cb.pcfSampleCount = kPcfSampleChoices[std::clamp(pcfSampleCountIndex_, 0, 1)];
        cb.enableIgnRotation = enableIgnRotation_ ? 1u : 0u;
        cb.pcssLightSize = pcssLightSize_;
        cb.pcssMinPenumbra = pcssMinPenumbra_;
        cb.pcssBlockerSamples = kBlockerSampleChoices[std::clamp(pcssBlockerSamplesIndex_, 0, 1)];
        cb.pcssFilterSamples = kPcfSampleChoices[std::clamp(pcssFilterSamplesIndex_, 0, 1)];
        cb.evsmPosExponent = clampedExp.positive;
        cb.evsmNegExponent = clampedExp.negative;
        cb.evsmMinVariance = evsmMinVariance_;
        cb.evsmLightBleedReduction = evsmLightBleedReduction_;
        cb.evsmBlurRadius = static_cast<uint32_t>(std::clamp(evsmBlurRadius_, 0, 8));
        cb.previewChannel = static_cast<uint32_t>(previewChannel_);
        cb.evsmFormat = static_cast<uint32_t>(evsmFormat_);
        cb.evsmPad0 = 0u;

        void* mapped = nullptr;
        const D3D12_RANGE emptyRead{ 0, 0 };
        if (SUCCEEDED(sceneConstantBuffers_[fi]->Map(0, &emptyRead, &mapped)) && mapped) {
            std::memcpy(mapped, &cb, sizeof(cb));
            sceneConstantBuffers_[fi]->Unmap(0, nullptr);
        }
    }

    // Compute world transforms for static scene, hero, and animated floating caster
    XMFLOAT4X4 identityWorld{};
    XMStoreFloat4x4(&identityWorld, XMMatrixIdentity());

    const float angle = animationTime_ * 0.55f;
    const float bobY = 3.2f + std::sin(animationTime_ * 1.4f) * 0.65f;
    const XMMATRIX casterMat =
        XMMatrixRotationY(animationTime_ * 0.85f) *
        XMMatrixRotationX(animationTime_ * 0.42f) *
        XMMatrixTranslation(std::cos(angle) * 3.1f, bobY, std::sin(angle) * 2.4f);
    XMFLOAT4X4 casterWorld{};
    XMStoreFloat4x4(&casterWorld, casterMat);

    ID3D12GraphicsCommandList* cmd = frame.cmdList;
    const D3D12_GPU_VIRTUAL_ADDRESS sceneCbAddr = sceneConstantBuffers_[fi]->GetGPUVirtualAddress();
    const D3D12_CPU_DESCRIPTOR_HANDLE dsvBase = dsvHeap_->GetCPUDescriptorHandleForHeapStart();

    auto drawMesh = [&](const GpuMeshBuffer& mesh, const XMFLOAT4X4& world, uint32_t cascadeIdx) {
        if (mesh.indexCount == 0) {
            return;
        }
        ObjectDrawConstants dc{};
        dc.world = world;
        dc.cascadeIndex = cascadeIdx;
        cmd->SetGraphicsRoot32BitConstants(1, sizeof(ObjectDrawConstants) / 4, &dc, 0);
        cmd->IASetVertexBuffers(0, 1, &mesh.vbv);
        cmd->IASetIndexBuffer(&mesh.ibv);
        cmd->DrawIndexedInstanced(mesh.indexCount, 1, 0, 0, 0);
    };

    // --- Pass 0: Shadow Depth Pass ---
    gpuProfiler_.BeginPass(cmd, fi, 0u);
    TransitionBarrier(cmd, shadowMapArray_.Get(), shadowMapState_, D3D12_RESOURCE_STATE_DEPTH_WRITE);
    shadowMapState_ = D3D12_RESOURCE_STATE_DEPTH_WRITE;

    const D3D12_VIEWPORT shadowVp{
        0.0f, 0.0f,
        static_cast<float>(shadowMapResolution_), static_cast<float>(shadowMapResolution_),
        0.0f, 1.0f
    };
    const D3D12_RECT shadowSc{
        0, 0, static_cast<LONG>(shadowMapResolution_), static_cast<LONG>(shadowMapResolution_)
    };
    cmd->RSSetViewports(1, &shadowVp);
    cmd->RSSetScissorRects(1, &shadowSc);
    cmd->SetGraphicsRootSignature(depthRootSig_.Get());
    cmd->SetPipelineState(depthPso_.Get());
    cmd->SetGraphicsRootConstantBufferView(0, sceneCbAddr);
    cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

    for (uint32_t c = 0; c < cascadeCount_; ++c) {
        const D3D12_CPU_DESCRIPTOR_HANDLE sliceDsv{ dsvBase.ptr + static_cast<SIZE_T>(1 + c) * dsvDescSize_ };
        cmd->ClearDepthStencilView(sliceDsv, D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0, 0, nullptr);
        cmd->OMSetRenderTargets(0, nullptr, FALSE, &sliceDsv);

        drawMesh(sceneMesh_, identityWorld, c);
        drawMesh(heroMesh_, identityWorld, c);
        drawMesh(casterMesh_, casterWorld, c);
    }

    TransitionBarrier(cmd, shadowMapArray_.Get(), shadowMapState_, kShadowReadState);
    shadowMapState_ = kShadowReadState;
    gpuProfiler_.EndPass(cmd, fi, 0u);

    ID3D12DescriptorHeap* heaps[] = { srvHeap_.Get() };
    cmd->SetDescriptorHeaps(1, heaps);

    const D3D12_GPU_DESCRIPTOR_HANDLE srvGpuBase = srvHeap_->GetGPUDescriptorHandleForHeapStart();
    auto srvGpuSlot = [&](uint32_t slot) {
        return D3D12_GPU_DESCRIPTOR_HANDLE{ srvGpuBase.ptr + static_cast<UINT64>(slot) * srvDescSize_ };
    };

    // --- Pass 1: EVSM4 Prefilter (Moment conversion + separable Gaussian blur) ---
    const bool runEvsmPrefilter =
        (filterMethod_ == ShadowFilterMethod::Evsm4) ||
        (vizMode_ == ShadowVizMode::ShadowMapPreview && previewChannel_ != ShadowPreviewChannel::Depth);

    if (runEvsmPrefilter) {
        gpuProfiler_.BeginPass(cmd, fi, 1u);

        EvsmBlurConstants ec{};
        ec.resolution = shadowMapResolution_;
        ec.cascadeCount = cascadeCount_;
        ec.blurRadius = std::clamp(evsmBlurRadius_, 0, 8);
        ec.posExponent = clampedExp.positive;
        ec.negExponent = clampedExp.negative;
        const UINT groups = (shadowMapResolution_ + 7u) / 8u;

        // Horizontal: depth (t0) -> evsmTempMoments_ (u0)
        TransitionBarrier(cmd, evsmTempMoments_.Get(), evsmTempState_, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        evsmTempState_ = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;

        cmd->SetComputeRootSignature(evsmHRootSig_.Get());
        cmd->SetPipelineState(evsmHPso_.Get());
        cmd->SetComputeRoot32BitConstants(0, sizeof(EvsmBlurConstants) / 4, &ec, 0);
        cmd->SetComputeRootDescriptorTable(1, srvGpuSlot(kSrvSlotShadowMap));
        cmd->SetComputeRootDescriptorTable(2, srvGpuSlot(kUavSlotEvsmTemp));
        cmd->Dispatch(groups, groups, cascadeCount_);

        // Vertical: evsmTempMoments_ (t1) -> evsmMoments_ (u0)
        TransitionBarrier(cmd, evsmTempMoments_.Get(), evsmTempState_, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        evsmTempState_ = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;

        TransitionBarrier(cmd, evsmMoments_.Get(), evsmMomentsState_, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        evsmMomentsState_ = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;

        cmd->SetComputeRootSignature(evsmVRootSig_.Get());
        cmd->SetPipelineState(evsmVPso_.Get());
        cmd->SetComputeRoot32BitConstants(0, sizeof(EvsmBlurConstants) / 4, &ec, 0);
        cmd->SetComputeRootDescriptorTable(1, srvGpuSlot(kSrvSlotEvsmTemp));
        cmd->SetComputeRootDescriptorTable(2, srvGpuSlot(kUavSlotEvsmMoments));
        cmd->Dispatch(groups, groups, cascadeCount_);

        TransitionBarrier(cmd, evsmMoments_.Get(), evsmMomentsState_, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        evsmMomentsState_ = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;

        gpuProfiler_.EndPass(cmd, fi, 1u);
    }
    lastFrameEvsmRan_ = runEvsmPrefilter;

    // --- Pass 2: Main Shading Pass (or 2x2 Shadow Map Preview Overlay) ---
    gpuProfiler_.BeginPass(cmd, fi, 2u);

    const D3D12_VIEWPORT vp{
        0.0f, 0.0f, static_cast<float>(frame.width), static_cast<float>(frame.height), 0.0f, 1.0f
    };
    const D3D12_RECT sc{ 0, 0, static_cast<LONG>(frame.width), static_cast<LONG>(frame.height) };
    cmd->RSSetViewports(1, &vp);
    cmd->RSSetScissorRects(1, &sc);

    if (vizMode_ == ShadowVizMode::ShadowMapPreview) {
        const float clearCol[4] = { 0.07f, 0.08f, 0.11f, 1.0f };
        cmd->ClearRenderTargetView(frame.backBufferRtv, clearCol, 0, nullptr);
        cmd->OMSetRenderTargets(1, &frame.backBufferRtv, FALSE, nullptr);
        cmd->SetGraphicsRootSignature(overlayRootSig_.Get());
        cmd->SetPipelineState(overlayPso_.Get());
        cmd->SetGraphicsRootConstantBufferView(0, sceneCbAddr);
        cmd->SetGraphicsRootDescriptorTable(1, srvGpuBase);
        cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        cmd->DrawInstanced(3, 1, 0, 0);
    } else {
        const float skyClear[4] = { 0.30f, 0.42f, 0.58f, 1.0f };
        cmd->ClearRenderTargetView(frame.backBufferRtv, skyClear, 0, nullptr);
        cmd->ClearDepthStencilView(dsvBase, D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0, 0, nullptr);
        cmd->OMSetRenderTargets(1, &frame.backBufferRtv, FALSE, &dsvBase);
        cmd->SetGraphicsRootSignature(mainRootSig_.Get());
        cmd->SetPipelineState(mainPso_.Get());
        cmd->SetGraphicsRootConstantBufferView(0, sceneCbAddr);
        cmd->SetGraphicsRootDescriptorTable(2, srvGpuBase);
        cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

        drawMesh(sceneMesh_, identityWorld, 0u);
        drawMesh(heroMesh_, identityWorld, 0u);
        drawMesh(casterMesh_, casterWorld, 0u);
    }
    gpuProfiler_.EndPass(cmd, fi, 2u);
}

void ShadowCsmSample::OnGui(GfxContext& gfx) {
    const bool runningAb = abBenchmark_.IsRunning();
    const float em = ImGui::GetFontSize();

    ImGui::SetNextWindowSize(ImVec2(em * 25.0f, em * 38.0f), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("CSM & Soft Shadows")) {
        ImGui::End();
        return;
    }

    // 1. Shadow Filter Method & Visualization
    if (ImGui::CollapsingHeader("Shadow Method & View", ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::BeginDisabled(runningAb);
        int fm = static_cast<int>(filterMethod_);
        const char* fmNames[] = {
            "Hard (1-tap)",
            "PCF (Poisson + IGN)",
            "PCSS (Contact-Hardening)",
            "EVSM4 (4ch Moments + Blur)",
        };
        if (ImGui::Combo("Filter Method", &fm, fmNames, _countof(fmNames))) {
            SetFilterMethod(static_cast<ShadowFilterMethod>(fm));
        }
        ImGui::EndDisabled();

        int vm = static_cast<int>(vizMode_);
        const char* vmNames[] = {
            "Shaded",
            "Shadow Factor Only",
            "Cascade Index",
            "Penumbra Width",
            "Shadow Map Preview (2x2)",
        };
        if (ImGui::Combo("Visualization", &vm, vmNames, _countof(vmNames))) {
            vizMode_ = static_cast<ShadowVizMode>(vm);
        }

        if (vizMode_ == ShadowVizMode::ShadowMapPreview) {
            int pc = static_cast<int>(previewChannel_);
            const char* pcNames[] = {
                "Depth",
                "EVSM Positive Moment",
                "EVSM Variance",
            };
            if (ImGui::Combo("Preview Channel", &pc, pcNames, _countof(pcNames))) {
                SetPreviewChannel(static_cast<ShadowPreviewChannel>(pc));
            }
        }
    }

    // 2. CSM Settings
    if (ImGui::CollapsingHeader("Cascaded Shadow Maps (CSM)", ImGuiTreeNodeFlags_DefaultOpen)) {
        int cc = static_cast<int>(cascadeCount_);
        if (ImGui::SliderInt("Cascade Count", &cc, 1, static_cast<int>(kShadowCsmMaxCascades))) {
            SetCascadeCount(static_cast<uint32_t>(cc));
        }
        if (ImGui::Combo("Shadow Map Res", &shadowResIndex_, kShadowResLabels, _countof(kShadowResLabels))) {
            SetShadowMapResolution(gfx, kShadowResChoices[shadowResIndex_]);
        }
        ImGui::SliderFloat("Max Shadow Distance", &maxShadowDistance_, 12.0f, 100.0f, "%.1f m");
        ImGui::SliderFloat("Split Lambda (PSSM)", &splitLambda_, 0.0f, 1.0f, "%.2f");
        ImGui::Checkbox("Texel Snapping", &enableTexelSnapping_);
        ImGui::Checkbox("Cascade Boundary Blend", &enableCascadeBlend_);
        if (enableCascadeBlend_) {
            ImGui::SliderFloat("Blend Width", &cascadeBlendWidth_, 0.02f, 0.45f, "%.2f");
        }

        if (ImGui::TreeNode("Cascade Splits (Read-Only)")) {
            for (uint32_t i = 0; i < cascadeCount_; ++i) {
                const CascadeData& cd = lastCascades_[i];
                ImGui::Text("C%u: [%.2f .. %.2f] m | w=%.1f m | texel=%.4f m",
                    i, cd.splitNear, cd.splitFar, cd.orthoWidth, cd.texelWorldSize);
            }
            ImGui::TreePop();
        }
    }

    // 3. Filter Tuning & Bias
    if (ImGui::CollapsingHeader("Filtering & Bias", ImGuiTreeNodeFlags_DefaultOpen)) {
        if (filterMethod_ == ShadowFilterMethod::Pcf) {
            ImGui::SliderFloat("PCF Filter Radius", &pcfFilterRadius_, 0.5f, 8.0f, "%.2f texels");
            ImGui::Combo("PCF Samples", &pcfSampleCountIndex_, kPcfSampleLabels, _countof(kPcfSampleLabels));
            ImGui::Checkbox("IGN Screen-Space Rotation", &enableIgnRotation_);
        } else if (filterMethod_ == ShadowFilterMethod::Pcss) {
            ImGui::SliderFloat("Light Size", &pcssLightSize_, 0.05f, 3.0f, "%.2f m");
            ImGui::SliderFloat("Min Penumbra", &pcssMinPenumbra_, 0.25f, 4.0f, "%.2f texels");
            ImGui::Combo("Blocker Samples", &pcssBlockerSamplesIndex_, kBlockerSampleLabels, _countof(kBlockerSampleLabels));
            ImGui::Combo("PCF Samples", &pcssFilterSamplesIndex_, kPcfSampleLabels, _countof(kPcfSampleLabels));
            ImGui::Checkbox("IGN Screen-Space Rotation", &enableIgnRotation_);
        } else if (filterMethod_ == ShadowFilterMethod::Evsm4) {
            ImGui::BeginDisabled(runningAb);
            int ef = static_cast<int>(evsmFormat_);
            const char* efLabels[] = { "FP32 (RGBA32F)", "FP16 (RGBA16F)" };
            if (ImGui::Combo("EVSM Format", &ef, efLabels, _countof(efLabels))) {
                SetEvsmFormat(gfx, static_cast<EvsmFormat>(ef));
            }
            ImGui::EndDisabled();

            const EvsmExponents eff = ClampEvsmExponents(evsmPosExponent_, evsmNegExponent_, evsmFormat_);
            const double vramMb = EstimateEvsmVramMB(shadowMapResolution_, evsmFormat_);
            ImGui::Text("Effective Exp: +%.2f / -%.2f  |  VRAM (Ping-Pong): %.1f MB",
                eff.positive, eff.negative, vramMb);

            ImGui::SliderFloat("Positive Exponent", &evsmPosExponent_, 1.0f, 42.0f, "%.2f");
            ImGui::SliderFloat("Negative Exponent", &evsmNegExponent_, 1.0f, 42.0f, "%.2f");
            if (evsmFormat_ == EvsmFormat::Float16 &&
                (evsmPosExponent_ > 5.54f || evsmNegExponent_ > 5.54f)) {
                ImGui::TextColored(ImVec4(0.95f, 0.80f, 0.30f, 1.0f),
                    "FP16 clamps exponents to 5.54 to prevent overflow.");
            }
            ImGui::SliderInt("Blur Radius", &evsmBlurRadius_, 0, 8, "%d texels");
            ImGui::SliderFloat("Light Bleed Reduction", &evsmLightBleedReduction_, 0.0f, 0.80f, "%.2f");
            ImGui::SliderFloat("Min Variance", &evsmMinVariance_, 0.00001f, 0.01f, "%.5f",
                ImGuiSliderFlags_Logarithmic);
        }

        ImGui::Separator();
        ImGui::SliderFloat("Constant Bias", &constantBias_, 0.0f, 0.005f, "%.5f");
        ImGui::SliderFloat("Slope-Scaled Bias", &slopeScaledBias_, 0.0f, 0.01f, "%.5f");
        ImGui::SliderFloat("Normal Offset Bias", &normalOffsetBias_, 0.0f, 3.0f, "%.2f texels");
    }

    // 4. Lighting & Scene
    if (ImGui::CollapsingHeader("Light, Camera & Hero", ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::SliderFloat("Light Azimuth", &lightAzimuthDeg_, 0.0f, 360.0f, "%.0f deg");
        ImGui::SliderFloat("Light Elevation", &lightElevationDeg_, 10.0f, 88.0f, "%.0f deg");
        ImGui::Checkbox("Pause Floating Caster", &pauseAnimation_);

        int camMode = static_cast<int>(camera_.Mode());
        if (ImGui::RadioButton("Orbit", &camMode, 0)) camera_.SetMode(CameraMode::Orbit);
        ImGui::SameLine();
        if (ImGui::RadioButton("Fly", &camMode, 1)) camera_.SetMode(CameraMode::Fly);
        ImGui::SameLine();
        if (ImGui::Button("Reset Camera")) {
            camera_.FrameBounds({ 0.0f, 1.5f, 0.0f }, 5.2f);
            camera_.SetClipPlanes(0.1f, 120.0f);
        }

        ImGui::Separator();
        ImGui::Text("Hero: %s (%u tris)", activeHeroLabel_.c_str(), heroTriangles_);
        if (ImGui::Button("Reset to Icosphere")) {
            LoadHeroIcosphere(gfx);
        }

        const std::string comboPreviewStr = (selectedExternalIndex_ >= 0 &&
            selectedExternalIndex_ < static_cast<int>(externalModelPaths_.size()))
            ? externalModelPaths_[static_cast<size_t>(selectedExternalIndex_)].filename().string()
            : std::string("(select from assets/external/)");
        ImGui::SetNextItemWidth(em * 14.0f);
        if (ImGui::BeginCombo("##ExtHeroModels", comboPreviewStr.c_str())) {
            for (int i = 0; i < static_cast<int>(externalModelPaths_.size()); ++i) {
                const std::string name = externalModelPaths_[static_cast<size_t>(i)].filename().string();
                const bool sel = (i == selectedExternalIndex_);
                if (ImGui::Selectable(name.c_str(), sel)) {
                    selectedExternalIndex_ = i;
                    LoadHeroExternal(gfx, externalModelPaths_[static_cast<size_t>(i)]);
                }
            }
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        if (ImGui::Button("Rescan")) {
            RefreshExternalModelList();
        }

        ImGui::SetNextItemWidth(em * 14.0f);
        ImGui::InputTextWithHint("##CustomHeroPath", "Path to .glb/.gltf/.obj...",
            customPathBuf_, sizeof(customPathBuf_));
        ImGui::SameLine();
        if (ImGui::Button("Load") && customPathBuf_[0] != '\0') {
            LoadHeroExternal(gfx, std::filesystem::path(customPathBuf_));
        }
        if (!modelError_.empty()) {
            ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.45f, 1.0f), "%s", modelError_.c_str());
        }
    }

    // 5. GPU Profiler & A/B Compare
    if (ImGui::CollapsingHeader("GPU Profiler & A/B Compare", ImGuiTreeNodeFlags_DefaultOpen)) {
        if (gpuProfiler_.IsTimestampSupported()) {
            const double totalMs = lastPass0Ms_ + lastPass1Ms_ + lastPass2Ms_;
            ImGui::Text("Shadow Depth: %.3f ms | EVSM Prefilter: %.3f ms | Main: %.3f ms | Total: %.3f ms",
                lastPass0Ms_, lastPass1Ms_, lastPass2Ms_, totalMs);
        }

        const char* presetLabels[] = {
            "PCSS vs PCF",
            "PCF vs Hard",
            "EVSM4 vs PCSS",
            "EVSM4 vs PCF",
            "EVSM4 FP32 vs FP16",
        };
        int presetIdx = static_cast<int>(abPreset_);
        ImGui::BeginDisabled(runningAb);
        if (ImGui::Combo("A/B Preset", &presetIdx, presetLabels, _countof(presetLabels))) {
            abPreset_ = static_cast<AbComparePreset>(presetIdx);
            abBenchmark_.ClearSnapshots();
        }
        if (ImGui::Button("Run A/B (Same Camera)")) {
            StartAbBenchmark(gfx);
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(runningAb || (!abBenchmark_.snapshotA.valid && !abBenchmark_.snapshotB.valid));
        if (ImGui::SmallButton("Clear A/B")) {
            abBenchmark_.ClearSnapshots();
        }
        ImGui::EndDisabled();

        GpuAbUiDesc desc{};
        switch (abPreset_) {
        case AbComparePreset::PcssVsPcf:
            desc.pathALabel = "PCSS";
            desc.pathBLabel = "PCF";
            break;
        case AbComparePreset::PcfVsHard:
            desc.pathALabel = "PCF";
            desc.pathBLabel = "Hard";
            break;
        case AbComparePreset::Evsm4VsPcss:
            desc.pathALabel = "EVSM4";
            desc.pathBLabel = "PCSS";
            break;
        case AbComparePreset::Evsm4VsPcf:
            desc.pathALabel = "EVSM4";
            desc.pathBLabel = "PCF";
            break;
        case AbComparePreset::Evsm4Fp32VsFp16:
            desc.pathALabel = "EVSM4 FP32";
            desc.pathBLabel = "EVSM4 FP16";
            break;
        }
        desc.pathASupported = true;
        desc.showComputeSubPass = false;
        desc.vsOnlyComparison = true;
        desc.hideCaptureButton = true;
        desc.currentPathIndex = 0u;
        desc.liveCameraHash = ComputeCameraPoseHash(camera_.Position(), camera_.Forward());

        DrawGpuAbCompareUi(desc, gpuProfiler_, abBenchmark_, liveSnapshot_);
    }

    if (!shaderError_.empty()) {
        ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.45f, 1.0f), "%s", shaderError_.c_str());
    }

    ImGui::End();
}

SampleEntry MakeShadowCsmSample() {
    SampleEntry entry{};
    entry.info.id = "shadow_csm";
    entry.info.name = "CSM & Soft Shadows";
    entry.info.description =
        "Cascaded Shadow Maps (PSSM + Texel Snapping + Pancaking) comparing Hard, PCF, PCSS, and EVSM4 (FP32/FP16 Compute Blur) with 3-pass GPU profiling.";
    entry.info.tags = { "Phase2", "Shadow", "CSM", "PCSS", "EVSM4" };
    entry.factory = []() { return std::make_unique<ShadowCsmSample>(); };
    return entry;
}

} // namespace gfxbox
