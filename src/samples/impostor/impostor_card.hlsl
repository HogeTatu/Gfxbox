#include "impostor_common.hlsli"

ConstantBuffer<ImpostorSceneCB> gScene : register(b0);
Texture2D<float4> gAlbedoAtlas : register(t0);
Texture2D<float4> gNormalAtlas : register(t1);
Texture2D<float> gDepthAtlas : register(t2);
StructuredBuffer<uint2> gStrips : register(t3);
StructuredBuffer<ImpostorInstanceData> gInstances : register(t4);

SamplerState gLinearClamp : register(s0);
SamplerState gPointClamp : register(s1);

struct VSOutput {
    float4 position : SV_POSITION;
    float3 posObj : TEXCOORD0;
    float2 cardUV : TEXCOORD1;
    nointerpolation uint instanceId : TEXCOORD2;
    nointerpolation uint3 frameIndices : TEXCOORD3;
    nointerpolation float3 frameWeights : TEXCOORD4;
    nointerpolation float3 viewDirObj : TEXCOORD5;
};

void SelectFrames(
    float3 viewDirObj,
    out uint3 outIndices,
    out float3 outWeights) {
    uint grid = max(1u, gScene.atlasGrid);
    uint totalTiles = grid * grid;

    if (gScene.renderPath == IMPOSTOR_PATH_BILLBOARD) {
        outIndices = uint3(0u, 0u, 0u);
        outWeights = float3(1.0f, 0.0f, 0.0f);
        return;
    }

    if (gScene.renderPath == IMPOSTOR_PATH_CYLINDRICAL) {
        float angle = atan2(viewDirObj.x, viewDirObj.z);
        if (angle < 0.0f) {
            angle += IMPOSTOR_TWO_PI;
        }
        float f = (angle / IMPOSTOR_TWO_PI) * float(totalTiles);
        uint i0 = uint(floor(f)) % totalTiles;
        if (gScene.blendMode == IMPOSTOR_BLEND_NEAREST) {
            uint nearest = uint(floor(f + 0.5f)) % totalTiles;
            outIndices = uint3(nearest, nearest, nearest);
            outWeights = float3(1.0f, 0.0f, 0.0f);
        } else {
            uint i1 = (i0 + 1u) % totalTiles;
            float fracT = frac(f);
            outIndices = uint3(i0, i1, i0);
            outWeights = float3(1.0f - fracT, fracT, 0.0f);
        }
        return;
    }

    // Hemi-Octahedral or Full Octahedral
    float2 octUv = (gScene.renderPath == IMPOSTOR_PATH_HEMI_OCT)
        ? HemiOctahedralEncode(viewDirObj)
        : OctahedralEncode(viewDirObj);

    float maxCoord = float(max(1u, grid - 1u));
    float2 gridPos = clamp(octUv, 0.0f, 1.0f) * maxCoord;

    if (gScene.blendMode == IMPOSTOR_BLEND_NEAREST) {
        uint2 ti = uint2(round(gridPos));
        ti = min(ti, uint2(grid - 1u, grid - 1u));
        uint idx = ti.y * grid + ti.x;
        outIndices = uint3(idx, idx, idx);
        outWeights = float3(1.0f, 0.0f, 0.0f);
        return;
    }

    uint2 base = min(uint2(floor(gridPos)), uint2(max(0u, grid - 2u), max(0u, grid - 2u)));
    float2 f = saturate(gridPos - float2(base));

    uint i00 = base.y * grid + base.x;
    uint i10 = base.y * grid + min(base.x + 1u, grid - 1u);
    uint i01 = min(base.y + 1u, grid - 1u) * grid + base.x;
    uint i11 = min(base.y + 1u, grid - 1u) * grid + min(base.x + 1u, grid - 1u);

    if (f.x >= f.y) {
        // Lower-right triangle: (0,0), (1,0), (1,1)
        outIndices = uint3(i00, i10, i11);
        outWeights = float3(1.0f - f.x, f.x - f.y, f.y);
    } else {
        // Upper-left triangle: (0,0), (0,1), (1,1)
        outIndices = uint3(i00, i01, i11);
        outWeights = float3(1.0f - f.y, f.y - f.x, f.x);
    }
}

VSOutput VSMain(uint vid : SV_VertexID, uint instanceId : SV_InstanceID) {
    ImpostorInstanceData inst = gInstances[instanceId];
    float3 instPos = float3(inst.world[3][0], inst.world[3][1], inst.world[3][2]);
    float sinY = inst.rotSinCosScale.x;
    float cosY = inst.rotSinCosScale.y;

    // Exact inverse rigid transform of camera position into instance object space.
    float3 camDelta = gScene.cameraPos.xyz - instPos;
    float3 camPosObj = float3(
        camDelta.x * cosY - camDelta.z * sinY,
        camDelta.y,
        camDelta.x * sinY + camDelta.z * cosY
    );

    float3 modelCenter = gScene.modelCenterRadius.xyz;
    float radius = gScene.modelCenterRadius.w;
    float3 viewDirObj = SafeNormalize(camPosObj - modelCenter);

    uint3 frameIndices;
    float3 frameWeights;
    SelectFrames(viewDirObj, frameIndices, frameWeights);

    float3 cardDir = viewDirObj;
    if ((gScene.renderPath == IMPOSTOR_PATH_BILLBOARD && gScene.billboardYLocked != 0u) ||
        gScene.renderPath == IMPOSTOR_PATH_CYLINDRICAL) {
        float3 horiz = float3(viewDirObj.x, 0.0f, viewDirObj.z);
        cardDir = (dot(horiz, horiz) > 1e-6f) ? normalize(horiz) : float3(0.0f, 0.0f, 1.0f);
    }

    float3 cardRight;
    float3 cardUp;
    BuildOrthonormalBasis(cardDir, cardRight, cardUp);

    float uMin = 0.0f;
    float uMax = 1.0f;
    float vTop = 0.0f;
    float vBot = 1.0f;
    uint corner = vid % 6u;

    if (gScene.geomMode == IMPOSTOR_GEOM_8STRIP) {
        uint stripIdx = vid / 6u;
        vTop = float(stripIdx) / 8.0f;
        vBot = float(stripIdx + 1u) / 8.0f;

        uint2 unionBounds = uint2(15u, 0u);
        if (frameWeights.x > 0.001f) {
            unionBounds = UnionStrip(unionBounds, UnpackStrip(gStrips[frameIndices.x], stripIdx));
        }
        if (frameWeights.y > 0.001f) {
            unionBounds = UnionStrip(unionBounds, UnpackStrip(gStrips[frameIndices.y], stripIdx));
        }
        if (frameWeights.z > 0.001f) {
            unionBounds = UnionStrip(unionBounds, UnpackStrip(gStrips[frameIndices.z], stripIdx));
        }

        // Near zenith on Octahedral cards, relax strip clamping to avoid pole twist clipping.
        if ((gScene.renderPath == IMPOSTOR_PATH_HEMI_OCT || gScene.renderPath == IMPOSTOR_PATH_FULL_OCT) &&
            abs(viewDirObj.y) > 0.90f) {
            unionBounds = uint2(0u, 15u);
        }

        if (unionBounds.x > unionBounds.y) {
            uMin = 0.5f;
            uMax = 0.5f;
        } else {
            float pad = (gScene.blendMode == IMPOSTOR_BLEND_PARALLAX) ? (0.6f / 15.0f) : 0.0f;
            uMin = saturate(float(unionBounds.x) / 15.0f - pad);
            uMax = saturate(float(unionBounds.y) / 15.0f + pad);
        }
    }

    float xMin = uMin * 2.0f - 1.0f;
    float xMax = uMax * 2.0f - 1.0f;
    float yTop = 1.0f - vTop * 2.0f;
    float yBot = 1.0f - vBot * 2.0f;

    // 2 CCW triangles facing +cardDir: (BL, BR, TR) and (BL, TR, TL)
    float2 quadXY;
    if (corner == 0u || corner == 3u) {
        quadXY = float2(xMin, yBot);
    } else if (corner == 1u) {
        quadXY = float2(xMax, yBot);
    } else if (corner == 2u || corner == 4u) {
        quadXY = float2(xMax, yTop);
    } else {
        quadXY = float2(xMin, yTop);
    }

    float3 posObj = modelCenter + cardRight * (quadXY.x * radius) + cardUp * (quadXY.y * radius);
    float4 worldPos = mul(float4(posObj, 1.0f), inst.world);

    VSOutput outV;
    outV.position = mul(worldPos, gScene.viewProj);
    outV.posObj = posObj;
    outV.cardUV = float2(quadXY.x * 0.5f + 0.5f, 0.5f - quadXY.y * 0.5f);
    outV.instanceId = instanceId;
    outV.frameIndices = frameIndices;
    outV.frameWeights = frameWeights;
    outV.viewDirObj = viewDirObj;
    return outV;
}

struct ImpostorSampleResult {
    float3 albedo;
    float alpha;
    float3 worldNormal;
    float depth;
};

void SampleSingleFrame(
    uint tileIdx,
    VSOutput input,
    out float4 outAlbedoAlpha,
    out float3 outObjNormal,
    out float outDepth) {
    float grid = float(max(1u, gScene.atlasGrid));
    uint tx = tileIdx % gScene.atlasGrid;
    uint ty = tileIdx / gScene.atlasGrid;
    float2 tileOrigin = float2(float(tx), float(ty)) / grid;
    float tileScale = 1.0f / grid;
    float halfTexel = 0.5f / float(max(1u, gScene.tileRes));

    float radius = gScene.modelCenterRadius.w;
    float2 localUv = input.cardUV;

    if (gScene.renderPath != IMPOSTOR_PATH_BILLBOARD) {
        float3 frameDir = GetBakedTileDir(tileIdx, gScene.atlasGrid, gScene.renderPath);
        float3 frameRight;
        float3 frameUp;
        BuildOrthonormalBasis(frameDir, frameRight, frameUp);

        float3 relPos = input.posObj - gScene.modelCenterRadius.xyz;
        float px = dot(relPos, frameRight) / radius;
        float py = dot(relPos, frameUp) / radius;
        localUv = float2(px * 0.5f + 0.5f, 0.5f - py * 0.5f);

        if (gScene.blendMode == IMPOSTOR_BLEND_PARALLAX) {
            float2 dUv = tileOrigin + clamp(localUv, halfTexel, 1.0f - halfTexel) * tileScale;
            float dSample = gDepthAtlas.SampleLevel(gPointClamp, dUv, 0.0f);
            float disp = (0.5f - dSample) * 2.0f * radius * gScene.parallaxStrength;

            float denom = dot(input.viewDirObj, frameDir);
            if (denom > 0.15f) {
                float3 planeStep = input.viewDirObj * (disp / denom);
                float offX = dot(planeStep, frameRight) / (2.0f * radius);
                float offY = -dot(planeStep, frameUp) / (2.0f * radius);
                localUv += float2(offX, offY);
            }
        }
    }

    float2 safeLocal = clamp(localUv, halfTexel, 1.0f - halfTexel);
    float2 atlasUv = tileOrigin + safeLocal * tileScale;

    bool insideTile = all(localUv >= float2(0.0f, 0.0f)) && all(localUv <= float2(1.0f, 1.0f));
    float4 aSample = gAlbedoAtlas.SampleLevel(gLinearClamp, atlasUv, 0.0f);
    float3 nSample = gNormalAtlas.SampleLevel(gLinearClamp, atlasUv, 0.0f).rgb * 2.0f - 1.0f;
    float dSample = gDepthAtlas.SampleLevel(gPointClamp, atlasUv, 0.0f);

    if (!insideTile) {
        aSample.a = 0.0f;
    }

    outAlbedoAlpha = aSample;
    outObjNormal = SafeNormalize(nSample);
    outDepth = dSample;
}

ImpostorSampleResult EvaluateImpostor(VSOutput input) {
    float3 accumAlbedo = float3(0.0f, 0.0f, 0.0f);
    float accumAlpha = 0.0f;
    float3 accumNormalObj = float3(0.0f, 0.0f, 0.0f);
    float accumDepth = 0.0f;
    float colorWeightSum = 0.0f;
    float totalWeight = 0.0f;

    uint indices[3] = { input.frameIndices.x, input.frameIndices.y, input.frameIndices.z };
    float weights[3] = { input.frameWeights.x, input.frameWeights.y, input.frameWeights.z };

    [unroll]
    for (uint i = 0; i < 3; ++i) {
        float w = weights[i];
        if (w <= 0.001f) {
            continue;
        }
        float4 a;
        float3 nObj;
        float d;
        SampleSingleFrame(indices[i], input, a, nObj, d);

        float cw = w * max(a.a, 0.001f);
        accumAlbedo += a.rgb * cw;
        accumNormalObj += nObj * cw;
        accumDepth += d * cw;
        colorWeightSum += cw;

        accumAlpha += a.a * w;
        totalWeight += w;
    }

    ImpostorSampleResult res;
    res.alpha = (totalWeight > 0.0f) ? (accumAlpha / totalWeight) : 0.0f;
    float invCw = (colorWeightSum > 1e-5f) ? (1.0f / colorWeightSum) : 1.0f;
    res.albedo = accumAlbedo * invCw;
    res.depth = accumDepth * invCw;

    ImpostorInstanceData inst = gInstances[input.instanceId];
    float3 blendedObjNormal = SafeNormalize(accumNormalObj * invCw);
    res.worldNormal = SafeNormalize(mul(float4(blendedObjNormal, 0.0f), inst.world).xyz);
    return res;
}

float4 PSMain(VSOutput input) : SV_TARGET {
    if (gScene.vizMode == IMPOSTOR_VIZ_WIREFRAME) {
        return (gScene.geomMode == IMPOSTOR_GEOM_8STRIP)
            ? float4(0.25f, 0.95f, 0.65f, 1.0f)
            : float4(1.0f, 0.65f, 0.25f, 1.0f);
    }

    ImpostorSampleResult s = EvaluateImpostor(input);
    clip(s.alpha - gScene.alphaCutoff);

    if (gScene.vizMode == IMPOSTOR_VIZ_NORMAL) {
        return float4(s.worldNormal * 0.5f + 0.5f, 1.0f);
    }
    if (gScene.vizMode == IMPOSTOR_VIZ_DEPTH) {
        float vis = pow(1.0f - saturate(s.depth), 0.7f);
        return float4(vis, vis, vis, 1.0f);
    }

    ImpostorInstanceData inst = gInstances[input.instanceId];
    float3 worldPos = mul(float4(input.posObj, 1.0f), inst.world).xyz;
    float3 lit = EvaluateShading(s.albedo, s.worldNormal, worldPos, gScene.cameraPos.xyz, gScene.lightDir.xyz);
    return float4(lit, 1.0f);
}

struct PSDepthOutput {
    float4 color : SV_TARGET;
    float depth : SV_Depth;
};

PSDepthOutput PSMainDepthOut(VSOutput input) {
    PSDepthOutput outD;
    ImpostorSampleResult s = EvaluateImpostor(input);
    clip(s.alpha - gScene.alphaCutoff);

    ImpostorInstanceData inst = gInstances[input.instanceId];
    float radius = gScene.modelCenterRadius.w;
    float offset = (0.5f - s.depth) * 2.0f * radius;
    float3 adjustedObj = input.posObj + input.viewDirObj * offset;
    float4 worldPos = mul(float4(adjustedObj, 1.0f), inst.world);
    float4 clipPos = mul(worldPos, gScene.viewProj);
    outD.depth = saturate(clipPos.z / max(1e-5f, clipPos.w));

    if (gScene.vizMode == IMPOSTOR_VIZ_NORMAL) {
        outD.color = float4(s.worldNormal * 0.5f + 0.5f, 1.0f);
    } else if (gScene.vizMode == IMPOSTOR_VIZ_DEPTH) {
        float vis = pow(1.0f - saturate(s.depth), 0.7f);
        outD.color = float4(vis, vis, vis, 1.0f);
    } else {
        float3 lit = EvaluateShading(s.albedo, s.worldNormal, worldPos.xyz, gScene.cameraPos.xyz, gScene.lightDir.xyz);
        outD.color = float4(lit, 1.0f);
    }
    return outD;
}

// Intentionally counts every fragment shader invocation BEFORE alpha clip so empty-pixel
// waste on 1 Quad vs silhouette trimming on 8-Strip shows clearly in the heatmap.
float4 PSOverdraw(VSOutput input) : SV_TARGET {
    return float4(1.0f, 0.0f, 0.0f, 1.0f);
}

void PSDepthOnly(VSOutput input) {
    ImpostorSampleResult s = EvaluateImpostor(input);
    clip(s.alpha - gScene.alphaCutoff);
}
