#ifndef SHADOW_CSM_COMMON_HLSLI
#define SHADOW_CSM_COMMON_HLSLI

static const uint MAX_CASCADES = 4u;

static const uint FILTER_HARD = 0u;
static const uint FILTER_PCF = 1u;
static const uint FILTER_PCSS = 2u;
static const uint FILTER_EVSM4 = 3u;

static const uint PREVIEW_CHANNEL_DEPTH = 0u;
static const uint PREVIEW_CHANNEL_EVSM_POS = 1u;
static const uint PREVIEW_CHANNEL_EVSM_VAR = 2u;

static const uint VIZ_SHADED = 0u;
static const uint VIZ_SHADOW_FACTOR = 1u;
static const uint VIZ_CASCADE_INDEX = 2u;
static const uint VIZ_PENUMBRA_WIDTH = 3u;
static const uint VIZ_SHADOW_MAP_PREVIEW = 4u;

struct CascadeGpu {
    row_major float4x4 lightViewProj;
    float4 splitParams; // x=splitNear, y=splitFar, z=texelWorldSize, w=orthoWidth
};

struct ShadowCsmSceneCB {
    row_major float4x4 cameraView;
    row_major float4x4 cameraViewProj;
    CascadeGpu cascades[MAX_CASCADES];

    float4 cameraPos;      // xyz=world pos, w=aspect
    float4 lightDir;       // xyz=normalized dir toward light, w=maxShadowDistance

    uint cascadeCount;
    uint filterMethod;
    uint vizMode;
    uint shadowMapResolution;

    float constantBias;
    float slopeScaledBias;
    float normalOffsetBias;
    uint enableCascadeBlend;

    float cascadeBlendWidth;
    float pcfFilterRadius;
    uint pcfSampleCount;
    uint enableIgnRotation;

    float pcssLightSize;
    float pcssMinPenumbra;
    uint pcssBlockerSamples;
    uint pcssFilterSamples;

    float evsmPosExponent;
    float evsmNegExponent;
    float evsmMinVariance;
    float evsmLightBleedReduction;

    uint evsmBlurRadius;
    uint previewChannel;
    uint evsmFormat;
    uint evsmPad0;
};

struct EvsmBlurConstants {
    uint resolution;
    uint cascadeCount;
    int blurRadius;
    float posExponent;
    float negExponent;
    float pad0;
    float pad1;
    float pad2;
};

struct ObjectDrawConstants {
    row_major float4x4 world;
    uint cascadeIndex;
    uint pad0;
    uint pad1;
    uint pad2;
};

// 32-tap unit Poisson disk distribution
static const float2 kPoissonDisk32[32] = {
    float2(-0.613392f,  0.617481f),
    float2( 0.170019f, -0.040254f),
    float2(-0.299417f,  0.791925f),
    float2( 0.645680f,  0.493210f),
    float2(-0.651784f,  0.717887f),
    float2( 0.421003f,  0.027070f),
    float2(-0.817194f, -0.271096f),
    float2(-0.705374f, -0.668203f),
    float2( 0.977050f, -0.108615f),
    float2( 0.063326f,  0.142369f),
    float2( 0.203528f,  0.214331f),
    float2(-0.667531f,  0.326090f),
    float2(-0.098422f, -0.295755f),
    float2(-0.885922f,  0.215369f),
    float2( 0.566637f,  0.605213f),
    float2( 0.039766f, -0.396100f),
    float2( 0.751946f,  0.453352f),
    float2( 0.078707f, -0.715323f),
    float2(-0.075838f, -0.529344f),
    float2( 0.724479f, -0.580798f),
    float2( 0.222999f, -0.215125f),
    float2(-0.467574f, -0.405438f),
    float2(-0.248268f, -0.814753f),
    float2( 0.354411f, -0.887570f),
    float2( 0.175817f,  0.382366f),
    float2( 0.487472f, -0.063082f),
    float2(-0.084078f,  0.898312f),
    float2( 0.488876f, -0.783441f),
    float2( 0.470016f,  0.217933f),
    float2(-0.696890f, -0.549791f),
    float2(-0.149693f,  0.605762f),
    float2( 0.034211f,  0.979980f),
};

float InterleavedGradientNoise(float2 pixelPos) {
    return frac(52.9829189f * frac(dot(pixelPos, float2(0.06711056f, 0.00583715f))));
}

float2 Rotate2D(float2 v, float angle) {
    float s, c;
    sincos(angle, s, c);
    return float2(v.x * c - v.y * s, v.x * s + v.y * c);
}

float3 CascadeDebugColor(uint idx) {
    if (idx == 0u) return float3(0.95f, 0.28f, 0.26f); // Red
    if (idx == 1u) return float3(0.28f, 0.88f, 0.36f); // Green
    if (idx == 2u) return float3(0.26f, 0.56f, 0.96f); // Blue
    return float3(0.95f, 0.84f, 0.24f);                // Yellow
}

float3 PenumbraHeatmapColor(float t) {
    t = saturate(t);
    float3 c0 = float3(0.05f, 0.08f, 0.26f);
    float3 c1 = float3(0.10f, 0.65f, 0.85f);
    float3 c2 = float3(0.95f, 0.86f, 0.20f);
    float3 c3 = float3(0.95f, 0.20f, 0.14f);
    if (t < 0.33f) return lerp(c0, c1, t / 0.33f);
    if (t < 0.66f) return lerp(c1, c2, (t - 0.33f) / 0.33f);
    return lerp(c2, c3, (t - 0.66f) / 0.34f);
}

float4 ComputeEvsm4Moments(float depth, float posExp, float negExp) {
    float w = 2.0f * saturate(depth) - 1.0f;
    float pos = exp(posExp * w);
    float neg = -exp(-negExp * w);
    return float4(pos, pos * pos, neg, neg * neg);
}

float ReduceLightBleeding(float pMax, float amount) {
    return saturate((pMax - amount) / max(1e-5f, 1.0f - amount));
}

float ChebyshevUpperBound(float2 moments, float t, float minVariance) {
    if (t <= moments.x) {
        return 1.0f;
    }
    float variance = max(moments.y - moments.x * moments.x, minVariance);
    float d = t - moments.x;
    return variance / (variance + d * d);
}

float EvaluateEvsm4Shadow(
    float4 moments,
    float receiverDepth,
    float posExp,
    float negExp,
    float minVariance,
    float lightBleedReduction) {
    float w = 2.0f * saturate(receiverDepth) - 1.0f;
    float pos = exp(posExp * w);
    float neg = -exp(-negExp * w);

    float safeMinVar = max(minVariance, 0.0f);
    float depthScalePos = safeMinVar * 0.01f * posExp * pos;
    float varFloorPos = depthScalePos * depthScalePos;

    float depthScaleNeg = safeMinVar * 0.01f * negExp * (-neg);
    float varFloorNeg = depthScaleNeg * depthScaleNeg;

    float pPos = ReduceLightBleeding(
        ChebyshevUpperBound(moments.xy, pos, varFloorPos),
        lightBleedReduction);
    float pNeg = ReduceLightBleeding(
        ChebyshevUpperBound(moments.zw, neg, varFloorNeg),
        lightBleedReduction);

    return min(pPos, pNeg);
}

#endif // SHADOW_CSM_COMMON_HLSLI
