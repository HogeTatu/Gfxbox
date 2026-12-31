#include "samples/shadow_csm/shadow_csm_math.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace gfxbox {

using namespace DirectX;

namespace {

void UpdateBounds(XMFLOAT3& bMin, XMFLOAT3& bMax, const XMFLOAT3& p) {
    bMin.x = std::min(bMin.x, p.x);
    bMin.y = std::min(bMin.y, p.y);
    bMin.z = std::min(bMin.z, p.z);
    bMax.x = std::max(bMax.x, p.x);
    bMax.y = std::max(bMax.y, p.y);
    bMax.z = std::max(bMax.z, p.z);
}

void FinalizeBounds(ShadowSceneMesh& mesh) {
    if (mesh.vertices.empty()) {
        mesh.boundsMin = { 0.0f, 0.0f, 0.0f };
        mesh.boundsMax = { 0.0f, 0.0f, 0.0f };
        return;
    }
    const float inf = std::numeric_limits<float>::max();
    XMFLOAT3 bMin{ inf, inf, inf };
    XMFLOAT3 bMax{ -inf, -inf, -inf };
    for (const ShadowSceneVertex& v : mesh.vertices) {
        UpdateBounds(bMin, bMax, v.position);
    }
    mesh.boundsMin = bMin;
    mesh.boundsMax = bMax;
}

void AppendQuad(
    ShadowSceneMesh& mesh,
    const XMFLOAT3& p0,
    const XMFLOAT3& p1,
    const XMFLOAT3& p2,
    const XMFLOAT3& p3,
    const XMFLOAT3& normal,
    const XMFLOAT3& color,
    uint32_t materialFlags = 0) {
    const uint32_t base = static_cast<uint32_t>(mesh.vertices.size());
    mesh.vertices.push_back({ p0, normal, color, materialFlags });
    mesh.vertices.push_back({ p1, normal, color, materialFlags });
    mesh.vertices.push_back({ p2, normal, color, materialFlags });
    mesh.vertices.push_back({ p3, normal, color, materialFlags });
    mesh.indices.push_back(base + 0u);
    mesh.indices.push_back(base + 1u);
    mesh.indices.push_back(base + 2u);
    mesh.indices.push_back(base + 0u);
    mesh.indices.push_back(base + 2u);
    mesh.indices.push_back(base + 3u);
}

void AppendBox(
    ShadowSceneMesh& mesh,
    const XMFLOAT3& bMin,
    const XMFLOAT3& bMax,
    const XMFLOAT3& color,
    uint32_t materialFlags = 0) {
    const float x0 = bMin.x, y0 = bMin.y, z0 = bMin.z;
    const float x1 = bMax.x, y1 = bMax.y, z1 = bMax.z;

    // +X
    AppendQuad(mesh, { x1, y0, z1 }, { x1, y0, z0 }, { x1, y1, z0 }, { x1, y1, z1 }, { 1, 0, 0 }, color, materialFlags);
    // -X
    AppendQuad(mesh, { x0, y0, z0 }, { x0, y0, z1 }, { x0, y1, z1 }, { x0, y1, z0 }, { -1, 0, 0 }, color, materialFlags);
    // +Y
    AppendQuad(mesh, { x0, y1, z1 }, { x1, y1, z1 }, { x1, y1, z0 }, { x0, y1, z0 }, { 0, 1, 0 }, color, materialFlags);
    // -Y
    AppendQuad(mesh, { x0, y0, z0 }, { x1, y0, z0 }, { x1, y0, z1 }, { x0, y0, z1 }, { 0, -1, 0 }, color, materialFlags);
    // +Z
    AppendQuad(mesh, { x0, y0, z1 }, { x1, y0, z1 }, { x1, y1, z1 }, { x0, y1, z1 }, { 0, 0, 1 }, color, materialFlags);
    // -Z
    AppendQuad(mesh, { x1, y0, z0 }, { x0, y0, z0 }, { x0, y1, z0 }, { x1, y1, z0 }, { 0, 0, -1 }, color, materialFlags);
}

// Appends a ramp wedge spanning [x0..x1], [z0..z1], rising from y0 at z=z0 to y1 at z=z1.
void AppendRampZ(
    ShadowSceneMesh& mesh,
    float x0, float x1,
    float y0, float y1,
    float z0, float z1,
    const XMFLOAT3& color) {
    const float dz = z1 - z0;
    const float dy = y1 - y0;
    const float nLen = std::sqrt(dy * dy + dz * dz);
    const XMFLOAT3 slopeNormal{ 0.0f, dz / nLen, -dy / nLen };

    // Sloped top (+Y/-Z facing)
    AppendQuad(
        mesh,
        { x0, y0, z0 },
        { x1, y0, z0 },
        { x1, y1, z1 },
        { x0, y1, z1 },
        slopeNormal,
        color);

    // Back vertical face (+Z)
    AppendQuad(
        mesh,
        { x0, y0, z1 },
        { x1, y0, z1 },
        { x1, y1, z1 },
        { x0, y1, z1 },
        { 0.0f, 0.0f, 1.0f },
        color);

    // Bottom (-Y)
    AppendQuad(
        mesh,
        { x0, y0, z0 },
        { x1, y0, z0 },
        { x1, y0, z1 },
        { x0, y0, z1 },
        { 0.0f, -1.0f, 0.0f },
        color);

    // Right side (+X): CCW triangle (x1,y0,z1), (x1,y0,z0), (x1,y1,z1)
    {
        const uint32_t base = static_cast<uint32_t>(mesh.vertices.size());
        const XMFLOAT3 n{ 1.0f, 0.0f, 0.0f };
        mesh.vertices.push_back({ { x1, y0, z1 }, n, color, 0u });
        mesh.vertices.push_back({ { x1, y0, z0 }, n, color, 0u });
        mesh.vertices.push_back({ { x1, y1, z1 }, n, color, 0u });
        mesh.indices.push_back(base + 0u);
        mesh.indices.push_back(base + 1u);
        mesh.indices.push_back(base + 2u);
    }

    // Left side (-X): CCW triangle (x0,y0,z0), (x0,y0,z1), (x0,y1,z1)
    {
        const uint32_t base = static_cast<uint32_t>(mesh.vertices.size());
        const XMFLOAT3 n{ -1.0f, 0.0f, 0.0f };
        mesh.vertices.push_back({ { x0, y0, z0 }, n, color, 0u });
        mesh.vertices.push_back({ { x0, y0, z1 }, n, color, 0u });
        mesh.vertices.push_back({ { x0, y1, z1 }, n, color, 0u });
        mesh.indices.push_back(base + 0u);
        mesh.indices.push_back(base + 1u);
        mesh.indices.push_back(base + 2u);
    }
}

} // namespace

std::array<CascadeData, kShadowCsmMaxCascades> ComputeCsmCascades(const CsmComputeParams& params) {
    std::array<CascadeData, kShadowCsmMaxCascades> result{};

    const uint32_t cascadeCount = std::clamp(params.cascadeCount, 1u, kShadowCsmMaxCascades);
    const uint32_t resolution = std::max(1u, params.shadowMapResolution);
    const float camNear = std::max(1e-4f, params.cameraNear);
    const float camFar = std::max(camNear + 0.1f, params.cameraFar);
    const float maxDist = std::clamp(params.maxShadowDistance, camNear + 0.1f, camFar);
    const float lambda = std::clamp(params.splitLambda, 0.0f, 1.0f);

    // 1. PSSM practical split scheme
    std::array<float, kShadowCsmMaxCascades + 1> splits{};
    splits[0] = camNear;
    const float ratio = maxDist / camNear;
    for (uint32_t i = 1; i < cascadeCount; ++i) {
        const float p = static_cast<float>(i) / static_cast<float>(cascadeCount);
        const float logSplit = camNear * std::pow(ratio, p);
        const float uniSplit = camNear + (maxDist - camNear) * p;
        splits[i] = uniSplit + (logSplit - uniSplit) * lambda;
    }
    splits[cascadeCount] = maxDist;

    // 2. Build world-origin-anchored light view matrix (RH, looking along -lightDirTowardLight)
    XMVECTOR lightDir = XMLoadFloat3(&params.lightDirTowardLight);
    if (XMVectorGetX(XMVector3LengthSq(lightDir)) < 1e-8f) {
        lightDir = XMVectorSet(0.45f, 0.78f, 0.42f, 0.0f);
    }
    lightDir = XMVector3Normalize(lightDir);
    const float absY = std::abs(XMVectorGetY(lightDir));
    const XMVECTOR worldUp = (absY > 0.99f)
        ? XMVectorSet(0.0f, 0.0f, 1.0f, 0.0f)
        : XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f);
    const XMMATRIX lightView = XMMatrixLookToRH(XMVectorZero(), -lightDir, worldUp);

    // Transform scene bounds into light view space for pancaking Z range
    const XMFLOAT3& sMin = params.sceneBoundsMin;
    const XMFLOAT3& sMax = params.sceneBoundsMax;
    float sceneMinZ = std::numeric_limits<float>::max();
    float sceneMaxZ = -std::numeric_limits<float>::max();
    for (int i = 0; i < 8; ++i) {
        const XMFLOAT3 corner{
            (i & 1) ? sMax.x : sMin.x,
            (i & 2) ? sMax.y : sMin.y,
            (i & 4) ? sMax.z : sMin.z,
        };
        const float z = XMVectorGetZ(XMVector3TransformCoord(XMLoadFloat3(&corner), lightView));
        sceneMinZ = std::min(sceneMinZ, z);
        sceneMaxZ = std::max(sceneMaxZ, z);
    }

    // 3. Extract full camera frustum corners in world space
    const XMMATRIX camView = XMLoadFloat4x4(&params.cameraView);
    const XMMATRIX camProj = XMLoadFloat4x4(&params.cameraProj);
    const XMMATRIX invCamVP = XMMatrixInverse(nullptr, XMMatrixMultiply(camView, camProj));

    constexpr std::array<XMFLOAT3, 8> kNdcCorners = {{
        { -1.0f, -1.0f, 0.0f },
        {  1.0f, -1.0f, 0.0f },
        {  1.0f,  1.0f, 0.0f },
        { -1.0f,  1.0f, 0.0f },
        { -1.0f, -1.0f, 1.0f },
        {  1.0f, -1.0f, 1.0f },
        {  1.0f,  1.0f, 1.0f },
        { -1.0f,  1.0f, 1.0f },
    }};

    std::array<XMVECTOR, 8> fullCorners{};
    for (size_t i = 0; i < 8; ++i) {
        fullCorners[i] = XMVector3TransformCoord(XMLoadFloat3(&kNdcCorners[i]), invCamVP);
    }

    // 4. Fit each active cascade using bounding sphere + optional texel snapping
    const float invCamRange = 1.0f / (camFar - camNear);
    for (uint32_t c = 0; c < cascadeCount; ++c) {
        const float tNear = (splits[c] - camNear) * invCamRange;
        const float tFar = (splits[c + 1] - camNear) * invCamRange;

        std::array<XMVECTOR, 8> subCorners{};
        XMVECTOR centerW = XMVectorZero();
        for (size_t i = 0; i < 4; ++i) {
            const XMVECTOR ray = fullCorners[i + 4] - fullCorners[i];
            subCorners[i] = fullCorners[i] + ray * tNear;
            subCorners[i + 4] = fullCorners[i] + ray * tFar;
            centerW += subCorners[i] + subCorners[i + 4];
        }
        centerW *= (1.0f / 8.0f);

        float radius = 0.0f;
        for (size_t i = 0; i < 8; ++i) {
            const float dist = XMVectorGetX(XMVector3Length(subCorners[i] - centerW));
            radius = std::max(radius, dist);
        }
        radius = std::max(0.25f, std::ceil(radius * 16.0f) / 16.0f);

        const float orthoWidth = 2.0f * radius;
        const float texelWorldSize = orthoWidth / static_cast<float>(resolution);

        XMFLOAT3 centerL{};
        XMStoreFloat3(&centerL, XMVector3TransformCoord(centerW, lightView));

        if (params.enableTexelSnapping) {
            centerL.x = std::floor(centerL.x / texelWorldSize + 0.5f) * texelWorldSize;
            centerL.y = std::floor(centerL.y / texelWorldSize + 0.5f) * texelWorldSize;
        }

        const float minX = centerL.x - radius;
        const float maxX = centerL.x + radius;
        const float minY = centerL.y - radius;
        const float maxY = centerL.y + radius;

        // Pancaking: pull near plane back to include entire scene bounds along the light ray.
        const float nearDist = -std::max(sceneMaxZ, centerL.z + radius) - 2.0f;
        float farDist = -std::min(sceneMinZ, centerL.z - radius) + 2.0f;
        farDist = std::max(farDist, nearDist + 1.0f);

        const XMMATRIX lightProj = XMMatrixOrthographicOffCenterRH(minX, maxX, minY, maxY, nearDist, farDist);
        const XMMATRIX lightVP = XMMatrixMultiply(lightView, lightProj);

        CascadeData data{};
        XMStoreFloat4x4(&data.lightViewProj, lightVP);
        data.splitNear = splits[c];
        data.splitFar = splits[c + 1];
        data.texelWorldSize = texelWorldSize;
        data.orthoWidth = orthoWidth;
        result[c] = data;
    }

    // Pad unused cascade slots with the last active cascade's data
    const CascadeData& last = result[cascadeCount - 1];
    for (uint32_t c = cascadeCount; c < kShadowCsmMaxCascades; ++c) {
        result[c] = last;
        result[c].splitNear = maxDist;
        result[c].splitFar = maxDist;
    }

    return result;
}

ShadowSceneMesh GenerateShadowTestScene() {
    ShadowSceneMesh mesh{};

    const XMFLOAT3 stone{ 0.72f, 0.70f, 0.66f };
    const XMFLOAT3 warmStone{ 0.78f, 0.71f, 0.62f };
    const XMFLOAT3 darkMetal{ 0.34f, 0.37f, 0.42f };
    const XMFLOAT3 groundCol{ 0.68f, 0.69f, 0.70f };
    const XMFLOAT3 plinthCol{ 0.56f, 0.57f, 0.60f };

    // Sealed ground slab [-24, 24] x [-0.5, 0.0] (single top face at y = 0 to avoid Z-fighting)
    {
        const float x0 = -24.0f, x1 = 24.0f;
        const float y0 = -0.5f, y1 = 0.0f;
        const float z0 = -24.0f, z1 = 24.0f;
        const XMFLOAT3 slabCol{ 0.30f, 0.31f, 0.33f };

        // +Y top face (procedural grid/checker)
        AppendQuad(mesh, { x0, y1, z1 }, { x1, y1, z1 }, { x1, y1, z0 }, { x0, y1, z0 }, { 0, 1, 0 }, groundCol, 1u);
        // -Y bottom face
        AppendQuad(mesh, { x0, y0, z0 }, { x1, y0, z0 }, { x1, y0, z1 }, { x0, y0, z1 }, { 0, -1, 0 }, slabCol, 0u);
        // +X
        AppendQuad(mesh, { x1, y0, z1 }, { x1, y0, z0 }, { x1, y1, z0 }, { x1, y1, z1 }, { 1, 0, 0 }, slabCol, 0u);
        // -X
        AppendQuad(mesh, { x0, y0, z0 }, { x0, y0, z1 }, { x0, y1, z1 }, { x0, y1, z0 }, { -1, 0, 0 }, slabCol, 0u);
        // +Z
        AppendQuad(mesh, { x0, y0, z1 }, { x1, y0, z1 }, { x1, y1, z1 }, { x0, y1, z1 }, { 0, 0, 1 }, slabCol, 0u);
        // -Z
        AppendQuad(mesh, { x1, y0, z0 }, { x0, y0, z0 }, { x0, y1, z0 }, { x1, y1, z0 }, { 0, 0, -1 }, slabCol, 0u);
    }

    // Low circular-ish pedestal ring under hero slot (keeps hero visually anchored at y = 0)
    AppendBox(mesh, { -1.8f, 0.0f, -1.8f }, { 1.8f, 0.02f, 1.8f }, plinthCol, 0u);

    // Overhanging arch (demonstrates contact hardening vs wide penumbra)
    AppendBox(mesh, { -4.6f, 0.0f, -6.2f }, { -3.6f, 4.4f, -5.2f }, warmStone);
    AppendBox(mesh, {  3.6f, 0.0f, -6.2f }, {  4.6f, 4.4f, -5.2f }, warmStone);
    AppendBox(mesh, { -5.0f, 3.6f, -6.5f }, {  5.0f, 4.5f, -4.9f }, warmStone);
    // Decorative corbels projecting forward from arch
    for (int i = -2; i <= 2; ++i) {
        const float cx = static_cast<float>(i) * 1.8f;
        AppendBox(mesh, { cx - 0.18f, 3.2f, -5.1f }, { cx + 0.18f, 3.6f, -4.3f }, stone);
    }

    // Grounded pillars around the courtyard & distant cascade zones
    struct Pillar { float x; float z; float halfW; float h; };
    const Pillar kPillars[] = {
        { -7.5f, -6.0f, 0.55f, 5.2f },
        {  8.0f, -5.5f, 0.65f, 6.0f },
        { -10.0f, 6.0f, 0.70f, 4.8f },
        {  9.5f,  7.5f, 0.60f, 5.5f },
        { -16.0f, -15.0f, 0.85f, 7.5f },
        {  16.5f, -14.0f, 0.90f, 8.2f },
        { -17.0f,  14.5f, 0.80f, 6.8f },
        {  16.0f,  15.0f, 0.80f, 6.5f },
    };
    for (const Pillar& p : kPillars) {
        AppendBox(mesh, { p.x - p.halfW, 0.0f, p.z - p.halfW }, { p.x + p.halfW, p.h, p.z + p.halfW }, stone);
        AppendBox(
            mesh,
            { p.x - p.halfW * 1.25f, p.h, p.z - p.halfW * 1.25f },
            { p.x + p.halfW * 1.25f, p.h + 0.35f, p.z + p.halfW * 1.25f },
            warmStone);
    }

    // Stepped stairs & sloped ramp (slope-scaled bias / shadow acne inspection)
    const int kStepCount = 7;
    const float stairX0 = 4.6f, stairX1 = 6.9f;
    const float stairZ0 = 0.8f;
    const float stepDepth = 0.65f;
    const float stepHeight = 0.32f;
    for (int s = 0; s < kStepCount; ++s) {
        const float zStart = stairZ0 + static_cast<float>(s) * stepDepth;
        const float topY = static_cast<float>(s + 1) * stepHeight;
        AppendBox(mesh, { stairX0, 0.0f, zStart }, { stairX1, topY, zStart + stepDepth }, stone);
    }
    // Sloped ramp beside stairs
    AppendRampZ(mesh, 7.2f, 9.6f, 0.0f, static_cast<float>(kStepCount) * stepHeight, stairZ0,
        stairZ0 + static_cast<float>(kStepCount) * stepDepth, warmStone);
    // Landing platform
    const float landZ = stairZ0 + static_cast<float>(kStepCount) * stepDepth;
    AppendBox(mesh, { stairX0, 0.0f, landZ }, { 9.6f, static_cast<float>(kStepCount) * stepHeight, landZ + 1.4f }, stone);

    // Thin vertical fence slats (shadow aliasing & texel snapping stress test)
    const int kSlatCount = 12;
    const float fenceStartX = -6.2f;
    const float fenceZ = 4.6f;
    const float fenceSpacing = 0.42f;
    for (int i = 0; i < kSlatCount; ++i) {
        const float x = fenceStartX + static_cast<float>(i) * fenceSpacing;
        AppendBox(mesh, { x - 0.045f, 0.0f, fenceZ - 0.045f }, { x + 0.045f, 2.35f, fenceZ + 0.045f }, darkMetal);
    }
    // Horizontal rails connecting slats
    const float fenceEndX = fenceStartX + static_cast<float>(kSlatCount - 1) * fenceSpacing;
    AppendBox(mesh, { fenceStartX - 0.1f, 0.55f, fenceZ - 0.03f }, { fenceEndX + 0.1f, 0.67f, fenceZ + 0.03f }, darkMetal);
    AppendBox(mesh, { fenceStartX - 0.1f, 1.85f, fenceZ - 0.03f }, { fenceEndX + 0.1f, 1.97f, fenceZ + 0.03f }, darkMetal);

    // Low wall behind left foreground to catch diagonal shadows
    AppendBox(mesh, { -12.0f, 0.0f, -1.5f }, { -8.5f, 2.2f, -0.9f }, warmStone);

    FinalizeBounds(mesh);
    return mesh;
}

ShadowSceneMesh GenerateFloatingCasterMesh() {
    ShadowSceneMesh mesh{};
    const XMFLOAT3 accent{ 0.88f, 0.52f, 0.24f };
    const XMFLOAT3 core{ 0.35f, 0.58f, 0.82f };

    // Intersecting 3-axis sculptural frame (~1.8m diameter) for distinctive moving shadows
    AppendBox(mesh, { -0.90f, -0.14f, -0.14f }, { 0.90f, 0.14f, 0.14f }, accent);
    AppendBox(mesh, { -0.14f, -0.75f, -0.14f }, { 0.14f, 0.75f, 0.14f }, accent);
    AppendBox(mesh, { -0.14f, -0.14f, -0.90f }, { 0.14f, 0.14f, 0.90f }, accent);
    AppendBox(mesh, { -0.36f, -0.36f, -0.36f }, { 0.36f, 0.36f, 0.36f }, core);

    FinalizeBounds(mesh);
    return mesh;
}

ShadowSceneMesh BuildHeroMeshFromMeshData(
    const MeshData& src,
    float targetHeight,
    XMFLOAT3 baseCenter) {
    ShadowSceneMesh out{};
    if (src.vertices.empty() || src.indices.empty()) {
        return out;
    }

    const float inf = std::numeric_limits<float>::max();
    XMFLOAT3 bMin{ inf, inf, inf };
    XMFLOAT3 bMax{ -inf, -inf, -inf };
    for (const MeshVertex& v : src.vertices) {
        UpdateBounds(bMin, bMax, v.position);
    }

    const float extentX = bMax.x - bMin.x;
    const float extentY = bMax.y - bMin.y;
    const float extentZ = bMax.z - bMin.z;
    const float maxExtent = std::max({ extentX, extentY, extentZ, 1e-4f });
    const float scale = std::max(0.05f, targetHeight) / maxExtent;

    const float centerX = 0.5f * (bMin.x + bMax.x);
    const float centerZ = 0.5f * (bMin.z + bMax.z);
    const XMFLOAT3 heroColor{ 0.78f, 0.80f, 0.84f };

    out.vertices.reserve(src.vertices.size());
    for (const MeshVertex& v : src.vertices) {
        ShadowSceneVertex dv{};
        dv.position = {
            baseCenter.x + (v.position.x - centerX) * scale,
            baseCenter.y + (v.position.y - bMin.y) * scale,
            baseCenter.z + (v.position.z - centerZ) * scale,
        };
        const XMVECTOR n = XMVector3Normalize(XMLoadFloat3(&v.normal));
        XMStoreFloat3(&dv.normal, n);
        dv.color = heroColor;
        dv.materialFlags = 0u;
        out.vertices.push_back(dv);
    }
    out.indices = src.indices;

    FinalizeBounds(out);
    return out;
}

EvsmExponents ClampEvsmExponents(float positive, float negative, EvsmFormat format) {
    const float maxExp = (format == EvsmFormat::Float16) ? 5.54f : 42.0f;
    return {
        std::clamp(positive, 1.0f, maxExp),
        std::clamp(negative, 1.0f, maxExp),
    };
}

XMFLOAT4 ComputeEvsm4Moments(float depth, EvsmExponents exponents) {
    const float w = 2.0f * std::clamp(depth, 0.0f, 1.0f) - 1.0f;
    const float pos = std::exp(exponents.positive * w);
    const float neg = -std::exp(-exponents.negative * w);
    return { pos, pos * pos, neg, neg * neg };
}

namespace {

float ChebyshevUpperBoundCpu(float mean, float meanSq, float t, float varFloor) {
    if (t <= mean) {
        return 1.0f;
    }
    const float variance = std::max(meanSq - mean * mean, varFloor);
    const float d = t - mean;
    return variance / (variance + d * d);
}

float ReduceLightBleedingCpu(float p, float bleed) {
    return std::clamp((p - bleed) / std::max(1e-5f, 1.0f - bleed), 0.0f, 1.0f);
}

} // namespace

float EvaluateEvsm4Shadow(
    const XMFLOAT4& moments,
    float receiverDepth,
    EvsmExponents exponents,
    float minVariance,
    float lightBleedReduction) {
    const float w = 2.0f * std::clamp(receiverDepth, 0.0f, 1.0f) - 1.0f;
    const float pos = std::exp(exponents.positive * w);
    const float neg = -std::exp(-exponents.negative * w);

    const float safeMinVar = std::max(minVariance, 0.0f);
    const float depthScalePos = safeMinVar * 0.01f * exponents.positive * pos;
    const float varFloorPos = depthScalePos * depthScalePos;

    const float depthScaleNeg = safeMinVar * 0.01f * exponents.negative * (-neg);
    const float varFloorNeg = depthScaleNeg * depthScaleNeg;

    const float pPos = ReduceLightBleedingCpu(
        ChebyshevUpperBoundCpu(moments.x, moments.y, pos, varFloorPos),
        lightBleedReduction);
    const float pNeg = ReduceLightBleedingCpu(
        ChebyshevUpperBoundCpu(moments.z, moments.w, neg, varFloorNeg),
        lightBleedReduction);

    return std::min(pPos, pNeg);
}

} // namespace gfxbox
