#include "utils/camera.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>

namespace gfxbox {

using namespace DirectX;

namespace {

constexpr float kMaxPitch = 1.52f; // ~87 degrees

XMFLOAT3 OrbitOffset(float yaw, float pitch, float distance) {
    const float cp = std::cos(pitch);
    return {
        distance * cp * std::sin(yaw),
        distance * std::sin(pitch),
        distance * cp * std::cos(yaw),
    };
}

XMFLOAT3 FlyForwardFromAngles(float yaw, float pitch) {
    const float cp = std::cos(pitch);
    return {
        cp * std::sin(yaw),
        std::sin(pitch),
        cp * std::cos(yaw),
    };
}

} // namespace

OrbitFlyCamera::OrbitFlyCamera() {
    Reset();
}

void OrbitFlyCamera::Reset() {
    FrameBounds({ 0.0f, 0.0f, 0.0f }, 1.0f);
}

void OrbitFlyCamera::FrameBounds(XMFLOAT3 center, float radius) {
    const float safeRadius = std::max(radius, 0.05f);
    target_ = center;
    distance_ = safeRadius * 2.7f;
    orbitYaw_ = 0.45f;
    orbitPitch_ = 0.30f;
    nearZ_ = std::max(0.005f, safeRadius * 0.02f);
    farZ_ = std::max(50.0f, safeRadius * 120.0f);
    moveSpeed_ = safeRadius * 2.5f;

    const XMFLOAT3 offset = OrbitOffset(orbitYaw_, orbitPitch_, distance_);
    flyPosition_ = { center.x + offset.x, center.y + offset.y, center.z + offset.z };
    const XMVECTOR fwd = XMVector3Normalize(XMLoadFloat3(&target_) - XMLoadFloat3(&flyPosition_));
    XMFLOAT3 f{};
    XMStoreFloat3(&f, fwd);
    flyPitch_ = std::asin(std::clamp(f.y, -0.999f, 0.999f));
    flyYaw_ = std::atan2(f.x, f.z);
}

void OrbitFlyCamera::SetMode(CameraMode mode) {
    if (mode == mode_) {
        return;
    }

    if (mode == CameraMode::Fly) {
        flyPosition_ = Position();
        const XMVECTOR fwd = XMVector3Normalize(XMLoadFloat3(&target_) - XMLoadFloat3(&flyPosition_));
        XMFLOAT3 f{};
        XMStoreFloat3(&f, fwd);
        flyPitch_ = std::asin(std::clamp(f.y, -0.999f, 0.999f));
        flyYaw_ = std::atan2(f.x, f.z);
    } else {
        const XMFLOAT3 fwd = Forward();
        target_ = {
            flyPosition_.x + fwd.x * distance_,
            flyPosition_.y + fwd.y * distance_,
            flyPosition_.z + fwd.z * distance_,
        };
        const XMVECTOR offset = XMVectorSet(
            flyPosition_.x - target_.x,
            flyPosition_.y - target_.y,
            flyPosition_.z - target_.z,
            0.0f
        );
        const float len = XMVectorGetX(XMVector3Length(offset));
        if (len > 1e-4f) {
            distance_ = len;
            XMFLOAT3 dir{};
            XMStoreFloat3(&dir, XMVectorScale(offset, 1.0f / len));
            orbitPitch_ = std::clamp(std::asin(std::clamp(dir.y, -0.999f, 0.999f)), -kMaxPitch, kMaxPitch);
            orbitYaw_ = std::atan2(dir.x, dir.z);
        }
    }
    mode_ = mode;
}

void OrbitFlyCamera::SetAspectRatio(float aspect) {
    aspect_ = std::max(0.01f, aspect);
}

void OrbitFlyCamera::SetClipPlanes(float nearZ, float farZ) {
    nearZ_ = std::max(0.001f, nearZ);
    farZ_ = std::max(nearZ_ + 0.1f, farZ);
}

void OrbitFlyCamera::UpdateFromImGui(float deltaSeconds, uint32_t viewportWidth, uint32_t viewportHeight) {
    if (viewportHeight > 0) {
        aspect_ = static_cast<float>(viewportWidth) / static_cast<float>(viewportHeight);
    }
    if (ImGui::GetCurrentContext() == nullptr) {
        return;
    }

    const ImGuiIO& io = ImGui::GetIO();

    if (!io.WantCaptureMouse) {
        if (mode_ == CameraMode::Orbit) {
            if (ImGui::IsMouseDragging(ImGuiMouseButton_Left) && !io.KeyShift) {
                orbitYaw_ -= io.MouseDelta.x * 0.006f;
                orbitPitch_ = std::clamp(orbitPitch_ + io.MouseDelta.y * 0.006f, -kMaxPitch, kMaxPitch);
            }
            if (ImGui::IsMouseDragging(ImGuiMouseButton_Middle) ||
                (ImGui::IsMouseDragging(ImGuiMouseButton_Left) && io.KeyShift)) {
                const XMFLOAT3 pos = Position();
                const XMVECTOR posVec = XMLoadFloat3(&pos);
                const XMVECTOR tgtVec = XMLoadFloat3(&target_);
                const XMVECTOR fwd = XMVector3Normalize(tgtVec - posVec);
                const XMVECTOR right = XMVector3Normalize(XMVector3Cross(fwd, XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f)));
                const XMVECTOR up = XMVector3Cross(right, fwd);
                const float panScale = distance_ * 0.0018f;
                const XMVECTOR newTarget = tgtVec - right * (io.MouseDelta.x * panScale) + up * (io.MouseDelta.y * panScale);
                XMStoreFloat3(&target_, newTarget);
            }
            if (std::abs(io.MouseWheel) > 0.0f) {
                const float factor = std::pow(0.88f, io.MouseWheel);
                distance_ = std::clamp(distance_ * factor, 0.1f, 500.0f);
            }
        } else {
            if (ImGui::IsMouseDragging(ImGuiMouseButton_Right) || ImGui::IsMouseDragging(ImGuiMouseButton_Left)) {
                flyYaw_ -= io.MouseDelta.x * 0.0045f;
                flyPitch_ = std::clamp(flyPitch_ - io.MouseDelta.y * 0.0045f, -kMaxPitch, kMaxPitch);
            }
            if (std::abs(io.MouseWheel) > 0.0f) {
                const XMFLOAT3 f = Forward();
                const float step = io.MouseWheel * moveSpeed_ * 0.2f;
                flyPosition_.x += f.x * step;
                flyPosition_.y += f.y * step;
                flyPosition_.z += f.z * step;
            }
        }
    }

    if (!io.WantCaptureKeyboard && mode_ == CameraMode::Fly) {
        const XMFLOAT3 fwdFloat = Forward();
        const XMVECTOR fwd = XMLoadFloat3(&fwdFloat);
        const XMVECTOR worldUp = XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f);
        const XMVECTOR right = XMVector3Normalize(XMVector3Cross(fwd, worldUp));

        XMVECTOR move = XMVectorZero();
        if (ImGui::IsKeyDown(ImGuiKey_W)) move += fwd;
        if (ImGui::IsKeyDown(ImGuiKey_S)) move -= fwd;
        if (ImGui::IsKeyDown(ImGuiKey_D)) move += right;
        if (ImGui::IsKeyDown(ImGuiKey_A)) move -= right;
        if (ImGui::IsKeyDown(ImGuiKey_E) || ImGui::IsKeyDown(ImGuiKey_Space)) move += worldUp;
        if (ImGui::IsKeyDown(ImGuiKey_Q)) move -= worldUp;

        if (XMVectorGetX(XMVector3LengthSq(move)) > 1e-6f) {
            const float boost = io.KeyShift ? 2.5f : 1.0f;
            move = XMVector3Normalize(move) * (moveSpeed_ * boost * deltaSeconds);
            const XMVECTOR newPos = XMLoadFloat3(&flyPosition_) + move;
            XMStoreFloat3(&flyPosition_, newPos);
        }
    }
}

XMFLOAT3 OrbitFlyCamera::Position() const {
    if (mode_ == CameraMode::Orbit) {
        const XMFLOAT3 off = OrbitOffset(orbitYaw_, orbitPitch_, distance_);
        return { target_.x + off.x, target_.y + off.y, target_.z + off.z };
    }
    return flyPosition_;
}

XMFLOAT3 OrbitFlyCamera::Forward() const {
    if (mode_ == CameraMode::Orbit) {
        const XMFLOAT3 pos = Position();
        const XMVECTOR dir = XMVector3Normalize(XMLoadFloat3(&target_) - XMLoadFloat3(&pos));
        XMFLOAT3 out{};
        XMStoreFloat3(&out, dir);
        return out;
    }
    return FlyForwardFromAngles(flyYaw_, flyPitch_);
}

XMMATRIX OrbitFlyCamera::ViewMatrix() const {
    const XMFLOAT3 pos = Position();
    const XMFLOAT3 fwd = Forward();
    const XMVECTOR eye = XMLoadFloat3(&pos);
    const XMVECTOR dir = XMLoadFloat3(&fwd);
    return XMMatrixLookToRH(eye, dir, XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f));
}

XMMATRIX OrbitFlyCamera::ProjectionMatrix() const {
    return XMMatrixPerspectiveFovRH(fovYRadians_, aspect_, nearZ_, farZ_);
}

XMMATRIX OrbitFlyCamera::ViewProjectionMatrix() const {
    return XMMatrixMultiply(ViewMatrix(), ProjectionMatrix());
}

FrustumData OrbitFlyCamera::ExtractFrustum() const {
    return ExtractFrustumFromMatrix(ViewProjectionMatrix());
}

FrustumData OrbitFlyCamera::ExtractFrustumFromMatrix(FXMMATRIX viewProj) {
    FrustumData frustum{};
    XMFLOAT4X4 m{};
    XMStoreFloat4x4(&m, viewProj);

    auto normalizePlane = [](float a, float b, float c, float d) -> XMFLOAT4 {
        const float len = std::sqrt(a * a + b * b + c * c);
        if (len > 1e-8f) {
            const float inv = 1.0f / len;
            return { a * inv, b * inv, c * inv, d * inv };
        }
        return { 0.0f, 0.0f, 0.0f, 0.0f };
    };

    // Row-vector convention: clip = worldPos * viewProj.
    // Left, Right, Bottom, Top, Near (z >= 0), Far (w - z >= 0).
    frustum.planes[0] = normalizePlane(m._14 + m._11, m._24 + m._21, m._34 + m._31, m._44 + m._41);
    frustum.planes[1] = normalizePlane(m._14 - m._11, m._24 - m._21, m._34 - m._31, m._44 - m._41);
    frustum.planes[2] = normalizePlane(m._14 + m._12, m._24 + m._22, m._34 + m._32, m._44 + m._42);
    frustum.planes[3] = normalizePlane(m._14 - m._12, m._24 - m._22, m._34 - m._32, m._44 - m._42);
    frustum.planes[4] = normalizePlane(m._13, m._23, m._33, m._43);
    frustum.planes[5] = normalizePlane(m._14 - m._13, m._24 - m._23, m._34 - m._33, m._44 - m._43);

    const XMMATRIX invVp = XMMatrixInverse(nullptr, viewProj);
    constexpr std::array<XMFLOAT3, 8> kNdcCorners = {{
        { -1.0f, -1.0f, 0.0f }, // Near BL
        {  1.0f, -1.0f, 0.0f }, // Near BR
        {  1.0f,  1.0f, 0.0f }, // Near TR
        { -1.0f,  1.0f, 0.0f }, // Near TL
        { -1.0f, -1.0f, 1.0f }, // Far BL
        {  1.0f, -1.0f, 1.0f }, // Far BR
        {  1.0f,  1.0f, 1.0f }, // Far TR
        { -1.0f,  1.0f, 1.0f }, // Far TL
    }};

    for (size_t i = 0; i < 8; ++i) {
        const XMVECTOR ndc = XMLoadFloat3(&kNdcCorners[i]);
        const XMVECTOR world = XMVector3TransformCoord(ndc, invVp);
        XMStoreFloat3(&frustum.corners[i], world);
    }

    return frustum;
}

bool OrbitFlyCamera::IsSphereInFrustum(const FrustumData& frustum, XMFLOAT3 center, float radius) {
    for (const XMFLOAT4& p : frustum.planes) {
        const float dist = p.x * center.x + p.y * center.y + p.z * center.z + p.w;
        if (dist < -radius) {
            return false;
        }
    }
    return true;
}

} // namespace gfxbox
