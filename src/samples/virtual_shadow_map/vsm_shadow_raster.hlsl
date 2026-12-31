#include "vsm_common.hlsli"

ConstantBuffer<VsmSceneCB> gScene : register(b0);

cbuffer DrawJobCB : register(b1) {
    uint gJobIndex;
    uint3 gJobPad;
};

StructuredBuffer<VsmAllocatedPage> gAllocatedPages : register(t0);
StructuredBuffer<VsmObjectGpu> gObjects : register(t1);
StructuredBuffer<VsmDrawJob> gDrawJobs : register(t2);

struct VSInput {
    float3 position : POSITION;
    float3 normal : NORMAL;
    float3 color : COLOR;
    uint materialFlags : TEXCOORD0;
};

struct VSShadowOutput {
    float4 position : SV_POSITION;
    float4 clipDist : SV_ClipDistance0;
};

float4 VSClearTile(uint vid : SV_VertexID, uint iid : SV_InstanceID) : SV_POSITION {
    static const float2 kQuad[6] = {
        float2(-1.0f, -1.0f),
        float2( 1.0f, -1.0f),
        float2( 1.0f,  1.0f),
        float2(-1.0f, -1.0f),
        float2( 1.0f,  1.0f),
        float2(-1.0f,  1.0f),
    };

    VsmAllocatedPage page = gAllocatedPages[iid];
    uint px = page.packedPhys & 0xFFu;
    uint py = (page.packedPhys >> 8u) & 0xFFu;
    float2 poolNdc = RemapVsmPageLocalToPoolNdc(kQuad[vid], px, py, gScene.poolPagesPerAxis);
    return float4(poolNdc, 1.0f, 1.0f);
}

VSShadowOutput VSShadow(VSInput input) {
    VsmDrawJob job = gDrawJobs[gJobIndex];
    VsmObjectGpu obj = gObjects[job.objectIndex];

    float4 worldPos = mul(float4(input.position, 1.0f), obj.world);
    float4 lightClip = mul(worldPos, gScene.levels[job.level].lightViewProj);
    float2 localNdc = ComputeVsmPageLocalNdc(lightClip.xy, job.vx, job.vy);
    float2 poolNdc = RemapVsmPageLocalToPoolNdc(localNdc, job.px, job.py, gScene.poolPagesPerAxis);

    VSShadowOutput outV;
    // Pancaking: clamp near depth to 0 while DepthClipEnable = FALSE keeps casters in front of near plane.
    outV.position = float4(poolNdc, max(lightClip.z, 0.0f), 1.0f);
    outV.clipDist = float4(
        localNdc.x + 1.0f,
        1.0f - localNdc.x,
        localNdc.y + 1.0f,
        1.0f - localNdc.y);
    return outV;
}
