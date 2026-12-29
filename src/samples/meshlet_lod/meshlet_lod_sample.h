#pragma once

#include "app/sample_registry.h"
#include "core/sample.h"
#include "samples/meshlet_lod/cluster_lod_builder.h"
#include "utils/camera.h"
#include "utils/gpu_profiler.h"
#include "utils/grid_instances.h"
#include "utils/mesh_loader.h"

#include <d3d12.h>
#include <wrl/client.h>

#include <array>
#include <cstdint>
#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>

namespace gfxbox {

class MeshletLodSample final : public ISample {
public:
    enum class RenderPath : uint32_t {
        ClusterLod = 0,
        Traditional = 1,
    };

    bool OnInit(GfxContext& gfx) override;
    void OnShutdown(GfxContext& gfx) override;
    void OnResize(GfxContext& gfx, uint32_t width, uint32_t height) override;
    void OnUpdate(const FrameContext& frame) override;
    void OnRender(GfxContext& gfx, const FrameContext& frame) override;
    void OnGui(GfxContext& gfx) override;

    bool SetGridConfig(GfxContext& gfx, uint32_t gridSize, float spacing);
    void SetRenderPath(RenderPath path);
    RenderPath ActiveRenderPath() const { return renderPath_; }
    const GpuPassProfiler& Profiler() const { return gpuProfiler_; }
    uint32_t OriginalTriangles() const { return originalTriangles_; }
    uint32_t InstanceCount() const { return instanceCount_; }

private:
    static constexpr uint32_t kMaxFrames = 2;

    enum class VizMode : uint32_t {
        Shaded = 0,
        LodLevel = 1,
        MeshletId = 2,
        LodGroupId = 3,
        Wireframe = 4,
    };

    struct CachedModelEntry {
        ClusterLodData lodData;
        DirectX::XMFLOAT3 boundsCenter{ 0.0f, 0.0f, 0.0f };
        float boundsRadius = 1.0f;
        std::string label;
        std::filesystem::file_time_type fileTime{};
        bool hasFileTime = false;
    };

    bool CheckMeshShaderSupport(GfxContext& gfx);
    bool BuildPipelines(GfxContext& gfx);
    bool BuildTraditionalPipelines(GfxContext& gfx);
    bool BuildFrustumLinePipeline(GfxContext& gfx);
    bool CreateDepthResources(GfxContext& gfx, uint32_t width, uint32_t height);
    bool CreateFrameAndStatsResources(GfxContext& gfx);

    bool LoadProceduralIcosphere(GfxContext& gfx, uint32_t subdivisions, bool resetCamera);
    bool LoadExternalModel(GfxContext& gfx, const std::filesystem::path& path, bool resetCamera, bool bypassDiskCache);
    bool UploadClusterLodToGpu(GfxContext& gfx, const ClusterLodData& data);
    bool RebuildInstanceAndVisibilityBuffers(GfxContext& gfx, bool updateCameraClipPlanes);
    void RefreshExternalModelList();
    void SnapFrozenCamera();
    GpuPathSnapshot BuildLiveSnapshot() const;

    bool meshShaderSupported_ = false;
    std::string supportMessage_;

    RenderPath renderPath_ = RenderPath::ClusterLod;

    // Compute culling pipeline
    Microsoft::WRL::ComPtr<ID3D12RootSignature> cullRootSig_;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> cullPso_;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> finalizeIndirectPso_;

    // Mesh shader render pipeline (MS + PS + ExecuteIndirect)
    Microsoft::WRL::ComPtr<ID3D12RootSignature> meshRootSig_;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> meshSolidPso_;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> meshWireframePso_;
    Microsoft::WRL::ComPtr<ID3D12CommandSignature> commandSignature_;

    // Traditional VS + IB pipeline resources (renders full LOD0)
    Microsoft::WRL::ComPtr<ID3D12RootSignature> traditionalRootSig_;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> traditionalSolidPso_;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> traditionalWireframePso_;
    std::array<Microsoft::WRL::ComPtr<ID3D12Resource>, kMaxFrames> traditionalConstantBuffers_{};

    // Frozen frustum wireframe pipeline
    Microsoft::WRL::ComPtr<ID3D12RootSignature> lineRootSig_;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> linePso_;
    std::array<Microsoft::WRL::ComPtr<ID3D12Resource>, kMaxFrames> lineVertexBuffers_{};

    // Depth buffer
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> dsvHeap_;
    Microsoft::WRL::ComPtr<ID3D12Resource> depthBuffer_;

    // Shared cluster LOD GPU buffers (+ LOD0 index buffer for Traditional comparison)
    Microsoft::WRL::ComPtr<ID3D12Resource> vertexBuffer_;
    Microsoft::WRL::ComPtr<ID3D12Resource> indexBuffer_;
    Microsoft::WRL::ComPtr<ID3D12Resource> clusterBuffer_;
    Microsoft::WRL::ComPtr<ID3D12Resource> cullDataBuffer_;
    Microsoft::WRL::ComPtr<ID3D12Resource> meshletVertexBuffer_;
    Microsoft::WRL::ComPtr<ID3D12Resource> packedTriangleBuffer_;
    Microsoft::WRL::ComPtr<ID3D12Resource> instanceBuffer_;
    Microsoft::WRL::ComPtr<ID3D12Resource> visibleClustersBuffer_;
    D3D12_RESOURCE_STATES visibleClustersState_ = D3D12_RESOURCE_STATE_COMMON;

    // Indirect args, scene CBs, and GPU culling statistics
    std::array<Microsoft::WRL::ComPtr<ID3D12Resource>, kMaxFrames> sceneConstantBuffers_{};
    Microsoft::WRL::ComPtr<ID3D12Resource> indirectArgsBuffer_;
    Microsoft::WRL::ComPtr<ID3D12Resource> indirectResetUploadBuffer_;
    D3D12_RESOURCE_STATES indirectArgsState_ = D3D12_RESOURCE_STATE_COPY_DEST;

    Microsoft::WRL::ComPtr<ID3D12Resource> statsBuffer_;
    Microsoft::WRL::ComPtr<ID3D12Resource> statsZeroUploadBuffer_;
    std::array<Microsoft::WRL::ComPtr<ID3D12Resource>, kMaxFrames> statsReadbackBuffers_{};
    std::array<bool, kMaxFrames> statsRecorded_{};
    D3D12_RESOURCE_STATES statsBufferState_ = D3D12_RESOURCE_STATE_COPY_DEST;

    GpuPassProfiler gpuProfiler_;
    GpuAbBenchmark abBenchmark_;
    GpuPathSnapshot liveSnapshot_;
    OrbitFlyCamera camera_;

    // Visualization, LOD & culling controls
    VizMode vizMode_ = VizMode::LodLevel;
    int wireframeColorMode_ = 0; // 0=LOD Level, 1=Meshlet ID, 2=Solid Cyan
    float errorThresholdPx_ = 1.5f;
    bool forceLodEnabled_ = false;
    int forcedLodLevel_ = 0;
    bool enableFrustumCull_ = true;
    bool enableBackfaceCull_ = true;
    bool freezeLodCamera_ = false;
    bool showFrozenFrustum_ = true;
    DirectX::XMFLOAT3 frozenCameraPos_{ 0.0f, 0.0f, 2.7f };
    float frozenCotHalfFovY_ = 2.1445f;
    float frozenNearZ_ = 0.05f;
    FrustumData frozenFrustum_{};

    // Active model & DAG statistics
    int icosphereSubdiv_ = 6;
    int pendingSubdiv_ = 6;
    bool usingExternalModel_ = false;
    std::filesystem::path activeExternalPath_;
    std::string activeModelLabel_;
    DirectX::XMFLOAT3 activeBoundsCenter_{ 0.0f, 0.0f, 0.0f };
    float activeBoundsRadius_ = 1.0f;
    DirectX::XMFLOAT3 gridBoundsCenter_{ 0.0f, 0.0f, 0.0f };
    float gridBoundsRadius_ = 1.0f;

    int gridSize_ = static_cast<int>(kMinGridSize);
    float gridSpacing_ = 1.5f;
    uint32_t instanceCount_ = 1;
    uint32_t maxVisibleClusters_ = 1;

    uint32_t originalTriangles_ = 0;
    uint32_t originalIndexCount_ = 0;
    uint32_t totalVertices_ = 0;
    uint32_t totalClusters_ = 0;
    uint32_t maxLodLevel_ = 0;
    std::array<uint32_t, kMaxLodLevels> totalClustersPerLod_{};
    std::array<uint32_t, kMaxLodLevels> totalTrianglesPerLod_{};
    double dagBuildMs_ = 0.0;
    bool loadedFromDiskCache_ = false;
    uint32_t buildThreadsUsed_ = 1;

    // Live frame GPU culling & LOD breakdown stats
    uint32_t statsCutClusters_ = 0;
    uint32_t statsVisibleClusters_ = 0;
    uint32_t statsVisibleTriangles_ = 0;
    uint32_t statsFrustumCulled_ = 0;
    uint32_t statsBackfaceCulled_ = 0;
    uint32_t statsOverflowClusters_ = 0;
    uint32_t statsInstancesCulled_ = 0;
    std::array<uint32_t, kMaxLodLevels> statsLodClusters_{};
    std::array<uint32_t, kMaxLodLevels> statsLodTriangles_{};

    std::vector<std::filesystem::path> externalModelPaths_;
    int selectedExternalIndex_ = -1;
    char customPathBuf_[512]{};
    std::string modelError_;
    std::string shaderError_;

    std::unordered_map<std::string, CachedModelEntry> memoryCache_;
};

SampleEntry MakeMeshletLodSample();

} // namespace gfxbox
