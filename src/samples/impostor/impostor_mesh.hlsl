#include "impostor_common.hlsli"

struct MeshMaterialCB {
    float4 baseColorFactor;
    float alphaCutoff;
    uint useAlphaMask;
    uint2 pad;
};

ConstantBuffer<ImpostorSceneCB> gScene : register(b0);
StructuredBuffer<ImpostorInstanceData> gInstances : register(t0);
ConstantBuffer<MeshMaterialCB> gMaterial : register(b1);
Texture2D<float4> gAlbedoTex : register(t1);
SamplerState gLinearWrap : register(s0);

struct VSInput {
    float3 position : POSITION;
    float3 normal : NORMAL;
    float3 color : COLOR;
    float2 uv : TEXCOORD;
};

struct VSOutput {
    float4 position : SV_POSITION;
    float3 worldPos : TEXCOORD0;
    float3 worldNormal : TEXCOORD1;
    float3 color : TEXCOORD2;
    float2 uv : TEXCOORD3;
    float viewDist : TEXCOORD4;
};

VSOutput VSMain(VSInput input, uint instanceId : SV_InstanceID) {
    ImpostorInstanceData inst = gInstances[instanceId];
    float4 worldPos = mul(float4(input.position, 1.0f), inst.world);
    float3 worldNormal = SafeNormalize(mul(float4(input.normal, 0.0f), inst.world).xyz);

    VSOutput outV;
    outV.position = mul(worldPos, gScene.viewProj);
    outV.worldPos = worldPos.xyz;
    outV.worldNormal = worldNormal;
    outV.color = input.color;
    outV.uv = input.uv;
    outV.viewDist = length(gScene.cameraPos.xyz - worldPos.xyz);
    return outV;
}

float4 PSMain(VSOutput input) : SV_TARGET {
    float4 tex = gAlbedoTex.Sample(gLinearWrap, input.uv);
    float alpha = tex.a * gMaterial.baseColorFactor.a;
    if (gMaterial.useAlphaMask != 0u && alpha < gMaterial.alphaCutoff) {
        discard;
    }

    if (gScene.vizMode == IMPOSTOR_VIZ_WIREFRAME) {
        return float4(0.35f, 0.88f, 1.0f, 1.0f);
    }

    float3 N = SafeNormalize(input.worldNormal);
    if (gScene.vizMode == IMPOSTOR_VIZ_NORMAL) {
        return float4(N * 0.5f + 0.5f, 1.0f);
    }
    if (gScene.vizMode == IMPOSTOR_VIZ_DEPTH) {
        float d = saturate(input.position.z);
        float vis = pow(1.0f - d, 0.35f);
        return float4(vis, vis, vis, 1.0f);
    }

    float3 baseColor = input.color * gMaterial.baseColorFactor.rgb * tex.rgb;
    float3 col = EvaluateShading(baseColor, N, input.worldPos, gScene.cameraPos.xyz, gScene.lightDir.xyz);
    return float4(col, 1.0f);
}

float4 PSOverdraw(VSOutput input) : SV_TARGET {
    float4 tex = gAlbedoTex.Sample(gLinearWrap, input.uv);
    if (gMaterial.useAlphaMask != 0u && (tex.a * gMaterial.baseColorFactor.a) < gMaterial.alphaCutoff) {
        discard;
    }
    return float4(1.0f, 0.0f, 0.0f, 1.0f);
}
