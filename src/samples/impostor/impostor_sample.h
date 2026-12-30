#pragma once

#include "app/sample_registry.h"
#include "core/sample.h"
#include "samples/impostor/impostor_math.h"
#include "utils/camera.h"
#include "utils/gpu_profiler.h"
#include "utils/mesh_loader.h"

#include <d3d12.h>
#include <wrl/client.h>

#include <array>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace gfxbox {

class ImpostorSample final : public ISample {
public:
    enum class RenderPath : uint32_t {
        OriginalMesh = 0,
        Billboard = 1,
        Cylindrical = 2,
        HemiOctahedral = 3,
        FullOctahedral = 4,
    };

    enum class BlendMode : uint32_t {
        Nearest = 0,
        ThreeFrame = 1,
        ThreeFrameParallax = 2,
    };

    enum class CardGeomMode : uint32_t {
        Quad = 0,
        EightStrip = 1,
    };

    enum class VizMode : uint32_t {
        Shaded = 0,
        Wireframe = 1,
        Overdraw = 2,
        Normal = 3,
        Depth = 4,
        AtlasPreview = 5,
    };

    enum class ModelPreset : uint32_t {
        PalmTree = 0,
        ConiferTree = 1,
        Icosphere = 2,
        External = 3,
    };

    enum class AbComparePreset : uint32_t {
        ImpostorVsOriginal = 0,
        EightStripVsQuad = 1,
        ParallaxVsThreeFrame = 2,
    };

    bool OnInit(GfxContext& gfx) override;
    void OnShutdown(GfxContext& gfx) override;
    void OnResize(GfxContext& gfx, uint32_t width, uint32_t height) override;
    void OnUpdate(const FrameContext& frame) override;
    void OnRender(GfxContext& gfx, const FrameContext& frame) override;
    void OnGui(GfxContext& gfx) override;

    // Test/inspection helpers
    void SetRenderPath(RenderPath path);
    void SetBlendMode(BlendMode mode) { blendMode_ = mode; }
    void SetCardGeometryMode(CardGeomMode mode) { geomMode_ = mode; }
    void SetVizMode(VizMode mode) { vizMode_ = mode; }
    void SetAtlasChannel(uint32_t ch) { atlasChannel_ = ch; }
    bool SetGridConfig(GfxContext& gfx, uint32_t gridSize, float spacing, bool randomYRot);
    bool EnsureAtlasUpToDate(GfxContext& gfx);
    const GpuPassProfiler& Profiler() const { return gpuProfiler_; }
    uint32_t InstanceCount() const { return instanceCount_; }
    RenderPath ActiveRenderPath() const { return renderPath_; }

private:
    static constexpr uint32_t kMaxFrames = 2;
    static constexpr uint32_t kMaxAtlasDim = 2048;

    // Descriptor slots in srvUavHeap_
    enum SrvUavSlot : uint32_t {
        kSlotSrcAlbedoSrv = 0,
        kSlotSrcNormalSrv = 1,
        kSlotDstAlbedoUav = 2,
        kSlotDstNormalUav = 3,
        kSlotStripsUav = 4,
        kSlotAlbedoSrv = 5,
        kSlotNormalSrv = 6,
        kSlotDepthSrv = 7,
        kSlotStripsSrv = 8,
        kSlotOverdrawSrv = 9,
        kSlotFallbackWhiteSrv = 10,
        kSlotModelTexBase = 11,
        kMaxModelTextures = 48,
        kSrvUavCount = 64,
    };

    struct SavedConfig {
        RenderPath renderPath = RenderPath::HemiOctahedral;
        BlendMode blendMode = BlendMode::ThreeFrame;
        CardGeomMode geomMode = CardGeomMode::EightStrip;
    };

    bool BuildPipelines(GfxContext& gfx);
    bool CreateDescriptorHeaps(GfxContext& gfx);
    bool CreateConstantBuffers(GfxContext& gfx);
    bool CreateScreenResources(GfxContext& gfx, uint32_t width, uint32_t height);
    bool CreateAtlasResources(GfxContext& gfx, uint32_t grid, uint32_t tileRes);
    bool CreateTexture2DWithUpload(
        GfxContext& gfx,
        const ImpostorTextureData& texData,
        Microsoft::WRL::ComPtr<ID3D12Resource>& outTex,
        uint32_t srvSlot);
    uint32_t ResolveMaterialAlbedoSlot(uint32_t materialIndex) const;

    bool LoadModelPreset(GfxContext& gfx, ModelPreset preset, bool resetCamera);
    bool LoadExternalModel(GfxContext& gfx, const std::filesystem::path& path, bool resetCamera);
    bool UploadModelToGpu(GfxContext& gfx, const ColoredMeshData& mesh);
    bool RebuildInstances(GfxContext& gfx, bool updateClipPlanes);
    bool BakeAtlas(GfxContext& gfx);
    void RefreshExternalModelList();

    DirectX::XMFLOAT3 ComputeLightDir() const;
    GpuPathSnapshot BuildLiveSnapshot(bool prepassRan) const;
    void ApplyAbConfigForSlot(uint32_t slot);
    void StartAbBenchmark();

    // Root signatures & PSOs
    Microsoft::WRL::ComPtr<ID3D12RootSignature> bakeRootSig_;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> bakePso_;

    Microsoft::WRL::ComPtr<ID3D12RootSignature> preprocessRootSig_;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> dilationPso_;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> extractStripsPso_;

    Microsoft::WRL::ComPtr<ID3D12RootSignature> meshRootSig_;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> meshSolidPso_;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> meshWireframePso_;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> meshOverdrawPso_;

    Microsoft::WRL::ComPtr<ID3D12RootSignature> cardRootSig_;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> cardSolidPso_;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> cardSolidPrepassPso_;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> cardDepthOutPso_;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> cardDepthOutPrepassPso_;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> cardDepthOnlyPso_;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> cardWireframePso_;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> cardOverdrawPso_;

    Microsoft::WRL::ComPtr<ID3D12RootSignature> overlayRootSig_;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> atlasPreviewPso_;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> overdrawResolvePso_;

    // Heaps
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> srvUavHeap_;
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> rtvHeap_;
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> dsvHeap_;
    UINT srvUavDescSize_ = 0;

    // Screen-sized resources
    Microsoft::WRL::ComPtr<ID3D12Resource> mainDepthBuffer_;
    Microsoft::WRL::ComPtr<ID3D12Resource> overdrawTex_;
    D3D12_RESOURCE_STATES overdrawState_ = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;

    // Atlas resources
    Microsoft::WRL::ComPtr<ID3D12Resource> srcAlbedoTex_;
    Microsoft::WRL::ComPtr<ID3D12Resource> srcNormalTex_;
    Microsoft::WRL::ComPtr<ID3D12Resource> albedoAtlas_;
    Microsoft::WRL::ComPtr<ID3D12Resource> normalAtlas_;
    Microsoft::WRL::ComPtr<ID3D12Resource> depthAtlas_;
    Microsoft::WRL::ComPtr<ID3D12Resource> bakeDepthBuffer_;
    Microsoft::WRL::ComPtr<ID3D12Resource> stripBuffer_;

    // Geometry, material & instance buffers
    Microsoft::WRL::ComPtr<ID3D12Resource> vertexBuffer_;
    Microsoft::WRL::ComPtr<ID3D12Resource> indexBuffer_;
    Microsoft::WRL::ComPtr<ID3D12Resource> instanceBuffer_;
    Microsoft::WRL::ComPtr<ID3D12Resource> fallbackWhiteTex_;
    std::vector<Microsoft::WRL::ComPtr<ID3D12Resource>> modelTextures_;
    std::vector<ImpostorMaterialData> modelMaterials_;
    std::vector<ImpostorSubmesh> modelSubmeshes_;
    std::array<Microsoft::WRL::ComPtr<ID3D12Resource>, kMaxFrames> sceneConstantBuffers_{};

    // State & profiling
    OrbitFlyCamera camera_;
    GpuPassProfiler gpuProfiler_;
    GpuAbBenchmark abBenchmark_;
    GpuPathSnapshot liveSnapshot_;
    bool lastFramePrepassRan_ = false;
    bool abWasRunning_ = false;
    SavedConfig savedConfigBeforeAb_{};
    RenderPath abImpostorPath_ = RenderPath::HemiOctahedral;

    // User controls
    RenderPath renderPath_ = RenderPath::HemiOctahedral;
    RenderPath bakedMappingKind_ = RenderPath::HemiOctahedral;
    BlendMode blendMode_ = BlendMode::ThreeFrame;
    CardGeomMode geomMode_ = CardGeomMode::EightStrip;
    VizMode vizMode_ = VizMode::Shaded;
    AbComparePreset abPreset_ = AbComparePreset::EightStripVsQuad;

    bool billboardYLocked_ = true;
    bool enableDepthPrepass_ = false;
    bool enableConservativeDepthOut_ = false;
    float alphaCutoff_ = 0.5f;
    float parallaxStrength_ = 0.75f;
    float lightAzimuthDeg_ = 38.0f;
    float lightElevationDeg_ = 52.0f;
    uint32_t atlasChannel_ = 0; // 0=Albedo, 1=Normal, 2=Depth
    bool showAtlasStrips_ = true;

    // Atlas settings
    int atlasGridIndex_ = 2; // 0=4, 1=6, 2=8, 3=12, 4=16
    int tileResIndex_ = 1;   // 0=64, 1=128, 2=256
    uint32_t bakedGrid_ = 0;
    uint32_t bakedTileRes_ = 0;
    bool atlasDirty_ = true;
    double lastBakeMs_ = 0.0;

    // Forest grid settings
    int gridSize_ = 1;
    float gridSpacing_ = 1.5f;
    bool randomYRotation_ = false;
    uint32_t instanceCount_ = 1;

    // Active model info
    ModelPreset modelPreset_ = ModelPreset::PalmTree;
    std::string activeModelLabel_;
    DirectX::XMFLOAT3 modelBoundsCenter_{ 0.0f, 0.0f, 0.0f };
    float modelBoundsRadius_ = 1.0f;
    float bakeRadius_ = 1.05f;
    DirectX::XMFLOAT3 gridBoundsCenter_{ 0.0f, 0.0f, 0.0f };
    float gridBoundsRadius_ = 1.0f;
    uint32_t totalVertices_ = 0;
    uint32_t totalIndices_ = 0;
    uint32_t totalTriangles_ = 0;

    // External model browser
    std::vector<std::filesystem::path> externalModelPaths_;
    int selectedExternalIndex_ = -1;
    char customPathBuf_[512]{};
    std::string modelError_;
    std::string shaderError_;
};

SampleEntry MakeImpostorSample();

} // namespace gfxbox
