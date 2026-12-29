#include "app/app.h"

#include <imgui.h>

#include <chrono>
#include <cstdio>
#include <ctime>

namespace gfxbox {

namespace {

std::filesystem::path MakeManualScreenshotPath(const std::string& sampleId) {
    const auto now = std::chrono::system_clock::now();
    const std::time_t t = std::chrono::system_clock::to_time_t(now);
    std::tm tmLocal{};
    localtime_s(&tmLocal, &t);

    char timestamp[64];
    std::snprintf(
        timestamp,
        sizeof(timestamp),
        "%04d%02d%02d_%02d%02d%02d",
        tmLocal.tm_year + 1900,
        tmLocal.tm_mon + 1,
        tmLocal.tm_mday,
        tmLocal.tm_hour,
        tmLocal.tm_min,
        tmLocal.tm_sec
    );

    const std::string prefix = sampleId.empty() ? "boot_menu" : sampleId;
    return std::filesystem::path("artifacts") / (prefix + "_" + timestamp + ".png");
}

} // namespace

int App::Run(const CliOptions& options, const SampleRegistry& registry) {
    if (options.sampleId.has_value() && !registry.Find(*options.sampleId)) {
        std::fprintf(stderr, "Unknown sample ID '%s'. Run with --list to see available samples.\n",
            options.sampleId->c_str());
        return kExitCliError;
    }

    const bool activateWindow = !options.maxFrames.has_value();
    if (!window_.Create(L"Gfxbox", Window::kDefaultWidth, Window::kDefaultHeight, activateWindow)) {
        return kExitRuntimeError;
    }

    GfxContextOptions gfxOpts{};
#if defined(_DEBUG)
    gfxOpts.enableDebugLayer = true;
#else
    gfxOpts.enableDebugLayer = false;
#endif
    gfxOpts.strictD3D12 = options.strictD3D12;
    gfxOpts.useWarp = options.useWarp;

    if (!gfx_.Initialize(window_.Handle(), window_.Width(), window_.Height(), gfxOpts)) {
        window_.Destroy();
        return options.strictD3D12 ? kExitD3D12ValidationFailed : kExitRuntimeError;
    }

    const bool disableIni = options.maxFrames.has_value() || options.noUi;
    if (!imgui_.Initialize(window_.Handle(), gfx_, disableIni)) {
        gfx_.Shutdown();
        window_.Destroy();
        return kExitRuntimeError;
    }

    if (options.sampleId.has_value()) {
        pendingTransition_ = TransitionToSample{ *options.sampleId };
        if (!ApplyPendingTransition(registry, true)) {
            gfx_.WaitForGpuIdle();
            if (currentSample_) {
                currentSample_->OnShutdown(gfx_);
                currentSample_.reset();
            }
            imgui_.Shutdown();
            gfx_.Shutdown();
            window_.Destroy();
            if (gfxOpts.enableDebugLayer || gfxOpts.strictD3D12) {
                D3D12Diagnostics::CheckLiveObjects();
            }
            return kExitRuntimeError;
        }
    }

    int exitCode = kExitOk;
    uint64_t renderedFrames = 0;

    while (window_.PollEvents()) {
        if (window_.ConsumeEscapePressed() && currentSample_ != nullptr && !options.maxFrames.has_value()) {
            pendingTransition_ = TransitionToBootMenu{};
        }

        if (!ApplyPendingTransition(registry, false)) {
            exitCode = kExitRuntimeError;
            break;
        }

        uint32_t newWidth = 0;
        uint32_t newHeight = 0;
        if (window_.ConsumeResize(newWidth, newHeight)) {
            if (!gfx_.Resize(newWidth, newHeight)) {
                exitCode = kExitRuntimeError;
                break;
            }
            if (currentSample_) {
                currentSample_->OnResize(gfx_, gfx_.Width(), gfx_.Height());
            }
        }

        if (window_.IsMinimized()) {
            Sleep(10);
            continue;
        }

        timer_.Tick();

        if (!options.noUi) {
            imgui_.BeginFrame();
            if (currentSample_) {
                DrawActiveSampleOverlay(registry);
                currentSample_->OnGui(gfx_);
            } else {
                if (const auto selected = bootMenu_.DrawGui(registry, gfx_, timer_)) {
                    pendingTransition_ = TransitionToSample{ *selected };
                }
            }
        }

        FrameContext frame{};
        if (!gfx_.BeginFrame(frame)) {
            if (!options.noUi) {
                ImGui::EndFrame();
            }
            exitCode = kExitRuntimeError;
            break;
        }
        frame.deltaSeconds = timer_.DeltaSeconds();
        frame.elapsedSeconds = timer_.ElapsedSeconds();
        frame.sampleFrameCount = timer_.SampleFrames();

        if (currentSample_) {
            currentSample_->OnUpdate(frame);
            currentSample_->OnRender(gfx_, frame);
        } else {
            bootMenu_.RenderBackground(frame);
        }

        if (!options.noUi) {
            imgui_.Render(frame.cmdList, frame.backBufferRtv);
        }

        const bool reachingFrameLimit =
            options.maxFrames.has_value() && (renderedFrames + 1 >= *options.maxFrames);
        const bool isFinalFrame = reachingFrameLimit || window_.ShouldClose();

        const std::filesystem::path* capturePathPtr = nullptr;
        if (isFinalFrame && options.screenshotPath.has_value()) {
            capturePathPtr = &(*options.screenshotPath);
        } else if (manualScreenshotPath_.has_value()) {
            capturePathPtr = &(*manualScreenshotPath_);
        }

        std::string captureError;
        const bool vsync = !options.maxFrames.has_value() && vsyncEnabled_;
        if (!gfx_.EndFrame(vsync, capturePathPtr, &captureError)) {
            if (capturePathPtr != nullptr && !captureError.empty()) {
                std::fprintf(stderr, "[ScreenCapture] %s\n", captureError.c_str());
                if (isFinalFrame && options.screenshotPath.has_value()) {
                    exitCode = kExitScreenshotFailed;
                }
            } else {
                exitCode = kExitRuntimeError;
            }
            manualScreenshotPath_.reset();
            if (exitCode != kExitOk) {
                break;
            }
        }
        manualScreenshotPath_.reset();

        ++renderedFrames;
        if (reachingFrameLimit) {
            break;
        }
    }

    // Strict, deterministic teardown before Live Object inspection.
    gfx_.WaitForGpuIdle();
    if (currentSample_) {
        currentSample_->OnShutdown(gfx_);
        currentSample_.reset();
    }
    currentSampleId_.clear();

    imgui_.Shutdown();

    const uint32_t d3d12Errors = gfx_.Diagnostics().ErrorCount();
    const bool hadDeviceRemoved = gfx_.Diagnostics().HadDeviceRemoved();
    const bool debugActive = gfx_.IsDebugLayerEnabled();

    gfx_.Shutdown();
    window_.Destroy();

    bool hasLiveObjects = false;
    if (debugActive || options.strictD3D12) {
        hasLiveObjects = D3D12Diagnostics::CheckLiveObjects();
    }

    if (options.strictD3D12 && (d3d12Errors > 0 || hadDeviceRemoved || hasLiveObjects)) {
        std::fprintf(stderr,
            "[strict-d3d12] Validation failed (errors=%u, deviceRemoved=%s, liveObjects=%s).\n",
            d3d12Errors,
            hadDeviceRemoved ? "true" : "false",
            hasLiveObjects ? "true" : "false");
        return kExitD3D12ValidationFailed;
    }

    return exitCode;
}

bool App::ApplyPendingTransition(const SampleRegistry& registry, bool launchedFromCli) {
    if (std::holds_alternative<TransitionNone>(pendingTransition_)) {
        return true;
    }

    PendingTransition transition = std::move(pendingTransition_);
    pendingTransition_ = TransitionNone{};

    gfx_.WaitForGpuIdle();

    if (currentSample_) {
        currentSample_->OnShutdown(gfx_);
        currentSample_.reset();
    }
    currentSampleId_.clear();
    timer_.ResetSampleClock();

    if (std::holds_alternative<TransitionToBootMenu>(transition)) {
        return true;
    }

    const auto& target = std::get<TransitionToSample>(transition);
    std::unique_ptr<ISample> nextSample = registry.Create(target.id);
    if (!nextSample) {
        const std::string msg = "Failed to instantiate sample '" + target.id + "'.";
        std::fprintf(stderr, "[App] %s\n", msg.c_str());
        if (launchedFromCli) {
            return false;
        }
        bootMenu_.SetErrorMessage(msg);
        return true;
    }

    if (!nextSample->OnInit(gfx_)) {
        gfx_.WaitForGpuIdle();
        nextSample->OnShutdown(gfx_);
        nextSample.reset();

        const std::string msg = "Sample '" + target.id + "' failed during OnInit.";
        std::fprintf(stderr, "[App] %s\n", msg.c_str());
        if (launchedFromCli) {
            return false;
        }
        bootMenu_.SetErrorMessage(msg);
        return true;
    }

    bootMenu_.ClearErrorMessage();
    currentSample_ = std::move(nextSample);
    currentSampleId_ = target.id;
    return true;
}

void App::DrawActiveSampleOverlay(const SampleRegistry& registry) {
    const float em = ImGui::GetFontSize();
    ImGui::SetNextWindowPos(ImVec2(em * 0.75f, em * 0.75f), ImGuiCond_Always);
    constexpr ImGuiWindowFlags kBarFlags =
        ImGuiWindowFlags_NoDecoration |
        ImGuiWindowFlags_AlwaysAutoResize |
        ImGuiWindowFlags_NoSavedSettings |
        ImGuiWindowFlags_NoFocusOnAppearing |
        ImGuiWindowFlags_NoNav;

    if (!ImGui::Begin("##GfxboxTopBar", nullptr, kBarFlags)) {
        ImGui::End();
        return;
    }

    if (ImGui::Button("< Boot Menu (Esc)")) {
        pendingTransition_ = TransitionToBootMenu{};
    }

    ImGui::SameLine();
    ImGui::SetNextItemWidth(em * 12.0f);
    const SampleEntry* currentEntry = registry.Find(currentSampleId_);
    const char* preview = currentEntry ? currentEntry->info.name.c_str() : currentSampleId_.c_str();
    if (ImGui::BeginCombo("##SampleSwitch", preview)) {
        for (const auto& entry : registry.Entries()) {
            const bool isSelected = (entry.info.id == currentSampleId_);
            if (ImGui::Selectable(entry.info.name.c_str(), isSelected)) {
                if (!isSelected) {
                    pendingTransition_ = TransitionToSample{ entry.info.id };
                }
            }
            if (isSelected) {
                ImGui::SetItemDefaultFocus();
            }
        }
        ImGui::EndCombo();
    }

    ImGui::SameLine();
    ImGui::Text("| %.1f FPS (%.2f ms) | %ux%u | %s%s",
        timer_.SmoothedFps(),
        timer_.SmoothedFrameMs(),
        gfx_.Width(),
        gfx_.Height(),
        gfx_.AdapterName().empty() ? "GPU" : gfx_.AdapterName().c_str(),
        gfx_.IsWarp() ? " [WARP]" : "");

    ImGui::SameLine();
    ImGui::Checkbox("VSync", &vsyncEnabled_);
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("Toggle VSync (uses DXGI ALLOW_TEARING when OFF%s)",
            gfx_.IsAllowTearingSupported() ? "" : " - unsupported on this adapter");
    }

    ImGui::SameLine();
    if (ImGui::Button("Save Screenshot")) {
        manualScreenshotPath_ = MakeManualScreenshotPath(currentSampleId_);
    }

    ImGui::End();
}

} // namespace gfxbox
