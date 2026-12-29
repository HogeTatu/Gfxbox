#include "app/cli_options.h"
#include "app/sample_registry.h"
#include "core/d3d12_diagnostics.h"
#include "core/frame_timer.h"
#include "core/gfx_context.h"
#include "core/imgui_layer.h"
#include "core/screen_capture.h"
#include "core/shader_compiler.h"
#include "core/window.h"
#include "samples/meshlet/meshlet_builder.h"
#include "samples/meshlet/meshlet_sample.h"
#include "samples/meshlet_lod/cluster_lod_builder.h"
#include "samples/meshlet_lod/meshlet_lod_sample.h"
#include "samples/register_samples.h"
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
        GFX_EXPECT(registry.Find("does_not_exist") == nullptr);
        GFX_EXPECT(registry.Create("clear_color") != nullptr);
        GFX_EXPECT(registry.Create("hello_triangle") != nullptr);
        GFX_EXPECT(registry.Create("meshlet") != nullptr);
        GFX_EXPECT(registry.Create("meshlet_lod") != nullptr);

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
