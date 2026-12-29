#include "meshlet_lod_common.hlsli"

ConstantBuffer<LodSceneCB> gScene : register(b0);
StructuredBuffer<LodGpuVertex> gVertices : register(t0);
StructuredBuffer<LodGpuCluster> gClusters : register(t1);
StructuredBuffer<uint> gMeshletVertices : register(t2);
StructuredBuffer<uint> gPackedTriangles : register(t3);
StructuredBuffer<VisibleClusterItem> gVisibleClusters : register(t4);
StructuredBuffer<LodGpuInstanceData> gInstances : register(t5);
ByteAddressBuffer gIndirectInfo : register(t6);

struct MSOutput {
    float4 position : SV_POSITION;
    float3 worldPos : TEXCOORD0;
    float3 worldNormal : TEXCOORD1;
};

struct MSPrimitive {
    nointerpolation uint clusterId : TEXCOORD2;
    nointerpolation uint lodLevel : TEXCOORD3;
    nointerpolation uint groupId : TEXCOORD4;
    nointerpolation uint primId : TEXCOORD5;
};

[numthreads(LOD_MS_GROUP_SIZE, 1, 1)]
[outputtopology("triangle")]
void MSMain(
    uint gtid : SV_GroupThreadID,
    uint3 gid : SV_GroupID,
    out vertices MSOutput verts[LOD_MAX_VERTICES],
    out indices uint3 tris[LOD_MAX_TRIANGLES],
    out primitives MSPrimitive prims[LOD_MAX_TRIANGLES]) {
    uint groupX = gIndirectInfo.Load(0);
    uint visibleCount = gIndirectInfo.Load(12);
    uint linearIdx = gid.y * groupX + gid.x;
    bool validGroup = (linearIdx < visibleCount);

    VisibleClusterItem item = (VisibleClusterItem)0;
    LodGpuCluster c = (LodGpuCluster)0;
    LodGpuInstanceData inst = (LodGpuInstanceData)0;

    if (validGroup) {
        item = gVisibleClusters[linearIdx];
        c = gClusters[item.clusterId];
        inst = gInstances[item.instanceId];
    }

    uint vertCount = validGroup ? c.vertexCount : 0u;
    uint triCount = validGroup ? c.triangleCount : 0u;
    SetMeshOutputCounts(vertCount, triCount);

    if (gtid < vertCount) {
        uint vertexIndex = gMeshletVertices[c.vertexOffset + gtid];
        LodGpuVertex v = gVertices[vertexIndex];
        float4 worldPos = mul(float4(v.position, 1.0f), inst.world);
        float3 worldNormal = normalize(mul(float4(v.normal, 0.0f), inst.world).xyz);

        MSOutput outV;
        outV.position = mul(worldPos, gScene.viewProj);
        outV.worldPos = worldPos.xyz;
        outV.worldNormal = worldNormal;
        verts[gtid] = outV;
    }

    if (gtid < triCount) {
        uint packed = gPackedTriangles[c.triangleOffset + gtid];
        tris[gtid] = uint3(
            packed & 0xFFu,
            (packed >> 8) & 0xFFu,
            (packed >> 16) & 0xFFu
        );

        MSPrimitive p;
        p.clusterId = item.clusterId;
        p.lodLevel = c.lodLevel;
        p.groupId = c.groupId;
        p.primId = gtid;
        prims[gtid] = p;
    }
}

float4 PSMain(MSOutput input, MSPrimitive prim) : SV_TARGET {
    float3 N = normalize(input.worldNormal);
    float3 V = normalize(gScene.cameraPos.xyz - input.worldPos);
    float3 L = normalize(float3(0.55f, 0.78f, 0.45f));
    float3 H = normalize(L + V);

    float ndotl = saturate(dot(N, L));
    float hemi = 0.5f + 0.5f * N.y;

    if (gScene.vizMode == LOD_VIZ_WIREFRAME) {
        float3 wireColor = float3(0.35f, 0.88f, 1.0f);
        if (gScene.wireframeColorMode == 0) {
            wireColor = LodLevelColor(prim.lodLevel);
        } else if (gScene.wireframeColorMode == 1) {
            wireColor = HashIdColor(prim.clusterId);
        }
        return float4(wireColor, 1.0f);
    }

    if (gScene.vizMode == LOD_VIZ_LEVEL) {
        float3 baseColor = LodLevelColor(prim.lodLevel);
        float shade = 0.45f + 0.55f * ndotl;
        return float4(baseColor * shade, 1.0f);
    }

    if (gScene.vizMode == LOD_VIZ_MESHLET_ID) {
        float3 baseColor = HashIdColor(prim.clusterId);
        float shade = 0.42f + 0.58f * ndotl;
        return float4(baseColor * shade, 1.0f);
    }

    if (gScene.vizMode == LOD_VIZ_GROUP_ID) {
        float3 baseColor = HashIdColor(prim.lodLevel * 1009u + prim.groupId);
        float shade = 0.44f + 0.56f * ndotl;
        return float4(baseColor * shade, 1.0f);
    }

    // LOD_VIZ_SHADED
    float3 albedo = float3(0.76f, 0.79f, 0.84f);
    float3 ambient = lerp(float3(0.08f, 0.09f, 0.12f), float3(0.22f, 0.25f, 0.30f), hemi);
    float spec = pow(saturate(dot(N, H)), 48.0f) * 0.25f;
    float3 color = albedo * (ambient + ndotl * 0.85f) + float3(spec, spec, spec);
    return float4(color, 1.0f);
}
