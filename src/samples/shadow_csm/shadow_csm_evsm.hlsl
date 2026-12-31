#include "shadow_csm_common.hlsli"

ConstantBuffer<EvsmBlurConstants> gEvsm : register(b0);
Texture2DArray<float> gDepthMap : register(t0);
Texture2DArray<float4> gInMoments : register(t1);
RWTexture2DArray<float4> gOutMoments : register(u0);

[numthreads(8, 8, 1)]
void CSConvertAndBlurH(uint3 dtid : SV_DispatchThreadID) {
    if (dtid.x >= gEvsm.resolution || dtid.y >= gEvsm.resolution || dtid.z >= gEvsm.cascadeCount) {
        return;
    }

    int radius = clamp(gEvsm.blurRadius, 0, 8);
    if (radius == 0) {
        float depth = gDepthMap.Load(int4(int(dtid.x), int(dtid.y), int(dtid.z), 0));
        gOutMoments[dtid] = ComputeEvsm4Moments(depth, gEvsm.posExponent, gEvsm.negExponent);
        return;
    }

    float sigma = max(0.5f, float(radius) * 0.5f);
    float invTwoSigmaSq = 1.0f / (2.0f * sigma * sigma);
    int maxCoord = int(gEvsm.resolution) - 1;

    float4 sum = float4(0.0f, 0.0f, 0.0f, 0.0f);
    float weightSum = 0.0f;

    [loop]
    for (int i = -radius; i <= radius; ++i) {
        int sx = clamp(int(dtid.x) + i, 0, maxCoord);
        float w = exp(-float(i * i) * invTwoSigmaSq);
        float depth = gDepthMap.Load(int4(sx, int(dtid.y), int(dtid.z), 0));
        sum += ComputeEvsm4Moments(depth, gEvsm.posExponent, gEvsm.negExponent) * w;
        weightSum += w;
    }

    gOutMoments[dtid] = sum / max(weightSum, 1e-6f);
}

[numthreads(8, 8, 1)]
void CSBlurV(uint3 dtid : SV_DispatchThreadID) {
    if (dtid.x >= gEvsm.resolution || dtid.y >= gEvsm.resolution || dtid.z >= gEvsm.cascadeCount) {
        return;
    }

    int radius = clamp(gEvsm.blurRadius, 0, 8);
    if (radius == 0) {
        gOutMoments[dtid] = gInMoments.Load(int4(int(dtid.x), int(dtid.y), int(dtid.z), 0));
        return;
    }

    float sigma = max(0.5f, float(radius) * 0.5f);
    float invTwoSigmaSq = 1.0f / (2.0f * sigma * sigma);
    int maxCoord = int(gEvsm.resolution) - 1;

    float4 sum = float4(0.0f, 0.0f, 0.0f, 0.0f);
    float weightSum = 0.0f;

    [loop]
    for (int i = -radius; i <= radius; ++i) {
        int sy = clamp(int(dtid.y) + i, 0, maxCoord);
        float w = exp(-float(i * i) * invTwoSigmaSq);
        sum += gInMoments.Load(int4(int(dtid.x), sy, int(dtid.z), 0)) * w;
        weightSum += w;
    }

    gOutMoments[dtid] = sum / max(weightSum, 1e-6f);
}
