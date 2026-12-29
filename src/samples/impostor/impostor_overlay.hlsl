#include "impostor_common.hlsli"

ConstantBuffer<ImpostorSceneCB> gScene : register(b0);
Texture2D<float4> gAlbedoAtlas : register(t0);
Texture2D<float4> gNormalAtlas : register(t1);
Texture2D<float> gDepthAtlas : register(t2);
StructuredBuffer<uint2> gStrips : register(t3);
Texture2D<float> gOverdrawTex : register(t4);

SamplerState gLinearClamp : register(s0);
SamplerState gPointClamp : register(s1);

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

float4 PSAtlasPreview(VSOutput input) : SV_TARGET {
    float aspect = gScene.cameraPos.w; // packed viewport aspect ratio for overlay pass
    float2 p = input.uv;
    p.x = (p.x - 0.5f) * aspect + 0.5f;

    float2 atlasUv = (p - float2(0.08f, 0.06f)) / 0.88f;
    if (any(atlasUv < float2(0.0f, 0.0f)) || any(atlasUv > float2(1.0f, 1.0f))) {
        return float4(0.07f, 0.08f, 0.11f, 1.0f);
    }

    float3 col;
    if (gScene.atlasChannel == 0u) {
        float4 a = gAlbedoAtlas.SampleLevel(gLinearClamp, atlasUv, 0.0f);
        float3 checkerBg = ((uint(atlasUv.x * 64.0f) + uint(atlasUv.y * 64.0f)) & 1u)
            ? float3(0.14f, 0.15f, 0.18f)
            : float3(0.10f, 0.11f, 0.14f);
        col = lerp(checkerBg, a.rgb, a.a);
    } else if (gScene.atlasChannel == 1u) {
        col = gNormalAtlas.SampleLevel(gLinearClamp, atlasUv, 0.0f).rgb;
    } else {
        float d = gDepthAtlas.SampleLevel(gPointClamp, atlasUv, 0.0f);
        float vis = (d < 0.999f) ? pow(1.0f - d, 0.7f) : 0.06f;
        col = float3(vis, vis, vis);
    }

    float gridF = float(max(1u, gScene.atlasGrid));
    float2 cellF = atlasUv * gridF;
    uint2 tile = min(uint2(floor(cellF)), uint2(gScene.atlasGrid - 1u, gScene.atlasGrid - 1u));
    float2 localUv = frac(cellF);

    // Subtle tile grid borders
    if (localUv.x < 0.015f || localUv.x > 0.985f || localUv.y < 0.015f || localUv.y > 0.985f) {
        col = lerp(col, float3(0.45f, 0.52f, 0.65f), 0.55f);
    }

    // 8-Strip extracted silhouette box overlay
    if (gScene.showAtlasStrips != 0u) {
        uint tileIdx = tile.y * gScene.atlasGrid + tile.x;
        uint stripIdx = min(7u, uint(floor(localUv.y * 8.0f)));
        uint2 b = UnpackStrip(gStrips[tileIdx], stripIdx);
        if (b.x <= b.y) {
            float uMin = float(b.x) / 15.0f;
            float uMax = float(b.y) / 15.0f;
            float localStripV = frac(localUv.y * 8.0f);
            bool onLeftRight = (abs(localUv.x - uMin) < 0.018f || abs(localUv.x - uMax) < 0.018f) &&
                               (localUv.y >= float(stripIdx) / 8.0f && localUv.y <= float(stripIdx + 1u) / 8.0f);
            bool onTopBot = (localStripV < 0.08f || localStripV > 0.92f) &&
                            (localUv.x >= uMin && localUv.x <= uMax);
            if (onLeftRight || onTopBot) {
                col = lerp(col, float3(0.15f, 0.98f, 0.68f), 0.85f);
            }
        }
    }

    return float4(col, 1.0f);
}

float4 PSOverdrawResolve(VSOutput input) : SV_TARGET {
    float count = gOverdrawTex.SampleLevel(gPointClamp, input.uv, 0.0f);
    return float4(OverdrawHeatmapColor(count), 1.0f);
}
