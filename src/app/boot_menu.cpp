#include "app/boot_menu.h"

#include <imgui.h>

#include <algorithm>
#include <cctype>
#include <cfloat>
#include <cstdio>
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

    const float em = ImGui::GetFontSize();
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport->WorkPos, ImGuiCond_Always);
    ImGui::SetNextWindowSize(viewport->WorkSize, ImGuiCond_Always);

    constexpr ImGuiWindowFlags kFlags =
        ImGuiWindowFlags_NoTitleBar |
        ImGuiWindowFlags_NoResize |
        ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoCollapse |
        ImGuiWindowFlags_NoBringToFrontOnFocus |
        ImGuiWindowFlags_NoSavedSettings;

    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(em * 1.8f, em * 1.4f));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.08f, 0.09f, 0.12f, 1.0f));

    const bool open = ImGui::Begin("##BootMenuViewport", nullptr, kFlags);
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);

    if (!open) {
        ImGui::End();
        return launchedId;
    }

    // Header bar: Title on the left, adapter/runtime stats on the right
    ImGui::Text("Gfxbox - Graphics Research Sandbox");
    char statsBuf[256];
    std::snprintf(
        statsBuf,
        sizeof(statsBuf),
        "Adapter: %s%s  |  %ux%u  |  DebugLayer: %s  |  %.1f FPS (%.2f ms)",
        gfx.AdapterName().empty() ? "Unknown" : gfx.AdapterName().c_str(),
        gfx.IsWarp() ? " [WARP]" : "",
        gfx.Width(),
        gfx.Height(),
        gfx.IsDebugLayerEnabled() ? "ON" : "OFF",
        timer.SmoothedFps(),
        timer.SmoothedFrameMs()
    );
    const float statsWidth = ImGui::CalcTextSize(statsBuf).x;
    if (ImGui::GetContentRegionAvail().x > statsWidth + em * 22.0f) {
        ImGui::SameLine(ImGui::GetWindowContentRegionMax().x - statsWidth);
    }
    ImGui::TextDisabled("%s", statsBuf);
    ImGui::Separator();
    ImGui::Spacing();

    if (!errorMessage_.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.45f, 0.45f, 1.0f));
        ImGui::TextWrapped("Error: %s", errorMessage_.c_str());
        ImGui::PopStyleColor();
        ImGui::SameLine();
        if (ImGui::SmallButton("Dismiss")) {
            errorMessage_.clear();
        }
        ImGui::Separator();
        ImGui::Spacing();
    }

    // Collect unique tags across registered samples
    std::vector<std::string> allTags = { "All" };
    for (const auto& entry : registry.Entries()) {
        for (const auto& tag : entry.info.tags) {
            if (std::find(allTags.begin(), allTags.end(), tag) == allTags.end()) {
                allTags.push_back(tag);
            }
        }
    }

    std::vector<const SampleEntry*> filtered;
    const std::string_view searchView(searchBuffer_);
    for (const auto& entry : registry.Entries()) {
        if (MatchesEntry(entry.info, searchView, selectedTag_)) {
            filtered.push_back(&entry);
        }
    }

    // Search + tag filter bar + match counter
    ImGui::SetNextItemWidth(em * 22.0f);
    ImGui::InputTextWithHint("##search", "Filter samples by ID, name, tag...", searchBuffer_, sizeof(searchBuffer_));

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

    char countBuf[64];
    std::snprintf(countBuf, sizeof(countBuf), "%zu / %zu samples",
        filtered.size(), registry.Entries().size());
    const float countWidth = ImGui::CalcTextSize(countBuf).x;
    if (ImGui::GetContentRegionAvail().x > countWidth + em * 2.0f) {
        ImGui::SameLine(ImGui::GetWindowContentRegionMax().x - countWidth);
        ImGui::TextDisabled("%s", countBuf);
    }

    ImGui::Spacing();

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

    const float footerHeight = ImGui::GetFrameHeightWithSpacing() + em * 0.5f;
    ImGui::BeginChild("SampleList", ImVec2(0.0f, -footerHeight), ImGuiChildFlags_Borders);
    if (filtered.empty()) {
        ImGui::TextDisabled("No samples match the current filter.");
    } else {
        constexpr ImGuiTableFlags kTableFlags =
            ImGuiTableFlags_SizingStretchProp |
            ImGuiTableFlags_RowBg |
            ImGuiTableFlags_BordersInnerH |
            ImGuiTableFlags_PadOuterX;

        if (ImGui::BeginTable("SamplesTable", 2, kTableFlags)) {
            ImGui::TableSetupColumn("Sample", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("Action", ImGuiTableColumnFlags_WidthFixed, em * 7.5f);

            for (size_t i = 0; i < filtered.size(); ++i) {
                const SampleInfo& info = filtered[i]->info;
                const bool selected = (static_cast<int>(i) == selectedIndex_);

                ImGui::PushID(info.id.c_str());
                ImGui::TableNextRow(ImGuiTableRowFlags_None, em * 4.4f);

                if (selected) {
                    ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0,
                        ImGui::GetColorU32(ImVec4(0.16f, 0.23f, 0.34f, 0.65f)));
                }

                ImGui::TableSetColumnIndex(0);
                ImGui::Dummy(ImVec2(0.0f, em * 0.25f));
                ImGui::Text("%s", info.name.c_str());
                ImGui::SameLine();
                ImGui::TextDisabled("(%s)", info.id.c_str());
                for (const auto& tag : info.tags) {
                    ImGui::SameLine();
                    ImGui::TextColored(ImVec4(0.55f, 0.80f, 1.0f, 1.0f), "[%s]", tag.c_str());
                }
                ImGui::TextWrapped("%s", info.description.c_str());
                ImGui::Dummy(ImVec2(0.0f, em * 0.25f));

                if (ImGui::IsItemHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                    selectedIndex_ = static_cast<int>(i);
                }

                ImGui::TableSetColumnIndex(1);
                ImGui::Dummy(ImVec2(0.0f, em * 0.55f));
                if (ImGui::Button("Launch", ImVec2(-FLT_MIN, ImGui::GetFrameHeight() * 1.35f))) {
                    selectedIndex_ = static_cast<int>(i);
                    launchedId = info.id;
                }

                // Allow clicking/double-clicking anywhere across the row cells
                const ImVec2 rowMin = ImVec2(ImGui::GetWindowPos().x, ImGui::GetItemRectMin().y - em * 0.6f);
                const ImVec2 rowMax = ImVec2(ImGui::GetWindowPos().x + ImGui::GetWindowSize().x,
                    ImGui::GetItemRectMax().y + em * 1.2f);
                if (ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) &&
                    ImGui::IsMouseHoveringRect(rowMin, rowMax, false)) {
                    if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                        selectedIndex_ = static_cast<int>(i);
                        launchedId = info.id;
                    } else if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                        selectedIndex_ = static_cast<int>(i);
                    }
                }

                ImGui::PopID();
            }
            ImGui::EndTable();
        }
    }
    ImGui::EndChild();

    ImGui::TextDisabled("Tip: Use Up/Down + Enter or double-click a row to launch. Press Esc inside a sample to return here.");
    ImGui::End();
    return launchedId;
}

} // namespace gfxbox
