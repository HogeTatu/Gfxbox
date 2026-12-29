#include "utils/grid_instances.h"

#include <algorithm>
#include <cmath>

namespace gfxbox {

GridLayoutResult BuildGridInstances(
    uint32_t gridSize,
    float spacingMultiplier,
    DirectX::XMFLOAT3 modelBoundsCenter,
    float modelBoundsRadius) {
    GridLayoutResult result{};
    result.gridSize = std::clamp(gridSize, kMinGridSize, kMaxGridSize);
    result.spacingMultiplier = std::clamp(spacingMultiplier, kMinGridSpacing, kMaxGridSpacing);

    const float safeRadius = std::max(modelBoundsRadius, 0.05f);
    const float step = safeRadius * 2.0f * result.spacingMultiplier;
    const float halfSpan = 0.5f * static_cast<float>(result.gridSize - 1u) * step;

    result.instances.reserve(static_cast<size_t>(result.gridSize) * result.gridSize);

    for (uint32_t iz = 0; iz < result.gridSize; ++iz) {
        const float oz = static_cast<float>(iz) * step - halfSpan;
        for (uint32_t ix = 0; ix < result.gridSize; ++ix) {
            const float ox = static_cast<float>(ix) * step - halfSpan;

            GpuInstanceData inst{};
            DirectX::XMStoreFloat4x4(&inst.world, DirectX::XMMatrixTranslation(ox, 0.0f, oz));
            inst.worldBoundsSphere = {
                modelBoundsCenter.x + ox,
                modelBoundsCenter.y,
                modelBoundsCenter.z + oz,
                safeRadius
            };
            result.instances.push_back(inst);
        }
    }

    result.boundsCenter = modelBoundsCenter;
    result.boundsRadius = (result.gridSize == 1u)
        ? safeRadius
        : (std::sqrt(2.0f) * halfSpan + safeRadius);

    return result;
}

} // namespace gfxbox
