#pragma once

#include "utils/mesh_loader.h"

#include <cstdint>
#include <vector>

namespace gfxbox {

inline constexpr uint32_t kMaxMeshletVertices = 64;
inline constexpr uint32_t kMaxMeshletTriangles = 124;

struct GpuVertex {
    float position[3];
    float normal[3];
};
static_assert(sizeof(GpuVertex) == 24);

struct GpuMeshlet {
    uint32_t vertexOffset;
    uint32_t triangleOffset; // Index into packedTriangles (one uint32_t per triangle)
    uint32_t vertexCount;
    uint32_t triangleCount;
};
static_assert(sizeof(GpuMeshlet) == 16);

struct GpuMeshletBounds {
    float center[3];
    float radius;
    float coneApex[3];
    float coneCutoff;
    float coneAxis[3];
    float pad;
};
static_assert(sizeof(GpuMeshletBounds) == 48);

struct MeshletBuildResult {
    std::vector<GpuVertex> vertices;
    std::vector<uint32_t> indices; // Post-weld, vertex-cache-optimized LOD0 index buffer
    std::vector<GpuMeshlet> meshlets;
    std::vector<uint32_t> meshletVertices;
    std::vector<uint32_t> packedTriangles;
    std::vector<GpuMeshletBounds> bounds;
    uint32_t totalTriangles = 0;
    double buildTimeMs = 0.0;
};

class MeshletBuilder {
public:
    static MeshletBuildResult Build(const MeshData& mesh);
};

} // namespace gfxbox
