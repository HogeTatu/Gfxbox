struct BakeCB {
    row_major float4x4 viewProj;
};

ConstantBuffer<BakeCB> gBake : register(b0);

struct VSInput {
    float3 position : POSITION;
    float3 normal : NORMAL;
    float3 color : COLOR;
};

struct VSOutput {
    float4 position : SV_POSITION;
    float3 objNormal : TEXCOORD0;
    float3 color : TEXCOORD1;
};

struct PSOutput {
    float4 albedoAlpha : SV_TARGET0;
    float4 objNormal : SV_TARGET1;
    float linearDepth : SV_TARGET2;
};

VSOutput VSMain(VSInput input) {
    VSOutput outV;
    outV.position = mul(float4(input.position, 1.0f), gBake.viewProj);
    outV.objNormal = input.normal;
    outV.color = input.color;
    return outV;
}

PSOutput PSMain(VSOutput input) {
    PSOutput outP;
    float3 n = normalize(input.objNormal);
    outP.albedoAlpha = float4(input.color, 1.0f);
    outP.objNormal = float4(n * 0.5f + 0.5f, 1.0f);
    outP.linearDepth = saturate(input.position.z);
    return outP;
}
