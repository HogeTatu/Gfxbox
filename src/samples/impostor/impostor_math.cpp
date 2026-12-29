#include "samples/impostor/impostor_math.h"

#include <algorithm>
#include <cfloat>
#include <cmath>

namespace gfxbox {

using namespace DirectX;

namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kTwoPi = 6.28318530717958647692f;

XMFLOAT3 NormalizeSafe(XMFLOAT3 v) {
    const float lenSq = v.x * v.x + v.y * v.y + v.z * v.z;
    if (lenSq <= 1e-12f) {
        return { 0.0f, 1.0f, 0.0f };
    }
    const float inv = 1.0f / std::sqrt(lenSq);
    return { v.x * inv, v.y * inv, v.z * inv };
}

void AppendTriangle(
    ColoredMeshData& mesh,
    XMFLOAT3 p0, XMFLOAT3 n0, XMFLOAT3 c0,
    XMFLOAT3 p1, XMFLOAT3 n1, XMFLOAT3 c1,
    XMFLOAT3 p2, XMFLOAT3 n2, XMFLOAT3 c2) {
    const uint32_t base = static_cast<uint32_t>(mesh.vertices.size());
    mesh.vertices.push_back({ { p0.x, p0.y, p0.z }, { n0.x, n0.y, n0.z }, { c0.x, c0.y, c0.z } });
    mesh.vertices.push_back({ { p1.x, p1.y, p1.z }, { n1.x, n1.y, n1.z }, { c1.x, c1.y, c1.z } });
    mesh.vertices.push_back({ { p2.x, p2.y, p2.z }, { n2.x, n2.y, n2.z }, { c2.x, c2.y, c2.z } });
    mesh.indices.push_back(base + 0);
    mesh.indices.push_back(base + 1);
    mesh.indices.push_back(base + 2);
}

void AppendQuadDoubleSided(
    ColoredMeshData& mesh,
    XMFLOAT3 p0, XMFLOAT3 p1, XMFLOAT3 p2, XMFLOAT3 p3,
    XMFLOAT3 c0, XMFLOAT3 c1, XMFLOAT3 c2, XMFLOAT3 c3) {
    const XMVECTOR v0 = XMLoadFloat3(&p0);
    const XMVECTOR v1 = XMLoadFloat3(&p1);
    const XMVECTOR v2 = XMLoadFloat3(&p2);
    XMFLOAT3 n{};
    XMStoreFloat3(&n, XMVector3Normalize(XMVector3Cross(v1 - v0, v2 - v0)));
    const XMFLOAT3 nBack{ -n.x, -n.y, -n.z };

    // Front face (CCW)
    AppendTriangle(mesh, p0, n, c0, p1, n, c1, p2, n, c2);
    AppendTriangle(mesh, p0, n, c0, p2, n, c2, p3, n, c3);
    // Back face (CCW from opposite side)
    AppendTriangle(mesh, p0, nBack, c0, p2, nBack, c2, p1, nBack, c1);
    AppendTriangle(mesh, p0, nBack, c0, p3, nBack, c3, p2, nBack, c2);
}

void NormalizeColoredMeshToUnitSphere(ColoredMeshData& mesh) {
    if (mesh.vertices.empty()) {
        return;
    }

    XMFLOAT3 minP{ FLT_MAX, FLT_MAX, FLT_MAX };
    XMFLOAT3 maxP{ -FLT_MAX, -FLT_MAX, -FLT_MAX };
    for (const auto& v : mesh.vertices) {
        minP.x = std::min(minP.x, v.position[0]);
        minP.y = std::min(minP.y, v.position[1]);
        minP.z = std::min(minP.z, v.position[2]);
        maxP.x = std::max(maxP.x, v.position[0]);
        maxP.y = std::max(maxP.y, v.position[1]);
        maxP.z = std::max(maxP.z, v.position[2]);
    }

    const XMFLOAT3 center{
        0.5f * (minP.x + maxP.x),
        0.5f * (minP.y + maxP.y),
        0.5f * (minP.z + maxP.z),
    };

    float maxDistSq = 0.0f;
    for (const auto& v : mesh.vertices) {
        const float dx = v.position[0] - center.x;
        const float dy = v.position[1] - center.y;
        const float dz = v.position[2] - center.z;
        maxDistSq = std::max(maxDistSq, dx * dx + dy * dy + dz * dz);
    }

    const float radius = std::sqrt(maxDistSq);
    const float invScale = (radius > 1e-6f) ? (1.0f / radius) : 1.0f;
    for (auto& v : mesh.vertices) {
        v.position[0] = (v.position[0] - center.x) * invScale;
        v.position[1] = (v.position[1] - center.y) * invScale;
        v.position[2] = (v.position[2] - center.z) * invScale;
    }

    mesh.boundsCenter = { 0.0f, 0.0f, 0.0f };
    mesh.boundsRadius = 1.0f;
}

uint32_t HashU32(uint32_t x) {
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}

void AppendConeRing(
    ColoredMeshData& mesh,
    float yBottom,
    float yTop,
    float rBottom,
    float rTop,
    uint32_t segments,
    XMFLOAT3 colorBottom,
    XMFLOAT3 colorTop) {
    const float slope = (rBottom - rTop) / std::max(0.001f, yTop - yBottom);
    const uint32_t base = static_cast<uint32_t>(mesh.vertices.size());

    for (uint32_t s = 0; s <= segments; ++s) {
        const float a = (static_cast<float>(s) / static_cast<float>(segments)) * kTwoPi;
        const float ca = std::cos(a);
        const float sa = std::sin(a);
        const XMFLOAT3 n = NormalizeSafe({ ca, slope, sa });

        mesh.vertices.push_back({
            { ca * rBottom, yBottom, sa * rBottom },
            { n.x, n.y, n.z },
            { colorBottom.x, colorBottom.y, colorBottom.z }
        });
        mesh.vertices.push_back({
            { ca * rTop, yTop, sa * rTop },
            { n.x, n.y, n.z },
            { colorTop.x, colorTop.y, colorTop.z }
        });
    }

    for (uint32_t s = 0; s < segments; ++s) {
        const uint32_t i0 = base + s * 2;
        const uint32_t i1 = i0 + 1;
        const uint32_t i2 = i0 + 2;
        const uint32_t i3 = i0 + 3;
        // Outward CCW winding
        mesh.indices.push_back(i0);
        mesh.indices.push_back(i1);
        mesh.indices.push_back(i2);

        mesh.indices.push_back(i1);
        mesh.indices.push_back(i3);
        mesh.indices.push_back(i2);
    }

    // Bottom cap for clean upward/side baking
    if (rBottom > 1e-4f) {
        const uint32_t cIdx = static_cast<uint32_t>(mesh.vertices.size());
        const XMFLOAT3 down{ 0.0f, -1.0f, 0.0f };
        mesh.vertices.push_back({
            { 0.0f, yBottom, 0.0f },
            { down.x, down.y, down.z },
            { colorBottom.x * 0.65f, colorBottom.y * 0.65f, colorBottom.z * 0.65f }
        });
        for (uint32_t s = 0; s < segments; ++s) {
            const float a0 = (static_cast<float>(s) / static_cast<float>(segments)) * kTwoPi;
            const float a1 = (static_cast<float>(s + 1) / static_cast<float>(segments)) * kTwoPi;
            const uint32_t v0 = static_cast<uint32_t>(mesh.vertices.size());
            mesh.vertices.push_back({
                { std::cos(a0) * rBottom, yBottom, std::sin(a0) * rBottom },
                { down.x, down.y, down.z },
                { colorBottom.x * 0.72f, colorBottom.y * 0.72f, colorBottom.z * 0.72f }
            });
            mesh.vertices.push_back({
                { std::cos(a1) * rBottom, yBottom, std::sin(a1) * rBottom },
                { down.x, down.y, down.z },
                { colorBottom.x * 0.72f, colorBottom.y * 0.72f, colorBottom.z * 0.72f }
            });
            mesh.indices.push_back(cIdx);
            mesh.indices.push_back(v0 + 1);
            mesh.indices.push_back(v0);
        }
    }
}

void AppendSphere(ColoredMeshData& mesh, XMFLOAT3 center, float radius, XMFLOAT3 color, uint32_t stacks, uint32_t slices) {
    const uint32_t base = static_cast<uint32_t>(mesh.vertices.size());
    for (uint32_t i = 0; i <= stacks; ++i) {
        const float v = static_cast<float>(i) / static_cast<float>(stacks);
        const float phi = v * kPi;
        const float sp = std::sin(phi);
        const float cp = std::cos(phi);
        for (uint32_t j = 0; j <= slices; ++j) {
            const float u = static_cast<float>(j) / static_cast<float>(slices);
            const float theta = u * kTwoPi;
            const XMFLOAT3 n{ sp * std::cos(theta), cp, sp * std::sin(theta) };
            mesh.vertices.push_back({
                { center.x + n.x * radius, center.y + n.y * radius, center.z + n.z * radius },
                { n.x, n.y, n.z },
                { color.x, color.y, color.z }
            });
        }
    }
    const uint32_t stride = slices + 1;
    for (uint32_t i = 0; i < stacks; ++i) {
        for (uint32_t j = 0; j < slices; ++j) {
            const uint32_t a = base + i * stride + j;
            const uint32_t b = a + 1;
            const uint32_t c = a + stride;
            const uint32_t d = c + 1;
            mesh.indices.push_back(a);
            mesh.indices.push_back(b);
            mesh.indices.push_back(c);
            mesh.indices.push_back(b);
            mesh.indices.push_back(d);
            mesh.indices.push_back(c);
        }
    }
}

} // namespace

XMFLOAT2 OctahedralEncode(XMFLOAT3 dir) {
    const XMFLOAT3 d = NormalizeSafe(dir);
    const float l1 = std::abs(d.x) + std::abs(d.y) + std::abs(d.z);
    float px = d.x / l1;
    float pz = d.z / l1;
    const float py = d.y / l1;

    if (py < 0.0f) {
        const float ox = (1.0f - std::abs(pz)) * (px >= 0.0f ? 1.0f : -1.0f);
        const float oz = (1.0f - std::abs(px)) * (pz >= 0.0f ? 1.0f : -1.0f);
        px = ox;
        pz = oz;
    }

    return { px * 0.5f + 0.5f, pz * 0.5f + 0.5f };
}

XMFLOAT3 OctahedralDecode(XMFLOAT2 uv) {
    float x = uv.x * 2.0f - 1.0f;
    float z = uv.y * 2.0f - 1.0f;
    const float y = 1.0f - std::abs(x) - std::abs(z);
    if (y < 0.0f) {
        const float t = -y;
        x += (x >= 0.0f) ? -t : t;
        z += (z >= 0.0f) ? -t : t;
    }
    return NormalizeSafe({ x, y, z });
}

XMFLOAT2 HemiOctahedralEncode(XMFLOAT3 dir) {
    XMFLOAT3 d = NormalizeSafe(dir);
    if (d.y < 0.0f) {
        d.y = 0.0f;
        d = NormalizeSafe(d);
    }
    const float l1 = std::abs(d.x) + d.y + std::abs(d.z);
    const float px = d.x / l1;
    const float pz = d.z / l1;
    const float ox = px + pz;
    const float oz = px - pz;
    return { ox * 0.5f + 0.5f, oz * 0.5f + 0.5f };
}

XMFLOAT3 HemiOctahedralDecode(XMFLOAT2 uv) {
    const float ox = uv.x * 2.0f - 1.0f;
    const float oz = uv.y * 2.0f - 1.0f;
    const float x = (ox + oz) * 0.5f;
    const float z = (ox - oz) * 0.5f;
    const float y = std::max(0.0f, 1.0f - std::abs(x) - std::abs(z));
    return NormalizeSafe({ x, y, z });
}

XMFLOAT3 CylindricalDecode(uint32_t tileIdx, uint32_t totalTiles) {
    const float denom = static_cast<float>(std::max(1u, totalTiles));
    const float angle = (static_cast<float>(tileIdx) / denom) * kTwoPi;
    return { std::sin(angle), 0.0f, std::cos(angle) };
}

void BuildOrthonormalBasis(XMFLOAT3 viewDir, XMFLOAT3& outRight, XMFLOAT3& outUp) {
    const XMFLOAT3 d = NormalizeSafe(viewDir);
    const XMFLOAT3 upRef = (std::abs(d.y) > 0.999f)
        ? XMFLOAT3{ 0.0f, 0.0f, (d.y >= 0.0f) ? -1.0f : 1.0f }
        : XMFLOAT3{ 0.0f, 1.0f, 0.0f };
    const XMVECTOR dV = XMLoadFloat3(&d);
    const XMVECTOR uRefV = XMLoadFloat3(&upRef);
    const XMVECTOR rV = XMVector3Normalize(XMVector3Cross(uRefV, dV));
    const XMVECTOR uV = XMVector3Normalize(XMVector3Cross(dV, rV));
    XMStoreFloat3(&outRight, rV);
    XMStoreFloat3(&outUp, uV);
}

Packed8Strips Pack8Strips(const std::array<StripBounds4Bit, kImpostorStripCount>& strips) {
    Packed8Strips out{};
    for (uint32_t s = 0; s < 4; ++s) {
        const uint32_t byteVal = (static_cast<uint32_t>(strips[s].minQ & 0x0Fu)) |
                                 (static_cast<uint32_t>(strips[s].maxQ & 0x0Fu) << 4u);
        out.word0 |= (byteVal << (s * 8u));
    }
    for (uint32_t s = 0; s < 4; ++s) {
        const uint32_t byteVal = (static_cast<uint32_t>(strips[4u + s].minQ & 0x0Fu)) |
                                 (static_cast<uint32_t>(strips[4u + s].maxQ & 0x0Fu) << 4u);
        out.word1 |= (byteVal << (s * 8u));
    }
    return out;
}

std::array<StripBounds4Bit, kImpostorStripCount> Unpack8Strips(Packed8Strips packed) {
    std::array<StripBounds4Bit, kImpostorStripCount> out{};
    for (uint32_t s = 0; s < 4; ++s) {
        const uint32_t b = (packed.word0 >> (s * 8u)) & 0xFFu;
        out[s].minQ = static_cast<uint8_t>(b & 0x0Fu);
        out[s].maxQ = static_cast<uint8_t>((b >> 4u) & 0x0Fu);
    }
    for (uint32_t s = 0; s < 4; ++s) {
        const uint32_t b = (packed.word1 >> (s * 8u)) & 0xFFu;
        out[4u + s].minQ = static_cast<uint8_t>(b & 0x0Fu);
        out[4u + s].maxQ = static_cast<uint8_t>((b >> 4u) & 0x0Fu);
    }
    return out;
}

StripBounds4Bit UnionStripBounds(StripBounds4Bit a, StripBounds4Bit b) {
    if (a.IsEmpty()) {
        return b;
    }
    if (b.IsEmpty()) {
        return a;
    }
    return { std::min(a.minQ, b.minQ), std::max(a.maxQ, b.maxQ) };
}

ColoredMeshData GenerateProceduralPalmTree() {
    ColoredMeshData mesh{};
    mesh.sourceLabel = "Procedural Palm Tree";

    // 1. Slender gently curved trunk (leaves lots of empty margin in the lower card for 8-Strip savings!)
    constexpr uint32_t kRings = 16;
    constexpr uint32_t kSides = 12;
    const float trunkHeight = 1.55f;

    auto trunkCenterAt = [&](float t) -> XMFLOAT3 {
        return {
            std::sin(t * kPi * 0.65f) * 0.08f,
            -0.95f + t * trunkHeight,
            std::sin(t * kPi * 0.4f) * 0.04f,
        };
    };

    const uint32_t trunkBase = static_cast<uint32_t>(mesh.vertices.size());
    for (uint32_t r = 0; r <= kRings; ++r) {
        const float t = static_cast<float>(r) / static_cast<float>(kRings);
        const XMFLOAT3 c = trunkCenterAt(t);
        const float ridge = ((r % 2u) == 0u) ? 1.07f : 0.94f;
        const float radius = (0.085f * (1.0f - t) + 0.042f * t) * ridge;
        const XMFLOAT3 barkColor{
            0.34f + 0.06f * (r % 2u) - 0.04f * t,
            0.23f + 0.04f * (r % 2u) - 0.02f * t,
            0.14f + 0.02f * (r % 2u),
        };

        for (uint32_t s = 0; s <= kSides; ++s) {
            const float a = (static_cast<float>(s) / static_cast<float>(kSides)) * kTwoPi;
            const XMFLOAT3 n{ std::cos(a), 0.10f, std::sin(a) };
            const XMFLOAT3 nn = NormalizeSafe(n);
            mesh.vertices.push_back({
                { c.x + std::cos(a) * radius, c.y, c.z + std::sin(a) * radius },
                { nn.x, nn.y, nn.z },
                { barkColor.x, barkColor.y, barkColor.z }
            });
        }
    }

    const uint32_t stride = kSides + 1;
    for (uint32_t r = 0; r < kRings; ++r) {
        for (uint32_t s = 0; s < kSides; ++s) {
            const uint32_t i0 = trunkBase + r * stride + s;
            const uint32_t i1 = i0 + 1;
            const uint32_t i2 = i0 + stride;
            const uint32_t i3 = i2 + 1;
            mesh.indices.push_back(i0);
            mesh.indices.push_back(i1);
            mesh.indices.push_back(i2);
            mesh.indices.push_back(i1);
            mesh.indices.push_back(i3);
            mesh.indices.push_back(i2);
        }
    }

    const XMFLOAT3 crown = trunkCenterAt(1.0f);

    // 2. Three coconuts under the crown hub
    for (uint32_t i = 0; i < 3; ++i) {
        const float a = (static_cast<float>(i) / 3.0f) * kTwoPi;
        AppendSphere(
            mesh,
            { crown.x + std::cos(a) * 0.065f, crown.y - 0.05f, crown.z + std::sin(a) * 0.065f },
            0.055f,
            { 0.30f, 0.20f, 0.10f },
            5, 8
        );
    }

    // 3. Two rings of arching palm fronds (upper bright fronds + lower drooping fronds)
    auto addFrond = [&](float azimuth, float elevStart, float droop, float length, float halfWidth, float shade) {
        const XMFLOAT3 dir{ std::cos(azimuth), 0.0f, std::sin(azimuth) };
        const XMFLOAT3 side{ -std::sin(azimuth), 0.0f, std::cos(azimuth) };
        constexpr uint32_t kSegs = 8;

        for (uint32_t i = 0; i < kSegs; ++i) {
            const float t0 = static_cast<float>(i) / static_cast<float>(kSegs);
            const float t1 = static_cast<float>(i + 1) / static_cast<float>(kSegs);

            auto spineAt = [&](float t) -> XMFLOAT3 {
                const float r = t * length;
                const float y = std::sin(t * kPi * 0.85f) * elevStart - t * t * droop;
                return {
                    crown.x + dir.x * r,
                    crown.y + y,
                    crown.z + dir.z * r,
                };
            };

            auto widthAt = [&](float t) -> float {
                const float env = std::sin(std::clamp(t, 0.02f, 0.99f) * kPi);
                return halfWidth * (0.35f + 0.85f * env);
            };

            const XMFLOAT3 s0 = spineAt(t0);
            const XMFLOAT3 s1 = spineAt(t1);
            const float w0 = widthAt(t0);
            const float w1 = widthAt(t1);
            const float vDip0 = -w0 * 0.28f;
            const float vDip1 = -w1 * 0.28f;

            const XMFLOAT3 baseCol{ (0.14f + 0.08f * t0) * shade, (0.44f + 0.16f * t0) * shade, 0.11f * shade };
            const XMFLOAT3 tipCol{ (0.14f + 0.08f * t1) * shade, (0.44f + 0.16f * t1) * shade, 0.11f * shade };

            // Left leaflet ribbon
            AppendQuadDoubleSided(
                mesh,
                s0,
                { s0.x + side.x * w0, s0.y + vDip0, s0.z + side.z * w0 },
                { s1.x + side.x * w1, s1.y + vDip1, s1.z + side.z * w1 },
                s1,
                baseCol, baseCol, tipCol, tipCol
            );
            // Right leaflet ribbon
            AppendQuadDoubleSided(
                mesh,
                { s0.x - side.x * w0, s0.y + vDip0, s0.z - side.z * w0 },
                s0,
                s1,
                { s1.x - side.x * w1, s1.y + vDip1, s1.z - side.z * w1 },
                baseCol, baseCol, tipCol, tipCol
            );
        }
    };

    for (uint32_t i = 0; i < 6; ++i) {
        const float az = (static_cast<float>(i) / 6.0f) * kTwoPi + 0.12f;
        addFrond(az, 0.34f, 0.50f, 0.88f, 0.16f, 0.90f);
    }
    for (uint32_t i = 0; i < 5; ++i) {
        const float az = (static_cast<float>(i) / 5.0f) * kTwoPi + 0.45f;
        addFrond(az, 0.46f, 0.30f, 0.68f, 0.13f, 1.12f);
    }

    NormalizeColoredMeshToUnitSphere(mesh);
    return mesh;
}

ColoredMeshData GenerateProceduralConiferTree() {
    ColoredMeshData mesh{};
    mesh.sourceLabel = "Procedural Conifer Tree";

    // Trunk
    AppendConeRing(mesh, -1.0f, 0.1f, 0.11f, 0.05f, 10, { 0.28f, 0.18f, 0.10f }, { 0.24f, 0.15f, 0.08f });

    // 5 stacked pine tiers
    struct Tier { float y0, y1, r0, r1, shade; };
    const Tier kTiers[] = {
        { -0.45f, 0.15f, 0.68f, 0.10f, 0.78f },
        { -0.10f, 0.46f, 0.56f, 0.08f, 0.88f },
        {  0.22f, 0.72f, 0.43f, 0.06f, 0.98f },
        {  0.48f, 0.92f, 0.31f, 0.04f, 1.06f },
        {  0.70f, 1.12f, 0.19f, 0.00f, 1.14f },
    };

    for (const Tier& t : kTiers) {
        AppendConeRing(
            mesh,
            t.y0, t.y1, t.r0, t.r1, 14,
            { 0.10f * t.shade, 0.30f * t.shade, 0.13f * t.shade },
            { 0.16f * t.shade, 0.44f * t.shade, 0.18f * t.shade }
        );
    }

    NormalizeColoredMeshToUnitSphere(mesh);
    return mesh;
}

ColoredMeshData ConvertMeshDataToColored(const MeshData& src) {
    ColoredMeshData dst{};
    dst.boundsCenter = src.boundsCenter;
    dst.boundsRadius = src.boundsRadius;
    dst.sourceLabel = src.sourceLabel;
    dst.indices = src.indices;
    dst.vertices.reserve(src.vertices.size());

    for (const MeshVertex& v : src.vertices) {
        dst.vertices.push_back({
            { v.position.x, v.position.y, v.position.z },
            { v.normal.x, v.normal.y, v.normal.z },
            { 0.76f, 0.79f, 0.84f }
        });
    }
    return dst;
}

void BuildForestGridInstances(
    uint32_t gridSize,
    float spacingMultiplier,
    bool randomYRotation,
    XMFLOAT3 modelBoundsCenter,
    float modelBoundsRadius,
    std::vector<ImpostorGpuInstance>& outInstances,
    XMFLOAT3& outGridCenter,
    float& outGridRadius) {
    const uint32_t n = std::clamp(gridSize, 1u, 32u);
    const float spacing = std::clamp(spacingMultiplier, 0.5f, 4.0f);
    const float safeRadius = std::max(modelBoundsRadius, 0.05f);
    const float step = safeRadius * 2.0f * spacing;
    const float halfSpan = 0.5f * static_cast<float>(n - 1u) * step;

    outInstances.clear();
    outInstances.reserve(static_cast<size_t>(n) * n);

    for (uint32_t iz = 0; iz < n; ++iz) {
        const float oz = static_cast<float>(iz) * step - halfSpan;
        for (uint32_t ix = 0; ix < n; ++ix) {
            const float ox = static_cast<float>(ix) * step - halfSpan;
            const uint32_t idx = iz * n + ix;

            float yaw = 0.0f;
            if (randomYRotation && (n > 1u || idx > 0u)) {
                const uint32_t h = HashU32(idx + 1337u);
                yaw = (static_cast<float>(h & 0xFFFFu) / 65536.0f) * kTwoPi;
            }
            const float s = std::sin(yaw);
            const float c = std::cos(yaw);

            ImpostorGpuInstance inst{};
            const XMMATRIX world = XMMatrixRotationY(yaw) * XMMatrixTranslation(ox, 0.0f, oz);
            XMStoreFloat4x4(&inst.world, world);
            inst.worldBoundsSphere = {
                modelBoundsCenter.x + ox,
                modelBoundsCenter.y,
                modelBoundsCenter.z + oz,
                safeRadius
            };
            inst.rotSinCosScale = { s, c, 1.0f, static_cast<float>(idx) };
            outInstances.push_back(inst);
        }
    }

    outGridCenter = modelBoundsCenter;
    outGridRadius = (n == 1u)
        ? safeRadius
        : (std::sqrt(2.0f) * halfSpan + safeRadius);
}

} // namespace gfxbox
