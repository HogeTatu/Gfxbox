#ifndef GFXBOX_MESHLET_COMMON_HLSLI
#define GFXBOX_MESHLET_COMMON_HLSLI

#define MESHLET_AS_GROUP_SIZE 32
#define MESHLET_MS_GROUP_SIZE 128
#define MESHLET_MAX_VERTICES  64
#define MESHLET_MAX_TRIANGLES 124

#define VIZ_SHADED       0
#define VIZ_MESHLET_ID   1
#define VIZ_PRIMITIVE_ID 2
#define VIZ_WIREFRAME    3

struct GpuInstanceData {
    row_major float4x4 world;
    float4 worldBoundsSphere;
};

struct SceneCB {
    row_major float4x4 viewProj;
    float4 cameraPos;
    float4 cullCameraPos;
    float4 cullFrustumPlanes[6];
    uint meshletCount;
    uint instanceCount;
    uint vizMode;
    uint enableFrustumCull;
    uint enableBackfaceCull;
    uint wireframeUseMeshletColor;
    uint2 pad0;
};

struct GpuVertex {
    float3 position;
    float3 normal;
};

struct GpuMeshlet {
    uint vertexOffset;
    uint triangleOffset;
    uint vertexCount;
    uint triangleCount;
};

struct GpuMeshletBounds {
    float3 center;
    float radius;
    float3 coneApex;
    float coneCutoff;
    float3 coneAxis;
    float pad;
};

struct MeshPayload {
    uint instanceId;
    uint meshletIndices[MESHLET_AS_GROUP_SIZE];
};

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

#endif // GFXBOX_MESHLET_COMMON_HLSLI
