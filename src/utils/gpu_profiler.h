#pragma once

#include <DirectXMath.h>
#include <d3d12.h>
#include <wrl/client.h>

#include <array>
#include <cstdint>
#include <vector>

namespace gfxbox {

struct GpuPassMetrics {
    double lastMs = 0.0;
    double avgMs = 0.0;
    uint64_t iaVertices = 0;
    uint64_t iaPrimitives = 0;
    uint64_t vsInvocations = 0;
    uint64_t cInvocations = 0;
    uint64_t cPrimitives = 0;
    uint64_t psInvocations = 0;
    uint64_t csInvocations = 0;
    uint64_t asInvocations = 0;
    uint64_t msInvocations = 0;
    uint64_t msPrimitives = 0;
    bool valid = false;
};

struct GpuAbDelta {
    double reductionPercent = 0.0; // (1 - candidate / baseline) * 100
    double speedupRatio = 0.0;     // baseline / candidate
};

struct GpuPathSnapshot {
    bool valid = false;
    bool emittedFromShaderFallback = false;
    double gpuLastMs = 0.0;
    double gpuTotalMs = 0.0;
    double gpuSubPass0Ms = 0.0;
    double gpuSubPass1Ms = 0.0;
    uint64_t emittedPrimitives = 0;
    uint64_t cInvocations = 0;
    uint64_t cPrimitives = 0;
    uint64_t vsInvocations = 0;
    uint64_t csInvocations = 0;
    uint64_t asInvocations = 0;
    uint64_t msInvocations = 0;
    uint64_t psInvocations = 0;
    uint64_t cameraHash = 0;
};

enum class GpuAbPhase : uint32_t {
    Idle = 0,
    WarmupA = 1,
    SampleA = 2,
    WarmupB = 3,
    SampleB = 4,
};

class GpuPassProfiler;

struct GpuAbBenchmark {
    static constexpr uint32_t kWarmupFrames = 8;
    static constexpr uint32_t kSampleFrames = 16;

    GpuPathSnapshot snapshotA{};
    GpuPathSnapshot snapshotB{};
    GpuAbPhase phase = GpuAbPhase::Idle;
    uint32_t phaseFrameCount = 0;
    uint32_t savedReturnPath = 0;
    double accumTotalMs = 0.0;
    double accumSubPass0Ms = 0.0;
    double accumSubPass1Ms = 0.0;
    uint32_t accumCount = 0;

    bool IsRunning() const { return phase != GpuAbPhase::Idle; }
    void ClearSnapshots();
    void Start(uint32_t currentPathIndex, GpuPassProfiler& profiler);
    uint32_t Tick(
        uint32_t currentPathIndex,
        const GpuPathSnapshot& liveSnapshot,
        GpuPassProfiler& profiler,
        bool& outPathChanged
    );
    float Progress01() const;
};

struct GpuAbUiDesc {
    const char* pathALabel = "Path A";
    const char* pathBLabel = "Traditional (VS+IB)";
    bool pathASupported = true;
    bool showComputeSubPass = false;
    bool vsOnlyComparison = false;
    bool hideCaptureButton = false;
    uint32_t currentPathIndex = 0;
    uint64_t liveCameraHash = 0;
};

void DrawGpuAbCompareUi(
    const GpuAbUiDesc& desc,
    GpuPassProfiler& profiler,
    GpuAbBenchmark& bench,
    const GpuPathSnapshot& liveSnapshot
);

double ComputeReductionPercent(double candidate, double baseline);
double ComputeSpeedupRatio(double candidate, double baseline);
GpuAbDelta ComputeAbDelta(double candidate, double baseline);
uint64_t ComputeCameraPoseHash(DirectX::XMFLOAT3 pos, DirectX::XMFLOAT3 forward);

class GpuPassProfiler {
public:
    static constexpr uint32_t kHistoryWindow = 16;

    GpuPassProfiler() = default;
    ~GpuPassProfiler();

    GpuPassProfiler(const GpuPassProfiler&) = delete;
    GpuPassProfiler& operator=(const GpuPassProfiler&) = delete;

    bool Initialize(ID3D12Device* device, ID3D12CommandQueue* queue, uint32_t frameCount, uint32_t passCount = 1);
    void Shutdown();

    // Clears recorded history and averaged metrics without recreating GPU heaps.
    // Call when switching render paths or reloading geometry so stale in-flight queries are ignored.
    void ResetHistory();
    void ClearPassMetrics(uint32_t passIndex);

    // Call once at the start of rendering for `frameIndex` after GfxContext::BeginFrame waits its fence.
    void ResolveCompletedFrame(uint32_t frameIndex);

    void BeginPass(ID3D12GraphicsCommandList* cmdList, uint32_t frameIndex, uint32_t passIndex = 0);
    void EndPass(ID3D12GraphicsCommandList* cmdList, uint32_t frameIndex, uint32_t passIndex = 0);

    const GpuPassMetrics& Metrics(uint32_t passIndex = 0) const;

    bool IsTimestampSupported() const { return timestampSupported_; }
    bool IsPipelineStatsSupported() const { return statsSupported_; }
    bool IsMeshShaderStatsSupported() const { return meshStatsSupported_; }
    uint32_t PassCount() const { return passCount_; }

private:
    struct PassHistory {
        std::array<double, kHistoryWindow> msSamples{};
        uint32_t count = 0;
        uint32_t cursor = 0;
    };

    Microsoft::WRL::ComPtr<ID3D12QueryHeap> timestampHeap_;
    Microsoft::WRL::ComPtr<ID3D12Resource> timestampReadback_;
    Microsoft::WRL::ComPtr<ID3D12QueryHeap> statsHeap_;
    Microsoft::WRL::ComPtr<ID3D12Resource> statsReadback_;

    uint64_t gpuFrequency_ = 0;
    uint32_t frameCount_ = 0;
    uint32_t passCount_ = 0;

    bool timestampSupported_ = false;
    bool statsSupported_ = false;
    bool meshStatsSupported_ = false;

    D3D12_QUERY_TYPE statsQueryType_ = D3D12_QUERY_TYPE_PIPELINE_STATISTICS;
    UINT64 statsStride_ = 0;

    std::vector<uint8_t> recordedMask_;
    std::vector<GpuPassMetrics> metrics_;
    std::vector<PassHistory> histories_;
};

} // namespace gfxbox
