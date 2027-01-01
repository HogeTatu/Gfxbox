#pragma once

#include "app/sample_registry.h"
#include "core/sample.h"
#include "samples/virtual_shadow_map/vsm_math.h"
#include "utils/camera.h"
#include "utils/gpu_profiler.h"

#include <d3d12.h>
#include <wrl/client.h>

#include <array>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace gfxbox {

class VirtualShadowMapSample final : public ISample {
public:
    bool OnInit(GfxContext& gfx) override;
    void OnShutdown(GfxContext& gfx) override;
    void OnResize(GfxContext& gfx, uint32_t width, uint32_t height) override;
    void OnUpdate(const FrameContext& frame) override;
    void OnRender(GfxContext& gfx, const FrameContext& frame) override;
    void OnGui(GfxContext& gfx) override;

    // Test / inspection helpers
    bool SetPhysicalPoolResolution(GfxContext& gfx, uint32_t resolution);
    void SetFilterMode(VsmFilterMode mode) { filterMode_ = mode; }
    void SetVizMode(VsmVizMode mode) { vizMode_ = mode; }
    void SetClipmapLevelCount(uint32_t count);
    void SetEnablePageCache(bool enable);
    void InvalidateCache() { forceFullInvalidate_ = true; }
    void SetDynamicCasterCount(uint32_t count);
    void SetPauseAnimation(bool pause) { pauseAnimation_ = pause; }

    uint32_t PhysicalPoolResolution() const { return poolResolution_; }
    VsmFilterMode FilterMode() const { return filterMode_; }
    VsmVizMode VizMode() const { return vizMode_; }
    bool EnablePageCache() const { return enablePageCache_; }
    uint32_t DynamicCasterCount() const { return activeDynamicCount_; }
    const GpuPassProfiler& Profiler() const { return gpuProfiler_; }

    uint32_t LastRequestedPages() const { return lastRequestedPages_; }
    uint32_t LastAllocatedPages() const { return lastAllocatedPages_; }
    uint32_t LastOverflowPages() const { return lastOverflowPages_; }
    uint32_t LastShadowDrawCount() const { return lastShadowDrawCount_; }
    uint32_t LastCacheHitPages() const { return lastCacheHitPages_; }
    uint32_t LastDirtyRedrawnPages() const { return lastDirtyRedrawnPages_; }
    uint32_t LastNewlyAllocatedPages() const { return lastNewlyAllocatedPages_; }
    uint32_t LastEvictedPages() const { return lastEvictedPages_; }
    uint32_t LastPoolUsedPages() const { return lastPoolUsedPages_; }

private:
    static constexpr uint32_t kMaxFrames = 2;
    static constexpr uint32_t kMaxObjects = 256;

    struct GpuMeshBuffer {
        Microsoft::WRL::ComPtr<ID3D12Resource> vb;
        Microsoft::WRL::ComPtr<ID3D12Resource> ib;
        uint32_t vertexCount = 0;
        uint32_t indexCount = 0;
        D3D12_VERTEX_BUFFER_VIEW vbv{};
        D3D12_INDEX_BUFFER_VIEW ibv{};
    };

    bool CreateDescriptorHeaps(GfxContext& gfx);
    bool BuildPipelines(GfxContext& gfx);
    bool CreatePersistentBuffers(GfxContext& gfx);
    bool CreateMainDepthBuffer(GfxContext& gfx, uint32_t width, uint32_t height);
    bool CreatePhysicalPool(GfxContext& gfx, uint32_t resolution);
    bool UploadSceneMesh(GfxContext& gfx);

    bool RebuildSceneWithHero(GfxContext& gfx, const MeshData& heroMesh, const std::string& label);
    bool LoadHeroIcosphere(GfxContext& gfx);
    bool LoadHeroExternal(GfxContext& gfx, const std::filesystem::path& path);
    void RefreshExternalModelList();

    DirectX::XMFLOAT3 ComputeLightDirTowardLight() const;
    GpuPathSnapshot BuildLiveSnapshot() const;
    void TransitionTrackedBuffer(
        ID3D12GraphicsCommandList* cmd,
        ID3D12Resource* res,
        D3D12_RESOURCE_STATES& currentState,
        D3D12_RESOURCE_STATES targetState
    );

    // Root signatures & PSOs
    Microsoft::WRL::ComPtr<ID3D12RootSignature> prepassRootSig_;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> prepassPso_;

    Microsoft::WRL::ComPtr<ID3D12RootSignature> pageManageRootSig_;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> beginFrameCachePso_;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> invalidateDynamicPso_;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> markPagesPso_;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> processCacheHitsPso_;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> gatherAvailableSlotsPso_;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> allocateNewPagesPso_;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> buildShadowDrawsPso_;

    Microsoft::WRL::ComPtr<ID3D12RootSignature> shadowRasterRootSig_;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> clearTilePso_;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> shadowRasterPso_;
    Microsoft::WRL::ComPtr<ID3D12CommandSignature> clearCmdSig_;
    Microsoft::WRL::ComPtr<ID3D12CommandSignature> shadowCmdSig_;

    Microsoft::WRL::ComPtr<ID3D12RootSignature> mainRootSig_;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> mainPso_;

    Microsoft::WRL::ComPtr<ID3D12RootSignature> overlayRootSig_;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> overlayPso_;

    // Descriptor heaps
    // srvUavHeap_ slots:
    //   0: mainDepthBuffer_ SRV (R32_FLOAT)
    //   1: physicalPool_ SRV (R32_FLOAT)
    //   2..11: UAVs u0..u9 (pageTable, physicalMeta, pagesToRender, freeSlots, evictSlots,
    //                       drawJobs, shadowIndirectArgs, shadowDrawCount, clearIndirectArgs, stats)
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> srvUavHeap_;
    UINT srvUavDescSize_ = 0;
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> dsvHeap_; // 0 = mainDepth, 1 = physicalPool
    UINT dsvDescSize_ = 0;

    // GPU textures
    Microsoft::WRL::ComPtr<ID3D12Resource> mainDepthBuffer_;
    D3D12_RESOURCE_STATES mainDepthState_ = D3D12_RESOURCE_STATE_DEPTH_WRITE;
    Microsoft::WRL::ComPtr<ID3D12Resource> physicalPool_;
    D3D12_RESOURCE_STATES physicalPoolState_ = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;

    // GPU scene & VSM buffers
    GpuMeshBuffer sceneMesh_;
    std::array<Microsoft::WRL::ComPtr<ID3D12Resource>, kMaxFrames> sceneConstantBuffers_{};
    std::array<Microsoft::WRL::ComPtr<ID3D12Resource>, kMaxFrames> objectBuffers_{};
    std::array<Microsoft::WRL::ComPtr<ID3D12Resource>, kMaxFrames> statsReadbackBuffers_{};
    std::array<bool, kMaxFrames> statsReadbackValid_{};

    Microsoft::WRL::ComPtr<ID3D12Resource> pageTableBuffer_;
    D3D12_RESOURCE_STATES pageTableState_ = D3D12_RESOURCE_STATE_COMMON;

    Microsoft::WRL::ComPtr<ID3D12Resource> physicalMetaBuffer_;
    D3D12_RESOURCE_STATES physicalMetaState_ = D3D12_RESOURCE_STATE_COMMON;

    Microsoft::WRL::ComPtr<ID3D12Resource> allocatedPagesBuffer_;
    D3D12_RESOURCE_STATES allocatedPagesState_ = D3D12_RESOURCE_STATE_COMMON;

    Microsoft::WRL::ComPtr<ID3D12Resource> freeSlotsBuffer_;
    D3D12_RESOURCE_STATES freeSlotsState_ = D3D12_RESOURCE_STATE_COMMON;

    Microsoft::WRL::ComPtr<ID3D12Resource> evictSlotsBuffer_;
    D3D12_RESOURCE_STATES evictSlotsState_ = D3D12_RESOURCE_STATE_COMMON;

    Microsoft::WRL::ComPtr<ID3D12Resource> drawJobsBuffer_;
    D3D12_RESOURCE_STATES drawJobsState_ = D3D12_RESOURCE_STATE_COMMON;

    Microsoft::WRL::ComPtr<ID3D12Resource> shadowIndirectArgsBuffer_;
    D3D12_RESOURCE_STATES shadowIndirectArgsState_ = D3D12_RESOURCE_STATE_COMMON;

    Microsoft::WRL::ComPtr<ID3D12Resource> shadowDrawCountBuffer_;
    D3D12_RESOURCE_STATES shadowDrawCountState_ = D3D12_RESOURCE_STATE_COMMON;

    Microsoft::WRL::ComPtr<ID3D12Resource> clearIndirectArgsBuffer_;
    D3D12_RESOURCE_STATES clearIndirectArgsState_ = D3D12_RESOURCE_STATE_COMMON;

    Microsoft::WRL::ComPtr<ID3D12Resource> statsBuffer_;
    D3D12_RESOURCE_STATES statsState_ = D3D12_RESOURCE_STATE_COMMON;

    // Scene data
    VsmSceneData scene_{};
    OrbitFlyCamera camera_;
    GpuPassProfiler gpuProfiler_;
    GpuAbBenchmark abBenchmark_{};
    GpuPathSnapshot liveSnapshot_{};
    float animationTime_ = 0.0f;
    bool pauseAnimation_ = false;

    // Readback stats
    uint32_t lastRequestedPages_ = 0;
    uint32_t lastAllocatedPages_ = 0;
    uint32_t lastOverflowPages_ = 0;
    uint32_t lastShadowDrawCount_ = 0;
    uint32_t lastDroppedDrawJobs_ = 0;
    uint32_t lastCacheHitPages_ = 0;
    uint32_t lastDirtyRedrawnPages_ = 0;
    uint32_t lastNewlyAllocatedPages_ = 0;
    uint32_t lastEvictedPages_ = 0;
    uint32_t lastPoolUsedPages_ = 0;

    // Cache tracking & invalidation state
    bool enablePageCache_ = true;
    bool forceFullInvalidate_ = true;
    bool hasPrevOrigins_ = false;
    uint32_t currentFrameNumber_ = 0;
    std::array<int32_t, kVsmMaxClipmapLevels> prevOriginX_{};
    std::array<int32_t, kVsmMaxClipmapLevels> prevOriginY_{};
    float prevLightAzimuthDeg_ = 42.0f;
    float prevLightElevationDeg_ = 48.0f;
    uint32_t prevLevelCount_ = 4;
    float prevLevel0WorldSize_ = 16.0f;
    uint32_t activeDynamicCount_ = 1;
    int dynamicCountIndex_ = 1; // 0=0, 1=1, 2=4, 3=8

    // VSM parameters
    uint32_t levelCount_ = 4;
    float level0WorldSize_ = 16.0f;
    float clipmapLodBias_ = 0.0f;
    uint32_t poolResolution_ = 2048;
    int poolResIndex_ = 2; // 0=512, 1=1024, 2=2048, 3=4096

    // Lighting, filter, bias, viz
    float lightAzimuthDeg_ = 42.0f;
    float lightElevationDeg_ = 48.0f;
    VsmFilterMode filterMode_ = VsmFilterMode::Pcf3x3;
    VsmVizMode vizMode_ = VsmVizMode::Shaded;
    float constantBias_ = 0.003f;
    float slopeScaledBias_ = 0.008f;
    float normalOffsetBias_ = 1.25f;

    // Hero model browser
    std::string activeHeroLabel_;
    uint32_t heroTriangles_ = 0;
    std::vector<std::filesystem::path> externalModelPaths_;
    int selectedExternalIndex_ = -1;
    char customPathBuf_[512]{};
    std::string modelError_;
    std::string shaderError_;
};

SampleEntry MakeVirtualShadowMapSample();

} // namespace gfxbox
