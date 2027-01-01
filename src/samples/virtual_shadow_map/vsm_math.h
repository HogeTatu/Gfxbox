#pragma once

#include "utils/mesh_loader.h"

#include <DirectXMath.h>

#include <array>
#include <cstdint>
#include <vector>

namespace gfxbox {

inline constexpr uint32_t kVsmPageSize = 128;
inline constexpr uint32_t kVsmVirtualPagesPerAxis = 32; // 32 * 128 = 4096 virtual resolution
inline constexpr uint32_t kVsmMaxClipmapLevels = 6;
inline constexpr uint32_t kVsmPageTableEntries =
    kVsmMaxClipmapLevels * kVsmVirtualPagesPerAxis * kVsmVirtualPagesPerAxis; // 6144
inline constexpr uint32_t kVsmMaxPhysicalPages = 1024; // 4096x4096 pool = 32x32 pages
inline constexpr uint32_t kVsmMaxShadowDrawJobs = 16384;
inline constexpr uint32_t kVsmMaxDynamicCasters = 8;

enum class VsmVizMode : uint32_t {
    Shaded = 0,
    ShadowFactorOnly = 1,
    ClipmapLevel = 2,
    VirtualPageGrid = 3,
    PhysicalPoolPreview = 4,
    CacheStatus = 5,
};

struct VsmPhysicalPageMetaGpu {
    uint32_t state = 0;         // 0=Free, 1=Allocated
    uint32_t level = 0;
    int32_t worldPageX = 0;
    int32_t worldPageY = 0;
    uint32_t lastUsedFrame = 0;
    uint32_t flags = 0;         // 0=Idle/Cached, 1=Hit, 2=DirtyRedrawn, 3=NewlyAllocated
    uint32_t pad0 = 0;
    uint32_t pad1 = 0;
};
static_assert(sizeof(VsmPhysicalPageMetaGpu) == 32);

enum class VsmFilterMode : uint32_t {
    Hard = 0,
    Pcf3x3 = 1,
};

struct VsmClipmapLevel {
    DirectX::XMFLOAT4X4 lightViewProj{};
    DirectX::XMFLOAT4X4 lightView{};
    int32_t pageOriginX = 0;
    int32_t pageOriginY = 0;
    float worldSize = 16.0f;
    float pageWorldSize = 0.5f;
    float texelWorldSize = 0.0f;
    float orthoDepth = 100.0f;
};

struct VsmClipmapParams {
    DirectX::XMFLOAT3 cameraPos{ 0.0f, 5.0f, 10.0f };
    DirectX::XMFLOAT3 lightDirTowardLight{ 0.45f, 0.78f, 0.42f };
    float level0WorldSize = 16.0f;
    uint32_t levelCount = 4;
    DirectX::XMFLOAT3 sceneBoundsMin{ -64.0f, -2.0f, -64.0f };
    DirectX::XMFLOAT3 sceneBoundsMax{ 64.0f, 24.0f, 64.0f };
};

struct VsmObjectGpu {
    DirectX::XMFLOAT4X4 world{};
    DirectX::XMFLOAT4 aabbMin{};     // xyz = world min, w = isDynamic
    DirectX::XMFLOAT4 aabbMax{};     // xyz = world max, w = isActive
    DirectX::XMFLOAT4 prevAabbMin{}; // xyz = prev frame world min, w = dynamic index
    DirectX::XMFLOAT4 prevAabbMax{}; // xyz = prev frame world max, w = movedFlag
    DirectX::XMFLOAT4 color{};       // rgb = albedo, a = checkerPatternFlag
    uint32_t indexCount = 0;
    uint32_t startIndex = 0;
    int32_t baseVertex = 0;
    uint32_t pad0 = 0;
};
static_assert(sizeof(VsmObjectGpu) == 160);

struct VsmDynamicCasterInfo {
    uint32_t objectIndex = 0;
    DirectX::XMFLOAT3 localMin{};
    DirectX::XMFLOAT3 localMax{};
    float orbitRadius = 3.8f;
    float baseHeight = 5.0f;
    float bobAmplitude = 0.65f;
    float angularSpeed = 0.65f;
    float bobSpeed = 1.4f;
    float phaseOffset = 0.0f;
    float centerX = 0.0f;
    float centerZ = 0.0f;
};

struct VsmVertex {
    DirectX::XMFLOAT3 position{};
    DirectX::XMFLOAT3 normal{};
    DirectX::XMFLOAT3 color{};
    uint32_t materialFlags = 0; // bit 0: procedural ground checker/grid
};

struct VsmSceneData {
    std::vector<VsmVertex> vertices;
    std::vector<uint32_t> indices;
    std::vector<VsmObjectGpu> objects;
    DirectX::XMFLOAT3 boundsMin{};
    DirectX::XMFLOAT3 boundsMax{};
    uint32_t heroObjectIndex = 0;
    uint32_t floatingCasterObjectIndex = 0;
    DirectX::XMFLOAT3 floatingCasterLocalMin{};
    DirectX::XMFLOAT3 floatingCasterLocalMax{};
    std::array<VsmDynamicCasterInfo, kVsmMaxDynamicCasters> dynamicCasters{};
    uint32_t dynamicCasterCount = 0;
};

// Toroidal index wrap: works correctly for negative world page coordinates.
inline uint32_t VsmWrapPageCoord(int32_t worldPageCoord) {
    return static_cast<uint32_t>(worldPageCoord) & (kVsmVirtualPagesPerAxis - 1u);
}

// Determines whether a wrapped virtual slot was pushed out of view by a clipmap origin scroll.
bool IsVsmPageInvalidatedByScroll(
    int32_t prevOriginX,
    int32_t prevOriginY,
    int32_t currOriginX,
    int32_t currOriginY,
    uint32_t wrappedX,
    uint32_t wrappedY
);

std::array<VsmClipmapLevel, kVsmMaxClipmapLevels> ComputeVsmClipmaps(const VsmClipmapParams& params);

// Maps full-clipmap light NDC [-1, 1]^2 into page-local NDC [-1, 1]^2 for virtual page (vx, vy).
DirectX::XMFLOAT2 ComputeVsmPageLocalNdc(
    DirectX::XMFLOAT2 lightNdc,
    uint32_t virtualPageX,
    uint32_t virtualPageY
);

// Maps page-local NDC [-1, 1]^2 into physical pool NDC [-1, 1]^2 for tile (physPageX, physPageY).
DirectX::XMFLOAT2 RemapVsmPageLocalToPoolNdc(
    DirectX::XMFLOAT2 localNdc,
    uint32_t physPageX,
    uint32_t physPageY,
    uint32_t poolPagesPerAxis
);

// Builds the ~100m x 100m procedural validation scene with individual VsmObjectGpu entries
// for per-page AABB culling, plus the grounded central hero and dynamic floating caster.
VsmSceneData BuildVsmValidationScene(const MeshData& heroMesh);

// Updates a dynamic object's world transform and recomputes its tight world-space AABB,
// saving previous bounds into prevAabbMin/prevAabbMax and flagging movement in prevAabbMax.w.
void UpdateVsmDynamicObjectTransform(
    VsmObjectGpu& obj,
    const DirectX::XMFLOAT3& localMin,
    const DirectX::XMFLOAT3& localMax,
    DirectX::FXMMATRIX world
);

// Updates active/inactive status and orbital transforms for all dynamic casters in the scene.
void UpdateVsmDynamicCasters(VsmSceneData& scene, float animationTime, uint32_t activeCount);

} // namespace gfxbox
