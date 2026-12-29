#include "samples/clear_color/clear_color_sample.h"

#include <imgui.h>

namespace gfxbox {

bool ClearColorSample::OnInit(GfxContext& /*gfx*/) {
    return true;
}

void ClearColorSample::OnRender(GfxContext& /*gfx*/, const FrameContext& frame) {
    frame.cmdList->ClearRenderTargetView(frame.backBufferRtv, clearColor_, 0, nullptr);
}

void ClearColorSample::OnGui(GfxContext& /*gfx*/) {
    const float em = ImGui::GetFontSize();
    ImGui::SetNextWindowPos(ImVec2(em * 0.75f, em * 4.6f), ImGuiCond_FirstUseEver);
    if (ImGui::Begin("Clear Color Controls", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::ColorPicker4("Clear Color", clearColor_);
        ImGui::Separator();

        if (ImGui::Button("Slate Blue")) {
            clearColor_[0] = 0.12f;
            clearColor_[1] = 0.26f;
            clearColor_[2] = 0.42f;
            clearColor_[3] = 1.0f;
        }
        ImGui::SameLine();
        if (ImGui::Button("Warm Amber")) {
            clearColor_[0] = 0.55f;
            clearColor_[1] = 0.30f;
            clearColor_[2] = 0.10f;
            clearColor_[3] = 1.0f;
        }
        ImGui::SameLine();
        if (ImGui::Button("Deep Teal")) {
            clearColor_[0] = 0.06f;
            clearColor_[1] = 0.34f;
            clearColor_[2] = 0.34f;
            clearColor_[3] = 1.0f;
        }
    }
    ImGui::End();
}

SampleEntry MakeClearColorSample() {
    SampleEntry entry{};
    entry.info.id = "clear_color";
    entry.info.name = "Clear Color";
    entry.info.description = "Minimal sample clearing the swapchain backbuffer with a dynamically adjustable color.";
    entry.info.tags = { "Phase1", "Basics" };
    entry.factory = []() { return std::make_unique<ClearColorSample>(); };
    return entry;
}

} // namespace gfxbox
