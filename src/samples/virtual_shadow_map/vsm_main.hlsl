#include "vsm_common.hlsli"

ConstantBuffer<VsmSceneCB> gScene : register(b0);

cbuffer DrawObjCB : register(b1) {
    uint gObjectIndex;
    uint3 gDrawPad;
};

StructuredBuffer<VsmObjectGpu> gObjects : register(t0);
Texture2D<float> gPhysicalPool : register(t1);
StructuredBuffer<uint> gPageTable : register(t2);

SamplerComparisonState gShadowCmpSampler : register(s0);
SamplerState gPointClamp : register(s1);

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
    nointerpolation uint materialFlags : TEXCOORD2;
};

VSOutput VSMain(VSInput input) {
    VsmObjectGpu obj = gObjects[gObjectIndex];
    float4 worldPos = mul(float4(input.position, 1.0f), obj.world);
    float3 worldNormal = normalize(mul(float4(input.normal, 0.0f), obj.world).xyz);

    VSOutput outV;
    outV.position = mul(worldPos, gScene.cameraViewProj);
    outV.worldPos = worldPos.xyz;
    outV.worldNormal = worldNormal;
    outV.color = input.color;
    outV.materialFlags = input.materialFlags;
    return outV;
}

float SamplePhysicalTileShadow(uint px, uint py, float2 localPageUv, float compareDepth) {
    float invPoolPages = 1.0f / float(max(gScene.poolPagesPerAxis, 1u));
    float halfTexel = 0.5f / float(VSM_PAGE_SIZE);
    float texelUv = 1.0f / float(VSM_PAGE_SIZE);

    if (gScene.filterMode == VSM_FILTER_HARD) {
        float2 clampedLocal = clamp(localPageUv, float2(halfTexel, halfTexel), float2(1.0f - halfTexel, 1.0f - halfTexel));
        float2 poolUv = (float2(float(px), float(py)) + clampedLocal) * invPoolPages;
        return gPhysicalPool.SampleCmpLevelZero(gShadowCmpSampler, poolUv, compareDepth);
    }

    float sum = 0.0f;
    [unroll]
    for (int dy = -1; dy <= 1; ++dy) {
        [unroll]
        for (int dx = -1; dx <= 1; ++dx) {
            float2 tapLocal = localPageUv + float2(float(dx), float(dy)) * texelUv;
            tapLocal = clamp(tapLocal, float2(halfTexel, halfTexel), float2(1.0f - halfTexel, 1.0f - halfTexel));
            float2 poolUv = (float2(float(px), float(py)) + tapLocal) * invPoolPages;
            sum += gPhysicalPool.SampleCmpLevelZero(gShadowCmpSampler, poolUv, compareDepth);
        }
    }
    return sum * (1.0f / 9.0f);
}

float4 PSMain(VSOutput input) : SV_TARGET {
    float3 N = normalize(input.worldNormal);
    float3 L = normalize(gScene.lightDir.xyz);
    float3 V = normalize(gScene.cameraPos.xyz - input.worldPos);
    float ndotl = max(dot(N, L), 0.0f);

    uint startLevel = SelectVsmClipmapLevel(input.worldPos, gScene);
    uint usedLevel = startLevel;
    uint usedEntryFlags = 0u;
    int2 usedWorldPage = int2(0, 0);
    float2 usedLocalUv = float2(0.0f, 0.0f);
    bool foundMapped = false;
    bool wasOverflow = false;
    float shadow = 1.0f;

    [loop]
    for (uint lv = startLevel; lv < gScene.levelCount; ++lv) {
        VsmClipmapLevelGpu lvl = gScene.levels[lv];
        float texelWorld = lvl.params.z;
        float orthoDepth = max(lvl.params.w, 1.0f);

        float normalBiasScale = gScene.normalOffsetBias * texelWorld * (0.4f + 0.6f * (1.0f - ndotl));
        float3 biasedPos = input.worldPos + N * normalBiasScale;
        float4 lightClip = mul(float4(biasedPos, 1.0f), lvl.lightViewProj);
        float2 lightUv = LightNdcToUv(lightClip.xy);

        if (any(lightUv < float2(0.0f, 0.0f)) || any(lightUv >= float2(1.0f, 1.0f))) {
            continue;
        }

        float2 pageCoord = lightUv * float(VSM_VIRTUAL_PAGES);
        uint vx = min(uint(pageCoord.x), VSM_VIRTUAL_PAGES - 1u);
        uint vy = min(uint(pageCoord.y), VSM_VIRTUAL_PAGES - 1u);
        float2 localUv = frac(pageCoord);

        uint2 wrapped = VsmLocalToWrappedPage(vx, vy, lvl.origin.xy);
        uint entry = gPageTable[PageTableIndex(lv, wrapped.x, wrapped.y)];
        if (lv == startLevel && (entry & VSM_PAGE_FLAG_OVERFLOW) != 0u) {
            wasOverflow = true;
        }

        if ((entry & VSM_PAGE_FLAG_MAPPED) != 0u) {
            uint2 phys = UnpackPhysPage(entry);
            float texelDepth = texelWorld / orthoDepth;
            float bias = (gScene.constantBias + gScene.slopeScaledBias * (1.0f - ndotl)) * 500.0f * texelDepth;
            float compareDepth = saturate(lightClip.z - bias);

            shadow = SamplePhysicalTileShadow(phys.x, phys.y, localUv, compareDepth);
            usedLevel = lv;
            usedEntryFlags = entry & VSM_PAGE_FLAGS_MASK;
            usedWorldPage = VsmLocalToWorldPage(vx, vy, lvl.origin.xy);
            usedLocalUv = localUv;
            foundMapped = true;
            break;
        }
    }

    if (gScene.vizMode == VSM_VIZ_SHADOW_FACTOR) {
        return float4(shadow, shadow, shadow, 1.0f);
    }

    if (gScene.vizMode == VSM_VIZ_CLIPMAP_LEVEL) {
        float3 lvlCol = foundMapped ? ClipmapLevelColor(usedLevel) : float3(0.95f, 0.08f, 0.85f);
        bool fellBack = foundMapped && (usedLevel > startLevel);
        if (fellBack) {
            float stripe = step(0.5f, frac((input.position.x + input.position.y) * 0.125f));
            lvlCol = lerp(lvlCol, ClipmapLevelColor(startLevel), stripe * 0.45f);
        }
        float shade = (0.35f + 0.65f * ndotl) * (0.45f + 0.55f * shadow);
        return float4(lvlCol * shade, 1.0f);
    }

    if (gScene.vizMode == VSM_VIZ_VIRTUAL_PAGE_GRID) {
        float3 baseCol;
        if (!foundMapped || wasOverflow) {
            baseCol = float3(1.0f, 0.08f, 0.85f); // Magenta for overflow / unmapped
        } else {
            baseCol = HashPageColor(usedLevel, uint(usedWorldPage.x), uint(usedWorldPage.y));
            float2 distToEdge = min(usedLocalUv, 1.0f - usedLocalUv);
            float edge = min(distToEdge.x, distToEdge.y);
            if (edge < 0.025f) {
                baseCol = lerp(baseCol, float3(0.05f, 0.05f, 0.08f), 0.78f);
            }
        }
        float shade = (0.45f + 0.55f * ndotl) * (0.50f + 0.50f * shadow);
        return float4(baseCol * shade, 1.0f);
    }

    if (gScene.vizMode == VSM_VIZ_CACHE_STATUS) {
        float3 baseCol;
        if (!foundMapped || wasOverflow) {
            baseCol = float3(0.95f, 0.10f, 0.85f); // Magenta: Overflow / Coarse fallback
        } else if ((usedEntryFlags & VSM_PAGE_FLAG_NEWLY_ALLOCATED) != 0u) {
            baseCol = float3(0.95f, 0.82f, 0.18f); // Yellow: Newly allocated / evicted & reallocated
        } else if ((usedEntryFlags & VSM_PAGE_FLAG_DIRTY_REDRAWN) != 0u) {
            baseCol = float3(0.95f, 0.22f, 0.20f); // Red: Dirty redrawn
        } else {
            baseCol = float3(0.22f, 0.85f, 0.36f); // Green: Cache hit
        }
        float2 distToEdge = min(usedLocalUv, 1.0f - usedLocalUv);
        float edge = min(distToEdge.x, distToEdge.y);
        if (edge < 0.022f) {
            baseCol = lerp(baseCol, float3(0.05f, 0.05f, 0.08f), 0.70f);
        }
        float shade = (0.45f + 0.55f * ndotl) * (0.55f + 0.45f * shadow);
        return float4(baseCol * shade, 1.0f);
    }

    // Standard forward shading (directional + hemisphere ambient + Blinn-Phong)
    float3 albedo = input.color;
    if ((input.materialFlags & 1u) != 0u) {
        float2 cell = floor(input.worldPos.xz * 0.5f);
        float checker = fmod(abs(cell.x + cell.y), 2.0f);
        float2 gridDist = abs(frac(input.worldPos.xz * 0.5f) - 0.5f);
        float lineMask = step(0.485f, max(gridDist.x, gridDist.y));
        albedo *= lerp(0.84f, 1.0f, checker);
        albedo = lerp(albedo, float3(0.32f, 0.35f, 0.40f), lineMask * 0.45f);
    }

    float hemi = 0.5f * N.y + 0.5f;
    float3 ambient = lerp(float3(0.14f, 0.15f, 0.19f), float3(0.34f, 0.40f, 0.50f), hemi) * albedo;
    float3 sunColor = float3(1.18f, 1.12f, 1.00f);
    float3 diffuse = albedo * sunColor * ndotl;

    float3 H = normalize(L + V);
    float spec = pow(max(dot(N, H), 0.0f), 48.0f) * 0.25f * ndotl;
    float3 specular = sunColor * spec;

    float3 finalColor = ambient + (diffuse + specular) * shadow;
    // Simple tone mapping + subtle gamma lift
    finalColor = finalColor / (1.0f + finalColor * 0.25f);
    return float4(saturate(finalColor), 1.0f);
}
