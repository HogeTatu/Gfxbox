#pragma once

#include <DirectXMath.h>

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace gfxbox {

struct MeshVertex {
    DirectX::XMFLOAT3 position{};
    DirectX::XMFLOAT3 normal{};
};

struct MeshData {
    std::vector<MeshVertex> vertices;
    std::vector<uint32_t> indices;
    DirectX::XMFLOAT3 boundsCenter{ 0.0f, 0.0f, 0.0f };
    float boundsRadius = 1.0f;
    std::string sourceLabel;
};

class MeshLoader {
public:
    // Generates a unit-radius welded Icosphere with smooth outward normals and CCW winding.
    // subdivisions=5 produces 20,480 triangles (~165 meshlets).
    static MeshData GenerateIcosphere(uint32_t subdivisions = 5);

    // Loads .glb, .gltf, or .obj files. Optionally centers & scales the mesh to fit a unit sphere.
    static bool LoadFromFile(
        const std::filesystem::path& filePath,
        MeshData& outMesh,
        bool normalizeToUnitSphere = true,
        std::string* outError = nullptr
    );

    // Finds the assets/external directory (checking source tree, cwd, and exe dir)
    // and returns all discovered .glb/.gltf/.obj files sorted lexicographically.
    static std::filesystem::path ResolveExternalAssetsDirectory();
    static std::vector<std::filesystem::path> ScanExternalModels();
};

} // namespace gfxbox
