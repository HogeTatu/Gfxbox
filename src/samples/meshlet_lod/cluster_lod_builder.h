#pragma once

#include "utils/mesh_loader.h"

#include <DirectXMath.h>

#include <array>
#include <cstdint>
#include <filesystem>
#include <vector>

namespace gfxbox {

inline constexpr uint32_t kLodMaxVertices = 64;
inline constexpr uint32_t kLodMaxTriangles = 124;
inline constexpr uint32_t kLodTargetGroupSize = 8;
inline constexpr uint32_t kMaxLodLevels = 16;

struct LodGpuVertex {
    float position[3];
    float normal[3];
};
static_assert(sizeof(LodGpuVertex) == 24);

struct LodGpuCluster {
    uint32_t vertexOffset;
    uint32_t triangleOffset; // Triangle index into packedTriangles
    uint32_t vertexCount;
    uint32_t triangleCount;
    uint32_t lodLevel;
    uint32_t groupId;
    uint32_t pad0;
    uint32_t pad1;
};
static_assert(sizeof(LodGpuCluster) == 32);

struct LodGpuClusterCullData {
    float selfCenter[3];
    float selfRadius;

    float selfError;
    float parentError;
    float parentRadius;
    float pad0;

    float parentCenter[3];
    float cullRadius;

    float cullCenter[3];
    float coneCutoff;

    float coneApex[3];
    float pad1;

    float coneAxis[3];
    float pad2;
};
static_assert(sizeof(LodGpuClusterCullData) == 96);

struct ClusterLodData {
    std::vector<LodGpuVertex> vertices;
    std::vector<uint32_t> indices; // Post-weld, vertex-cache-optimized LOD0 index buffer
    std::vector<LodGpuCluster> clusters;
    std::vector<LodGpuClusterCullData> cullData;
    std::vector<uint32_t> meshletVertices;
    std::vector<uint32_t> packedTriangles;

    uint32_t originalTriangleCount = 0;
    uint32_t maxLodLevel = 0;
    std::array<uint32_t, kMaxLodLevels> clustersPerLod{};
    std::array<uint32_t, kMaxLodLevels> trianglesPerLod{};
    double buildTimeMs = 0.0;
    bool loadedFromCache = false;
    uint32_t workerThreadsUsed = 1;
};

class ClusterLodBuilder {
public:
    static ClusterLodData Build(const MeshData& mesh);

    static float ProjectErrorPx(
        const float center[3],
        float radius,
        float error,
        DirectX::XMFLOAT3 camPos,
        float cotHalfFovY,
        float nearZ,
        float screenHeight
    );

    static std::vector<uint32_t> EvaluateCpuCut(
        const ClusterLodData& data,
        DirectX::XMFLOAT3 camPos,
        float cotHalfFovY,
        float nearZ,
        float screenHeight,
        float errorThresholdPx
    );

    static std::filesystem::path MakeCachePath(const std::filesystem::path& sourcePath);
    static bool TryLoadCache(
        const std::filesystem::path& cachePath,
        uint64_t expectedSourceSize,
        int64_t expectedSourceMtime,
        ClusterLodData& outData
    );
    static bool SaveCache(
        const std::filesystem::path& cachePath,
        uint64_t sourceSize,
        int64_t sourceMtime,
        const ClusterLodData& data
    );
};

} // namespace gfxbox
