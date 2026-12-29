#include "meshlet_lod_common.hlsli"

ConstantBuffer<LodSceneCB> gScene : register(b0);
StructuredBuffer<LodGpuCluster> gClusters : register(t0);
StructuredBuffer<LodGpuClusterCullData> gCullData : register(t1);
StructuredBuffer<LodGpuInstanceData> gInstances : register(t2);
RWStructuredBuffer<VisibleClusterItem> gVisibleClusters : register(u0);
RWByteAddressBuffer gIndirectArgs : register(u1);
RWByteAddressBuffer gStats : register(u2);

// gStats byte offsets (160 bytes total):
//   0: cutClusters
//   4: visibleClusters
//   8: visibleTriangles
//  12: frustumCulled
//  16: backfaceCulled
//  20 + lod * 4: lodClusterCounts[16]
//  84 + lod * 4: lodTriangleCounts[16]
// 148: overflowClusters
// 152: instancesCulled

groupshared uint s_instVisible;

bool IsInstanceFrustumVisible(uint instanceId) {
    if (instanceId >= gScene.instanceCount) {
        return false;
    }
    if (gScene.enableFrustumCull == 0) {
        return true;
    }
    float4 sphere = gInstances[instanceId].worldBoundsSphere;
    [unroll]
    for (uint p = 0; p < 6; ++p) {
        float4 plane = gScene.cullFrustumPlanes[p];
        if (dot(plane.xyz, sphere.xyz) + plane.w < -sphere.w) {
            return false;
        }
    }
    return true;
}

bool IsFrustumAndBackfaceVisible(LodGpuClusterCullData cd, row_major float4x4 instWorld) {
    float3 worldCenter = mul(float4(cd.cullCenter, 1.0f), instWorld).xyz;

    if (gScene.enableFrustumCull != 0) {
        [unroll]
        for (uint p = 0; p < 6; ++p) {
            float4 plane = gScene.cullFrustumPlanes[p];
            float dist = dot(plane.xyz, worldCenter) + plane.w;
            if (dist < -cd.cullRadius) {
                uint prev = 0;
                gStats.InterlockedAdd(12, 1, prev);
                return false;
            }
        }
    }

    if (gScene.enableBackfaceCull != 0 && cd.coneCutoff < 1.0f) {
        float3 worldApex = mul(float4(cd.coneApex, 1.0f), instWorld).xyz;
        float3 worldAxis = normalize(mul(float4(cd.coneAxis, 0.0f), instWorld).xyz);
        float3 viewVec = worldApex - gScene.cullCameraPos.xyz;
        float distSq = dot(viewVec, viewVec);
        if (distSq > 1e-8f) {
            float3 viewDir = viewVec * rsqrt(distSq);
            if (dot(viewDir, worldAxis) >= cd.coneCutoff) {
                uint prev = 0;
                gStats.InterlockedAdd(16, 1, prev);
                return false;
            }
        }
    }

    return true;
}

[numthreads(LOD_CS_GROUP_SIZE, 1, 1)]
void CSMain(uint gtid : SV_GroupThreadID, uint3 gid : SV_GroupID, uint3 dtid : SV_DispatchThreadID) {
    uint instanceId = gid.y;
    uint clusterId = dtid.x;

    if (gtid == 0) {
        s_instVisible = IsInstanceFrustumVisible(instanceId) ? 1u : 0u;
        if (s_instVisible == 0 && gid.x == 0 && instanceId < gScene.instanceCount) {
            uint prev = 0;
            gStats.InterlockedAdd(152, 1, prev);
        }
    }
    GroupMemoryBarrierWithGroupSync();

    if (s_instVisible == 0 || clusterId >= gScene.totalClusterCount) {
        return;
    }

    LodGpuCluster c = gClusters[clusterId];
    LodGpuClusterCullData cd = gCullData[clusterId];
    row_major float4x4 instWorld = gInstances[instanceId].world;

    bool inCut = false;
    if (gScene.forceLodLevel >= 0) {
        uint targetLod = min((uint)gScene.forceLodLevel, gScene.maxLodLevel);
        inCut = (c.lodLevel == targetLod);
    } else {
        float3 worldSelfCenter = mul(float4(cd.selfCenter, 1.0f), instWorld).xyz;
        float selfErrPx = ProjectLodErrorPx(
            worldSelfCenter,
            cd.selfRadius,
            cd.selfError,
            gScene.cullCameraPos.xyz,
            gScene.cotHalfFovY,
            gScene.nearZ,
            gScene.screenHeight
        );

        float parentErrPx = 1e30f;
        if (cd.parentError < 1e29f) {
            float3 worldParentCenter = mul(float4(cd.parentCenter, 1.0f), instWorld).xyz;
            parentErrPx = ProjectLodErrorPx(
                worldParentCenter,
                cd.parentRadius,
                cd.parentError,
                gScene.cullCameraPos.xyz,
                gScene.cotHalfFovY,
                gScene.nearZ,
                gScene.screenHeight
            );
        }

        inCut = (selfErrPx <= gScene.errorThresholdPx) && (parentErrPx > gScene.errorThresholdPx);
    }

    if (!inCut) {
        return;
    }

    uint prevStat = 0;
    gStats.InterlockedAdd(0, 1, prevStat);

    if (!IsFrustumAndBackfaceVisible(cd, instWorld)) {
        return;
    }

    uint slot = 0;
    gIndirectArgs.InterlockedAdd(0, 1, slot);
    if (slot < gScene.maxVisibleClusters) {
        VisibleClusterItem item;
        item.instanceId = instanceId;
        item.clusterId = clusterId;
        gVisibleClusters[slot] = item;

        gStats.InterlockedAdd(4, 1, prevStat);
        gStats.InterlockedAdd(8, c.triangleCount, prevStat);

        uint lodBucket = min(c.lodLevel, LOD_MAX_LEVELS - 1u);
        gStats.InterlockedAdd(20 + lodBucket * 4, 1, prevStat);
        gStats.InterlockedAdd(84 + lodBucket * 4, c.triangleCount, prevStat);
    }
}

[numthreads(1, 1, 1)]
void CSFinalizeIndirectArgs() {
    uint rawCount = gIndirectArgs.Load(0);
    uint count = min(rawCount, gScene.maxVisibleClusters);
    uint overflow = (rawCount > gScene.maxVisibleClusters) ? (rawCount - gScene.maxVisibleClusters) : 0u;
    gStats.Store(148, overflow);

    // Split large cluster counts into 2D dispatch dimensions to stay safely within D3D12's 65,535 limit.
    uint groupX = (count == 0u) ? 0u : ((count <= 65535u) ? count : 1024u);
    uint groupY = (count == 0u) ? 1u : ((count <= 65535u) ? 1u : ((count + 1023u) / 1024u));

    gIndirectArgs.Store(0, groupX);
    gIndirectArgs.Store(4, groupY);
    gIndirectArgs.Store(8, 1u);
    gIndirectArgs.Store(12, count);
}
