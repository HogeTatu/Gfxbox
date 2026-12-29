#include "meshlet_lod_common.hlsli"

ConstantBuffer<LodSceneCB> gScene : register(b0);
StructuredBuffer<LodGpuCluster> gClusters : register(t0);
StructuredBuffer<LodGpuClusterCullData> gCullData : register(t1);
RWStructuredBuffer<uint> gVisibleClusters : register(u0);
RWByteAddressBuffer gIndirectArgs : register(u1);
RWByteAddressBuffer gStats : register(u2);

// gStats byte offsets:
//   0: cutClusters
//   4: visibleClusters
//   8: visibleTriangles
//  12: frustumCulled
//  16: backfaceCulled
//  20 + lod * 4: lodClusterCounts[16]
//  84 + lod * 4: lodTriangleCounts[16]

bool IsFrustumAndBackfaceVisible(LodGpuClusterCullData cd) {
    float3 worldCenter = mul(float4(cd.cullCenter, 1.0f), gScene.world).xyz;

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
        float3 worldApex = mul(float4(cd.coneApex, 1.0f), gScene.world).xyz;
        float3 worldAxis = normalize(mul(float4(cd.coneAxis, 0.0f), gScene.world).xyz);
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
void CSMain(uint dtid : SV_DispatchThreadID) {
    if (dtid >= gScene.totalClusterCount) {
        return;
    }

    LodGpuCluster c = gClusters[dtid];
    LodGpuClusterCullData cd = gCullData[dtid];

    bool inCut = false;
    if (gScene.forceLodLevel >= 0) {
        uint targetLod = min((uint)gScene.forceLodLevel, gScene.maxLodLevel);
        inCut = (c.lodLevel == targetLod);
    } else {
        float3 worldSelfCenter = mul(float4(cd.selfCenter, 1.0f), gScene.world).xyz;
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
            float3 worldParentCenter = mul(float4(cd.parentCenter, 1.0f), gScene.world).xyz;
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

    if (!IsFrustumAndBackfaceVisible(cd)) {
        return;
    }

    uint slot = 0;
    gIndirectArgs.InterlockedAdd(0, 1, slot);
    if (slot < gScene.maxVisibleClusters) {
        gVisibleClusters[slot] = dtid;
    }

    gStats.InterlockedAdd(4, 1, prevStat);
    gStats.InterlockedAdd(8, c.triangleCount, prevStat);

    uint lodBucket = min(c.lodLevel, LOD_MAX_LEVELS - 1u);
    gStats.InterlockedAdd(20 + lodBucket * 4, 1, prevStat);
    gStats.InterlockedAdd(84 + lodBucket * 4, c.triangleCount, prevStat);
}
