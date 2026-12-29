#include "meshlet_common.hlsli"

ConstantBuffer<SceneCB> gScene : register(b0);
StructuredBuffer<GpuVertex> gVertices : register(t0);
StructuredBuffer<GpuMeshlet> gMeshlets : register(t1);
StructuredBuffer<uint> gMeshletVertices : register(t2);
StructuredBuffer<uint> gPackedTriangles : register(t3);
StructuredBuffer<GpuMeshletBounds> gBounds : register(t4);
StructuredBuffer<GpuInstanceData> gInstances : register(t5);
RWByteAddressBuffer gStats : register(u0);

groupshared MeshPayload s_payload;
groupshared uint s_visibleCount;
groupshared uint s_frustumCulled;
groupshared uint s_backfaceCulled;
groupshared uint s_visibleTriangles;
groupshared uint s_instVisible;

bool IsInstanceFrustumVisible(uint instanceId) {
    if (instanceId >= gScene.instanceCount) {
        return false;
    }
    if (gScene.enableFrustumCull == 0) {
        return true;
    }
    float4 sphere = gInstances[instanceId].worldBoundsSphere;
    [unroll]
    for (uint p = 0; p < 6; ++p) {
        float4 plane = gScene.cullFrustumPlanes[p];
        if (dot(plane.xyz, sphere.xyz) + plane.w < -sphere.w) {
            return false;
        }
    }
    return true;
}

bool IsVisible(
    uint meshletId,
    row_major float4x4 instWorld,
    out bool culledByFrustum,
    out bool culledByBackface) {
    culledByFrustum = false;
    culledByBackface = false;

    GpuMeshletBounds b = gBounds[meshletId];
    float3 worldCenter = mul(float4(b.center, 1.0f), instWorld).xyz;

    if (gScene.enableFrustumCull != 0) {
        [unroll]
        for (uint p = 0; p < 6; ++p) {
            float4 plane = gScene.cullFrustumPlanes[p];
            float dist = dot(plane.xyz, worldCenter) + plane.w;
            if (dist < -b.radius) {
                culledByFrustum = true;
                return false;
            }
        }
    }

    if (gScene.enableBackfaceCull != 0 && b.coneCutoff < 1.0f) {
        float3 worldApex = mul(float4(b.coneApex, 1.0f), instWorld).xyz;
        float3 worldAxis = normalize(mul(float4(b.coneAxis, 0.0f), instWorld).xyz);
        float3 viewVec = worldApex - gScene.cullCameraPos.xyz;
        float distSq = dot(viewVec, viewVec);
        if (distSq > 1e-8f) {
            float3 viewDir = viewVec * rsqrt(distSq);
            if (dot(viewDir, worldAxis) >= b.coneCutoff) {
                culledByBackface = true;
                return false;
            }
        }
    }

    return true;
}

[numthreads(MESHLET_AS_GROUP_SIZE, 1, 1)]
void ASMain(uint gtid : SV_GroupThreadID, uint3 gid : SV_GroupID, uint3 dtid : SV_DispatchThreadID) {
    uint instanceId = gid.y;
    uint meshletId = dtid.x;

    if (gtid == 0) {
        s_visibleCount = 0;
        s_frustumCulled = 0;
        s_backfaceCulled = 0;
        s_visibleTriangles = 0;
        s_payload.instanceId = instanceId;
        s_instVisible = IsInstanceFrustumVisible(instanceId) ? 1u : 0u;
        if (s_instVisible == 0 && gid.x == 0 && instanceId < gScene.instanceCount) {
            uint prev = 0;
            gStats.InterlockedAdd(16, 1, prev);
            gStats.InterlockedAdd(4, gScene.meshletCount, prev);
        }
    }
    GroupMemoryBarrierWithGroupSync();

    if (s_instVisible != 0 && meshletId < gScene.meshletCount) {
        bool culledFrustum = false;
        bool culledBackface = false;
        row_major float4x4 instWorld = gInstances[instanceId].world;
        if (IsVisible(meshletId, instWorld, culledFrustum, culledBackface)) {
            uint slot = 0;
            InterlockedAdd(s_visibleCount, 1, slot);
            s_payload.meshletIndices[slot] = meshletId;
            uint dummyTri = 0;
            InterlockedAdd(s_visibleTriangles, gMeshlets[meshletId].triangleCount, dummyTri);
        } else if (culledFrustum) {
            uint dummy = 0;
            InterlockedAdd(s_frustumCulled, 1, dummy);
        } else if (culledBackface) {
            uint dummy = 0;
            InterlockedAdd(s_backfaceCulled, 1, dummy);
        }
    }

    GroupMemoryBarrierWithGroupSync();

    if (gtid == 0 && s_instVisible != 0) {
        if (s_visibleCount > 0) {
            uint prev = 0;
            gStats.InterlockedAdd(0, s_visibleCount, prev);
        }
        if (s_frustumCulled > 0) {
            uint prev = 0;
            gStats.InterlockedAdd(4, s_frustumCulled, prev);
        }
        if (s_backfaceCulled > 0) {
            uint prev = 0;
            gStats.InterlockedAdd(8, s_backfaceCulled, prev);
        }
        if (s_visibleTriangles > 0) {
            uint prev = 0;
            gStats.InterlockedAdd(12, s_visibleTriangles, prev);
        }
    }

    DispatchMesh(s_visibleCount, 1, 1, s_payload);
}

struct MSOutput {
    float4 position : SV_POSITION;
    float3 worldPos : TEXCOORD0;
    float3 worldNormal : TEXCOORD1;
};

struct MSPrimitive {
    nointerpolation uint meshletId : TEXCOORD2;
    nointerpolation uint primId : TEXCOORD3;
};

[numthreads(MESHLET_MS_GROUP_SIZE, 1, 1)]
[outputtopology("triangle")]
void MSMain(
    uint gtid : SV_GroupThreadID,
    uint gid : SV_GroupID,
    in payload MeshPayload payload,
    out vertices MSOutput verts[MESHLET_MAX_VERTICES],
    out indices uint3 tris[MESHLET_MAX_TRIANGLES],
    out primitives MSPrimitive prims[MESHLET_MAX_TRIANGLES]) {
    uint meshletId = payload.meshletIndices[gid];
    GpuMeshlet m = gMeshlets[meshletId];
    row_major float4x4 instWorld = gInstances[payload.instanceId].world;

    SetMeshOutputCounts(m.vertexCount, m.triangleCount);

    if (gtid < m.vertexCount) {
        uint vertexIndex = gMeshletVertices[m.vertexOffset + gtid];
        GpuVertex v = gVertices[vertexIndex];
        float4 worldPos = mul(float4(v.position, 1.0f), instWorld);
        float3 worldNormal = normalize(mul(float4(v.normal, 0.0f), instWorld).xyz);

        MSOutput outV;
        outV.position = mul(worldPos, gScene.viewProj);
        outV.worldPos = worldPos.xyz;
        outV.worldNormal = worldNormal;
        verts[gtid] = outV;
    }

    if (gtid < m.triangleCount) {
        uint packed = gPackedTriangles[m.triangleOffset + gtid];
        tris[gtid] = uint3(
            packed & 0xFFu,
            (packed >> 8) & 0xFFu,
            (packed >> 16) & 0xFFu
        );

        MSPrimitive p;
        p.meshletId = meshletId;
        p.primId = gtid;
        prims[gtid] = p;
    }
}

float4 PSMain(MSOutput input, MSPrimitive prim) : SV_TARGET {
    float3 N = normalize(input.worldNormal);
    float3 V = normalize(gScene.cameraPos.xyz - input.worldPos);
    float3 L = normalize(float3(0.55f, 0.78f, 0.45f));
    float3 H = normalize(L + V);

    float ndotl = saturate(dot(N, L));
    float hemi = 0.5f + 0.5f * N.y;

    if (gScene.vizMode == VIZ_WIREFRAME) {
        float3 wireColor = (gScene.wireframeUseMeshletColor != 0)
            ? HashIdColor(prim.meshletId)
            : float3(0.35f, 0.88f, 1.0f);
        return float4(wireColor, 1.0f);
    }

    if (gScene.vizMode == VIZ_MESHLET_ID) {
        float3 baseColor = HashIdColor(prim.meshletId);
        float shade = 0.42f + 0.58f * ndotl;
        return float4(baseColor * shade, 1.0f);
    }

    if (gScene.vizMode == VIZ_PRIMITIVE_ID) {
        uint uniquePrimId = prim.meshletId * 131u + prim.primId;
        float3 baseColor = HashIdColor(uniquePrimId);
        float shade = 0.45f + 0.55f * ndotl;
        return float4(baseColor * shade, 1.0f);
    }

    // VIZ_SHADED: clean hemisphere + directional + subtle Blinn-Phong specular
    float3 albedo = float3(0.76f, 0.79f, 0.84f);
    float3 ambient = lerp(float3(0.08f, 0.09f, 0.12f), float3(0.22f, 0.25f, 0.30f), hemi);
    float spec = pow(saturate(dot(N, H)), 48.0f) * 0.25f;
    float3 color = albedo * (ambient + ndotl * 0.85f) + float3(spec, spec, spec);
    return float4(color, 1.0f);
}
