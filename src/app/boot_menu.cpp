#include "app/boot_menu.h"

#include <imgui.h>

#include <algorithm>
#include <cctype>
#include <string_view>
#include <vector>

namespace gfxbox {

namespace {

bool ContainsCaseInsensitive(std::string_view haystack, std::string_view needle) {
    if (needle.empty()) {
        return true;
    }
    if (haystack.size() < needle.size()) {
        return false;
    }
    for (size_t i = 0; i <= haystack.size() - needle.size(); ++i) {
        bool match = true;
        for (size_t j = 0; j < needle.size(); ++j) {
            const unsigned char a = static_cast<unsigned char>(haystack[i + j]);
            const unsigned char b = static_cast<unsigned char>(needle[j]);
            if (std::tolower(a) != std::tolower(b)) {
                match = false;
                break;
            }
        }
        if (match) {
            return true;
        }
    }
    return false;
}

bool MatchesEntry(const SampleInfo& info, std::string_view search, std::string_view tagFilter) {
    if (tagFilter != "All") {
        bool hasTag = false;
        for (const auto& tag : info.tags) {
            if (tag == tagFilter) {
                hasTag = true;
                break;
            }
        }
        if (!hasTag) {
            return false;
        }
    }

    if (search.empty()) {
        return true;
    }
    if (ContainsCaseInsensitive(info.id, search) ||
        ContainsCaseInsensitive(info.name, search) ||
        ContainsCaseInsensitive(info.description, search)) {
        return true;
    }
    for (const auto& tag : info.tags) {
        if (ContainsCaseInsensitive(tag, search)) {
            return true;
        }
    }
    return false;
}

} // namespace

void BootMenu::SetErrorMessage(std::string error) {
    errorMessage_ = std::move(error);
}

void BootMenu::ClearErrorMessage() {
    errorMessage_.clear();
}

void BootMenu::RenderBackground(const FrameContext& frame) const {
    constexpr float kClearColor[4] = { 0.07f, 0.08f, 0.10f, 1.0f };
    frame.cmdList->ClearRenderTargetView(frame.backBufferRtv, kClearColor, 0, nullptr);
}

std::optional<std::string> BootMenu::DrawGui(
    const SampleRegistry& registry,
    const GfxContext& gfx,
    const FrameTimer& timer) {
    std::optional<std::string> launchedId;

    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const ImVec2 winSize(
        std::min(960.0f, viewport->WorkSize.x * 0.85f),
        std::min(680.0f, viewport->WorkSize.y * 0.85f)
    );
    ImGui::SetNextWindowPos(viewport->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(winSize, ImGuiCond_Always);

    constexpr ImGuiWindowFlags kFlags =
        ImGuiWindowFlags_NoResize |
        ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoCollapse;

    if (!ImGui::Begin("Gfxbox - Graphics Research Sandbox", nullptr, kFlags)) {
        ImGui::End();
        return launchedId;
    }

    // Environment summary bar
    ImGui::Text("Adapter: %s%s",
        gfx.AdapterName().empty() ? "Unknown" : gfx.AdapterName().c_str(),
        gfx.IsWarp() ? " [WARP]" : "");
    ImGui::SameLine();
    ImGui::TextDisabled(" | %ux%u | DebugLayer: %s | %.1f FPS (%.2f ms)",
        gfx.Width(),
        gfx.Height(),
        gfx.IsDebugLayerEnabled() ? "ON" : "OFF",
        timer.SmoothedFps(),
        timer.SmoothedFrameMs());
    ImGui::Separator();

    if (!errorMessage_.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.45f, 0.45f, 1.0f));
        ImGui::TextWrapped("Error: %s", errorMessage_.c_str());
        ImGui::PopStyleColor();
        ImGui::SameLine();
        if (ImGui::SmallButton("Dismiss")) {
            errorMessage_.clear();
        }
        ImGui::Separator();
    }

    // Search + tag filter
    ImGui::SetNextItemWidth(340.0f);
    ImGui::InputTextWithHint("##search", "Filter samples by ID, name, tag...", searchBuffer_, sizeof(searchBuffer_));

    std::vector<std::string> allTags = { "All" };
    for (const auto& entry : registry.Entries()) {
        for (const auto& tag : entry.info.tags) {
            if (std::find(allTags.begin(), allTags.end(), tag) == allTags.end()) {
                allTags.push_back(tag);
            }
        }
    }

    ImGui::SameLine();
    ImGui::TextUnformatted("Tags:");
    for (const auto& tag : allTags) {
        ImGui::SameLine();
        const bool isSelected = (tag == selectedTag_);
        if (isSelected) {
            ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
        }
        if (ImGui::SmallButton(tag.c_str())) {
            selectedTag_ = tag;
            selectedIndex_ = 0;
        }
        if (isSelected) {
            ImGui::PopStyleColor();
        }
    }

    ImGui::Spacing();

    std::vector<const SampleEntry*> filtered;
    const std::string_view searchView(searchBuffer_);
    for (const auto& entry : registry.Entries()) {
        if (MatchesEntry(entry.info, searchView, selectedTag_)) {
            filtered.push_back(&entry);
        }
    }

    if (filtered.empty()) {
        selectedIndex_ = 0;
    } else {
        selectedIndex_ = std::clamp(selectedIndex_, 0, static_cast<int>(filtered.size()) - 1);
        if (!ImGui::IsAnyItemActive()) {
            if (ImGui::IsKeyPressed(ImGuiKey_DownArrow)) {
                selectedIndex_ = std::min(selectedIndex_ + 1, static_cast<int>(filtered.size()) - 1);
            }
            if (ImGui::IsKeyPressed(ImGuiKey_UpArrow)) {
                selectedIndex_ = std::max(selectedIndex_ - 1, 0);
            }
            if (ImGui::IsKeyPressed(ImGuiKey_Enter) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter)) {
                launchedId = filtered[static_cast<size_t>(selectedIndex_)]->info.id;
            }
        }
    }

    ImGui::BeginChild("SampleList", ImVec2(0.0f, -34.0f), ImGuiChildFlags_Borders);
    if (filtered.empty()) {
        ImGui::TextDisabled("No samples match the current filter.");
    } else {
        for (size_t i = 0; i < filtered.size(); ++i) {
            const SampleInfo& info = filtered[i]->info;
            const bool selected = (static_cast<int>(i) == selectedIndex_);

            ImGui::PushID(info.id.c_str());
            if (selected) {
                ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.16f, 0.22f, 0.31f, 0.70f));
            } else {
                ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.11f, 0.13f, 0.17f, 0.70f));
            }

            ImGui::BeginChild("Card", ImVec2(0.0f, 84.0f), ImGuiChildFlags_Borders);
            const float launchBtnWidth = 110.0f;
            ImGui::BeginGroup();
            ImGui::Text("%s", info.name.c_str());
            ImGui::SameLine();
            ImGui::TextDisabled("(%s)", info.id.c_str());
            for (const auto& tag : info.tags) {
                ImGui::SameLine();
                ImGui::TextColored(ImVec4(0.55f, 0.80f, 1.0f, 1.0f), "[%s]", tag.c_str());
            }
            ImGui::TextWrapped("%s", info.description.c_str());
            ImGui::EndGroup();

            ImGui::SameLine(std::max(10.0f, ImGui::GetContentRegionAvail().x + ImGui::GetCursorPosX() - launchBtnWidth));
            if (ImGui::Button("Launch", ImVec2(launchBtnWidth, 56.0f))) {
                selectedIndex_ = static_cast<int>(i);
                launchedId = info.id;
            }

            if (ImGui::IsWindowHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                selectedIndex_ = static_cast<int>(i);
            }
            if (ImGui::IsWindowHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                selectedIndex_ = static_cast<int>(i);
                launchedId = info.id;
            }

            ImGui::EndChild();
            ImGui::PopStyleColor();
            ImGui::PopID();
        }
    }
    ImGui::EndChild();

    ImGui::TextDisabled("Tip: Use Up/Down + Enter to launch, or press Esc inside a sample to return here.");
    ImGui::End();
    return launchedId;
}

} // namespace gfxbox
