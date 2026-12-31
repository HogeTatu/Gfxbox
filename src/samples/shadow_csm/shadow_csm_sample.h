#pragma once

#include "app/sample_registry.h"
#include "core/sample.h"
#include "samples/shadow_csm/shadow_csm_math.h"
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

class ShadowCsmSample final : public ISample {
public:
    enum class AbComparePreset : uint32_t {
        PcssVsPcf = 0,
        PcfVsHard = 1,
    };

    bool OnInit(GfxContext& gfx) override;
    void OnShutdown(GfxContext& gfx) override;
    void OnResize(GfxContext& gfx, uint32_t width, uint32_t height) override;
    void OnUpdate(const FrameContext& frame) override;
    void OnRender(GfxContext& gfx, const FrameContext& frame) override;
    void OnGui(GfxContext& gfx) override;

    // Test / inspection helpers
    void SetFilterMethod(ShadowFilterMethod method);
    void SetVizMode(ShadowVizMode mode) { vizMode_ = mode; }
    bool SetShadowMapResolution(GfxContext& gfx, uint32_t resolution);
    void SetCascadeCount(uint32_t count);
    ShadowFilterMethod FilterMethod() const { return filterMethod_; }
    uint32_t ShadowMapResolution() const { return shadowMapResolution_; }
    const GpuPassProfiler& Profiler() const { return gpuProfiler_; }

private:
    static constexpr uint32_t kMaxFrames = 2;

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
    bool CreateConstantBuffers(GfxContext& gfx);
    bool CreateMainDepthBuffer(GfxContext& gfx, uint32_t width, uint32_t height);
    bool CreateShadowResources(GfxContext& gfx, uint32_t resolution);
    bool UploadMesh(GfxContext& gfx, const ShadowSceneMesh& mesh, GpuMeshBuffer& outBuf);

    bool LoadHeroIcosphere(GfxContext& gfx);
    bool LoadHeroExternal(GfxContext& gfx, const std::filesystem::path& path);
    void RefreshExternalModelList();

    DirectX::XMFLOAT3 ComputeLightDirTowardLight() const;
    GpuPathSnapshot BuildLiveSnapshot() const;
    void ApplyAbConfigForSlot(uint32_t slot);
    void StartAbBenchmark();

    // Root signatures & PSOs
    Microsoft::WRL::ComPtr<ID3D12RootSignature> depthRootSig_;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> depthPso_;

    Microsoft::WRL::ComPtr<ID3D12RootSignature> mainRootSig_;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> mainPso_;

    Microsoft::WRL::ComPtr<ID3D12RootSignature> overlayRootSig_;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> overlayPso_;

    // Descriptor heaps
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> srvHeap_; // slot 0: Texture2DArray shadow map SRV
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> dsvHeap_; // slot 0: main depth, slots 1..4: cascade DSVs
    UINT dsvDescSize_ = 0;

    // GPU resources
    Microsoft::WRL::ComPtr<ID3D12Resource> mainDepthBuffer_;
    Microsoft::WRL::ComPtr<ID3D12Resource> shadowMapArray_;
    D3D12_RESOURCE_STATES shadowMapState_ = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;

    GpuMeshBuffer sceneMesh_;
    GpuMeshBuffer casterMesh_;
    GpuMeshBuffer heroMesh_;
    std::array<Microsoft::WRL::ComPtr<ID3D12Resource>, kMaxFrames> sceneConstantBuffers_{};

    // Camera & profiling
    OrbitFlyCamera camera_;
    GpuPassProfiler gpuProfiler_;
    GpuAbBenchmark abBenchmark_;
    GpuPathSnapshot liveSnapshot_;
    ShadowFilterMethod savedFilterBeforeAb_ = ShadowFilterMethod::Pcss;

    // Scene bounds & animation
    DirectX::XMFLOAT3 sceneBoundsMin_{ -25.0f, -1.0f, -25.0f };
    DirectX::XMFLOAT3 sceneBoundsMax_{ 25.0f, 15.0f, 25.0f };
    float animationTime_ = 0.0f;
    bool pauseAnimation_ = false;
    std::array<CascadeData, kShadowCsmMaxCascades> lastCascades_{};

    // CSM parameters
    uint32_t cascadeCount_ = 4;
    uint32_t shadowMapResolution_ = 1024;
    int shadowResIndex_ = 1; // 0=512, 1=1024, 2=2048
    float maxShadowDistance_ = 60.0f;
    float splitLambda_ = 0.65f;
    bool enableTexelSnapping_ = true;
    bool enableCascadeBlend_ = true;
    float cascadeBlendWidth_ = 0.15f;

    // Light parameters
    float lightAzimuthDeg_ = 42.0f;
    float lightElevationDeg_ = 50.0f;

    // Filter & bias parameters
    ShadowFilterMethod filterMethod_ = ShadowFilterMethod::Pcss;
    ShadowVizMode vizMode_ = ShadowVizMode::Shaded;
    AbComparePreset abPreset_ = AbComparePreset::PcssVsPcf;

    float constantBias_ = 0.0005f;
    float slopeScaledBias_ = 0.0018f;
    float normalOffsetBias_ = 0.75f;

    float pcfFilterRadius_ = 2.5f;
    int pcfSampleCountIndex_ = 0; // 0=16, 1=32
    bool enableIgnRotation_ = true;

    float pcssLightSize_ = 0.65f;
    float pcssMinPenumbra_ = 1.0f;
    int pcssBlockerSamplesIndex_ = 1; // 0=8, 1=16
    int pcssFilterSamplesIndex_ = 1;  // 0=16, 1=32

    // Hero & external model browser
    std::string activeHeroLabel_;
    uint32_t heroTriangles_ = 0;
    std::vector<std::filesystem::path> externalModelPaths_;
    int selectedExternalIndex_ = -1;
    char customPathBuf_[512]{};
    std::string modelError_;
    std::string shaderError_;
};

SampleEntry MakeShadowCsmSample();

} // namespace gfxbox
