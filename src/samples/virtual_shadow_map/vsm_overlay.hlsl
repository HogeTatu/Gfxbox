#include "vsm_common.hlsli"

ConstantBuffer<VsmSceneCB> gScene : register(b0);
Texture2D<float> gPhysicalPool : register(t0);
StructuredBuffer<uint> gStats : register(t1);
StructuredBuffer<VsmPhysicalPageMetaGpu> gPhysicalMeta : register(t2);
SamplerState gPointClamp : register(s0);

struct VSOutput {
    float4 position : SV_POSITION;
    float2 uv : TEXCOORD0;
};

VSOutput VSMain(uint vid : SV_VertexID) {
    float2 pos = float2((vid == 1u) ? 3.0f : -1.0f, (vid == 2u) ? 3.0f : -1.0f);
    VSOutput outV;
    outV.position = float4(pos, 0.0f, 1.0f);
    outV.uv = float2(pos.x * 0.5f + 0.5f, 0.5f - pos.y * 0.5f);
    return outV;
}

float3 StatusColorForFlags(uint flags) {
    if (flags == VSM_PHYS_FLAG_HIT)            return float3(0.22f, 0.85f, 0.36f); // Green
    if (flags == VSM_PHYS_FLAG_DIRTY_REDRAWN)  return float3(0.95f, 0.24f, 0.20f); // Red
    if (flags == VSM_PHYS_FLAG_NEWLY_ALLOCATED)return float3(0.95f, 0.82f, 0.18f); // Yellow
    return float3(0.24f, 0.52f, 0.92f);                                            // Blue (Idle/Cached)
}

float4 PSPoolPreview(VSOutput input) : SV_TARGET {
    float aspect = float(max(gScene.viewportWidth, 1u)) / float(max(gScene.viewportHeight, 1u));
    float2 p = input.uv;
    p.x = (p.x - 0.5f) * aspect + 0.5f;

    float2 boardUv = (p - float2(0.05f, 0.05f)) / 0.90f;
    if (any(boardUv < float2(0.0f, 0.0f)) || any(boardUv > float2(1.0f, 1.0f))) {
        return float4(0.07f, 0.08f, 0.11f, 1.0f);
    }

    uint pagesPerAxis = max(gScene.poolPagesPerAxis, 1u);
    float2 tileF = boardUv * float(pagesPerAxis);
    uint2 tile = min(uint2(floor(tileF)), uint2(pagesPerAxis - 1u, pagesPerAxis - 1u));
    float2 localUv = frac(tileF);
    uint tileIdx = tile.y * pagesPerAxis + tile.x;

    VsmPhysicalPageMetaGpu meta = gPhysicalMeta[tileIdx];
    bool isAllocated = (meta.state == VSM_PHYS_STATE_ALLOCATED);

    float3 col;
    float3 statusCol = isAllocated ? StatusColorForFlags(meta.flags) : float3(0.25f, 0.27f, 0.32f);
    if (isAllocated) {
        float d = gPhysicalPool.SampleLevel(gPointClamp, boardUv, 0.0f);
        float vis = (d < 0.9999f) ? saturate(pow(1.0f - d, 0.65f)) : 0.08f;
        col = float3(vis * 0.92f, vis * 0.96f, vis);
        // Subtle status header band along top edge of each tile
        if (localUv.y < 0.12f) {
            col = lerp(col, statusCol, 0.80f);
        }
    } else {
        float hatch = step(0.5f, frac((tileF.x + tileF.y) * 4.0f));
        col = lerp(float3(0.09f, 0.10f, 0.13f), float3(0.14f, 0.12f, 0.15f), hatch);
    }

    // Tile grid border
    float borderThickness = max(0.02f, 0.03f * (float(pagesPerAxis) / 16.0f));
    float edge = min(min(localUv.x, 1.0f - localUv.x), min(localUv.y, 1.0f - localUv.y));
    if (edge < borderThickness) {
        col = lerp(col, statusCol, isAllocated ? 0.85f : 0.70f);
    }

    // Outer frame border
    float outerEdge = min(min(boardUv.x, 1.0f - boardUv.x), min(boardUv.y, 1.0f - boardUv.y));
    if (outerEdge < 0.004f) {
        col = (gStats[2] > 0u) ? float3(0.95f, 0.15f, 0.80f) : float3(0.45f, 0.62f, 0.88f);
    }

    return float4(col, 1.0f);
}
