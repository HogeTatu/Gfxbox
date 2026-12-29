#include "utils/mesh_loader.h"

#if defined(_MSC_VER)
#pragma warning(push, 0)
#endif
#define CGLTF_IMPLEMENTATION
#include <cgltf.h>
#define FAST_OBJ_IMPLEMENTATION
#include <fast_obj.h>
#if defined(_MSC_VER)
#pragma warning(pop)
#endif

#include <Windows.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <limits>
#include <unordered_map>

namespace gfxbox {

using namespace DirectX;

namespace {

std::string ToLowerAscii(std::string s) {
    for (char& ch : s) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return s;
}

void RecomputeSmoothNormals(std::vector<MeshVertex>& vertices, const std::vector<uint32_t>& indices) {
    for (auto& v : vertices) {
        v.normal = { 0.0f, 0.0f, 0.0f };
    }

    for (size_t i = 0; i + 2 < indices.size(); i += 3) {
        const uint32_t i0 = indices[i + 0];
        const uint32_t i1 = indices[i + 1];
        const uint32_t i2 = indices[i + 2];
        if (i0 >= vertices.size() || i1 >= vertices.size() || i2 >= vertices.size()) {
            continue;
        }
        const XMVECTOR p0 = XMLoadFloat3(&vertices[i0].position);
        const XMVECTOR p1 = XMLoadFloat3(&vertices[i1].position);
        const XMVECTOR p2 = XMLoadFloat3(&vertices[i2].position);
        const XMVECTOR faceN = XMVector3Cross(p1 - p0, p2 - p0);

        for (const uint32_t idx : { i0, i1, i2 }) {
            const XMVECTOR accum = XMLoadFloat3(&vertices[idx].normal) + faceN;
            XMStoreFloat3(&vertices[idx].normal, accum);
        }
    }

    for (auto& v : vertices) {
        const XMVECTOR n = XMLoadFloat3(&v.normal);
        const float lenSq = XMVectorGetX(XMVector3LengthSq(n));
        if (lenSq > 1e-12f) {
            XMStoreFloat3(&v.normal, XMVector3Normalize(n));
        } else {
            v.normal = { 0.0f, 1.0f, 0.0f };
        }
    }
}

void ComputeAndNormalizeBounds(MeshData& mesh, bool normalizeToUnitSphere) {
    if (mesh.vertices.empty()) {
        mesh.boundsCenter = { 0.0f, 0.0f, 0.0f };
        mesh.boundsRadius = 1.0f;
        return;
    }

    XMFLOAT3 minPt{
        std::numeric_limits<float>::max(),
        std::numeric_limits<float>::max(),
        std::numeric_limits<float>::max()
    };
    XMFLOAT3 maxPt{
        std::numeric_limits<float>::lowest(),
        std::numeric_limits<float>::lowest(),
        std::numeric_limits<float>::lowest()
    };

    for (const auto& v : mesh.vertices) {
        minPt.x = std::min(minPt.x, v.position.x);
        minPt.y = std::min(minPt.y, v.position.y);
        minPt.z = std::min(minPt.z, v.position.z);
        maxPt.x = std::max(maxPt.x, v.position.x);
        maxPt.y = std::max(maxPt.y, v.position.y);
        maxPt.z = std::max(maxPt.z, v.position.z);
    }

    const XMFLOAT3 center{
        0.5f * (minPt.x + maxPt.x),
        0.5f * (minPt.y + maxPt.y),
        0.5f * (minPt.z + maxPt.z)
    };

    float maxRadiusSq = 0.0f;
    for (const auto& v : mesh.vertices) {
        const float dx = v.position.x - center.x;
        const float dy = v.position.y - center.y;
        const float dz = v.position.z - center.z;
        maxRadiusSq = std::max(maxRadiusSq, dx * dx + dy * dy + dz * dz);
    }
    const float radius = std::max(std::sqrt(maxRadiusSq), 1e-6f);

    if (normalizeToUnitSphere) {
        const float invRadius = 1.0f / radius;
        for (auto& v : mesh.vertices) {
            v.position.x = (v.position.x - center.x) * invRadius;
            v.position.y = (v.position.y - center.y) * invRadius;
            v.position.z = (v.position.z - center.z) * invRadius;
        }
        mesh.boundsCenter = { 0.0f, 0.0f, 0.0f };
        mesh.boundsRadius = 1.0f;
    } else {
        mesh.boundsCenter = center;
        mesh.boundsRadius = radius;
    }
}

bool LoadGltf(const std::filesystem::path& filePath, MeshData& outMesh, std::string* outError) {
    cgltf_options options{};
    cgltf_data* data = nullptr;
    const std::string pathUtf8 = filePath.string();

    if (cgltf_parse_file(&options, pathUtf8.c_str(), &data) != cgltf_result_success || !data) {
        if (outError) *outError = "cgltf_parse_file failed for: " + pathUtf8;
        return false;
    }

    struct CgltfGuard {
        cgltf_data* ptr = nullptr;
        ~CgltfGuard() { if (ptr) cgltf_free(ptr); }
    } guard{ data };

    if (cgltf_load_buffers(&options, data, pathUtf8.c_str()) != cgltf_result_success) {
        if (outError) *outError = "cgltf_load_buffers failed for: " + pathUtf8;
        return false;
    }

    bool anyMissingNormals = false;

    auto appendPrimitive = [&](const cgltf_primitive& prim, const float worldM[16]) {
        if (prim.type != cgltf_primitive_type_triangles) {
            return;
        }

        const cgltf_accessor* posAcc = nullptr;
        const cgltf_accessor* normAcc = nullptr;
        for (cgltf_size a = 0; a < prim.attributes_count; ++a) {
            if (prim.attributes[a].type == cgltf_attribute_type_position && !posAcc) {
                posAcc = prim.attributes[a].data;
            } else if (prim.attributes[a].type == cgltf_attribute_type_normal && !normAcc) {
                normAcc = prim.attributes[a].data;
            }
        }
        if (!posAcc || posAcc->count == 0) {
            return;
        }

        // cgltf_node_transform_world outputs a column-major 4x4 matrix.
        // Transpose into XMMATRIX so row-vector XMVector3TransformCoord / TransformNormal match.
        const XMMATRIX colMat(
            worldM[0], worldM[1], worldM[2], worldM[3],
            worldM[4], worldM[5], worldM[6], worldM[7],
            worldM[8], worldM[9], worldM[10], worldM[11],
            worldM[12], worldM[13], worldM[14], worldM[15]
        );
        const XMMATRIX normalMat = XMMatrixTranspose(XMMatrixInverse(nullptr, colMat));

        const uint32_t baseVertex = static_cast<uint32_t>(outMesh.vertices.size());
        outMesh.vertices.resize(baseVertex + posAcc->count);

        for (cgltf_size v = 0; v < posAcc->count; ++v) {
            float p[3]{};
            cgltf_accessor_read_float(posAcc, v, p, 3);
            const XMVECTOR tp = XMVector3TransformCoord(XMVectorSet(p[0], p[1], p[2], 1.0f), colMat);
            XMStoreFloat3(&outMesh.vertices[baseVertex + v].position, tp);

            if (normAcc && v < normAcc->count) {
                float n[3]{ 0.0f, 1.0f, 0.0f };
                cgltf_accessor_read_float(normAcc, v, n, 3);
                const XMVECTOR tn = XMVector3Normalize(
                    XMVector3TransformNormal(XMVectorSet(n[0], n[1], n[2], 0.0f), normalMat)
                );
                XMStoreFloat3(&outMesh.vertices[baseVertex + v].normal, tn);
            } else {
                anyMissingNormals = true;
                outMesh.vertices[baseVertex + v].normal = { 0.0f, 0.0f, 0.0f };
            }
        }

        if (prim.indices) {
            const cgltf_size idxCount = prim.indices->count;
            const size_t oldSize = outMesh.indices.size();
            outMesh.indices.reserve(oldSize + idxCount);
            for (cgltf_size i = 0; i < idxCount; ++i) {
                const cgltf_uint localIdx = static_cast<cgltf_uint>(cgltf_accessor_read_index(prim.indices, i));
                outMesh.indices.push_back(baseVertex + localIdx);
            }
        } else {
            outMesh.indices.reserve(outMesh.indices.size() + posAcc->count);
            for (cgltf_size i = 0; i < posAcc->count; ++i) {
                outMesh.indices.push_back(baseVertex + static_cast<uint32_t>(i));
            }
        }
    };

    if (data->nodes_count > 0) {
        for (cgltf_size n = 0; n < data->nodes_count; ++n) {
            const cgltf_node& node = data->nodes[n];
            if (!node.mesh) {
                continue;
            }
            float worldM[16]{};
            cgltf_node_transform_world(&node, worldM);
            for (cgltf_size p = 0; p < node.mesh->primitives_count; ++p) {
                appendPrimitive(node.mesh->primitives[p], worldM);
            }
        }
    } else {
        constexpr float kIdentity[16] = {
            1, 0, 0, 0,
            0, 1, 0, 0,
            0, 0, 1, 0,
            0, 0, 0, 1
        };
        for (cgltf_size m = 0; m < data->meshes_count; ++m) {
            for (cgltf_size p = 0; p < data->meshes[m].primitives_count; ++p) {
                appendPrimitive(data->meshes[m].primitives[p], kIdentity);
            }
        }
    }

    if (outMesh.vertices.empty() || outMesh.indices.size() < 3) {
        if (outError) *outError = "glTF contains no triangle geometry: " + pathUtf8;
        return false;
    }

    if (anyMissingNormals) {
        RecomputeSmoothNormals(outMesh.vertices, outMesh.indices);
    }
    return true;
}

bool LoadObj(const std::filesystem::path& filePath, MeshData& outMesh, std::string* outError) {
    const std::string pathUtf8 = filePath.string();
    fastObjMesh* obj = fast_obj_read(pathUtf8.c_str());
    if (!obj) {
        if (outError) *outError = "fast_obj_read failed for: " + pathUtf8;
        return false;
    }

    struct FastObjGuard {
        fastObjMesh* ptr = nullptr;
        ~FastObjGuard() { if (ptr) fast_obj_destroy(ptr); }
    } guard{ obj };

    std::unordered_map<uint64_t, uint32_t> vertexCache;
    vertexCache.reserve(obj->index_count);

    bool anyMissingNormals = false;

    auto getOrInsertVertex = [&](const fastObjIndex& idx) -> uint32_t {
        if (idx.n == 0) {
            anyMissingNormals = true;
        }
        const uint64_t key = (static_cast<uint64_t>(idx.p) << 32) | static_cast<uint64_t>(idx.n);
        const auto it = vertexCache.find(key);
        if (it != vertexCache.end()) {
            return it->second;
        }

        MeshVertex vert{};
        if (idx.p > 0 && idx.p < obj->position_count) {
            vert.position = {
                obj->positions[idx.p * 3 + 0],
                obj->positions[idx.p * 3 + 1],
                obj->positions[idx.p * 3 + 2]
            };
        }
        if (idx.n > 0 && idx.n < obj->normal_count) {
            vert.normal = {
                obj->normals[idx.n * 3 + 0],
                obj->normals[idx.n * 3 + 1],
                obj->normals[idx.n * 3 + 2]
            };
        }

        const uint32_t newIdx = static_cast<uint32_t>(outMesh.vertices.size());
        outMesh.vertices.push_back(vert);
        vertexCache.emplace(key, newIdx);
        return newIdx;
    };

    size_t indexOffset = 0;
    for (unsigned int f = 0; f < obj->face_count; ++f) {
        const unsigned int fv = obj->face_vertices[f];
        if (fv >= 3 && indexOffset + fv <= obj->index_count) {
            const uint32_t v0 = getOrInsertVertex(obj->indices[indexOffset]);
            for (unsigned int k = 1; k + 1 < fv; ++k) {
                const uint32_t v1 = getOrInsertVertex(obj->indices[indexOffset + k]);
                const uint32_t v2 = getOrInsertVertex(obj->indices[indexOffset + k + 1]);
                outMesh.indices.push_back(v0);
                outMesh.indices.push_back(v1);
                outMesh.indices.push_back(v2);
            }
        }
        indexOffset += fv;
    }

    if (outMesh.vertices.empty() || outMesh.indices.size() < 3) {
        if (outError) *outError = "OBJ contains no valid triangle geometry: " + pathUtf8;
        return false;
    }

    if (anyMissingNormals) {
        RecomputeSmoothNormals(outMesh.vertices, outMesh.indices);
    }
    return true;
}

std::filesystem::path GetExecutableDirectory() {
    wchar_t buf[MAX_PATH]{};
    const DWORD len = GetModuleFileNameW(nullptr, buf, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) {
        return {};
    }
    return std::filesystem::path(buf).parent_path();
}

} // namespace

MeshData MeshLoader::GenerateIcosphere(uint32_t subdivisions) {
    subdivisions = std::min<uint32_t>(subdivisions, 7);

    const float t = (1.0f + std::sqrt(5.0f)) * 0.5f;

    std::vector<XMFLOAT3> positions = {
        { -1.0f,  t,  0.0f }, {  1.0f,  t,  0.0f }, { -1.0f, -t,  0.0f }, {  1.0f, -t,  0.0f },
        {  0.0f, -1.0f,  t }, {  0.0f,  1.0f,  t }, {  0.0f, -1.0f, -t }, {  0.0f,  1.0f, -t },
        {  t,  0.0f, -1.0f }, {  t,  0.0f,  1.0f }, { -t,  0.0f, -1.0f }, { -t,  0.0f,  1.0f },
    };
    for (auto& p : positions) {
        XMStoreFloat3(&p, XMVector3Normalize(XMLoadFloat3(&p)));
    }

    // 20 CCW outward-facing triangles.
    std::vector<uint32_t> indices = {
        0, 11, 5,   0, 5, 1,    0, 1, 7,    0, 7, 10,   0, 10, 11,
        1, 5, 9,    5, 11, 4,   11, 10, 2,  10, 7, 6,   7, 1, 8,
        3, 9, 4,    3, 4, 2,    3, 2, 6,    3, 6, 8,    3, 8, 9,
        4, 9, 5,    2, 4, 11,   6, 2, 10,   8, 6, 7,    9, 8, 1,
    };

    for (uint32_t level = 0; level < subdivisions; ++level) {
        std::unordered_map<uint64_t, uint32_t> midpointCache;
        midpointCache.reserve(indices.size());

        auto getMidpoint = [&](uint32_t a, uint32_t b) -> uint32_t {
            const uint32_t lo = std::min(a, b);
            const uint32_t hi = std::max(a, b);
            const uint64_t key = (static_cast<uint64_t>(lo) << 32) | static_cast<uint64_t>(hi);
            const auto it = midpointCache.find(key);
            if (it != midpointCache.end()) {
                return it->second;
            }
            const XMVECTOR mid = XMVector3Normalize(
                0.5f * (XMLoadFloat3(&positions[a]) + XMLoadFloat3(&positions[b]))
            );
            XMFLOAT3 midF{};
            XMStoreFloat3(&midF, mid);
            const uint32_t idx = static_cast<uint32_t>(positions.size());
            positions.push_back(midF);
            midpointCache.emplace(key, idx);
            return idx;
        };

        std::vector<uint32_t> nextIndices;
        nextIndices.reserve(indices.size() * 4);
        for (size_t i = 0; i < indices.size(); i += 3) {
            const uint32_t v0 = indices[i + 0];
            const uint32_t v1 = indices[i + 1];
            const uint32_t v2 = indices[i + 2];

            const uint32_t a = getMidpoint(v0, v1);
            const uint32_t b = getMidpoint(v1, v2);
            const uint32_t c = getMidpoint(v2, v0);

            nextIndices.insert(nextIndices.end(), { v0, a, c });
            nextIndices.insert(nextIndices.end(), { v1, b, a });
            nextIndices.insert(nextIndices.end(), { v2, c, b });
            nextIndices.insert(nextIndices.end(), { a, b, c });
        }
        indices = std::move(nextIndices);
    }

    MeshData result{};
    result.vertices.resize(positions.size());
    for (size_t i = 0; i < positions.size(); ++i) {
        result.vertices[i].position = positions[i];
        result.vertices[i].normal = positions[i];
    }
    result.indices = std::move(indices);
    result.boundsCenter = { 0.0f, 0.0f, 0.0f };
    result.boundsRadius = 1.0f;
    result.sourceLabel = "Procedural Icosphere (subdiv=" + std::to_string(subdivisions) + ")";
    return result;
}

bool MeshLoader::LoadFromFile(
    const std::filesystem::path& filePath,
    MeshData& outMesh,
    bool normalizeToUnitSphere,
    std::string* outError) {
    outMesh = {};

    std::error_code ec;
    if (!std::filesystem::exists(filePath, ec) || !std::filesystem::is_regular_file(filePath, ec)) {
        if (outError) *outError = "Model file does not exist: " + filePath.string();
        return false;
    }

    const std::string ext = ToLowerAscii(filePath.extension().string());
    bool ok = false;
    if (ext == ".glb" || ext == ".gltf") {
        ok = LoadGltf(filePath, outMesh, outError);
    } else if (ext == ".obj") {
        ok = LoadObj(filePath, outMesh, outError);
    } else {
        if (outError) *outError = "Unsupported model format '" + ext + "' (supported: .glb, .gltf, .obj).";
        return false;
    }

    if (!ok) {
        outMesh = {};
        return false;
    }

    ComputeAndNormalizeBounds(outMesh, normalizeToUnitSphere);
    outMesh.sourceLabel = filePath.filename().string();
    return true;
}

std::filesystem::path MeshLoader::ResolveExternalAssetsDirectory() {
    std::error_code ec;
#ifdef GFXBOX_SOURCE_DIR
    const std::filesystem::path sourceCand = std::filesystem::path(GFXBOX_SOURCE_DIR) / "assets" / "external";
    if (std::filesystem::exists(sourceCand, ec)) {
        return sourceCand;
    }
#endif
    const std::filesystem::path cwdCand = std::filesystem::current_path(ec) / "assets" / "external";
    if (std::filesystem::exists(cwdCand, ec)) {
        return cwdCand;
    }
    const std::filesystem::path exeCand = GetExecutableDirectory() / "assets" / "external";
    if (std::filesystem::exists(exeCand, ec)) {
        return exeCand;
    }
#ifdef GFXBOX_SOURCE_DIR
    return std::filesystem::path(GFXBOX_SOURCE_DIR) / "assets" / "external";
#else
    return cwdCand;
#endif
}

std::vector<std::filesystem::path> MeshLoader::ScanExternalModels() {
    std::vector<std::filesystem::path> results;
    const std::filesystem::path dir = ResolveExternalAssetsDirectory();

    std::error_code ec;
    if (!std::filesystem::exists(dir, ec) || !std::filesystem::is_directory(dir, ec)) {
        return results;
    }

    for (const auto& entry : std::filesystem::recursive_directory_iterator(dir, ec)) {
        if (!entry.is_regular_file(ec)) {
            continue;
        }
        const std::string ext = ToLowerAscii(entry.path().extension().string());
        if (ext == ".glb" || ext == ".gltf" || ext == ".obj") {
            results.push_back(entry.path());
        }
    }

    std::sort(results.begin(), results.end());
    return results;
}

} // namespace gfxbox
