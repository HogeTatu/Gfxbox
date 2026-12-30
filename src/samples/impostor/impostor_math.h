#pragma once

#include "utils/mesh_loader.h"

#include <DirectXMath.h>

#include <array>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace gfxbox {

inline constexpr uint32_t kImpostorStripCount = 8;
inline constexpr uint8_t kEmptyStripMinQ = 15;
inline constexpr uint8_t kEmptyStripMaxQ = 0;

struct StripBounds4Bit {
    uint8_t minQ = kEmptyStripMinQ;
    uint8_t maxQ = kEmptyStripMaxQ;

    bool IsEmpty() const { return minQ > maxQ; }
};

struct Packed8Strips {
    uint32_t word0 = 0; // strips 0..3 (8 bits each: minQ | (maxQ << 4))
    uint32_t word1 = 0; // strips 4..7 (8 bits each: minQ | (maxQ << 4))
};
static_assert(sizeof(Packed8Strips) == 8);

struct ImpostorVertex {
    float position[3];
    float normal[3];
    float color[3];
    float uv[2];
};
static_assert(sizeof(ImpostorVertex) == 44);

struct ImpostorTextureData {
    uint32_t width = 0;
    uint32_t height = 0;
    std::vector<uint8_t> rgba;
};

struct ImpostorMaterialData {
    float baseColorFactor[4]{ 1.0f, 1.0f, 1.0f, 1.0f };
    float alphaCutoff = 0.5f;
    bool alphaMask = false;
    bool doubleSided = true;
    int32_t albedoTextureIndex = -1;
};

struct ImpostorSubmesh {
    uint32_t indexOffset = 0;
    uint32_t indexCount = 0;
    uint32_t materialIndex = 0;
};

struct ColoredMeshData {
    std::vector<ImpostorVertex> vertices;
    std::vector<uint32_t> indices;
    std::vector<ImpostorSubmesh> submeshes;
    std::vector<ImpostorMaterialData> materials;
    std::vector<ImpostorTextureData> textures;
    DirectX::XMFLOAT3 boundsCenter{ 0.0f, 0.0f, 0.0f };
    float boundsRadius = 1.0f;
    std::string sourceLabel;
};

struct ImpostorGpuInstance {
    DirectX::XMFLOAT4X4 world;
    DirectX::XMFLOAT4 worldBoundsSphere; // xyz = world center, w = radius
    DirectX::XMFLOAT4 rotSinCosScale;    // x = sinY, y = cosY, z = scale(1.0), w = instanceId
};
static_assert(sizeof(ImpostorGpuInstance) == 96);

// Spherical <-> Planar Octahedral & Hemi-Octahedral mappings (RH Y-Up, uv in [0, 1]^2)
DirectX::XMFLOAT2 OctahedralEncode(DirectX::XMFLOAT3 dir);
DirectX::XMFLOAT3 OctahedralDecode(DirectX::XMFLOAT2 uv);

DirectX::XMFLOAT2 HemiOctahedralEncode(DirectX::XMFLOAT3 dir);
DirectX::XMFLOAT3 HemiOctahedralDecode(DirectX::XMFLOAT2 uv);

DirectX::XMFLOAT3 CylindricalDecode(uint32_t tileIdx, uint32_t totalTiles);

void BuildOrthonormalBasis(
    DirectX::XMFLOAT3 viewDir,
    DirectX::XMFLOAT3& outRight,
    DirectX::XMFLOAT3& outUp
);

// 8-Strip 4-bit quantization pack/unpack/union helpers
Packed8Strips Pack8Strips(const std::array<StripBounds4Bit, kImpostorStripCount>& strips);
std::array<StripBounds4Bit, kImpostorStripCount> Unpack8Strips(Packed8Strips packed);
StripBounds4Bit UnionStripBounds(StripBounds4Bit a, StripBounds4Bit b);

// Procedural models (normalized to unit sphere centered at origin)
ColoredMeshData GenerateProceduralPalmTree();
ColoredMeshData GenerateProceduralConiferTree();
ColoredMeshData ConvertMeshDataToColored(const MeshData& src);

// Textured multi-material glTF/glb loader (with .obj fallback via MeshLoader)
bool LoadImpostorModelFromFile(
    const std::filesystem::path& filePath,
    ColoredMeshData& outMesh,
    std::string* outError = nullptr
);

// Forest grid instancing layout (1..32 per side, up to 1,024 instances)
void BuildForestGridInstances(
    uint32_t gridSize,
    float spacingMultiplier,
    bool randomYRotation,
    DirectX::XMFLOAT3 modelBoundsCenter,
    float modelBoundsRadius,
    std::vector<ImpostorGpuInstance>& outInstances,
    DirectX::XMFLOAT3& outGridCenter,
    float& outGridRadius
);

} // namespace gfxbox
