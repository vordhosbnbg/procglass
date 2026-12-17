#include "app/SettingsDialog.hpp"
#include "app/IconButton.hpp"
#ifdef PROCGLASS_WINDOWS_NVIDIA
#include "app/NvidiaStatus.hpp"
#endif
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
    const float r = size * .21f;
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

    if (capture.mode == WorkloadCaptureMode::windows) {
        ImGui::TextWrapped("Process CPU, working sets, disk, network and dedicated GPU memory use this interval "
                           "where available. GPU engine rankings use one-second windows.");
        return;
    }
    if (capture.mode == WorkloadCaptureMode::replay)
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
void SettingsDialog::draw(float size, Appearance& appearance, double now, WorkloadCaptureStatus capture) {
    if (returnFocus_)
        ImGui::SetKeyboardFocusHere();
    if (iconButton("Settings", {size, size}, false, drawGear, &gearHighlight_, now, appearance.animateTransitions))
        ImGui::OpenPopup("Settings###Settings dialog");
    if (returnFocus_) {
        ImGui::SetFocusID(ImGui::GetItemID(), ImGui::GetCurrentWindow());
        returnFocus_ = false;
    }
    buttonFocused_ = ImGui::IsItemFocused();
    ImGui::SetItemTooltip("Settings");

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
    if (capture.mode == WorkloadCaptureMode::windows) {
        if (checkbox("100 ms process sampling", preferences.fastWindowsWorkloads))
            preferencesChanged_ = true;
        ImGui::SetItemTooltip(
            "Off uses 500 ms. Faster sampling captures shorter bursts and uses more CPU and memory. "
            "History stays available when switching. Restart at 500 ms to release the extra capacity.");
    }
#if defined(__linux__) || defined(PROCGLASS_WINDOWS_NVIDIA)
#ifdef PROCGLASS_WINDOWS_PM_ADA_REPLAY
    if (adaReplay) {
        if (checkbox("Simulate Ada counters", preferences.nvidiaCounters))
            preferencesChanged_ = true;
        ImGui::SetItemTooltip("Replay execution and DRAM bandwidth on the simulated AD102. "
                              "A simulated overflow interrupts the stream every 20 seconds.");
        ImGui::TextDisabled("%s", nvidiaActive ? "Simulated · 100 ms" : "Simulated · Busy time only");
    }
#endif
    if (capture.mode != WorkloadCaptureMode::replay) {
        if (checkbox("NVIDIA performance counters", preferences.nvidiaCounters)) {
#ifdef PROCGLASS_WINDOWS_GENERATED
            preferences.nvidiaProfilePrompted = true;
#endif
#ifdef PROCGLASS_WINDOWS_SAMPLER
            if (!preferences.nvidiaCounters)
                preferences.askNvidiaElevationAtStartup = false;
#endif
            preferencesChanged_ = true;
        }
#ifdef PROCGLASS_WINDOWS_GENERATED
        ImGui::SetItemTooltip("Select one compatible NVIDIA GPU chart. Execution and DRAM bandwidth require "
                              "counter access. Profiling increases idle power. Turn off to release the profiler.");
#elif defined(PROCGLASS_WINDOWS_NVIDIA)
        ImGui::SetItemTooltip("Select one supported RTX 3080 Ti GPU chart. Device execution and DRAM bandwidth "
                              "require counter access on this build. Reserves the profiler and increases idle power. "
                              "Turn off to release it. Toggle off and on to retry.");
#else
        ImGui::SetItemTooltip("Measure execution and memory bandwidth every 100 ms on a supported GPU. "
                              "Reserves the profiler and can increase idle power. Turn off to release it.");
#endif
#ifdef PROCGLASS_WINDOWS_GENERATED
        ImGui::TextDisabled("Direct driver · Automatic profile");
        ImGui::SetItemTooltip("GA102, GA104, GA106 and GA107. Experimental outside the tested RTX 3080 Ti. ProcGlass "
                              "validates the layout before sampling. The desktop can reuse an encrypted local "
                              "profile.");
#elif defined(PROCGLASS_WINDOWS_DIRECT)
        ImGui::TextDisabled("Direct driver · RTX 3080 Ti · 616.64");
#endif
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        if (!preferences.nvidiaCounters)
            ImGui::TextWrapped("Off · Standard GPU readings");
#ifdef PROCGLASS_WINDOWS_NVIDIA
        else if (capture.nvidiaIssue != windows::NvidiaIssue::none) {
            ImGui::TextWrapped("%s · Standard GPU readings", nvidiaStatusText(capture.nvidiaIssue));
#ifdef PROCGLASS_WINDOWS_SAMPLER
            if (windows::canRequestElevation(capture.nvidiaIssue))
                ImGui::TextWrapped("Only the sampler runs as administrator. Turn counters off to end the session.");
#else
            if (capture.nvidiaIssue == windows::NvidiaIssue::accessDenied)
                ImGui::TextWrapped("%s Toggle counters off and on to retry.", nvidiaAccessHelp);
#endif
            else
                ImGui::SetItemTooltip("Toggle counters off and on to retry.");
        }
#endif
#ifdef PROCGLASS_WINDOWS_SAMPLER
        else if (capture.nvidiaScheduled)
            ImGui::TextWrapped("%s",
                               nvidiaActive ? "Active at 100 ms · Scheduled sampler" : "Starting scheduled sampler…");
        else if (capture.nvidiaHelper)
            ImGui::TextWrapped("%s",
                               nvidiaActive ? "Active at 100 ms · Elevated sampler" : "Starting elevated sampler…");
#endif
        else if (nvidiaActive)
            ImGui::TextWrapped("Active at 100 ms · Higher idle power");
        else
#ifdef PROCGLASS_WINDOWS_NVIDIA
            ImGui::TextWrapped("%s", nvidiaStatusText(capture.nvidiaIssue));
#else
            ImGui::TextWrapped("Inactive · Standard GPU readings");
#endif
        ImGui::PopStyleColor();
#ifdef PROCGLASS_WINDOWS_SAMPLER
        using windows::NvidiaTask;
        using windows::NvidiaTaskAction;
        if (preferences.nvidiaCounters && windows::canRequestElevation(capture.nvidiaIssue) &&
            capture.nvidiaTask != NvidiaTask::configuring) {
            if (ImGui::Button("Start elevated sampler"))
                elevateSampler_ = true;
            ImGui::SetItemTooltip("Windows will ask for approval. ProcGlass stays open and keeps your history. "
                                  "This leaves NVIDIA permissions unchanged.");
        }
        if (capture.nvidiaTask == NvidiaTask::ready) {
            if (ImGui::Button("Remove scheduled sampler"))
                taskAction_ = NvidiaTaskAction::remove;
            ImGui::SetItemTooltip("Remove this account's on-demand task with administrator approval.");
        } else if (capture.nvidiaTask == NvidiaTask::configuring) {
            ImGui::TextWrapped("Updating scheduled sampler…");
        } else if (preferences.nvidiaCounters && capture.nvidiaTask == NvidiaTask::invalid) {
            ImGui::TextWrapped("Scheduled sampler unavailable. Check Task Scheduler.");
        } else if (preferences.nvidiaCounters) {
            if (capture.nvidiaTask == NvidiaTask::missing) {
                ImGui::TextWrapped("Approve once to avoid prompts on future launches.");
                if (ImGui::Button("Set up scheduled sampler"))
                    taskAction_ = NvidiaTaskAction::install;
                ImGui::SetItemTooltip("Approve once to start only the installed sampler as administrator when NVIDIA "
                                      "denies access. No password is saved. Turn counters off to stop sampling.");
            } else if (windows::canRequestElevation(capture.nvidiaIssue)) {
                ImGui::TextWrapped(
                    "Scheduled sampling requires the Program Files installation and an administrator account.");
            }
            if (checkbox("Ask for elevation at startup", preferences.askNvidiaElevationAtStartup))
                preferencesChanged_ = true;
            ImGui::SetItemTooltip(
                "If NVIDIA denies counter access, ask Windows to start the elevated sampler once "
                "at launch, including when ProcGlass starts in the tray. Cancelling keeps standard readings.");
        }
        if (capture.nvidiaTaskResult == windows::NvidiaTaskResult::cancelled)
            ImGui::TextWrapped("Scheduled sampler change cancelled.");
        else if (capture.nvidiaTaskResult == windows::NvidiaTaskResult::failed)
            ImGui::TextWrapped("Could not change the scheduled sampler.");
#endif
    }
#endif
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
    countSlider("Peak labels", preferences.peakLabels,
                "Maximum activity peaks per chart. Execution and DRAM bandwidth each get this many labels.");
    countSlider("Temperature peak labels", preferences.temperaturePeakLabels,
                "Maximum number of temperature peaks to label on each chart.");
    countSlider("Hover contributors", preferences.hoverContributors,
                capture.mode == WorkloadCaptureMode::windows
                    ? "Show this many contributors per list. GPU rankings use Windows engine activity."
                    : "Show this many contributors per list. Execution and DRAM bandwidth have separate rankings.");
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
