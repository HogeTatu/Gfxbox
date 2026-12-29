#pragma once

#include "app/boot_menu.h"
#include "app/cli_options.h"
#include "app/sample_registry.h"
#include "core/frame_timer.h"
#include "core/gfx_context.h"
#include "core/imgui_layer.h"
#include "core/sample.h"
#include "core/window.h"

#include <memory>
#include <optional>
#include <string>
#include <variant>

namespace gfxbox {

class App {
public:
    int Run(const CliOptions& options, const SampleRegistry& registry);

private:
    struct TransitionNone {};
    struct TransitionToBootMenu {};
    struct TransitionToSample {
        std::string id;
    };
    using PendingTransition = std::variant<TransitionNone, TransitionToBootMenu, TransitionToSample>;

    bool ApplyPendingTransition(const SampleRegistry& registry, bool launchedFromCli);
    void DrawActiveSampleOverlay(const SampleRegistry& registry);

    Window window_;
    GfxContext gfx_;
    ImGuiLayer imgui_;
    FrameTimer timer_;
    BootMenu bootMenu_;

    std::unique_ptr<ISample> currentSample_;
    std::string currentSampleId_;
    PendingTransition pendingTransition_{ TransitionNone{} };
    std::optional<std::filesystem::path> manualScreenshotPath_;
    bool vsyncEnabled_ = true;
};

} // namespace gfxbox
