#pragma once

#include "app/sample_registry.h"
#include "core/sample.h"
#include "samples/meshlet/meshlet_builder.h"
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

class MeshletSample final : public ISample {
public:
    enum class RenderPath : uint32_t {
        Meshlet = 0,
        Traditional = 1,
    };

    bool OnInit(GfxContext& gfx) override;
    void OnShutdown(GfxContext& gfx) override;
    void OnResize(GfxContext& gfx, uint32_t width, uint32_t height) override;
    void OnUpdate(const FrameContext& frame) override;
    void OnRender(GfxContext& gfx, const FrameContext& frame) override;
    void OnGui(GfxContext& gfx) override;

    bool SetIcosphereSubdivision(GfxContext& gfx, uint32_t subdivisions);
    bool SetGridConfig(GfxContext& gfx, uint32_t gridSize, float spacing);
    void SetRenderPath(RenderPath path);
    RenderPath ActiveRenderPath() const { return renderPath_; }
    const GpuPassProfiler& Profiler() const { return gpuProfiler_; }
    uint32_t InstanceCount() const { return instanceCount_; }
    uint32_t TotalTriangles() const { return totalTriangles_; }

private:
    static constexpr uint32_t kMaxFrames = 2;

    enum class VizMode : uint32_t {
        Shaded = 0,
        MeshletId = 1,
        PrimitiveId = 2,
        Wireframe = 3,
    };

    struct CachedMeshEntry {
        MeshletBuildResult built;
        DirectX::XMFLOAT3 boundsCenter{ 0.0f, 0.0f, 0.0f };
        float boundsRadius = 1.0f;
        std::string label;
        std::filesystem::file_time_type fileTime{};
        bool hasFileTime = false;
    };

    bool CheckMeshShaderSupport(GfxContext& gfx);
    bool BuildMeshletPipelines(GfxContext& gfx);
    bool BuildTraditionalPipelines(GfxContext& gfx);
    bool BuildFrustumLinePipeline(GfxContext& gfx);
    bool CreateDepthResources(GfxContext& gfx, uint32_t width, uint32_t height);
    bool CreateFrameAndStatsResources(GfxContext& gfx);

    bool LoadProceduralIcosphere(GfxContext& gfx, uint32_t subdivisions, bool resetCamera);
    bool LoadExternalModel(GfxContext& gfx, const std::filesystem::path& path, bool resetCamera);
    bool UploadMeshletsToGpu(GfxContext& gfx, const MeshletBuildResult& built);
    bool RebuildInstanceBuffer(GfxContext& gfx, bool updateCameraClipPlanes);
    void RefreshExternalModelList();
    void SnapCullingCamera();
    GpuPathSnapshot BuildLiveSnapshot() const;

    bool meshShaderSupported_ = false;
    D3D12_MESH_SHADER_TIER meshShaderTier_ = D3D12_MESH_SHADER_TIER_NOT_SUPPORTED;
    std::string supportMessage_;

    RenderPath renderPath_ = RenderPath::Meshlet;

    // Mesh shader pipeline resources
    Microsoft::WRL::ComPtr<ID3D12RootSignature> meshRootSig_;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> meshSolidPso_;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> meshWireframePso_;

    // Traditional VS + IB pipeline resources
    Microsoft::WRL::ComPtr<ID3D12RootSignature> traditionalRootSig_;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> traditionalSolidPso_;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> traditionalWireframePso_;
    std::array<Microsoft::WRL::ComPtr<ID3D12Resource>, kMaxFrames> traditionalConstantBuffers_{};

    // Frustum wireframe overlay pipeline
    Microsoft::WRL::ComPtr<ID3D12RootSignature> lineRootSig_;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> linePso_;
    std::array<Microsoft::WRL::ComPtr<ID3D12Resource>, kMaxFrames> lineVertexBuffers_{};

    // Depth buffer
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> dsvHeap_;
    Microsoft::WRL::ComPtr<ID3D12Resource> depthBuffer_;

    // Geometry GPU buffers
    Microsoft::WRL::ComPtr<ID3D12Resource> vertexBuffer_;
    Microsoft::WRL::ComPtr<ID3D12Resource> indexBuffer_;
    Microsoft::WRL::ComPtr<ID3D12Resource> meshletBuffer_;
    Microsoft::WRL::ComPtr<ID3D12Resource> meshletVertexBuffer_;
    Microsoft::WRL::ComPtr<ID3D12Resource> packedTriangleBuffer_;
    Microsoft::WRL::ComPtr<ID3D12Resource> boundsBuffer_;
    Microsoft::WRL::ComPtr<ID3D12Resource> instanceBuffer_;

    // Per-frame constant buffers & culling stats buffers
    std::array<Microsoft::WRL::ComPtr<ID3D12Resource>, kMaxFrames> sceneConstantBuffers_{};
    Microsoft::WRL::ComPtr<ID3D12Resource> statsBuffer_;
    Microsoft::WRL::ComPtr<ID3D12Resource> statsZeroUploadBuffer_;
    std::array<Microsoft::WRL::ComPtr<ID3D12Resource>, kMaxFrames> statsReadbackBuffers_{};
    std::array<bool, kMaxFrames> statsRecorded_{};
    D3D12_RESOURCE_STATES statsBufferState_ = D3D12_RESOURCE_STATE_COPY_DEST;

    GpuPassProfiler gpuProfiler_;
    GpuAbBenchmark abBenchmark_;
    GpuPathSnapshot liveSnapshot_;
    OrbitFlyCamera camera_;

    // Visualization & culling controls
    VizMode vizMode_ = VizMode::MeshletId;
    bool wireframeMeshletColor_ = true;
    bool enableFrustumCull_ = true;
    bool enableBackfaceCull_ = true;
    bool freezeCullingCamera_ = false;
    bool showFrozenFrustum_ = true;
    DirectX::XMFLOAT3 frozenCameraPos_{ 0.0f, 0.0f, 2.7f };
    FrustumData frozenFrustum_{};

    // Active model & stats
    int icosphereSubdiv_ = 5;
    int pendingSubdiv_ = 5;
    bool usingExternalModel_ = false;
    std::string activeModelLabel_;
    DirectX::XMFLOAT3 activeBoundsCenter_{ 0.0f, 0.0f, 0.0f };
    float activeBoundsRadius_ = 1.0f;
    DirectX::XMFLOAT3 gridBoundsCenter_{ 0.0f, 0.0f, 0.0f };
    float gridBoundsRadius_ = 1.0f;

    int gridSize_ = static_cast<int>(kMinGridSize);
    float gridSpacing_ = 1.5f;
    uint32_t instanceCount_ = 1;

    uint32_t totalVertices_ = 0;
    uint32_t totalIndices_ = 0;
    uint32_t totalTriangles_ = 0;
    uint32_t totalMeshlets_ = 0;
    double meshletBuildMs_ = 0.0;

    uint32_t statsVisibleMeshlets_ = 0;
    uint32_t statsFrustumCulled_ = 0;
    uint32_t statsBackfaceCulled_ = 0;
    uint32_t statsVisibleTriangles_ = 0;
    uint32_t statsInstancesCulled_ = 0;

    std::vector<std::filesystem::path> externalModelPaths_;
    int selectedExternalIndex_ = -1;
    char customPathBuf_[512]{};
    std::string modelError_;
    std::string shaderError_;

    std::unordered_map<std::string, CachedMeshEntry> meshletCache_;
};

SampleEntry MakeMeshletSample();

} // namespace gfxbox
