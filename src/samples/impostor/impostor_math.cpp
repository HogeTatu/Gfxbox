#include "samples/impostor/impostor_math.h"

#if defined(_MSC_VER)
#pragma warning(push, 0)
#endif
#include <cgltf.h>
#if defined(_MSC_VER)
#pragma warning(pop)
#endif

#include <Windows.h>
#include <objbase.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <cctype>
#include <cfloat>
#include <cmath>
#include <cstring>
#include <unordered_map>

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
    mesh.vertices.push_back({ { p0.x, p0.y, p0.z }, { n0.x, n0.y, n0.z }, { c0.x, c0.y, c0.z }, { 0.0f, 0.0f } });
    mesh.vertices.push_back({ { p1.x, p1.y, p1.z }, { n1.x, n1.y, n1.z }, { c1.x, c1.y, c1.z }, { 0.0f, 0.0f } });
    mesh.vertices.push_back({ { p2.x, p2.y, p2.z }, { n2.x, n2.y, n2.z }, { c2.x, c2.y, c2.z }, { 0.0f, 0.0f } });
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
            { colorBottom.x, colorBottom.y, colorBottom.z },
            { 0.0f, 0.0f }
        });
        mesh.vertices.push_back({
            { ca * rTop, yTop, sa * rTop },
            { n.x, n.y, n.z },
            { colorTop.x, colorTop.y, colorTop.z },
            { 0.0f, 0.0f }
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
            { colorBottom.x * 0.65f, colorBottom.y * 0.65f, colorBottom.z * 0.65f },
            { 0.0f, 0.0f }
        });
        for (uint32_t s = 0; s < segments; ++s) {
            const float a0 = (static_cast<float>(s) / static_cast<float>(segments)) * kTwoPi;
            const float a1 = (static_cast<float>(s + 1) / static_cast<float>(segments)) * kTwoPi;
            const uint32_t v0 = static_cast<uint32_t>(mesh.vertices.size());
            mesh.vertices.push_back({
                { std::cos(a0) * rBottom, yBottom, std::sin(a0) * rBottom },
                { down.x, down.y, down.z },
                { colorBottom.x * 0.72f, colorBottom.y * 0.72f, colorBottom.z * 0.72f },
                { 0.0f, 0.0f }
            });
            mesh.vertices.push_back({
                { std::cos(a1) * rBottom, yBottom, std::sin(a1) * rBottom },
                { down.x, down.y, down.z },
                { colorBottom.x * 0.72f, colorBottom.y * 0.72f, colorBottom.z * 0.72f },
                { 0.0f, 0.0f }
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
                { color.x, color.y, color.z },
                { 0.0f, 0.0f }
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
                { barkColor.x, barkColor.y, barkColor.z },
                { 0.0f, 0.0f }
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
    mesh.materials.push_back(ImpostorMaterialData{});
    mesh.submeshes.push_back({ 0u, static_cast<uint32_t>(mesh.indices.size()), 0u });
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
    mesh.materials.push_back(ImpostorMaterialData{});
    mesh.submeshes.push_back({ 0u, static_cast<uint32_t>(mesh.indices.size()), 0u });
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
            { 0.76f, 0.79f, 0.84f },
            { 0.0f, 0.0f }
        });
    }
    dst.materials.push_back(ImpostorMaterialData{});
    dst.submeshes.push_back({ 0u, static_cast<uint32_t>(dst.indices.size()), 0u });
    return dst;
}

namespace {

std::string ToLowerAscii(std::string s) {
    for (char& ch : s) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return s;
}

struct ScopedComInit {
    bool shouldUninit = false;
    ScopedComInit() {
        const HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        shouldUninit = SUCCEEDED(hr);
    }
    ~ScopedComInit() {
        if (shouldUninit) {
            CoUninitialize();
        }
    }
};

bool DecodeImageViaWic(
    IWICImagingFactory* factory,
    const std::filesystem::path* filePath,
    const uint8_t* memoryBytes,
    size_t memorySize,
    ImpostorTextureData& outTex) {
    outTex = {};
    if (!factory) {
        return false;
    }

    Microsoft::WRL::ComPtr<IWICBitmapDecoder> decoder;
    Microsoft::WRL::ComPtr<IWICStream> stream;

    HRESULT hr = E_FAIL;
    if (filePath) {
        hr = factory->CreateDecoderFromFilename(
            filePath->c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder);
    } else if (memoryBytes && memorySize > 0 && memorySize <= UINT32_MAX) {
        hr = factory->CreateStream(&stream);
        if (SUCCEEDED(hr)) {
            hr = stream->InitializeFromMemory(const_cast<BYTE*>(memoryBytes), static_cast<DWORD>(memorySize));
        }
        if (SUCCEEDED(hr)) {
            hr = factory->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &decoder);
        }
    }
    if (FAILED(hr) || !decoder) {
        return false;
    }

    Microsoft::WRL::ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, &frame)) || !frame) {
        return false;
    }

    UINT w = 0;
    UINT h = 0;
    if (FAILED(frame->GetSize(&w, &h)) || w == 0 || h == 0) {
        return false;
    }

    Microsoft::WRL::ComPtr<IWICFormatConverter> converter;
    if (FAILED(factory->CreateFormatConverter(&converter)) || !converter) {
        return false;
    }
    if (FAILED(converter->Initialize(
            frame.Get(), GUID_WICPixelFormat32bppRGBA,
            WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
        return false;
    }

    const uint64_t rowPitch = static_cast<uint64_t>(w) * 4ull;
    const uint64_t totalBytes = rowPitch * static_cast<uint64_t>(h);
    if (totalBytes > static_cast<uint64_t>(256ull * 1024ull * 1024ull)) {
        return false;
    }

    outTex.width = w;
    outTex.height = h;
    outTex.rgba.resize(static_cast<size_t>(totalBytes));
    if (FAILED(converter->CopyPixels(
            nullptr, static_cast<UINT>(rowPitch), static_cast<UINT>(totalBytes), outTex.rgba.data()))) {
        outTex = {};
        return false;
    }
    return true;
}

void RecomputeMissingNormals(
    std::vector<ImpostorVertex>& vertices,
    const std::vector<uint32_t>& indices,
    uint32_t baseVertex,
    uint32_t vertexCount,
    uint32_t baseIndex,
    uint32_t indexCount) {
    for (uint32_t i = 0; i < vertexCount; ++i) {
        vertices[baseVertex + i].normal[0] = 0.0f;
        vertices[baseVertex + i].normal[1] = 0.0f;
        vertices[baseVertex + i].normal[2] = 0.0f;
    }
    for (uint32_t i = 0; i + 2 < indexCount; i += 3) {
        const uint32_t i0 = indices[baseIndex + i + 0];
        const uint32_t i1 = indices[baseIndex + i + 1];
        const uint32_t i2 = indices[baseIndex + i + 2];
        const XMVECTOR p0 = XMVectorSet(vertices[i0].position[0], vertices[i0].position[1], vertices[i0].position[2], 0.0f);
        const XMVECTOR p1 = XMVectorSet(vertices[i1].position[0], vertices[i1].position[1], vertices[i1].position[2], 0.0f);
        const XMVECTOR p2 = XMVectorSet(vertices[i2].position[0], vertices[i2].position[1], vertices[i2].position[2], 0.0f);
        XMFLOAT3 fn{};
        XMStoreFloat3(&fn, XMVector3Cross(p1 - p0, p2 - p0));
        for (uint32_t idx : { i0, i1, i2 }) {
            vertices[idx].normal[0] += fn.x;
            vertices[idx].normal[1] += fn.y;
            vertices[idx].normal[2] += fn.z;
        }
    }
    for (uint32_t i = 0; i < vertexCount; ++i) {
        const XMFLOAT3 n = NormalizeSafe({
            vertices[baseVertex + i].normal[0],
            vertices[baseVertex + i].normal[1],
            vertices[baseVertex + i].normal[2],
        });
        vertices[baseVertex + i].normal[0] = n.x;
        vertices[baseVertex + i].normal[1] = n.y;
        vertices[baseVertex + i].normal[2] = n.z;
    }
}

void LoadImpostorGltfNodeRecursive(
    const cgltf_data* data,
    const cgltf_node* node,
    std::unordered_map<uint32_t, std::vector<uint32_t>>& indicesByMaterial,
    std::vector<ImpostorVertex>& outVertices) {
    if (!node) {
        return;
    }

    if (node->mesh) {
        float worldArr[16]{};
        cgltf_node_transform_world(node, worldArr);
        // cgltf outputs column-major 4x4 matrix
        const XMMATRIX worldMat(
            worldArr[0],  worldArr[1],  worldArr[2],  worldArr[3],
            worldArr[4],  worldArr[5],  worldArr[6],  worldArr[7],
            worldArr[8],  worldArr[9],  worldArr[10], worldArr[11],
            worldArr[12], worldArr[13], worldArr[14], worldArr[15]
        );
        XMVECTOR det{};
        const XMMATRIX normalMat = XMMatrixTranspose(XMMatrixInverse(&det, worldMat));

        const cgltf_mesh* mesh = node->mesh;
        for (cgltf_size p = 0; p < mesh->primitives_count; ++p) {
            const cgltf_primitive& prim = mesh->primitives[p];
            if (prim.type != cgltf_primitive_type_triangles) {
                continue;
            }

            const cgltf_accessor* posAcc = nullptr;
            const cgltf_accessor* normAcc = nullptr;
            const cgltf_accessor* uvAcc = nullptr;
            const cgltf_accessor* colAcc = nullptr;

            for (cgltf_size a = 0; a < prim.attributes_count; ++a) {
                const cgltf_attribute& attr = prim.attributes[a];
                if (attr.type == cgltf_attribute_type_position && attr.index == 0) {
                    posAcc = attr.data;
                } else if (attr.type == cgltf_attribute_type_normal && attr.index == 0) {
                    normAcc = attr.data;
                } else if (attr.type == cgltf_attribute_type_texcoord && attr.index == 0) {
                    uvAcc = attr.data;
                } else if (attr.type == cgltf_attribute_type_color && attr.index == 0) {
                    colAcc = attr.data;
                }
            }
            if (!posAcc || posAcc->count == 0) {
                continue;
            }

            uint32_t matIdx = 0u;
            if (prim.material && data->materials && prim.material >= data->materials) {
                matIdx = static_cast<uint32_t>(prim.material - data->materials) + 1u; // slot 0 = default material
            }

            const uint32_t baseVertex = static_cast<uint32_t>(outVertices.size());
            const uint32_t vertCount = static_cast<uint32_t>(posAcc->count);
            outVertices.resize(static_cast<size_t>(baseVertex) + vertCount);

            for (uint32_t i = 0; i < vertCount; ++i) {
                float pf[3]{ 0.0f, 0.0f, 0.0f };
                cgltf_accessor_read_float(posAcc, i, pf, 3);
                const XMVECTOR wp = XMVector3TransformCoord(XMVectorSet(pf[0], pf[1], pf[2], 1.0f), worldMat);

                ImpostorVertex v{};
                XMFLOAT3 wpf{};
                XMStoreFloat3(&wpf, wp);
                v.position[0] = wpf.x;
                v.position[1] = wpf.y;
                v.position[2] = wpf.z;

                if (normAcc && i < normAcc->count) {
                    float nf[3]{ 0.0f, 1.0f, 0.0f };
                    cgltf_accessor_read_float(normAcc, i, nf, 3);
                    const XMVECTOR wn = XMVector3TransformNormal(XMVectorSet(nf[0], nf[1], nf[2], 0.0f), normalMat);
                    XMFLOAT3 wnf{};
                    XMStoreFloat3(&wnf, wn);
                    const XMFLOAT3 nn = NormalizeSafe(wnf);
                    v.normal[0] = nn.x;
                    v.normal[1] = nn.y;
                    v.normal[2] = nn.z;
                } else {
                    v.normal[0] = 0.0f;
                    v.normal[1] = 1.0f;
                    v.normal[2] = 0.0f;
                }

                if (uvAcc && i < uvAcc->count) {
                    float uf[2]{ 0.0f, 0.0f };
                    cgltf_accessor_read_float(uvAcc, i, uf, 2);
                    v.uv[0] = uf[0];
                    v.uv[1] = uf[1];
                } else {
                    v.uv[0] = 0.0f;
                    v.uv[1] = 0.0f;
                }

                if (colAcc && i < colAcc->count) {
                    float cf[4]{ 1.0f, 1.0f, 1.0f, 1.0f };
                    cgltf_accessor_read_float(colAcc, i, cf, 4);
                    v.color[0] = cf[0];
                    v.color[1] = cf[1];
                    v.color[2] = cf[2];
                } else {
                    v.color[0] = 1.0f;
                    v.color[1] = 1.0f;
                    v.color[2] = 1.0f;
                }

                outVertices[static_cast<size_t>(baseVertex) + i] = v;
            }

            std::vector<uint32_t>& matIndices = indicesByMaterial[matIdx];
            const uint32_t baseIndex = static_cast<uint32_t>(matIndices.size());
            if (prim.indices) {
                matIndices.reserve(matIndices.size() + prim.indices->count);
                for (cgltf_size i = 0; i < prim.indices->count; ++i) {
                    matIndices.push_back(baseVertex + static_cast<uint32_t>(cgltf_accessor_read_index(prim.indices, i)));
                }
            } else {
                matIndices.reserve(matIndices.size() + vertCount);
                for (uint32_t i = 0; i < vertCount; ++i) {
                    matIndices.push_back(baseVertex + i);
                }
            }

            if (!normAcc) {
                RecomputeMissingNormals(
                    outVertices,
                    matIndices,
                    baseVertex,
                    vertCount,
                    baseIndex,
                    static_cast<uint32_t>(matIndices.size()) - baseIndex);
            }
        }
    }

    for (cgltf_size c = 0; c < node->children_count; ++c) {
        LoadImpostorGltfNodeRecursive(data, node->children[c], indicesByMaterial, outVertices);
    }
}

} // namespace

bool LoadImpostorModelFromFile(
    const std::filesystem::path& filePath,
    ColoredMeshData& outMesh,
    std::string* outError) {
    outMesh = {};

    std::error_code ec;
    if (!std::filesystem::exists(filePath, ec) || !std::filesystem::is_regular_file(filePath, ec)) {
        if (outError) *outError = "Model file does not exist: " + filePath.string();
        return false;
    }

    const std::string ext = ToLowerAscii(filePath.extension().string());
    if (ext == ".obj") {
        MeshData loaded{};
        if (!MeshLoader::LoadFromFile(filePath, loaded, true, outError)) {
            return false;
        }
        outMesh = ConvertMeshDataToColored(loaded);
        return true;
    }

    if (ext != ".glb" && ext != ".gltf") {
        if (outError) *outError = "Unsupported model format '" + ext + "' (supported: .glb, .gltf, .obj).";
        return false;
    }

    cgltf_options options{};
    cgltf_data* data = nullptr;
    const std::string pathStr = filePath.string();
    cgltf_result res = cgltf_parse_file(&options, pathStr.c_str(), &data);
    if (res != cgltf_result_success || !data) {
        if (outError) *outError = "cgltf_parse_file failed for: " + pathStr;
        return false;
    }

    res = cgltf_load_buffers(&options, data, pathStr.c_str());
    if (res != cgltf_result_success) {
        cgltf_free(data);
        if (outError) *outError = "cgltf_load_buffers failed for: " + pathStr;
        return false;
    }

    ScopedComInit comInit;
    Microsoft::WRL::ComPtr<IWICImagingFactory> wicFactory;
    (void)CoCreateInstance(
        CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wicFactory));

    const std::filesystem::path parentDir = filePath.parent_path();
    std::unordered_map<const cgltf_image*, int32_t> imageToTexIdx;

    auto ensureTextureDecoded = [&](const cgltf_texture* tex) -> int32_t {
        if (!tex || !tex->image || !wicFactory) {
            return -1;
        }
        const cgltf_image* img = tex->image;
        const auto it = imageToTexIdx.find(img);
        if (it != imageToTexIdx.end()) {
            return it->second;
        }

        ImpostorTextureData decoded{};
        bool ok = false;
        if (img->buffer_view && img->buffer_view->buffer && img->buffer_view->buffer->data) {
            const uint8_t* ptr = static_cast<const uint8_t*>(img->buffer_view->buffer->data) +
                                 img->buffer_view->offset;
            ok = DecodeImageViaWic(wicFactory.Get(), nullptr, ptr, img->buffer_view->size, decoded);
        } else if (img->uri && img->uri[0] != '\0' && std::strncmp(img->uri, "data:", 5) != 0) {
            std::filesystem::path texPath = parentDir / std::filesystem::path(img->uri);
            if (!std::filesystem::exists(texPath, ec)) {
                // Handle percent-encoded spaces simply if needed
                std::string unescaped;
                const char* s = img->uri;
                for (size_t i = 0; s[i] != '\0'; ++i) {
                    if (s[i] == '%' && s[i + 1] == '2' && s[i + 2] == '0') {
                        unescaped.push_back(' ');
                        i += 2;
                    } else {
                        unescaped.push_back(s[i]);
                    }
                }
                texPath = parentDir / std::filesystem::path(unescaped);
            }
            ok = DecodeImageViaWic(wicFactory.Get(), &texPath, nullptr, 0, decoded);
        }

        int32_t idx = -1;
        if (ok && decoded.width > 0 && decoded.height > 0 && !decoded.rgba.empty()) {
            idx = static_cast<int32_t>(outMesh.textures.size());
            outMesh.textures.push_back(std::move(decoded));
        }
        imageToTexIdx[img] = idx;
        return idx;
    };

    // Slot 0 is default untextured material
    outMesh.materials.push_back(ImpostorMaterialData{});
    for (cgltf_size m = 0; m < data->materials_count; ++m) {
        const cgltf_material& srcMat = data->materials[m];
        ImpostorMaterialData mat{};
        if (srcMat.has_pbr_metallic_roughness) {
            for (int c = 0; c < 4; ++c) {
                mat.baseColorFactor[c] = srcMat.pbr_metallic_roughness.base_color_factor[c];
            }
            mat.albedoTextureIndex = ensureTextureDecoded(
                srcMat.pbr_metallic_roughness.base_color_texture.texture);
        }
        mat.alphaMask = (srcMat.alpha_mode == cgltf_alpha_mode_mask);
        mat.alphaCutoff = srcMat.alpha_cutoff;
        mat.doubleSided = (srcMat.double_sided != 0);
        outMesh.materials.push_back(mat);
    }

    std::unordered_map<uint32_t, std::vector<uint32_t>> indicesByMaterial;
    if (data->scene) {
        for (cgltf_size i = 0; i < data->scene->nodes_count; ++i) {
            LoadImpostorGltfNodeRecursive(data, data->scene->nodes[i], indicesByMaterial, outMesh.vertices);
        }
    } else if (data->scenes_count > 0) {
        for (cgltf_size i = 0; i < data->scenes[0].nodes_count; ++i) {
            LoadImpostorGltfNodeRecursive(data, data->scenes[0].nodes[i], indicesByMaterial, outMesh.vertices);
        }
    } else {
        for (cgltf_size i = 0; i < data->nodes_count; ++i) {
            if (!data->nodes[i].parent) {
                LoadImpostorGltfNodeRecursive(data, &data->nodes[i], indicesByMaterial, outMesh.vertices);
            }
        }
    }

    cgltf_free(data);

    // Flatten grouped indices into deterministic material-sorted submeshes
    std::vector<uint32_t> matKeys;
    matKeys.reserve(indicesByMaterial.size());
    for (const auto& kv : indicesByMaterial) {
        if (!kv.second.empty()) {
            matKeys.push_back(kv.first);
        }
    }
    std::sort(matKeys.begin(), matKeys.end());

    for (uint32_t matIdx : matKeys) {
        const auto& inds = indicesByMaterial[matIdx];
        ImpostorSubmesh sub{};
        sub.indexOffset = static_cast<uint32_t>(outMesh.indices.size());
        sub.indexCount = static_cast<uint32_t>(inds.size());
        sub.materialIndex = (matIdx < outMesh.materials.size()) ? matIdx : 0u;
        outMesh.indices.insert(outMesh.indices.end(), inds.begin(), inds.end());
        outMesh.submeshes.push_back(sub);
    }

    if (outMesh.vertices.empty() || outMesh.indices.empty()) {
        outMesh = {};
        if (outError) *outError = "Model contained no triangle geometry: " + pathStr;
        return false;
    }

    NormalizeColoredMeshToUnitSphere(outMesh);
    outMesh.sourceLabel = filePath.filename().string();
    return true;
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
