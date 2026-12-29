#ifndef GFXBOX_MESHLET_LOD_COMMON_HLSLI
#define GFXBOX_MESHLET_LOD_COMMON_HLSLI

#define LOD_CS_GROUP_SIZE  64
#define LOD_MS_GROUP_SIZE  128
#define LOD_MAX_VERTICES   64
#define LOD_MAX_TRIANGLES  124
#define LOD_MAX_LEVELS     16

#define LOD_VIZ_SHADED     0
#define LOD_VIZ_LEVEL      1
#define LOD_VIZ_MESHLET_ID 2
#define LOD_VIZ_GROUP_ID   3
#define LOD_VIZ_WIREFRAME  4

struct LodGpuInstanceData {
    row_major float4x4 world;
    float4 worldBoundsSphere;
};

struct VisibleClusterItem {
    uint instanceId;
    uint clusterId;
};

struct LodSceneCB {
    row_major float4x4 viewProj;
    float4 cameraPos;
    float4 cullCameraPos;
    float4 cullFrustumPlanes[6];
    float cotHalfFovY;
    float nearZ;
    float screenHeight;
    float errorThresholdPx;
    uint totalClusterCount;
    uint instanceCount;
    uint maxLodLevel;
    int forceLodLevel;
    uint vizMode;
    uint enableFrustumCull;
    uint enableBackfaceCull;
    uint wireframeColorMode;
    uint maxVisibleClusters;
    uint3 pad0;
};

struct LodGpuVertex {
    float3 position;
    float3 normal;
};

struct LodGpuCluster {
    uint vertexOffset;
    uint triangleOffset;
    uint vertexCount;
    uint triangleCount;
    uint lodLevel;
    uint groupId;
    uint pad0;
    uint pad1;
};

struct LodGpuClusterCullData {
    float3 selfCenter;
    float selfRadius;

    float selfError;
    float parentError;
    float parentRadius;
    float pad0;

    float3 parentCenter;
    float cullRadius;

    float3 cullCenter;
    float coneCutoff;

    float3 coneApex;
    float pad1;

    float3 coneAxis;
    float pad2;
};

inline float ProjectLodErrorPx(
    float3 center,
    float radius,
    float err,
    float3 camPos,
    float cotHalfFovY,
    float nearZ,
    float screenHeight) {
    float d = max(length(center - camPos) - radius, nearZ);
    return (err / d) * (cotHalfFovY * 0.5f * screenHeight);
}

inline float3 HashIdColor(uint id) {
    uint h = id + 1u;
    h ^= h >> 16;
    h *= 0x7feb352du;
    h ^= h >> 15;
    h *= 0x846ca68bu;
    h ^= h >> 16;

    float r = float((h >> 0) & 0xFFu) / 255.0f;
    float g = float((h >> 8) & 0xFFu) / 255.0f;
    float b = float((h >> 16) & 0xFFu) / 255.0f;
    return lerp(float3(0.22f, 0.22f, 0.22f), float3(r, g, b), 0.78f);
}

inline float3 LodLevelColor(uint lodLevel) {
    switch (min(lodLevel, 7u)) {
        case 0: return float3(0.22f, 0.56f, 0.98f); // LOD 0: Blue
        case 1: return float3(0.14f, 0.80f, 0.86f); // LOD 1: Cyan
        case 2: return float3(0.20f, 0.82f, 0.44f); // LOD 2: Emerald
        case 3: return float3(0.68f, 0.88f, 0.22f); // LOD 3: Lime
        case 4: return float3(0.98f, 0.82f, 0.20f); // LOD 4: Yellow
        case 5: return float3(0.98f, 0.50f, 0.18f); // LOD 5: Orange
        case 6: return float3(0.92f, 0.24f, 0.30f); // LOD 6: Red
        default: return float3(0.80f, 0.34f, 0.90f); // LOD 7+: Magenta
    }
}

#endif // GFXBOX_MESHLET_LOD_COMMON_HLSLI
