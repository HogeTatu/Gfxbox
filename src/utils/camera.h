#pragma once

#include <DirectXMath.h>

#include <array>
#include <cstdint>

namespace gfxbox {

enum class CameraMode {
    Orbit = 0,
    Fly = 1,
};

struct FrustumData {
    // Normalized inward-pointing planes in world space (ax + by + cz + d >= -radius is inside).
    std::array<DirectX::XMFLOAT4, 6> planes{};
    // 8 corners in world space: [0..3] near (BL, BR, TR, TL), [4..7] far (BL, BR, TR, TL).
    std::array<DirectX::XMFLOAT3, 8> corners{};
};

class OrbitFlyCamera {
public:
    OrbitFlyCamera();

    void Reset();
    void FrameBounds(DirectX::XMFLOAT3 center, float radius);
    void SetMode(CameraMode mode);
    CameraMode Mode() const { return mode_; }

    // Reads mouse/keyboard inputs via ImGui::GetIO() when ImGui is not capturing them.
    void UpdateFromImGui(float deltaSeconds, uint32_t viewportWidth, uint32_t viewportHeight);

    void SetAspectRatio(float aspect);
    float AspectRatio() const { return aspect_; }
    float FovYRadians() const { return fovYRadians_; }
    float NearZ() const { return nearZ_; }
    float FarZ() const { return farZ_; }

    void SetClipPlanes(float nearZ, float farZ);
    void SetMoveSpeed(float speed) { moveSpeed_ = speed; }
    float MoveSpeed() const { return moveSpeed_; }

    DirectX::XMFLOAT3 Position() const;
    DirectX::XMFLOAT3 Forward() const;
    DirectX::XMFLOAT3 Target() const { return target_; }
    float Distance() const { return distance_; }

    DirectX::XMMATRIX ViewMatrix() const;
    DirectX::XMMATRIX ProjectionMatrix() const;
    DirectX::XMMATRIX ViewProjectionMatrix() const;
    FrustumData ExtractFrustum() const;

    static FrustumData ExtractFrustumFromMatrix(DirectX::FXMMATRIX viewProj);
    static bool IsSphereInFrustum(const FrustumData& frustum, DirectX::XMFLOAT3 center, float radius);

private:
    CameraMode mode_ = CameraMode::Orbit;

    // Orbit state
    DirectX::XMFLOAT3 target_{ 0.0f, 0.0f, 0.0f };
    float distance_ = 2.7f;
    float orbitYaw_ = 0.45f;
    float orbitPitch_ = 0.30f;

    // Fly state
    DirectX::XMFLOAT3 flyPosition_{ 0.0f, 0.0f, 2.7f };
    float flyYaw_ = 0.45f;
    float flyPitch_ = -0.30f;
    float moveSpeed_ = 2.5f;

    // Projection
    float fovYRadians_ = DirectX::XMConvertToRadians(50.0f);
    float aspect_ = 16.0f / 9.0f;
    float nearZ_ = 0.05f;
    float farZ_ = 100.0f;
};

} // namespace gfxbox
