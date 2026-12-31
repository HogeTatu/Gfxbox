#include "vsm_common.hlsli"

ConstantBuffer<VsmSceneCB> gScene : register(b0);

cbuffer DrawObjCB : register(b1) {
    uint gObjectIndex;
    uint3 gDrawPad;
};

StructuredBuffer<VsmObjectGpu> gObjects : register(t0);

struct VSInput {
    float3 position : POSITION;
    float3 normal : NORMAL;
    float3 color : COLOR;
    uint materialFlags : TEXCOORD0;
};

float4 VSMain(VSInput input) : SV_POSITION {
    VsmObjectGpu obj = gObjects[gObjectIndex];
    float4 worldPos = mul(float4(input.position, 1.0f), obj.world);
    return mul(worldPos, gScene.cameraViewProj);
}
