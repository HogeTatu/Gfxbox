#include "shadow_csm_common.hlsli"

ConstantBuffer<ShadowCsmSceneCB> gScene : register(b0);
ConstantBuffer<ObjectDrawConstants> gDraw : register(b1);
Texture2DArray<float> gShadowMap : register(t0);
Texture2DArray<float4> gEvsmMomentsArray : register(t1);

SamplerComparisonState gShadowCmpSampler : register(s0);
SamplerState gPointClamp : register(s1);
SamplerState gLinearClamp : register(s2);

struct VSInput {
    float3 position : POSITION;
    float3 normal : NORMAL;
    float3 color : COLOR;
    uint materialFlags : TEXCOORD0;
};

struct VSOutput {
    float4 position : SV_POSITION;
    float3 worldPos : TEXCOORD0;
    float3 worldNormal : TEXCOORD1;
    float3 color : COLOR0;
    float viewDepth : TEXCOORD2;
    nointerpolation uint materialFlags : TEXCOORD3;
};

VSOutput VSMain(VSInput input) {
    float4 worldPos = mul(float4(input.position, 1.0f), gDraw.world);
    float3 worldNormal = normalize(mul(float4(input.normal, 0.0f), gDraw.world).xyz);
    float4 viewPos = mul(worldPos, gScene.cameraView);

    VSOutput outV;
    outV.position = mul(worldPos, gScene.cameraViewProj);
    outV.worldPos = worldPos.xyz;
    outV.worldNormal = worldNormal;
    outV.color = input.color;
    outV.viewDepth = -viewPos.z;
    outV.materialFlags = input.materialFlags;
    return outV;
}

float EvaluateShadowHard(uint cascadeIdx, float2 uv, float compareDepth) {
    return gShadowMap.SampleCmpLevelZero(gShadowCmpSampler, float3(uv, float(cascadeIdx)), compareDepth);
}

float EvaluateShadowPcf(
    uint cascadeIdx,
    float2 uv,
    float compareDepth,
    float filterRadiusUv,
    uint sampleCount,
    float rotAngle) {
    uint count = (sampleCount > 16u) ? 32u : 16u;
    float sum = 0.0f;
    [loop]
    for (uint i = 0u; i < count; ++i) {
        float2 offset = Rotate2D(kPoissonDisk32[i], rotAngle) * filterRadiusUv;
        sum += gShadowMap.SampleCmpLevelZero(
            gShadowCmpSampler, float3(uv + offset, float(cascadeIdx)), compareDepth);
    }
    return sum / float(count);
}

float EvaluateShadowPcss(
    uint cascadeIdx,
    float2 uv,
    float compareDepth,
    float orthoWidth,
    float rotAngle,
    out float outPenumbraNorm) {
    uint blockerCount = (gScene.pcssBlockerSamples > 8u) ? 16u : 8u;
    float lightSizeUv = gScene.pcssLightSize / max(orthoWidth, 0.1f);
    float searchRadiusUv = clamp(lightSizeUv * 1.5f, 1.0f / float(max(gScene.shadowMapResolution, 1u)), 0.08f);

    float blockerSum = 0.0f;
    uint blockers = 0u;
    [loop]
    for (uint i = 0u; i < blockerCount; ++i) {
        // Spread samples across the 32-tap disk evenly
        uint tapIdx = (blockerCount == 8u) ? (i * 4u) : (i * 2u);
        float2 offset = Rotate2D(kPoissonDisk32[tapIdx], rotAngle) * searchRadiusUv;
        float d = gShadowMap.SampleLevel(gPointClamp, float3(uv + offset, float(cascadeIdx)), 0.0f);
        if (d < compareDepth) {
            blockerSum += d;
            ++blockers;
        }
    }

    if (blockers == 0u) {
        outPenumbraNorm = 0.0f;
        return 1.0f;
    }

    float avgBlocker = blockerSum / float(blockers);
    float depthDiff = max(0.0f, compareDepth - avgBlocker);
    // In orthographic light space, depthDiff scales linearly with blocker distance.
    float penumbraUv = max(
        gScene.pcssMinPenumbra / float(max(gScene.shadowMapResolution, 1u)),
        lightSizeUv * (depthDiff / max(0.015f, 1.0f - avgBlocker)) * 2.5f);
    penumbraUv = clamp(penumbraUv, 0.5f / float(max(gScene.shadowMapResolution, 1u)), 0.06f);

    outPenumbraNorm = saturate(penumbraUv / 0.025f);
    return EvaluateShadowPcf(cascadeIdx, uv, compareDepth, penumbraUv, gScene.pcssFilterSamples, rotAngle);
}

float SampleCascadeShadow(
    uint cascadeIdx,
    float3 worldPos,
    float3 worldNormal,
    float ndotl,
    float2 pixelPos,
    out float outPenumbraNorm) {
    outPenumbraNorm = 0.0f;

    CascadeGpu c = gScene.cascades[cascadeIdx];
    float texelWorldSize = c.splitParams.z;
    float orthoWidth = c.splitParams.w;

    float3 biasedPos = worldPos + worldNormal * (gScene.normalOffsetBias * texelWorldSize);
    float4 lightClip = mul(float4(biasedPos, 1.0f), c.lightViewProj);
    float3 lightNdc = lightClip.xyz / max(lightClip.w, 1e-6f);

    float2 uv = float2(lightNdc.x * 0.5f + 0.5f, 0.5f - lightNdc.y * 0.5f);
    if (any(uv < float2(0.0f, 0.0f)) || any(uv > float2(1.0f, 1.0f)) || lightNdc.z < 0.0f || lightNdc.z > 1.0f) {
        return 1.0f;
    }

    float sinTheta = sqrt(saturate(1.0f - ndotl * ndotl));
    float tanTheta = sinTheta / max(ndotl, 0.05f);
    float depthBias = clamp(gScene.constantBias + gScene.slopeScaledBias * tanTheta, 0.0f, 0.02f);
    float compareDepth = lightNdc.z - depthBias;

    float rotAngle = (gScene.enableIgnRotation != 0u)
        ? (InterleavedGradientNoise(pixelPos) * 6.2831853f)
        : 0.0f;

    if (gScene.filterMethod == FILTER_HARD) {
        return EvaluateShadowHard(cascadeIdx, uv, compareDepth);
    }
    if (gScene.filterMethod == FILTER_PCF) {
        float radiusUv = gScene.pcfFilterRadius / float(max(gScene.shadowMapResolution, 1u));
        outPenumbraNorm = saturate(radiusUv / 0.025f);
        return EvaluateShadowPcf(cascadeIdx, uv, compareDepth, radiusUv, gScene.pcfSampleCount, rotAngle);
    }
    if (gScene.filterMethod == FILTER_EVSM4) {
        float4 moments = gEvsmMomentsArray.SampleLevel(gLinearClamp, float3(uv, float(cascadeIdx)), 0.0f);
        outPenumbraNorm = saturate(float(gScene.evsmBlurRadius) / 8.0f);
        return EvaluateEvsm4Shadow(
            moments,
            compareDepth,
            gScene.evsmPosExponent,
            gScene.evsmNegExponent,
            gScene.evsmMinVariance,
            gScene.evsmLightBleedReduction);
    }
    return EvaluateShadowPcss(cascadeIdx, uv, compareDepth, orthoWidth, rotAngle, outPenumbraNorm);
}

float4 PSMain(VSOutput input) : SV_TARGET {
    float3 N = normalize(input.worldNormal);
    float3 L = normalize(gScene.lightDir.xyz);
    float3 V = normalize(gScene.cameraPos.xyz - input.worldPos);
    float3 H = normalize(L + V);

    float ndotl = saturate(dot(N, L));
    float maxDist = gScene.lightDir.w;

    // Select active cascade from view-space depth
    uint activeCount = max(1u, gScene.cascadeCount);
    uint cascadeIdx = activeCount - 1u;
    [unroll]
    for (uint i = 0u; i < MAX_CASCADES; ++i) {
        if (i < activeCount && input.viewDepth <= gScene.cascades[i].splitParams.y) {
            cascadeIdx = i;
            break;
        }
    }

    float penumbraNorm = 0.0f;
    float shadow = 1.0f;
    if (input.viewDepth < maxDist) {
        shadow = SampleCascadeShadow(cascadeIdx, input.worldPos, N, ndotl, input.position.xy, penumbraNorm);

        // Optional linear blend across cascade split boundary
        if (gScene.enableCascadeBlend != 0u && cascadeIdx + 1u < activeCount) {
            float splitNear = gScene.cascades[cascadeIdx].splitParams.x;
            float splitFar = gScene.cascades[cascadeIdx].splitParams.y;
            float range = max(splitFar - splitNear, 0.01f);
            float blendZone = max(0.05f, range * clamp(gScene.cascadeBlendWidth, 0.01f, 0.5f));
            float distToEdge = splitFar - input.viewDepth;
            if (distToEdge < blendZone) {
                float nextPenumbra = 0.0f;
                float nextShadow = SampleCascadeShadow(
                    cascadeIdx + 1u, input.worldPos, N, ndotl, input.position.xy, nextPenumbra);
                float t = saturate(1.0f - distToEdge / blendZone);
                shadow = lerp(shadow, nextShadow, t);
                penumbraNorm = lerp(penumbraNorm, nextPenumbra, t);
            }
        }

        // Smooth fade to unshadowed at maxShadowDistance
        float fadeStart = maxDist * 0.88f;
        float distFade = saturate((input.viewDepth - fadeStart) / max(maxDist - fadeStart, 0.01f));
        shadow = lerp(shadow, 1.0f, distFade);
    }

    // Material albedo (ground uses subtle procedural checker + meter grid)
    float3 albedo = input.color;
    if ((input.materialFlags & 1u) != 0u) {
        float2 p = input.worldPos.xz;
        float checker = fmod(abs(floor(p.x * 0.5f) + floor(p.y * 0.5f)), 2.0f);
        float3 cA = float3(0.72f, 0.73f, 0.74f);
        float3 cB = float3(0.60f, 0.62f, 0.64f);
        albedo = lerp(cA, cB, checker);

        float2 gf = abs(frac(p - 0.5f) - 0.5f) / max(fwidth(p), 1e-4f);
        float lineMask = 1.0f - saturate(min(gf.x, gf.y));
        albedo = lerp(albedo, float3(0.42f, 0.45f, 0.49f), lineMask * 0.45f);
    }

    float hemi = 0.5f + 0.5f * N.y;
    float3 ambient = lerp(float3(0.11f, 0.12f, 0.15f), float3(0.28f, 0.33f, 0.42f), hemi);
    float3 sunColor = float3(1.05f, 0.99f, 0.90f);
    float spec = pow(saturate(dot(N, H)), 48.0f) * 0.28f * ndotl * shadow;
    float3 lit = albedo * (ambient + sunColor * ndotl * shadow * 0.92f) + spec * sunColor;

    if (gScene.vizMode == VIZ_SHADOW_FACTOR) {
        return float4(shadow, shadow, shadow, 1.0f);
    }
    if (gScene.vizMode == VIZ_CASCADE_INDEX) {
        if (input.viewDepth >= maxDist) {
            return float4(lit * 0.45f, 1.0f);
        }
        float3 cCol = CascadeDebugColor(cascadeIdx);
        return float4(lerp(lit, cCol, 0.52f), 1.0f);
    }
    if (gScene.vizMode == VIZ_PENUMBRA_WIDTH) {
        return float4(PenumbraHeatmapColor(penumbraNorm), 1.0f);
    }

    return float4(lit, 1.0f);
}
