#include "samples/virtual_shadow_map/vsm_math.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace gfxbox {

using namespace DirectX;

namespace {

void ExpandBounds(XMFLOAT3& bMin, XMFLOAT3& bMax, const XMFLOAT3& p) {
    bMin.x = std::min(bMin.x, p.x);
    bMin.y = std::min(bMin.y, p.y);
    bMin.z = std::min(bMin.z, p.z);
    bMax.x = std::max(bMax.x, p.x);
    bMax.y = std::max(bMax.y, p.y);
    bMax.z = std::max(bMax.z, p.z);
}

struct ObjectBuilder {
    VsmSceneData& scene;
    uint32_t startIndex = 0;
    int32_t baseVertex = 0;
    XMFLOAT3 localMin{};
    XMFLOAT3 localMax{};
    XMFLOAT3 color{ 0.7f, 0.7f, 0.7f };
    float checkerFlag = 0.0f;
    float isDynamic = 0.0f;

    explicit ObjectBuilder(VsmSceneData& s, const XMFLOAT3& col, float checker = 0.0f, float dyn = 0.0f)
        : scene(s)
        , startIndex(static_cast<uint32_t>(s.indices.size()))
        , baseVertex(static_cast<int32_t>(s.vertices.size()))
        , localMin{ std::numeric_limits<float>::max(), std::numeric_limits<float>::max(), std::numeric_limits<float>::max() }
        , localMax{ -std::numeric_limits<float>::max(), -std::numeric_limits<float>::max(), -std::numeric_limits<float>::max() }
        , color(col)
        , checkerFlag(checker)
        , isDynamic(dyn) {}

    void AddQuad(
        const XMFLOAT3& p0,
        const XMFLOAT3& p1,
        const XMFLOAT3& p2,
        const XMFLOAT3& p3,
        const XMFLOAT3& normal,
        const XMFLOAT3& vertColor,
        uint32_t matFlags = 0u) {
        const uint32_t vBase = static_cast<uint32_t>(scene.vertices.size()) - static_cast<uint32_t>(baseVertex);
        scene.vertices.push_back({ p0, normal, vertColor, matFlags });
        scene.vertices.push_back({ p1, normal, vertColor, matFlags });
        scene.vertices.push_back({ p2, normal, vertColor, matFlags });
        scene.vertices.push_back({ p3, normal, vertColor, matFlags });
        ExpandBounds(localMin, localMax, p0);
        ExpandBounds(localMin, localMax, p1);
        ExpandBounds(localMin, localMax, p2);
        ExpandBounds(localMin, localMax, p3);
        scene.indices.push_back(vBase + 0u);
        scene.indices.push_back(vBase + 1u);
        scene.indices.push_back(vBase + 2u);
        scene.indices.push_back(vBase + 0u);
        scene.indices.push_back(vBase + 2u);
        scene.indices.push_back(vBase + 3u);
    }

    void AddBox(const XMFLOAT3& bMin, const XMFLOAT3& bMax, const XMFLOAT3& vertColor, uint32_t topMatFlags = 0u) {
        const float x0 = bMin.x, y0 = bMin.y, z0 = bMin.z;
        const float x1 = bMax.x, y1 = bMax.y, z1 = bMax.z;
        // +X
        AddQuad({ x1, y0, z1 }, { x1, y0, z0 }, { x1, y1, z0 }, { x1, y1, z1 }, { 1, 0, 0 }, vertColor, 0u);
        // -X
        AddQuad({ x0, y0, z0 }, { x0, y0, z1 }, { x0, y1, z1 }, { x0, y1, z0 }, { -1, 0, 0 }, vertColor, 0u);
        // +Y
        AddQuad({ x0, y1, z1 }, { x1, y1, z1 }, { x1, y1, z0 }, { x0, y1, z0 }, { 0, 1, 0 }, vertColor, topMatFlags);
        // -Y
        AddQuad({ x0, y0, z0 }, { x1, y0, z0 }, { x1, y0, z1 }, { x0, y0, z1 }, { 0, -1, 0 }, vertColor, 0u);
        // +Z
        AddQuad({ x0, y0, z1 }, { x1, y0, z1 }, { x1, y1, z1 }, { x0, y1, z1 }, { 0, 0, 1 }, vertColor, 0u);
        // -Z
        AddQuad({ x1, y0, z0 }, { x0, y0, z0 }, { x0, y1, z0 }, { x1, y1, z0 }, { 0, 0, -1 }, vertColor, 0u);
    }

    uint32_t Commit(FXMMATRIX world = XMMatrixIdentity(), float dynamicIndex = 0.0f) {
        VsmObjectGpu obj{};
        XMStoreFloat4x4(&obj.world, world);
        obj.aabbMin = { localMin.x, localMin.y, localMin.z, isDynamic };
        obj.aabbMax = { localMax.x, localMax.y, localMax.z, 1.0f };
        obj.prevAabbMin = { localMin.x, localMin.y, localMin.z, dynamicIndex };
        obj.prevAabbMax = { localMax.x, localMax.y, localMax.z, 0.0f };
        obj.color = { color.x, color.y, color.z, checkerFlag };
        obj.startIndex = startIndex;
        obj.indexCount = static_cast<uint32_t>(scene.indices.size()) - startIndex;
        obj.baseVertex = baseVertex;
        obj.pad0 = 0u;

        // Recompute world-space AABB if transform isn't identity, then sync prevAabb = currAabb
        UpdateVsmDynamicObjectTransform(obj, localMin, localMax, world);
        obj.aabbMin.w = isDynamic;
        obj.aabbMax.w = 1.0f;
        obj.prevAabbMin = { obj.aabbMin.x, obj.aabbMin.y, obj.aabbMin.z, dynamicIndex };
        obj.prevAabbMax = { obj.aabbMax.x, obj.aabbMax.y, obj.aabbMax.z, 0.0f };

        const uint32_t idx = static_cast<uint32_t>(scene.objects.size());
        scene.objects.push_back(obj);
        ExpandBounds(scene.boundsMin, scene.boundsMax, { obj.aabbMin.x, obj.aabbMin.y, obj.aabbMin.z });
        ExpandBounds(scene.boundsMin, scene.boundsMax, { obj.aabbMax.x, obj.aabbMax.y, obj.aabbMax.z });
        return idx;
    }
};

uint32_t AddBoxObject(
    VsmSceneData& scene,
    const XMFLOAT3& bMin,
    const XMFLOAT3& bMax,
    const XMFLOAT3& color,
    float checkerFlag = 0.0f,
    uint32_t topMatFlags = 0u) {
    ObjectBuilder b(scene, color, checkerFlag, 0.0f);
    b.AddBox(bMin, bMax, color, topMatFlags);
    return b.Commit();
}

void AddGate(
    VsmSceneData& scene,
    float cx,
    float cz,
    float halfSpan,
    float pillarW,
    float height,
    float depth,
    bool alongX,
    const XMFLOAT3& color) {
    const float hd = depth * 0.5f;
    const float lintelH = 0.75f;
    const float yBase = -0.02f;
    const float yPillarTop = height - lintelH;
    ObjectBuilder b(scene, color);
    if (alongX) {
        b.AddBox({ cx - halfSpan, yBase, cz - hd }, { cx - halfSpan + pillarW, yPillarTop, cz + hd }, color);
        b.AddBox({ cx + halfSpan - pillarW, yBase, cz - hd }, { cx + halfSpan, yPillarTop, cz + hd }, color);
        b.AddBox({ cx - halfSpan - 0.2f, yPillarTop, cz - hd - 0.12f }, { cx + halfSpan + 0.2f, height, cz + hd + 0.12f }, color);
    } else {
        b.AddBox({ cx - hd, yBase, cz - halfSpan }, { cx + hd, yPillarTop, cz - halfSpan + pillarW }, color);
        b.AddBox({ cx - hd, yBase, cz + halfSpan - pillarW }, { cx + hd, yPillarTop, cz + halfSpan }, color);
        b.AddBox({ cx - hd - 0.12f, yPillarTop, cz - halfSpan - 0.2f }, { cx + hd + 0.12f, height, cz + halfSpan + 0.2f }, color);
    }
    b.Commit();
}

uint32_t AddHeroObject(VsmSceneData& scene, const MeshData& heroMesh, float targetHeight, const XMFLOAT3& baseCenter) {
    const XMFLOAT3 heroColor{ 0.80f, 0.76f, 0.68f };
    ObjectBuilder b(scene, heroColor);
    if (heroMesh.vertices.empty() || heroMesh.indices.empty()) {
        b.AddBox({ baseCenter.x - 1.0f, baseCenter.y, baseCenter.z - 1.0f },
            { baseCenter.x + 1.0f, baseCenter.y + targetHeight, baseCenter.z + 1.0f }, heroColor);
        return b.Commit();
    }

    const float inf = std::numeric_limits<float>::max();
    XMFLOAT3 mMin{ inf, inf, inf };
    XMFLOAT3 mMax{ -inf, -inf, -inf };
    for (const MeshVertex& v : heroMesh.vertices) {
        ExpandBounds(mMin, mMax, v.position);
    }

    const float sizeY = std::max(1e-4f, mMax.y - mMin.y);
    const float maxXZ = std::max(mMax.x - mMin.x, mMax.z - mMin.z);
    const float sizeMax = std::max(sizeY, maxXZ);
    const float scale = (sizeMax > 1e-4f) ? (targetHeight / sizeMax) : 1.0f;
    const float cx = 0.5f * (mMin.x + mMax.x);
    const float cz = 0.5f * (mMin.z + mMax.z);

    for (const MeshVertex& v : heroMesh.vertices) {
        const XMFLOAT3 pos{
            baseCenter.x + (v.position.x - cx) * scale,
            baseCenter.y + (v.position.y - mMin.y) * scale,
            baseCenter.z + (v.position.z - cz) * scale,
        };
        XMVECTOR n = XMLoadFloat3(&v.normal);
        if (XMVectorGetX(XMVector3LengthSq(n)) < 1e-8f) {
            n = XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f);
        } else {
            n = XMVector3Normalize(n);
        }
        XMFLOAT3 nOut{};
        XMStoreFloat3(&nOut, n);
        scene.vertices.push_back({ pos, nOut, heroColor, 0u });
        ExpandBounds(b.localMin, b.localMax, pos);
    }

    for (uint32_t idx : heroMesh.indices) {
        scene.indices.push_back(idx);
    }

    return b.Commit();
}

} // namespace

bool IsVsmPageInvalidatedByScroll(
    int32_t prevOriginX,
    int32_t prevOriginY,
    int32_t currOriginX,
    int32_t currOriginY,
    uint32_t wrappedX,
    uint32_t wrappedY) {
    constexpr uint32_t kMask = kVsmVirtualPagesPerAxis - 1u;
    const uint32_t prevLocalX = (wrappedX - VsmWrapPageCoord(prevOriginX)) & kMask;
    const uint32_t prevLocalY = (wrappedY - VsmWrapPageCoord(prevOriginY)) & kMask;
    const int64_t prevWorldX = static_cast<int64_t>(prevOriginX) + static_cast<int64_t>(prevLocalX);
    const int64_t prevWorldY = static_cast<int64_t>(prevOriginY) + static_cast<int64_t>(prevLocalY);
    return prevWorldX < static_cast<int64_t>(currOriginX) ||
           prevWorldX >= static_cast<int64_t>(currOriginX) + static_cast<int64_t>(kVsmVirtualPagesPerAxis) ||
           prevWorldY < static_cast<int64_t>(currOriginY) ||
           prevWorldY >= static_cast<int64_t>(currOriginY) + static_cast<int64_t>(kVsmVirtualPagesPerAxis);
}

std::array<VsmClipmapLevel, kVsmMaxClipmapLevels> ComputeVsmClipmaps(const VsmClipmapParams& params) {
    std::array<VsmClipmapLevel, kVsmMaxClipmapLevels> levels{};

    const uint32_t levelCount = std::clamp(params.levelCount, 1u, kVsmMaxClipmapLevels);
    const float baseWorldSize = std::max(1.0f, params.level0WorldSize);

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

    // Project scene bounds into light view space to capture all occluders along the light ray.
    const XMFLOAT3& sMin = params.sceneBoundsMin;
    const XMFLOAT3& sMax = params.sceneBoundsMax;
    float sceneMinZ = std::numeric_limits<float>::max();
    float sceneMaxZ = -std::numeric_limits<float>::max();
    for (int i = 0; i < 8; ++i) {
        const XMFLOAT3 c{
            (i & 1) ? sMax.x : sMin.x,
            (i & 2) ? sMax.y : sMin.y,
            (i & 4) ? sMax.z : sMin.z,
        };
        const float z = XMVectorGetZ(XMVector3TransformCoord(XMLoadFloat3(&c), lightView));
        sceneMinZ = std::min(sceneMinZ, z);
        sceneMaxZ = std::max(sceneMaxZ, z);
    }

    XMFLOAT3 camL{};
    XMStoreFloat3(&camL, XMVector3TransformCoord(XMLoadFloat3(&params.cameraPos), lightView));

    constexpr float kVirtualRes = static_cast<float>(kVsmVirtualPagesPerAxis * kVsmPageSize);
    constexpr int32_t kHalfPages = static_cast<int32_t>(kVsmVirtualPagesPerAxis / 2);

    for (uint32_t lv = 0; lv < levelCount; ++lv) {
        const float worldSize = baseWorldSize * static_cast<float>(1u << lv);
        const float pageWorldSize = worldSize / static_cast<float>(kVsmVirtualPagesPerAxis);
        const float texelWorldSize = worldSize / kVirtualRes;

        const int32_t pageOriginX = static_cast<int32_t>(std::floor(camL.x / pageWorldSize + 0.5f)) - kHalfPages;
        const int32_t pageOriginY = static_cast<int32_t>(std::floor(camL.y / pageWorldSize + 0.5f)) - kHalfPages;

        const float minX = static_cast<float>(pageOriginX) * pageWorldSize;
        const float maxX = minX + worldSize;
        const float minY = static_cast<float>(pageOriginY) * pageWorldSize;
        const float maxY = minY + worldSize;

        // RH LookTo looks down -Z, so nearDist = -maxZ, farDist = -minZ.
        const float nearDist = -std::max(sceneMaxZ, camL.z + worldSize * 0.5f) - 4.0f;
        const float farDist = std::max(nearDist + 1.0f, -std::min(sceneMinZ, camL.z - worldSize * 0.5f) + 4.0f);
        const float orthoDepth = farDist - nearDist;

        const XMMATRIX lightProj = XMMatrixOrthographicOffCenterRH(minX, maxX, minY, maxY, nearDist, farDist);
        const XMMATRIX lightVP = XMMatrixMultiply(lightView, lightProj);

        VsmClipmapLevel out{};
        XMStoreFloat4x4(&out.lightViewProj, lightVP);
        XMStoreFloat4x4(&out.lightView, lightView);
        out.pageOriginX = pageOriginX;
        out.pageOriginY = pageOriginY;
        out.worldSize = worldSize;
        out.pageWorldSize = pageWorldSize;
        out.texelWorldSize = texelWorldSize;
        out.orthoDepth = orthoDepth;
        levels[lv] = out;
    }

    const VsmClipmapLevel& last = levels[levelCount - 1];
    for (uint32_t lv = levelCount; lv < kVsmMaxClipmapLevels; ++lv) {
        levels[lv] = last;
    }

    return levels;
}

XMFLOAT2 ComputeVsmPageLocalNdc(XMFLOAT2 lightNdc, uint32_t virtualPageX, uint32_t virtualPageY) {
    constexpr float kPages = static_cast<float>(kVsmVirtualPagesPerAxis);
    const float localX = lightNdc.x * kPages + kPages - (2.0f * static_cast<float>(virtualPageX) + 1.0f);
    const float localY = lightNdc.y * kPages - kPages + (2.0f * static_cast<float>(virtualPageY) + 1.0f);
    return { localX, localY };
}

XMFLOAT2 RemapVsmPageLocalToPoolNdc(
    XMFLOAT2 localNdc,
    uint32_t physPageX,
    uint32_t physPageY,
    uint32_t poolPagesPerAxis) {
    const float p = static_cast<float>(std::max(1u, poolPagesPerAxis));
    const float poolX = -1.0f + (2.0f * static_cast<float>(physPageX) + 1.0f + localNdc.x) / p;
    const float poolY = 1.0f - (2.0f * static_cast<float>(physPageY) + 1.0f - localNdc.y) / p;
    return { poolX, poolY };
}

void UpdateVsmDynamicObjectTransform(
    VsmObjectGpu& obj,
    const XMFLOAT3& localMin,
    const XMFLOAT3& localMax,
    FXMMATRIX world) {
    const float prevMinX = obj.aabbMin.x;
    const float prevMinY = obj.aabbMin.y;
    const float prevMinZ = obj.aabbMin.z;
    const float prevMaxX = obj.aabbMax.x;
    const float prevMaxY = obj.aabbMax.y;
    const float prevMaxZ = obj.aabbMax.z;

    obj.prevAabbMin = { prevMinX, prevMinY, prevMinZ, obj.prevAabbMin.w };
    obj.prevAabbMax = { prevMaxX, prevMaxY, prevMaxZ, 0.0f };

    XMStoreFloat4x4(&obj.world, world);

    const float inf = std::numeric_limits<float>::max();
    XMFLOAT3 wMin{ inf, inf, inf };
    XMFLOAT3 wMax{ -inf, -inf, -inf };
    for (int i = 0; i < 8; ++i) {
        const XMFLOAT3 c{
            (i & 1) ? localMax.x : localMin.x,
            (i & 2) ? localMax.y : localMin.y,
            (i & 4) ? localMax.z : localMin.z,
        };
        XMFLOAT3 wc{};
        XMStoreFloat3(&wc, XMVector3TransformCoord(XMLoadFloat3(&c), world));
        ExpandBounds(wMin, wMax, wc);
    }

    constexpr float kMoveEps = 1e-5f;
    const bool moved =
        std::abs(wMin.x - prevMinX) > kMoveEps ||
        std::abs(wMin.y - prevMinY) > kMoveEps ||
        std::abs(wMin.z - prevMinZ) > kMoveEps ||
        std::abs(wMax.x - prevMaxX) > kMoveEps ||
        std::abs(wMax.y - prevMaxY) > kMoveEps ||
        std::abs(wMax.z - prevMaxZ) > kMoveEps;

    obj.aabbMin = { wMin.x, wMin.y, wMin.z, obj.aabbMin.w };
    obj.aabbMax = { wMax.x, wMax.y, wMax.z, obj.aabbMax.w };
    obj.prevAabbMax.w = moved ? 1.0f : 0.0f;
}

void UpdateVsmDynamicCasters(VsmSceneData& scene, float animationTime, uint32_t activeCount) {
    const uint32_t count = std::min<uint32_t>(scene.dynamicCasterCount, kVsmMaxDynamicCasters);
    for (uint32_t i = 0; i < count; ++i) {
        const VsmDynamicCasterInfo& info = scene.dynamicCasters[i];
        if (info.objectIndex >= scene.objects.size()) {
            continue;
        }
        VsmObjectGpu& obj = scene.objects[info.objectIndex];
        const bool active = (i < activeCount);
        obj.aabbMax.w = active ? 1.0f : 0.0f;
        if (active) {
            const float angle = animationTime * info.angularSpeed + info.phaseOffset;
            const float cx = info.centerX + std::cos(angle) * info.orbitRadius;
            const float cz = info.centerZ + std::sin(angle) * info.orbitRadius;
            const float cy = info.baseHeight + std::sin(animationTime * info.bobSpeed + info.phaseOffset) * info.bobAmplitude;
            const XMMATRIX world = XMMatrixRotationY(angle * 1.5f) * XMMatrixTranslation(cx, cy, cz);
            UpdateVsmDynamicObjectTransform(obj, info.localMin, info.localMax, world);
        } else {
            obj.prevAabbMax.w = 0.0f;
        }
    }
}

VsmSceneData BuildVsmValidationScene(const MeshData& heroMesh) {
    VsmSceneData scene{};
    const float inf = std::numeric_limits<float>::max();
    scene.boundsMin = { inf, inf, inf };
    scene.boundsMax = { -inf, -inf, -inf };

    const XMFLOAT3 groundCol{ 0.68f, 0.70f, 0.72f };
    const XMFLOAT3 stone{ 0.74f, 0.72f, 0.68f };
    const XMFLOAT3 warmStone{ 0.79f, 0.71f, 0.61f };
    const XMFLOAT3 coolStone{ 0.60f, 0.64f, 0.70f };
    const XMFLOAT3 terracotta{ 0.74f, 0.48f, 0.39f };
    const XMFLOAT3 darkMetal{ 0.30f, 0.33f, 0.38f };
    const XMFLOAT3 plinthCol{ 0.54f, 0.56f, 0.60f };

    // 1. Sealed ground slab [-50, 50] x [-0.5, 0.0] x [-50, 50] (checker on top face)
    AddBoxObject(scene, { -50.0f, -0.5f, -50.0f }, { 50.0f, 0.0f, 50.0f }, groundCol, 1.0f, 1u);

    // 2. Hero pedestal + Central hero mesh (grounded on pedestal y = 0.25)
    AddBoxObject(scene, { -2.2f, -0.02f, -2.2f }, { 2.2f, 0.25f, 2.2f }, plinthCol);
    scene.heroObjectIndex = AddHeroObject(scene, heroMesh, 3.0f, { 0.0f, 0.25f, 0.0f });

    // 3. Dynamic floating casters (up to kVsmMaxDynamicCasters = 8 with varied orbits)
    {
        struct DynamicSpec {
            float orbitRadius;
            float baseHeight;
            float bobAmp;
            float angularSpeed;
            float bobSpeed;
            float phaseOffset;
            float centerX;
            float centerZ;
            float scale;
            XMFLOAT3 primaryColor;
        };
        const DynamicSpec kDynSpecs[kVsmMaxDynamicCasters] = {
            { 3.8f, 5.0f, 0.65f,  0.65f, 1.40f, 0.00f,  0.0f,  0.0f, 1.00f, terracotta },
            { 7.2f, 4.4f, 0.55f, -0.52f, 1.15f, 1.10f,  0.0f, -1.0f, 0.85f, { 0.85f, 0.58f, 0.28f } },
            { 5.6f, 6.2f, 0.70f,  0.48f, 0.95f, 2.25f, -3.5f, -2.5f, 0.78f, { 0.42f, 0.66f, 0.78f } },
            { 6.4f, 3.8f, 0.45f, -0.72f, 1.55f, 3.40f,  4.0f,  1.5f, 0.72f, { 0.66f, 0.52f, 0.74f } },
            { 11.5f, 5.8f, 0.85f, 0.36f, 1.05f, 0.65f,  0.0f, -4.0f, 0.92f, { 0.52f, 0.72f, 0.46f } },
            { 9.5f, 4.6f, 0.60f, -0.44f, 1.30f, 1.85f, -8.0f,  3.5f, 0.80f, { 0.82f, 0.68f, 0.38f } },
            { 10.2f, 5.2f, 0.75f, 0.40f, 0.90f, 4.10f,  8.5f, -4.5f, 0.82f, { 0.78f, 0.44f, 0.48f } },
            { 14.0f, 6.8f, 0.95f,-0.30f, 0.85f, 5.20f,  0.0f,  4.5f, 1.05f, { 0.44f, 0.62f, 0.68f } },
        };

        scene.dynamicCasterCount = kVsmMaxDynamicCasters;
        for (uint32_t i = 0; i < kVsmMaxDynamicCasters; ++i) {
            const DynamicSpec& sp = kDynSpecs[i];
            const float s = sp.scale;
            ObjectBuilder b(scene, sp.primaryColor, 0.0f, 1.0f);
            b.AddBox({ -1.35f * s, -0.18f * s, -0.25f * s }, { 1.35f * s, 0.18f * s, 0.25f * s }, sp.primaryColor);
            b.AddBox({ -0.25f * s, -0.18f * s, -1.35f * s }, { 0.25f * s, 0.18f * s, 1.35f * s }, sp.primaryColor);
            b.AddBox({ -0.45f * s, -0.35f * s, -0.45f * s }, { 0.45f * s, 0.35f * s, 0.45f * s }, darkMetal);

            const float angle = sp.phaseOffset;
            const float cx = sp.centerX + std::cos(angle) * sp.orbitRadius;
            const float cz = sp.centerZ + std::sin(angle) * sp.orbitRadius;
            const float cy = sp.baseHeight + std::sin(sp.phaseOffset) * sp.bobAmp;
            const XMMATRIX initWorld = XMMatrixRotationY(angle * 1.5f) * XMMatrixTranslation(cx, cy, cz);

            VsmDynamicCasterInfo info{};
            info.localMin = b.localMin;
            info.localMax = b.localMax;
            info.orbitRadius = sp.orbitRadius;
            info.baseHeight = sp.baseHeight;
            info.bobAmplitude = sp.bobAmp;
            info.angularSpeed = sp.angularSpeed;
            info.bobSpeed = sp.bobSpeed;
            info.phaseOffset = sp.phaseOffset;
            info.centerX = sp.centerX;
            info.centerZ = sp.centerZ;
            info.objectIndex = b.Commit(initWorld, static_cast<float>(i));
            scene.dynamicCasters[i] = info;
        }

        scene.floatingCasterObjectIndex = scene.dynamicCasters[0].objectIndex;
        scene.floatingCasterLocalMin = scene.dynamicCasters[0].localMin;
        scene.floatingCasterLocalMax = scene.dynamicCasters[0].localMax;
    }

    // 4. Near-field pillars around hero plaza
    const XMFLOAT3 nearPillars[] = {
        { -6.5f, 0.0f, -6.5f },
        {  6.5f, 0.0f, -6.5f },
        { -6.5f, 0.0f,  6.5f },
        {  6.5f, 0.0f,  6.5f },
        { -10.5f, 0.0f, -2.5f },
        {  10.5f, 0.0f, -2.5f },
    };
    for (size_t i = 0; i < _countof(nearPillars); ++i) {
        const XMFLOAT3& p = nearPillars[i];
        const float h = 4.6f + 0.8f * static_cast<float>(i % 3);
        ObjectBuilder b(scene, (i % 2 == 0) ? stone : warmStone);
        b.AddBox({ p.x - 0.65f, -0.02f, p.z - 0.65f }, { p.x + 0.65f, 0.45f, p.z + 0.65f }, plinthCol);
        b.AddBox({ p.x - 0.45f, 0.43f, p.z - 0.45f }, { p.x + 0.45f, h, p.z + 0.45f }, (i % 2 == 0) ? stone : warmStone);
        b.AddBox({ p.x - 0.68f, h - 0.02f, p.z - 0.68f }, { p.x + 0.68f, h + 0.35f, p.z + 0.68f }, plinthCol);
        b.Commit();
    }

    // 5. Overhanging arch directly behind hero
    AddGate(scene, 0.0f, -8.5f, 4.6f, 1.1f, 6.2f, 1.3f, true, warmStone);

    // 6. Non-overlapping stepped staircase on the east side
    for (int s = 0; s < 6; ++s) {
        const float x0 = 5.8f + static_cast<float>(s) * 0.95f;
        const float x1 = x0 + 0.94f; // slight gap avoids coplanar faces
        const float yTop = 0.35f + static_cast<float>(s) * 0.35f;
        AddBoxObject(scene, { x0, -0.02f, 1.4f }, { x1, yTop, 4.6f }, stone);
    }

    // 7. Thin vertical fence posts + horizontal rails on the west side (tests shadow aliasing & bias)
    for (int i = 0; i < 9; ++i) {
        const float z = -4.0f + static_cast<float>(i) * 1.1f;
        AddBoxObject(scene, { -5.6f, -0.02f, z - 0.07f }, { -5.46f, 2.35f, z + 0.07f }, darkMetal);
    }
    AddBoxObject(scene, { -5.58f, 1.10f, -4.15f }, { -5.48f, 1.24f, 4.95f }, darkMetal);
    AddBoxObject(scene, { -5.58f, 1.95f, -4.15f }, { -5.48f, 2.09f, 4.95f }, darkMetal);

    // 8. Mid-field gates and architectural blocks (12m..28m radius)
    AddGate(scene, -16.0f, -15.0f, 3.8f, 0.9f, 7.5f, 1.2f, true, coolStone);
    AddGate(scene,  16.0f, -15.0f, 3.8f, 0.9f, 7.5f, 1.2f, true, coolStone);
    AddGate(scene, -18.0f,  10.0f, 3.5f, 0.85f, 6.4f, 1.1f, false, warmStone);
    AddGate(scene,  18.0f,  10.0f, 3.5f, 0.85f, 6.4f, 1.1f, false, warmStone);

    struct BlockSpec {
        float x, z, wx, wz, h;
        int palette;
    };
    const BlockSpec midBlocks[] = {
        { -13.5f,  2.5f, 2.4f, 2.4f, 3.8f, 0 },
        { -16.5f, -6.5f, 3.2f, 2.0f, 5.2f, 1 },
        {  14.5f, -6.5f, 2.8f, 3.6f, 4.4f, 2 },
        {  13.5f,  5.5f, 2.2f, 2.2f, 6.0f, 0 },
        {  -7.5f, -19.5f, 4.2f, 2.2f, 5.5f, 1 },
        {   7.5f, -19.5f, 4.2f, 2.2f, 4.8f, 2 },
        {  -8.0f,  16.5f, 3.0f, 2.6f, 3.4f, 0 },
        {   8.0f,  16.5f, 2.6f, 3.0f, 4.2f, 1 },
        { -23.0f,  -1.5f, 3.5f, 4.5f, 7.2f, 2 },
        {  23.0f,  -1.5f, 3.5f, 4.5f, 6.6f, 0 },
        {   0.0f, -24.5f, 5.5f, 2.8f, 8.8f, 1 },
        {   0.0f,  23.5f, 4.0f, 2.5f, 4.6f, 2 },
        { -24.0f,  19.0f, 3.8f, 3.8f, 5.8f, 0 },
        {  24.0f,  19.0f, 3.8f, 3.8f, 5.0f, 1 },
    };
    const XMFLOAT3 palettes[] = { stone, warmStone, coolStone, terracotta };
    for (const BlockSpec& b : midBlocks) {
        const float hx = b.wx * 0.5f;
        const float hz = b.wz * 0.5f;
        AddBoxObject(scene, { b.x - hx, -0.02f, b.z - hz }, { b.x + hx, b.h, b.z + hz }, palettes[b.palette]);
    }

    // 9. Far-field monoliths / perimeter towers (30m..44m) so multiple Clipmap levels are exercised
    const BlockSpec farTowers[] = {
        { -36.0f, -34.0f, 4.2f, 4.2f, 14.0f, 2 },
        { -12.0f, -38.0f, 5.0f, 3.6f, 12.5f, 0 },
        {  14.0f, -39.0f, 4.6f, 4.6f, 16.0f, 1 },
        {  37.0f, -32.0f, 4.2f, 4.2f, 13.0f, 2 },
        { -40.0f, -10.0f, 3.8f, 6.0f, 11.0f, 1 },
        {  40.0f, -10.0f, 3.8f, 6.0f, 10.5f, 0 },
        { -38.0f,  15.0f, 4.5f, 4.5f,  9.5f, 2 },
        {  38.0f,  15.0f, 4.5f, 4.5f, 11.5f, 1 },
        { -32.0f,  35.0f, 5.2f, 3.8f, 10.0f, 0 },
        {  -6.0f,  38.0f, 6.0f, 3.2f,  8.5f, 2 },
        {  18.0f,  37.0f, 4.4f, 4.4f, 12.0f, 3 },
        {  36.0f,  34.0f, 4.2f, 4.2f,  9.0f, 0 },
        { -42.0f, -24.0f, 2.8f, 7.0f,  7.5f, 3 },
        {  42.0f, -24.0f, 2.8f, 7.0f,  8.2f, 0 },
    };
    for (const BlockSpec& t : farTowers) {
        const float hx = t.wx * 0.5f;
        const float hz = t.wz * 0.5f;
        AddBoxObject(scene, { t.x - hx, -0.02f, t.z - hz }, { t.x + hx, t.h, t.z + hz }, palettes[t.palette]);
    }

    return scene;
}

} // namespace gfxbox
