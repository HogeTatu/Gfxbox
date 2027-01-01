#include "app/cli_options.h"
#include "app/sample_registry.h"
#include "core/d3d12_diagnostics.h"
#include "core/frame_timer.h"
#include "core/gfx_context.h"
#include "core/imgui_layer.h"
#include "core/screen_capture.h"
#include "core/shader_compiler.h"
#include "core/window.h"
#include "samples/impostor/impostor_math.h"
#include "samples/impostor/impostor_sample.h"
#include "samples/meshlet/meshlet_builder.h"
#include "samples/meshlet/meshlet_sample.h"
#include "samples/meshlet_lod/cluster_lod_builder.h"
#include "samples/meshlet_lod/meshlet_lod_sample.h"
#include "samples/register_samples.h"
#include "samples/shadow_csm/shadow_csm_math.h"
#include "samples/shadow_csm/shadow_csm_sample.h"
#include "samples/virtual_shadow_map/vsm_math.h"
#include "samples/virtual_shadow_map/vsm_sample.h"
#include "utils/camera.h"
#include "utils/gpu_profiler.h"
#include "utils/grid_instances.h"
#include "utils/mesh_loader.h"

#include <Windows.h>
#include <objbase.h>

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace {

class ComScope {
public:
    ComScope() {
        const HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        initialized_ = SUCCEEDED(hr);
    }
    ~ComScope() {
        if (initialized_) {
            CoUninitialize();
        }
    }
private:
    bool initialized_ = false;
};

int gFailures = 0;

void ExpectTrue(bool cond, const char* expr, const char* file, int line) {
    if (!cond) {
        std::fprintf(stderr, "[FAIL] %s:%d: Expected true: %s\n", file, line, expr);
        ++gFailures;
    }
}

#define GFX_EXPECT(expr) ExpectTrue((expr), #expr, __FILE__, __LINE__)

void RunUnitTests() {
    using namespace gfxbox;

    // 1. CLI default empty args
    {
        const char* argv[] = { "gfxbox.exe" };
        const CliParseResult res = ParseCliOptions(1, argv);
        GFX_EXPECT(res.ok);
        GFX_EXPECT(res.exitCode == kExitOk);
        GFX_EXPECT(!res.options.showHelp);
        GFX_EXPECT(!res.options.listSamples);
        GFX_EXPECT(!res.options.sampleId.has_value());
        GFX_EXPECT(!res.options.maxFrames.has_value());
        GFX_EXPECT(!res.options.strictD3D12);
        GFX_EXPECT(!res.options.useWarp);
        GFX_EXPECT(!res.options.noUi);
    }

    // 2. CLI valid flags
    {
        const char* argv[] = {
            "gfxbox.exe", "-s", "hello_triangle", "--frames", "5",
            "--strict-d3d12", "--warp", "--no-ui", "--screenshot", "artifacts/out.png"
        };
        const CliParseResult res = ParseCliOptions(10, argv);
        GFX_EXPECT(res.ok);
        GFX_EXPECT(res.options.sampleId.has_value() && *res.options.sampleId == "hello_triangle");
        GFX_EXPECT(res.options.maxFrames.has_value() && *res.options.maxFrames == 5);
        GFX_EXPECT(res.options.strictD3D12);
        GFX_EXPECT(res.options.useWarp);
        GFX_EXPECT(res.options.noUi);
        GFX_EXPECT(res.options.screenshotPath.has_value());
    }

    // 3. CLI help & list
    {
        const char* argvHelp[] = { "gfxbox.exe", "-h" };
        const CliParseResult resHelp = ParseCliOptions(2, argvHelp);
        GFX_EXPECT(resHelp.ok && resHelp.options.showHelp);

        const char* argvList[] = { "gfxbox.exe", "--list" };
        const CliParseResult resList = ParseCliOptions(2, argvList);
        GFX_EXPECT(resList.ok && resList.options.listSamples);
    }

    // 4. CLI invalid inputs
    {
        const char* badFramesZero[] = { "gfxbox.exe", "--frames", "0" };
        GFX_EXPECT(!ParseCliOptions(3, badFramesZero).ok);

        const char* badFramesNeg[] = { "gfxbox.exe", "--frames", "-3" };
        GFX_EXPECT(!ParseCliOptions(3, badFramesNeg).ok);

        const char* badFramesText[] = { "gfxbox.exe", "--frames", "abc" };
        GFX_EXPECT(!ParseCliOptions(3, badFramesText).ok);

        const char* badFramesTrailing[] = { "gfxbox.exe", "--frames", "5abc" };
        GFX_EXPECT(!ParseCliOptions(3, badFramesTrailing).ok);

        const char* missingSample[] = { "gfxbox.exe", "--sample" };
        GFX_EXPECT(!ParseCliOptions(2, missingSample).ok);

        const char* missingScreenshot[] = { "gfxbox.exe", "--screenshot" };
        GFX_EXPECT(!ParseCliOptions(2, missingScreenshot).ok);

        const char* unknownFlag[] = { "gfxbox.exe", "--bogus-flag" };
        const CliParseResult badRes = ParseCliOptions(2, unknownFlag);
        GFX_EXPECT(!badRes.ok);
        GFX_EXPECT(badRes.exitCode == kExitCliError);
        GFX_EXPECT(!badRes.errorMessage.empty());
    }

    // 5. SampleRegistry tests
    {
        SampleRegistry registry;
        RegisterAllSamples(registry);
        GFX_EXPECT(registry.Entries().size() >= 4);
        GFX_EXPECT(registry.Find("clear_color") != nullptr);
        GFX_EXPECT(registry.Find("hello_triangle") != nullptr);
        GFX_EXPECT(registry.Find("meshlet") != nullptr);
        GFX_EXPECT(registry.Find("meshlet_lod") != nullptr);
        GFX_EXPECT(registry.Find("impostor") != nullptr);
        GFX_EXPECT(registry.Find("shadow_csm") != nullptr);
        GFX_EXPECT(registry.Find("virtual_shadow_map") != nullptr);
        GFX_EXPECT(registry.Find("does_not_exist") == nullptr);
        GFX_EXPECT(registry.Create("clear_color") != nullptr);
        GFX_EXPECT(registry.Create("hello_triangle") != nullptr);
        GFX_EXPECT(registry.Create("meshlet") != nullptr);
        GFX_EXPECT(registry.Create("meshlet_lod") != nullptr);
        GFX_EXPECT(registry.Create("impostor") != nullptr);
        GFX_EXPECT(registry.Create("shadow_csm") != nullptr);
        GFX_EXPECT(registry.Create("virtual_shadow_map") != nullptr);

        SampleEntry dup{};
        dup.info.id = "clear_color";
        dup.info.name = "Dup";
        dup.factory = []() { return nullptr; };
        GFX_EXPECT(!registry.Register(dup));

        SampleEntry emptyId{};
        emptyId.factory = []() { return nullptr; };
        GFX_EXPECT(!registry.Register(emptyId));
    }

    // 6. ScreenCapture uniformity analysis helper
    {
        PngImage uniform{};
        uniform.width = 4;
        uniform.height = 4;
        uniform.rgba.resize(4 * 4 * 4);
        for (size_t i = 0; i < 16; ++i) {
            uniform.rgba[i * 4 + 0] = 30;
            uniform.rgba[i * 4 + 1] = 60;
            uniform.rgba[i * 4 + 2] = 90;
            uniform.rgba[i * 4 + 3] = 255;
        }
        const PngUniformityStats uStats = ScreenCapture::AnalyzeUniformity(uniform);
        GFX_EXPECT(uStats.isUniform);
        GFX_EXPECT(uStats.distinctRgbCount == 1);

        PngImage gradient = uniform;
        gradient.rgba[0] = 200;
        gradient.rgba[4] = 100;
        const PngUniformityStats gStats = ScreenCapture::AnalyzeUniformity(gradient);
        GFX_EXPECT(!gStats.isUniform);
        GFX_EXPECT(gStats.distinctRgbCount == 3);
    }

    // 7. Procedural Icosphere + MeshletBuilder validation across all UI subdiv levels (1..6)
    {
        for (uint32_t subdiv = 1; subdiv <= 6; ++subdiv) {
            const uint32_t expectedTris = 20u << (subdiv * 2u);
            const MeshData ico = MeshLoader::GenerateIcosphere(subdiv);
            GFX_EXPECT(ico.indices.size() == expectedTris * 3u);
            GFX_EXPECT(ico.boundsRadius == 1.0f);
            for (uint32_t idx : ico.indices) {
                GFX_EXPECT(idx < ico.vertices.size());
            }

            const MeshletBuildResult built = MeshletBuilder::Build(ico);
            GFX_EXPECT(!built.meshlets.empty());
            GFX_EXPECT(built.totalTriangles == expectedTris);
            GFX_EXPECT(built.indices.size() == expectedTris * 3u);
            for (uint32_t idx : built.indices) {
                GFX_EXPECT(idx < built.vertices.size());
            }
            GFX_EXPECT(built.bounds.size() == built.meshlets.size());

            uint32_t summedTris = 0;
            for (size_t i = 0; i < built.meshlets.size(); ++i) {
                const GpuMeshlet& m = built.meshlets[i];
                GFX_EXPECT(m.vertexCount > 0 && m.vertexCount <= kMaxMeshletVertices);
                GFX_EXPECT(m.triangleCount > 0 && m.triangleCount <= kMaxMeshletTriangles);
                GFX_EXPECT(built.bounds[i].radius > 0.0f);
                summedTris += m.triangleCount;
            }
            GFX_EXPECT(summedTris == built.totalTriangles);
        }
    }

    // 8. OrbitFlyCamera frustum extraction & sphere test
    {
        OrbitFlyCamera cam;
        cam.FrameBounds({ 0.0f, 0.0f, 0.0f }, 1.0f);
        const FrustumData frustum = cam.ExtractFrustum();
        GFX_EXPECT(OrbitFlyCamera::IsSphereInFrustum(frustum, { 0.0f, 0.0f, 0.0f }, 1.0f));
        GFX_EXPECT(!OrbitFlyCamera::IsSphereInFrustum(frustum, { 500.0f, 0.0f, 0.0f }, 1.0f));
        const DirectX::XMFLOAT3 pos = cam.Position();
        const DirectX::XMFLOAT3 fwd = cam.Forward();
        const DirectX::XMFLOAT3 behind{
            pos.x - fwd.x * 20.0f,
            pos.y - fwd.y * 20.0f,
            pos.z - fwd.z * 20.0f,
        };
        GFX_EXPECT(!OrbitFlyCamera::IsSphereInFrustum(frustum, behind, 0.5f));
    }

    // 9. ClusterLodBuilder DAG hierarchy, monotonicity, CPU cut, and disk cache v2 validation
    {
        const MeshData ico = MeshLoader::GenerateIcosphere(4);
        const ClusterLodData lod = ClusterLodBuilder::Build(ico);
        GFX_EXPECT(lod.originalTriangleCount == 5120u);
        GFX_EXPECT(lod.indices.size() == lod.originalTriangleCount * 3u);
        for (uint32_t idx : lod.indices) {
            GFX_EXPECT(idx < lod.vertices.size());
        }
        GFX_EXPECT(lod.maxLodLevel >= 2u);
        GFX_EXPECT(!lod.clusters.empty());
        GFX_EXPECT(lod.clusters.size() == lod.cullData.size());

        // Disk cache v2 round-trip test
        {
            const std::filesystem::path tmpCache =
                std::filesystem::path("artifacts") / "cache" / "test_v2_roundtrip.gfxlod";
            GFX_EXPECT(ClusterLodBuilder::SaveCache(tmpCache, 123456ull, 7890ll, lod));
            ClusterLodData reloaded{};
            GFX_EXPECT(ClusterLodBuilder::TryLoadCache(tmpCache, 123456ull, 7890ll, reloaded));
            GFX_EXPECT(reloaded.loadedFromCache);
            GFX_EXPECT(reloaded.indices.size() == lod.indices.size());
            GFX_EXPECT(reloaded.indices == lod.indices);
            GFX_EXPECT(reloaded.clusters.size() == lod.clusters.size());
            std::error_code ec;
            std::filesystem::remove(tmpCache, ec);
        }

        uint32_t rootCount = 0;
        uint32_t rootTriangles = 0;
        for (size_t i = 0; i < lod.clusters.size(); ++i) {
            const LodGpuCluster& c = lod.clusters[i];
            const LodGpuClusterCullData& cd = lod.cullData[i];
            GFX_EXPECT(c.vertexCount > 0 && c.vertexCount <= kLodMaxVertices);
            GFX_EXPECT(c.triangleCount > 0 && c.triangleCount <= kLodMaxTriangles);

            if (cd.parentError >= 1e29f) {
                ++rootCount;
                rootTriangles += c.triangleCount;
            } else {
                // Monotonicity: parentError >= selfError and parentSphere encloses selfSphere.
                GFX_EXPECT(cd.parentError >= cd.selfError);
                const float dx = cd.parentCenter[0] - cd.selfCenter[0];
                const float dy = cd.parentCenter[1] - cd.selfCenter[1];
                const float dz = cd.parentCenter[2] - cd.selfCenter[2];
                const float dist = std::sqrt(dx * dx + dy * dy + dz * dz);
                GFX_EXPECT(dist + cd.selfRadius <= cd.parentRadius + 1e-4f);
            }
        }
        GFX_EXPECT(rootCount > 0);
        GFX_EXPECT(rootTriangles < lod.originalTriangleCount / 2u);

        const DirectX::XMFLOAT3 camPos{ 0.0f, 0.0f, 3.0f };
        const float cotHalf = 2.1445f;
        const auto fineCut = ClusterLodBuilder::EvaluateCpuCut(lod, camPos, cotHalf, 0.05f, 1080.0f, 0.001f);
        const auto midCut = ClusterLodBuilder::EvaluateCpuCut(lod, camPos, cotHalf, 0.05f, 1080.0f, 8.0f);
        const auto coarseCut = ClusterLodBuilder::EvaluateCpuCut(lod, camPos, cotHalf, 0.05f, 1080.0f, 1e6f);

        GFX_EXPECT(!fineCut.empty());
        GFX_EXPECT(!midCut.empty());
        GFX_EXPECT(coarseCut.size() == rootCount);
        for (uint32_t cid : fineCut) {
            GFX_EXPECT(lod.clusters[cid].lodLevel == 0u);
        }
    }

    // 10. GPU A/B delta and speedup helpers
    {
        GFX_EXPECT(std::abs(ComputeReductionPercent(25.0, 100.0) - 75.0) < 1e-6);
        GFX_EXPECT(std::abs(ComputeSpeedupRatio(2.0, 8.0) - 4.0) < 1e-6);
        GFX_EXPECT(ComputeReductionPercent(10.0, 0.0) == 0.0);
        GFX_EXPECT(ComputeSpeedupRatio(0.0, 10.0) == 0.0);
        GFX_EXPECT(ComputeSpeedupRatio(10.0, 0.0) == 0.0);

        const GpuAbDelta delta = ComputeAbDelta(2.5, 10.0);
        GFX_EXPECT(std::abs(delta.reductionPercent - 75.0) < 1e-6);
        GFX_EXPECT(std::abs(delta.speedupRatio - 4.0) < 1e-6);
    }

    // 11. BuildGridInstances placement and bounding sphere checks
    {
        const GridLayoutResult g1 = BuildGridInstances(1, 1.5f, { 0.0f, 0.0f, 0.0f }, 1.0f);
        GFX_EXPECT(g1.gridSize == 1u);
        GFX_EXPECT(g1.instances.size() == 1u);
        GFX_EXPECT(std::abs(g1.boundsRadius - 1.0f) < 1e-5f);
        GFX_EXPECT(std::abs(g1.instances[0].world._41) < 1e-6f);
        GFX_EXPECT(std::abs(g1.instances[0].world._42) < 1e-6f);
        GFX_EXPECT(std::abs(g1.instances[0].world._43) < 1e-6f);

        const GridLayoutResult g4 = BuildGridInstances(4, 2.0f, { 0.0f, 0.0f, 0.0f }, 1.0f);
        GFX_EXPECT(g4.gridSize == 4u);
        GFX_EXPECT(g4.instances.size() == 16u);
        // step = 1.0 * 2.0 * 2.0 = 4.0 -> halfSpan = 0.5 * 3 * 4.0 = 6.0 -> centers at {-6, -2, +2, +6}
        GFX_EXPECT(std::abs(g4.instances.front().world._41 - (-6.0f)) < 1e-5f);
        GFX_EXPECT(std::abs(g4.instances.front().world._43 - (-6.0f)) < 1e-5f);
        GFX_EXPECT(std::abs(g4.instances.back().world._41 - 6.0f) < 1e-5f);
        GFX_EXPECT(std::abs(g4.instances.back().world._43 - 6.0f) < 1e-5f);
        for (const GpuInstanceData& inst : g4.instances) {
            const float dx = inst.worldBoundsSphere.x - g4.boundsCenter.x;
            const float dy = inst.worldBoundsSphere.y - g4.boundsCenter.y;
            const float dz = inst.worldBoundsSphere.z - g4.boundsCenter.z;
            const float dist = std::sqrt(dx * dx + dy * dy + dz * dz);
            GFX_EXPECT(dist + inst.worldBoundsSphere.w <= g4.boundsRadius + 1e-4f);
        }
    }

    // 12. Octahedral / Hemi-Octahedral round-trip & 8-Strip pack/unpack/union & procedural trees
    {
        const DirectX::XMFLOAT3 octDirs[] = {
            { 0.0f, 1.0f, 0.0f },
            { 0.0f, -1.0f, 0.0f },
            { 1.0f, 0.0f, 0.0f },
            { -1.0f, 0.0f, 0.0f },
            { 0.0f, 0.0f, 1.0f },
            { 0.0f, 0.0f, -1.0f },
            { 0.57735f, 0.57735f, 0.57735f },
            { -0.57735f, -0.57735f, 0.57735f },
            { 0.3f, -0.8f, -0.52f },
        };
        for (const auto& raw : octDirs) {
            const float len = std::sqrt(raw.x * raw.x + raw.y * raw.y + raw.z * raw.z);
            const DirectX::XMFLOAT3 d{ raw.x / len, raw.y / len, raw.z / len };
            const DirectX::XMFLOAT2 uv = OctahedralEncode(d);
            const DirectX::XMFLOAT3 back = OctahedralDecode(uv);
            const float err = std::abs(d.x - back.x) + std::abs(d.y - back.y) + std::abs(d.z - back.z);
            GFX_EXPECT(err < 1e-4f);
        }

        const DirectX::XMFLOAT3 hemiDirs[] = {
            { 0.0f, 1.0f, 0.0f },
            { 1.0f, 0.0f, 0.0f },
            { -1.0f, 0.0f, 0.0f },
            { 0.0f, 0.0f, 1.0f },
            { 0.0f, 0.0f, -1.0f },
            { 0.57735f, 0.57735f, 0.57735f },
            { -0.4f, 0.7f, 0.59f },
        };
        for (const auto& raw : hemiDirs) {
            const float len = std::sqrt(raw.x * raw.x + raw.y * raw.y + raw.z * raw.z);
            const DirectX::XMFLOAT3 d{ raw.x / len, raw.y / len, raw.z / len };
            const DirectX::XMFLOAT2 uv = HemiOctahedralEncode(d);
            const DirectX::XMFLOAT3 back = HemiOctahedralDecode(uv);
            const float err = std::abs(d.x - back.x) + std::abs(d.y - back.y) + std::abs(d.z - back.z);
            GFX_EXPECT(err < 1e-4f);
        }

        std::array<StripBounds4Bit, kImpostorStripCount> strips{};
        strips[0] = { 2, 13 };
        strips[1] = { kEmptyStripMinQ, kEmptyStripMaxQ };
        strips[2] = { 7, 8 };
        strips[3] = { 0, 15 };
        strips[4] = { 6, 9 };
        strips[5] = { 7, 7 };
        strips[6] = { kEmptyStripMinQ, kEmptyStripMaxQ };
        strips[7] = { 4, 10 };

        const Packed8Strips packed = Pack8Strips(strips);
        const auto unpacked = Unpack8Strips(packed);
        for (size_t i = 0; i < kImpostorStripCount; ++i) {
            GFX_EXPECT(unpacked[i].minQ == strips[i].minQ);
            GFX_EXPECT(unpacked[i].maxQ == strips[i].maxQ);
        }

        const StripBounds4Bit u1 = UnionStripBounds({ kEmptyStripMinQ, kEmptyStripMaxQ }, { 4, 9 });
        GFX_EXPECT(!u1.IsEmpty() && u1.minQ == 4 && u1.maxQ == 9);
        const StripBounds4Bit u2 = UnionStripBounds({ 3, 7 }, { 5, 12 });
        GFX_EXPECT(!u2.IsEmpty() && u2.minQ == 3 && u2.maxQ == 12);
        const StripBounds4Bit u3 = UnionStripBounds({ kEmptyStripMinQ, kEmptyStripMaxQ }, { kEmptyStripMinQ, kEmptyStripMaxQ });
        GFX_EXPECT(u3.IsEmpty());

        const ColoredMeshData palm = GenerateProceduralPalmTree();
        GFX_EXPECT(!palm.vertices.empty() && palm.indices.size() >= 300);
        for (uint32_t idx : palm.indices) GFX_EXPECT(idx < palm.vertices.size());

        const ColoredMeshData conifer = GenerateProceduralConiferTree();
        GFX_EXPECT(!conifer.vertices.empty() && conifer.indices.size() >= 300);
        for (uint32_t idx : conifer.indices) GFX_EXPECT(idx < conifer.vertices.size());
    }

    // 13. Shadow CSM split computation, texel snapping invariance, and procedural scene geometry
    {
        using namespace DirectX;

        const XMMATRIX proj = XMMatrixPerspectiveFovRH(XMConvertToRadians(50.0f), 16.0f / 9.0f, 0.1f, 100.0f);
        const XMMATRIX viewA = XMMatrixLookToRH(
            XMVectorSet(0.0f, 4.0f, 12.0f, 0.0f),
            XMVector3Normalize(XMVectorSet(0.0f, -0.3f, -1.0f, 0.0f)),
            XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f));
        const XMMATRIX viewB = XMMatrixLookToRH(
            XMVectorSet(1.37f, 3.57f, 14.81f, 0.0f),
            XMVector3Normalize(XMVectorSet(0.0f, -0.3f, -1.0f, 0.0f)),
            XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f));

        CsmComputeParams pUni{};
        XMStoreFloat4x4(&pUni.cameraView, viewA);
        XMStoreFloat4x4(&pUni.cameraProj, proj);
        pUni.cameraNear = 0.1f;
        pUni.cameraFar = 100.0f;
        pUni.maxShadowDistance = 60.0f;
        pUni.cascadeCount = 4;
        pUni.shadowMapResolution = 1024;
        pUni.enableTexelSnapping = true;

        // lambda = 0 -> uniform splits
        pUni.splitLambda = 0.0f;
        const auto cUni = ComputeCsmCascades(pUni);
        for (uint32_t i = 0; i < 4; ++i) {
            const float expectedFar = 0.1f + (60.0f - 0.1f) * (static_cast<float>(i + 1) / 4.0f);
            GFX_EXPECT(std::abs(cUni[i].splitFar - expectedFar) < 1e-3f);
            GFX_EXPECT(cUni[i].splitFar > cUni[i].splitNear);
            GFX_EXPECT(cUni[i].texelWorldSize > 0.0f);
            if (i > 0) {
                GFX_EXPECT(std::abs(cUni[i].splitNear - cUni[i - 1].splitFar) < 1e-4f);
            }
        }

        // lambda = 1 -> logarithmic splits
        CsmComputeParams pLog = pUni;
        pLog.splitLambda = 1.0f;
        const auto cLog = ComputeCsmCascades(pLog);
        for (uint32_t i = 0; i < 4; ++i) {
            const float expectedFar = 0.1f * std::pow(60.0f / 0.1f, static_cast<float>(i + 1) / 4.0f);
            GFX_EXPECT(std::abs(cLog[i].splitFar - expectedFar) < 1e-3f);
            GFX_EXPECT(cLog[i].splitFar > cLog[i].splitNear);
        }

        // Practical lambda = 0.65 -> texel phase invariance under camera translation
        CsmComputeParams pA = pUni;
        pA.splitLambda = 0.65f;
        CsmComputeParams pB = pA;
        XMStoreFloat4x4(&pB.cameraView, viewB);

        const auto cA = ComputeCsmCascades(pA);
        const auto cB = ComputeCsmCascades(pB);
        const XMVECTOR probe = XMVectorSet(0.0f, 0.0f, 0.0f, 1.0f);
        for (uint32_t i = 0; i < 4; ++i) {
            GFX_EXPECT(std::abs(cA[i].orthoWidth - cB[i].orthoWidth) < 1e-3f);
            const XMVECTOR ndcA = XMVector3TransformCoord(probe, XMLoadFloat4x4(&cA[i].lightViewProj));
            const XMVECTOR ndcB = XMVector3TransformCoord(probe, XMLoadFloat4x4(&cB[i].lightViewProj));
            const float texAX = (XMVectorGetX(ndcA) * 0.5f + 0.5f) * static_cast<float>(pA.shadowMapResolution);
            const float texAY = (0.5f - XMVectorGetY(ndcA) * 0.5f) * static_cast<float>(pA.shadowMapResolution);
            const float texBX = (XMVectorGetX(ndcB) * 0.5f + 0.5f) * static_cast<float>(pB.shadowMapResolution);
            const float texBY = (0.5f - XMVectorGetY(ndcB) * 0.5f) * static_cast<float>(pB.shadowMapResolution);
            const float dx = texBX - texAX;
            const float dy = texBY - texAY;
            GFX_EXPECT(std::abs(dx - std::round(dx)) < 5e-3f);
            GFX_EXPECT(std::abs(dy - std::round(dy)) < 5e-3f);
        }

        // Procedural scene, floating caster, and hero normalization/grounding
        const ShadowSceneMesh scene = GenerateShadowTestScene();
        GFX_EXPECT(!scene.vertices.empty());
        GFX_EXPECT(!scene.indices.empty() && (scene.indices.size() % 3 == 0));
        for (uint32_t idx : scene.indices) GFX_EXPECT(idx < scene.vertices.size());
        GFX_EXPECT(scene.boundsMax.x > scene.boundsMin.x);
        GFX_EXPECT(scene.boundsMax.y > scene.boundsMin.y);
        GFX_EXPECT(scene.boundsMax.z > scene.boundsMin.z);

        const ShadowSceneMesh caster = GenerateFloatingCasterMesh();
        GFX_EXPECT(!caster.vertices.empty());
        GFX_EXPECT(!caster.indices.empty() && (caster.indices.size() % 3 == 0));
        for (uint32_t idx : caster.indices) GFX_EXPECT(idx < caster.vertices.size());

        const MeshData ico = MeshLoader::GenerateIcosphere(4);
        const ShadowSceneMesh hero = BuildHeroMeshFromMeshData(ico, 2.6f, { 0.0f, 0.0f, 0.0f });
        GFX_EXPECT(hero.vertices.size() == ico.vertices.size());
        GFX_EXPECT(hero.indices.size() == ico.indices.size());
        GFX_EXPECT(std::abs(hero.boundsMin.y) < 1e-3f);
        GFX_EXPECT(hero.boundsMax.y > 2.0f && hero.boundsMax.y <= 2.61f);

        // EVSM4 exponent clamping (FP32 max 42.0, FP16 max 5.54, min 1.0)
        const EvsmExponents fp32High = ClampEvsmExponents(60.0f, 50.0f, EvsmFormat::Float32);
        GFX_EXPECT(std::abs(fp32High.positive - 42.0f) < 1e-5f);
        GFX_EXPECT(std::abs(fp32High.negative - 42.0f) < 1e-5f);
        const EvsmExponents fp32Low = ClampEvsmExponents(0.1f, -3.0f, EvsmFormat::Float32);
        GFX_EXPECT(std::abs(fp32Low.positive - 1.0f) < 1e-5f);
        GFX_EXPECT(std::abs(fp32Low.negative - 1.0f) < 1e-5f);
        const EvsmExponents fp16High = ClampEvsmExponents(40.0f, 10.0f, EvsmFormat::Float16);
        GFX_EXPECT(std::abs(fp16High.positive - 5.54f) < 1e-4f);
        GFX_EXPECT(std::abs(fp16High.negative - 5.54f) < 1e-4f);
        const EvsmExponents fp16Mid = ClampEvsmExponents(4.0f, 2.5f, EvsmFormat::Float16);
        GFX_EXPECT(std::abs(fp16Mid.positive - 4.0f) < 1e-5f);
        GFX_EXPECT(std::abs(fp16Mid.negative - 2.5f) < 1e-5f);

        // EVSM4 moment validity: finite, non-NaN/Inf, m2 == m1^2
        const float kDepthSamples[] = { 0.0f, 0.25f, 0.5f, 0.75f, 1.0f };
        for (float d : kDepthSamples) {
            const DirectX::XMFLOAT4 m32 = ComputeEvsm4Moments(d, { 40.0f, 5.0f });
            GFX_EXPECT(std::isfinite(m32.x) && std::isfinite(m32.y) && std::isfinite(m32.z) && std::isfinite(m32.w));
            GFX_EXPECT(std::abs(m32.y - m32.x * m32.x) <= std::max(1e-4f, m32.y * 1e-5f));
            GFX_EXPECT(std::abs(m32.w - m32.z * m32.z) <= std::max(1e-4f, m32.w * 1e-5f));

            const DirectX::XMFLOAT4 m16 = ComputeEvsm4Moments(d, fp16High);
            GFX_EXPECT(std::isfinite(m16.x) && std::isfinite(m16.y) && std::isfinite(m16.z) && std::isfinite(m16.w));
            GFX_EXPECT(m16.y < 65504.0f && m16.w < 65504.0f);
        }

        // EVSM4 Chebyshev evaluation: unoccluded == 1, occluded < 0.5, light bleed reduction monotonicity
        const EvsmExponents evsmExp{ 40.0f, 5.0f };
        const DirectX::XMFLOAT4 occMoments = ComputeEvsm4Moments(0.3f, evsmExp);
        GFX_EXPECT(std::abs(EvaluateEvsm4Shadow(occMoments, 0.25f, evsmExp, 0.0001f, 0.2f) - 1.0f) < 1e-4f);
        GFX_EXPECT(std::abs(EvaluateEvsm4Shadow(occMoments, 0.30f, evsmExp, 0.0001f, 0.2f) - 1.0f) < 1e-4f);
        const float occludedShadow = EvaluateEvsm4Shadow(occMoments, 0.65f, evsmExp, 0.0001f, 0.2f);
        GFX_EXPECT(occludedShadow >= 0.0f && occludedShadow < 0.5f);

        // Blended occluder + lit moment to produce an intermediate Chebyshev probability for LBR monotonicity
        const DirectX::XMFLOAT4 litMoments = ComputeEvsm4Moments(0.8f, evsmExp);
        const DirectX::XMFLOAT4 mixedMoments{
            0.5f * (occMoments.x + litMoments.x),
            0.5f * (occMoments.y + litMoments.y),
            0.5f * (occMoments.z + litMoments.z),
            0.5f * (occMoments.w + litMoments.w),
        };
        const float lbr0 = EvaluateEvsm4Shadow(mixedMoments, 0.70f, evsmExp, 0.0001f, 0.0f);
        const float lbr2 = EvaluateEvsm4Shadow(mixedMoments, 0.70f, evsmExp, 0.0001f, 0.2f);
        const float lbr5 = EvaluateEvsm4Shadow(mixedMoments, 0.70f, evsmExp, 0.0001f, 0.5f);
        GFX_EXPECT(lbr0 >= lbr2 - 1e-5f);
        GFX_EXPECT(lbr2 >= lbr5 - 1e-5f);
    }

    // 14. Virtual Shadow Maps (Clipmap VSM) math, page remap, and validation scene tests
    {
        using namespace DirectX;

        VsmClipmapParams pA{};
        pA.cameraPos = { 0.0f, 5.0f, 10.0f };
        pA.level0WorldSize = 16.0f;
        pA.levelCount = 4;

        VsmClipmapParams pB = pA;
        pB.cameraPos = { 3.73f, 5.0f, 14.19f };

        const auto lvA = ComputeVsmClipmaps(pA);
        const auto lvB = ComputeVsmClipmaps(pB);

        const XMVECTOR probe = XMVectorSet(1.25f, 0.5f, -2.5f, 1.0f);
        for (uint32_t lv = 0; lv < 4; ++lv) {
            const float expectedWorldSize = 16.0f * static_cast<float>(1u << lv);
            GFX_EXPECT(std::abs(lvA[lv].worldSize - expectedWorldSize) < 1e-4f);
            GFX_EXPECT(std::abs(lvA[lv].pageWorldSize - expectedWorldSize / static_cast<float>(kVsmVirtualPagesPerAxis)) < 1e-4f);
            GFX_EXPECT(std::abs(lvA[lv].texelWorldSize - expectedWorldSize / static_cast<float>(kVsmVirtualPagesPerAxis * kVsmPageSize)) < 1e-6f);
            if (lv > 0) {
                GFX_EXPECT(std::abs(lvA[lv].worldSize - lvA[lv - 1].worldSize * 2.0f) < 1e-4f);
            }

            // Page-unit snapping invariance: world probe shifts by exact integer virtual pages
            const XMVECTOR ndcA = XMVector3TransformCoord(probe, XMLoadFloat4x4(&lvA[lv].lightViewProj));
            const XMVECTOR ndcB = XMVector3TransformCoord(probe, XMLoadFloat4x4(&lvB[lv].lightViewProj));
            const float pageAX = (XMVectorGetX(ndcA) * 0.5f + 0.5f) * static_cast<float>(kVsmVirtualPagesPerAxis);
            const float pageAY = (0.5f - XMVectorGetY(ndcA) * 0.5f) * static_cast<float>(kVsmVirtualPagesPerAxis);
            const float pageBX = (XMVectorGetX(ndcB) * 0.5f + 0.5f) * static_cast<float>(kVsmVirtualPagesPerAxis);
            const float pageBY = (0.5f - XMVectorGetY(ndcB) * 0.5f) * static_cast<float>(kVsmVirtualPagesPerAxis);
            const float dpx = pageBX - pageAX;
            const float dpy = pageBY - pageAY;
            GFX_EXPECT(std::abs(dpx - std::round(dpx)) < 5e-3f);
            GFX_EXPECT(std::abs(dpy - std::round(dpy)) < 5e-3f);
        }

        // Verify 4 corners of virtual page (vx=5, vy=12) remap to exact corners of physical tile (px=3, py=7) in 16x16 pool
        const uint32_t vx = 5u, vy = 12u, px = 3u, py = 7u, poolPages = 16u;
        const float u0 = static_cast<float>(vx) / static_cast<float>(kVsmVirtualPagesPerAxis);
        const float u1 = static_cast<float>(vx + 1u) / static_cast<float>(kVsmVirtualPagesPerAxis);
        const float v0 = static_cast<float>(vy) / static_cast<float>(kVsmVirtualPagesPerAxis);
        const float v1 = static_cast<float>(vy + 1u) / static_cast<float>(kVsmVirtualPagesPerAxis);
        const XMFLOAT2 lightCorners[4] = {
            { u0 * 2.0f - 1.0f, 1.0f - v0 * 2.0f }, // TL
            { u1 * 2.0f - 1.0f, 1.0f - v0 * 2.0f }, // TR
            { u0 * 2.0f - 1.0f, 1.0f - v1 * 2.0f }, // BL
            { u1 * 2.0f - 1.0f, 1.0f - v1 * 2.0f }, // BR
        };
        const XMFLOAT2 expectedLocal[4] = {
            { -1.0f,  1.0f },
            {  1.0f,  1.0f },
            { -1.0f, -1.0f },
            {  1.0f, -1.0f },
        };
        const float pu0 = static_cast<float>(px) / static_cast<float>(poolPages);
        const float pu1 = static_cast<float>(px + 1u) / static_cast<float>(poolPages);
        const float pv0 = static_cast<float>(py) / static_cast<float>(poolPages);
        const float pv1 = static_cast<float>(py + 1u) / static_cast<float>(poolPages);
        const XMFLOAT2 expectedPool[4] = {
            { pu0 * 2.0f - 1.0f, 1.0f - pv0 * 2.0f },
            { pu1 * 2.0f - 1.0f, 1.0f - pv0 * 2.0f },
            { pu0 * 2.0f - 1.0f, 1.0f - pv1 * 2.0f },
            { pu1 * 2.0f - 1.0f, 1.0f - pv1 * 2.0f },
        };
        for (int i = 0; i < 4; ++i) {
            const XMFLOAT2 loc = ComputeVsmPageLocalNdc(lightCorners[i], vx, vy);
            GFX_EXPECT(std::abs(loc.x - expectedLocal[i].x) < 1e-4f);
            GFX_EXPECT(std::abs(loc.y - expectedLocal[i].y) < 1e-4f);
            const XMFLOAT2 pool = RemapVsmPageLocalToPoolNdc(loc, px, py, poolPages);
            GFX_EXPECT(std::abs(pool.x - expectedPool[i].x) < 1e-4f);
            GFX_EXPECT(std::abs(pool.y - expectedPool[i].y) < 1e-4f);
        }

        // Validation scene geometry & AABBs
        const MeshData ico = MeshLoader::GenerateIcosphere(4);
        VsmSceneData vsmScene = BuildVsmValidationScene(ico);
        GFX_EXPECT(!vsmScene.vertices.empty());
        GFX_EXPECT(!vsmScene.indices.empty() && (vsmScene.indices.size() % 3 == 0));
        GFX_EXPECT(vsmScene.objects.size() >= 10);
        GFX_EXPECT(vsmScene.heroObjectIndex < vsmScene.objects.size());
        GFX_EXPECT(vsmScene.floatingCasterObjectIndex < vsmScene.objects.size());
        GFX_EXPECT(vsmScene.dynamicCasterCount == kVsmMaxDynamicCasters);
        GFX_EXPECT(vsmScene.boundsMax.x > vsmScene.boundsMin.x);
        GFX_EXPECT(vsmScene.boundsMax.y > vsmScene.boundsMin.y);
        GFX_EXPECT(vsmScene.boundsMax.z > vsmScene.boundsMin.z);
        for (const VsmObjectGpu& obj : vsmScene.objects) {
            GFX_EXPECT(obj.indexCount > 0 && (obj.indexCount % 3 == 0));
            GFX_EXPECT(obj.startIndex + obj.indexCount <= vsmScene.indices.size());
            GFX_EXPECT(obj.baseVertex >= 0 && static_cast<size_t>(obj.baseVertex) < vsmScene.vertices.size());
            GFX_EXPECT(obj.aabbMax.x > obj.aabbMin.x);
            GFX_EXPECT(obj.aabbMax.y > obj.aabbMin.y);
            GFX_EXPECT(obj.aabbMax.z > obj.aabbMin.z);
            for (uint32_t k = 0; k < obj.indexCount; ++k) {
                const uint32_t relIdx = vsmScene.indices[obj.startIndex + k];
                GFX_EXPECT(static_cast<size_t>(obj.baseVertex) + relIdx < vsmScene.vertices.size());
            }
        }

        // Toroidal wrapping (positive, negative, 32-periodicity)
        GFX_EXPECT(VsmWrapPageCoord(0) == 0u);
        GFX_EXPECT(VsmWrapPageCoord(31) == 31u);
        GFX_EXPECT(VsmWrapPageCoord(32) == 0u);
        GFX_EXPECT(VsmWrapPageCoord(35) == 3u);
        GFX_EXPECT(VsmWrapPageCoord(-1) == 31u);
        GFX_EXPECT(VsmWrapPageCoord(-32) == 0u);
        GFX_EXPECT(VsmWrapPageCoord(-33) == 31u);
        for (int32_t c = -100; c <= 100; ++c) {
            const uint32_t w = VsmWrapPageCoord(c);
            GFX_EXPECT(w < kVsmVirtualPagesPerAxis);
            GFX_EXPECT(w == VsmWrapPageCoord(c + static_cast<int32_t>(kVsmVirtualPagesPerAxis)));
            GFX_EXPECT(w == VsmWrapPageCoord(c - static_cast<int32_t>(kVsmVirtualPagesPerAxis)));
        }

        // Scroll invalidation checks
        // 0 shift: nothing invalidated
        GFX_EXPECT(!IsVsmPageInvalidatedByScroll(-16, -16, -16, -16, 0u, 0u));
        GFX_EXPECT(!IsVsmPageInvalidatedByScroll(-16, -16, -16, -16, 16u, 16u));
        // +1 X shift from -16 to -15: wrapped column of -16 (16) is pushed out, others survive
        GFX_EXPECT(IsVsmPageInvalidatedByScroll(-16, -16, -15, -16, VsmWrapPageCoord(-16), 5u));
        GFX_EXPECT(!IsVsmPageInvalidatedByScroll(-16, -16, -15, -16, VsmWrapPageCoord(-15), 5u));
        // Diagonal shift (-1 X, +2 Y)
        GFX_EXPECT(IsVsmPageInvalidatedByScroll(0, 0, -1, 2, 31u, 10u));
        GFX_EXPECT(IsVsmPageInvalidatedByScroll(0, 0, -1, 2, 10u, 0u));
        GFX_EXPECT(IsVsmPageInvalidatedByScroll(0, 0, -1, 2, 10u, 1u));
        GFX_EXPECT(!IsVsmPageInvalidatedByScroll(0, 0, -1, 2, 10u, 2u));
        // Large jump >= 32 invalidates all slots
        GFX_EXPECT(IsVsmPageInvalidatedByScroll(-10, -10, 22, -10, 0u, 0u));
        GFX_EXPECT(IsVsmPageInvalidatedByScroll(-10, -10, 22, -10, 22u, 22u));

        // Dynamic casters 0 / 1 / 4 / 8 activation & prevAabb tracking
        const uint32_t kCounts[] = { 0u, 1u, 4u, 8u };
        for (uint32_t c : kCounts) {
            UpdateVsmDynamicCasters(vsmScene, 0.5f, c);
            uint32_t activeFound = 0u;
            for (uint32_t i = 0; i < vsmScene.dynamicCasterCount; ++i) {
                const VsmObjectGpu& dObj = vsmScene.objects[vsmScene.dynamicCasters[i].objectIndex];
                if (dObj.aabbMax.w >= 0.5f) {
                    ++activeFound;
                }
            }
            GFX_EXPECT(activeFound == c);
        }
        // Moving frame sets movedFlag = 1; stationary frame sets movedFlag = 0
        UpdateVsmDynamicCasters(vsmScene, 1.0f, 4u);
        const VsmObjectGpu& dyn0AfterMove = vsmScene.objects[vsmScene.dynamicCasters[0].objectIndex];
        const float movedMinX = dyn0AfterMove.aabbMin.x;
        GFX_EXPECT(dyn0AfterMove.prevAabbMax.w >= 0.5f);
        UpdateVsmDynamicCasters(vsmScene, 1.0f, 4u);
        const VsmObjectGpu& dyn0Stationary = vsmScene.objects[vsmScene.dynamicCasters[0].objectIndex];
        GFX_EXPECT(dyn0Stationary.prevAabbMax.w < 0.5f);
        GFX_EXPECT(std::abs(dyn0Stationary.prevAabbMin.x - movedMinX) < 1e-5f);
    }

    std::printf("[PASS] Unit tests completed.\n");
}

void RunShaderTests() {
    using namespace gfxbox;

    ShaderCompiler compiler;
    GFX_EXPECT(compiler.Initialize());

    struct ShaderTarget {
        const char* path;
        const char* entry;
        const char* profile;
    };

    const ShaderTarget kTargets[] = {
        { "hello_triangle/hello_triangle.hlsl", "VSMain", "vs_6_0" },
        { "hello_triangle/hello_triangle.hlsl", "PSMain", "ps_6_0" },
        { "meshlet/meshlet.hlsl", "ASMain", "as_6_5" },
        { "meshlet/meshlet.hlsl", "MSMain", "ms_6_5" },
        { "meshlet/meshlet.hlsl", "PSMain", "ps_6_5" },
        { "meshlet/frustum_lines.hlsl", "VSMain", "vs_6_0" },
        { "meshlet/frustum_lines.hlsl", "PSMain", "ps_6_0" },
        { "meshlet_lod/meshlet_lod_cull.hlsl", "CSMain", "cs_6_5" },
        { "meshlet_lod/meshlet_lod_cull.hlsl", "CSFinalizeIndirectArgs", "cs_6_5" },
        { "meshlet_lod/meshlet_lod_render.hlsl", "MSMain", "ms_6_5" },
        { "meshlet_lod/meshlet_lod_render.hlsl", "PSMain", "ps_6_5" },
        { "meshlet_lod/frustum_lines.hlsl", "VSMain", "vs_6_0" },
        { "meshlet_lod/frustum_lines.hlsl", "PSMain", "ps_6_0" },
        { "utils/traditional_mesh.hlsl", "VSMain", "vs_6_0" },
        { "utils/traditional_mesh.hlsl", "PSMain", "ps_6_0" },
        { "impostor/impostor_bake.hlsl", "VSMain", "vs_6_0" },
        { "impostor/impostor_bake.hlsl", "PSMain", "ps_6_0" },
        { "impostor/impostor_preprocess.hlsl", "CSDilation", "cs_6_0" },
        { "impostor/impostor_preprocess.hlsl", "CSExtract8Strips", "cs_6_0" },
        { "impostor/impostor_mesh.hlsl", "VSMain", "vs_6_0" },
        { "impostor/impostor_mesh.hlsl", "PSMain", "ps_6_0" },
        { "impostor/impostor_mesh.hlsl", "PSOverdraw", "ps_6_0" },
        { "impostor/impostor_card.hlsl", "VSMain", "vs_6_0" },
        { "impostor/impostor_card.hlsl", "PSMain", "ps_6_0" },
        { "impostor/impostor_card.hlsl", "PSMainDepthOut", "ps_6_0" },
        { "impostor/impostor_card.hlsl", "PSOverdraw", "ps_6_0" },
        { "impostor/impostor_card.hlsl", "PSDepthOnly", "ps_6_0" },
        { "impostor/impostor_overlay.hlsl", "VSMain", "vs_6_0" },
        { "impostor/impostor_overlay.hlsl", "PSAtlasPreview", "ps_6_0" },
        { "impostor/impostor_overlay.hlsl", "PSOverdrawResolve", "ps_6_0" },
        { "shadow_csm/shadow_csm_depth.hlsl", "VSMain", "vs_6_0" },
        { "shadow_csm/shadow_csm_main.hlsl", "VSMain", "vs_6_0" },
        { "shadow_csm/shadow_csm_main.hlsl", "PSMain", "ps_6_0" },
        { "shadow_csm/shadow_csm_overlay.hlsl", "VSMain", "vs_6_0" },
        { "shadow_csm/shadow_csm_overlay.hlsl", "PSCascadePreview", "ps_6_0" },
        { "shadow_csm/shadow_csm_evsm.hlsl", "CSConvertAndBlurH", "cs_6_0" },
        { "shadow_csm/shadow_csm_evsm.hlsl", "CSBlurV", "cs_6_0" },
        { "virtual_shadow_map/vsm_prepass.hlsl", "VSMain", "vs_6_0" },
        { "virtual_shadow_map/vsm_page_manage.hlsl", "CSBeginFrameCache", "cs_6_0" },
        { "virtual_shadow_map/vsm_page_manage.hlsl", "CSInvalidateDynamicPages", "cs_6_0" },
        { "virtual_shadow_map/vsm_page_manage.hlsl", "CSMarkPages", "cs_6_0" },
        { "virtual_shadow_map/vsm_page_manage.hlsl", "CSProcessCacheHits", "cs_6_0" },
        { "virtual_shadow_map/vsm_page_manage.hlsl", "CSGatherAvailableSlots", "cs_6_0" },
        { "virtual_shadow_map/vsm_page_manage.hlsl", "CSAllocateNewPages", "cs_6_0" },
        { "virtual_shadow_map/vsm_page_manage.hlsl", "CSBuildShadowDraws", "cs_6_0" },
        { "virtual_shadow_map/vsm_shadow_raster.hlsl", "VSClearTile", "vs_6_0" },
        { "virtual_shadow_map/vsm_shadow_raster.hlsl", "VSShadow", "vs_6_0" },
        { "virtual_shadow_map/vsm_main.hlsl", "VSMain", "vs_6_0" },
        { "virtual_shadow_map/vsm_main.hlsl", "PSMain", "ps_6_0" },
        { "virtual_shadow_map/vsm_overlay.hlsl", "VSMain", "vs_6_0" },
        { "virtual_shadow_map/vsm_overlay.hlsl", "PSPoolPreview", "ps_6_0" },
    };

    for (const auto& target : kTargets) {
        ShaderCompileDesc desc{};
        desc.sourcePath = target.path;
        desc.entryPoint = target.entry;
        desc.targetProfile = target.profile;
        const ShaderCompileResult res = compiler.CompileFromFile(desc);
        GFX_EXPECT(res.success);
        GFX_EXPECT(res.bytecode != nullptr && res.bytecode->GetBufferSize() > 0);
        if (res.success) {
            std::printf("[SHADER OK] %s (%s / %s, %zu bytes)\n",
                target.path, target.entry, target.profile,
                static_cast<size_t>(res.bytecode->GetBufferSize()));
        }
    }

    // Negative check: invalid HLSL must fail cleanly with diagnostic output.
    {
        ShaderCompileDesc badDesc{};
        badDesc.entryPoint = "VSMain";
        badDesc.targetProfile = "vs_6_0";
        const ShaderCompileResult badRes = compiler.CompileFromSource(
            "float4 VSMain() : SV_POSITION { return undefined_symbol; }",
            "invalid_test.hlsl",
            badDesc
        );
        GFX_EXPECT(!badRes.success);
        GFX_EXPECT(!badRes.errorMessage.empty());
    }

    std::printf("[PASS] Shader compilation tests completed.\n");
}

void VerifyPngFile(const std::filesystem::path& pngPath, bool expectNonUniform);

void RunD3D12RegressionTests() {
    using namespace gfxbox;

    Window window;
    GFX_EXPECT(window.Create(L"Gfxbox D3D12 Regression", 640, 360, false));

    GfxContext gfx;
    GfxContextOptions gfxOpts{};
    gfxOpts.enableDebugLayer = true;
    gfxOpts.strictD3D12 = true;
    GFX_EXPECT(gfx.Initialize(window.Handle(), window.Width(), window.Height(), gfxOpts));

    ImGuiLayer imgui;
    GFX_EXPECT(imgui.Initialize(window.Handle(), gfx, true));

    MeshletSample sample;
    GFX_EXPECT(sample.OnInit(gfx));

    const uint32_t kSubdivSequence[] = { 5, 2, 6, 1, 4 };
    FrameTimer timer;

    for (uint32_t idx = 0; idx < _countof(kSubdivSequence); ++idx) {
        window.PollEvents();
        timer.Tick();

        imgui.BeginFrame();
        if (idx > 0) {
            GFX_EXPECT(sample.SetIcosphereSubdivision(gfx, kSubdivSequence[idx]));
        }
        sample.OnGui(gfx);

        FrameContext frame{};
        GFX_EXPECT(gfx.BeginFrame(frame));
        frame.deltaSeconds = timer.DeltaSeconds();
        frame.elapsedSeconds = timer.ElapsedSeconds();
        frame.sampleFrameCount = idx;

        sample.OnUpdate(frame);
        sample.OnRender(gfx, frame);
        imgui.Render(frame.cmdList, frame.backBufferRtv);
        const bool useVsync = (idx % 2 == 1);
        GFX_EXPECT(gfx.EndFrame(useVsync));
    }

    // Exercise ResizeBuffers + ALLOW_TEARING flag consistency and post-resize Present.
    GFX_EXPECT(gfx.Resize(800, 450));
    sample.OnResize(gfx, 800, 450);
    {
        window.PollEvents();
        timer.Tick();
        imgui.BeginFrame();
        sample.OnGui(gfx);

        FrameContext frame{};
        GFX_EXPECT(gfx.BeginFrame(frame));
        frame.deltaSeconds = timer.DeltaSeconds();
        frame.elapsedSeconds = timer.ElapsedSeconds();
        frame.sampleFrameCount = _countof(kSubdivSequence);
        sample.OnUpdate(frame);
        sample.OnRender(gfx, frame);
        imgui.Render(frame.cmdList, frame.backBufferRtv);
        GFX_EXPECT(gfx.EndFrame(false));
    }

    // Exercise Meshlet <-> Traditional path switch and GpuPassProfiler readback.
    const std::filesystem::path tradShot = std::filesystem::path("artifacts") / "test_traditional_meshlet.png";
    sample.SetRenderPath(MeshletSample::RenderPath::Traditional);
    for (uint32_t i = 0; i < 4; ++i) {
        window.PollEvents();
        timer.Tick();
        imgui.BeginFrame();
        sample.OnGui(gfx);

        FrameContext frame{};
        GFX_EXPECT(gfx.BeginFrame(frame));
        frame.deltaSeconds = timer.DeltaSeconds();
        frame.elapsedSeconds = timer.ElapsedSeconds();
        frame.sampleFrameCount = 10 + i;
        sample.OnUpdate(frame);
        sample.OnRender(gfx, frame);
        imgui.Render(frame.cmdList, frame.backBufferRtv);
        std::string capErr;
        GFX_EXPECT(gfx.EndFrame(false, (i == 3) ? &tradShot : nullptr, &capErr));
    }
    GFX_EXPECT(sample.Profiler().IsPipelineStatsSupported());
    GFX_EXPECT(sample.Profiler().Metrics(0).valid);
    GFX_EXPECT(sample.Profiler().Metrics(0).iaPrimitives > 0);
    GFX_EXPECT(sample.Profiler().Metrics(0).cInvocations > 0);
    // Catch transposed-matrix / frustum-clipping regressions: a centered sphere retains ~50% front-facing tris.
    GFX_EXPECT(sample.Profiler().Metrics(0).cPrimitives > sample.Profiler().Metrics(0).iaPrimitives / 4u);
    VerifyPngFile(tradShot, true);

    // Exercise N x N grid instancing (4x4 = 16 instances) in both Traditional and Meshlet paths.
    {
        GFX_EXPECT(sample.SetGridConfig(gfx, 4u, 1.5f));
        GFX_EXPECT(sample.InstanceCount() == 16u);
        for (uint32_t i = 0; i < 4; ++i) {
            window.PollEvents();
            timer.Tick();
            imgui.BeginFrame();
            sample.OnGui(gfx);

            FrameContext frame{};
            GFX_EXPECT(gfx.BeginFrame(frame));
            frame.deltaSeconds = timer.DeltaSeconds();
            frame.elapsedSeconds = timer.ElapsedSeconds();
            frame.sampleFrameCount = 20 + i;
            sample.OnUpdate(frame);
            sample.OnRender(gfx, frame);
            imgui.Render(frame.cmdList, frame.backBufferRtv);
            GFX_EXPECT(gfx.EndFrame(false));
        }
        GFX_EXPECT(sample.Profiler().Metrics(0).valid);
        GFX_EXPECT(sample.Profiler().Metrics(0).iaPrimitives == static_cast<uint64_t>(sample.TotalTriangles()) * 16ull);
        GFX_EXPECT(sample.Profiler().Metrics(0).cPrimitives > 0);

        const std::filesystem::path gridShot = std::filesystem::path("artifacts") / "test_grid_meshlet.png";
        sample.SetRenderPath(MeshletSample::RenderPath::Meshlet);
        for (uint32_t i = 0; i < 4; ++i) {
            window.PollEvents();
            timer.Tick();
            imgui.BeginFrame();
            sample.OnGui(gfx);

            FrameContext frame{};
            GFX_EXPECT(gfx.BeginFrame(frame));
            frame.deltaSeconds = timer.DeltaSeconds();
            frame.elapsedSeconds = timer.ElapsedSeconds();
            frame.sampleFrameCount = 24 + i;
            sample.OnUpdate(frame);
            sample.OnRender(gfx, frame);
            imgui.Render(frame.cmdList, frame.backBufferRtv);
            std::string capErr;
            GFX_EXPECT(gfx.EndFrame(false, (i == 3) ? &gridShot : nullptr, &capErr));
        }
        GFX_EXPECT(sample.Profiler().Metrics(0).valid);
        VerifyPngFile(gridShot, true);
    }

    gfx.WaitForGpuIdle();
    sample.OnShutdown(gfx);

    // Exercise MeshletLodSample Cluster LOD <-> Traditional path switch and profiler readback.
    {
        MeshletLodSample lodSample;
        GFX_EXPECT(lodSample.OnInit(gfx));
        lodSample.OnResize(gfx, 800, 450);

        for (uint32_t i = 0; i < 4; ++i) {
            window.PollEvents();
            timer.Tick();
            imgui.BeginFrame();
            lodSample.OnGui(gfx);

            FrameContext frame{};
            GFX_EXPECT(gfx.BeginFrame(frame));
            frame.deltaSeconds = timer.DeltaSeconds();
            frame.elapsedSeconds = timer.ElapsedSeconds();
            frame.sampleFrameCount = i;
            lodSample.OnUpdate(frame);
            lodSample.OnRender(gfx, frame);
            imgui.Render(frame.cmdList, frame.backBufferRtv);
            GFX_EXPECT(gfx.EndFrame(false));
        }
        GFX_EXPECT(lodSample.Profiler().Metrics(1).valid);

        lodSample.SetRenderPath(MeshletLodSample::RenderPath::Traditional);
        for (uint32_t i = 0; i < 4; ++i) {
            window.PollEvents();
            timer.Tick();
            imgui.BeginFrame();
            lodSample.OnGui(gfx);

            FrameContext frame{};
            GFX_EXPECT(gfx.BeginFrame(frame));
            frame.deltaSeconds = timer.DeltaSeconds();
            frame.elapsedSeconds = timer.ElapsedSeconds();
            frame.sampleFrameCount = 4 + i;
            lodSample.OnUpdate(frame);
            lodSample.OnRender(gfx, frame);
            imgui.Render(frame.cmdList, frame.backBufferRtv);
            GFX_EXPECT(gfx.EndFrame(false));
        }
        GFX_EXPECT(lodSample.Profiler().Metrics(1).valid);
        GFX_EXPECT(lodSample.Profiler().Metrics(1).iaPrimitives == lodSample.OriginalTriangles());
        GFX_EXPECT(lodSample.Profiler().Metrics(1).cPrimitives > lodSample.Profiler().Metrics(1).iaPrimitives / 4u);

        // Exercise N x N grid instancing (4x4 = 16 instances) on MeshletLodSample.
        GFX_EXPECT(lodSample.SetGridConfig(gfx, 4u, 1.5f));
        GFX_EXPECT(lodSample.InstanceCount() == 16u);
        for (uint32_t i = 0; i < 4; ++i) {
            window.PollEvents();
            timer.Tick();
            imgui.BeginFrame();
            lodSample.OnGui(gfx);

            FrameContext frame{};
            GFX_EXPECT(gfx.BeginFrame(frame));
            frame.deltaSeconds = timer.DeltaSeconds();
            frame.elapsedSeconds = timer.ElapsedSeconds();
            frame.sampleFrameCount = 8 + i;
            lodSample.OnUpdate(frame);
            lodSample.OnRender(gfx, frame);
            imgui.Render(frame.cmdList, frame.backBufferRtv);
            GFX_EXPECT(gfx.EndFrame(false));
        }
        GFX_EXPECT(lodSample.Profiler().Metrics(1).valid);
        GFX_EXPECT(lodSample.Profiler().Metrics(1).iaPrimitives == static_cast<uint64_t>(lodSample.OriginalTriangles()) * 16ull);

        const std::filesystem::path gridLodShot = std::filesystem::path("artifacts") / "test_grid_meshlet_lod.png";
        lodSample.SetRenderPath(MeshletLodSample::RenderPath::ClusterLod);
        for (uint32_t i = 0; i < 4; ++i) {
            window.PollEvents();
            timer.Tick();
            imgui.BeginFrame();
            lodSample.OnGui(gfx);

            FrameContext frame{};
            GFX_EXPECT(gfx.BeginFrame(frame));
            frame.deltaSeconds = timer.DeltaSeconds();
            frame.elapsedSeconds = timer.ElapsedSeconds();
            frame.sampleFrameCount = 12 + i;
            lodSample.OnUpdate(frame);
            lodSample.OnRender(gfx, frame);
            imgui.Render(frame.cmdList, frame.backBufferRtv);
            std::string capErr;
            GFX_EXPECT(gfx.EndFrame(false, (i == 3) ? &gridLodShot : nullptr, &capErr));
        }
        GFX_EXPECT(lodSample.Profiler().Metrics(1).valid);
        VerifyPngFile(gridLodShot, true);

        gfx.WaitForGpuIdle();
        lodSample.OnShutdown(gfx);
    }

    // Exercise ImpostorSample: GPU bake, 8-Strip vs 1-Quad PSInvocations savings, overdraw, atlas preview, and grid.
    {
        ImpostorSample imp;
        GFX_EXPECT(imp.OnInit(gfx));
        imp.OnResize(gfx, 800, 450);

        auto renderImpFrames = [&](uint32_t count, const std::filesystem::path* shotPath = nullptr) {
            for (uint32_t i = 0; i < count; ++i) {
                window.PollEvents();
                timer.Tick();
                imgui.BeginFrame();
                imp.OnGui(gfx);

                FrameContext frame{};
                GFX_EXPECT(gfx.BeginFrame(frame));
                frame.deltaSeconds = timer.DeltaSeconds();
                frame.elapsedSeconds = timer.ElapsedSeconds();
                frame.sampleFrameCount = i;
                imp.OnUpdate(frame);
                imp.OnRender(gfx, frame);
                imgui.Render(frame.cmdList, frame.backBufferRtv);
                std::string capErr;
                const bool take = (shotPath != nullptr && i + 1 == count);
                GFX_EXPECT(gfx.EndFrame(false, take ? shotPath : nullptr, &capErr));
            }
        };

        // 1. Overdraw on 1 Quad (captures full empty-pixel fragment waste)
        const std::filesystem::path odQuadShot = std::filesystem::path("artifacts") / "test_impostor_overdraw_quad.png";
        imp.SetRenderPath(ImpostorSample::RenderPath::HemiOctahedral);
        imp.SetCardGeometryMode(ImpostorSample::CardGeomMode::Quad);
        imp.SetVizMode(ImpostorSample::VizMode::Overdraw);
        renderImpFrames(4, &odQuadShot);
        const uint64_t psQuad = imp.Profiler().Metrics(1).psInvocations;
        GFX_EXPECT(psQuad > 0);
        VerifyPngFile(odQuadShot, true);

        // 2. Overdraw on 8-Strip Silhouette (must execute significantly fewer PS invocations!)
        const std::filesystem::path odStripShot = std::filesystem::path("artifacts") / "test_impostor_overdraw_8strip.png";
        imp.SetCardGeometryMode(ImpostorSample::CardGeomMode::EightStrip);
        imp.SetVizMode(ImpostorSample::VizMode::Overdraw);
        renderImpFrames(4, &odStripShot);
        const uint64_t psStrip = imp.Profiler().Metrics(1).psInvocations;
        GFX_EXPECT(psStrip > 0);
        GFX_EXPECT(psStrip < psQuad);
        std::printf("[IMPOSTOR] Overdraw PSInvocations: 1-Quad=%llu vs 8-Strip=%llu (%.1f%% saved)\n",
            static_cast<unsigned long long>(psQuad),
            static_cast<unsigned long long>(psStrip),
            ComputeReductionPercent(static_cast<double>(psStrip), static_cast<double>(psQuad)));
        VerifyPngFile(odStripShot, true);

        // 3. 8-Strip Wireframe screenshot
        const std::filesystem::path wireShot = std::filesystem::path("artifacts") / "test_impostor_8strip_wire.png";
        imp.SetVizMode(ImpostorSample::VizMode::Wireframe);
        renderImpFrames(3, &wireShot);
        VerifyPngFile(wireShot, true);

        // 4. Atlas Preview with 8-Strip overlay
        const std::filesystem::path atlasShot = std::filesystem::path("artifacts") / "test_impostor_atlas.png";
        imp.SetVizMode(ImpostorSample::VizMode::AtlasPreview);
        imp.SetAtlasChannel(0);
        renderImpFrames(3, &atlasShot);
        VerifyPngFile(atlasShot, true);

        // 5. Full Octahedral + Depth Parallax + Shaded + 4x4 Forest Grid with Random Y Rotation
        imp.SetRenderPath(ImpostorSample::RenderPath::FullOctahedral);
        imp.SetBlendMode(ImpostorSample::BlendMode::ThreeFrameParallax);
        imp.SetVizMode(ImpostorSample::VizMode::Shaded);
        GFX_EXPECT(imp.SetGridConfig(gfx, 4u, 1.5f, true));
        renderImpFrames(3, nullptr);

        // 6. Original Mesh baseline
        imp.SetRenderPath(ImpostorSample::RenderPath::OriginalMesh);
        renderImpFrames(3, nullptr);

        gfx.WaitForGpuIdle();
        imp.OnShutdown(gfx);
    }

    // Exercise ShadowCsmSample: Hard/PCF/PCSS switches, preview overlay, resolution rebuilds, and resize.
    {
        ShadowCsmSample csm;
        GFX_EXPECT(csm.OnInit(gfx));
        csm.OnResize(gfx, 800, 450);

        auto renderCsmFrames = [&](uint32_t count, const std::filesystem::path* shotPath = nullptr) {
            for (uint32_t i = 0; i < count; ++i) {
                window.PollEvents();
                timer.Tick();
                imgui.BeginFrame();
                csm.OnGui(gfx);

                FrameContext frame{};
                GFX_EXPECT(gfx.BeginFrame(frame));
                frame.deltaSeconds = timer.DeltaSeconds();
                frame.elapsedSeconds = timer.ElapsedSeconds();
                frame.sampleFrameCount = i;
                csm.OnUpdate(frame);
                csm.OnRender(gfx, frame);
                imgui.Render(frame.cmdList, frame.backBufferRtv);
                std::string capErr;
                const bool take = (shotPath != nullptr && i + 1 == count);
                GFX_EXPECT(gfx.EndFrame(false, take ? shotPath : nullptr, &capErr));
            }
        };

        const std::filesystem::path pcssShot = std::filesystem::path("artifacts") / "test_shadow_csm_pcss.png";
        csm.SetFilterMethod(ShadowFilterMethod::Pcss);
        csm.SetVizMode(ShadowVizMode::Shaded);
        renderCsmFrames(4, &pcssShot);
        GFX_EXPECT(csm.Profiler().Metrics(0).valid);
        GFX_EXPECT(csm.Profiler().Metrics(2).valid);
        GFX_EXPECT(csm.Profiler().Metrics(0).iaPrimitives > 0);
        GFX_EXPECT(csm.Profiler().Metrics(2).iaPrimitives > 0);
        VerifyPngFile(pcssShot, true);

        csm.SetFilterMethod(ShadowFilterMethod::Pcf);
        renderCsmFrames(3, nullptr);
        csm.SetFilterMethod(ShadowFilterMethod::Hard);
        renderCsmFrames(3, nullptr);

        // EVSM4 FP32 (blur radius 0 and 4)
        const std::filesystem::path evsmFp32Shot = std::filesystem::path("artifacts") / "test_shadow_csm_evsm_fp32.png";
        csm.SetFilterMethod(ShadowFilterMethod::Evsm4);
        GFX_EXPECT(csm.SetEvsmFormat(gfx, EvsmFormat::Float32));
        GFX_EXPECT(csm.CurrentEvsmFormat() == EvsmFormat::Float32);
        csm.SetEvsmBlurRadius(0);
        GFX_EXPECT(csm.EvsmBlurRadius() == 0);
        renderCsmFrames(3, nullptr);
        GFX_EXPECT(csm.Profiler().Metrics(1).valid);
        GFX_EXPECT(csm.Profiler().Metrics(1).csInvocations > 0);

        csm.SetEvsmBlurRadius(4);
        GFX_EXPECT(csm.EvsmBlurRadius() == 4);
        renderCsmFrames(3, &evsmFp32Shot);
        GFX_EXPECT(csm.Profiler().Metrics(0).valid);
        GFX_EXPECT(csm.Profiler().Metrics(1).valid);
        GFX_EXPECT(csm.Profiler().Metrics(2).valid);
        VerifyPngFile(evsmFp32Shot, true);

        // EVSM4 FP16
        const std::filesystem::path evsmFp16Shot = std::filesystem::path("artifacts") / "test_shadow_csm_evsm_fp16.png";
        GFX_EXPECT(csm.SetEvsmFormat(gfx, EvsmFormat::Float16));
        GFX_EXPECT(csm.CurrentEvsmFormat() == EvsmFormat::Float16);
        renderCsmFrames(3, &evsmFp16Shot);
        GFX_EXPECT(csm.Profiler().Metrics(1).valid);
        GFX_EXPECT(csm.Profiler().Metrics(1).csInvocations > 0);
        VerifyPngFile(evsmFp16Shot, true);

        // Preview channels: Depth, EVSM Positive Moment, EVSM Variance
        const std::filesystem::path previewShot = std::filesystem::path("artifacts") / "test_shadow_csm_preview.png";
        csm.SetVizMode(ShadowVizMode::ShadowMapPreview);
        csm.SetPreviewChannel(ShadowPreviewChannel::Depth);
        renderCsmFrames(3, &previewShot);
        VerifyPngFile(previewShot, true);

        const std::filesystem::path previewPosShot = std::filesystem::path("artifacts") / "test_shadow_csm_preview_evsm_pos.png";
        csm.SetPreviewChannel(ShadowPreviewChannel::EvsmPositiveMoment);
        renderCsmFrames(3, &previewPosShot);
        VerifyPngFile(previewPosShot, true);

        const std::filesystem::path previewVarShot = std::filesystem::path("artifacts") / "test_shadow_csm_preview_evsm_var.png";
        csm.SetPreviewChannel(ShadowPreviewChannel::EvsmVariance);
        renderCsmFrames(3, &previewVarShot);
        VerifyPngFile(previewVarShot, true);

        // Resolution rebuilds while in EVSM4 + resize
        csm.SetPreviewChannel(ShadowPreviewChannel::Depth);
        csm.SetVizMode(ShadowVizMode::Shaded);
        csm.SetFilterMethod(ShadowFilterMethod::Evsm4);
        GFX_EXPECT(csm.SetShadowMapResolution(gfx, 512));
        GFX_EXPECT(csm.ShadowMapResolution() == 512u);
        renderCsmFrames(2, nullptr);

        GFX_EXPECT(csm.SetShadowMapResolution(gfx, 2048));
        GFX_EXPECT(csm.ShadowMapResolution() == 2048u);
        renderCsmFrames(2, nullptr);

        GFX_EXPECT(gfx.Resize(640, 360));
        csm.OnResize(gfx, 640, 360);
        GFX_EXPECT(csm.SetShadowMapResolution(gfx, 1024));
        GFX_EXPECT(csm.SetEvsmFormat(gfx, EvsmFormat::Float32));
        csm.SetFilterMethod(ShadowFilterMethod::Pcss);
        renderCsmFrames(2, nullptr);

        gfx.WaitForGpuIdle();
        csm.OnShutdown(gfx);
    }

    // Exercise VirtualShadowMapSample: persistent page cache, toroidal paging, dynamic dirty redraw,
    // CacheStatus viz, Eviction/Overflow (512 pool), filter modes, and resize.
    {
        VirtualShadowMapSample vsm;
        GFX_EXPECT(vsm.OnInit(gfx));
        vsm.OnResize(gfx, 800, 450);

        auto renderVsmFrames = [&](uint32_t count, const std::filesystem::path* shotPath = nullptr) {
            for (uint32_t i = 0; i < count; ++i) {
                window.PollEvents();
                timer.Tick();
                imgui.BeginFrame();
                vsm.OnGui(gfx);

                FrameContext frame{};
                GFX_EXPECT(gfx.BeginFrame(frame));
                frame.deltaSeconds = timer.DeltaSeconds();
                frame.elapsedSeconds = timer.ElapsedSeconds();
                frame.sampleFrameCount = i;
                vsm.OnUpdate(frame);
                vsm.OnRender(gfx, frame);
                imgui.Render(frame.cmdList, frame.backBufferRtv);
                std::string capErr;
                const bool take = (shotPath != nullptr && i + 1 == count);
                GFX_EXPECT(gfx.EndFrame(false, take ? shotPath : nullptr, &capErr));
            }
        };

        // 1. Static scene (DynamicCasters=0, Cache=ON): must settle at 100% cache hit & 0 indirect draws!
        const std::filesystem::path shadedShot = std::filesystem::path("artifacts") / "test_vsm_shaded.png";
        vsm.SetFilterMode(VsmFilterMode::Pcf3x3);
        vsm.SetVizMode(VsmVizMode::Shaded);
        vsm.SetEnablePageCache(true);
        vsm.SetDynamicCasterCount(0u);
        renderVsmFrames(6, &shadedShot);
        GFX_EXPECT(vsm.Profiler().Metrics(0).valid);
        GFX_EXPECT(vsm.Profiler().Metrics(1).valid);
        GFX_EXPECT(vsm.Profiler().Metrics(2).valid);
        GFX_EXPECT(vsm.Profiler().Metrics(3).valid);
        GFX_EXPECT(vsm.LastRequestedPages() > 0u);
        GFX_EXPECT(vsm.LastPoolUsedPages() > 0u);
        GFX_EXPECT(vsm.LastCacheHitPages() == vsm.LastRequestedPages());
        GFX_EXPECT(vsm.LastDirtyRedrawnPages() == 0u);
        GFX_EXPECT(vsm.LastNewlyAllocatedPages() == 0u);
        GFX_EXPECT(vsm.LastShadowDrawCount() == 0u);
        std::printf("[VSM] Static Cached: req=%u hit=%u dirty=%u new=%u draws=%u poolUsed=%u\n",
            vsm.LastRequestedPages(), vsm.LastCacheHitPages(), vsm.LastDirtyRedrawnPages(),
            vsm.LastNewlyAllocatedPages(), vsm.LastShadowDrawCount(), vsm.LastPoolUsedPages());
        VerifyPngFile(shadedShot, true);

        // 2. Uncached mode: 0 hits, all requested pages newly allocated & drawn
        vsm.SetEnablePageCache(false);
        renderVsmFrames(4, nullptr);
        GFX_EXPECT(vsm.LastCacheHitPages() == 0u);
        GFX_EXPECT(vsm.LastNewlyAllocatedPages() > 0u);
        GFX_EXPECT(vsm.LastShadowDrawCount() > 0u);
        std::printf("[VSM] Static Uncached: req=%u hit=%u new=%u draws=%u\n",
            vsm.LastRequestedPages(), vsm.LastCacheHitPages(),
            vsm.LastNewlyAllocatedPages(), vsm.LastShadowDrawCount());

        // 3. Cache=ON + InvalidateCache(): first frame after invalidate redraws; subsequent frame hits 100%
        vsm.SetEnablePageCache(true);
        vsm.InvalidateCache();
        renderVsmFrames(5, nullptr);
        GFX_EXPECT(vsm.LastCacheHitPages() == vsm.LastRequestedPages());

        // 4. Dynamic casters 1 / 4 / 8 in Cached mode with CacheStatus visualization
        vsm.SetPauseAnimation(false);
        const std::filesystem::path cacheStatusShot = std::filesystem::path("artifacts") / "test_vsm_cache_status.png";
        vsm.SetVizMode(VsmVizMode::CacheStatus);
        const uint32_t kDynCounts[] = { 1u, 4u, 8u };
        for (uint32_t dc : kDynCounts) {
            vsm.SetDynamicCasterCount(dc);
            renderVsmFrames(5, (dc == 4u) ? &cacheStatusShot : nullptr);
            std::printf("[VSM] Dynamic=%u Cached: req=%u hit=%u dirty=%u new=%u draws=%u\n",
                dc, vsm.LastRequestedPages(), vsm.LastCacheHitPages(),
                vsm.LastDirtyRedrawnPages(), vsm.LastNewlyAllocatedPages(), vsm.LastShadowDrawCount());
            GFX_EXPECT(vsm.LastRequestedPages() > 0u);
        }
        VerifyPngFile(cacheStatusShot, true);

        vsm.SetFilterMode(VsmFilterMode::Hard);
        renderVsmFrames(3, nullptr);
        vsm.SetFilterMode(VsmFilterMode::Pcf3x3);

        // 5. Other Viz modes
        vsm.SetVizMode(VsmVizMode::ShadowFactorOnly);
        renderVsmFrames(2, nullptr);

        const std::filesystem::path lvlShot = std::filesystem::path("artifacts") / "test_vsm_clipmap_level.png";
        vsm.SetVizMode(VsmVizMode::ClipmapLevel);
        renderVsmFrames(3, &lvlShot);
        VerifyPngFile(lvlShot, true);

        const std::filesystem::path gridShot = std::filesystem::path("artifacts") / "test_vsm_page_grid.png";
        vsm.SetVizMode(VsmVizMode::VirtualPageGrid);
        renderVsmFrames(3, &gridShot);
        VerifyPngFile(gridShot, true);

        const std::filesystem::path poolShot = std::filesystem::path("artifacts") / "test_vsm_pool_preview.png";
        vsm.SetVizMode(VsmVizMode::PhysicalPoolPreview);
        renderVsmFrames(3, &poolShot);
        VerifyPngFile(poolShot, true);

        // 6. Physical pool resize: 512 (16 pages -> tests eviction/overflow path cleanly), 1024, 2048
        vsm.SetVizMode(VsmVizMode::CacheStatus);
        GFX_EXPECT(vsm.SetPhysicalPoolResolution(gfx, 512u));
        GFX_EXPECT(vsm.PhysicalPoolResolution() == 512u);
        renderVsmFrames(4, nullptr);
        std::printf("[VSM] Pool 512 (16p): requested=%u, poolUsed=%u, evicted=%u, overflow=%u, draws=%u\n",
            vsm.LastRequestedPages(), vsm.LastPoolUsedPages(), vsm.LastEvictedPages(),
            vsm.LastOverflowPages(), vsm.LastShadowDrawCount());

        GFX_EXPECT(vsm.SetPhysicalPoolResolution(gfx, 1024u));
        GFX_EXPECT(vsm.PhysicalPoolResolution() == 1024u);
        renderVsmFrames(3, nullptr);

        GFX_EXPECT(vsm.SetPhysicalPoolResolution(gfx, 2048u));
        GFX_EXPECT(vsm.PhysicalPoolResolution() == 2048u);
        vsm.SetVizMode(VsmVizMode::Shaded);
        GFX_EXPECT(gfx.Resize(640, 360));
        vsm.OnResize(gfx, 640, 360);
        renderVsmFrames(2, nullptr);

        gfx.WaitForGpuIdle();
        vsm.OnShutdown(gfx);
    }

    imgui.Shutdown();

    const uint32_t errCount = gfx.Diagnostics().ErrorCount();
    const bool devRemoved = gfx.Diagnostics().HadDeviceRemoved();
    gfx.Shutdown();
    window.Destroy();

    const bool hasLiveObjects = D3D12Diagnostics::CheckLiveObjects();
    GFX_EXPECT(errCount == 0);
    GFX_EXPECT(!devRemoved);
    GFX_EXPECT(!hasLiveObjects);

    std::printf("[PASS] D3D12 dynamic subdiv rebuild regression test completed.\n");
}

void VerifyPngFile(const std::filesystem::path& pngPath, bool expectNonUniform) {
    using namespace gfxbox;

    std::error_code ec;
    GFX_EXPECT(std::filesystem::exists(pngPath, ec));
    GFX_EXPECT(std::filesystem::file_size(pngPath, ec) > 0);

    PngImage img{};
    std::string err;
    const bool loaded = ScreenCapture::LoadPngRgba(pngPath, img, &err);
    if (!loaded) {
        std::fprintf(stderr, "[FAIL] Failed to decode PNG '%s': %s\n",
            pngPath.string().c_str(), err.c_str());
        ++gFailures;
        return;
    }

    GFX_EXPECT(img.width > 0);
    GFX_EXPECT(img.height > 0);

    const PngUniformityStats stats = ScreenCapture::AnalyzeUniformity(img);
    std::printf("[PNG] %s: %ux%u, distinctRGB=%zu, R=[%u,%u], G=[%u,%u], B=[%u,%u]\n",
        pngPath.string().c_str(),
        stats.width,
        stats.height,
        stats.distinctRgbCount,
        stats.minR, stats.maxR,
        stats.minG, stats.maxG,
        stats.minB, stats.maxB);

    if (expectNonUniform) {
        GFX_EXPECT(!stats.isUniform);
        GFX_EXPECT(stats.distinctRgbCount >= 16);
    } else {
        GFX_EXPECT(stats.isUniform);
    }
}

} // namespace

int main(int argc, char** argv) {
    ComScope comScope;

    if (argc >= 3 && std::string_view(argv[1]) == "--suite") {
        const std::string_view suite = argv[2];
        if (suite == "unit") {
            RunUnitTests();
        } else if (suite == "shaders") {
            RunShaderTests();
        } else if (suite == "d3d12") {
            RunD3D12RegressionTests();
        } else {
            std::fprintf(stderr, "Unknown test suite '%s'.\n", argv[2]);
            return 2;
        }
    } else if (argc >= 3 && std::string_view(argv[1]) == "--verify-png") {
        bool expectNonUniform = false;
        for (int i = 3; i < argc; ++i) {
            if (std::string_view(argv[i]) == "--expect-non-uniform") {
                expectNonUniform = true;
            }
        }
        VerifyPngFile(std::filesystem::path(argv[2]), expectNonUniform);
    } else {
        std::fprintf(stderr,
            "Usage:\n"
            "  gfxbox_tests --suite <unit|shaders>\n"
            "  gfxbox_tests --verify-png <path> [--expect-non-uniform]\n");
        return 2;
    }

    return (gFailures == 0) ? 0 : 1;
}
