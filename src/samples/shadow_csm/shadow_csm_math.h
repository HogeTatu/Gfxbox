#pragma once

#include "utils/mesh_loader.h"

#include <DirectXMath.h>

#include <array>
#include <cstdint>
#include <vector>

namespace gfxbox {

inline constexpr uint32_t kShadowCsmMaxCascades = 4;

enum class ShadowFilterMethod : uint32_t {
    Hard = 0,
    Pcf = 1,
    Pcss = 2,
    Evsm4 = 3,
};

enum class EvsmFormat : uint32_t {
    Float32 = 0, // DXGI_FORMAT_R32G32B32A32_FLOAT
    Float16 = 1, // DXGI_FORMAT_R16G16B16A16_FLOAT
};

enum class ShadowPreviewChannel : uint32_t {
    Depth = 0,
    EvsmPositiveMoment = 1,
    EvsmVariance = 2,
};

struct EvsmExponents {
    float positive = 40.0f;
    float negative = 5.0f;
};

// Clamps exponents to [1.0, 42.0] for FP32 and [1.0, 5.54] for FP16 to prevent overflow.
EvsmExponents ClampEvsmExponents(float positive, float negative, EvsmFormat format);
DirectX::XMFLOAT4 ComputeEvsm4Moments(float depth, EvsmExponents exponents);
float EvaluateEvsm4Shadow(
    const DirectX::XMFLOAT4& moments,
    float receiverDepth,
    EvsmExponents exponents,
    float minVariance,
    float lightBleedReduction
);

enum class ShadowVizMode : uint32_t {
    Shaded = 0,
    ShadowFactorOnly = 1,
    CascadeIndex = 2,
    PenumbraWidth = 3,
    ShadowMapPreview = 4,
};

struct CascadeData {
    DirectX::XMFLOAT4X4 lightViewProj{};
    float splitNear = 0.0f;
    float splitFar = 0.0f;
    float texelWorldSize = 0.0f;
    float orthoWidth = 0.0f;
};

struct CsmComputeParams {
    DirectX::XMFLOAT4X4 cameraView{};
    DirectX::XMFLOAT4X4 cameraProj{};
    float cameraNear = 0.1f;
    float cameraFar = 100.0f;
    float maxShadowDistance = 60.0f;
    float splitLambda = 0.65f;
    uint32_t cascadeCount = 4;
    uint32_t shadowMapResolution = 1024;
    DirectX::XMFLOAT3 lightDirTowardLight{ 0.45f, 0.78f, 0.42f };
    DirectX::XMFLOAT3 sceneBoundsMin{ -25.0f, -1.0f, -25.0f };
    DirectX::XMFLOAT3 sceneBoundsMax{ 25.0f, 15.0f, 25.0f };
    bool enableTexelSnapping = true;
};

std::array<CascadeData, kShadowCsmMaxCascades> ComputeCsmCascades(const CsmComputeParams& params);

struct ShadowSceneVertex {
    DirectX::XMFLOAT3 position{};
    DirectX::XMFLOAT3 normal{};
    DirectX::XMFLOAT3 color{};
    uint32_t materialFlags = 0; // bit 0: procedural ground grid/checker
};

struct ShadowSceneMesh {
    std::vector<ShadowSceneVertex> vertices;
    std::vector<uint32_t> indices;
    DirectX::XMFLOAT3 boundsMin{};
    DirectX::XMFLOAT3 boundsMax{};
};

// Generates the procedural validation scene (ground, pillars, overhanging arch, stairs/ramp, thin fence).
ShadowSceneMesh GenerateShadowTestScene();

// Generates a composite floating caster centered around the origin for animated shadows.
ShadowSceneMesh GenerateFloatingCasterMesh();

// Normalizes a MeshData (e.g., Icosphere or external glTF/OBJ) to targetHeight and grounds its min.y onto baseCenter.y.
ShadowSceneMesh BuildHeroMeshFromMeshData(
    const MeshData& mesh,
    float targetHeight = 2.6f,
    DirectX::XMFLOAT3 baseCenter = { 0.0f, 0.0f, 0.0f }
);

} // namespace gfxbox
