#pragma once

#include <DirectXMath.h>

#include <cstdint>
#include <vector>

namespace gfxbox {

inline constexpr uint32_t kMinGridSize = 1;
inline constexpr uint32_t kMaxGridSize = 16;
inline constexpr float kMinGridSpacing = 1.0f;
inline constexpr float kMaxGridSpacing = 4.0f;

struct GpuInstanceData {
    DirectX::XMFLOAT4X4 world;
    DirectX::XMFLOAT4 worldBoundsSphere; // xyz = world center, w = world radius
};
static_assert(sizeof(GpuInstanceData) == 80);

struct GridLayoutResult {
    std::vector<GpuInstanceData> instances;
    uint32_t gridSize = 1;
    float spacingMultiplier = 1.5f;
    DirectX::XMFLOAT3 boundsCenter{ 0.0f, 0.0f, 0.0f };
    float boundsRadius = 1.0f;
};

// Generates an N x N XZ-plane grid centered around modelBoundsCenter so that N=1 matches
// the uninstanced single-object origin transform.
GridLayoutResult BuildGridInstances(
    uint32_t gridSize,
    float spacingMultiplier,
    DirectX::XMFLOAT3 modelBoundsCenter,
    float modelBoundsRadius
);

} // namespace gfxbox
