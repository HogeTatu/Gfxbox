#include "samples/meshlet/meshlet_builder.h"

#include <meshoptimizer.h>

#include <chrono>
#include <cstring>

namespace gfxbox {

MeshletBuildResult MeshletBuilder::Build(const MeshData& mesh) {
    const auto tStart = std::chrono::steady_clock::now();

    MeshletBuildResult result{};
    if (mesh.vertices.empty() || mesh.indices.size() < 3) {
        return result;
    }

    const size_t rawIndexCount = (mesh.indices.size() / 3) * 3;
    const size_t rawVertexCount = mesh.vertices.size();

    // 1. Weld duplicate vertices and compact index/vertex buffers.
    std::vector<unsigned int> remap(rawVertexCount);
    const size_t uniqueVertexCount = meshopt_generateVertexRemap(
        remap.data(),
        mesh.indices.data(),
        rawIndexCount,
        mesh.vertices.data(),
        rawVertexCount,
        sizeof(MeshVertex)
    );

    std::vector<MeshVertex> weldedVertices(uniqueVertexCount);
    std::vector<uint32_t> weldedIndices(rawIndexCount);
    meshopt_remapVertexBuffer(
        weldedVertices.data(),
        mesh.vertices.data(),
        rawVertexCount,
        sizeof(MeshVertex),
        remap.data()
    );
    meshopt_remapIndexBuffer(
        weldedIndices.data(),
        mesh.indices.data(),
        rawIndexCount,
        remap.data()
    );

    meshopt_optimizeVertexCache(weldedIndices.data(), weldedIndices.data(), rawIndexCount, uniqueVertexCount);
    meshopt_optimizeVertexFetch(
        weldedVertices.data(),
        weldedIndices.data(),
        rawIndexCount,
        weldedVertices.data(),
        uniqueVertexCount,
        sizeof(MeshVertex)
    );

    // 2. Partition mesh into spatial/cone-aware meshlets.
    const size_t maxMeshlets = meshopt_buildMeshletsBound(
        rawIndexCount,
        kMaxMeshletVertices,
        kMaxMeshletTriangles
    );
    std::vector<meshopt_Meshlet> rawMeshlets(maxMeshlets);
    std::vector<unsigned int> rawMeshletVertices(maxMeshlets * kMaxMeshletVertices);
    std::vector<unsigned char> rawMeshletTriangles(maxMeshlets * kMaxMeshletTriangles * 3);

    const size_t meshletCount = meshopt_buildMeshlets(
        rawMeshlets.data(),
        rawMeshletVertices.data(),
        rawMeshletTriangles.data(),
        weldedIndices.data(),
        rawIndexCount,
        &weldedVertices[0].position.x,
        uniqueVertexCount,
        sizeof(MeshVertex),
        kMaxMeshletVertices,
        kMaxMeshletTriangles,
        0.25f
    );

    if (meshletCount == 0) {
        return result;
    }

    const meshopt_Meshlet& last = rawMeshlets[meshletCount - 1];
    const size_t totalMeshletVertices = last.vertex_offset + last.vertex_count;

    result.vertices.resize(uniqueVertexCount);
    for (size_t i = 0; i < uniqueVertexCount; ++i) {
        std::memcpy(result.vertices[i].position, &weldedVertices[i].position, sizeof(float) * 3);
        std::memcpy(result.vertices[i].normal, &weldedVertices[i].normal, sizeof(float) * 3);
    }

    result.meshletVertices.assign(
        rawMeshletVertices.begin(),
        rawMeshletVertices.begin() + static_cast<ptrdiff_t>(totalMeshletVertices)
    );

    result.meshlets.resize(meshletCount);
    result.bounds.resize(meshletCount);
    result.packedTriangles.reserve(rawIndexCount / 3);

    uint32_t totalTris = 0;
    for (size_t mIdx = 0; mIdx < meshletCount; ++mIdx) {
        const meshopt_Meshlet& m = rawMeshlets[mIdx];

        meshopt_optimizeMeshlet(
            &result.meshletVertices[m.vertex_offset],
            &rawMeshletTriangles[m.triangle_offset],
            m.triangle_count,
            m.vertex_count
        );

        GpuMeshlet gpuM{};
        gpuM.vertexOffset = m.vertex_offset;
        gpuM.triangleOffset = totalTris;
        gpuM.vertexCount = m.vertex_count;
        gpuM.triangleCount = m.triangle_count;
        result.meshlets[mIdx] = gpuM;

        for (uint32_t t = 0; t < m.triangle_count; ++t) {
            const uint32_t i0 = rawMeshletTriangles[m.triangle_offset + t * 3 + 0];
            const uint32_t i1 = rawMeshletTriangles[m.triangle_offset + t * 3 + 1];
            const uint32_t i2 = rawMeshletTriangles[m.triangle_offset + t * 3 + 2];
            const uint32_t packed = i0 | (i1 << 8) | (i2 << 16);
            result.packedTriangles.push_back(packed);
        }
        totalTris += m.triangle_count;

        const meshopt_Bounds b = meshopt_computeMeshletBounds(
            &result.meshletVertices[m.vertex_offset],
            &rawMeshletTriangles[m.triangle_offset],
            m.triangle_count,
            &weldedVertices[0].position.x,
            uniqueVertexCount,
            sizeof(MeshVertex)
        );

        GpuMeshletBounds gpuB{};
        std::memcpy(gpuB.center, b.center, sizeof(float) * 3);
        gpuB.radius = b.radius;
        std::memcpy(gpuB.coneApex, b.cone_apex, sizeof(float) * 3);
        gpuB.coneCutoff = b.cone_cutoff;
        std::memcpy(gpuB.coneAxis, b.cone_axis, sizeof(float) * 3);
        gpuB.pad = 0.0f;
        result.bounds[mIdx] = gpuB;
    }

    result.indices = std::move(weldedIndices);
    result.totalTriangles = totalTris;
    const auto tEnd = std::chrono::steady_clock::now();
    result.buildTimeMs = std::chrono::duration<double, std::milli>(tEnd - tStart).count();
    return result;
}

} // namespace gfxbox
