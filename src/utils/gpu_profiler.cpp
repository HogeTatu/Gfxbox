#include "utils/gpu_profiler.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace gfxbox {

double ComputeReductionPercent(double candidate, double baseline) {
    if (baseline <= 0.0) {
        return 0.0;
    }
    return (1.0 - (candidate / baseline)) * 100.0;
}

double ComputeSpeedupRatio(double candidate, double baseline) {
    if (candidate <= 0.0 || baseline <= 0.0) {
        return 0.0;
    }
    return baseline / candidate;
}

GpuAbDelta ComputeAbDelta(double candidate, double baseline) {
    GpuAbDelta out{};
    out.reductionPercent = ComputeReductionPercent(candidate, baseline);
    out.speedupRatio = ComputeSpeedupRatio(candidate, baseline);
    return out;
}

uint64_t ComputeCameraPoseHash(DirectX::XMFLOAT3 pos, DirectX::XMFLOAT3 forward) {
    const float vals[6] = { pos.x, pos.y, pos.z, forward.x, forward.y, forward.z };
    uint64_t h = 14695981039346656037ull;
    for (float v : vals) {
        const int64_t q = static_cast<int64_t>(std::llround(static_cast<double>(v) * 1000.0));
        uint64_t u = static_cast<uint64_t>(q);
        for (int b = 0; b < 8; ++b) {
            h ^= (u & 0xFFu);
            h *= 1099511628211ull;
            u >>= 8;
        }
    }
    return h;
}

void GpuAbBenchmark::ClearSnapshots() {
    snapshotA = {};
    snapshotB = {};
    phase = GpuAbPhase::Idle;
    phaseFrameCount = 0;
    accumTotalMs = 0.0;
    accumSubPass0Ms = 0.0;
    accumSubPass1Ms = 0.0;
    accumCount = 0;
}

void GpuAbBenchmark::Start(uint32_t currentPathIndex, GpuPassProfiler& profiler) {
    savedReturnPath = currentPathIndex;
    snapshotA = {};
    snapshotB = {};
    phase = GpuAbPhase::WarmupA;
    phaseFrameCount = 0;
    accumTotalMs = 0.0;
    accumSubPass0Ms = 0.0;
    accumSubPass1Ms = 0.0;
    accumCount = 0;
    profiler.ResetHistory();
}

uint32_t GpuAbBenchmark::Tick(
    uint32_t currentPathIndex,
    const GpuPathSnapshot& liveSnapshot,
    GpuPassProfiler& profiler,
    bool& outPathChanged) {
    outPathChanged = false;
    if (phase == GpuAbPhase::Idle) {
        return currentPathIndex;
    }

    auto targetForPhase = [](GpuAbPhase p) -> uint32_t {
        return (p == GpuAbPhase::WarmupA || p == GpuAbPhase::SampleA) ? 0u : 1u;
    };

    const uint32_t neededPath = targetForPhase(phase);
    if (currentPathIndex != neededPath) {
        outPathChanged = true;
        profiler.ResetHistory();
        return neededPath;
    }

    ++phaseFrameCount;

    switch (phase) {
    case GpuAbPhase::WarmupA:
        if (phaseFrameCount >= kWarmupFrames) {
            phase = GpuAbPhase::SampleA;
            phaseFrameCount = 0;
            accumTotalMs = 0.0;
            accumSubPass0Ms = 0.0;
            accumSubPass1Ms = 0.0;
            accumCount = 0;
        }
        return 0u;

    case GpuAbPhase::SampleA:
        if (liveSnapshot.valid) {
            accumTotalMs += liveSnapshot.gpuLastMs;
            accumSubPass0Ms += liveSnapshot.gpuSubPass0Ms;
            accumSubPass1Ms += liveSnapshot.gpuSubPass1Ms;
            ++accumCount;
        }
        if (phaseFrameCount >= kSampleFrames) {
            snapshotA = liveSnapshot;
            if (accumCount > 0) {
                const double inv = 1.0 / static_cast<double>(accumCount);
                snapshotA.gpuTotalMs = accumTotalMs * inv;
                snapshotA.gpuSubPass0Ms = accumSubPass0Ms * inv;
                snapshotA.gpuSubPass1Ms = accumSubPass1Ms * inv;
            }
            snapshotA.valid = liveSnapshot.valid;
            phase = GpuAbPhase::WarmupB;
            phaseFrameCount = 0;
            accumTotalMs = 0.0;
            accumSubPass0Ms = 0.0;
            accumSubPass1Ms = 0.0;
            accumCount = 0;
            profiler.ResetHistory();
            outPathChanged = true;
            return 1u;
        }
        return 0u;

    case GpuAbPhase::WarmupB:
        if (phaseFrameCount >= kWarmupFrames) {
            phase = GpuAbPhase::SampleB;
            phaseFrameCount = 0;
            accumTotalMs = 0.0;
            accumSubPass0Ms = 0.0;
            accumSubPass1Ms = 0.0;
            accumCount = 0;
        }
        return 1u;

    case GpuAbPhase::SampleB:
        if (liveSnapshot.valid) {
            accumTotalMs += liveSnapshot.gpuLastMs;
            accumSubPass0Ms += liveSnapshot.gpuSubPass0Ms;
            accumSubPass1Ms += liveSnapshot.gpuSubPass1Ms;
            ++accumCount;
        }
        if (phaseFrameCount >= kSampleFrames) {
            snapshotB = liveSnapshot;
            if (accumCount > 0) {
                const double inv = 1.0 / static_cast<double>(accumCount);
                snapshotB.gpuTotalMs = accumTotalMs * inv;
                snapshotB.gpuSubPass0Ms = accumSubPass0Ms * inv;
                snapshotB.gpuSubPass1Ms = accumSubPass1Ms * inv;
            }
            snapshotB.valid = liveSnapshot.valid;
            phase = GpuAbPhase::Idle;
            phaseFrameCount = 0;
            profiler.ResetHistory();
            outPathChanged = (savedReturnPath != 1u);
            return savedReturnPath;
        }
        return 1u;

    case GpuAbPhase::Idle:
    default:
        return currentPathIndex;
    }
}

float GpuAbBenchmark::Progress01() const {
    const uint32_t total = (kWarmupFrames + kSampleFrames) * 2u;
    uint32_t completed = 0;
    switch (phase) {
    case GpuAbPhase::Idle: return 1.0f;
    case GpuAbPhase::WarmupA: completed = phaseFrameCount; break;
    case GpuAbPhase::SampleA: completed = kWarmupFrames + phaseFrameCount; break;
    case GpuAbPhase::WarmupB: completed = kWarmupFrames + kSampleFrames + phaseFrameCount; break;
    case GpuAbPhase::SampleB: completed = (kWarmupFrames * 2u) + kSampleFrames + phaseFrameCount; break;
    }
    return static_cast<float>(completed) / static_cast<float>(total);
}

namespace {

void FormatDeltaCell(double candidate, double baseline, bool includeSpeedup) {
    if (baseline <= 0.0) {
        ImGui::TextDisabled("-");
        return;
    }
    const GpuAbDelta d = ComputeAbDelta(candidate, baseline);
    const bool better = (candidate < baseline);
    const ImVec4 col = better
        ? ImVec4(0.38f, 0.90f, 0.48f, 1.0f)
        : ImVec4(0.96f, 0.72f, 0.32f, 1.0f);

    if (includeSpeedup && d.speedupRatio > 0.0) {
        ImGui::TextColored(col, "%+.1f%% (%.2fx)", -d.reductionPercent, d.speedupRatio);
    } else {
        ImGui::TextColored(col, "%+.1f%%", -d.reductionPercent);
    }
}

} // namespace

void DrawGpuAbCompareUi(
    const GpuAbUiDesc& desc,
    GpuPassProfiler& profiler,
    GpuAbBenchmark& bench,
    const GpuPathSnapshot& live) {
    // Query capability badge
    if (profiler.IsPipelineStatsSupported()) {
        if (profiler.IsMeshShaderStatsSupported()) {
            ImGui::TextColored(ImVec4(0.42f, 0.88f, 0.56f, 1.0f),
                "Query: PIPELINE_STATISTICS1 (Mesh Stats ON)");
        } else {
            ImGui::TextColored(ImVec4(0.96f, 0.80f, 0.32f, 1.0f),
                "Query: PIPELINE_STATISTICS (Fallback - AS/MS via shader)");
        }
    } else {
        ImGui::TextDisabled("Query: Pipeline Statistics unavailable");
    }

    // Live measurements for active path
    if (live.valid) {
        if (profiler.IsTimestampSupported()) {
            if (desc.showComputeSubPass && desc.currentPathIndex == 0u) {
                ImGui::Text("GPU Geom Time: %.3f ms (Cull %.3f + Mesh %.3f)",
                    live.gpuTotalMs, live.gpuSubPass0Ms, live.gpuSubPass1Ms);
            } else {
                ImGui::Text("GPU Geom Time: %.3f ms (last %.3f ms)",
                    live.gpuTotalMs, live.gpuLastMs);
            }
        }
        ImGui::Text("Emitted Prims: %llu%s",
            static_cast<unsigned long long>(live.emittedPrimitives),
            live.emittedFromShaderFallback ? " (shader est.)" : "");
        ImGui::Text("Clipper: In %llu  |  Out %llu",
            static_cast<unsigned long long>(live.cInvocations),
            static_cast<unsigned long long>(live.cPrimitives));

        if (desc.currentPathIndex == 0u) {
            if (desc.showComputeSubPass) {
                if (profiler.IsMeshShaderStatsSupported()) {
                    ImGui::Text("Shaders: CS %llu  |  MS %llu  |  PS %llu",
                        static_cast<unsigned long long>(live.csInvocations),
                        static_cast<unsigned long long>(live.msInvocations),
                        static_cast<unsigned long long>(live.psInvocations));
                } else {
                    ImGui::Text("Shaders: CS %llu  |  MS N/A  |  PS %llu",
                        static_cast<unsigned long long>(live.csInvocations),
                        static_cast<unsigned long long>(live.psInvocations));
                }
            } else {
                if (profiler.IsMeshShaderStatsSupported()) {
                    ImGui::Text("Shaders: AS %llu  |  MS %llu  |  PS %llu",
                        static_cast<unsigned long long>(live.asInvocations),
                        static_cast<unsigned long long>(live.msInvocations),
                        static_cast<unsigned long long>(live.psInvocations));
                } else {
                    ImGui::Text("Shaders: AS/MS N/A  |  PS %llu",
                        static_cast<unsigned long long>(live.psInvocations));
                }
            }
        } else {
            ImGui::Text("Shaders: VS %llu  |  PS %llu",
                static_cast<unsigned long long>(live.vsInvocations),
                static_cast<unsigned long long>(live.psInvocations));
        }
    } else {
        ImGui::TextDisabled("Collecting GPU stats...");
    }

    ImGui::Spacing();

    if (!desc.hideCaptureButton) {
        const bool disableCapture = !desc.pathASupported || bench.IsRunning();
        ImGui::BeginDisabled(disableCapture);
        if (ImGui::Button("Capture A/B (Same Camera)")) {
            bench.Start(desc.currentPathIndex, profiler);
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(bench.IsRunning() || (!bench.snapshotA.valid && !bench.snapshotB.valid));
        if (ImGui::SmallButton("Clear")) {
            bench.ClearSnapshots();
        }
        ImGui::EndDisabled();
    }

    if (bench.IsRunning()) {
        ImGui::ProgressBar(bench.Progress01(), ImVec2(-FLT_MIN, 0.0f), "Capturing A/B...");
    }

    const GpuPathSnapshot& snapA = bench.snapshotA;
    const GpuPathSnapshot& snapB = bench.snapshotB;
    if (!snapA.valid && !snapB.valid) {
        return;
    }

    const bool bothValid = snapA.valid && snapB.valid;
    if (bothValid && snapA.cameraHash != snapB.cameraHash) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.98f, 0.78f, 0.25f, 1.0f));
        ImGui::TextWrapped("Camera moved between snapshots - click 'Capture A/B (Same Camera)' for an exact comparison.");
        ImGui::PopStyleColor();
    } else if ((snapA.valid && snapA.cameraHash != desc.liveCameraHash) ||
               (snapB.valid && snapB.cameraHash != desc.liveCameraHash)) {
        ImGui::TextDisabled("Camera moved since snapshot was captured.");
    }

    const float em = ImGui::GetFontSize();
    if (ImGui::BeginTable("GpuAbCompareTable", 4,
            ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_SizingStretchProp)) {
        ImGui::TableSetupColumn("Metric", ImGuiTableColumnFlags_WidthFixed, em * 7.2f);
        ImGui::TableSetupColumn(desc.pathALabel, ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn(desc.pathBLabel, ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("A vs B", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableHeadersRow();

        auto cellU64 = [](bool valid, uint64_t val, const char* suffix = "") {
            if (!valid) {
                ImGui::TextDisabled("-");
            } else {
                ImGui::Text("%llu%s", static_cast<unsigned long long>(val), suffix);
            }
        };

        // Row 1: Emitted Primitives
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        ImGui::TextUnformatted("Emitted Prims");
        ImGui::TableSetColumnIndex(1);
        cellU64(snapA.valid, snapA.emittedPrimitives, snapA.emittedFromShaderFallback ? "*" : "");
        ImGui::TableSetColumnIndex(2);
        cellU64(snapB.valid, snapB.emittedPrimitives);
        ImGui::TableSetColumnIndex(3);
        if (bothValid) {
            FormatDeltaCell(static_cast<double>(snapA.emittedPrimitives),
                static_cast<double>(snapB.emittedPrimitives), false);
        } else {
            ImGui::TextDisabled("-");
        }

        // Row 2: Clipper Invocations (CInvocations)
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        ImGui::TextUnformatted("Clipper In");
        ImGui::TableSetColumnIndex(1);
        cellU64(snapA.valid, snapA.cInvocations);
        ImGui::TableSetColumnIndex(2);
        cellU64(snapB.valid, snapB.cInvocations);
        ImGui::TableSetColumnIndex(3);
        if (bothValid) {
            FormatDeltaCell(static_cast<double>(snapA.cInvocations),
                static_cast<double>(snapB.cInvocations), false);
        } else {
            ImGui::TextDisabled("-");
        }

        // Row 3: Clipper Output Primitives (CPrimitives)
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        ImGui::TextUnformatted("Clipper Out");
        ImGui::TableSetColumnIndex(1);
        cellU64(snapA.valid, snapA.cPrimitives);
        ImGui::TableSetColumnIndex(2);
        cellU64(snapB.valid, snapB.cPrimitives);
        ImGui::TableSetColumnIndex(3);
        if (bothValid) {
            FormatDeltaCell(static_cast<double>(snapA.cPrimitives),
                static_cast<double>(snapB.cPrimitives), false);
        } else {
            ImGui::TextDisabled("-");
        }

        // Row 4: Shader Invocations
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        if (desc.vsOnlyComparison) {
            ImGui::TextUnformatted("VS Invocations");
        } else {
            ImGui::TextUnformatted(desc.showComputeSubPass ? "Shader (CS+MS/VS)" : "Shader (AS+MS/VS)");
        }
        ImGui::TableSetColumnIndex(1);
        if (!snapA.valid) {
            ImGui::TextDisabled("-");
        } else if (desc.vsOnlyComparison) {
            cellU64(true, snapA.vsInvocations);
        } else if (!profiler.IsMeshShaderStatsSupported()) {
            if (desc.showComputeSubPass) {
                ImGui::Text("CS %llu", static_cast<unsigned long long>(snapA.csInvocations));
            } else {
                ImGui::TextDisabled("N/A");
            }
        } else {
            const uint64_t aSh = snapA.csInvocations + snapA.asInvocations + snapA.msInvocations;
            ImGui::Text("%llu", static_cast<unsigned long long>(aSh));
        }
        ImGui::TableSetColumnIndex(2);
        cellU64(snapB.valid, snapB.vsInvocations);
        ImGui::TableSetColumnIndex(3);
        if (bothValid && desc.vsOnlyComparison) {
            FormatDeltaCell(static_cast<double>(snapA.vsInvocations), static_cast<double>(snapB.vsInvocations), false);
        } else if (bothValid && profiler.IsMeshShaderStatsSupported()) {
            const uint64_t aSh = snapA.csInvocations + snapA.asInvocations + snapA.msInvocations;
            FormatDeltaCell(static_cast<double>(aSh), static_cast<double>(snapB.vsInvocations), false);
        } else {
            ImGui::TextDisabled("-");
        }

        // Row 5: Pixel Shader Invocations (PSInvocations)
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        ImGui::TextUnformatted("PS Invocations");
        ImGui::TableSetColumnIndex(1);
        cellU64(snapA.valid, snapA.psInvocations);
        ImGui::TableSetColumnIndex(2);
        cellU64(snapB.valid, snapB.psInvocations);
        ImGui::TableSetColumnIndex(3);
        if (bothValid) {
            FormatDeltaCell(static_cast<double>(snapA.psInvocations), static_cast<double>(snapB.psInvocations), false);
        } else {
            ImGui::TextDisabled("-");
        }

        // Row 6: GPU Geometry Time (ms)
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        ImGui::TextUnformatted("GPU Time (ms)");
        ImGui::TableSetColumnIndex(1);
        if (!snapA.valid || !profiler.IsTimestampSupported()) {
            ImGui::TextDisabled("-");
        } else {
            ImGui::Text("%.3f", snapA.gpuTotalMs);
        }
        ImGui::TableSetColumnIndex(2);
        if (!snapB.valid || !profiler.IsTimestampSupported()) {
            ImGui::TextDisabled("-");
        } else {
            ImGui::Text("%.3f", snapB.gpuTotalMs);
        }
        ImGui::TableSetColumnIndex(3);
        if (bothValid && profiler.IsTimestampSupported()) {
            FormatDeltaCell(snapA.gpuTotalMs, snapB.gpuTotalMs, true);
        } else {
            ImGui::TextDisabled("-");
        }

        ImGui::EndTable();
    }
}

GpuPassProfiler::~GpuPassProfiler() {
    Shutdown();
}

bool GpuPassProfiler::Initialize(
    ID3D12Device* device,
    ID3D12CommandQueue* queue,
    uint32_t frameCount,
    uint32_t passCount) {
    Shutdown();

    if (!device || !queue || frameCount == 0 || passCount == 0) {
        return false;
    }

    frameCount_ = frameCount;
    passCount_ = passCount;

    const size_t totalSlots = static_cast<size_t>(frameCount_) * static_cast<size_t>(passCount_);
    recordedMask_.assign(totalSlots, 0);
    metrics_.assign(passCount_, GpuPassMetrics{});
    histories_.assign(passCount_, PassHistory{});

    D3D12_HEAP_PROPERTIES readbackHeap{};
    readbackHeap.Type = D3D12_HEAP_TYPE_READBACK;

    auto makeReadbackDesc = [](UINT64 byteSize) {
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        desc.Width = byteSize;
        desc.Height = 1;
        desc.DepthOrArraySize = 1;
        desc.MipLevels = 1;
        desc.SampleDesc.Count = 1;
        desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        return desc;
    };

    // 1. Timestamp queries
    if (SUCCEEDED(queue->GetTimestampFrequency(&gpuFrequency_)) && gpuFrequency_ > 0) {
        D3D12_QUERY_HEAP_DESC tsHeapDesc{};
        tsHeapDesc.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
        tsHeapDesc.Count = static_cast<UINT>(totalSlots * 2u);

        if (SUCCEEDED(device->CreateQueryHeap(&tsHeapDesc, IID_PPV_ARGS(&timestampHeap_))) && timestampHeap_) {
            const UINT64 tsBytes = static_cast<UINT64>(totalSlots) * 2ull * sizeof(uint64_t);
            const D3D12_RESOURCE_DESC bufDesc = makeReadbackDesc(tsBytes);
            if (SUCCEEDED(device->CreateCommittedResource(
                    &readbackHeap,
                    D3D12_HEAP_FLAG_NONE,
                    &bufDesc,
                    D3D12_RESOURCE_STATE_COPY_DEST,
                    nullptr,
                    IID_PPV_ARGS(&timestampReadback_))) &&
                timestampReadback_) {
                timestampSupported_ = true;
            } else {
                timestampHeap_.Reset();
                timestampReadback_.Reset();
            }
        }
    }

    // 2. Pipeline statistics queries (prefer PIPELINE_STATISTICS1 when OPTIONS9 confirms support)
    D3D12_FEATURE_DATA_D3D12_OPTIONS9 opts9{};
    const HRESULT opt9Hr = device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS9, &opts9, sizeof(opts9));
    bool tryStats1 = SUCCEEDED(opt9Hr) && (opts9.MeshShaderPipelineStatsSupported != FALSE);

    auto tryCreateStats = [&](D3D12_QUERY_HEAP_TYPE heapType, D3D12_QUERY_TYPE queryType, UINT64 stride) {
        D3D12_QUERY_HEAP_DESC heapDesc{};
        heapDesc.Type = heapType;
        heapDesc.Count = static_cast<UINT>(totalSlots);
        if (FAILED(device->CreateQueryHeap(&heapDesc, IID_PPV_ARGS(&statsHeap_))) || !statsHeap_) {
            statsHeap_.Reset();
            return false;
        }

        const D3D12_RESOURCE_DESC bufDesc = makeReadbackDesc(static_cast<UINT64>(totalSlots) * stride);
        if (FAILED(device->CreateCommittedResource(
                &readbackHeap,
                D3D12_HEAP_FLAG_NONE,
                &bufDesc,
                D3D12_RESOURCE_STATE_COPY_DEST,
                nullptr,
                IID_PPV_ARGS(&statsReadback_))) ||
            !statsReadback_) {
            statsHeap_.Reset();
            statsReadback_.Reset();
            return false;
        }

        statsQueryType_ = queryType;
        statsStride_ = stride;
        return true;
    };

    if (tryStats1 &&
        tryCreateStats(
            D3D12_QUERY_HEAP_TYPE_PIPELINE_STATISTICS1,
            D3D12_QUERY_TYPE_PIPELINE_STATISTICS1,
            sizeof(D3D12_QUERY_DATA_PIPELINE_STATISTICS1))) {
        statsSupported_ = true;
        meshStatsSupported_ = true;
    } else if (tryCreateStats(
            D3D12_QUERY_HEAP_TYPE_PIPELINE_STATISTICS,
            D3D12_QUERY_TYPE_PIPELINE_STATISTICS,
            sizeof(D3D12_QUERY_DATA_PIPELINE_STATISTICS))) {
        statsSupported_ = true;
        meshStatsSupported_ = false;
    }

    return timestampSupported_ || statsSupported_;
}

void GpuPassProfiler::Shutdown() {
    statsReadback_.Reset();
    statsHeap_.Reset();
    timestampReadback_.Reset();
    timestampHeap_.Reset();

    recordedMask_.clear();
    metrics_.clear();
    histories_.clear();

    gpuFrequency_ = 0;
    frameCount_ = 0;
    passCount_ = 0;
    timestampSupported_ = false;
    statsSupported_ = false;
    meshStatsSupported_ = false;
    statsQueryType_ = D3D12_QUERY_TYPE_PIPELINE_STATISTICS;
    statsStride_ = 0;
}

void GpuPassProfiler::ResetHistory() {
    std::fill(recordedMask_.begin(), recordedMask_.end(), static_cast<uint8_t>(0));
    std::fill(metrics_.begin(), metrics_.end(), GpuPassMetrics{});
    std::fill(histories_.begin(), histories_.end(), PassHistory{});
}

void GpuPassProfiler::ClearPassMetrics(uint32_t passIndex) {
    if (passIndex >= passCount_) {
        return;
    }
    metrics_[passIndex] = GpuPassMetrics{};
    histories_[passIndex] = PassHistory{};
    for (uint32_t f = 0; f < frameCount_; ++f) {
        recordedMask_[static_cast<size_t>(f) * passCount_ + passIndex] = 0;
    }
}

void GpuPassProfiler::ResolveCompletedFrame(uint32_t frameIndex) {
    if (frameIndex >= frameCount_) {
        return;
    }

    for (uint32_t p = 0; p < passCount_; ++p) {
        const size_t slot = static_cast<size_t>(frameIndex) * passCount_ + p;
        if (recordedMask_[slot] == 0) {
            continue;
        }
        recordedMask_[slot] = 0;

        GpuPassMetrics& out = metrics_[p];
        bool anyRead = false;

        if (timestampSupported_ && timestampReadback_) {
            const size_t tsOffset = slot * 2 * sizeof(uint64_t);
            const D3D12_RANGE readRange{ tsOffset, tsOffset + 2 * sizeof(uint64_t) };
            void* mapped = nullptr;
            if (SUCCEEDED(timestampReadback_->Map(0, &readRange, &mapped)) && mapped) {
                const auto* stamps = reinterpret_cast<const uint64_t*>(static_cast<const uint8_t*>(mapped) + tsOffset);
                if (stamps[1] >= stamps[0]) {
                    const double ms =
                        (static_cast<double>(stamps[1] - stamps[0]) / static_cast<double>(gpuFrequency_)) * 1000.0;
                    out.lastMs = ms;

                    PassHistory& hist = histories_[p];
                    hist.msSamples[hist.cursor] = ms;
                    hist.cursor = (hist.cursor + 1u) % kHistoryWindow;
                    if (hist.count < kHistoryWindow) {
                        ++hist.count;
                    }
                    double sum = 0.0;
                    for (uint32_t i = 0; i < hist.count; ++i) {
                        sum += hist.msSamples[i];
                    }
                    out.avgMs = (hist.count > 0) ? (sum / static_cast<double>(hist.count)) : ms;
                    anyRead = true;
                }
                const D3D12_RANGE emptyWrite{ 0, 0 };
                timestampReadback_->Unmap(0, &emptyWrite);
            }
        }

        if (statsSupported_ && statsReadback_) {
            const size_t statOffset = slot * static_cast<size_t>(statsStride_);
            const D3D12_RANGE readRange{ statOffset, statOffset + static_cast<size_t>(statsStride_) };
            void* mapped = nullptr;
            if (SUCCEEDED(statsReadback_->Map(0, &readRange, &mapped)) && mapped) {
                const uint8_t* ptr = static_cast<const uint8_t*>(mapped) + statOffset;
                if (meshStatsSupported_) {
                    D3D12_QUERY_DATA_PIPELINE_STATISTICS1 stats{};
                    std::memcpy(&stats, ptr, sizeof(stats));
                    out.iaVertices = stats.IAVertices;
                    out.iaPrimitives = stats.IAPrimitives;
                    out.vsInvocations = stats.VSInvocations;
                    out.cInvocations = stats.CInvocations;
                    out.cPrimitives = stats.CPrimitives;
                    out.psInvocations = stats.PSInvocations;
                    out.csInvocations = stats.CSInvocations;
                    out.asInvocations = stats.ASInvocations;
                    out.msInvocations = stats.MSInvocations;
                    out.msPrimitives = stats.MSPrimitives;
                } else {
                    D3D12_QUERY_DATA_PIPELINE_STATISTICS stats{};
                    std::memcpy(&stats, ptr, sizeof(stats));
                    out.iaVertices = stats.IAVertices;
                    out.iaPrimitives = stats.IAPrimitives;
                    out.vsInvocations = stats.VSInvocations;
                    out.cInvocations = stats.CInvocations;
                    out.cPrimitives = stats.CPrimitives;
                    out.psInvocations = stats.PSInvocations;
                    out.csInvocations = stats.CSInvocations;
                    out.asInvocations = 0;
                    out.msInvocations = 0;
                    out.msPrimitives = 0;
                }
                anyRead = true;
                const D3D12_RANGE emptyWrite{ 0, 0 };
                statsReadback_->Unmap(0, &emptyWrite);
            }
        }

        if (anyRead) {
            out.valid = true;
        }
    }
}

void GpuPassProfiler::BeginPass(ID3D12GraphicsCommandList* cmdList, uint32_t frameIndex, uint32_t passIndex) {
    if (!cmdList || frameIndex >= frameCount_ || passIndex >= passCount_) {
        return;
    }

    const UINT slot = static_cast<UINT>(frameIndex * passCount_ + passIndex);
    if (timestampSupported_ && timestampHeap_) {
        cmdList->EndQuery(timestampHeap_.Get(), D3D12_QUERY_TYPE_TIMESTAMP, slot * 2u);
    }
    if (statsSupported_ && statsHeap_) {
        cmdList->BeginQuery(statsHeap_.Get(), statsQueryType_, slot);
    }
}

void GpuPassProfiler::EndPass(ID3D12GraphicsCommandList* cmdList, uint32_t frameIndex, uint32_t passIndex) {
    if (!cmdList || frameIndex >= frameCount_ || passIndex >= passCount_) {
        return;
    }

    const UINT slot = static_cast<UINT>(frameIndex * passCount_ + passIndex);
    if (statsSupported_ && statsHeap_ && statsReadback_) {
        cmdList->EndQuery(statsHeap_.Get(), statsQueryType_, slot);
        cmdList->ResolveQueryData(
            statsHeap_.Get(),
            statsQueryType_,
            slot,
            1,
            statsReadback_.Get(),
            static_cast<UINT64>(slot) * statsStride_
        );
    }
    if (timestampSupported_ && timestampHeap_ && timestampReadback_) {
        const UINT tsStart = slot * 2u;
        cmdList->EndQuery(timestampHeap_.Get(), D3D12_QUERY_TYPE_TIMESTAMP, tsStart + 1u);
        cmdList->ResolveQueryData(
            timestampHeap_.Get(),
            D3D12_QUERY_TYPE_TIMESTAMP,
            tsStart,
            2,
            timestampReadback_.Get(),
            static_cast<UINT64>(tsStart) * sizeof(uint64_t)
        );
    }

    if (timestampSupported_ || statsSupported_) {
        recordedMask_[slot] = 1;
    }
}

const GpuPassMetrics& GpuPassProfiler::Metrics(uint32_t passIndex) const {
    static const GpuPassMetrics kEmpty{};
    if (passIndex >= metrics_.size()) {
        return kEmpty;
    }
    return metrics_[passIndex];
}

} // namespace gfxbox
