#include "samples/virtual_shadow_map/vsm_sample.h"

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

constexpr uint32_t kPoolResChoices[] = { 512u, 1024u, 2048u, 4096u };
constexpr const char* kPoolResLabels[] = {
    "512 x 512 (16p)",
    "1024 x 1024 (64p)",
    "2048 x 2048 (256p)",
    "4096 x 4096 (1024p)",
};

constexpr uint32_t kDynamicCountChoices[] = { 0u, 1u, 4u, 8u };
constexpr const char* kDynamicCountLabels[] = { "0 (Static)", "1", "4", "8" };

constexpr uint32_t kSrvSlotMainDepth = 0u;
constexpr uint32_t kSrvSlotPhysicalPool = 1u;
constexpr uint32_t kUavSlotBase = 2u; // 2..11 (10 UAVs)
constexpr uint32_t kUavSlotCount = 10u;
constexpr uint32_t kSrvUavHeapCount = 12u;

struct VsmClipmapLevelGpu {
    XMFLOAT4X4 lightViewProj{};
    XMFLOAT4 params{};   // x=worldSize, y=pageWorldSize, z=texelWorldSize, w=orthoDepth
    int32_t origin[4]{}; // xy=currOrigin, zw=prevOrigin
};
static_assert(sizeof(VsmClipmapLevelGpu) == 96);

struct VsmSceneCB {
    XMFLOAT4X4 cameraView{};
    XMFLOAT4X4 cameraViewProj{};
    XMFLOAT4X4 invCameraViewProj{};
    VsmClipmapLevelGpu levels[kVsmMaxClipmapLevels]{};

    XMFLOAT4 cameraPos{}; // xyz=world pos, w=tanHalfFovY
    XMFLOAT4 lightDir{};  // xyz=normalized dir toward light, w=clipmapLodBias

    uint32_t viewportWidth = 1280;
    uint32_t viewportHeight = 720;
    uint32_t levelCount = 4;
    uint32_t poolResolution = 2048;

    uint32_t poolPagesPerAxis = 16;
    uint32_t poolCapacity = 256;
    uint32_t objectCount = 0;
    uint32_t maxDrawJobs = kVsmMaxShadowDrawJobs;

    uint32_t vizMode = 0;
    uint32_t filterMode = 1;
    float constantBias = 0.003f;
    float slopeScaledBias = 0.008f;

    float normalOffsetBias = 1.25f;
    float level0WorldSize = 16.0f;
    uint32_t currentFrame = 0;
    uint32_t forceFullInvalidate = 1;

    uint32_t enablePageCache = 1;
    uint32_t activeDynamicCount = 1;
    uint32_t pad0 = 0;
    uint32_t pad1 = 0;
};
static_assert(sizeof(VsmSceneCB) == 880);
constexpr UINT64 kSceneCbAlignedSize = (sizeof(VsmSceneCB) + 255ull) & ~255ull;

struct VsmAllocatedPageGpu {
    uint32_t level;
    uint32_t vx;
    uint32_t vy;
    uint32_t packedPhys;
};
static_assert(sizeof(VsmAllocatedPageGpu) == 16);

struct VsmDrawJobGpu {
    uint32_t objectIndex;
    uint32_t level;
    uint32_t vx;
    uint32_t vy;
    uint32_t px;
    uint32_t py;
    uint32_t pad0;
    uint32_t pad1;
};
static_assert(sizeof(VsmDrawJobGpu) == 32);

struct VsmShadowIndirectCommandGpu {
    uint32_t jobIndex;
    uint32_t indexCountPerInstance;
    uint32_t instanceCount;
    uint32_t startIndexLocation;
    int32_t baseVertexLocation;
    uint32_t startInstanceLocation;
};
static_assert(sizeof(VsmShadowIndirectCommandGpu) == 24);

constexpr uint32_t kStatsUintCount = 16u;
constexpr UINT64 kStatsByteSize = kStatsUintCount * sizeof(uint32_t);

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

void UavBarrier(ID3D12GraphicsCommandList* cmd, ID3D12Resource* res) {
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
    b.UAV.pResource = res;
    cmd->ResourceBarrier(1, &b);
}

bool CreateUavBuffer(
    ID3D12Device* device,
    UINT64 byteSize,
    ComPtr<ID3D12Resource>& outBuf,
    D3D12_RESOURCE_STATES& outState) {
    outBuf.Reset();
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;

    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    desc.Width = std::max<UINT64>(256ull, byteSize);
    desc.Height = 1;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.SampleDesc.Count = 1;
    desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;

    outState = D3D12_RESOURCE_STATE_COMMON;
    return SUCCEEDED(device->CreateCommittedResource(
        &heap, D3D12_HEAP_FLAG_NONE, &desc, outState, nullptr, IID_PPV_ARGS(&outBuf)));
}

bool CreateUploadBuffer(ID3D12Device* device, UINT64 byteSize, ComPtr<ID3D12Resource>& outBuf) {
    outBuf.Reset();
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_UPLOAD;

    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    desc.Width = std::max<UINT64>(256ull, byteSize);
    desc.Height = 1;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.SampleDesc.Count = 1;
    desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

    return SUCCEEDED(device->CreateCommittedResource(
        &heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&outBuf)));
}

bool CreateReadbackBuffer(ID3D12Device* device, UINT64 byteSize, ComPtr<ID3D12Resource>& outBuf) {
    outBuf.Reset();
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_READBACK;

    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    desc.Width = std::max<UINT64>(256ull, byteSize);
    desc.Height = 1;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.SampleDesc.Count = 1;
    desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

    return SUCCEEDED(device->CreateCommittedResource(
        &heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&outBuf)));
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
    if (!CreateUploadBuffer(gfx.Device(), byteSize, upload)) {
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

bool SerializeAndCreateRootSig(
    ID3D12Device* device,
    const D3D12_ROOT_SIGNATURE_DESC& desc,
    ComPtr<ID3D12RootSignature>& outSig,
    std::string& outError,
    const char* label) {
    ComPtr<ID3DBlob> sigBlob;
    ComPtr<ID3DBlob> errBlob;
    const HRESULT hr = D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, &sigBlob, &errBlob);
    if (FAILED(hr) || !sigBlob) {
        outError = errBlob
            ? std::string(static_cast<const char*>(errBlob->GetBufferPointer()), errBlob->GetBufferSize())
            : std::string("D3D12SerializeRootSignature failed: ") + label;
        return false;
    }
    if (FAILED(device->CreateRootSignature(0, sigBlob->GetBufferPointer(), sigBlob->GetBufferSize(),
            IID_PPV_ARGS(&outSig)))) {
        outError = std::string("CreateRootSignature failed: ") + label;
        return false;
    }
    return true;
}

const D3D12_INPUT_ELEMENT_DESC kVsmInputLayout[] = {
    { "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, offsetof(VsmVertex, position), D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
    { "NORMAL",   0, DXGI_FORMAT_R32G32B32_FLOAT, 0, offsetof(VsmVertex, normal),   D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
    { "COLOR",    0, DXGI_FORMAT_R32G32B32_FLOAT, 0, offsetof(VsmVertex, color),    D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
    { "TEXCOORD", 0, DXGI_FORMAT_R32_UINT,        0, offsetof(VsmVertex, materialFlags), D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
};

} // namespace

bool VirtualShadowMapSample::OnInit(GfxContext& gfx) {
    RefreshExternalModelList();

    if (!CreateDescriptorHeaps(gfx)) {
        return false;
    }
    if (!BuildPipelines(gfx)) {
        return false;
    }
    if (!CreatePersistentBuffers(gfx)) {
        return false;
    }
    if (!CreateMainDepthBuffer(gfx, gfx.Width(), gfx.Height())) {
        return false;
    }
    if (!CreatePhysicalPool(gfx, poolResolution_)) {
        return false;
    }
    if (!LoadHeroIcosphere(gfx)) {
        return false;
    }

    camera_.SetClipPlanes(0.1f, 250.0f);
    camera_.FrameBounds({ 0.0f, 1.8f, 0.0f }, 8.5f);
    camera_.SetMoveSpeed(12.0f);
    camera_.SetAspectRatio(
        static_cast<float>(std::max(1u, gfx.Width())) / static_cast<float>(std::max(1u, gfx.Height())));

    gpuProfiler_.Initialize(gfx.Device(), gfx.CommandQueue(), kMaxFrames, 4u);
    return true;
}

void VirtualShadowMapSample::OnShutdown(GfxContext& /*gfx*/) {
    gpuProfiler_.Shutdown();

    sceneMesh_.vb.Reset();
    sceneMesh_.ib.Reset();
    for (auto& cb : sceneConstantBuffers_) cb.Reset();
    for (auto& ob : objectBuffers_) ob.Reset();
    for (auto& rb : statsReadbackBuffers_) rb.Reset();
    statsReadbackValid_.fill(false);

    pageTableBuffer_.Reset();
    physicalMetaBuffer_.Reset();
    allocatedPagesBuffer_.Reset();
    freeSlotsBuffer_.Reset();
    evictSlotsBuffer_.Reset();
    drawJobsBuffer_.Reset();
    shadowIndirectArgsBuffer_.Reset();
    shadowDrawCountBuffer_.Reset();
    clearIndirectArgsBuffer_.Reset();
    statsBuffer_.Reset();

    physicalPool_.Reset();
    mainDepthBuffer_.Reset();
    dsvHeap_.Reset();
    srvUavHeap_.Reset();

    overlayPso_.Reset();
    overlayRootSig_.Reset();
    mainPso_.Reset();
    mainRootSig_.Reset();
    shadowCmdSig_.Reset();
    clearCmdSig_.Reset();
    shadowRasterPso_.Reset();
    clearTilePso_.Reset();
    shadowRasterRootSig_.Reset();
    buildShadowDrawsPso_.Reset();
    allocateNewPagesPso_.Reset();
    gatherAvailableSlotsPso_.Reset();
    processCacheHitsPso_.Reset();
    markPagesPso_.Reset();
    invalidateDynamicPso_.Reset();
    beginFrameCachePso_.Reset();
    pageManageRootSig_.Reset();
    prepassPso_.Reset();
    prepassRootSig_.Reset();
}

void VirtualShadowMapSample::OnResize(GfxContext& gfx, uint32_t width, uint32_t height) {
    if (width == 0 || height == 0) {
        return;
    }
    camera_.SetAspectRatio(static_cast<float>(width) / static_cast<float>(height));
    CreateMainDepthBuffer(gfx, width, height);
}

void VirtualShadowMapSample::OnUpdate(const FrameContext& frame) {
    camera_.UpdateFromImGui(frame.deltaSeconds, frame.width, frame.height);
    if (!pauseAnimation_) {
        animationTime_ += frame.deltaSeconds;
    }

    UpdateVsmDynamicCasters(scene_, animationTime_, activeDynamicCount_);
}

GpuPathSnapshot VirtualShadowMapSample::BuildLiveSnapshot() const {
    const GpuPassMetrics& m0 = gpuProfiler_.Metrics(0);
    const GpuPassMetrics& m1 = gpuProfiler_.Metrics(1);
    const GpuPassMetrics& m2 = gpuProfiler_.Metrics(2);
    const GpuPassMetrics& m3 = gpuProfiler_.Metrics(3);

    GpuPathSnapshot snap{};
    snap.valid = m0.valid && m1.valid && m2.valid && m3.valid;
    snap.gpuLastMs = m0.lastMs + m1.lastMs + m2.lastMs + m3.lastMs;
    snap.gpuTotalMs = m0.avgMs + m1.avgMs + m2.avgMs + m3.avgMs;
    snap.gpuSubPass0Ms = m1.lastMs; // Pass 1: Mark & Alloc CS
    snap.gpuSubPass1Ms = m2.lastMs; // Pass 2: Clear & Raster
    snap.emittedPrimitives = m2.iaPrimitives;
    snap.cInvocations = m2.cInvocations;
    snap.cPrimitives = m2.cPrimitives;
    snap.vsInvocations = m2.vsInvocations;
    snap.csInvocations = m1.csInvocations;
    snap.psInvocations = m3.psInvocations;
    snap.cameraHash = ComputeCameraPoseHash(camera_.Position(), camera_.Forward());
    return snap;
}

void VirtualShadowMapSample::TransitionTrackedBuffer(
    ID3D12GraphicsCommandList* cmd,
    ID3D12Resource* res,
    D3D12_RESOURCE_STATES& currentState,
    D3D12_RESOURCE_STATES targetState) {
    if (currentState == targetState) {
        return;
    }
    TransitionBarrier(cmd, res, currentState, targetState);
    currentState = targetState;
}

void VirtualShadowMapSample::OnRender(GfxContext& /*gfx*/, const FrameContext& frame) {
    if (!frame.cmdList || !mainDepthBuffer_ || !physicalPool_ || scene_.objects.empty()) {
        return;
    }

    const uint32_t frameIdx = frame.frameIndex % kMaxFrames;
    const uint32_t poolPagesPerAxis = std::max(1u, poolResolution_ / kVsmPageSize);
    const uint32_t poolCapacity = poolPagesPerAxis * poolPagesPerAxis;

    // 1. Resolve completed GPU profiler & stats readback for this frame slot.
    gpuProfiler_.ResolveCompletedFrame(frameIdx);
    if (statsReadbackValid_[frameIdx] && statsReadbackBuffers_[frameIdx]) {
        const D3D12_RANGE readRange{ 0, kStatsByteSize };
        uint32_t* raw = nullptr;
        if (SUCCEEDED(statsReadbackBuffers_[frameIdx]->Map(0, &readRange, reinterpret_cast<void**>(&raw))) && raw) {
            lastRequestedPages_ = raw[0];
            lastAllocatedPages_ = std::min(raw[1], poolCapacity); // pages rendered this frame
            lastOverflowPages_ = raw[2];
            lastShadowDrawCount_ = std::min(raw[3], kVsmMaxShadowDrawJobs);
            lastDroppedDrawJobs_ = raw[4];
            lastCacheHitPages_ = raw[5];
            lastDirtyRedrawnPages_ = raw[6];
            lastNewlyAllocatedPages_ = raw[7];
            lastEvictedPages_ = raw[8];
            lastPoolUsedPages_ = std::min(raw[9], poolCapacity);
            const D3D12_RANGE emptyWrite{ 0, 0 };
            statsReadbackBuffers_[frameIdx]->Unmap(0, &emptyWrite);
        }
    }

    liveSnapshot_ = BuildLiveSnapshot();
    if (abBenchmark_.IsRunning()) {
        bool pathChanged = false;
        const uint32_t curPath = enablePageCache_ ? 0u : 1u;
        const uint32_t nextPath = abBenchmark_.Tick(curPath, liveSnapshot_, gpuProfiler_, pathChanged);
        if (pathChanged) {
            enablePageCache_ = (nextPath == 0u);
            forceFullInvalidate_ = true;
            statsReadbackValid_.fill(false);
        }
    }

    // 2. Detect full invalidation triggers & advance cache frame counter.
    ++currentFrameNumber_;
    if (currentFrameNumber_ == 0u) {
        currentFrameNumber_ = 1u;
        forceFullInvalidate_ = true;
    }

    const bool lightChanged =
        std::abs(lightAzimuthDeg_ - prevLightAzimuthDeg_) > 1e-4f ||
        std::abs(lightElevationDeg_ - prevLightElevationDeg_) > 1e-4f;
    const bool clipmapChanged =
        levelCount_ != prevLevelCount_ ||
        std::abs(level0WorldSize_ - prevLevel0WorldSize_) > 1e-4f;

    const bool doFullInvalidate =
        forceFullInvalidate_ || !enablePageCache_ || !hasPrevOrigins_ || lightChanged || clipmapChanged;

    // 3. Upload constant buffer & object buffer for this frame.
    const XMFLOAT3 lightDir = ComputeLightDirTowardLight();
    const XMMATRIX camView = camera_.ViewMatrix();
    const XMMATRIX camProj = camera_.ProjectionMatrix();
    const XMMATRIX camVP = XMMatrixMultiply(camView, camProj);
    const XMMATRIX invCamVP = XMMatrixInverse(nullptr, camVP);

    VsmClipmapParams clipParams{};
    clipParams.cameraPos = camera_.Position();
    clipParams.lightDirTowardLight = lightDir;
    clipParams.level0WorldSize = level0WorldSize_;
    clipParams.levelCount = levelCount_;
    clipParams.sceneBoundsMin = scene_.boundsMin;
    clipParams.sceneBoundsMax = scene_.boundsMax;
    const auto clipmaps = ComputeVsmClipmaps(clipParams);

    VsmSceneCB cb{};
    XMStoreFloat4x4(&cb.cameraView, camView);
    XMStoreFloat4x4(&cb.cameraViewProj, camVP);
    XMStoreFloat4x4(&cb.invCameraViewProj, invCamVP);
    for (uint32_t lv = 0; lv < kVsmMaxClipmapLevels; ++lv) {
        cb.levels[lv].lightViewProj = clipmaps[lv].lightViewProj;
        cb.levels[lv].params = {
            clipmaps[lv].worldSize,
            clipmaps[lv].pageWorldSize,
            clipmaps[lv].texelWorldSize,
            clipmaps[lv].orthoDepth,
        };
        cb.levels[lv].origin[0] = clipmaps[lv].pageOriginX;
        cb.levels[lv].origin[1] = clipmaps[lv].pageOriginY;
        cb.levels[lv].origin[2] = hasPrevOrigins_ ? prevOriginX_[lv] : clipmaps[lv].pageOriginX;
        cb.levels[lv].origin[3] = hasPrevOrigins_ ? prevOriginY_[lv] : clipmaps[lv].pageOriginY;
        prevOriginX_[lv] = clipmaps[lv].pageOriginX;
        prevOriginY_[lv] = clipmaps[lv].pageOriginY;
    }
    hasPrevOrigins_ = true;
    prevLightAzimuthDeg_ = lightAzimuthDeg_;
    prevLightElevationDeg_ = lightElevationDeg_;
    prevLevelCount_ = levelCount_;
    prevLevel0WorldSize_ = level0WorldSize_;
    forceFullInvalidate_ = false;

    const XMFLOAT3 camPos = camera_.Position();
    cb.cameraPos = { camPos.x, camPos.y, camPos.z, std::tan(camera_.FovYRadians() * 0.5f) };
    cb.lightDir = { lightDir.x, lightDir.y, lightDir.z, clipmapLodBias_ };
    cb.viewportWidth = std::max(1u, frame.width);
    cb.viewportHeight = std::max(1u, frame.height);
    cb.levelCount = std::clamp(levelCount_, 1u, kVsmMaxClipmapLevels);
    cb.poolResolution = poolResolution_;
    cb.poolPagesPerAxis = poolPagesPerAxis;
    cb.poolCapacity = poolCapacity;
    cb.objectCount = static_cast<uint32_t>(std::min<size_t>(scene_.objects.size(), kMaxObjects));
    cb.maxDrawJobs = kVsmMaxShadowDrawJobs;
    cb.vizMode = static_cast<uint32_t>(vizMode_);
    cb.filterMode = static_cast<uint32_t>(filterMode_);
    cb.constantBias = constantBias_;
    cb.slopeScaledBias = slopeScaledBias_;
    cb.normalOffsetBias = normalOffsetBias_;
    cb.level0WorldSize = level0WorldSize_;
    cb.currentFrame = currentFrameNumber_;
    cb.forceFullInvalidate = doFullInvalidate ? 1u : 0u;
    cb.enablePageCache = enablePageCache_ ? 1u : 0u;
    cb.activeDynamicCount = activeDynamicCount_;

    {
        void* mapped = nullptr;
        const D3D12_RANGE emptyRead{ 0, 0 };
        if (SUCCEEDED(sceneConstantBuffers_[frameIdx]->Map(0, &emptyRead, &mapped)) && mapped) {
            std::memcpy(mapped, &cb, sizeof(cb));
            sceneConstantBuffers_[frameIdx]->Unmap(0, nullptr);
        }
    }
    {
        void* mapped = nullptr;
        const D3D12_RANGE emptyRead{ 0, 0 };
        if (SUCCEEDED(objectBuffers_[frameIdx]->Map(0, &emptyRead, &mapped)) && mapped) {
            std::memcpy(mapped, scene_.objects.data(), cb.objectCount * sizeof(VsmObjectGpu));
            objectBuffers_[frameIdx]->Unmap(0, nullptr);
        }
    }

    ID3D12GraphicsCommandList* cmd = frame.cmdList;
    const D3D12_GPU_VIRTUAL_ADDRESS sceneCbAddr = sceneConstantBuffers_[frameIdx]->GetGPUVirtualAddress();
    const D3D12_GPU_VIRTUAL_ADDRESS objectsAddr = objectBuffers_[frameIdx]->GetGPUVirtualAddress();

    ID3D12DescriptorHeap* heaps[] = { srvUavHeap_.Get() };
    cmd->SetDescriptorHeaps(1, heaps);

    const D3D12_CPU_DESCRIPTOR_HANDLE mainDsv = dsvHeap_->GetCPUDescriptorHandleForHeapStart();
    D3D12_CPU_DESCRIPTOR_HANDLE physDsv = mainDsv;
    physDsv.ptr += dsvDescSize_;

    const D3D12_GPU_DESCRIPTOR_HANDLE heapGpuBase = srvUavHeap_->GetGPUDescriptorHandleForHeapStart();
    D3D12_GPU_DESCRIPTOR_HANDLE mainDepthSrvGpu = heapGpuBase;
    mainDepthSrvGpu.ptr += kSrvSlotMainDepth * srvUavDescSize_;
    D3D12_GPU_DESCRIPTOR_HANDLE physPoolSrvGpu = heapGpuBase;
    physPoolSrvGpu.ptr += kSrvSlotPhysicalPool * srvUavDescSize_;
    D3D12_GPU_DESCRIPTOR_HANDLE uavTableGpu = heapGpuBase;
    uavTableGpu.ptr += kUavSlotBase * srvUavDescSize_;

    const D3D12_VIEWPORT mainVp{ 0.0f, 0.0f, static_cast<float>(frame.width), static_cast<float>(frame.height), 0.0f, 1.0f };
    const D3D12_RECT mainScissor{ 0, 0, static_cast<LONG>(frame.width), static_cast<LONG>(frame.height) };

    // --- Pass 0: Depth Prepass ---
    TransitionTrackedBuffer(cmd, mainDepthBuffer_.Get(), mainDepthState_, D3D12_RESOURCE_STATE_DEPTH_WRITE);
    cmd->ClearDepthStencilView(mainDsv, D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0, 0, nullptr);
    gpuProfiler_.BeginPass(cmd, frameIdx, 0u);

    cmd->RSSetViewports(1, &mainVp);
    cmd->RSSetScissorRects(1, &mainScissor);
    cmd->OMSetRenderTargets(0, nullptr, FALSE, &mainDsv);
    cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    cmd->IASetVertexBuffers(0, 1, &sceneMesh_.vbv);
    cmd->IASetIndexBuffer(&sceneMesh_.ibv);
    cmd->SetGraphicsRootSignature(prepassRootSig_.Get());
    cmd->SetPipelineState(prepassPso_.Get());
    cmd->SetGraphicsRootConstantBufferView(0, sceneCbAddr);
    cmd->SetGraphicsRootShaderResourceView(2, objectsAddr);
    for (uint32_t i = 0; i < cb.objectCount; ++i) {
        const VsmObjectGpu& obj = scene_.objects[i];
        if (obj.aabbMax.w < 0.5f) {
            continue;
        }
        cmd->SetGraphicsRoot32BitConstant(1, i, 0);
        cmd->DrawIndexedInstanced(obj.indexCount, 1, obj.startIndex, obj.baseVertex, 0);
    }

    gpuProfiler_.EndPass(cmd, frameIdx, 0u);

    // --- Pass 1: VSM Persistent Cache Manage, Mark, Hit/Dirty/Alloc & Build Indirect Shadow Draws ---
    TransitionTrackedBuffer(cmd, mainDepthBuffer_.Get(), mainDepthState_, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    TransitionTrackedBuffer(cmd, pageTableBuffer_.Get(), pageTableState_, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    TransitionTrackedBuffer(cmd, physicalMetaBuffer_.Get(), physicalMetaState_, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    TransitionTrackedBuffer(cmd, allocatedPagesBuffer_.Get(), allocatedPagesState_, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    TransitionTrackedBuffer(cmd, freeSlotsBuffer_.Get(), freeSlotsState_, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    TransitionTrackedBuffer(cmd, evictSlotsBuffer_.Get(), evictSlotsState_, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    TransitionTrackedBuffer(cmd, drawJobsBuffer_.Get(), drawJobsState_, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    TransitionTrackedBuffer(cmd, shadowIndirectArgsBuffer_.Get(), shadowIndirectArgsState_, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    TransitionTrackedBuffer(cmd, shadowDrawCountBuffer_.Get(), shadowDrawCountState_, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    TransitionTrackedBuffer(cmd, clearIndirectArgsBuffer_.Get(), clearIndirectArgsState_, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    TransitionTrackedBuffer(cmd, statsBuffer_.Get(), statsState_, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);

    gpuProfiler_.BeginPass(cmd, frameIdx, 1u);

    cmd->SetComputeRootSignature(pageManageRootSig_.Get());
    cmd->SetComputeRootConstantBufferView(0, sceneCbAddr);
    cmd->SetComputeRootShaderResourceView(1, objectsAddr);
    cmd->SetComputeRootDescriptorTable(2, mainDepthSrvGpu);
    cmd->SetComputeRootDescriptorTable(3, uavTableGpu);

    // 1a. BeginFrameCache: reset stats/counters & invalidate scrolled toroidal rows/cols (or full reset)
    cmd->SetPipelineState(beginFrameCachePso_.Get());
    cmd->Dispatch((kVsmPageTableEntries + 63u) / 64u, 1u, 1u);
    UavBarrier(cmd, pageTableBuffer_.Get());
    UavBarrier(cmd, physicalMetaBuffer_.Get());
    UavBarrier(cmd, statsBuffer_.Get());
    UavBarrier(cmd, shadowDrawCountBuffer_.Get());
    UavBarrier(cmd, clearIndirectArgsBuffer_.Get());

    // 1b. InvalidateDynamicPages: mark prev+curr AABBs of moved active dynamic casters dirty
    cmd->SetPipelineState(invalidateDynamicPso_.Get());
    cmd->Dispatch((cb.objectCount + 63u) / 64u, 1u, 1u);
    UavBarrier(cmd, pageTableBuffer_.Get());

    // 1c. MarkPages: mark requested toroidal virtual pages from main depth buffer
    cmd->SetPipelineState(markPagesPso_.Get());
    cmd->Dispatch((cb.viewportWidth + 7u) / 8u, (cb.viewportHeight + 7u) / 8u, 1u);
    UavBarrier(cmd, pageTableBuffer_.Get());

    // 1d. ProcessCacheHits: classify mapped+requested as Hit or DirtyRedrawn, update lastUsedFrame
    cmd->SetPipelineState(processCacheHitsPso_.Get());
    cmd->Dispatch((kVsmPageTableEntries + 63u) / 64u, 1u, 1u);
    UavBarrier(cmd, pageTableBuffer_.Get());
    UavBarrier(cmd, physicalMetaBuffer_.Get());
    UavBarrier(cmd, allocatedPagesBuffer_.Get());
    UavBarrier(cmd, statsBuffer_.Get());

    // 1e. GatherAvailableSlots: collect free & evictable physical slots
    cmd->SetPipelineState(gatherAvailableSlotsPso_.Get());
    cmd->Dispatch((poolCapacity + 63u) / 64u, 1u, 1u);
    UavBarrier(cmd, freeSlotsBuffer_.Get());
    UavBarrier(cmd, evictSlotsBuffer_.Get());
    UavBarrier(cmd, statsBuffer_.Get());

    // 1f. AllocateNewPages: assign free or LRU-evicted slots to unmapped requested pages
    cmd->SetPipelineState(allocateNewPagesPso_.Get());
    cmd->Dispatch((kVsmPageTableEntries + 63u) / 64u, 1u, 1u);
    UavBarrier(cmd, pageTableBuffer_.Get());
    UavBarrier(cmd, physicalMetaBuffer_.Get());
    UavBarrier(cmd, allocatedPagesBuffer_.Get());
    UavBarrier(cmd, statsBuffer_.Get());

    // 1g. BuildShadowDraws: generate Clear & Shadow indirect draws only for DirtyRedrawn + NewlyAllocated pages
    cmd->SetPipelineState(buildShadowDrawsPso_.Get());
    cmd->Dispatch((cb.objectCount + 7u) / 8u, (poolCapacity + 7u) / 8u, 1u);

    gpuProfiler_.EndPass(cmd, frameIdx, 1u);

    // Transition buffers for Pass 2 & stats readback
    TransitionTrackedBuffer(cmd, allocatedPagesBuffer_.Get(), allocatedPagesState_, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    TransitionTrackedBuffer(cmd, drawJobsBuffer_.Get(), drawJobsState_, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    TransitionTrackedBuffer(cmd, shadowIndirectArgsBuffer_.Get(), shadowIndirectArgsState_, D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT);
    TransitionTrackedBuffer(cmd, shadowDrawCountBuffer_.Get(), shadowDrawCountState_, D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT);
    TransitionTrackedBuffer(cmd, clearIndirectArgsBuffer_.Get(), clearIndirectArgsState_, D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT);
    TransitionTrackedBuffer(cmd, statsBuffer_.Get(), statsState_, D3D12_RESOURCE_STATE_COPY_SOURCE);
    cmd->CopyBufferRegion(statsReadbackBuffers_[frameIdx].Get(), 0, statsBuffer_.Get(), 0, kStatsByteSize);
    statsReadbackValid_[frameIdx] = true;
    TransitionTrackedBuffer(cmd, statsBuffer_.Get(), statsState_, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    TransitionTrackedBuffer(cmd, pageTableBuffer_.Get(), pageTableState_, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    TransitionTrackedBuffer(cmd, physicalMetaBuffer_.Get(), physicalMetaState_, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);

    // --- Pass 2: Allocated Physical Page Clear & Indirect VSM Shadow Raster ---
    TransitionTrackedBuffer(cmd, physicalPool_.Get(), physicalPoolState_, D3D12_RESOURCE_STATE_DEPTH_WRITE);
    gpuProfiler_.BeginPass(cmd, frameIdx, 2u);

    const D3D12_VIEWPORT poolVp{ 0.0f, 0.0f, static_cast<float>(poolResolution_), static_cast<float>(poolResolution_), 0.0f, 1.0f };
    const D3D12_RECT poolScissor{ 0, 0, static_cast<LONG>(poolResolution_), static_cast<LONG>(poolResolution_) };
    cmd->RSSetViewports(1, &poolVp);
    cmd->RSSetScissorRects(1, &poolScissor);
    cmd->OMSetRenderTargets(0, nullptr, FALSE, &physDsv);
    cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

    cmd->SetGraphicsRootSignature(shadowRasterRootSig_.Get());
    cmd->SetGraphicsRootConstantBufferView(1, sceneCbAddr);
    cmd->SetGraphicsRootShaderResourceView(2, allocatedPagesBuffer_->GetGPUVirtualAddress());
    cmd->SetGraphicsRootShaderResourceView(3, objectsAddr);
    cmd->SetGraphicsRootShaderResourceView(4, drawJobsBuffer_->GetGPUVirtualAddress());

    // 2a. Clear only allocated physical tiles to depth = 1.0
    cmd->SetPipelineState(clearTilePso_.Get());
    cmd->ExecuteIndirect(clearCmdSig_.Get(), 1u, clearIndirectArgsBuffer_.Get(), 0, nullptr, 0);

    // Ensure cleared depth writes are visible before shadow rasterization begins
    TransitionBarrier(cmd, physicalPool_.Get(), D3D12_RESOURCE_STATE_DEPTH_WRITE, D3D12_RESOURCE_STATE_DEPTH_WRITE);

    // 2b. Rasterize shadow casters clipped via SV_ClipDistance[4]
    cmd->SetPipelineState(shadowRasterPso_.Get());
    cmd->IASetVertexBuffers(0, 1, &sceneMesh_.vbv);
    cmd->IASetIndexBuffer(&sceneMesh_.ibv);
    cmd->ExecuteIndirect(
        shadowCmdSig_.Get(),
        kVsmMaxShadowDrawJobs,
        shadowIndirectArgsBuffer_.Get(),
        0,
        shadowDrawCountBuffer_.Get(),
        0);

    gpuProfiler_.EndPass(cmd, frameIdx, 2u);

    // --- Pass 3: Main Forward Shading or Physical Pool Preview ---
    TransitionTrackedBuffer(cmd, physicalPool_.Get(), physicalPoolState_, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    TransitionTrackedBuffer(cmd, mainDepthBuffer_.Get(), mainDepthState_, D3D12_RESOURCE_STATE_DEPTH_WRITE);

    gpuProfiler_.BeginPass(cmd, frameIdx, 3u);

    const float clearColor[4] = { 0.14f, 0.18f, 0.25f, 1.0f };
    cmd->ClearRenderTargetView(frame.backBufferRtv, clearColor, 0, nullptr);
    cmd->RSSetViewports(1, &mainVp);
    cmd->RSSetScissorRects(1, &mainScissor);
    cmd->OMSetRenderTargets(1, &frame.backBufferRtv, FALSE, &mainDsv);
    cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

    if (vizMode_ == VsmVizMode::PhysicalPoolPreview) {
        cmd->SetGraphicsRootSignature(overlayRootSig_.Get());
        cmd->SetPipelineState(overlayPso_.Get());
        cmd->SetGraphicsRootConstantBufferView(0, sceneCbAddr);
        cmd->SetGraphicsRootDescriptorTable(1, physPoolSrvGpu);
        cmd->SetGraphicsRootShaderResourceView(2, statsBuffer_->GetGPUVirtualAddress());
        cmd->SetGraphicsRootShaderResourceView(3, physicalMetaBuffer_->GetGPUVirtualAddress());
        cmd->DrawInstanced(3, 1, 0, 0);
    } else {
        cmd->SetGraphicsRootSignature(mainRootSig_.Get());
        cmd->SetPipelineState(mainPso_.Get());
        cmd->SetGraphicsRootConstantBufferView(0, sceneCbAddr);
        cmd->SetGraphicsRootShaderResourceView(2, objectsAddr);
        cmd->SetGraphicsRootDescriptorTable(3, physPoolSrvGpu);
        cmd->SetGraphicsRootShaderResourceView(4, pageTableBuffer_->GetGPUVirtualAddress());
        cmd->IASetVertexBuffers(0, 1, &sceneMesh_.vbv);
        cmd->IASetIndexBuffer(&sceneMesh_.ibv);
        for (uint32_t i = 0; i < cb.objectCount; ++i) {
            const VsmObjectGpu& obj = scene_.objects[i];
            if (obj.aabbMax.w < 0.5f) {
                continue;
            }
            cmd->SetGraphicsRoot32BitConstant(1, i, 0);
            cmd->DrawIndexedInstanced(obj.indexCount, 1, obj.startIndex, obj.baseVertex, 0);
        }
    }

    gpuProfiler_.EndPass(cmd, frameIdx, 3u);
    // frame.backBuffer remains in D3D12_RESOURCE_STATE_RENDER_TARGET per ISample contract.
}

void VirtualShadowMapSample::OnGui(GfxContext& gfx) {
    ImGui::SetNextWindowPos(ImVec2(12.0f, 12.0f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(340.0f, 640.0f), ImGuiCond_FirstUseEver);
    ImGui::Begin("Virtual Shadow Maps Controls");

    if (!shaderError_.empty()) {
        ImGui::TextColored(ImVec4(1.0f, 0.35f, 0.35f, 1.0f), "Shader Error: %s", shaderError_.c_str());
    }

    ImGui::Text("Phase 2: Persistent Page Cache & Dirty Redraw");
    ImGui::Separator();

    // Persistent Page Cache controls
    if (ImGui::CollapsingHeader("Persistent Page Cache", ImGuiTreeNodeFlags_DefaultOpen)) {
        const bool runningAb = abBenchmark_.IsRunning();
        ImGui::BeginDisabled(runningAb);
        bool cacheOn = enablePageCache_;
        if (ImGui::Checkbox("Enable Page Cache", &cacheOn)) {
            SetEnablePageCache(cacheOn);
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("Invalidate Cache")) {
            InvalidateCache();
        }
        if (ImGui::Combo("Dynamic Casters", &dynamicCountIndex_, kDynamicCountLabels, _countof(kDynamicCountLabels))) {
            SetDynamicCasterCount(kDynamicCountChoices[dynamicCountIndex_]);
        }
        ImGui::Checkbox("Pause Dynamic Casters", &pauseAnimation_);
    }

    // Clipmap & Physical Pool controls
    if (ImGui::CollapsingHeader("Clipmap & Physical Page Pool", ImGuiTreeNodeFlags_DefaultOpen)) {
        int lvCount = static_cast<int>(levelCount_);
        if (ImGui::SliderInt("Clipmap Levels", &lvCount, 1, static_cast<int>(kVsmMaxClipmapLevels))) {
            SetClipmapLevelCount(static_cast<uint32_t>(lvCount));
        }
        ImGui::SliderFloat("Level 0 World Size (m)", &level0WorldSize_, 8.0f, 64.0f, "%.1f m");
        ImGui::SliderFloat("Clipmap LOD Bias", &clipmapLodBias_, -2.0f, 2.0f, "%.2f");
        if (ImGui::Combo("Physical Pool Size", &poolResIndex_, kPoolResLabels, _countof(kPoolResLabels))) {
            SetPhysicalPoolResolution(gfx, kPoolResChoices[poolResIndex_]);
        }
    }

    // Filter & Bias
    if (ImGui::CollapsingHeader("Filter, Bias & Lighting")) {
        const char* filterItems[] = { "Hard (1-tap)", "PCF 3x3 (tile-clamped)" };
        int filterIdx = static_cast<int>(filterMode_);
        if (ImGui::Combo("Filter Mode", &filterIdx, filterItems, _countof(filterItems))) {
            filterMode_ = static_cast<VsmFilterMode>(filterIdx);
        }
        ImGui::SliderFloat("Normal Offset Bias", &normalOffsetBias_, 0.0f, 4.0f, "%.2f");
        ImGui::SliderFloat("Constant Bias", &constantBias_, 0.0f, 0.02f, "%.4f");
        ImGui::SliderFloat("Slope-Scaled Bias", &slopeScaledBias_, 0.0f, 0.04f, "%.4f");
        ImGui::SliderFloat("Light Azimuth", &lightAzimuthDeg_, 0.0f, 360.0f, "%.1f deg");
        ImGui::SliderFloat("Light Elevation", &lightElevationDeg_, 10.0f, 88.0f, "%.1f deg");
    }

    // Visualization
    if (ImGui::CollapsingHeader("Debug Visualization", ImGuiTreeNodeFlags_DefaultOpen)) {
        const char* vizItems[] = {
            "Shaded",
            "Shadow Factor Only",
            "Clipmap Level",
            "Virtual Page Grid",
            "Physical Pool Preview",
            "Cache Status",
        };
        int vizIdx = static_cast<int>(vizMode_);
        if (ImGui::Combo("Viz Mode", &vizIdx, vizItems, _countof(vizItems))) {
            vizMode_ = static_cast<VsmVizMode>(vizIdx);
        }
    }

    // Hero Model replacement
    if (ImGui::CollapsingHeader("Hero Model (assets/external/)")) {
        ImGui::Text("Active: %s (%u tris)", activeHeroLabel_.c_str(), heroTriangles_);
        if (ImGui::Button("Use Default Icosphere")) {
            LoadHeroIcosphere(gfx);
        }
        ImGui::SameLine();
        if (ImGui::Button("Rescan")) {
            RefreshExternalModelList();
        }
        if (!externalModelPaths_.empty()) {
            const char* preview = (selectedExternalIndex_ >= 0 &&
                selectedExternalIndex_ < static_cast<int>(externalModelPaths_.size()))
                ? externalModelPaths_[selectedExternalIndex_].filename().string().c_str()
                : "(Select external model)";
            if (ImGui::BeginCombo("External Models", preview)) {
                for (int i = 0; i < static_cast<int>(externalModelPaths_.size()); ++i) {
                    const bool selected = (i == selectedExternalIndex_);
                    const std::string name = externalModelPaths_[i].filename().string();
                    if (ImGui::Selectable(name.c_str(), selected)) {
                        selectedExternalIndex_ = i;
                        LoadHeroExternal(gfx, externalModelPaths_[i]);
                    }
                    if (selected) {
                        ImGui::SetItemDefaultFocus();
                    }
                }
                ImGui::EndCombo();
            }
        } else {
            ImGui::TextDisabled("No .glb/.gltf/.obj found in assets/external/");
        }
        ImGui::InputText("Custom Path", customPathBuf_, sizeof(customPathBuf_));
        if (ImGui::Button("Load Path") && customPathBuf_[0] != '\0') {
            LoadHeroExternal(gfx, std::filesystem::path(customPathBuf_));
        }
        if (!modelError_.empty()) {
            ImGui::TextColored(ImVec4(1.0f, 0.35f, 0.35f, 1.0f), "%s", modelError_.c_str());
        }
    }

    // GPU Stats & Pass Timings
    if (ImGui::CollapsingHeader("VSM Cache Statistics & Profiling", ImGuiTreeNodeFlags_DefaultOpen)) {
        const uint32_t pagesPerAxis = std::max(1u, poolResolution_ / kVsmPageSize);
        const uint32_t capacity = pagesPerAxis * pagesPerAxis;
        const float utilPct = 100.0f * static_cast<float>(lastPoolUsedPages_) / static_cast<float>(capacity);
        const float hitRatePct = (lastRequestedPages_ > 0u)
            ? (100.0f * static_cast<float>(lastCacheHitPages_) / static_cast<float>(lastRequestedPages_))
            : 0.0f;

        ImGui::Text("Requested: %u", lastRequestedPages_);
        ImGui::Text("Cache Hit: %u (%.1f%%)", lastCacheHitPages_, hitRatePct);
        ImGui::Text("Dirty Redrawn: %u", lastDirtyRedrawnPages_);
        ImGui::Text("Newly Allocated: %u", lastNewlyAllocatedPages_);
        ImGui::Text("Evicted: %u", lastEvictedPages_);
        if (lastOverflowPages_ > 0u) {
            ImGui::TextColored(ImVec4(1.0f, 0.25f, 0.85f, 1.0f), "Overflow: %u (Coarse Fallback)", lastOverflowPages_);
        } else {
            ImGui::Text("Overflow: 0");
        }
        ImGui::Text("Pool Used / Cap: %u / %u (%.1f%%)", lastPoolUsedPages_, capacity, utilPct);
        ImGui::Text("Indirect Draws: %u / %u", lastShadowDrawCount_, kVsmMaxShadowDrawJobs);
        if (lastDroppedDrawJobs_ > 0u) {
            ImGui::TextColored(ImVec4(1.0f, 0.65f, 0.20f, 1.0f), "Dropped Draw Jobs: %u", lastDroppedDrawJobs_);
        }

        ImGui::Separator();
        const double p0 = gpuProfiler_.Metrics(0).avgMs;
        const double p1 = gpuProfiler_.Metrics(1).avgMs;
        const double p2 = gpuProfiler_.Metrics(2).avgMs;
        const double p3 = gpuProfiler_.Metrics(3).avgMs;
        ImGui::Text("Pass 0 Depth Prepass:       %.3f ms", p0);
        ImGui::Text("Pass 1 VSM Mark & Alloc CS: %.3f ms", p1);
        ImGui::Text("Pass 2 VSM Clear & Raster:  %.3f ms", p2);
        ImGui::Text("Pass 3 Main Shading:        %.3f ms", p3);
        ImGui::Text("Total GPU:                  %.3f ms", p0 + p1 + p2 + p3);
    }

    // GPU A/B Compare: VSM Cached vs VSM Uncached (same camera)
    if (ImGui::CollapsingHeader("A/B Compare: Cached vs Uncached", ImGuiTreeNodeFlags_DefaultOpen)) {
        GpuAbUiDesc desc{};
        desc.pathALabel = "VSM Cached";
        desc.pathBLabel = "VSM Uncached";
        desc.pathASupported = true;
        desc.showComputeSubPass = true;
        desc.vsOnlyComparison = true;
        desc.currentPathIndex = enablePageCache_ ? 0u : 1u;
        desc.liveCameraHash = ComputeCameraPoseHash(camera_.Position(), camera_.Forward());

        DrawGpuAbCompareUi(desc, gpuProfiler_, abBenchmark_, liveSnapshot_);
        if (abBenchmark_.snapshotA.valid && abBenchmark_.snapshotB.valid && gpuProfiler_.IsTimestampSupported()) {
            ImGui::Text("Pass 1 (CS)  Cached %.3f ms vs Uncached %.3f ms",
                abBenchmark_.snapshotA.gpuSubPass0Ms, abBenchmark_.snapshotB.gpuSubPass0Ms);
            ImGui::Text("Pass 2 (Ras) Cached %.3f ms vs Uncached %.3f ms",
                abBenchmark_.snapshotA.gpuSubPass1Ms, abBenchmark_.snapshotB.gpuSubPass1Ms);
        }
    }

    ImGui::End();
}

bool VirtualShadowMapSample::SetPhysicalPoolResolution(GfxContext& gfx, uint32_t resolution) {
    if (resolution != 512u && resolution != 1024u && resolution != 2048u && resolution != 4096u) {
        return false;
    }
    if (resolution == poolResolution_ && physicalPool_) {
        return true;
    }
    gfx.WaitForGpuIdle();
    poolResolution_ = resolution;
    for (int i = 0; i < 4; ++i) {
        if (kPoolResChoices[i] == resolution) {
            poolResIndex_ = i;
        }
    }
    forceFullInvalidate_ = true;
    hasPrevOrigins_ = false;
    statsReadbackValid_.fill(false);
    gpuProfiler_.ResetHistory();
    return CreatePhysicalPool(gfx, resolution);
}

void VirtualShadowMapSample::SetClipmapLevelCount(uint32_t count) {
    const uint32_t clamped = std::clamp(count, 1u, kVsmMaxClipmapLevels);
    if (clamped != levelCount_) {
        levelCount_ = clamped;
        forceFullInvalidate_ = true;
    }
}

void VirtualShadowMapSample::SetEnablePageCache(bool enable) {
    if (enable != enablePageCache_) {
        enablePageCache_ = enable;
        forceFullInvalidate_ = true;
    }
}

void VirtualShadowMapSample::SetDynamicCasterCount(uint32_t count) {
    const uint32_t clamped = std::min(count, kVsmMaxDynamicCasters);
    if (clamped != activeDynamicCount_) {
        activeDynamicCount_ = clamped;
        forceFullInvalidate_ = true;
        for (int i = 0; i < 4; ++i) {
            if (kDynamicCountChoices[i] == clamped) {
                dynamicCountIndex_ = i;
            }
        }
    }
}

bool VirtualShadowMapSample::CreateDescriptorHeaps(GfxContext& gfx) {
    D3D12_DESCRIPTOR_HEAP_DESC srvDesc{};
    srvDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    srvDesc.NumDescriptors = kSrvUavHeapCount;
    srvDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    if (FAILED(gfx.Device()->CreateDescriptorHeap(&srvDesc, IID_PPV_ARGS(&srvUavHeap_)))) {
        return false;
    }
    srvUavDescSize_ = gfx.Device()->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);

    D3D12_DESCRIPTOR_HEAP_DESC dsvDesc{};
    dsvDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
    dsvDesc.NumDescriptors = 2;
    dsvDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
    if (FAILED(gfx.Device()->CreateDescriptorHeap(&dsvDesc, IID_PPV_ARGS(&dsvHeap_)))) {
        return false;
    }
    dsvDescSize_ = gfx.Device()->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_DSV);
    return true;
}

bool VirtualShadowMapSample::BuildPipelines(GfxContext& gfx) {
    ShaderCompiler compiler;
    if (!compiler.Initialize()) {
        shaderError_ = "Failed to initialize ShaderCompiler.";
        return false;
    }

    auto compile = [&](const char* path, const char* entry, const char* profile) -> ShaderCompileResult {
        ShaderCompileDesc d{};
        d.sourcePath = path;
        d.entryPoint = entry;
        d.targetProfile = profile;
        ShaderCompileResult r = compiler.CompileFromFile(d);
        if (!r.success) {
            shaderError_ = r.errorMessage;
        }
        return r;
    };

    const auto prepassVs = compile("virtual_shadow_map/vsm_prepass.hlsl", "VSMain", "vs_6_0");
    if (!prepassVs.success) return false;
    const auto csBegin = compile("virtual_shadow_map/vsm_page_manage.hlsl", "CSBeginFrameCache", "cs_6_0");
    if (!csBegin.success) return false;
    const auto csInvDyn = compile("virtual_shadow_map/vsm_page_manage.hlsl", "CSInvalidateDynamicPages", "cs_6_0");
    if (!csInvDyn.success) return false;
    const auto csMark = compile("virtual_shadow_map/vsm_page_manage.hlsl", "CSMarkPages", "cs_6_0");
    if (!csMark.success) return false;
    const auto csHits = compile("virtual_shadow_map/vsm_page_manage.hlsl", "CSProcessCacheHits", "cs_6_0");
    if (!csHits.success) return false;
    const auto csGather = compile("virtual_shadow_map/vsm_page_manage.hlsl", "CSGatherAvailableSlots", "cs_6_0");
    if (!csGather.success) return false;
    const auto csAlloc = compile("virtual_shadow_map/vsm_page_manage.hlsl", "CSAllocateNewPages", "cs_6_0");
    if (!csAlloc.success) return false;
    const auto csBuild = compile("virtual_shadow_map/vsm_page_manage.hlsl", "CSBuildShadowDraws", "cs_6_0");
    if (!csBuild.success) return false;
    const auto clearTileVs = compile("virtual_shadow_map/vsm_shadow_raster.hlsl", "VSClearTile", "vs_6_0");
    if (!clearTileVs.success) return false;
    const auto shadowVs = compile("virtual_shadow_map/vsm_shadow_raster.hlsl", "VSShadow", "vs_6_0");
    if (!shadowVs.success) return false;
    const auto mainVs = compile("virtual_shadow_map/vsm_main.hlsl", "VSMain", "vs_6_0");
    if (!mainVs.success) return false;
    const auto mainPs = compile("virtual_shadow_map/vsm_main.hlsl", "PSMain", "ps_6_0");
    if (!mainPs.success) return false;
    const auto overlayVs = compile("virtual_shadow_map/vsm_overlay.hlsl", "VSMain", "vs_6_0");
    if (!overlayVs.success) return false;
    const auto overlayPs = compile("virtual_shadow_map/vsm_overlay.hlsl", "PSPoolPreview", "ps_6_0");
    if (!overlayPs.success) return false;

    ID3D12Device* dev = gfx.Device();

    // 1. Prepass RootSig & PSO (b0=CBV, b1=objectIndex const, t0=objects SRV)
    {
        D3D12_ROOT_PARAMETER params[3]{};
        params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
        params[0].Descriptor.ShaderRegister = 0;
        params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_VERTEX;

        params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        params[1].Constants.ShaderRegister = 1;
        params[1].Constants.Num32BitValues = 1;
        params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_VERTEX;

        params[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
        params[2].Descriptor.ShaderRegister = 0;
        params[2].ShaderVisibility = D3D12_SHADER_VISIBILITY_VERTEX;

        D3D12_ROOT_SIGNATURE_DESC rsDesc{};
        rsDesc.NumParameters = _countof(params);
        rsDesc.pParameters = params;
        rsDesc.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
        if (!SerializeAndCreateRootSig(dev, rsDesc, prepassRootSig_, shaderError_, "prepass")) return false;

        D3D12_GRAPHICS_PIPELINE_STATE_DESC pso{};
        pso.pRootSignature = prepassRootSig_.Get();
        pso.VS = { prepassVs.bytecode->GetBufferPointer(), prepassVs.bytecode->GetBufferSize() };
        pso.InputLayout = { kVsmInputLayout, _countof(kVsmInputLayout) };
        pso.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        pso.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        pso.RasterizerState.CullMode = D3D12_CULL_MODE_BACK;
        pso.RasterizerState.FrontCounterClockwise = TRUE;
        pso.RasterizerState.DepthClipEnable = TRUE;
        pso.DepthStencilState.DepthEnable = TRUE;
        pso.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
        pso.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS;
        pso.BlendState.RenderTarget[0].RenderTargetWriteMask = 0;
        pso.NumRenderTargets = 0;
        pso.DSVFormat = DXGI_FORMAT_D32_FLOAT;
        pso.SampleMask = UINT_MAX;
        pso.SampleDesc = { 1, 0 };
        if (FAILED(dev->CreateGraphicsPipelineState(&pso, IID_PPV_ARGS(&prepassPso_)))) {
            shaderError_ = "CreateGraphicsPipelineState failed (prepass).";
            return false;
        }
    }

    // 2. Page Manage Compute RootSig & PSOs (b0=CBV, t0=objects SRV, t1=mainDepth table, u0..u6=UAV table)
    {
        D3D12_DESCRIPTOR_RANGE srvRange{};
        srvRange.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        srvRange.NumDescriptors = 1;
        srvRange.BaseShaderRegister = 1;

        D3D12_DESCRIPTOR_RANGE uavRange{};
        uavRange.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
        uavRange.NumDescriptors = kUavSlotCount;
        uavRange.BaseShaderRegister = 0;

        D3D12_ROOT_PARAMETER params[4]{};
        params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
        params[0].Descriptor.ShaderRegister = 0;
        params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

        params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
        params[1].Descriptor.ShaderRegister = 0;
        params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

        params[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[2].DescriptorTable = { 1, &srvRange };
        params[2].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

        params[3].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[3].DescriptorTable = { 1, &uavRange };
        params[3].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

        D3D12_ROOT_SIGNATURE_DESC rsDesc{};
        rsDesc.NumParameters = _countof(params);
        rsDesc.pParameters = params;
        if (!SerializeAndCreateRootSig(dev, rsDesc, pageManageRootSig_, shaderError_, "page_manage")) return false;

        auto makeCs = [&](const ShaderCompileResult& res, ComPtr<ID3D12PipelineState>& outPso, const char* name) {
            D3D12_COMPUTE_PIPELINE_STATE_DESC d{};
            d.pRootSignature = pageManageRootSig_.Get();
            d.CS = { res.bytecode->GetBufferPointer(), res.bytecode->GetBufferSize() };
            if (FAILED(dev->CreateComputePipelineState(&d, IID_PPV_ARGS(&outPso)))) {
                shaderError_ = std::string("CreateComputePipelineState failed: ") + name;
                return false;
            }
            return true;
        };
        if (!makeCs(csBegin, beginFrameCachePso_, "CSBeginFrameCache")) return false;
        if (!makeCs(csInvDyn, invalidateDynamicPso_, "CSInvalidateDynamicPages")) return false;
        if (!makeCs(csMark, markPagesPso_, "CSMarkPages")) return false;
        if (!makeCs(csHits, processCacheHitsPso_, "CSProcessCacheHits")) return false;
        if (!makeCs(csGather, gatherAvailableSlotsPso_, "CSGatherAvailableSlots")) return false;
        if (!makeCs(csAlloc, allocateNewPagesPso_, "CSAllocateNewPages")) return false;
        if (!makeCs(csBuild, buildShadowDrawsPso_, "CSBuildShadowDraws")) return false;
    }

    // 3. Shadow Raster & Tile Clear RootSig, PSOs, and Command Signatures
    {
        D3D12_ROOT_PARAMETER params[5]{};
        // Param 0: 1 DWORD root constant gJobIndex (b1) — driven by ExecuteIndirect
        params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        params[0].Constants.ShaderRegister = 1;
        params[0].Constants.Num32BitValues = 1;
        params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_VERTEX;

        // Param 1: gScene CBV (b0)
        params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
        params[1].Descriptor.ShaderRegister = 0;
        params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_VERTEX;

        // Param 2: gAllocatedPages SRV (t0)
        params[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
        params[2].Descriptor.ShaderRegister = 0;
        params[2].ShaderVisibility = D3D12_SHADER_VISIBILITY_VERTEX;

        // Param 3: gObjects SRV (t1)
        params[3].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
        params[3].Descriptor.ShaderRegister = 1;
        params[3].ShaderVisibility = D3D12_SHADER_VISIBILITY_VERTEX;

        // Param 4: gDrawJobs SRV (t2)
        params[4].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
        params[4].Descriptor.ShaderRegister = 2;
        params[4].ShaderVisibility = D3D12_SHADER_VISIBILITY_VERTEX;

        D3D12_ROOT_SIGNATURE_DESC rsDesc{};
        rsDesc.NumParameters = _countof(params);
        rsDesc.pParameters = params;
        rsDesc.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
        if (!SerializeAndCreateRootSig(dev, rsDesc, shadowRasterRootSig_, shaderError_, "shadow_raster")) return false;

        // Tile clear PSO (no vertex input, DepthFunc = ALWAYS, DepthClipEnable = FALSE)
        {
            D3D12_GRAPHICS_PIPELINE_STATE_DESC pso{};
            pso.pRootSignature = shadowRasterRootSig_.Get();
            pso.VS = { clearTileVs.bytecode->GetBufferPointer(), clearTileVs.bytecode->GetBufferSize() };
            pso.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
            pso.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
            pso.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
            pso.RasterizerState.DepthClipEnable = FALSE;
            pso.DepthStencilState.DepthEnable = TRUE;
            pso.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
            pso.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_ALWAYS;
            pso.NumRenderTargets = 0;
            pso.DSVFormat = DXGI_FORMAT_D32_FLOAT;
            pso.SampleMask = UINT_MAX;
            pso.SampleDesc = { 1, 0 };
            if (FAILED(dev->CreateGraphicsPipelineState(&pso, IID_PPV_ARGS(&clearTilePso_)))) {
                shaderError_ = "CreateGraphicsPipelineState failed (clear_tile).";
                return false;
            }
        }

        // Shadow raster PSO (pancaking: DepthClipEnable = FALSE + SV_ClipDistance[4])
        {
            D3D12_GRAPHICS_PIPELINE_STATE_DESC pso{};
            pso.pRootSignature = shadowRasterRootSig_.Get();
            pso.VS = { shadowVs.bytecode->GetBufferPointer(), shadowVs.bytecode->GetBufferSize() };
            pso.InputLayout = { kVsmInputLayout, _countof(kVsmInputLayout) };
            pso.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
            pso.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
            pso.RasterizerState.CullMode = D3D12_CULL_MODE_BACK;
            pso.RasterizerState.FrontCounterClockwise = TRUE;
            pso.RasterizerState.DepthClipEnable = FALSE;
            pso.DepthStencilState.DepthEnable = TRUE;
            pso.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
            pso.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS;
            pso.NumRenderTargets = 0;
            pso.DSVFormat = DXGI_FORMAT_D32_FLOAT;
            pso.SampleMask = UINT_MAX;
            pso.SampleDesc = { 1, 0 };
            if (FAILED(dev->CreateGraphicsPipelineState(&pso, IID_PPV_ARGS(&shadowRasterPso_)))) {
                shaderError_ = "CreateGraphicsPipelineState failed (shadow_raster).";
                return false;
            }
        }

        // Clear indirect command signature (D3D12_DRAW_ARGUMENTS)
        {
            D3D12_INDIRECT_ARGUMENT_DESC arg{};
            arg.Type = D3D12_INDIRECT_ARGUMENT_TYPE_DRAW;
            D3D12_COMMAND_SIGNATURE_DESC sigDesc{};
            sigDesc.ByteStride = sizeof(D3D12_DRAW_ARGUMENTS);
            sigDesc.NumArgumentDescs = 1;
            sigDesc.pArgumentDescs = &arg;
            if (FAILED(dev->CreateCommandSignature(&sigDesc, nullptr, IID_PPV_ARGS(&clearCmdSig_)))) {
                shaderError_ = "CreateCommandSignature failed (clearCmdSig).";
                return false;
            }
        }

        // Shadow indirect command signature (1 DWORD constant jobIndex + DRAW_INDEXED)
        {
            D3D12_INDIRECT_ARGUMENT_DESC args[2]{};
            args[0].Type = D3D12_INDIRECT_ARGUMENT_TYPE_CONSTANT;
            args[0].Constant.RootParameterIndex = 0;
            args[0].Constant.DestOffsetIn32BitValues = 0;
            args[0].Constant.Num32BitValuesToSet = 1;
            args[1].Type = D3D12_INDIRECT_ARGUMENT_TYPE_DRAW_INDEXED;

            D3D12_COMMAND_SIGNATURE_DESC sigDesc{};
            sigDesc.ByteStride = sizeof(VsmShadowIndirectCommandGpu);
            sigDesc.NumArgumentDescs = 2;
            sigDesc.pArgumentDescs = args;
            if (FAILED(dev->CreateCommandSignature(&sigDesc, shadowRasterRootSig_.Get(), IID_PPV_ARGS(&shadowCmdSig_)))) {
                shaderError_ = "CreateCommandSignature failed (shadowCmdSig).";
                return false;
            }
        }
    }

    // 4. Main Shading RootSig & PSO
    {
        D3D12_DESCRIPTOR_RANGE poolRange{};
        poolRange.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        poolRange.NumDescriptors = 1;
        poolRange.BaseShaderRegister = 1;

        D3D12_ROOT_PARAMETER params[5]{};
        params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
        params[0].Descriptor.ShaderRegister = 0;
        params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

        params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        params[1].Constants.ShaderRegister = 1;
        params[1].Constants.Num32BitValues = 1;
        params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_VERTEX;

        params[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
        params[2].Descriptor.ShaderRegister = 0;
        params[2].ShaderVisibility = D3D12_SHADER_VISIBILITY_VERTEX;

        params[3].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[3].DescriptorTable = { 1, &poolRange };
        params[3].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

        params[4].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
        params[4].Descriptor.ShaderRegister = 2;
        params[4].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

        D3D12_STATIC_SAMPLER_DESC samplers[2] = {
            MakeStaticShadowCmpSampler(0),
            MakeStaticPointClampSampler(1),
        };

        D3D12_ROOT_SIGNATURE_DESC rsDesc{};
        rsDesc.NumParameters = _countof(params);
        rsDesc.pParameters = params;
        rsDesc.NumStaticSamplers = _countof(samplers);
        rsDesc.pStaticSamplers = samplers;
        rsDesc.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
        if (!SerializeAndCreateRootSig(dev, rsDesc, mainRootSig_, shaderError_, "main")) return false;

        D3D12_GRAPHICS_PIPELINE_STATE_DESC pso{};
        pso.pRootSignature = mainRootSig_.Get();
        pso.VS = { mainVs.bytecode->GetBufferPointer(), mainVs.bytecode->GetBufferSize() };
        pso.PS = { mainPs.bytecode->GetBufferPointer(), mainPs.bytecode->GetBufferSize() };
        pso.InputLayout = { kVsmInputLayout, _countof(kVsmInputLayout) };
        pso.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        pso.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        pso.RasterizerState.CullMode = D3D12_CULL_MODE_BACK;
        pso.RasterizerState.FrontCounterClockwise = TRUE;
        pso.RasterizerState.DepthClipEnable = TRUE;
        pso.DepthStencilState.DepthEnable = TRUE;
        pso.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
        pso.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS_EQUAL;
        pso.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        pso.NumRenderTargets = 1;
        pso.RTVFormats[0] = gfx.BackBufferFormat();
        pso.DSVFormat = DXGI_FORMAT_D32_FLOAT;
        pso.SampleMask = UINT_MAX;
        pso.SampleDesc = { 1, 0 };
        if (FAILED(dev->CreateGraphicsPipelineState(&pso, IID_PPV_ARGS(&mainPso_)))) {
            shaderError_ = "CreateGraphicsPipelineState failed (main).";
            return false;
        }
    }

    // 5. Overlay (Physical Pool Preview) RootSig & PSO
    {
        D3D12_DESCRIPTOR_RANGE poolRange{};
        poolRange.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        poolRange.NumDescriptors = 1;
        poolRange.BaseShaderRegister = 0;

        D3D12_ROOT_PARAMETER params[4]{};
        params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
        params[0].Descriptor.ShaderRegister = 0;
        params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

        params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[1].DescriptorTable = { 1, &poolRange };
        params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

        params[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
        params[2].Descriptor.ShaderRegister = 1;
        params[2].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

        params[3].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
        params[3].Descriptor.ShaderRegister = 2;
        params[3].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

        D3D12_STATIC_SAMPLER_DESC sampler = MakeStaticPointClampSampler(0);
        D3D12_ROOT_SIGNATURE_DESC rsDesc{};
        rsDesc.NumParameters = _countof(params);
        rsDesc.pParameters = params;
        rsDesc.NumStaticSamplers = 1;
        rsDesc.pStaticSamplers = &sampler;
        if (!SerializeAndCreateRootSig(dev, rsDesc, overlayRootSig_, shaderError_, "overlay")) return false;

        D3D12_GRAPHICS_PIPELINE_STATE_DESC pso{};
        pso.pRootSignature = overlayRootSig_.Get();
        pso.VS = { overlayVs.bytecode->GetBufferPointer(), overlayVs.bytecode->GetBufferSize() };
        pso.PS = { overlayPs.bytecode->GetBufferPointer(), overlayPs.bytecode->GetBufferSize() };
        pso.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        pso.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        pso.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        pso.RasterizerState.DepthClipEnable = TRUE;
        pso.DepthStencilState.DepthEnable = FALSE;
        pso.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        pso.NumRenderTargets = 1;
        pso.RTVFormats[0] = gfx.BackBufferFormat();
        pso.SampleMask = UINT_MAX;
        pso.SampleDesc = { 1, 0 };
        if (FAILED(dev->CreateGraphicsPipelineState(&pso, IID_PPV_ARGS(&overlayPso_)))) {
            shaderError_ = "CreateGraphicsPipelineState failed (overlay).";
            return false;
        }
    }

    shaderError_.clear();
    return true;
}

bool VirtualShadowMapSample::CreatePersistentBuffers(GfxContext& gfx) {
    ID3D12Device* dev = gfx.Device();

    for (uint32_t i = 0; i < kMaxFrames; ++i) {
        if (!CreateUploadBuffer(dev, kSceneCbAlignedSize, sceneConstantBuffers_[i])) return false;
        if (!CreateUploadBuffer(dev, kMaxObjects * sizeof(VsmObjectGpu), objectBuffers_[i])) return false;
        if (!CreateReadbackBuffer(dev, kStatsByteSize, statsReadbackBuffers_[i])) return false;
        statsReadbackValid_[i] = false;
    }

    if (!CreateUavBuffer(dev, kVsmPageTableEntries * sizeof(uint32_t), pageTableBuffer_, pageTableState_)) return false;
    if (!CreateUavBuffer(dev, kVsmMaxPhysicalPages * sizeof(VsmPhysicalPageMetaGpu), physicalMetaBuffer_, physicalMetaState_)) return false;
    if (!CreateUavBuffer(dev, kVsmMaxPhysicalPages * sizeof(VsmAllocatedPageGpu), allocatedPagesBuffer_, allocatedPagesState_)) return false;
    if (!CreateUavBuffer(dev, kVsmMaxPhysicalPages * sizeof(uint32_t), freeSlotsBuffer_, freeSlotsState_)) return false;
    if (!CreateUavBuffer(dev, kVsmMaxPhysicalPages * sizeof(uint32_t), evictSlotsBuffer_, evictSlotsState_)) return false;
    if (!CreateUavBuffer(dev, kVsmMaxShadowDrawJobs * sizeof(VsmDrawJobGpu), drawJobsBuffer_, drawJobsState_)) return false;
    if (!CreateUavBuffer(dev, kVsmMaxShadowDrawJobs * sizeof(VsmShadowIndirectCommandGpu), shadowIndirectArgsBuffer_, shadowIndirectArgsState_)) return false;
    if (!CreateUavBuffer(dev, sizeof(uint32_t), shadowDrawCountBuffer_, shadowDrawCountState_)) return false;
    if (!CreateUavBuffer(dev, sizeof(D3D12_DRAW_ARGUMENTS), clearIndirectArgsBuffer_, clearIndirectArgsState_)) return false;
    if (!CreateUavBuffer(dev, kStatsByteSize, statsBuffer_, statsState_)) return false;

    auto cpuHandle = [&](uint32_t slot) {
        D3D12_CPU_DESCRIPTOR_HANDLE h = srvUavHeap_->GetCPUDescriptorHandleForHeapStart();
        h.ptr += static_cast<SIZE_T>(slot) * srvUavDescSize_;
        return h;
    };

    auto makeStructuredUav = [&](uint32_t slot, ID3D12Resource* res, UINT count, UINT stride) {
        D3D12_UNORDERED_ACCESS_VIEW_DESC d{};
        d.Format = DXGI_FORMAT_UNKNOWN;
        d.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
        d.Buffer.NumElements = count;
        d.Buffer.StructureByteStride = stride;
        dev->CreateUnorderedAccessView(res, nullptr, &d, cpuHandle(slot));
    };

    // UAVs at slots 2..11 (register u0..u9)
    makeStructuredUav(2,  pageTableBuffer_.Get(),          kVsmPageTableEntries,   sizeof(uint32_t));
    makeStructuredUav(3,  physicalMetaBuffer_.Get(),       kVsmMaxPhysicalPages,   sizeof(VsmPhysicalPageMetaGpu));
    makeStructuredUav(4,  allocatedPagesBuffer_.Get(),     kVsmMaxPhysicalPages,   sizeof(VsmAllocatedPageGpu));
    makeStructuredUav(5,  freeSlotsBuffer_.Get(),          kVsmMaxPhysicalPages,   sizeof(uint32_t));
    makeStructuredUav(6,  evictSlotsBuffer_.Get(),         kVsmMaxPhysicalPages,   sizeof(uint32_t));
    makeStructuredUav(7,  drawJobsBuffer_.Get(),           kVsmMaxShadowDrawJobs,  sizeof(VsmDrawJobGpu));
    makeStructuredUav(8,  shadowIndirectArgsBuffer_.Get(), kVsmMaxShadowDrawJobs,  sizeof(VsmShadowIndirectCommandGpu));
    makeStructuredUav(9,  shadowDrawCountBuffer_.Get(),    1u,                     sizeof(uint32_t));
    makeStructuredUav(10, clearIndirectArgsBuffer_.Get(),  1u,                     sizeof(D3D12_DRAW_ARGUMENTS));
    makeStructuredUav(11, statsBuffer_.Get(),              kStatsUintCount,        sizeof(uint32_t));

    return true;
}

bool VirtualShadowMapSample::CreateMainDepthBuffer(GfxContext& gfx, uint32_t width, uint32_t height) {
    mainDepthBuffer_.Reset();
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;

    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = std::max(1u, width);
    desc.Height = std::max(1u, height);
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.Format = DXGI_FORMAT_R32_TYPELESS;
    desc.SampleDesc.Count = 1;
    desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;

    D3D12_CLEAR_VALUE clearVal{};
    clearVal.Format = DXGI_FORMAT_D32_FLOAT;
    clearVal.DepthStencil.Depth = 1.0f;

    mainDepthState_ = D3D12_RESOURCE_STATE_DEPTH_WRITE;
    if (FAILED(gfx.Device()->CreateCommittedResource(
            &heap, D3D12_HEAP_FLAG_NONE, &desc, mainDepthState_, &clearVal, IID_PPV_ARGS(&mainDepthBuffer_)))) {
        return false;
    }

    D3D12_DEPTH_STENCIL_VIEW_DESC dsvDesc{};
    dsvDesc.Format = DXGI_FORMAT_D32_FLOAT;
    dsvDesc.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
    gfx.Device()->CreateDepthStencilView(
        mainDepthBuffer_.Get(), &dsvDesc, dsvHeap_->GetCPUDescriptorHandleForHeapStart());

    D3D12_SHADER_RESOURCE_VIEW_DESC srvDesc{};
    srvDesc.Format = DXGI_FORMAT_R32_FLOAT;
    srvDesc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    srvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    srvDesc.Texture2D.MipLevels = 1;
    D3D12_CPU_DESCRIPTOR_HANDLE srvCpu = srvUavHeap_->GetCPUDescriptorHandleForHeapStart();
    srvCpu.ptr += kSrvSlotMainDepth * srvUavDescSize_;
    gfx.Device()->CreateShaderResourceView(mainDepthBuffer_.Get(), &srvDesc, srvCpu);
    return true;
}

bool VirtualShadowMapSample::CreatePhysicalPool(GfxContext& gfx, uint32_t resolution) {
    physicalPool_.Reset();
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;

    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = resolution;
    desc.Height = resolution;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.Format = DXGI_FORMAT_R32_TYPELESS;
    desc.SampleDesc.Count = 1;
    desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;

    D3D12_CLEAR_VALUE clearVal{};
    clearVal.Format = DXGI_FORMAT_D32_FLOAT;
    clearVal.DepthStencil.Depth = 1.0f;

    if (FAILED(gfx.Device()->CreateCommittedResource(
            &heap, D3D12_HEAP_FLAG_NONE, &desc,
            D3D12_RESOURCE_STATE_DEPTH_WRITE, &clearVal, IID_PPV_ARGS(&physicalPool_)))) {
        return false;
    }

    D3D12_DEPTH_STENCIL_VIEW_DESC dsvDesc{};
    dsvDesc.Format = DXGI_FORMAT_D32_FLOAT;
    dsvDesc.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
    D3D12_CPU_DESCRIPTOR_HANDLE dsvCpu = dsvHeap_->GetCPUDescriptorHandleForHeapStart();
    dsvCpu.ptr += dsvDescSize_;
    gfx.Device()->CreateDepthStencilView(physicalPool_.Get(), &dsvDesc, dsvCpu);

    D3D12_SHADER_RESOURCE_VIEW_DESC srvDesc{};
    srvDesc.Format = DXGI_FORMAT_R32_FLOAT;
    srvDesc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    srvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    srvDesc.Texture2D.MipLevels = 1;
    D3D12_CPU_DESCRIPTOR_HANDLE srvCpu = srvUavHeap_->GetCPUDescriptorHandleForHeapStart();
    srvCpu.ptr += kSrvSlotPhysicalPool * srvUavDescSize_;
    gfx.Device()->CreateShaderResourceView(physicalPool_.Get(), &srvDesc, srvCpu);

    // Clear entire pool once so unallocated tiles start at deterministic depth = 1.0.
    const bool ok = gfx.ExecuteImmediate([&](ID3D12GraphicsCommandList* cmd) {
        cmd->ClearDepthStencilView(dsvCpu, D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0, 0, nullptr);
        TransitionBarrier(cmd, physicalPool_.Get(),
            D3D12_RESOURCE_STATE_DEPTH_WRITE, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        return true;
    });
    physicalPoolState_ = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    return ok;
}

bool VirtualShadowMapSample::UploadSceneMesh(GfxContext& gfx) {
    const UINT64 vbBytes = static_cast<UINT64>(scene_.vertices.size()) * sizeof(VsmVertex);
    const UINT64 ibBytes = static_cast<UINT64>(scene_.indices.size()) * sizeof(uint32_t);
    if (!CreateDefaultBufferWithUpload(gfx, scene_.vertices.data(), vbBytes,
            D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER, sceneMesh_.vb)) {
        return false;
    }
    if (!CreateDefaultBufferWithUpload(gfx, scene_.indices.data(), ibBytes,
            D3D12_RESOURCE_STATE_INDEX_BUFFER, sceneMesh_.ib)) {
        return false;
    }
    sceneMesh_.vertexCount = static_cast<uint32_t>(scene_.vertices.size());
    sceneMesh_.indexCount = static_cast<uint32_t>(scene_.indices.size());
    sceneMesh_.vbv.BufferLocation = sceneMesh_.vb->GetGPUVirtualAddress();
    sceneMesh_.vbv.SizeInBytes = static_cast<UINT>(vbBytes);
    sceneMesh_.vbv.StrideInBytes = sizeof(VsmVertex);
    sceneMesh_.ibv.BufferLocation = sceneMesh_.ib->GetGPUVirtualAddress();
    sceneMesh_.ibv.SizeInBytes = static_cast<UINT>(ibBytes);
    sceneMesh_.ibv.Format = DXGI_FORMAT_R32_UINT;
    return true;
}

bool VirtualShadowMapSample::RebuildSceneWithHero(GfxContext& gfx, const MeshData& heroMesh, const std::string& label) {
    gfx.WaitForGpuIdle();
    scene_ = BuildVsmValidationScene(heroMesh);
    if (!UploadSceneMesh(gfx)) {
        return false;
    }
    activeHeroLabel_ = label;
    heroTriangles_ = static_cast<uint32_t>(heroMesh.indices.size() / 3u);
    forceFullInvalidate_ = true;
    hasPrevOrigins_ = false;
    statsReadbackValid_.fill(false);
    return true;
}

bool VirtualShadowMapSample::LoadHeroIcosphere(GfxContext& gfx) {
    modelError_.clear();
    selectedExternalIndex_ = -1;
    const MeshData ico = MeshLoader::GenerateIcosphere(4);
    return RebuildSceneWithHero(gfx, ico, "Icosphere (subdiv 4)");
}

bool VirtualShadowMapSample::LoadHeroExternal(GfxContext& gfx, const std::filesystem::path& path) {
    MeshData mesh{};
    std::string err;
    if (!MeshLoader::LoadFromFile(path, mesh, true, &err)) {
        modelError_ = err.empty() ? "Failed to load model." : err;
        return false;
    }
    modelError_.clear();
    return RebuildSceneWithHero(gfx, mesh, path.filename().string());
}

void VirtualShadowMapSample::RefreshExternalModelList() {
    externalModelPaths_ = MeshLoader::ScanExternalModels();
}

XMFLOAT3 VirtualShadowMapSample::ComputeLightDirTowardLight() const {
    const float az = XMConvertToRadians(lightAzimuthDeg_);
    const float el = XMConvertToRadians(lightElevationDeg_);
    const float cosEl = std::cos(el);
    return {
        std::sin(az) * cosEl,
        std::sin(el),
        std::cos(az) * cosEl,
    };
}

SampleEntry MakeVirtualShadowMapSample() {
    SampleEntry entry{};
    entry.info.id = "virtual_shadow_map";
    entry.info.name = "Virtual Shadow Maps (Clipmap VSM)";
    entry.info.description = "GPU-driven Clipmap VSM with persistent toroidal page cache, LRU eviction, dynamic dirty redraw, and A/B benchmark (SM 6.0).";
    entry.info.tags = { "Phase2", "Shadow", "VSM", "GPU-Driven" };
    entry.factory = []() { return std::make_unique<VirtualShadowMapSample>(); };
    return entry;
}

} // namespace gfxbox
