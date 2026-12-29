struct PreprocessCB {
    uint atlasGrid;
    uint tileRes;
    float alphaThreshold;
    uint pad0;
};

ConstantBuffer<PreprocessCB> gParams : register(b0);
Texture2D<float4> gSrcAlbedo : register(t0);
Texture2D<float4> gSrcNormal : register(t1);
RWTexture2D<float4> gDstAlbedo : register(u0);
RWTexture2D<float4> gDstNormal : register(u1);
RWStructuredBuffer<uint2> gStripsOut : register(u2);

[numthreads(8, 8, 1)]
void CSDilation(uint3 dtid : SV_DispatchThreadID) {
    uint atlasSize = gParams.atlasGrid * gParams.tileRes;
    if (dtid.x >= atlasSize || dtid.y >= atlasSize) {
        return;
    }

    int2 p = int2(dtid.xy);
    float4 srcA = gSrcAlbedo[p];
    float4 srcN = gSrcNormal[p];

    if (srcA.a > gParams.alphaThreshold) {
        gDstAlbedo[p] = srcA;
        gDstNormal[p] = srcN;
        return;
    }

    // Clamp neighbor search strictly inside the current tile to avoid cross-tile bleed.
    int tileSize = int(gParams.tileRes);
    int2 tileMin = (p / tileSize) * tileSize;
    int2 tileMax = tileMin + int2(tileSize - 1, tileSize - 1);

    float3 bestColor = float3(0.0f, 0.0f, 0.0f);
    float3 bestNormal = float3(0.5f, 0.5f, 1.0f);
    int bestDistSq = 999999;

    [loop]
    for (int dy = -3; dy <= 3; ++dy) {
        [loop]
        for (int dx = -3; dx <= 3; ++dx) {
            if (dx == 0 && dy == 0) {
                continue;
            }
            int2 np = clamp(p + int2(dx, dy), tileMin, tileMax);
            float4 na = gSrcAlbedo[np];
            if (na.a > gParams.alphaThreshold) {
                int distSq = dx * dx + dy * dy;
                if (distSq < bestDistSq) {
                    bestDistSq = distSq;
                    bestColor = na.rgb;
                    bestNormal = gSrcNormal[np].rgb;
                }
            }
        }
    }

    gDstAlbedo[p] = float4(bestColor, 0.0f);
    gDstNormal[p] = float4(bestNormal, 0.0f);
}

groupshared uint s_stripPacked[8];

[numthreads(8, 1, 1)]
void CSExtract8Strips(uint gtid : SV_GroupThreadID, uint3 gid : SV_GroupID) {
    uint tx = gid.x;
    uint ty = gid.y;
    if (tx >= gParams.atlasGrid || ty >= gParams.atlasGrid) {
        return;
    }

    uint stripIdx = gtid;
    uint tileRes = gParams.tileRes;
    uint baseX = tx * tileRes;
    uint baseY = ty * tileRes;

    uint rowStart = (stripIdx * tileRes) / 8u;
    uint rowEnd = ((stripIdx + 1u) * tileRes) / 8u;
    if (rowEnd <= rowStart) {
        rowEnd = min(rowStart + 1u, tileRes);
    }

    uint minPx = tileRes;
    uint maxPx = 0u;
    bool found = false;

    for (uint y = rowStart; y < rowEnd; ++y) {
        for (uint x = 0u; x < tileRes; ++x) {
            float a = gSrcAlbedo[int2(baseX + x, baseY + y)].a;
            if (a > gParams.alphaThreshold) {
                minPx = min(minPx, x);
                maxPx = max(maxPx, x);
                found = true;
            }
        }
    }

    uint minQ = 15u;
    uint maxQ = 0u;
    if (found) {
        float invRes = 1.0f / float(max(1u, tileRes));
        minQ = min(15u, uint(floor(float(minPx) * invRes * 15.0f)));
        maxQ = min(15u, uint(ceil(float(maxPx + 1u) * invRes * 15.0f)));
        if (maxQ < minQ) {
            maxQ = minQ;
        }
    }

    s_stripPacked[stripIdx] = (minQ & 0x0Fu) | ((maxQ & 0x0Fu) << 4u);
    GroupMemoryBarrierWithGroupSync();

    if (gtid == 0u) {
        uint w0 = (s_stripPacked[0] << 0u) |
                  (s_stripPacked[1] << 8u) |
                  (s_stripPacked[2] << 16u) |
                  (s_stripPacked[3] << 24u);
        uint w1 = (s_stripPacked[4] << 0u) |
                  (s_stripPacked[5] << 8u) |
                  (s_stripPacked[6] << 16u) |
                  (s_stripPacked[7] << 24u);
        uint tileIdx = ty * gParams.atlasGrid + tx;
        gStripsOut[tileIdx] = uint2(w0, w1);
    }
}
