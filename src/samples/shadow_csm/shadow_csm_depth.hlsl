#include "shadow_csm_common.hlsli"

ConstantBuffer<ShadowCsmSceneCB> gScene : register(b0);
ConstantBuffer<ObjectDrawConstants> gDraw : register(b1);

struct VSInput {
    float3 position : POSITION;
    float3 normal : NORMAL;
    float3 color : COLOR;
    uint materialFlags : TEXCOORD0;
};

float4 VSMain(VSInput input) : SV_POSITION {
    float4 worldPos = mul(float4(input.position, 1.0f), gDraw.world);
    return mul(worldPos, gScene.cascades[gDraw.cascadeIndex].lightViewProj);
}
