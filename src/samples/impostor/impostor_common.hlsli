#ifndef GFXBOX_IMPOSTOR_COMMON_HLSLI
#define GFXBOX_IMPOSTOR_COMMON_HLSLI

#define IMPOSTOR_PATH_ORIGINAL    0u
#define IMPOSTOR_PATH_BILLBOARD   1u
#define IMPOSTOR_PATH_CYLINDRICAL 2u
#define IMPOSTOR_PATH_HEMI_OCT    3u
#define IMPOSTOR_PATH_FULL_OCT    4u

#define IMPOSTOR_BLEND_NEAREST    0u
#define IMPOSTOR_BLEND_3FRAME     1u
#define IMPOSTOR_BLEND_PARALLAX   2u

#define IMPOSTOR_GEOM_QUAD        0u
#define IMPOSTOR_GEOM_8STRIP      1u

#define IMPOSTOR_VIZ_SHADED       0u
#define IMPOSTOR_VIZ_WIREFRAME    1u
#define IMPOSTOR_VIZ_OVERDRAW     2u
#define IMPOSTOR_VIZ_NORMAL       3u
#define IMPOSTOR_VIZ_DEPTH        4u
#define IMPOSTOR_VIZ_ATLAS        5u

#define IMPOSTOR_TWO_PI 6.28318530717958647692f

struct ImpostorInstanceData {
    row_major float4x4 world;
    float4 worldBoundsSphere;
    float4 rotSinCosScale; // x=sinY, y=cosY, z=scale, w=instanceId
};

struct ImpostorSceneCB {
    row_major float4x4 viewProj;
    float4 cameraPos;
    float4 lightDir;          // xyz = normalized direction toward light
    float4 modelCenterRadius; // xyz = model center, w = R_bake
    uint atlasGrid;
    uint tileRes;
    uint renderPath;
    uint blendMode;
    uint geomMode;
    uint vizMode;
    uint billboardYLocked;
    uint atlasChannel;        // 0=Albedo, 1=Normal, 2=Depth
    float alphaCutoff;
    float parallaxStrength;
    uint showAtlasStrips;
    uint pad0;
};

inline float3 SafeNormalize(float3 v) {
    float lenSq = dot(v, v);
    if (lenSq <= 1e-12f) {
        return float3(0.0f, 1.0f, 0.0f);
    }
    return v * rsqrt(lenSq);
}

inline float2 OctahedralEncode(float3 dir) {
    float3 d = SafeNormalize(dir);
    float l1 = abs(d.x) + abs(d.y) + abs(d.z);
    float px = d.x / l1;
    float pz = d.z / l1;
    if (d.y / l1 < 0.0f) {
        float ox = (1.0f - abs(pz)) * (px >= 0.0f ? 1.0f : -1.0f);
        float oz = (1.0f - abs(px)) * (pz >= 0.0f ? 1.0f : -1.0f);
        px = ox;
        pz = oz;
    }
    return float2(px * 0.5f + 0.5f, pz * 0.5f + 0.5f);
}

inline float3 OctahedralDecode(float2 uv) {
    float x = uv.x * 2.0f - 1.0f;
    float z = uv.y * 2.0f - 1.0f;
    float y = 1.0f - abs(x) - abs(z);
    if (y < 0.0f) {
        float t = -y;
        x += (x >= 0.0f) ? -t : t;
        z += (z >= 0.0f) ? -t : t;
    }
    return SafeNormalize(float3(x, y, z));
}

inline float2 HemiOctahedralEncode(float3 dir) {
    float3 d = SafeNormalize(dir);
    if (d.y < 0.0f) {
        d.y = 0.0f;
        d = SafeNormalize(d);
    }
    float l1 = abs(d.x) + d.y + abs(d.z);
    float px = d.x / l1;
    float pz = d.z / l1;
    return float2((px + pz) * 0.5f + 0.5f, (px - pz) * 0.5f + 0.5f);
}

inline float3 HemiOctahedralDecode(float2 uv) {
    float ox = uv.x * 2.0f - 1.0f;
    float oz = uv.y * 2.0f - 1.0f;
    float x = (ox + oz) * 0.5f;
    float z = (ox - oz) * 0.5f;
    float y = max(0.0f, 1.0f - abs(x) - abs(z));
    return SafeNormalize(float3(x, y, z));
}

inline float3 CylindricalDecode(uint tileIdx, uint totalTiles) {
    float denom = float(max(1u, totalTiles));
    float angle = (float(tileIdx) / denom) * IMPOSTOR_TWO_PI;
    return float3(sin(angle), 0.0f, cos(angle));
}

inline void BuildOrthonormalBasis(float3 viewDir, out float3 outRight, out float3 outUp) {
    float3 d = SafeNormalize(viewDir);
    float3 upRef = (abs(d.y) > 0.999f)
        ? float3(0.0f, 0.0f, (d.y >= 0.0f) ? -1.0f : 1.0f)
        : float3(0.0f, 1.0f, 0.0f);
    outRight = SafeNormalize(cross(upRef, d));
    outUp = SafeNormalize(cross(d, outRight));
}

inline uint2 UnpackStrip(uint2 packed, uint stripIdx) {
    uint word = (stripIdx < 4u) ? packed.x : packed.y;
    uint shift = (stripIdx & 3u) * 8u;
    uint b = (word >> shift) & 0xFFu;
    return uint2(b & 0x0Fu, (b >> 4u) & 0x0Fu);
}

inline uint2 UnionStrip(uint2 a, uint2 b) {
    bool aEmpty = (a.x > a.y);
    bool bEmpty = (b.x > b.y);
    if (aEmpty) return b;
    if (bEmpty) return a;
    return uint2(min(a.x, b.x), max(a.y, b.y));
}

inline float3 GetBakedTileDir(uint tileIdx, uint atlasGrid, uint renderPath) {
    if (renderPath == IMPOSTOR_PATH_BILLBOARD) {
        return float3(0.0f, 0.0f, 1.0f);
    }
    if (renderPath == IMPOSTOR_PATH_CYLINDRICAL) {
        return CylindricalDecode(tileIdx, atlasGrid * atlasGrid);
    }
    uint tx = tileIdx % atlasGrid;
    uint ty = tileIdx / atlasGrid;
    float denom = float(max(1u, atlasGrid - 1u));
    float2 uv = float2(float(tx) / denom, float(ty) / denom);
    if (renderPath == IMPOSTOR_PATH_HEMI_OCT) {
        return HemiOctahedralDecode(uv);
    }
    return OctahedralDecode(uv);
}

inline float3 EvaluateShading(float3 albedo, float3 worldNormal, float3 worldPos, float3 cameraPos, float3 lightDir) {
    float3 N = SafeNormalize(worldNormal);
    float3 V = SafeNormalize(cameraPos - worldPos);
    float3 L = SafeNormalize(lightDir);
    float3 H = SafeNormalize(L + V);

    float ndotl = saturate(dot(N, L));
    float hemi = 0.5f + 0.5f * N.y;

    float3 ambient = lerp(float3(0.10f, 0.11f, 0.14f), float3(0.28f, 0.31f, 0.36f), hemi);
    float spec = pow(saturate(dot(N, H)), 32.0f) * 0.12f;
    return albedo * (ambient + ndotl * 0.90f) + float3(spec, spec, spec);
}

inline float3 OverdrawHeatmapColor(float count) {
    if (count <= 0.01f) {
        return float3(0.06f, 0.07f, 0.10f);
    }
    if (count <= 1.0f) {
        return lerp(float3(0.08f, 0.15f, 0.45f), float3(0.10f, 0.45f, 0.95f), saturate(count));
    }
    if (count <= 2.0f) {
        return lerp(float3(0.10f, 0.45f, 0.95f), float3(0.10f, 0.85f, 0.72f), count - 1.0f);
    }
    if (count <= 4.0f) {
        return lerp(float3(0.10f, 0.85f, 0.72f), float3(0.32f, 0.92f, 0.25f), (count - 2.0f) * 0.5f);
    }
    if (count <= 8.0f) {
        return lerp(float3(0.32f, 0.92f, 0.25f), float3(1.0f, 0.82f, 0.15f), (count - 4.0f) * 0.25f);
    }
    if (count <= 16.0f) {
        return lerp(float3(1.0f, 0.82f, 0.15f), float3(0.98f, 0.20f, 0.15f), (count - 8.0f) * 0.125f);
    }
    return lerp(float3(0.98f, 0.20f, 0.15f), float3(1.0f, 0.95f, 0.95f), saturate((count - 16.0f) / 16.0f));
}

#endif // GFXBOX_IMPOSTOR_COMMON_HLSLI
