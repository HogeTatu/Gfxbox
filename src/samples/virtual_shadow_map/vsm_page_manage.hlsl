#include "vsm_common.hlsli"

ConstantBuffer<VsmSceneCB> gScene : register(b0);
StructuredBuffer<VsmObjectGpu> gObjects : register(t0);
Texture2D<float> gMainDepth : register(t1);

RWStructuredBuffer<uint> gPageTable : register(u0);
RWStructuredBuffer<VsmAllocatedPage> gAllocatedPages : register(u1);
RWStructuredBuffer<VsmDrawJob> gDrawJobs : register(u2);
RWStructuredBuffer<VsmShadowIndirectCommand> gShadowIndirectArgs : register(u3);
RWStructuredBuffer<uint> gShadowDrawCount : register(u4);
RWStructuredBuffer<VsmClearIndirectArgs> gClearIndirectArgs : register(u5);
RWStructuredBuffer<uint> gStats : register(u6);

// gStats layout:
//   [0]: requestedPages
//   [1]: rawAllocatedAttemptCount (clamp to poolCapacity for actual allocated count)
//   [2]: overflowPages
//   [3]: rawDrawJobAttemptCount (clamp to maxDrawJobs for actual shadow draw count)
//   [4]: droppedDrawJobs

[numthreads(64, 1, 1)]
void CSClearPageTable(uint3 dtid : SV_DispatchThreadID) {
    if (dtid.x < VSM_PAGE_TABLE_ENTRIES) {
        gPageTable[dtid.x] = 0u;
    }
    if (dtid.x == 0u) {
        [unroll]
        for (uint i = 0u; i < 8u; ++i) {
            gStats[i] = 0u;
        }
        gShadowDrawCount[0] = 0u;
        VsmClearIndirectArgs clearArgs;
        clearArgs.vertexCountPerInstance = 6u;
        clearArgs.instanceCount = 0u;
        clearArgs.startVertexLocation = 0u;
        clearArgs.startInstanceLocation = 0u;
        gClearIndirectArgs[0] = clearArgs;
    }
}

[numthreads(8, 8, 1)]
void CSMarkPages(uint3 dtid : SV_DispatchThreadID) {
    if (dtid.x >= gScene.viewportWidth || dtid.y >= gScene.viewportHeight) {
        return;
    }

    float depth = gMainDepth.Load(int3(int2(dtid.xy), 0));
    if (depth >= 0.99999f) {
        return;
    }

    float2 uv = (float2(dtid.xy) + 0.5f) / float2(float(gScene.viewportWidth), float(gScene.viewportHeight));
    float2 ndc = float2(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f);
    float4 worldH = mul(float4(ndc, depth, 1.0f), gScene.invCameraViewProj);
    if (abs(worldH.w) < 1e-6f) {
        return;
    }
    float3 worldPos = worldH.xyz / worldH.w;

    uint level = SelectVsmClipmapLevel(worldPos, gScene);
    float4 lightClip = mul(float4(worldPos, 1.0f), gScene.levels[level].lightViewProj);
    float2 lightUv = LightNdcToUv(lightClip.xy);
    if (any(lightUv < float2(0.0f, 0.0f)) || any(lightUv >= float2(1.0f, 1.0f))) {
        return;
    }

    uint vx = min(uint(lightUv.x * float(VSM_VIRTUAL_PAGES)), VSM_VIRTUAL_PAGES - 1u);
    uint vy = min(uint(lightUv.y * float(VSM_VIRTUAL_PAGES)), VSM_VIRTUAL_PAGES - 1u);
    uint entryIdx = PageTableIndex(level, vx, vy);
    InterlockedOr(gPageTable[entryIdx], VSM_PAGE_FLAG_REQUESTED);
}

[numthreads(64, 1, 1)]
void CSAllocatePages(uint3 dtid : SV_DispatchThreadID) {
    uint idx = dtid.x;
    if (idx >= VSM_PAGE_TABLE_ENTRIES) {
        return;
    }

    uint entry = gPageTable[idx];
    if ((entry & VSM_PAGE_FLAG_REQUESTED) == 0u) {
        return;
    }

    uint dummy;
    InterlockedAdd(gStats[0], 1u, dummy);

    uint slot;
    InterlockedAdd(gStats[1], 1u, slot);

    if (slot < gScene.poolCapacity) {
        uint pagesPerAxis = max(gScene.poolPagesPerAxis, 1u);
        uint px = slot % pagesPerAxis;
        uint py = slot / pagesPerAxis;
        gPageTable[idx] = PackPageTableEntry(VSM_PAGE_FLAG_REQUESTED | VSM_PAGE_FLAG_MAPPED, px, py);

        uint level = idx / VSM_PAGES_PER_LEVEL;
        uint rem = idx % VSM_PAGES_PER_LEVEL;
        uint vx = rem % VSM_VIRTUAL_PAGES;
        uint vy = rem / VSM_VIRTUAL_PAGES;

        VsmAllocatedPage page;
        page.level = level;
        page.vx = vx;
        page.vy = vy;
        page.packedPhys = (px & 0xFFu) | ((py & 0xFFu) << 8u);
        gAllocatedPages[slot] = page;
    } else {
        gPageTable[idx] = VSM_PAGE_FLAG_REQUESTED | VSM_PAGE_FLAG_OVERFLOW;
        InterlockedAdd(gStats[2], 1u, dummy);
    }
}

[numthreads(8, 8, 1)]
void CSBuildShadowDraws(uint3 dtid : SV_DispatchThreadID) {
    uint allocatedCount = min(gStats[1], gScene.poolCapacity);
    if (dtid.x == 0u && dtid.y == 0u) {
        VsmClearIndirectArgs clearArgs;
        clearArgs.vertexCountPerInstance = 6u;
        clearArgs.instanceCount = allocatedCount;
        clearArgs.startVertexLocation = 0u;
        clearArgs.startInstanceLocation = 0u;
        gClearIndirectArgs[0] = clearArgs;
    }

    uint objIdx = dtid.x;
    uint allocIdx = dtid.y;
    if (objIdx >= gScene.objectCount || allocIdx >= allocatedCount) {
        return;
    }

    VsmObjectGpu obj = gObjects[objIdx];
    VsmAllocatedPage page = gAllocatedPages[allocIdx];
    float4x4 lightVP = gScene.levels[page.level].lightViewProj;

    float2 uvMin = float2(1e9f, 1e9f);
    float2 uvMax = float2(-1e9f, -1e9f);
    float zMin = 1e9f;

    [unroll]
    for (uint i = 0u; i < 8u; ++i) {
        float3 corner = float3(
            (i & 1u) ? obj.aabbMax.x : obj.aabbMin.x,
            (i & 2u) ? obj.aabbMax.y : obj.aabbMin.y,
            (i & 4u) ? obj.aabbMax.z : obj.aabbMin.z);
        float4 lc = mul(float4(corner, 1.0f), lightVP);
        float2 uv = LightNdcToUv(lc.xy);
        uvMin = min(uvMin, uv);
        uvMax = max(uvMax, uv);
        zMin = min(zMin, lc.z);
    }

    // Only skip if strictly behind far plane; casters in front of near plane are pancaked.
    if (zMin > 1.0f) {
        return;
    }

    float invPages = 1.0f / float(VSM_VIRTUAL_PAGES);
    float margin = 1e-4f;
    float2 pageMin = float2(float(page.vx), float(page.vy)) * invPages - margin;
    float2 pageMax = float2(float(page.vx + 1u), float(page.vy + 1u)) * invPages + margin;

    if (uvMax.x < pageMin.x || uvMin.x > pageMax.x ||
        uvMax.y < pageMin.y || uvMin.y > pageMax.y) {
        return;
    }

    uint jobSlot;
    InterlockedAdd(gStats[3], 1u, jobSlot);
    if (jobSlot < gScene.maxDrawJobs) {
        uint px = page.packedPhys & 0xFFu;
        uint py = (page.packedPhys >> 8u) & 0xFFu;

        VsmDrawJob job;
        job.objectIndex = objIdx;
        job.level = page.level;
        job.vx = page.vx;
        job.vy = page.vy;
        job.px = px;
        job.py = py;
        job.pad0 = 0u;
        job.pad1 = 0u;
        gDrawJobs[jobSlot] = job;

        VsmShadowIndirectCommand cmd;
        cmd.jobIndex = jobSlot;
        cmd.indexCountPerInstance = obj.indexCount;
        cmd.instanceCount = 1u;
        cmd.startIndexLocation = obj.startIndex;
        cmd.baseVertexLocation = obj.baseVertex;
        cmd.startInstanceLocation = 0u;
        gShadowIndirectArgs[jobSlot] = cmd;

        uint dummy;
        InterlockedAdd(gShadowDrawCount[0], 1u, dummy);
    } else {
        uint dummy;
        InterlockedAdd(gStats[4], 1u, dummy);
    }
}
