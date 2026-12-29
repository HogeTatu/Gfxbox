#include "samples/meshlet_lod/cluster_lod_builder.h"

#include <meshoptimizer.h>

#include <algorithm>
#include <atomic>
#include <cfloat>
#include <chrono>
#include <cmath>
#include <cstring>
#include <fstream>
#include <thread>

namespace gfxbox {

namespace {

struct WorkingCluster {
    std::vector<uint32_t> indices;         // Global welded vertex indices (triplets)
    std::vector<uint32_t> localVertices;   // Unique vertex indices for this meshlet
    std::vector<uint32_t> packedTriangles; // i0 | (i1 << 8) | (i2 << 16)
    uint32_t lodLevel = 0;
    uint32_t groupId = 0;

    float selfCenter[3]{};
    float selfRadius = 0.0f;
    float selfError = 0.0f;

    float parentCenter[3]{};
    float parentRadius = 0.0f;
    float parentError = FLT_MAX;

    float cullCenter[3]{};
    float cullRadius = 0.0f;
    float coneApex[3]{};
    float coneCutoff = 1.0f;
    float coneAxis[3]{};
};

struct SphereBounds {
    float center[3]{};
    float radius = 0.0f;
    float error = 0.0f;
};

SphereBounds MergeGroupBounds(const std::vector<WorkingCluster>& clusters, const std::vector<int>& group) {
    struct SphereElem {
        float center[3];
        float radius;
    };

    std::vector<SphereElem> elems(group.size());
    float maxChildError = 0.0f;
    for (size_t i = 0; i < group.size(); ++i) {
        const WorkingCluster& c = clusters[static_cast<size_t>(group[i])];
        std::memcpy(elems[i].center, c.selfCenter, sizeof(float) * 3);
        elems[i].radius = c.selfRadius;
        maxChildError = std::max(maxChildError, c.selfError);
    }

    const meshopt_Bounds merged = meshopt_computeSphereBounds(
        elems[0].center,
        elems.size(),
        sizeof(SphereElem),
        &elems[0].radius,
        sizeof(SphereElem)
    );

    SphereBounds out{};
    std::memcpy(out.center, merged.center, sizeof(float) * 3);
    out.radius = merged.radius;
    out.error = maxChildError;
    return out;
}

std::vector<WorkingCluster> ClusterizeIndices(
    const std::vector<MeshVertex>& vertices,
    const uint32_t* indices,
    size_t indexCount,
    uint32_t lodLevel) {
    std::vector<WorkingCluster> out;
    if (indexCount < 3) {
        return out;
    }

    const size_t maxMeshlets = meshopt_buildMeshletsBound(indexCount, kLodMaxVertices, kLodMaxTriangles);
    std::vector<meshopt_Meshlet> meshlets(maxMeshlets);
    std::vector<unsigned int> meshletVerts(indexCount);
    std::vector<unsigned char> meshletTris(indexCount);

    const size_t count = meshopt_buildMeshlets(
        meshlets.data(),
        meshletVerts.data(),
        meshletTris.data(),
        indices,
        indexCount,
        &vertices[0].position.x,
        vertices.size(),
        sizeof(MeshVertex),
        kLodMaxVertices,
        kLodMaxTriangles,
        0.0f
    );

    out.resize(count);
    for (size_t i = 0; i < count; ++i) {
        const meshopt_Meshlet& m = meshlets[i];
        meshopt_optimizeMeshlet(
            &meshletVerts[m.vertex_offset],
            &meshletTris[m.triangle_offset],
            m.triangle_count,
            m.vertex_count
        );

        WorkingCluster& wc = out[i];
        wc.lodLevel = lodLevel;
        wc.localVertices.assign(
            meshletVerts.begin() + static_cast<ptrdiff_t>(m.vertex_offset),
            meshletVerts.begin() + static_cast<ptrdiff_t>(m.vertex_offset + m.vertex_count)
        );
        wc.packedTriangles.resize(m.triangle_count);
        wc.indices.resize(static_cast<size_t>(m.triangle_count) * 3);

        for (uint32_t t = 0; t < m.triangle_count; ++t) {
            const uint32_t i0 = meshletTris[m.triangle_offset + t * 3 + 0];
            const uint32_t i1 = meshletTris[m.triangle_offset + t * 3 + 1];
            const uint32_t i2 = meshletTris[m.triangle_offset + t * 3 + 2];
            wc.packedTriangles[t] = i0 | (i1 << 8) | (i2 << 16);
            wc.indices[t * 3 + 0] = wc.localVertices[i0];
            wc.indices[t * 3 + 1] = wc.localVertices[i1];
            wc.indices[t * 3 + 2] = wc.localVertices[i2];
        }

        const meshopt_Bounds b = meshopt_computeMeshletBounds(
            wc.localVertices.data(),
            &meshletTris[m.triangle_offset],
            m.triangle_count,
            &vertices[0].position.x,
            vertices.size(),
            sizeof(MeshVertex)
        );

        std::memcpy(wc.cullCenter, b.center, sizeof(float) * 3);
        wc.cullRadius = b.radius;
        std::memcpy(wc.coneApex, b.cone_apex, sizeof(float) * 3);
        wc.coneCutoff = b.cone_cutoff;
        std::memcpy(wc.coneAxis, b.cone_axis, sizeof(float) * 3);

        std::memcpy(wc.selfCenter, b.center, sizeof(float) * 3);
        wc.selfRadius = b.radius;
        wc.selfError = 0.0f;

        std::memcpy(wc.parentCenter, b.center, sizeof(float) * 3);
        wc.parentRadius = b.radius;
        wc.parentError = FLT_MAX;
    }

    return out;
}

std::vector<std::vector<int>> PartitionPendingClusters(
    const std::vector<MeshVertex>& vertices,
    const std::vector<WorkingCluster>& clusters,
    const std::vector<int>& pending,
    const std::vector<uint32_t>& posRemap) {
    if (pending.size() <= kLodTargetGroupSize) {
        return { pending };
    }

    size_t totalIndices = 0;
    std::vector<unsigned int> clusterCounts(pending.size());
    for (size_t i = 0; i < pending.size(); ++i) {
        const size_t cSize = clusters[static_cast<size_t>(pending[i])].indices.size();
        clusterCounts[i] = static_cast<unsigned int>(cSize);
        totalIndices += cSize;
    }

    std::vector<unsigned int> clusterIndices;
    clusterIndices.reserve(totalIndices);
    for (size_t i = 0; i < pending.size(); ++i) {
        const WorkingCluster& c = clusters[static_cast<size_t>(pending[i])];
        for (uint32_t idx : c.indices) {
            clusterIndices.push_back(posRemap[idx]);
        }
    }

    std::vector<unsigned int> clusterPartitions(pending.size());
    const size_t partCount = meshopt_partitionClusters(
        clusterPartitions.data(),
        clusterIndices.data(),
        clusterIndices.size(),
        clusterCounts.data(),
        clusterCounts.size(),
        &vertices[0].position.x,
        vertices.size(),
        sizeof(MeshVertex),
        kLodTargetGroupSize
    );

    std::vector<std::vector<int>> groups(partCount);
    for (size_t i = 0; i < partCount; ++i) {
        groups[i].reserve(kLodTargetGroupSize + kLodTargetGroupSize / 2);
    }
    for (size_t i = 0; i < pending.size(); ++i) {
        groups[clusterPartitions[i]].push_back(pending[i]);
    }

    groups.erase(
        std::remove_if(groups.begin(), groups.end(), [](const std::vector<int>& g) { return g.empty(); }),
        groups.end()
    );
    return groups;
}

void BuildBoundaryLocks(
    std::vector<unsigned char>& locks,
    const std::vector<std::vector<int>>& groups,
    const std::vector<WorkingCluster>& clusters,
    const std::vector<uint32_t>& posRemap) {
    std::fill(locks.begin(), locks.end(), 0);
    if (groups.size() <= 1) {
        return;
    }

    // Track whether a position-equivalence vertex was already seen in an earlier group (bit 7)
    // and lock it (bit 0) if referenced by >= 2 distinct groups.
    for (size_t g = 0; g < groups.size(); ++g) {
        for (int cid : groups[g]) {
            const WorkingCluster& c = clusters[static_cast<size_t>(cid)];
            for (uint32_t v : c.indices) {
                const uint32_t r = posRemap[v];
                locks[r] |= static_cast<unsigned char>(locks[r] >> 7);
            }
        }
        for (int cid : groups[g]) {
            const WorkingCluster& c = clusters[static_cast<size_t>(cid)];
            for (uint32_t v : c.indices) {
                const uint32_t r = posRemap[v];
                locks[r] |= static_cast<unsigned char>(1u << 7);
            }
        }
    }

    for (size_t i = 0; i < locks.size(); ++i) {
        locks[i] = static_cast<unsigned char>(locks[posRemap[i]] & 1u);
    }
}

struct SloppySubsetVertex {
    float x, y, z;
    uint32_t originalIndex;
};

std::vector<uint32_t> SimplifyGroupSloppyFallback(
    const std::vector<MeshVertex>& vertices,
    const std::vector<uint32_t>& merged,
    const std::vector<unsigned char>& locks,
    size_t targetCount,
    float& outError) {
    std::vector<SloppySubsetVertex> subset(merged.size());
    std::vector<unsigned char> subsetLocks(merged.size());
    std::vector<uint32_t> localIndices(merged.size());

    for (size_t i = 0; i < merged.size(); ++i) {
        const uint32_t v = merged[i];
        subset[i] = {
            vertices[v].position.x,
            vertices[v].position.y,
            vertices[v].position.z,
            v
        };
        subsetLocks[i] = locks[v];
        localIndices[i] = static_cast<uint32_t>(i);
    }

    std::vector<uint32_t> out(merged.size());
    float relErr = 0.0f;
    const size_t newSize = meshopt_simplifySloppy(
        out.data(),
        localIndices.data(),
        localIndices.size(),
        &subset[0].x,
        subset.size(),
        sizeof(SloppySubsetVertex),
        subsetLocks.data(),
        targetCount,
        FLT_MAX,
        &relErr
    );
    out.resize(newSize);

    const float scale = meshopt_simplifyScale(&subset[0].x, subset.size(), sizeof(SloppySubsetVertex));
    outError = relErr * scale * 2.0f;

    for (uint32_t& idx : out) {
        idx = subset[idx].originalIndex;
    }
    return out;
}

std::vector<uint32_t> SimplifyGroup(
    const std::vector<MeshVertex>& vertices,
    const std::vector<uint32_t>& merged,
    const std::vector<unsigned char>& locks,
    bool isSingleRootGroup,
    size_t targetCount,
    float& outError) {
    if (targetCount >= merged.size()) {
        outError = 0.0f;
        return merged;
    }

    constexpr float kNormalWeights[3] = { 0.5f, 0.5f, 0.5f };
    const unsigned int baseOptions = meshopt_SimplifySparse | meshopt_SimplifyErrorAbsolute;

    std::vector<uint32_t> simplified(merged.size());
    float err = 0.0f;
    size_t simplifiedCount = meshopt_simplifyWithAttributes(
        simplified.data(),
        merged.data(),
        merged.size(),
        &vertices[0].position.x,
        vertices.size(),
        sizeof(MeshVertex),
        &vertices[0].normal.x,
        sizeof(MeshVertex),
        kNormalWeights,
        3,
        locks.data(),
        targetCount,
        FLT_MAX,
        baseOptions,
        &err
    );
    simplified.resize(simplifiedCount);

    if (simplified.size() > static_cast<size_t>(merged.size() * 0.85)) {
        float permErr = 0.0f;
        std::vector<uint32_t> permOut(merged.size());
        const size_t permCount = meshopt_simplifyWithAttributes(
            permOut.data(),
            merged.data(),
            merged.size(),
            &vertices[0].position.x,
            vertices.size(),
            sizeof(MeshVertex),
            &vertices[0].normal.x,
            sizeof(MeshVertex),
            kNormalWeights,
            3,
            locks.data(),
            targetCount,
            FLT_MAX,
            baseOptions | meshopt_SimplifyPermissive,
            &permErr
        );
        permOut.resize(permCount);
        if (permCount > 0 && permCount < simplified.size()) {
            simplified = std::move(permOut);
            err = permErr;
        }
    }

    if (simplified.size() > static_cast<size_t>(merged.size() * 0.85)) {
        std::vector<unsigned char> effectiveLocks = locks;
        if (isSingleRootGroup) {
            std::fill(effectiveLocks.begin(), effectiveLocks.end(), 0);
        }
        float sloppyErr = 0.0f;
        std::vector<uint32_t> sloppyOut =
            SimplifyGroupSloppyFallback(vertices, merged, effectiveLocks, targetCount, sloppyErr);
        if (!sloppyOut.empty() && sloppyOut.size() < simplified.size()) {
            simplified = std::move(sloppyOut);
            err = sloppyErr;
        }
    }

    outError = err;
    return simplified;
}

struct GroupBuildOutput {
    bool stuck = false;
    SphereBounds mergedBounds{};
    std::vector<WorkingCluster> newParents;
};

constexpr char kCacheMagic[8] = { 'G', 'F', 'X', 'L', 'O', 'D', '0', '1' };
constexpr uint32_t kCacheVersion = 2;

struct DiskCacheHeader {
    char magic[8];
    uint32_t version;
    uint32_t reserved0;
    uint64_t sourceSize;
    int64_t sourceMtime;
    uint32_t originalTriangleCount;
    uint32_t maxLodLevel;
    uint32_t clustersPerLod[kMaxLodLevels];
    uint32_t trianglesPerLod[kMaxLodLevels];
    uint64_t vertexCount;
    uint64_t indexCount;
    uint64_t clusterCount;
    uint64_t cullDataCount;
    uint64_t meshletVertexCount;
    uint64_t packedTriangleCount;
};

uint64_t Fnv1a64(const std::string& text) {
    uint64_t hash = 14695981039346656037ull;
    for (unsigned char c : text) {
        hash ^= c;
        hash *= 1099511628211ull;
    }
    return hash;
}

} // namespace

ClusterLodData ClusterLodBuilder::Build(const MeshData& mesh) {
    const auto tStart = std::chrono::steady_clock::now();

    ClusterLodData output{};
    if (mesh.vertices.empty() || mesh.indices.size() < 3) {
        return output;
    }

    const size_t rawIndexCount = (mesh.indices.size() / 3) * 3;
    const size_t rawVertexCount = mesh.vertices.size();
    output.originalTriangleCount = static_cast<uint32_t>(rawIndexCount / 3);

    // 1. Weld identical vertices and compact buffers.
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

    // Position-only remap for crack-free boundary detection across attribute seams.
    std::vector<uint32_t> posRemap(uniqueVertexCount);
    const meshopt_Stream posStream{ &weldedVertices[0].position.x, sizeof(float) * 3, sizeof(MeshVertex) };
    meshopt_generateVertexRemapMulti(
        posRemap.data(),
        weldedIndices.data(),
        rawIndexCount,
        uniqueVertexCount,
        &posStream,
        1
    );

    // 2. Initial LOD 0 clusterization.
    std::vector<WorkingCluster> clusters = ClusterizeIndices(weldedVertices, weldedIndices.data(), rawIndexCount, 0);
    if (clusters.empty()) {
        return output;
    }
    output.indices = std::move(weldedIndices);

    std::vector<int> pending(clusters.size());
    for (size_t i = 0; i < clusters.size(); ++i) {
        pending[i] = static_cast<int>(i);
    }

    std::vector<unsigned char> locks(uniqueVertexCount, 0);
    uint32_t depth = 0;
    uint32_t nextGroupId = 1;
    uint32_t maxThreadsUsed = 1;

    // 3. Bottom-up DAG hierarchy construction.
    while (pending.size() > 1 && depth + 1 < kMaxLodLevels) {
        const std::vector<std::vector<int>> groups =
            PartitionPendingClusters(weldedVertices, clusters, pending, posRemap);
        pending.clear();

        if (groups.empty()) {
            break;
        }

        BuildBoundaryLocks(locks, groups, clusters, posRemap);

        std::vector<GroupBuildOutput> groupOutputs(groups.size());
        const bool singleRootGroup = (groups.size() == 1);

        auto processGroup = [&](size_t gIdx) {
            const std::vector<int>& group = groups[gIdx];
            GroupBuildOutput& res = groupOutputs[gIdx];
            res.mergedBounds = MergeGroupBounds(clusters, group);

            if (group.size() <= 1) {
                res.stuck = true;
                return;
            }

            size_t totalMergedIndices = 0;
            for (int cid : group) {
                totalMergedIndices += clusters[static_cast<size_t>(cid)].indices.size();
            }

            std::vector<uint32_t> merged;
            merged.reserve(totalMergedIndices);
            for (int cid : group) {
                const auto& ci = clusters[static_cast<size_t>(cid)].indices;
                merged.insert(merged.end(), ci.begin(), ci.end());
            }

            const size_t targetTris = std::max<size_t>(4, (merged.size() / 3) / 2);
            const size_t targetIndices = targetTris * 3;

            float simplifyError = 0.0f;
            std::vector<uint32_t> simplified = SimplifyGroup(
                weldedVertices,
                merged,
                locks,
                singleRootGroup,
                targetIndices,
                simplifyError
            );

            if (simplified.size() < 3 || simplified.size() > static_cast<size_t>(merged.size() * 0.85)) {
                res.stuck = true;
                return;
            }

            // Guarantee strictly monotonic parent error across DAG levels.
            res.mergedBounds.error += std::max(simplifyError, 1e-6f);
            res.newParents = ClusterizeIndices(
                weldedVertices,
                simplified.data(),
                simplified.size(),
                depth + 1
            );

            if (res.newParents.empty()) {
                res.stuck = true;
                return;
            }

            for (WorkingCluster& parentCluster : res.newParents) {
                std::memcpy(parentCluster.selfCenter, res.mergedBounds.center, sizeof(float) * 3);
                parentCluster.selfRadius = res.mergedBounds.radius;
                parentCluster.selfError = res.mergedBounds.error;

                std::memcpy(parentCluster.parentCenter, res.mergedBounds.center, sizeof(float) * 3);
                parentCluster.parentRadius = res.mergedBounds.radius;
                parentCluster.parentError = FLT_MAX;
            }
        };

        const uint32_t hwThreads = std::max(1u, std::thread::hardware_concurrency());
        const uint32_t numWorkers = (groups.size() >= 4)
            ? std::min<uint32_t>(hwThreads, static_cast<uint32_t>(groups.size()))
            : 1u;
        maxThreadsUsed = std::max(maxThreadsUsed, numWorkers);

        if (numWorkers <= 1) {
            for (size_t gIdx = 0; gIdx < groups.size(); ++gIdx) {
                processGroup(gIdx);
            }
        } else {
            std::atomic<size_t> nextIndex{ 0 };
            std::vector<std::thread> workers;
            workers.reserve(numWorkers);
            for (uint32_t w = 0; w < numWorkers; ++w) {
                workers.emplace_back([&]() {
                    for (;;) {
                        const size_t idx = nextIndex.fetch_add(1, std::memory_order_relaxed);
                        if (idx >= groups.size()) {
                            break;
                        }
                        processGroup(idx);
                    }
                });
            }
            for (auto& t : workers) {
                t.join();
            }
        }

        std::vector<int> nextPending;
        for (size_t gIdx = 0; gIdx < groups.size(); ++gIdx) {
            const uint32_t gid = nextGroupId++;
            const GroupBuildOutput& res = groupOutputs[gIdx];
            const std::vector<int>& group = groups[gIdx];

            if (res.stuck) {
                // Terminal group: keep parentError = FLT_MAX and do not promote further.
                for (int cid : group) {
                    clusters[static_cast<size_t>(cid)].groupId = gid;
                }
                continue;
            }

            for (int cid : group) {
                WorkingCluster& child = clusters[static_cast<size_t>(cid)];
                child.groupId = gid;
                std::memcpy(child.parentCenter, res.mergedBounds.center, sizeof(float) * 3);
                child.parentRadius = res.mergedBounds.radius;
                child.parentError = res.mergedBounds.error;
                std::vector<uint32_t>().swap(child.indices);
            }

            for (const WorkingCluster& parentCluster : res.newParents) {
                const int newId = static_cast<int>(clusters.size());
                clusters.push_back(parentCluster);
                nextPending.push_back(newId);
            }
        }

        if (nextPending.empty()) {
            break;
        }

        pending = std::move(nextPending);
        ++depth;
    }

    // 4. Pack final GPU-ready arrays.
    output.vertices.resize(uniqueVertexCount);
    for (size_t i = 0; i < uniqueVertexCount; ++i) {
        std::memcpy(output.vertices[i].position, &weldedVertices[i].position, sizeof(float) * 3);
        std::memcpy(output.vertices[i].normal, &weldedVertices[i].normal, sizeof(float) * 3);
    }

    output.clusters.resize(clusters.size());
    output.cullData.resize(clusters.size());

    size_t totalVertRefs = 0;
    size_t totalTriRefs = 0;
    for (const WorkingCluster& wc : clusters) {
        totalVertRefs += wc.localVertices.size();
        totalTriRefs += wc.packedTriangles.size();
    }
    output.meshletVertices.reserve(totalVertRefs);
    output.packedTriangles.reserve(totalTriRefs);

    for (size_t i = 0; i < clusters.size(); ++i) {
        const WorkingCluster& wc = clusters[i];

        LodGpuCluster gc{};
        gc.vertexOffset = static_cast<uint32_t>(output.meshletVertices.size());
        gc.triangleOffset = static_cast<uint32_t>(output.packedTriangles.size());
        gc.vertexCount = static_cast<uint32_t>(wc.localVertices.size());
        gc.triangleCount = static_cast<uint32_t>(wc.packedTriangles.size());
        gc.lodLevel = wc.lodLevel;
        gc.groupId = wc.groupId;
        output.clusters[i] = gc;

        output.meshletVertices.insert(
            output.meshletVertices.end(),
            wc.localVertices.begin(),
            wc.localVertices.end()
        );
        output.packedTriangles.insert(
            output.packedTriangles.end(),
            wc.packedTriangles.begin(),
            wc.packedTriangles.end()
        );

        LodGpuClusterCullData cd{};
        std::memcpy(cd.selfCenter, wc.selfCenter, sizeof(float) * 3);
        cd.selfRadius = wc.selfRadius;
        cd.selfError = wc.selfError;
        cd.parentError = wc.parentError;
        cd.parentRadius = wc.parentRadius;
        std::memcpy(cd.parentCenter, wc.parentCenter, sizeof(float) * 3);
        cd.cullRadius = wc.cullRadius;
        std::memcpy(cd.cullCenter, wc.cullCenter, sizeof(float) * 3);
        cd.coneCutoff = wc.coneCutoff;
        std::memcpy(cd.coneApex, wc.coneApex, sizeof(float) * 3);
        std::memcpy(cd.coneAxis, wc.coneAxis, sizeof(float) * 3);
        output.cullData[i] = cd;

        output.maxLodLevel = std::max(output.maxLodLevel, wc.lodLevel);
        const uint32_t bucket = std::min(wc.lodLevel, kMaxLodLevels - 1u);
        output.clustersPerLod[bucket] += 1u;
        output.trianglesPerLod[bucket] += gc.triangleCount;
    }

    output.workerThreadsUsed = maxThreadsUsed;
    output.loadedFromCache = false;
    const auto tEnd = std::chrono::steady_clock::now();
    output.buildTimeMs = std::chrono::duration<double, std::milli>(tEnd - tStart).count();
    return output;
}

float ClusterLodBuilder::ProjectErrorPx(
    const float center[3],
    float radius,
    float error,
    DirectX::XMFLOAT3 camPos,
    float cotHalfFovY,
    float nearZ,
    float screenHeight) {
    const float dx = center[0] - camPos.x;
    const float dy = center[1] - camPos.y;
    const float dz = center[2] - camPos.z;
    const float d = std::max(std::sqrt(dx * dx + dy * dy + dz * dz) - radius, nearZ);
    return (error / d) * (cotHalfFovY * 0.5f * screenHeight);
}

std::vector<uint32_t> ClusterLodBuilder::EvaluateCpuCut(
    const ClusterLodData& data,
    DirectX::XMFLOAT3 camPos,
    float cotHalfFovY,
    float nearZ,
    float screenHeight,
    float errorThresholdPx) {
    std::vector<uint32_t> selected;
    for (size_t i = 0; i < data.clusters.size(); ++i) {
        const LodGpuClusterCullData& cd = data.cullData[i];
        const float selfErr = ProjectErrorPx(
            cd.selfCenter,
            cd.selfRadius,
            cd.selfError,
            camPos,
            cotHalfFovY,
            nearZ,
            screenHeight
        );
        const float parentErr = (cd.parentError >= 1e29f)
            ? 1e30f
            : ProjectErrorPx(
                cd.parentCenter,
                cd.parentRadius,
                cd.parentError,
                camPos,
                cotHalfFovY,
                nearZ,
                screenHeight
            );

        if (selfErr <= errorThresholdPx && parentErr > errorThresholdPx) {
            selected.push_back(static_cast<uint32_t>(i));
        }
    }
    return selected;
}

std::filesystem::path ClusterLodBuilder::MakeCachePath(const std::filesystem::path& sourcePath) {
    std::error_code ec;
    const std::filesystem::path canonical = std::filesystem::weakly_canonical(sourcePath, ec);
    const std::string key = ec ? sourcePath.string() : canonical.string();
    char nameBuf[64];
    std::snprintf(nameBuf, sizeof(nameBuf), "lod_%016llx.gfxlod",
        static_cast<unsigned long long>(Fnv1a64(key)));
    return std::filesystem::path("artifacts") / "cache" / nameBuf;
}

bool ClusterLodBuilder::TryLoadCache(
    const std::filesystem::path& cachePath,
    uint64_t expectedSourceSize,
    int64_t expectedSourceMtime,
    ClusterLodData& outData) {
    outData = {};
    std::ifstream ifs(cachePath, std::ios::binary);
    if (!ifs.is_open()) {
        return false;
    }

    DiskCacheHeader hdr{};
    ifs.read(reinterpret_cast<char*>(&hdr), sizeof(hdr));
    if (!ifs || std::memcmp(hdr.magic, kCacheMagic, sizeof(kCacheMagic)) != 0 ||
        hdr.version != kCacheVersion ||
        hdr.sourceSize != expectedSourceSize ||
        hdr.sourceMtime != expectedSourceMtime ||
        hdr.clusterCount == 0 ||
        hdr.clusterCount != hdr.cullDataCount ||
        hdr.indexCount != static_cast<uint64_t>(hdr.originalTriangleCount) * 3ull) {
        return false;
    }

    outData.originalTriangleCount = hdr.originalTriangleCount;
    outData.maxLodLevel = hdr.maxLodLevel;
    std::memcpy(outData.clustersPerLod.data(), hdr.clustersPerLod, sizeof(hdr.clustersPerLod));
    std::memcpy(outData.trianglesPerLod.data(), hdr.trianglesPerLod, sizeof(hdr.trianglesPerLod));

    outData.vertices.resize(static_cast<size_t>(hdr.vertexCount));
    outData.indices.resize(static_cast<size_t>(hdr.indexCount));
    outData.clusters.resize(static_cast<size_t>(hdr.clusterCount));
    outData.cullData.resize(static_cast<size_t>(hdr.cullDataCount));
    outData.meshletVertices.resize(static_cast<size_t>(hdr.meshletVertexCount));
    outData.packedTriangles.resize(static_cast<size_t>(hdr.packedTriangleCount));

    ifs.read(reinterpret_cast<char*>(outData.vertices.data()),
        static_cast<std::streamsize>(outData.vertices.size() * sizeof(LodGpuVertex)));
    ifs.read(reinterpret_cast<char*>(outData.indices.data()),
        static_cast<std::streamsize>(outData.indices.size() * sizeof(uint32_t)));
    ifs.read(reinterpret_cast<char*>(outData.clusters.data()),
        static_cast<std::streamsize>(outData.clusters.size() * sizeof(LodGpuCluster)));
    ifs.read(reinterpret_cast<char*>(outData.cullData.data()),
        static_cast<std::streamsize>(outData.cullData.size() * sizeof(LodGpuClusterCullData)));
    ifs.read(reinterpret_cast<char*>(outData.meshletVertices.data()),
        static_cast<std::streamsize>(outData.meshletVertices.size() * sizeof(uint32_t)));
    ifs.read(reinterpret_cast<char*>(outData.packedTriangles.data()),
        static_cast<std::streamsize>(outData.packedTriangles.size() * sizeof(uint32_t)));

    if (!ifs) {
        outData = {};
        return false;
    }

    outData.loadedFromCache = true;
    outData.buildTimeMs = 0.0;
    return true;
}

bool ClusterLodBuilder::SaveCache(
    const std::filesystem::path& cachePath,
    uint64_t sourceSize,
    int64_t sourceMtime,
    const ClusterLodData& data) {
    std::error_code ec;
    if (cachePath.has_parent_path()) {
        std::filesystem::create_directories(cachePath.parent_path(), ec);
        if (ec) {
            return false;
        }
    }

    std::ofstream ofs(cachePath, std::ios::binary | std::ios::trunc);
    if (!ofs.is_open()) {
        return false;
    }

    DiskCacheHeader hdr{};
    std::memcpy(hdr.magic, kCacheMagic, sizeof(kCacheMagic));
    hdr.version = kCacheVersion;
    hdr.sourceSize = sourceSize;
    hdr.sourceMtime = sourceMtime;
    hdr.originalTriangleCount = data.originalTriangleCount;
    hdr.maxLodLevel = data.maxLodLevel;
    std::memcpy(hdr.clustersPerLod, data.clustersPerLod.data(), sizeof(hdr.clustersPerLod));
    std::memcpy(hdr.trianglesPerLod, data.trianglesPerLod.data(), sizeof(hdr.trianglesPerLod));
    hdr.vertexCount = data.vertices.size();
    hdr.indexCount = data.indices.size();
    hdr.clusterCount = data.clusters.size();
    hdr.cullDataCount = data.cullData.size();
    hdr.meshletVertexCount = data.meshletVertices.size();
    hdr.packedTriangleCount = data.packedTriangles.size();

    ofs.write(reinterpret_cast<const char*>(&hdr), sizeof(hdr));
    ofs.write(reinterpret_cast<const char*>(data.vertices.data()),
        static_cast<std::streamsize>(data.vertices.size() * sizeof(LodGpuVertex)));
    ofs.write(reinterpret_cast<const char*>(data.indices.data()),
        static_cast<std::streamsize>(data.indices.size() * sizeof(uint32_t)));
    ofs.write(reinterpret_cast<const char*>(data.clusters.data()),
        static_cast<std::streamsize>(data.clusters.size() * sizeof(LodGpuCluster)));
    ofs.write(reinterpret_cast<const char*>(data.cullData.data()),
        static_cast<std::streamsize>(data.cullData.size() * sizeof(LodGpuClusterCullData)));
    ofs.write(reinterpret_cast<const char*>(data.meshletVertices.data()),
        static_cast<std::streamsize>(data.meshletVertices.size() * sizeof(uint32_t)));
    ofs.write(reinterpret_cast<const char*>(data.packedTriangles.data()),
        static_cast<std::streamsize>(data.packedTriangles.size() * sizeof(uint32_t)));

    return static_cast<bool>(ofs);
}

} // namespace gfxbox
