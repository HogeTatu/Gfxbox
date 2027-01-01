#ifndef VSM_COMMON_HLSLI
#define VSM_COMMON_HLSLI

static const uint VSM_PAGE_SIZE = 128u;
static const uint VSM_VIRTUAL_PAGES = 32u;
static const uint VSM_MAX_LEVELS = 6u;
static const uint VSM_PAGES_PER_LEVEL = VSM_VIRTUAL_PAGES * VSM_VIRTUAL_PAGES; // 1024
static const uint VSM_PAGE_TABLE_ENTRIES = VSM_MAX_LEVELS * VSM_PAGES_PER_LEVEL; // 6144
static const uint VSM_MAX_PHYSICAL_PAGES = 1024u; // 4096x4096 pool = 32x32 pages

static const uint VSM_PAGE_FLAG_REQUESTED = 1u;
static const uint VSM_PAGE_FLAG_MAPPED = 2u;
static const uint VSM_PAGE_FLAG_DIRTY = 4u;
static const uint VSM_PAGE_FLAG_NEWLY_ALLOCATED = 8u;
static const uint VSM_PAGE_FLAG_OVERFLOW = 16u;
static const uint VSM_PAGE_FLAG_DIRTY_REDRAWN = 32u;
static const uint VSM_PAGE_FLAGS_MASK = 0xFFu;

static const uint VSM_PHYS_STATE_FREE = 0u;
static const uint VSM_PHYS_STATE_ALLOCATED = 1u;

static const uint VSM_PHYS_FLAG_IDLE_CACHED = 0u;
static const uint VSM_PHYS_FLAG_HIT = 1u;
static const uint VSM_PHYS_FLAG_DIRTY_REDRAWN = 2u;
static const uint VSM_PHYS_FLAG_NEWLY_ALLOCATED = 3u;

static const uint VSM_VIZ_SHADED = 0u;
static const uint VSM_VIZ_SHADOW_FACTOR = 1u;
static const uint VSM_VIZ_CLIPMAP_LEVEL = 2u;
static const uint VSM_VIZ_VIRTUAL_PAGE_GRID = 3u;
static const uint VSM_VIZ_PHYSICAL_POOL_PREVIEW = 4u;
static const uint VSM_VIZ_CACHE_STATUS = 5u;

static const uint VSM_FILTER_HARD = 0u;
static const uint VSM_FILTER_PCF3X3 = 1u;

struct VsmClipmapLevelGpu {
    row_major float4x4 lightViewProj;
    float4 params; // x = worldSize, y = pageWorldSize, z = texelWorldSize, w = orthoDepth
    int4 origin;   // xy = currOrigin (pageOriginX, pageOriginY), zw = prevOrigin
};

struct VsmSceneCB {
    row_major float4x4 cameraView;
    row_major float4x4 cameraViewProj;
    row_major float4x4 invCameraViewProj;
    VsmClipmapLevelGpu levels[VSM_MAX_LEVELS];

    float4 cameraPos; // xyz = world pos, w = tanHalfFovY
    float4 lightDir;  // xyz = normalized dir toward light, w = clipmapLodBias

    uint viewportWidth;
    uint viewportHeight;
    uint levelCount;
    uint poolResolution;

    uint poolPagesPerAxis;
    uint poolCapacity;
    uint objectCount;
    uint maxDrawJobs;

    uint vizMode;
    uint filterMode;
    float constantBias;
    float slopeScaledBias;

    float normalOffsetBias;
    float level0WorldSize;
    uint currentFrame;
    uint forceFullInvalidate;

    uint enablePageCache;
    uint activeDynamicCount;
    uint pad0;
    uint pad1;
};

struct VsmObjectGpu {
    row_major float4x4 world;
    float4 aabbMin;     // xyz = world min, w = isDynamic
    float4 aabbMax;     // xyz = world max, w = isActive
    float4 prevAabbMin; // xyz = prev frame world min, w = dynamic index
    float4 prevAabbMax; // xyz = prev frame world max, w = movedFlag
    float4 color;       // rgb = albedo, a = checkerPatternFlag
    uint indexCount;
    uint startIndex;
    int baseVertex;
    uint pad0;
};

struct VsmPhysicalPageMetaGpu {
    uint state;         // 0=Free, 1=Allocated
    uint level;
    int worldPageX;
    int worldPageY;
    uint lastUsedFrame;
    uint flags;         // 0=Idle/Cached, 1=Hit, 2=DirtyRedrawn, 3=NewlyAllocated
    uint pad0;
    uint pad1;
};

struct VsmAllocatedPage {
    uint level;
    uint vx;
    uint vy;
    uint packedPhys; // bits 0..7 = px, bits 8..15 = py
};

struct VsmDrawJob {
    uint objectIndex;
    uint level;
    uint vx;
    uint vy;
    uint px;
    uint py;
    uint pad0;
    uint pad1;
};

struct VsmClearIndirectArgs {
    uint vertexCountPerInstance;
    uint instanceCount;
    uint startVertexLocation;
    uint startInstanceLocation;
};

struct VsmShadowIndirectCommand {
    uint jobIndex;
    uint indexCountPerInstance;
    uint instanceCount;
    uint startIndexLocation;
    int baseVertexLocation;
    uint startInstanceLocation;
};

uint PackPageTableEntry(uint flags, uint px, uint py) {
    return (flags & VSM_PAGE_FLAGS_MASK) | ((px & 0xFFu) << 8u) | ((py & 0xFFu) << 16u);
}

uint2 UnpackPhysPage(uint entry) {
    return uint2((entry >> 8u) & 0xFFu, (entry >> 16u) & 0xFFu);
}

uint PageTableIndex(uint level, uint vx, uint vy) {
    return level * VSM_PAGES_PER_LEVEL + vy * VSM_VIRTUAL_PAGES + vx;
}

uint VsmWrapPageCoord(int worldPageCoord) {
    return uint(worldPageCoord) & (VSM_VIRTUAL_PAGES - 1u);
}

// Note: LightNdcToUv flips Y so localY = 0 corresponds to maxY = origin.y + 31 and localY = 31 to minY = origin.y.
int2 VsmLocalToWorldPage(uint localX, uint localY, int2 origin) {
    return int2(origin.x + int(localX), origin.y + int((VSM_VIRTUAL_PAGES - 1u) - localY));
}

uint2 VsmLocalToWrappedPage(uint localX, uint localY, int2 origin) {
    int2 wp = VsmLocalToWorldPage(localX, localY, origin);
    return uint2(VsmWrapPageCoord(wp.x), VsmWrapPageCoord(wp.y));
}

uint2 VsmWrappedToLocalPage(uint wrappedX, uint wrappedY, int2 origin) {
    uint mask = VSM_VIRTUAL_PAGES - 1u;
    uint lx = (wrappedX - VsmWrapPageCoord(origin.x)) & mask;
    uint lyFromBottom = (wrappedY - VsmWrapPageCoord(origin.y)) & mask;
    return uint2(lx, mask - lyFromBottom);
}

bool IsVsmPageInvalidatedByScroll(int2 prevOrigin, int2 currOrigin, uint wrappedX, uint wrappedY) {
    uint mask = VSM_VIRTUAL_PAGES - 1u;
    int prevLocalX = int((wrappedX - VsmWrapPageCoord(prevOrigin.x)) & mask);
    int prevLocalY = int((wrappedY - VsmWrapPageCoord(prevOrigin.y)) & mask);
    int prevWorldX = prevOrigin.x + prevLocalX;
    int prevWorldY = prevOrigin.y + prevLocalY;
    return prevWorldX < currOrigin.x || prevWorldX >= (currOrigin.x + int(VSM_VIRTUAL_PAGES)) ||
           prevWorldY < currOrigin.y || prevWorldY >= (currOrigin.y + int(VSM_VIRTUAL_PAGES));
}

float2 ComputeVsmPageLocalNdc(float2 lightNdc, uint vx, uint vy) {
    float p = float(VSM_VIRTUAL_PAGES);
    float localX = lightNdc.x * p + p - (2.0f * float(vx) + 1.0f);
    float localY = lightNdc.y * p - p + (2.0f * float(vy) + 1.0f);
    return float2(localX, localY);
}

float2 RemapVsmPageLocalToPoolNdc(float2 localNdc, uint px, uint py, uint poolPagesPerAxis) {
    float p = float(max(poolPagesPerAxis, 1u));
    float poolX = -1.0f + (2.0f * float(px) + 1.0f + localNdc.x) / p;
    float poolY =  1.0f - (2.0f * float(py) + 1.0f - localNdc.y) / p;
    return float2(poolX, poolY);
}

float2 LightNdcToUv(float2 ndc) {
    return float2(ndc.x * 0.5f + 0.5f, 0.5f - ndc.y * 0.5f);
}

uint SelectVsmClipmapLevel(float3 worldPos, VsmSceneCB scene) {
    float viewDist = length(worldPos - scene.cameraPos.xyz);
    float tanHalfFovY = max(scene.cameraPos.w, 1e-4f);
    float vpHeight = float(max(scene.viewportHeight, 1u));
    float pixelWorld = (2.0f * viewDist * tanHalfFovY) / vpHeight;

    float texel0 = max(scene.level0WorldSize, 1.0f) / float(VSM_VIRTUAL_PAGES * VSM_PAGE_SIZE);
    float lodBias = scene.lightDir.w;
    float rawLevel = floor(log2(max(pixelWorld / texel0, 1e-6f)) + lodBias);

    uint maxLv = max(scene.levelCount, 1u) - 1u;
    uint level = uint(clamp(rawLevel, 0.0f, float(maxLv)));

    // Promote to a coarser level if worldPos projects outside [0, 1]^2 virtual UV.
    [loop]
    while (level < maxLv) {
        float4 lc = mul(float4(worldPos, 1.0f), scene.levels[level].lightViewProj);
        float2 uv = LightNdcToUv(lc.xy);
        if (all(uv >= float2(0.0f, 0.0f)) && all(uv < float2(1.0f, 1.0f))) {
            break;
        }
        ++level;
    }
    return level;
}

float3 ClipmapLevelColor(uint level) {
    if (level == 0u) return float3(0.95f, 0.28f, 0.26f); // Red
    if (level == 1u) return float3(0.28f, 0.88f, 0.36f); // Green
    if (level == 2u) return float3(0.24f, 0.56f, 0.98f); // Blue
    if (level == 3u) return float3(0.95f, 0.82f, 0.22f); // Yellow
    if (level == 4u) return float3(0.90f, 0.42f, 0.92f); // Orchid
    return float3(0.22f, 0.88f, 0.86f);                  // Cyan
}

float3 HashPageColor(uint level, uint vx, uint vy) {
    uint h = level * 73856093u ^ vx * 19349663u ^ vy * 83492791u;
    h = (h ^ (h >> 16u)) * 0x45d9f3bu;
    h = (h ^ (h >> 16u)) * 0x45d9f3bu;
    h = h ^ (h >> 16u);
    float r = float((h >>  0u) & 0xFFu) / 255.0f;
    float g = float((h >>  8u) & 0xFFu) / 255.0f;
    float b = float((h >> 16u) & 0xFFu) / 255.0f;
    return lerp(float3(0.20f, 0.20f, 0.22f), float3(r, g, b), 0.78f);
}

#endif // VSM_COMMON_HLSLI
