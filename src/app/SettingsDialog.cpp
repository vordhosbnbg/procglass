#include "app/SettingsDialog.hpp"
#include "app/Typography.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <imgui_internal.h>

namespace procglass {
namespace {
void drawGear(ImVec2 center, float size, ImU32 color) {
    auto* draw = ImGui::GetWindowDrawList();
    const float r = size * .26f;
    constexpr float diagonal = .707107f;
    constexpr std::array<ImVec2, 8> teeth{{{1, 0},
                                           {diagonal, diagonal},
                                           {0, 1},
                                           {-diagonal, diagonal},
                                           {-1, 0},
                                           {-diagonal, -diagonal},
                                           {0, -1},
                                           {diagonal, -diagonal}}};
    for (const auto d : teeth)
        draw->AddLine({center.x + .8f * r * d.x, center.y + .8f * r * d.y},
                      {center.x + 1.35f * r * d.x, center.y + 1.35f * r * d.y}, color, .45f * r);
    draw->AddCircle(center, r * .78f, color, 24, .65f * r);
}

void drawWorkloadCapture(WorkloadCaptureStatus capture) {
    ImGui::SeparatorText("Workload capture");
    const char* source = "Off";
    switch (capture.mode) {
    case WorkloadCaptureMode::off:
        break;
    case WorkloadCaptureMode::replay:
        source = "Replay";
        break;
    case WorkloadCaptureMode::procfs:
        source = "Procfs (selected at launch)";
        break;
    case WorkloadCaptureMode::fallback:
        source = "Procfs fallback";
        break;
    case WorkloadCaptureMode::bpf:
        source = "BPF collector";
        break;
    case WorkloadCaptureMode::scheduler:
        source = "BPF scheduler events (experimental)";
        break;
    case WorkloadCaptureMode::waiting:
        source = "Waiting for the BPF collector";
        break;
    case WorkloadCaptureMode::windows:
        source = "Windows process counters";
        break;
    }
    ImGui::TextWrapped("%s", source);
    if (capture.processIntervalMs >= 1000)
        ImGui::Text("Process sampling every %g s", capture.processIntervalMs / 1000.);
    else if (capture.processIntervalMs)
        ImGui::Text("Process sampling every %u ms", unsigned(capture.processIntervalMs));

    if (capture.mode == WorkloadCaptureMode::replay || capture.mode == WorkloadCaptureMode::windows)
        return;
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    switch (capture.issue) {
    case CollectorIssue::none:
        if (capture.mode == WorkloadCaptureMode::fallback)
            ImGui::TextWrapped("Waiting for the first collector snapshot.");
        break;
    case CollectorIssue::missingSocket:
        ImGui::TextWrapped(
            "Collector socket unavailable. Check that the helper is installed and the socket unit is active.");
        break;
    case CollectorIssue::accessDenied:
        ImGui::TextWrapped("Collector access denied. Check the socket permissions or the UID authorized by a manual "
                           "helper.");
        break;
    case CollectorIssue::inactiveSocket:
        ImGui::TextWrapped(
            "The collector socket refused the connection. Check the socket unit or the manually started helper.");
        break;
    case CollectorIssue::rejectedSnapshot:
        ImGui::TextWrapped(
            "The helper could not take a snapshot. Check its log for a kernel rejection or collector error.");
        break;
    case CollectorIssue::timedOut:
        ImGui::TextWrapped("The collector did not reply in time. Check the helper log if this persists.");
        break;
    case CollectorIssue::incompatibleReply:
        ImGui::TextWrapped("The collector sent an invalid reply. Check that the app and helper versions match.");
        break;
    case CollectorIssue::disconnected:
        ImGui::TextWrapped("The collector closed the connection. Check that you have an active local login or belong "
                           "to the procglass-monitor group, and check the helper log if this persists.");
        break;
    case CollectorIssue::systemError:
        ImGui::TextWrapped("Collector reported %s (%d).", std::strerror(capture.systemError), capture.systemError);
        break;
    }
    ImGui::PopStyleColor();
    if (ImGui::CollapsingHeader("Collector setup")) {
        ImGui::TextWrapped("On Arch Linux, the procglass package includes the helper and enables its systemd socket. "
                           "Launch ProcGlass from an active local login to start fast capture automatically.");
        ImGui::TextWrapped("Check systemctl status procglass-collector.socket and "
                           "journalctl -u procglass-collector.service for diagnostics.");
        if (capture.mode == WorkloadCaptureMode::off || capture.mode == WorkloadCaptureMode::procfs)
            ImGui::TextWrapped("Launch ProcGlass without options to use automatic collector selection.");
    }
}
} // namespace
float SettingsDialog::buttonSize() {
    return std::max(ImGui::GetFrameHeight(), std::ceil(2.f * ImGui::GetFontSize()));
}
void SettingsDialog::draw(ImVec2 buttonPosition, Appearance& appearance, double now, WorkloadCaptureStatus capture) {
    const auto resume = ImGui::GetCursorScreenPos();
    ImGui::SetCursorScreenPos(buttonPosition);
    const auto size = buttonSize();
    if (returnFocus_)
        ImGui::SetKeyboardFocusHere();
    if (ImGui::InvisibleButton("Settings", {size, size}, ImGuiButtonFlags_EnableNav))
        ImGui::OpenPopup("Settings###Settings dialog");
    if (returnFocus_) {
        ImGui::SetFocusID(ImGui::GetItemID(), ImGui::GetCurrentWindow());
        returnFocus_ = false;
    }
    buttonFocused_ = ImGui::IsItemFocused();
    const auto highlight = static_cast<float>(gearHighlight_.approach(
        ImGui::IsItemActive() ? 2 : int(ImGui::IsItemHovered()), now, appearance.animateTransitions));
    if (highlight > 0) {
        const auto hover = ImGui::GetStyleColorVec4(ImGuiCol_ButtonHovered);
        const auto active = ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive);
        const auto mix = std::max(0.f, highlight - 1.f);
        const ImVec4 fill{std::lerp(hover.x, active.x, mix), std::lerp(hover.y, active.y, mix),
                          std::lerp(hover.z, active.z, mix),
                          std::lerp(hover.w, active.w, mix) * std::min(1.f, highlight)};
        ImGui::GetWindowDrawList()->AddRectFilled(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(),
                                                  ImGui::GetColorU32(fill), ImGui::GetStyle().FrameRounding);
    }
    ImGui::GetWindowDrawList()->AddRect(
        ImGui::GetItemRectMin(), ImGui::GetItemRectMax(),
        ImGui::GetColorU32(buttonFocused_ && ImGui::GetIO().NavVisible ? ImGuiCol_NavCursor : ImGuiCol_Border),
        ImGui::GetStyle().FrameRounding);
    drawGear({buttonPosition.x + size / 2, buttonPosition.y + size / 2}, size, ImGui::GetColorU32(ImGuiCol_Text));
    ImGui::SetItemTooltip("Settings");
    ImGui::SetCursorScreenPos({resume.x, std::max(resume.y, ImGui::GetCursorScreenPos().y)});

    const auto* screen = ImGui::GetMainViewport();
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
        scaleDrag_.reset();
    const auto& style = ImGui::GetStyle();
    const auto outer = style.WindowPadding;
    if (scaleDrag_) {
        ImGui::SetNextWindowPos(scaleDrag_->windowPos);
        ImGui::SetNextWindowSize(scaleDrag_->windowSize);
    } else {
        ImGui::SetNextWindowPos(screen->GetCenter(), ImGuiCond_Always, {.5f, .5f});
        ImGui::SetNextWindowSize({std::min(std::max(1.f, screen->WorkSize.x - 2 * outer.x),
                                           460.f * appearance.scale() * appearance.uiPercent() / 100.f),
                                  0},
                                 ImGuiCond_Always);
    }
    ImGui::SetNextWindowSizeConstraints({0, 0}, {screen->WorkSize.x, std::max(1.f, screen->WorkSize.y - 2 * outer.y)});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, style.PopupRounding);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, style.PopupBorderSize);
    open_ = ImGui::BeginPopupModal("Settings###Settings dialog", nullptr,
                                   ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove |
                                       ImGuiWindowFlags_NoTitleBar);
    ImGui::PopStyleVar(2);
    if (!open_) {
        scaleDrag_.reset();
        closing_ = false;
        opacity_.snap(0);
        return;
    }
    auto* vertices = &ImGui::GetWindowDrawList()->VtxBuffer;
    const auto closeSize = std::max(ImGui::GetFrameHeight(), ImGui::GetFontSize() * 1.65f);
    const auto closeX = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - closeSize;
    ImGui::PushFont(nullptr, style.FontSizeBase * 1.25f);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Settings");
    ImGui::PopFont();
    ImGui::SameLine(closeX);
    ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32(0, 0, 0, 0));
    if (ImGui::Button("×###Close settings", {closeSize, closeSize}))
        closing_ = true;
    ImGui::PopStyleColor();
    ImGui::SetItemTooltip("Close settings");
    ImGui::Separator();
    const float left = ImGui::GetCursorPosX(), width = ImGui::GetContentRegionAvail().x, em = ImGui::GetFontSize();
    const float control = std::min(width * .46f, em * 12.f);
    const bool sideBySide =
        width >= ImGui::CalcTextSize("Hardware sampling interval").x + 2 * style.ItemSpacing.x + control &&
        control >= em * 8.f;
    auto row = [&](const char* label, bool check = false) {
        ImGui::AlignTextToFramePadding();
        ImGui::TextWrapped("%s", label);
        const bool clicked = ImGui::IsItemClicked();
        if (sideBySide || (check && width > ImGui::CalcTextSize(label).x + em * 3))
            ImGui::SameLine(left + width - (check ? ImGui::GetFrameHeight() : control));
        return clicked;
    };
    constexpr const char* themes[]{"System", "Light", "Dark"};
    auto choice = static_cast<int>(appearance.choice());
    row("Theme");
    ImGui::SetNextItemWidth(-1);
    if (ImGui::Combo("##Theme", &choice, themes, 3))
        appearance.choose(static_cast<ThemeChoice>(choice));
    ImGui::Separator();
    auto slider = [&](const char* label, int& value) {
        row(label);
        ImGui::PushID(label);
        const auto id = ImGui::GetID("##Percent");
        const bool dragging = scaleDrag_ && scaleDrag_->id == id;
        // Changing the UI or font scale can move the track under a held pointer.
        // Keep its hit geometry until release while the rest of the app previews the setting.
        if (dragging)
            ImGui::SetCursorScreenPos(scaleDrag_->trackPos);
        ImGui::SetNextItemWidth(dragging ? scaleDrag_->trackWidth : -1.f);
        ImGui::PushStyleVar(ImGuiStyleVar_GrabMinSize, dragging ? scaleDrag_->grabSize : style.GrabMinSize);
        ValueFont values;
        ImGui::SliderInt("##Percent", &value, Appearance::minimumPercent, Appearance::maximumPercent, "%d%%",
                         ImGuiSliderFlags_AlwaysClamp);
        if (ImGui::IsItemActivated() && ImGui::IsMouseDown(ImGuiMouseButton_Left))
            scaleDrag_ = ScaleDrag{id,
                                   ImGui::GetWindowPos(),
                                   ImGui::GetWindowSize(),
                                   ImGui::GetItemRectMin(),
                                   ImGui::GetItemRectSize().x,
                                   style.GrabMinSize};
        ImGui::PopStyleVar();
        ImGui::PopID();
    };
    int ui = appearance.uiPercent(), font = appearance.fontPercent();
    slider("UI scale", ui);
    slider("Font scale", font);
    appearance.setScales(ui, font);
    ImGui::Separator();
    auto checkbox = [&](const char* label, bool& value) {
        const auto clicked = row(label, true);
        if (clicked)
            value = !value;
        ImGui::PushID(label);
        const auto toggled = ImGui::Checkbox("##Enabled", &value);
        ImGui::PopID();
        return clicked || toggled;
    };
    checkbox("Animate transitions", appearance.animateTransitions);
    checkbox("Stack CPU by core", stackCpuByCore_);
    ImGui::Separator();
    row("Hardware sampling interval");
    {
        ValueFont values;
        int step = samplingInterval_.step();
        const auto valueWidth = ImGui::CalcTextSize("10.0 s").x;
        ImGui::SetNextItemWidth(
            std::max(ImGui::GetFrameHeight(), ImGui::GetContentRegionAvail().x - style.ItemSpacing.x - valueWidth));
        if (ImGui::SliderInt("##Hardware sampling interval", &step, SamplingInterval::firstStep,
                             SamplingInterval::lastStep, "", ImGuiSliderFlags_NoInput))
            samplingInterval_ = SamplingInterval{step};
        ImGui::SetItemTooltip("Applies to hardware charts and the tray. Workload capture has its own interval.");
        ImGui::SameLine();
        ImGui::Text("%.1f s", samplingInterval_.duration().count() / 1000.);
    }
    ImGui::Separator();
    auto countSlider = [&](const char* label, int& count, const char* hint) {
        row(label);
        ImGui::PushID(label);
        ImGui::SetNextItemWidth(-1);
        if (ImGui::SliderInt("##Count", &count, 0, 3, "%d", ImGuiSliderFlags_NoInput))
            preferencesChanged_ = true;
        ImGui::SetItemTooltip("%s", hint);
        ImGui::PopID();
    };
    countSlider("Peak labels", preferences.peakLabels, "Maximum number of activity peaks to label on each chart.");
    countSlider("Temperature peak labels", preferences.temperaturePeakLabels,
                "Maximum number of temperature peaks to label on each chart.");
    countSlider("Hover contributors", preferences.hoverContributors,
                "Show ranked contributors from the workload scan under the pointer.");
    ImGui::Separator();
    if (checkbox("Minimize to tray on close", preferences.minimizeToTrayOnClose))
        preferencesChanged_ = true;
    if (checkbox("Start minimized in tray", preferences.startMinimizedInTray))
        preferencesChanged_ = true;
    drawWorkloadCapture(capture);
    capture_ = capture;
    if (ImGui::IsWindowFocused() && ImGui::Shortcut(ImGuiKey_Escape)) {
        closing_ = true;
    }
    const float alpha = opacity_.approach(closing_ ? 0. : 1., now, appearance.animateTransitions);
    // Include the modal frame and background generated by BeginPopupModal.
    if (alpha < 1.f)
        for (auto& vertex : *vertices) {
            const auto opacity = static_cast<unsigned>((vertex.col >> IM_COL32_A_SHIFT) * alpha);
            vertex.col = (vertex.col & ~IM_COL32_A_MASK) | (opacity << IM_COL32_A_SHIFT);
        }
    ImGui::GetCurrentContext()->DimBgRatio = alpha;
    if (closing_ && alpha == 0.f) {
        ImGui::CloseCurrentPopup();
        open_ = false;
        returnFocus_ = true;
    }
    ImGui::EndPopup();
}
} // namespace procglass
