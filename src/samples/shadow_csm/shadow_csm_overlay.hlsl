#include "shadow_csm_common.hlsli"

ConstantBuffer<ShadowCsmSceneCB> gScene : register(b0);
Texture2DArray<float> gShadowMap : register(t0);
Texture2DArray<float4> gEvsmMomentsArray : register(t1);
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

float4 PSCascadePreview(VSOutput input) : SV_TARGET {
    float aspect = gScene.cameraPos.w;
    float2 p = input.uv;
    p.x = (p.x - 0.5f) * aspect + 0.5f;

    float2 boardUv = (p - float2(0.04f, 0.04f)) / 0.92f;
    if (any(boardUv < float2(0.0f, 0.0f)) || any(boardUv > float2(1.0f, 1.0f))) {
        return float4(0.07f, 0.08f, 0.11f, 1.0f);
    }

    float2 cellF = boardUv * 2.0f;
    uint2 tile = min(uint2(floor(cellF)), uint2(1u, 1u));
    uint cascadeIdx = tile.y * 2u + tile.x;
    float2 localUv = frac(cellF);

    // Gap between tiles
    if (localUv.x < 0.02f || localUv.x > 0.98f || localUv.y < 0.02f || localUv.y > 0.98f) {
        return float4(0.07f, 0.08f, 0.11f, 1.0f);
    }

    float2 sampleUv = (localUv - 0.02f) / 0.96f;
    bool active = cascadeIdx < gScene.cascadeCount;

    float3 col = float3(0.0f, 0.0f, 0.0f);
    if (gScene.previewChannel == PREVIEW_CHANNEL_EVSM_POS) {
        float4 m = gEvsmMomentsArray.SampleLevel(gPointClamp, float3(sampleUv, float(cascadeIdx)), 0.0f);
        float w = log(max(m.x, 1e-6f)) / max(gScene.evsmPosExponent, 1e-3f);
        float d = saturate(0.5f * w + 0.5f);
        float vis = (d < 0.9999f) ? saturate(pow(1.0f - d, 0.75f)) : 0.05f;
        col = active ? float3(vis, vis, vis) : float3(vis * 0.25f, vis * 0.25f, vis * 0.28f);
    } else if (gScene.previewChannel == PREVIEW_CHANNEL_EVSM_VAR) {
        float4 m = gEvsmMomentsArray.SampleLevel(gPointClamp, float3(sampleUv, float(cascadeIdx)), 0.0f);
        float invMean = 1.0f / max(abs(m.x), 1e-6f);
        float relVar = max(0.0f, (m.y * invMean) * invMean - 1.0f);
        float heat = saturate(sqrt(relVar) * 1.5f);
        float3 heatCol = PenumbraHeatmapColor(heat);
        col = active ? heatCol : heatCol * 0.28f;
    } else {
        float d = gShadowMap.SampleLevel(gPointClamp, float3(sampleUv, float(cascadeIdx)), 0.0f);
        float vis = (d < 0.9999f) ? saturate(pow(1.0f - d, 0.75f)) : 0.05f;
        col = active ? float3(vis, vis, vis) : float3(vis * 0.25f, vis * 0.25f, vis * 0.28f);
    }

    // Cascade-colored tile frame border
    bool onBorder = sampleUv.x < 0.015f || sampleUv.x > 0.985f || sampleUv.y < 0.015f || sampleUv.y > 0.985f;
    if (onBorder) {
        float3 borderCol = active ? CascadeDebugColor(cascadeIdx) : float3(0.28f, 0.30f, 0.35f);
        col = lerp(col, borderCol, 0.90f);
    }

    return float4(col, 1.0f);
}
