#pragma once

#include "app/sample_registry.h"
#include "core/frame_timer.h"
#include "core/gfx_context.h"

#include <optional>
#include <string>

namespace gfxbox {

class BootMenu {
public:
    void SetErrorMessage(std::string error);
    void ClearErrorMessage();

    void RenderBackground(const FrameContext& frame) const;
    std::optional<std::string> DrawGui(
        const SampleRegistry& registry,
        const GfxContext& gfx,
        const FrameTimer& timer
    );

private:
    char searchBuffer_[128]{};
    std::string selectedTag_ = "All";
    int selectedIndex_ = 0;
    std::string errorMessage_;
};

} // namespace gfxbox
