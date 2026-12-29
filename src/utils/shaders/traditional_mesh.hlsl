struct GpuInstanceData {
    row_major float4x4 world;
    float4 worldBoundsSphere;
};

struct TraditionalSceneCB {
    row_major float4x4 viewProj;
    float4 cameraPos;
    uint wireframeMode;
    uint pad0;
    uint pad1;
    uint pad2;
};

ConstantBuffer<TraditionalSceneCB> gScene : register(b0);
StructuredBuffer<GpuInstanceData> gInstances : register(t0);

struct VSInput {
    float3 position : POSITION;
    float3 normal : NORMAL;
};

struct VSOutput {
    float4 position : SV_POSITION;
    float3 worldPos : TEXCOORD0;
    float3 worldNormal : TEXCOORD1;
};

VSOutput VSMain(VSInput input, uint instanceId : SV_InstanceID) {
    GpuInstanceData inst = gInstances[instanceId];
    float4 worldPos = mul(float4(input.position, 1.0f), inst.world);
    float3 worldNormal = normalize(mul(float4(input.normal, 0.0f), inst.world).xyz);

    VSOutput outV;
    outV.position = mul(worldPos, gScene.viewProj);
    outV.worldPos = worldPos.xyz;
    outV.worldNormal = worldNormal;
    return outV;
}

float4 PSMain(VSOutput input) : SV_TARGET {
    if (gScene.wireframeMode != 0) {
        return float4(0.35f, 0.88f, 1.0f, 1.0f);
    }

    float3 N = normalize(input.worldNormal);
    float3 V = normalize(gScene.cameraPos.xyz - input.worldPos);
    float3 L = normalize(float3(0.55f, 0.78f, 0.45f));
    float3 H = normalize(L + V);

    float ndotl = saturate(dot(N, L));
    float hemi = 0.5f + 0.5f * N.y;

    float3 albedo = float3(0.76f, 0.79f, 0.84f);
    float3 ambient = lerp(float3(0.08f, 0.09f, 0.12f), float3(0.22f, 0.25f, 0.30f), hemi);
    float spec = pow(saturate(dot(N, H)), 48.0f) * 0.25f;
    float3 color = albedo * (ambient + ndotl * 0.85f) + float3(spec, spec, spec);
    return float4(color, 1.0f);
}
