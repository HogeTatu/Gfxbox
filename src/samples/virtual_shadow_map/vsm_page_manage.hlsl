#include "vsm_common.hlsli"

ConstantBuffer<VsmSceneCB> gScene : register(b0);
StructuredBuffer<VsmObjectGpu> gObjects : register(t0);
Texture2D<float> gMainDepth : register(t1);

RWStructuredBuffer<uint> gPageTable : register(u0);
RWStructuredBuffer<VsmPhysicalPageMetaGpu> gPhysicalMeta : register(u1);
RWStructuredBuffer<VsmAllocatedPage> gPagesToRender : register(u2);
RWStructuredBuffer<uint> gFreeSlots : register(u3);
RWStructuredBuffer<uint> gEvictSlots : register(u4);
RWStructuredBuffer<VsmDrawJob> gDrawJobs : register(u5);
RWStructuredBuffer<VsmShadowIndirectCommand> gShadowIndirectArgs : register(u6);
RWStructuredBuffer<uint> gShadowDrawCount : register(u7);
RWStructuredBuffer<VsmClearIndirectArgs> gClearIndirectArgs : register(u8);
RWStructuredBuffer<uint> gStats : register(u9);

// gStats layout (16 uints):
//   [0]:  requestedPages
//   [1]:  pagesToRenderCount (DirtyRedrawn + NewlyAllocated)
//   [2]:  overflowPages
//   [3]:  rawDrawJobAttemptCount (clamp to maxDrawJobs for actual shadow draw count)
//   [4]:  droppedDrawJobs
//   [5]:  cacheHitPages
//   [6]:  dirtyRedrawnPages
//   [7]:  newlyAllocatedPages
//   [8]:  evictedPages
//   [9]:  poolUsedPages
//   [10]: freeCount
//   [11]: freeCursor
//   [12]: evictCount
//   [13]: evictCursor
//   [14]: pad0
//   [15]: pad1

void ZeroPhysicalMeta(uint physSlot) {
    VsmPhysicalPageMetaGpu meta;
    meta.state = VSM_PHYS_STATE_FREE;
    meta.level = 0u;
    meta.worldPageX = 0;
    meta.worldPageY = 0;
    meta.lastUsedFrame = 0u;
    meta.flags = VSM_PHYS_FLAG_IDLE_CACHED;
    meta.pad0 = 0u;
    meta.pad1 = 0u;
    gPhysicalMeta[physSlot] = meta;
}

void MarkObjectAabbDirtyForLevel(float3 bMin, float3 bMax, uint level) {
    VsmClipmapLevelGpu lvl = gScene.levels[level];
    float2 uvMin = float2(1e9f, 1e9f);
    float2 uvMax = float2(-1e9f, -1e9f);
    float zMin = 1e9f;

    [unroll]
    for (uint i = 0u; i < 8u; ++i) {
        float3 corner = float3(
            (i & 1u) ? bMax.x : bMin.x,
            (i & 2u) ? bMax.y : bMin.y,
            (i & 4u) ? bMax.z : bMin.z);
        float4 lc = mul(float4(corner, 1.0f), lvl.lightViewProj);
        float2 uv = LightNdcToUv(lc.xy);
        uvMin = min(uvMin, uv);
        uvMax = max(uvMax, uv);
        zMin = min(zMin, lc.z);
    }

    if (zMin > 1.0f || uvMax.x < 0.0f || uvMin.x >= 1.0f || uvMax.y < 0.0f || uvMin.y >= 1.0f) {
        return;
    }

    float maxIdx = float(VSM_VIRTUAL_PAGES - 1u);
    uint minVx = uint(clamp(floor(uvMin.x * float(VSM_VIRTUAL_PAGES)), 0.0f, maxIdx));
    uint maxVx = uint(clamp(floor(uvMax.x * float(VSM_VIRTUAL_PAGES)), 0.0f, maxIdx));
    uint minVy = uint(clamp(floor(uvMin.y * float(VSM_VIRTUAL_PAGES)), 0.0f, maxIdx));
    uint maxVy = uint(clamp(floor(uvMax.y * float(VSM_VIRTUAL_PAGES)), 0.0f, maxIdx));

    for (uint vy = minVy; vy <= maxVy; ++vy) {
        for (uint vx = minVx; vx <= maxVx; ++vx) {
            uint2 wrapped = VsmLocalToWrappedPage(vx, vy, lvl.origin.xy);
            uint ptIdx = PageTableIndex(level, wrapped.x, wrapped.y);
            if ((gPageTable[ptIdx] & VSM_PAGE_FLAG_MAPPED) != 0u) {
                InterlockedOr(gPageTable[ptIdx], VSM_PAGE_FLAG_DIRTY);
            }
        }
    }
}

[numthreads(64, 1, 1)]
void CSBeginFrameCache(uint3 dtid : SV_DispatchThreadID) {
    uint idx = dtid.x;
    if (idx == 0u) {
        [unroll]
        for (uint i = 0u; i < 16u; ++i) {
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

    bool fullReset = (gScene.forceFullInvalidate != 0u) || (gScene.enablePageCache == 0u);
    if (fullReset) {
        if (idx < VSM_PAGE_TABLE_ENTRIES) {
            gPageTable[idx] = 0u;
        }
        if (idx < VSM_MAX_PHYSICAL_PAGES) {
            ZeroPhysicalMeta(idx);
        }
        return;
    }

    if (idx >= VSM_PAGE_TABLE_ENTRIES) {
        return;
    }

    uint entry = gPageTable[idx];
    if ((entry & VSM_PAGE_FLAG_MAPPED) == 0u) {
        gPageTable[idx] = 0u;
        return;
    }

    uint level = idx / VSM_PAGES_PER_LEVEL;
    uint rem = idx % VSM_PAGES_PER_LEVEL;
    uint wx = rem % VSM_VIRTUAL_PAGES;
    uint wy = rem / VSM_VIRTUAL_PAGES;

    uint2 phys = UnpackPhysPage(entry);
    uint pagesPerAxis = max(gScene.poolPagesPerAxis, 1u);
    uint physSlot = phys.y * pagesPerAxis + phys.x;

    VsmClipmapLevelGpu lvl = gScene.levels[level];
    bool invalidated = (level >= gScene.levelCount) ||
                       IsVsmPageInvalidatedByScroll(lvl.origin.zw, lvl.origin.xy, wx, wy);

    if (invalidated) {
        gPageTable[idx] = 0u;
        if (physSlot < gScene.poolCapacity) {
            ZeroPhysicalMeta(physSlot);
        }
    } else {
        uint keptFlags = entry & (VSM_PAGE_FLAG_MAPPED | VSM_PAGE_FLAG_DIRTY);
        gPageTable[idx] = PackPageTableEntry(keptFlags, phys.x, phys.y);
        if (physSlot < gScene.poolCapacity) {
            gPhysicalMeta[physSlot].flags = VSM_PHYS_FLAG_IDLE_CACHED;
        }
    }
}

[numthreads(64, 1, 1)]
void CSInvalidateDynamicPages(uint3 dtid : SV_DispatchThreadID) {
    if (gScene.forceFullInvalidate != 0u || gScene.enablePageCache == 0u) {
        return;
    }

    uint objIdx = dtid.x;
    if (objIdx >= gScene.objectCount) {
        return;
    }

    VsmObjectGpu obj = gObjects[objIdx];
    // Skip static, inactive, or stationary/paused objects
    if (obj.aabbMin.w < 0.5f || obj.aabbMax.w < 0.5f || obj.prevAabbMax.w < 0.5f) {
        return;
    }

    [loop]
    for (uint lv = 0u; lv < gScene.levelCount; ++lv) {
        MarkObjectAabbDirtyForLevel(obj.prevAabbMin.xyz, obj.prevAabbMax.xyz, lv);
        MarkObjectAabbDirtyForLevel(obj.aabbMin.xyz, obj.aabbMax.xyz, lv);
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
    uint2 wrapped = VsmLocalToWrappedPage(vx, vy, gScene.levels[level].origin.xy);
    uint entryIdx = PageTableIndex(level, wrapped.x, wrapped.y);
    InterlockedOr(gPageTable[entryIdx], VSM_PAGE_FLAG_REQUESTED);
}

[numthreads(64, 1, 1)]
void CSProcessCacheHits(uint3 dtid : SV_DispatchThreadID) {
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

    if ((entry & VSM_PAGE_FLAG_MAPPED) == 0u) {
        return;
    }

    uint2 phys = UnpackPhysPage(entry);
    uint pagesPerAxis = max(gScene.poolPagesPerAxis, 1u);
    uint physSlot = phys.y * pagesPerAxis + phys.x;
    if (physSlot < gScene.poolCapacity) {
        gPhysicalMeta[physSlot].lastUsedFrame = gScene.currentFrame;
    }

    if ((entry & VSM_PAGE_FLAG_DIRTY) != 0u) {
        uint newFlags = VSM_PAGE_FLAG_REQUESTED | VSM_PAGE_FLAG_MAPPED | VSM_PAGE_FLAG_DIRTY_REDRAWN;
        gPageTable[idx] = PackPageTableEntry(newFlags, phys.x, phys.y);

        if (physSlot < gScene.poolCapacity) {
            gPhysicalMeta[physSlot].flags = VSM_PHYS_FLAG_DIRTY_REDRAWN;
        }

        uint level = idx / VSM_PAGES_PER_LEVEL;
        uint rem = idx % VSM_PAGES_PER_LEVEL;
        uint wx = rem % VSM_VIRTUAL_PAGES;
        uint wy = rem / VSM_VIRTUAL_PAGES;
        uint2 localPage = VsmWrappedToLocalPage(wx, wy, gScene.levels[level].origin.xy);

        uint renderSlot;
        InterlockedAdd(gStats[1], 1u, renderSlot);
        if (renderSlot < gScene.poolCapacity) {
            VsmAllocatedPage page;
            page.level = level;
            page.vx = localPage.x;
            page.vy = localPage.y;
            page.packedPhys = (phys.x & 0xFFu) | ((phys.y & 0xFFu) << 8u);
            gPagesToRender[renderSlot] = page;
        }
        InterlockedAdd(gStats[6], 1u, dummy);
    } else {
        if (physSlot < gScene.poolCapacity) {
            gPhysicalMeta[physSlot].flags = VSM_PHYS_FLAG_HIT;
        }
        InterlockedAdd(gStats[5], 1u, dummy);
    }
}

[numthreads(64, 1, 1)]
void CSGatherAvailableSlots(uint3 dtid : SV_DispatchThreadID) {
    uint slot = dtid.x;
    if (slot >= gScene.poolCapacity) {
        return;
    }

    VsmPhysicalPageMetaGpu meta = gPhysicalMeta[slot];
    if (meta.state == VSM_PHYS_STATE_FREE) {
        uint freeIdx;
        InterlockedAdd(gStats[10], 1u, freeIdx);
        gFreeSlots[freeIdx] = slot;
    } else {
        uint dummy;
        InterlockedAdd(gStats[9], 1u, dummy);
        if (meta.lastUsedFrame < gScene.currentFrame) {
            uint evictIdx;
            InterlockedAdd(gStats[12], 1u, evictIdx);
            gEvictSlots[evictIdx] = slot;
        }
    }
}

[numthreads(64, 1, 1)]
void CSAllocateNewPages(uint3 dtid : SV_DispatchThreadID) {
    uint idx = dtid.x;
    if (idx >= VSM_PAGE_TABLE_ENTRIES) {
        return;
    }

    uint entry = gPageTable[idx];
    if ((entry & VSM_PAGE_FLAG_REQUESTED) == 0u || (entry & VSM_PAGE_FLAG_MAPPED) != 0u) {
        return;
    }

    uint dummy;
    uint physSlot = 0u;
    bool gotSlot = false;
    bool wasEvicted = false;

    uint freeCount = gStats[10];
    uint freeCursor;
    InterlockedAdd(gStats[11], 1u, freeCursor);
    if (freeCursor < freeCount) {
        physSlot = gFreeSlots[freeCursor];
        gotSlot = true;
    } else {
        uint evictCount = gStats[12];
        uint evictCursor;
        InterlockedAdd(gStats[13], 1u, evictCursor);
        if (evictCursor < evictCount) {
            physSlot = gEvictSlots[evictCursor];
            gotSlot = true;
            wasEvicted = true;
        }
    }

    if (!gotSlot || physSlot >= gScene.poolCapacity) {
        gPageTable[idx] = VSM_PAGE_FLAG_REQUESTED | VSM_PAGE_FLAG_OVERFLOW;
        InterlockedAdd(gStats[2], 1u, dummy);
        return;
    }

    if (wasEvicted) {
        VsmPhysicalPageMetaGpu oldMeta = gPhysicalMeta[physSlot];
        uint oldWx = VsmWrapPageCoord(oldMeta.worldPageX);
        uint oldWy = VsmWrapPageCoord(oldMeta.worldPageY);
        uint oldPtIdx = PageTableIndex(oldMeta.level, oldWx, oldWy);
        if (oldPtIdx < VSM_PAGE_TABLE_ENTRIES) {
            gPageTable[oldPtIdx] = 0u;
        }
        InterlockedAdd(gStats[8], 1u, dummy);
    } else {
        InterlockedAdd(gStats[9], 1u, dummy);
    }

    uint pagesPerAxis = max(gScene.poolPagesPerAxis, 1u);
    uint px = physSlot % pagesPerAxis;
    uint py = physSlot / pagesPerAxis;

    uint level = idx / VSM_PAGES_PER_LEVEL;
    uint rem = idx % VSM_PAGES_PER_LEVEL;
    uint wx = rem % VSM_VIRTUAL_PAGES;
    uint wy = rem / VSM_VIRTUAL_PAGES;
    int2 origin = gScene.levels[level].origin.xy;
    uint2 localPage = VsmWrappedToLocalPage(wx, wy, origin);
    int2 worldPage = VsmLocalToWorldPage(localPage.x, localPage.y, origin);

    gPageTable[idx] = PackPageTableEntry(
        VSM_PAGE_FLAG_REQUESTED | VSM_PAGE_FLAG_MAPPED | VSM_PAGE_FLAG_NEWLY_ALLOCATED, px, py);

    VsmPhysicalPageMetaGpu newMeta;
    newMeta.state = VSM_PHYS_STATE_ALLOCATED;
    newMeta.level = level;
    newMeta.worldPageX = worldPage.x;
    newMeta.worldPageY = worldPage.y;
    newMeta.lastUsedFrame = gScene.currentFrame;
    newMeta.flags = VSM_PHYS_FLAG_NEWLY_ALLOCATED;
    newMeta.pad0 = 0u;
    newMeta.pad1 = 0u;
    gPhysicalMeta[physSlot] = newMeta;

    uint renderSlot;
    InterlockedAdd(gStats[1], 1u, renderSlot);
    if (renderSlot < gScene.poolCapacity) {
        VsmAllocatedPage page;
        page.level = level;
        page.vx = localPage.x;
        page.vy = localPage.y;
        page.packedPhys = (px & 0xFFu) | ((py & 0xFFu) << 8u);
        gPagesToRender[renderSlot] = page;
    }
    InterlockedAdd(gStats[7], 1u, dummy);
}

[numthreads(8, 8, 1)]
void CSBuildShadowDraws(uint3 dtid : SV_DispatchThreadID) {
    uint pagesToRenderCount = min(gStats[1], gScene.poolCapacity);
    if (dtid.x == 0u && dtid.y == 0u) {
        VsmClearIndirectArgs clearArgs;
        clearArgs.vertexCountPerInstance = 6u;
        clearArgs.instanceCount = pagesToRenderCount;
        clearArgs.startVertexLocation = 0u;
        clearArgs.startInstanceLocation = 0u;
        gClearIndirectArgs[0] = clearArgs;
    }

    uint objIdx = dtid.x;
    uint allocIdx = dtid.y;
    if (objIdx >= gScene.objectCount || allocIdx >= pagesToRenderCount) {
        return;
    }

    VsmObjectGpu obj = gObjects[objIdx];
    if (obj.aabbMax.w < 0.5f) {
        return;
    }

    VsmAllocatedPage page = gPagesToRender[allocIdx];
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
