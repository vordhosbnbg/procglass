#include "AllocationCounter.hpp"
#include "WindowsViews.hpp"
#include "app/ChartReadouts.hpp"
#include "app/ContributorTooltip.hpp"
#include "app/FrameWork.hpp"
#include "app/HardwareTimeline.hpp"
#include "app/PeakLabels.hpp"
#include "app/TrayReadings.hpp"

#include <imgui.h>
#include <imgui_internal.h>

#include <chrono>
#include <cstdio>
#include <memory>

bool cachedChartGlyphs() {
    using namespace procglass;
    ImGui::NewFrame();
    ImGui::SetNextWindowPos({0, 0});
    ImGui::SetNextWindowSize({580, 280});
    ImGui::Begin("Chart glyph fixture");
    auto& draw = *ImGui::GetWindowDrawList();
    auto& font = *ImGui::GetFont();
    constexpr char text[] = "Disk read 21.3 MiB/s";
    const auto color = IM_COL32(112, 145, 161, 206);
    ChartGlyphs glyphs;
    bool ok = true;
    for (float em : {13.f, 18.75f}) {
        glyphs.invalidate();
        for (ImVec2 pos : {ImVec2{18.25f, 60.f}, ImVec2{25.9f, 60.f}, ImVec2{-12.f, 51.f}, ImVec2{35.f, 140.f}}) {
            draw.PushClipRect({22.f, 50.f}, {135.f, 125.f});
            const int start = draw.VtxBuffer.Size;
            draw.AddText(&font, em, pos, color, text);
            const int middle = draw.VtxBuffer.Size;
            FrameWork work{};
            FrameWork::current = &work;
            glyphs.draw(draw, font, em, pos, color, text);
            FrameWork::current = nullptr;
            ok &= draw.VtxBuffer.Size - middle == middle - start && work.glyphRuns == (pos.x == 18.25f);
            for (int i = 0; ok && i < middle - start; ++i) {
                const auto& a = draw.VtxBuffer[start + i];
                const auto& b = draw.VtxBuffer[middle + i];
                ok &= a.uv.x == b.uv.x && a.uv.y == b.uv.y && a.col == b.col && std::abs(a.pos.x - b.pos.x) < .001f &&
                      std::abs(a.pos.y - b.pos.y) < .001f;
            }
            draw.PopClipRect();
        }
    }
    ImGui::End();
    ImGui::Render();
    return ok;
}

bool cachedPeakLabels() {
    using namespace procglass;
    using namespace std::chrono_literals;
    ImGui::NewFrame();
    ImGui::SetNextWindowSize({640, 220});
    ImGui::SetNextWindowPos({0, 0});
    ImGui::Begin("Peak annotation fixture");
    ChartPeaks busy, stall;
    busy.add({12s, .75, .75});
    stall.add({17s, .75, .75});
    PeakLabelCache cache;
    std::array series{PeakSeries{busy, "Busy", Unit::percent, 1, IM_COL32_WHITE, 20, 140},
                      PeakSeries{stall, "Pressure", Unit::percent, 1, IM_COL32_WHITE, 140, 180}};
    float em = ImGui::GetFontSize();
    ImDrawList draw(ImGui::GetDrawListSharedData());
    auto paint = [&](PeakLabelCache& labels, Milliseconds begin, unsigned count, std::optional<float> cursor,
                     TextMotion motion = TextMotion::scrolling) {
        draw._ResetForNewFrame();
        draw.PushTexture(ImGui::GetIO().Fonts->TexRef);
        draw.PushClipRect({0, 0}, {640, 220});
        const int first = draw.VtxBuffer.Size;
        labels.draw(draw, *ImGui::GetFont(), em, {begin, begin + 30s}, {20, 20}, {600, 180}, series, {count, 0}, cursor,
                    nullptr, motion);
        if (draw.VtxBuffer.Size == first)
            return std::vector<ImDrawVert>{};
        return std::vector<ImDrawVert>(draw.VtxBuffer.Data + first, draw.VtxBuffer.end());
    };
    auto check = [&](Milliseconds begin, unsigned count, std::optional<float> cursor, unsigned ranks, unsigned formats,
                     unsigned measures) {
        FrameWork work{};
        FrameWork::current = &work;
        const auto actual = paint(cache, begin, count, cursor);
        FrameWork::current = nullptr;
        PeakLabelCache fresh;
        const auto expected = paint(fresh, begin, count, cursor);
        return (count == 0 ? actual.empty() : !actual.empty()) && actual.size() == expected.size() &&
               (actual.empty() || !std::memcmp(actual.data(), expected.data(), actual.size() * sizeof(ImDrawVert))) &&
               work.peakRankings == ranks && work.peakFormats == formats && work.peakMeasures == measures;
    };
    bool ok = check(0ms, 0, {}, 0, 0, 0) && check(0ms, 2, {}, 1, 2, 2) && check(17ms, 2, 270.f, 0, 0, 0);
    em *= 1.25f;
    ok &= check(42ms, 2, {}, 0, 0, 2);
    // Follow the last glyph of one annotation over a subpixel step. A paused
    // label and a label held against the right edge both use ImGui's snapped origin.
    const auto moving = paint(cache, 0ms, 1, {});
    const auto stepped = paint(cache, 15ms, 1, {});
    const auto paused = paint(cache, 15ms, 1, {}, TextMotion::fixed);
    const auto clamped = paint(cache, -17999ms, 1, {});
    const auto fixed = paint(cache, -17999ms, 1, {}, TextMotion::fixed);
    if (moving.empty() || stepped.empty() || paused.empty() || clamped.empty() || fixed.empty() ||
        std::abs(moving.back().pos.x - stepped.back().pos.x - 580.f * 15 / 30000) > .001f ||
        stepped.back().pos.x <= paused.back().pos.x || stepped.back().pos.y != paused.back().pos.y ||
        clamped.back().pos.x != fixed.back().pos.x)
        ok = false;
    series[0].limit = .5;
    ok &= check(83ms, 1, {}, 1, 0, 0);
    series[0].label = "Engine";
    ok &= check(100ms, 1, {}, 0, 1, 1);
    series[1].separateActivity = true;
    ok &= check(100ms, 1, {}, 1, 0, 0) && check(101ms, 1, {}, 0, 0, 0);
    series[1].separateActivity = false;
    ok &= check(102ms, 1, {}, 1, 0, 0);
    busy = {};
    series[0].limit = noReading;
    ok &= check(13s, 3, 92.f, 1, 1, 1) && check(13117ms, 3, {}, 0, 0, 0);
    // One ranked set traverses both edges, the cursor and overlapping equal-height labels in both directions.
    busy.add({12s, .75, .75});
    busy.add({12005ms, .75, .75});
    busy.add({12400ms, .75, .75});
    series[0].limit = 1;
    unsigned hits = 0, misses = 0;
    for (int step = 0; step < 500 && ok; ++step) {
        const auto begin = Milliseconds{-17500 + 125 * std::min(step, 499 - step)};
        const auto cursor = (step / 45) % 2 ? std::optional<float>(310.f) : std::nullopt;
        FrameWork work{};
        FrameWork::current = &work;
        const auto actual = paint(cache, begin, 3, cursor);
        FrameWork::current = nullptr;
        PeakLabelCache fresh;
        const auto expected = paint(fresh, begin, 3, cursor);
        ok &= actual.size() == expected.size() &&
              (actual.empty() || !std::memcmp(actual.data(), expected.data(), actual.size() * sizeof(ImDrawVert)));
        if (work.peakPlacements)
            ++misses;
        else
            ++hits;
    }
    ok &= hits > 100 && misses > 5;
    ImGui::End();
    ImGui::Render();
    return ok;
}

bool stableChartReadouts(float width, int uiScale, int fontScale) {
    using namespace procglass;
    Appearance appearance;
    appearance.animateTransitions = false;
    appearance.setScales(uiScale, fontScale);
    appearance.apply(true);
    ImGui::NewFrame();
    ImGui::SetNextWindowPos({0, 0});
    ImGui::SetNextWindowSize(ImGui::GetIO().DisplaySize);
    ImGui::Begin("Chart layout fixture");
    const ChartReadouts layout(width, 3);
    const auto origin = ImGui::GetCursorScreenPos();
    auto* draw = ImGui::GetWindowDrawList();
    // Read the actual text vertices. Track the first glyph of each label and of the
    // throughput unit (the last five glyphs for both KiB/s and MiB/s).
    ImVec2 read{}, write{}, unit{};
    bool stable = true;
    for (double rate : {noReading, 0., 4096., 78.25 * 1024 * 1024}) {
        const auto start = draw->VtxBuffer.Size;
        layout.entry(origin, 0, "Read", formatValue(rate, Unit::bytesPerSecond), IM_COL32_WHITE);
        const auto next = draw->VtxBuffer.Size;
        layout.entry(origin, 1, "Write", formatValue(rate, Unit::bytesPerSecond), IM_COL32_WHITE);
        if (next <= start || draw->VtxBuffer.Size <= next) {
            stable = false;
            break;
        }
        // Wide legends draw a four-vertex rectangular swatch before each label.
        const int swatch = layout.wide() ? 4 : 0;
        const auto r = draw->VtxBuffer[start + swatch].pos, w = draw->VtxBuffer[next + swatch].pos;
        if (std::isnan(rate)) {
            read = r;
            write = w;
        } else if (r.x != read.x || r.y != read.y || w.x != write.x || w.y != write.y)
            stable = false;
        // The last four glyphs are the identical suffix "iB/s".
        if (rate >= 4096.) {
            const auto u = draw->VtxBuffer[next - 16].pos;
            if (rate == 4096.)
                unit = u;
            else if (u.x != unit.x || u.y != unit.y)
                stable = false;
        }
    }
    ImGui::End();
    ImGui::Render();
    return stable;
}

bool toggleTrayGraph(const procglass::HardwareHistory& history, ImVec2 size) {
    using namespace procglass;
    using namespace std::chrono_literals;
    HardwareTimeline timeline;
    timeline.appearance().animateTransitions = false;
    timeline.appearance().apply(true);
    auto& io = ImGui::GetIO();
    const auto previousSize = std::exchange(io.DisplaySize, size);
    auto frame = [&] {
        timeline.appearance().apply();
        ImGui::NewFrame();
        timeline.draw(history, 50s, {});
        ImGui::Render();
    };
    io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
    frame();
    frame();
    const auto* window = ImGui::FindWindowByName("Hardware history");
    // The first selected icon in the hardware window belongs to CPU.
    const auto& vertices = window->DrawList->VtxBuffer;
    const auto button = ImGui::GetColorU32(ImGuiCol_Header);
    const auto first =
        std::find_if(vertices.begin(), vertices.end(), [&](const ImDrawVert& vertex) { return vertex.col == button; });
    if (first == vertices.end())
        return false;
    const auto pos = first->pos;
    io.AddMousePosEvent(pos.x + 8, pos.y + 3);
    frame();
    io.AddMouseButtonEvent(0, true);
    frame();
    io.AddMouseButtonEvent(0, false);
    frame();
    const auto& preferences = timeline.settings().preferences;
    const bool disabled = timeline.takePreferencesChanged() && !preferences.trayEnabled(Resource::cpu, {}) &&
                          preferences.trayEnabled(Resource::memory, {}) && !timeline.view().selection();
    io.AddMouseButtonEvent(0, true);
    frame();
    io.AddMouseButtonEvent(0, false);
    frame();
    io.DisplaySize = previousSize;
    return disabled && timeline.takePreferencesChanged() && preferences.trayEnabled(Resource::cpu, {});
}

bool closeSettingsAtScale(int uiScale, int fontScale) {
    procglass::SettingsDialog dialog;
    procglass::WorkloadCaptureStatus capture{procglass::WorkloadCaptureMode::fallback,
                                             procglass::CollectorIssue::missingSocket, 4000};
    procglass::Appearance appearance;
    appearance.animateTransitions = false;
    appearance.setScales(uiScale, fontScale);
    appearance.apply(true);
    auto& io = ImGui::GetIO();
    auto frame = [&](bool open = false, std::string* text = nullptr) {
        appearance.apply();
        ImGui::NewFrame();
        ImGui::Begin("Settings test host");
        if (open)
            ImGui::OpenPopup("Settings###Settings dialog");
        if (text)
            ImGui::LogToBuffer();
        dialog.draw(ImGui::GetFrameHeight(), appearance, ImGui::GetTime(), capture);
        if (text) {
            *text = ImGui::GetCurrentContext()->LogBuffer.c_str();
            ImGui::LogFinish();
        }
        ImGui::Dummy({0, 0});
        ImGui::End();
        ImGui::Render();
    };
    frame(true);
    frame();
#ifdef PROCGLASS_WINDOWS_NVIDIA
    dialog.preferences.nvidiaCounters = true;
    capture.nvidiaIssue = procglass::windows::NvidiaIssue::accessDenied;
    if (!dialog.captureChanged(capture))
        return false;
    std::string message;
    frame(false, &message);
    if (!message.contains("NVIDIA denied counter access") || !message.contains("Standard GPU readings") ||
        message.contains("Active at 100 ms"))
        return false;
#ifdef PROCGLASS_WINDOWS_SAMPLER
    constexpr auto launch = "Start elevated sampler";
    if (!message.contains(launch) || dialog.takeNvidiaElevationRequest())
        return false;
    auto* settings = ImGui::FindWindowByName("Settings###Settings dialog");
    if (!settings)
        return false;
    constexpr auto ask = "Ask for elevation at startup";
    if (!message.contains(ask) || dialog.preferences.askNvidiaElevationAtStartup)
        return false;
    ImGui::ActivateItemByID(ImHashStr("##Enabled", 0, settings->GetID(ask)));
    frame(false, &message);
    if (!dialog.preferences.askNvidiaElevationAtStartup || !dialog.takePreferencesChanged() ||
        dialog.takeNvidiaElevationRequest())
        return false;
    ImGui::ActivateItemByID(settings->GetID(launch));
    frame(false, &message);
    if (!dialog.takeNvidiaElevationRequest() || dialog.takeNvidiaElevationRequest() || dialog.takePreferencesChanged())
        return false;
    capture.nvidiaIssue = procglass::windows::NvidiaIssue::none;
    capture.nvidiaHelper = true;
    frame(false, &message);
    if (!message.contains("Starting elevated sampler") || message.contains("Active at 100 ms") ||
        message.contains(launch))
        return false;
    dialog.nvidiaActive = true;
    frame(false, &message);
    if (!message.contains("Active at 100 ms · Elevated sampler") || message.contains(launch))
        return false;
    dialog.nvidiaActive = false;
    capture.nvidiaHelper = false;
    capture.nvidiaIssue = procglass::windows::NvidiaIssue::elevationCancelled;
    frame(false, &message);
    if (!message.contains("cancelled") || !message.contains(launch) || dialog.takeNvidiaElevationRequest() ||
        !dialog.preferences.askNvidiaElevationAtStartup)
        return false;
    capture.nvidiaIssue = procglass::windows::NvidiaIssue::inUse;
    frame(false, &message);
    if (message.contains(launch))
        return false;
    capture.nvidiaIssue = procglass::windows::NvidiaIssue::accessDenied;
    using procglass::windows::NvidiaTask;
    using procglass::windows::NvidiaTaskAction;
    constexpr auto install = "Set up scheduled sampler";
    constexpr auto remove = "Remove scheduled sampler";
    capture.nvidiaTask = NvidiaTask::invalid;
    frame(false, &message);
    if (!message.contains("Check Task Scheduler") || !message.contains(launch) || message.contains(install) ||
        message.contains(remove) || message.contains(ask))
        return false;
    capture.nvidiaTask = NvidiaTask::missing;
    capture.nvidiaTaskResult = procglass::windows::NvidiaTaskResult::cancelled;
    frame(false, &message);
    if (!message.contains("change cancelled") || !message.contains(install) || message.contains(remove))
        return false;
    capture.nvidiaTaskResult = procglass::windows::NvidiaTaskResult::none;
    ImGui::ActivateItemByID(settings->GetID(install));
    frame(false, &message);
    if (dialog.takeNvidiaTaskAction() != NvidiaTaskAction::install ||
        dialog.takeNvidiaTaskAction() != NvidiaTaskAction::none || dialog.takeNvidiaElevationRequest())
        return false;
    capture.nvidiaTask = NvidiaTask::configuring;
    frame(false, &message);
    if (!message.contains("Updating scheduled sampler") || message.contains(launch) || message.contains(install))
        return false;
    capture.nvidiaTask = NvidiaTask::ready;
    capture.nvidiaIssue = procglass::windows::NvidiaIssue::none;
    capture.nvidiaScheduled = capture.nvidiaHelper = true;
    dialog.nvidiaActive = true;
    frame(false, &message);
    if (!message.contains("Active at 100 ms · Scheduled sampler") || !message.contains(remove) ||
        message.contains(ask) || message.contains(launch))
        return false;
    dialog.nvidiaActive = capture.nvidiaScheduled = capture.nvidiaHelper = false;
    capture.nvidiaIssue = procglass::windows::NvidiaIssue::accessDenied;
    ImGui::ActivateItemByID(ImHashStr("##Enabled", 0, settings->GetID("NVIDIA performance counters")));
    frame(false, &message);
    if (dialog.preferences.nvidiaCounters || dialog.preferences.askNvidiaElevationAtStartup ||
        !dialog.takePreferencesChanged() || message.contains(ask))
        return false;
    ImGui::ActivateItemByID(settings->GetID(remove));
    frame(false, &message);
    if (!message.contains(remove) || dialog.takeNvidiaTaskAction() != NvidiaTaskAction::remove ||
        dialog.takeNvidiaTaskAction() != NvidiaTaskAction::none)
        return false;
    capture.nvidiaTask = NvidiaTask::missing;
#else
    if (!message.contains("NVIDIA App"))
        return false;
#endif
    dialog.preferences.nvidiaCounters = false;
    frame(false, &message);
    if (message.contains("denied") || message.contains("Start elevated sampler") ||
        !message.contains("Off · Standard GPU readings"))
        return false;
#endif
    capture = {procglass::WorkloadCaptureMode::bpf, procglass::CollectorIssue::none, 100};
    if (!dialog.captureChanged(capture))
        return false;
    frame();
    frame();
    const auto* popup = ImGui::FindWindowByName("Settings###Settings dialog");
    if (!popup || !dialog.open() || dialog.captureChanged(capture))
        return false;
    if (uiScale == 100 && fontScale == 100) {
        // Press to the right of the UI slider thumb and keep the pointer stationary
        // through a live relayout. The new percentage must settle at the first reading.
        const auto thumb = ImGui::GetColorU32(ImGuiCol_SliderGrab);
        const auto& vertices = popup->DrawList->VtxBuffer;
        const auto it =
            std::find_if(vertices.begin(), vertices.end(), [&](const ImDrawVert& v) { return v.col == thumb; });
        if (it == vertices.end())
            return false;
        io.AddMousePosEvent(it->pos.x + 27, it->pos.y + 3);
        frame();
        io.AddMouseButtonEvent(0, true);
        frame();
        const int chosen = appearance.uiPercent();
        for (int i = 0; i < 6; ++i)
            frame();
        io.AddMouseButtonEvent(0, false);
        frame();
        frame();
        if (chosen <= 100 || appearance.uiPercent() != chosen || appearance.fontPercent() != 100)
            return false;
    }
    // Click just inside the content's top-right corner at each independent scale limit.
    const ImVec2 hit{popup->ContentRegionRect.Max.x - 4, popup->ContentRegionRect.Min.y + 4};
    if (hit.x >= io.DisplaySize.x || hit.y < 0 || hit.y >= io.DisplaySize.y)
        return false;
    io.AddMousePosEvent(hit.x, hit.y);
    frame();
    io.AddMouseButtonEvent(0, true);
    frame();
    io.AddMouseButtonEvent(0, false);
    frame();
    frame();
    return !dialog.open() && dialog.buttonFocused();
}

// Use the painted chart boundaries so the input fixture exercises the same target
// when the header, viewport, or font metrics change.
ImRect plottedRow(const procglass::HardwareTimeline& timeline, unsigned row) {
    const auto& vertices = ImGui::FindWindowByName("Hardware history")->DrawList->VtxBuffer;
    for (int i = 0; i + 3 < vertices.Size; ++i) {
        const auto a = vertices[i], b = vertices[i + 1], c = vertices[i + 2], d = vertices[i + 3];
        if (a.col != timeline.appearance().palette().background || b.col != a.col || c.col != a.col || d.col != a.col ||
            b.pos.x < a.pos.x + 64 || c.pos.y < a.pos.y + 2 || b.pos.y != a.pos.y || d.pos.x != a.pos.x ||
            d.pos.y != c.pos.y)
            continue;
        if (row-- == 0)
            return {a.pos, c.pos};
    }
    std::fputs("Missing rendered chart rectangle\n", stderr);
    std::abort();
}

bool wideChartInput(const procglass::HardwareHistory& history, bool withGpu) {
    using namespace std::chrono_literals;
    procglass::HardwareTimeline timeline;
    timeline.appearance().animateTransitions = false;
    timeline.appearance().apply(true);
    auto& io = ImGui::GetIO();
    procglass::DeviceNames devices;
    if (withGpu)
        devices.gpus.push_back({"Fixture adapter", true});
    auto frame = [&] {
        ImGui::NewFrame();
        timeline.draw(history, 60s, devices);
        ImGui::Render();
    };
    auto click = [&](ImVec2 p) {
        io.AddMousePosEvent(p.x, p.y);
        frame();
        io.AddMouseButtonEvent(0, true);
        frame();
        io.AddMouseButtonEvent(0, false);
        frame();
    };
    // Emulate the desktop's optional second layout when growing out of a scrolling window.
    const auto height = std::exchange(io.DisplaySize.y, 350.f);
    frame();
    frame();
    const auto* host = ImGui::FindWindowByName("Hardware history");
    const bool neededScroll = host->ScrollbarY;
    io.DisplaySize.y = height;
    frame();
    if (timeline.layoutChanged())
        frame();
    const auto cpuBounds = plottedRow(timeline, 0);
    const auto last = plottedRow(timeline, withGpu ? 5 : 3);
    const float line = ImGui::GetTextLineHeight();
    if (cpuBounds.Min.x <= 100 || cpuBounds.Max.x >= io.DisplaySize.x - 100 ||
        cpuBounds.Min.y > timeline.titleBar().height() + 2 * line || last.Max.y < io.DisplaySize.y - 3 * line ||
        !neededScroll || host->ScrollbarY || host->ScrollMax.y != 0)
        return false;
    click({cpuBounds.Min.x + cpuBounds.GetWidth() * .25f, cpuBounds.GetCenter().y});
    const auto selected = timeline.view().selection();
    if (!selected || std::abs((selected->begin - 37500ms).count()) > 60)
        return false;
    const auto stillPinned = [&] {
        const auto current = timeline.view().selection();
        return current && current->begin == selected->begin && current->end == selected->end;
    };
    using enum procglass::Resource;
    unsigned index = 0;
    for (auto resource : {cpu, memory, gpu, vram, disk, network}) {
        if (procglass::usesGpuAdapter(resource) && !withGpu)
            continue;
        const auto bounds = plottedRow(timeline, index++);
        click({bounds.Min.x - 20, bounds.GetCenter().y});
        if (timeline.focus() != resource || !stillPinned())
            return false;
    }
    const auto key = [&](ImGuiKey code) {
        io.AddKeyEvent(code, true);
        frame();
        io.AddKeyEvent(code, false);
        frame();
    };
    key(ImGuiKey_F6);
    for (auto resource : {disk, vram, gpu, memory, cpu}) {
        if (procglass::usesGpuAdapter(resource) && !withGpu)
            continue;
        key(ImGuiKey_UpArrow);
        if (timeline.focus() != resource || !stillPinned())
            return false;
    }
    return true;
}

bool editGraphRows(const procglass::HardwareHistory& history) {
    using namespace procglass;
    using namespace std::chrono_literals;
    HardwareTimeline timeline;
    timeline.appearance().animateTransitions = false;
    timeline.appearance().apply(true);
    DesktopPreferences preferences;
    preferences.graphs.rows.emplace(
        std::initializer_list<GraphSpec>{{Resource::cpu, {}}, {Resource::memory, {}}, {Resource::disk, "two"}});
    preferences.toggleTray(Resource::disk, "two");
    timeline.setPreferences(preferences);
    const auto& saved = timeline.settings().preferences;
    DeviceNames devices{"a", "", {}, {{"a", "one", DeviceKind::disk}, {"b", "two", DeviceKind::disk}}};
    auto& io = ImGui::GetIO();
    io.DisplaySize = {1100, 800};
    auto frame = [&] {
        ImGui::NewFrame();
        timeline.draw(history, 60s, devices);
        ImGui::Render();
    };
    auto move = [&](ImVec2 p) {
        io.AddMousePosEvent(p.x, p.y);
        frame();
    };
    auto button = [&](bool down) {
        io.AddMouseButtonEvent(0, down);
        frame();
    };
    auto click = [&](ImVec2 p) {
        move(p);
        button(true);
        button(false);
        frame();
    };
    frame();
    frame();
    auto* host = ImGui::FindWindowByName("Hardware history");
    auto* bar = ImGui::FindWindowByName("ProcGlass title bar");
    auto title = [&](const char* name) {
        ImGui::ActivateItemByID(bar->GetID(name));
        frame();
        frame();
    };
    click(plottedRow(timeline, 1).GetCenter());
    const auto pin = timeline.view().selection();
    if (!pin || timeline.focus() != Resource::memory)
        return false;
    title("Edit graphs");
    if (!timeline.editing() || timeline.takePreferencesChanged())
        return false;
    const auto pinned = [&] {
        return timeline.focus() == Resource::memory && timeline.view().selection() &&
               timeline.view().selection()->begin == pin->begin;
    };
    const float left = host->DC.CursorStartPos.x + ImGui::GetFrameHeight() * .5f;
    const auto top = plottedRow(timeline, 0).GetCenter();
    const auto bottom = plottedRow(timeline, 2).GetCenter();
    // Editing consumes plot gestures without changing the inspection that will be restored.
    click(top);
    if (!pinned())
        return false;
    auto preview = [&](ImVec2 from) {
        move(from);
        button(true);
        move(top);
        frame();
        // Inspect the painted positions by original graph index, before any preference write.
        return plottedRow(timeline, 2).Contains(top) && plottedRow(timeline, 1).Contains(bottom) &&
               saved == preferences && !timeline.takePreferencesChanged();
    };
    if (!preview({left, bottom.y}))
        return false;
    io.AddKeyEvent(ImGuiKey_Escape, true);
    frame();
    io.AddKeyEvent(ImGuiKey_Escape, false);
    frame();
    button(false);
    if (!timeline.editing() || !plottedRow(timeline, 2).Contains(bottom) || !pinned() || !preview(bottom))
        return false;
    button(false);
    frame();
    if (!timeline.takePreferencesChanged() || saved.graphs.rows->front().device != "two" ||
        saved.trayEnabled(Resource::disk, "two") || !pinned())
        return false;
    title("Edit graphs");
    if (timeline.editing() || !pinned())
        return false;
    title("Edit graphs");
    for (int count = 3; count > 0; --count) {
        click({io.DisplaySize.x - left, plottedRow(timeline, count - 1).GetCenter().y});
        if (saved.graphs.rows->size() != static_cast<std::size_t>(count - 1))
            return false;
    }
    title("Add graph");
    const auto& popups = ImGui::GetCurrentContext()->OpenPopupStack;
    if (popups.empty() || popups.back().PopupId != host->GetID("Available graphs"))
        return false;
    const auto popup = popups.back().Window;
    click({popup->DC.CursorStartPos.x + 10, popup->DC.CursorStartPos.y + ImGui::GetTextLineHeight() * .5f});
    if (!timeline.editing() || saved.graphs.rows->size() != 1 || saved.graphs.rows->front().resource != Resource::cpu ||
        plottedRow(timeline, 0).GetHeight() <= 0)
        return false;

    // Drag beyond the visible rows while paused. The first edit binds the default disk by device ID.
    preferences = {};
    preferences.toggleTray(Resource::disk, {});
    timeline.setPreferences(preferences);
    io.DisplaySize.y = 270;
    frame();
    frame();
    move(plottedRow(timeline, 0).GetCenter());
    button(true);
    move({top.x, host->InnerRect.Max.y - 3});
    for (int i = 0; i < 100 && timeline.animating(); ++i)
        frame();
    button(false);
    frame();
    return timeline.scrollY() > 0 && saved.graphs.rows && saved.graphs.rows->back().resource == Resource::cpu &&
           !saved.trayEnabled(Resource::disk, "one");
}
bool graphEditTransitions(const procglass::HardwareHistory& history, bool animate) {
    using namespace procglass;
    using namespace std::chrono_literals;
    HardwareTimeline timeline;
    timeline.appearance().animateTransitions = animate;
    timeline.appearance().apply(true);
    DesktopPreferences preferences;
    preferences.graphs.rows.emplace(
        std::initializer_list<GraphSpec>{{Resource::cpu, {}}, {Resource::memory, {}}, {Resource::disk, "two"}});
    timeline.setPreferences(preferences);
    const auto& saved = *timeline.settings().preferences.graphs.rows;
    auto& io = ImGui::GetIO();
    io.DisplaySize = {1100, 800};
    io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
    double now = 1.;
    const auto frame = [&](double elapsed = 0.) {
        now += elapsed;
        ImGui::NewFrame();
        timeline.draw(history, 60s, {}, nullptr, now);
        ImGui::Render();
    };
    frame();
    frame();
    auto* bar = ImGui::FindWindowByName("ProcGlass title bar");
    const auto title = [&](const char* label) {
        ImGui::ActivateItemByID(bar->GetID(label));
        frame();
        frame();
    };
    const auto click = [&](float x, float y) {
        io.AddMousePosEvent(x, y);
        frame();
        io.AddMouseButtonEvent(0, true);
        frame();
        io.AddMouseButtonEvent(0, false);
        frame();
        frame();
    };
    title("Follow live");
    frame(.2);
    const auto left = [&] { return plottedRow(timeline, 0).Min.x; };
    const auto height = [&] { return plottedRow(timeline, 0).GetHeight(); };
    const auto between = [=](float from, float actual, float to) {
        return animate ? (actual > std::min(from, to) && actual < std::max(from, to)) : actual == to;
    };
    const float normal = left();
    title("Edit graphs");
    frame(.04);
    const float entering = left();
    frame(.2);
    const float editing = left(), original = height();
    if (normal >= editing || !between(normal, entering, editing))
        return false;
    const auto* host = ImGui::FindWindowByName("Hardware history");
    const float right = io.DisplaySize.x - host->DC.CursorStartPos.x - ImGui::GetFrameHeight() * .5f;
    const float last = plottedRow(timeline, 2).Min.y;
    click(right, plottedRow(timeline, 1).GetCenter().y);
    if (saved.size() != 2 || saved.back().device != "two" || !timeline.takePreferencesChanged())
        return false;
    frame(.04);
    const float growing = height(), sliding = plottedRow(timeline, 1).Min.y;
    frame(.2);
    const float expanded = height();
    if (expanded <= original || !between(original, growing, expanded) ||
        !between(last, sliding, plottedRow(timeline, 1).Min.y))
        return false;
    title("Add graph");
    const auto& popups = ImGui::GetCurrentContext()->OpenPopupStack;
    if (popups.empty() || !popups.back().Window)
        return false;
    const auto start = popups.back().Window->DC.CursorStartPos;
    click(start.x + 10, start.y + ImGui::GetTextLineHeightWithSpacing() + ImGui::GetTextLineHeight() * .5f);
    if (saved.size() != 3 || saved.back().resource != Resource::memory || !timeline.takePreferencesChanged())
        return false;
    frame(.04);
    if (!between(expanded, height(), original))
        return false;
    frame(.2);
    if (height() != original || timeline.animating())
        return false;
    title("Edit graphs");
    frame(.04);
    if (!between(editing, left(), normal))
        return false;
    frame(.2);
    if (timeline.editing() || timeline.animating() || left() != normal)
        return false;

    // The last graph still needs its plot and peak cache while the saved list is empty.
    preferences.graphs.rows->resize(1);
    timeline.setPreferences(preferences);
    title("Edit graphs");
    frame(.2);
    const float single = height();
    click(right, plottedRow(timeline, 0).GetCenter().y);
    if (!saved.empty() || !timeline.takePreferencesChanged() || timeline.animating() != animate)
        return false;
    frame(.2);
    title("Add graph");
    if (popups.empty() || !popups.back().Window)
        return false;
    const auto first = popups.back().Window->DC.CursorStartPos;
    click(first.x + 10, first.y + ImGui::GetTextLineHeight() * .5f);
    if (saved.size() != 1 || !timeline.takePreferencesChanged() || timeline.animating() != animate)
        return false;
    frame(.2);
    return height() == single && !timeline.animating();
}

bool graphDragMotion(const procglass::HardwareHistory& history, bool animate) {
    using namespace procglass;
    using namespace std::chrono_literals;
    HardwareTimeline timeline;
    timeline.appearance().animateTransitions = false;
    timeline.appearance().apply(true);
    auto& io = ImGui::GetIO();
    io.DisplaySize = {1100, 800};
    io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
    double now = 1.;
    const auto frame = [&](double elapsed = 0.) {
        now += elapsed;
        ImGui::NewFrame();
        timeline.draw(history, 60s, {}, nullptr, now);
        ImGui::Render();
    };
    frame();
    auto* bar = ImGui::FindWindowByName("ProcGlass title bar");
    ImGui::ActivateItemByID(bar->GetID("Follow live"));
    frame();
    ImGui::ActivateItemByID(bar->GetID("Edit graphs"));
    frame();
    frame();
    if (!timeline.editing() || timeline.view().following())
        return false;
    timeline.appearance().animateTransitions = animate;
    const auto first = plottedRow(timeline, 0), second = plottedRow(timeline, 1);
    const float step = second.Min.y - first.Min.y;
    const auto at = [&](int row, float position) {
        const auto bounds = plottedRow(timeline, row);
        return bounds.Min.x == first.Min.x && std::abs(bounds.Min.y - first.Min.y - position * step) < 2;
    };
    // Grab below the center, then move diagonally without crossing the halfway point.
    const ImVec2 grab{first.GetCenter().x, first.GetCenter().y + .24f * step};
    io.AddMousePosEvent(grab.x, grab.y);
    frame();
    io.AddMouseButtonEvent(0, true);
    frame();
    io.AddMousePosEvent(grab.x + 70, grab.y + .35f * step);
    frame(.02);
    if (!at(0, .35f) || !at(1, 1) || timeline.animating())
        return false;
    io.AddMousePosEvent(grab.x, grab.y + .72f * step);
    frame(.02);
    if (!at(0, .72f) || !at(1, animate ? 1 : 0) || timeline.animating() != animate)
        return false;
    frame(.04);
    const auto sliding = plottedRow(timeline, 1).Min.y;
    if (!at(0, .72f) || (animate ? !(first.Min.y < sliding && sliding < second.Min.y) : !at(1, 0)) ||
        timeline.takePreferencesChanged())
        return false;
    // Drop during the slide. Both charts must keep their screen positions across the saved index rotation.
    io.AddMouseButtonEvent(0, false);
    frame();
    frame();
    const auto& layout = timeline.settings().preferences.graphs.rows;
    if (!timeline.takePreferencesChanged() || !layout || layout->front().resource != Resource::memory ||
        plottedRow(timeline, 0).Min.y != sliding || !at(1, animate ? .72f : 1))
        return false;
    frame(.05);
    const auto settling = plottedRow(timeline, 1).Min.y;
    if (animate && !(settling > first.Min.y + .72f * step && settling < second.Min.y))
        return false;
    frame(.2);
    if (!at(0, 0) || !at(1, 1) || timeline.animating())
        return false;

    // Reverse before the neighbor finishes moving, then release in the original slot.
    io.AddMousePosEvent(grab.x, grab.y);
    frame();
    io.AddMouseButtonEvent(0, true);
    frame();
    io.AddMousePosEvent(grab.x, grab.y + .8f * step);
    frame();
    frame(.04);
    const auto turning = plottedRow(timeline, 1).Min.y;
    io.AddMousePosEvent(grab.x, grab.y + .2f * step);
    frame();
    if (!at(0, .2f) || (animate ? plottedRow(timeline, 1).Min.y != turning : !at(1, 1)))
        return false;
    io.AddMouseButtonEvent(0, false);
    frame();
    if (timeline.animating() != animate || timeline.takePreferencesChanged())
        return false;
    frame(.2);
    return at(0, 0) && at(1, 1) && !timeline.animating();
}

bool middlePan(const procglass::HardwareHistory& history, bool animate) {
    using namespace std::chrono_literals;
    procglass::HardwareTimeline timeline;
    timeline.appearance().animateTransitions = animate;
    timeline.appearance().apply(true);
    auto& io = ImGui::GetIO();
    auto frame = [&] {
        ImGui::NewFrame();
        timeline.draw(history, 100s, {});
        ImGui::Render();
    };
    auto button = [&](ImGuiMouseButton b, bool down) {
        io.AddMouseButtonEvent(b, down);
        frame();
    };
    auto move = [&](float x, float y) {
        io.AddMousePosEvent(x, y);
        frame();
    };
    frame();
    frame();
    const auto plotY = plottedRow(timeline, 0).GetCenter().y;
    move(210, plotY);
    frame();
    button(ImGuiMouseButton_Middle, true);
    button(ImGuiMouseButton_Middle, false);
    if (!timeline.view().following() || timeline.view().selection())
        return false;
    button(ImGuiMouseButton_Left, true);
    button(ImGuiMouseButton_Left, false);
    const auto pin = timeline.view().selection();
    if (!pin)
        return false;
    button(ImGuiMouseButton_Middle, true);
    move(330, plotY);
    const auto first = timeline.displayedRange().end;
    move(270, plotY);
    const auto second = timeline.displayedRange().end;
    if (first >= second || std::abs((100s - first - 2 * (100s - second)).count()) > 1)
        return false;
    move(310, 570);
    button(ImGuiMouseButton_Middle, false);
    const auto stopped = timeline.displayedRange().end;
    move(200, plotY);
    if (stopped >= second || timeline.displayedRange().end != stopped)
        return false;
    button(ImGuiMouseButton_Middle, true);
    timeline.cancelDrag();
    move(320, plotY);
    button(ImGuiMouseButton_Middle, false);
    const auto selection = timeline.view().selection();
    return timeline.displayedRange().end == stopped && selection && selection->begin == pin->begin &&
           selection->end == pin->end;
}

struct TestPainter final : procglass::ChartPainter {
    unsigned stacks{}, workloadDraws{};
    float plotWidth{};
    bool queueGrid(unsigned, ImDrawList&, const procglass::GridStyle& style, procglass::TimeRange) override {
        plotWidth = style.max.x - style.min.x;
        return false;
    }
    bool queueWorkload(const procglass::IntervalRing<procglass::WorkSpan>&, procglass::PlotParts<procglass::WorkSpan>,
                       procglass::WorkMetric, procglass::TimeRange, procglass::WorkloadStyle, ImDrawList&) override {
        ++workloadDraws;
        return true;
    }
    bool queueStack(const procglass::CpuStackPlot&, const procglass::CpuStackHistory&, procglass::TimeRange,
                    procglass::StackStyle, ImDrawList&) override {
        ++stacks;
        return true;
    }
    bool queue(unsigned, procglass::ChartSpans&, procglass::ChartView, procglass::TimeRange, procglass::ChartStyle,
               ImDrawList&) override {
        return true;
    }
};

bool warmedWindowsTimeline() {
    using namespace procglass;
    auto timeline = std::make_unique<HardwareTimeline>();
    timeline->appearance().animateTransitions = false;
    timeline->appearance().apply(true);
    test::WindowsViews samples;
    auto& io = ImGui::GetIO();
    io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
    allocations = 0;
    int before{};
    for (int i = 0; i < 120; ++i) {
        if (!samples.advance())
            return false;
        if (i == 40) {
            const auto row = plottedRow(*timeline, 0);
            io.AddMousePosEvent(row.Max.x - 12, row.GetCenter().y);
        }
        if (i == 80)
            before = ImGui::GetCurrentContext()->DebugAllocInfo.TotalAllocCount;
        counting = i >= 80;
        ImGui::NewFrame();
        timeline->draw(samples.hardware, samples.end, samples.devices, &samples.work, i * .1, nullptr, {}, nullptr,
                       nullptr, {WorkloadCaptureMode::windows, CollectorIssue::none, 100});
        ImGui::Render();
        counting = false;
    }
    io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
    const auto gui = ImGui::GetCurrentContext()->DebugAllocInfo.TotalAllocCount - before;
    if (allocations || gui)
        std::fprintf(stderr, "40 warmed timeline draws allocated %u C++ and %d ImGui buffers\n", allocations, gui);
    return !allocations && !gui;
}

bool pinnedObservations() {
    using namespace procglass;
    using namespace std::chrono_literals;
    HardwareHistory history(64);
    auto sample = [&](Milliseconds begin, Milliseconds end, double busy) {
        HardwareInterval interval{begin, end, {}};
        interval.measured[Metric::cpu] = busy;
        return history.append(interval);
    };
    if (!sample(0s, 57s, .1) || !sample(57s, 60s, .7))
        return false;
    DeviceNames devices;
    devices.gpus.push_back({"GPU 0", true, "slot-0"});
    HardwareTimeline timeline;
    timeline.appearance().animateTransitions = false;
    timeline.appearance().apply(true);
    TestPainter painter;
    CpuStackHistory stacks(64);
    WorkloadHistory* workloads = nullptr;
    WorkloadCaptureStatus capture{};
    auto& io = ImGui::GetIO();
    const auto frame = [&](Milliseconds end) {
        ImGui::NewFrame();
        timeline.draw(history, end, devices, workloads, 12., &stacks, {}, &painter, nullptr, capture);
        ImGui::Render();
    };
    const auto unchanged = [&](Milliseconds end) {
        return timeline.pinUnchanged(history, end, devices, workloads, &stacks);
    };
    io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
    frame(60s);
    frame(60s);
    if (unchanged(60s))
        return false;
    const auto point = plottedRow(timeline, 0).GetCenter();
    io.AddMousePosEvent(point.x, point.y);
    frame(60s);
    io.AddMouseButtonEvent(0, true);
    frame(60s);
    io.AddMouseButtonEvent(0, false);
    frame(60s);
    io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
    frame(60s);
    frame(60s);
    if (!timeline.view().selection() || !unchanged(60s))
        return false;
    // The highest visible run originally ended at the live edge. A new, higher
    // neighbour starts outside the pin and disqualifies that labelled summit.
    const auto frozenVertices = [] {
        const auto& vertices = ImGui::FindWindowByName("Hardware history")->DrawList->VtxBuffer;
        return std::vector<ImDrawVert>(vertices.begin(), vertices.end());
    };
    const auto summit = frozenVertices();
    if (!sample(60s, 61s, .95) || unchanged(61s))
        return false;
    frame(61s);
    const auto settled = frozenVertices();
    const auto sameVertices = [](const auto& a, const auto& b) {
        return a.size() == b.size() && std::memcmp(a.data(), b.data(), a.size() * sizeof(ImDrawVert)) == 0;
    };
    if (sameVertices(summit, settled))
        return false;
    for (auto end = 62s; end <= 67s; end += 1s) {
        if (!sample(end - 1s, end, .3) || !unchanged(end))
            return false;
    }
    frame(67s);
    if (!sameVertices(settled, frozenVertices()))
        return false;
    // A delayed device observation lands inside the frozen viewport.
    history.observeVram(0, 40s, 45s, {1024, 4096}, {2048, 4096});
    if (unchanged(67s))
        return false;
    frame(67s);
    if (!unchanged(67s))
        return false;
    const std::array counters{GpuCounterInterval{40s, 40100ms, .105, .25}};
    history.observeGpuCounters(0, counters);
    if (unchanged(67s))
        return false;
    frame(67s);
    if (!timeline.settings().nvidiaActive || !unchanged(67s))
        return false;
    const std::array busy{GaugeInterval{40s, 40200ms, .25f, .25f}};
    history.observeBusy(0, busy);
    if (unchanged(67s))
        return false;
    frame(67s);
    if (!unchanged(67s))
        return false;
    history.observeGpuCounters(GpuPercentages::capacity, {});
    if (unchanged(67s))
        return false;
    frame(67s);
    devices.gpus[0].label = "Changed device";
    if (unchanged(67s))
        return false;
    frame(67s);
    ImGui::ActivateItemByID(ImGui::FindWindowByName("ProcGlass title bar")->GetID("Settings"));
    frame(67s);
    frame(67s);
    auto* dialog = ImGui::FindWindowByName("Settings###Settings dialog");
    if (!dialog || !timeline.settings().open())
        return false;
#ifdef __linux__
    if (!timeline.settings().preferences.nvidiaCounters)
        return false;
    ImGui::ActivateItemByID(ImHashStr("##Enabled", 0, dialog->GetID("NVIDIA performance counters")));
    frame(67s);
    if (timeline.settings().preferences.nvidiaCounters || !timeline.takePreferencesChanged())
        return false;
#endif
    capture = {WorkloadCaptureMode::windows, CollectorIssue::none, 500};
    frame(67s);
    const auto hardwarePeriod = timeline.settings().samplingInterval();
    for (bool fast : {true, false}) {
        ImGui::ActivateItemByID(ImHashStr("##Enabled", 0, dialog->GetID("100 ms process sampling")));
        frame(67s);
        if (!timeline.takePreferencesChanged() || timeline.settings().preferences.fastWindowsWorkloads != fast ||
            timeline.settings().samplingInterval() != hardwarePeriod)
            return false;
        capture.processIntervalMs = fast ? 100 : 500;
    }
    capture = {};
    frame(67s);
    ImGui::ActivateItemByID(ImHashStr("##Enabled", 0, dialog->GetID("Stack CPU by core")));
    frame(67s);
    ImGui::ActivateItemByID(dialog->GetID("×###Close settings"));
    frame(67s);
    frame(67s);
    frame(67s);
    if (!timeline.settings().stackCpuByCore() || timeline.settings().open())
        return false;
    const std::array<std::uint8_t, 2> cores{150, 100};
    if (!unchanged(67s) || !stacks.append(40s, 41s, cores) || unchanged(67s))
        return false;
    frame(67s);
    if (!unchanged(67s) || !stacks.append(68s, 69s, cores) || !unchanged(69s))
        return false;
    // A point ranks the complete workload observation that covers it. Its machine
    // total can still change after the end of the plotted window.
    WorkloadHistory work;
    work.beginFrame(30s, 72s);
    workloads = &work;
    if (unchanged(72s))
        return false;
    frame(72s);
    frame(72s);
    if (!unchanged(72s) || !sample(67s, 68s, .1) || unchanged(72s))
        return false;
    workloads = nullptr;
    frame(72s);
    frame(72s);
    // Trim an existing visible interval without appending, then clamp the
    // window as the five-minute retention boundary passes its pinned edge.
    history.discardBefore(58s);
    if (unchanged(72s))
        return false;
    frame(72s);
    return unchanged(73s) && !unchanged(340s);
}

std::vector<ImDrawVert> vertices(const ImDrawList& list) {
    return {list.VtxBuffer.begin(), list.VtxBuffer.end()};
}

bool sameVertices(const ImDrawList& list, const std::vector<ImDrawVert>& expected) {
    return list.VtxBuffer.size() == static_cast<int>(expected.size()) &&
           (expected.empty() ||
            std::memcmp(list.VtxBuffer.Data, expected.data(), expected.size() * sizeof(ImDrawVert)) == 0);
}

std::string contributorTooltip(const procglass::WorkloadHistory& work, procglass::HoverContributors& ranking,
                               procglass::ContributorScope scope, procglass::Milliseconds time) {
    using namespace procglass;
    using namespace std::chrono_literals;
    const auto observation = hoveredContributors(&work, scope, time, {0ms, 3s}, true, ranking);
    ImGui::NewFrame();
    ImGui::Begin("Contributor hover fixture");
    ImGui::LogToBuffer();
    TooltipText text;
    HoverContributors cycleRanking;
    writeContributors(text, &work, scope, ranking, 1, true, nullptr, observation, &cycleRanking);
    std::string result{ImGui::GetCurrentContext()->LogBuffer.c_str()};
    ImGui::LogFinish();
    ImGui::End();
    ImGui::Render();
    return result;
}

bool swapInspection() {
    using namespace procglass;
    using namespace std::chrono_literals;
    WorkloadHistory work;
    work.beginFrame(0s, 1s);
    work.coverage().processScan = true;
    work.coverage().source = WorkloadCounterSource::bpf;
    const auto a = work.create(SubjectKind::process, noSubject, LaneBoundary::root);
    const auto b = work.create(SubjectKind::process, noSubject, LaneBoundary::root);
    work.metadata(a).command = "resident-job";
    work.metadata(b).command = "swapped-job";
    WorkSample first{a, 0, 0, 0, 8192}, second{b, 0, 0, 0, 2048};
    first.setSwapBytes(0);
    second.setSwapBytes(16384);
    work.record(first);
    work.record(second);
    HoverContributors ranking;
    ContributorScope scope{Resource::memory};
    const auto withoutSwap = contributorTooltip(work, ranking, scope, 500ms);
    scope.includeSwap = true;
    const auto rss = contributorTooltip(work, ranking, scope, 500ms);
    scope.memory = MemoryMetric::swap;
    const auto swapped = contributorTooltip(work, ranking, scope, 500ms);
    return !withoutSwap.contains("Swap") && withoutSwap.contains("resident-job") && rss.contains("resident-job") &&
           rss.contains("Swap 0.0 B") && swapped.contains("swapped-job") && swapped.contains("RSS 2.0 KiB") &&
           swapped.contains("Swap 16.0 KiB") && swapped.contains("estimated swap");
}

bool gpuInspectionWindows() {
    using namespace procglass;
    using namespace std::chrono_literals;
    HardwareHistory history(8);
    if (!history.append(HardwareInterval{500ms, 1500ms, {}}))
        return false;
    IntervalInspector inspector;
    const auto show = [&](TimeRange selection, unsigned slot = 0, bool buffers = false) {
        ImGui::NewFrame();
        ImGui::SetNextWindowSize({714, 420});
        ImGui::Begin("GPU interval fixture");
        ImGui::LogToBuffer();
        inspector.draw(history, selection, 1500ms, buffers ? Resource::vram : Resource::gpu, slot, primaryIoDevice,
                       buffers);
        std::string result{ImGui::GetCurrentContext()->LogBuffer.c_str()};
        ImGui::LogFinish();
        ImGui::End();
        ImGui::Render();
        return result;
    };
    const TimeRange range{800ms, 1200ms};
    const TimeRange point{950ms, 950ms};
    const std::array busy{GaugeInterval{810ms, 1010ms, .25f, .25f}};
    history.observeBusy(0, busy);
    show(range);
    const auto before = show(range);
    // Delayed device data can arrive without advancing the hardware deadline.
    const std::array counters{GpuCounterInterval{900ms, 1s, .75, .50}};
    history.observeGpuCounters(0, counters);
    const auto after = show(range);
    const auto pin = show(point);
    history.observeGpuCounters(GpuPercentages::capacity, {});
    const auto held = show(point);
    const auto gap = show({850ms, 850ms});
    const auto other = show(point, 1);
    GpuActivity intel;
    intel.clockMHz = 600;
    intel.engines[2] = .25;
    intel.watts = 1.5;
    intel.bytesPerSecond = 1073741824;
    history.observeActivity(1, 900ms, 1s, intel, intel);
    history.observeGpuResident(1, 1048576, {900ms, 4900ms, false});
    const auto live = show(point, 1, true);
    history.observeGpuResident(1, 2097152, {1100ms, 5100ms, true});
    const auto ram = show(range, 1, true);
    if (!live.contains("1.0 MiB") || !live.contains("Observed at 0.900 s") || !ram.contains("Peak client sum") ||
        !ram.contains("2.0 MiB") || !ram.contains("0.200 s observed") || ram.contains("VRAM") ||
        ram.contains("Capacity"))
        return false;
    const auto intelPin = show(point, 1);
    const auto intelRange = show(range, 1);
    if (!intelPin.contains("Video") || !intelPin.contains("600 MHz") || !intelPin.contains("1.50 W") ||
        !intelPin.contains("1.0 GiB/s") || intelPin.contains("Execution") || intelPin.contains("Render / compute") ||
        !intelRange.contains("Mean video") || !intelRange.contains("0.100 s observed") ||
        !intelRange.contains("25.0%") || !intelRange.contains("Peak GPU power") || intelRange.contains("Mean copy") ||
        intelRange.contains("temperature"))
        return false;
    return !before.contains("Mean execution") && before.contains("0.200 s observed") &&
           after.contains("Mean execution") && after.contains("0.100 s observed") && after.contains("75.0%") &&
           pin.contains("0.900 to 1.000 s") && pin.contains("0.810 to 1.010 s") && !pin.contains("0.500 to 1.500") &&
           pin.contains("75.0%") && pin.contains("50.0%") && pin.contains("25.0%") && held == pin &&
           !gap.contains("Execution") && gap.contains("25.0%") && !other.contains("Execution") &&
           !other.contains("25.0%");
}

bool windowsCycleSelection() {
    using namespace procglass;
    using namespace std::chrono_literals;
    test::WindowsViews samples;
    if (!samples.advance() || !samples.advance())
        return false;
    ContributorView view;
    std::optional<Milliseconds> hover;
    const auto show = [&](TimeRange selection) {
        ImGui::NewFrame();
        ImGui::SetNextWindowSize({714, 420});
        ImGui::Begin("Cycle selection");
        ImGui::LogToBuffer();
        (void)view.draw(samples.work, samples.hardware, samples.end, selection, {0ms, 200ms}, 150ms, Resource::cpu,
                        false, hover, {}, 0, 1);
        std::string result{ImGui::GetCurrentContext()->LogBuffer.c_str()};
        ImGui::LogFinish();
        ImGui::End();
        ImGui::Render();
        return result;
    };
    const TimeRange point{150ms, 150ms};
    show(point);
    const auto time = show(point);
    auto* window = ImGui::FindWindowByName("Cycle selection");
    ImGui::ActivateItemByID(window->GetID("Rank by CPU cycles"));
    show(point);
    const auto cycles = show(point);
    const auto section = show({50ms, 150ms});
    const auto full = show({0ms, 200ms});
    ImGui::ActivateItemByID(window->GetID("Rank by CPU cycles"));
    show(point);
    const auto again = show(point);
    const auto ok = time.contains("0.075 core-s") && again.contains("0.075 core-s") &&
                    cycles.contains("79.0M cycles") && !cycles.contains("Machine") &&
                    section.contains("48.0M cycles") && section.contains("Estimates") &&
                    full.contains("96.0M cycles") && !full.contains("Estimates");
    if (!ok)
        std::fprintf(stderr, "Unexpected CPU views %s / %s / %s / %s / %s\n", time.c_str(), cycles.c_str(),
                     section.c_str(), full.c_str(), again.c_str());
    return ok;
}

bool cpuJobContributors() {
    using namespace procglass;
    using namespace std::chrono_literals;
    WorkloadHistory work;
    work.beginFrame(0ms, 1s);
    const auto process = [&](const char* name, SubjectSlot parent, LaneBoundary boundary = LaneBoundary::inherited) {
        const auto slot = work.create(SubjectKind::process, parent, boundary);
        work.metadata(slot).command = name;
        work.metadata(slot).process.pid = 100 + slot;
        return slot;
    };
    const auto terminal = process("terminal", noSubject, LaneBoundary::root);
    const auto shell = process("bash", terminal, LaneBoundary::processGroup);
    const auto cmake = process("cmake", shell);
    const auto ninja = process("ninja", cmake);
    const auto compiler = process("clang++", ninja);
    const auto job = work.metadata(shell).ref;
    // The competing job beats every individual worker. Only the job total wins.
    const auto sample = [&](double root, double build, double driver, double worker) {
        work.coverage().processScan = true;
        work.record({terminal, .75});
        work.record({compiler, worker, noReading, noReading, 512});
        work.record({ninja, driver});
        work.record({cmake, build});
        work.record({shell, root});
    };
    sample(.125, .125, .25, .5);
    work.beginFrame(1s, 2s);
    sample(.0, noReading, .5, .5); // Earlier subject wins the tie despite reverse scan order.
    work.beginFrame(2s, 3s);
    sample(1, .0, .0, .0);

    HoverContributors ranking;
    const ContributorScope cpu{Resource::cpu};
    const auto root = contributorTooltip(work, ranking, cpu, 2500ms);
    const auto tie = contributorTooltip(work, ranking, cpu, 1500ms);
    const auto full = contributorTooltip(work, ranking, cpu, 500ms);
    if (!root.contains("bash  PID 101") || root.contains("→") || !tie.contains("bash → cmake → ninja  Job PID 101") ||
        tie.contains("clang++") || !full.contains("bash → cmake → ninja → clang++  Job PID 101   1.000 cores") ||
        full.contains("terminal"))
        return false;

    ContributorName label;
    const auto* tray = trayContributors(ranking, work, cpu, 500ms);
    if (!tray || tray->count != 2 || tray->ranked[0].subject != job || tray->ranked[0].amount != 1 ||
        label.format(work, ranking, shell) != "bash → cmake → ninja → clang++" ||
        label.format(work, ranking, terminal) != "terminal")
        return false;
    const auto member = contributorTooltip(work, ranking, {Resource::cpu, job}, 500ms);
    const auto ram = contributorTooltip(work, ranking, {Resource::memory}, 500ms);
    if (!member.contains("clang++  PID 104") || member.contains("→") || !ram.contains("bash  PID 101") ||
        ram.contains("→"))
        return false;

    work.metadata(cmake).command.assign(80, 'a');
    ranking.prepare(work, work.frame(0), cpu);
    if (label.format(work, ranking, shell) != "bash → … → ninja → clang++")
        return false;
    work.metadata(shell).command = "абвгдежзийклмнопрстуфхцчшщъьюя";
    work.metadata(compiler).command.assign(80, 'c');
    const auto clipped = label.format(work, ranking, shell);
    return clipped.starts_with("абвгдежзи… → … → c") && clipped.ends_with("c…") &&
           clipped.size() <= ContributorName::capacity;
}

bool transferContributors() {
    using namespace procglass;
    using namespace std::chrono_literals;
    WorkloadHistory work;
    work.beginFrame(100ms, 200ms);
    const auto job = work.create(SubjectKind::process, noSubject, LaneBoundary::root);
    const auto disk = work.create(SubjectKind::process, job, LaneBoundary::inherited);
    const auto net = work.create(SubjectKind::process, job, LaneBoundary::inherited);
    work.metadata(job).command = "bash";
    work.metadata(disk).command = "loader";
    work.metadata(net).command = "sender";
    work.coverage().processScan = true;
    auto& coverage = work.coverage().transfers;
    coverage.primaryDisk = 1;
    coverage.disks.set(1);
    coverage.interfaces.set(1);
    for (const auto slot : {job, disk, net})
        work.record({slot});
    work.recordTransfer({disk, 1, false, 1024, 1024});
    work.recordTransfer({net, 1, true, 1024, 4096});
    const ContributorScope block{Resource::disk}, network{.resource = Resource::network, .device = 1};
    HoverContributors ranking;
    const auto chart = contributorTooltip(work, ranking, block, 150ms);
    const auto socket = contributorTooltip(work, ranking, network, 150ms);
    if (!chart.contains("bash → loader") || !chart.contains("2.0 KiB/s") || chart.contains("sender") ||
        !socket.contains("bash → sender") || !socket.contains("5.0 KiB/s") || socket.contains("loader"))
        return false;
    ContributorName name;
    for (const auto& scope : {block, network}) {
        const auto hover = hoveredContributors(&work, scope, 150ms, {0ms, 1s}, true, ranking);
        if (!hover.highlight || hover.highlight->begin != 100ms || hover.highlight->end != 200ms ||
            hoveredContributors(&work, scope, 220ms, {0ms, 1s}, true, ranking).highlight)
            return false;
        const auto* tray = trayContributors(ranking, work, scope, 200ms);
        if (!tray || tray->count != 1 ||
            name.format(work, ranking, job) != (scope.resource == Resource::disk ? "bash → loader" : "bash → sender"))
            return false;
    }
    work.beginFrame(200ms, 300ms);
    work.coverage().processScan = true;
    work.coverage().source = WorkloadCounterSource::windows;
    if (!contributorTooltip(work, ranking, block, 250ms).contains("No process attribution for this physical disk") ||
        !contributorTooltip(work, ranking, network, 250ms).contains("No process attribution for this interface"))
        return false;
    if (trayContributors(ranking, work, network, 300ms) || trayContributors(ranking, work, block, 300ms))
        return false;
    work.beginFrame(300ms, 400ms);
    work.coverage().processScan = true;
    work.coverage().source = WorkloadCounterSource::windows;
    work.coverage().diskCharges = true;
    work.coverage().missingTaskIo = 1;
    work.record({job, 0, 0, 0});
    work.record({disk, 0, 1024, 2048});
    const auto charges = contributorTooltip(work, ranking, {.resource = Resource::disk, .device = 2}, 350ms);
    const auto detail = contributorTooltip(
        work, ranking, {.resource = Resource::disk, .lane = work.metadata(job).ref, .io = IoScope::allDisks}, 350ms);
    work.metadata(net).process.pid = 188;
    const std::array traffic{NetworkCharge{net, 1024, 4096}};
    if (!work.recordNetwork({.begin = 307ms, .end = 409ms, .measured = 2, .denied = 3, .missing = 1, .exited = 1},
                            traffic))
        return false;
    const auto all = contributorTooltip(work, ranking, network, 402ms);
    const auto window = hoveredContributors(&work, network, 402ms, {0ms, 1s}, true, ranking);
    if (!all.contains("No process attribution for this interface") || !all.contains("All interfaces") ||
        !all.contains("includes loopback") || !all.contains("bash → sender") ||
        !all.contains("2 measured · 3 denied · 1 missing") || !all.contains("1 read after exit") ||
        !all.contains("Partial process coverage") || !all.contains("PID 188 · received 1.0 KiB/s · sent 4.0 KiB/s") ||
        !window.highlight || window.highlight->begin != 307ms || window.highlight->end != 409ms ||
        hoveredContributors(&work, network, 409ms, {0ms, 1s}, true, ranking).highlight)
        return false;
    const auto networkTip = trayCharges(ranking, work, Resource::network, 400ms);
    if (!networkTip.list || networkTip.list->count != 1 || networkTip.list->ranked[0].amount != 5120 ||
        networkTip.begin != 307ms || networkTip.end != 409ms || ranking.busiestMember(job) != net ||
        trayCharges(ranking, work, Resource::network, 650ms).list || trayContributors(ranking, work, network, 400ms))
        return false;
    const auto diskTip = trayCharges(ranking, work, Resource::disk, 400ms);
    if (!diskTip.list || diskTip.list->count != 1 || diskTip.list->ranked[0].amount != 3072 ||
        ranking.busiestMember(job) != disk || trayCharges(ranking, work, Resource::disk, 650ms).list)
        return false;
    work.beginFrame(400ms, 500ms);
    work.coverage().source = WorkloadCounterSource::windows;
    work.coverage().processScan = true;
    WorkSample sender{net, .15625}, loader{disk, .15625};
    sender.setCpuCycles(54000000);
    loader.setCpuCycles(1000000);
    work.record(sender);
    work.record(loader);
    const auto tied = contributorTooltip(work, ranking, {Resource::cpu}, 450ms);
    if (!tied.contains("tied workers") || ranking.busiestMember(job) != disk || !tied.contains("Jobs by CPU cycles") ||
        !tied.contains("bash → sender  PID 188   55.0M cycles"))
        return false;
    const ContributorScope byCycles{.resource = Resource::cpu, .cpu = CpuMetric::cycles};
    const auto* leader = trayContributors(ranking, work, byCycles, 500ms);
    if (!leader || leader->count != 1 || ranking.busiestMember(job) != net ||
        trayContributors(ranking, work, byCycles, 1600ms))
        return false;
    work.beginFrame(500ms, 600ms);
    work.coverage().source = WorkloadCounterSource::windows;
    work.coverage().processScan = true;
    sender.cpuCores = 0;
    sender.setCpuCycles(13);
    work.record(sender);
    work.record({disk, 0});
    const auto shortBurst = contributorTooltip(work, ranking, {Resource::cpu}, 550ms);
    if (!shortBurst.contains("No positive contribution") || !shortBurst.contains("Jobs by CPU cycles · partial") ||
        !shortBurst.contains("13 cycles") ||
        contributorTooltip(work, ranking, {Resource::cpu}, 350ms).contains("cycles"))
        return false;
    work.beginFrame(600ms, 1099ms);
    work.coverage().source = WorkloadCounterSource::windows;
    work.coverage().processScan = true;
    const auto solo = work.create(SubjectKind::process, noSubject, LaneBoundary::root);
    work.metadata(solo).command = "solo.exe";
    work.record({solo, 468750 / .499 / 10000000});
    work.record({disk, 312500 / .499 / 10000000});
    work.record({net, 156250 / .499 / 10000000});
    if (!contributorTooltip(work, ranking, {Resource::cpu}, 750ms).contains("Tied jobs by CPU time"))
        return false;
    return charges.contains("No process attribution for this physical disk") && charges.contains("all disks") &&
           charges.contains("bash → loader") && charges.contains("3.0 KiB/s") &&
           charges.contains("Partial process coverage") && !charges.contains("Block submissions") &&
           detail.contains("loader") && detail.contains("all disks") && !detail.contains("physical disk") &&
           !trayContributors(ranking, work, block, 400ms);
}

bool windowsGpuLabels() {
    using namespace procglass;
    using namespace std::chrono_literals;
    WorkloadHistory work;
    work.beginFrame(0ms, 1s);
    work.coverage().source = WorkloadCounterSource::windows;
    const auto job = work.create(SubjectKind::process, noSubject, LaneBoundary::root);
    work.metadata(job).command = "job.exe";
    work.record({job});
    const auto pid = work.create(SubjectKind::process, job, LaneBoundary::inherited);
    work.metadata(pid).command = "render.exe";
    work.record({pid});
    const std::array activity{DeviceClientValue{10, pid, .8}}, memory{DeviceClientValue{10, pid, 4096}};
    if (!work.recordClients(Resource::gpu, 0, 410ms, activity, true, true) ||
        !work.recordClients(Resource::vram, 0, 420ms, memory, true, true, 0, 100ms))
        return false;
    HoverContributors ranking;
    const ContributorScope gpu{.resource = Resource::gpu, .device = 0}, vram{.resource = Resource::vram, .device = 0};
    HardwareHistory hardware(8);
    if (!hardware.append({400ms, 500ms, {}}) || !hardware.append({500ms, 700ms, {}}) || !hardware.append({2s, 5s, {}}))
        return false;
    const auto agrees = [&](ContributorScope scope, Milliseconds at, bool expected) {
        const auto* pinned = selectedClients(work, scope, hardware, {at, at});
        const auto hover = hoveredContributors(&work, scope, at, {0ms, 5s}, true, ranking);
        const auto* tray = trayContributors(ranking, work, scope, at);
        return pinned == hover.device && bool(pinned) == expected && bool(tray) == expected;
    };
    if (!agrees(gpu, 405ms, false) || !agrees(gpu, 550ms, true) || !agrees(gpu, 2409ms, true) ||
        !agrees(gpu, 2410ms, false) || !agrees(vram, 619ms, true) || !agrees(vram, 620ms, false) ||
        selectedClients(work, gpu, hardware, {700ms, 700ms}) || selectedClients(work, gpu, hardware, {500ms, 600ms}) ||
        !selectedClients(work, gpu, hardware, {400ms, 500ms}))
        return false;
    const auto busy = contributorTooltip(work, ranking, gpu, 550ms);
    const auto bytes = contributorTooltip(work, ranking, vram, 550ms);
    if (!busy.contains("job.exe → render.exe") || !bytes.contains("job.exe → render.exe"))
        return false;
    if (!work.recordClients(Resource::gpu, 0, 3010ms, activity, true, true, 0, 1s, 2010ms) ||
        work.recordClients(Resource::gpu, 0, 4s, activity, true, true, 0, 1s, 3s) ||
        !work.recordClients(Resource::gpu, 0, 4010ms, {}, true, true, 0, 1s, 3010ms))
        return false;
    const auto first = hoveredContributors(&work, gpu, 2500ms, {2s, 5s}, true, ranking);
    const auto* second = selectedClients(work, gpu, hardware, {3010ms, 3010ms});
    if (!first.device || !first.highlight || first.highlight->begin != 2010ms || first.highlight->end != 3010ms ||
        first.device != selectedClients(work, gpu, hardware, {2500ms, 2500ms}) ||
        first.device != selectedClients(work, gpu, hardware, {2500ms, 2600ms}) || !second || second->count ||
        second->begin != 3010ms || selectedClients(work, gpu, hardware, {4010ms, 4010ms}) ||
        !trayContributors(ranking, work, gpu, 4500ms) || trayContributors(ranking, work, gpu, 6010ms) ||
        !contributorTooltip(work, ranking, gpu, 2500ms).contains("Engine window 2.010"))
        return false;
    auto profiled = gpu;
    profiled.gpuCounters = true;
    const auto window = contributorTooltip(work, ranking, profiled, 2500ms);
    if (!window.contains("Engine window 2.010") || !window.contains("WDDM") ||
        !window.contains("job.exe → render.exe") || window.contains("SM activity") || window.contains("DRAM BW") ||
        trayContributors(ranking, work, profiled, 3500ms, ClientMetric::memoryActivity))
        return false;
    return busy.contains("busiest engine") && busy.contains("0.410 s") && !busy.contains("SM activity") &&
           bytes.contains("dedicated bytes") && bytes.contains("render.exe") && bytes.contains("100 ms target") &&
           contributorTooltip(work, ranking, gpu, 4500ms).contains("No client observation");
}

bool gpuContributorLists() {
    using namespace procglass;
    using namespace std::chrono_literals;
    WorkloadHistory work;
    work.beginFrame(0ms, 1s);
    const auto compute = work.create(SubjectKind::process, noSubject, LaneBoundary::root);
    const auto copy = work.create(SubjectKind::process, noSubject, LaneBoundary::root);
    work.metadata(compute).command = "compute";
    work.metadata(copy).command = "copy";
    const std::array clients{DeviceClientValue{10, compute, .8, 20}, DeviceClientValue{11, copy, .2, 90}};
    if (!work.recordClients(Resource::gpu, 0, 410ms, clients, true, true) ||
        !work.recordClients(Resource::gpu, 0, 780ms, {}, false, false))
        return false;
    HoverContributors ranking;
    const ContributorScope scope{.resource = Resource::gpu, .device = 0, .gpuCounters = true};
    const auto tooltip = [&](bool counters, Milliseconds time) {
        auto current = scope;
        current.gpuCounters = counters;
        return contributorTooltip(work, ranking, current, time);
    };
    const auto both = tooltip(true, 550ms);
    const auto busy = tooltip(false, 550ms);
    const auto gap = tooltip(true, 800ms);
    const auto* execution = trayContributors(ranking, work, scope, 550ms);
    const auto* memory = trayContributors(ranking, work, scope, 550ms, ClientMetric::memoryActivity);
    return both.find("Execution") < both.find("compute") && both.find("compute") < both.find("DRAM BW") &&
           both.find("DRAM BW") < both.find("copy") && both.contains("copy") &&
           both.find("compute") == both.rfind("compute") && both.find("copy") == both.rfind("copy") &&
           busy.contains("compute") && !busy.contains("DRAM BW") && !busy.contains("copy") &&
           gap.contains("No client observation") && !gap.contains("compute") && !gap.contains("copy") && execution &&
           memory && execution->ranked[0].subject.slot == compute && memory->ranked[0].subject.slot == copy &&
           !trayContributors(ranking, work, scope, 800ms) &&
           !trayContributors(ranking, work, scope, 800ms, ClientMetric::memoryActivity);
}

bool timedContributorHover() {
    using namespace procglass;
    using namespace std::chrono_literals;
    WorkloadHistory work;
    const auto observe = [&](Microseconds time, bool available) {
        return work.recordClients(Resource::gpu, 0, time, {}, available, available);
    };
    if (!observe(101250us, true) || !observe(150100us, true) || !observe(280ms, false) || !observe(395ms, true))
        return false;
    const ContributorScope scope{.resource = Resource::gpu, .device = 0};
    const TimeRange range{120ms, 500ms};
    HoverContributors ranking;
    const auto at = [&](Milliseconds time) { return hoveredContributors(&work, scope, time, range, true, ranking); };
    const auto matches = [&](Milliseconds time, Microseconds observed, Milliseconds begin, Milliseconds end) {
        const auto result = at(time);
        return result.device && result.device->begin == observed && result.highlight &&
               result.highlight->begin == begin && result.highlight->end == end;
    };
    return !at(99ms).device && matches(130ms, 101250us, 120ms, 151ms) && matches(150ms, 101250us, 120ms, 151ms) &&
           matches(151ms, 150100us, 151ms, 280ms) && matches(250ms, 150100us, 151ms, 280ms) && at(280ms).device &&
           !at(320ms).highlight && matches(490ms, 395ms, 395ms, 500ms) &&
           !hoveredContributors(&work, scope, 490ms, range, false, ranking).highlight;
}

bool ramAndDiskHoverIntervals() {
    using namespace procglass;
    using namespace std::chrono_literals;
    WorkloadHistory work;
    work.beginFrame(1s, 4s);
    work.coverage().processScan = true;
    const auto job = work.create(SubjectKind::process, noSubject, LaneBoundary::root);
    work.record({job, noReading, 10, 5, 1024});
    work.beginFrame(4s, 7s);
    work.coverage().processScan = true;
    work.coverage().source = WorkloadCounterSource::bpf;
    work.record({job, .5});
    work.beginFrame(8s, 10s);
    work.coverage().processScan = true;
    work.record({job, noReading, noReading, noReading, 0});

    work.beginFrame(2s, 5s, SubjectKind::cgroup);
    work.coverage().groupScan = true;
    const auto unit = work.create(SubjectKind::cgroup, noSubject, LaneBoundary::unit);
    work.metadata(unit).cgroup = "/test.service";
    work.record({unit, noReading, 20, 5});
    ContributorList idleDisk;
    idleDisk.add({work.metadata(unit).ref, 0});
    work.record(DeviceContributors{Resource::disk, 1, idleDisk});
    work.beginFrame(5s, 7s, SubjectKind::cgroup);
    work.coverage().groupScan = true;
    work.record({unit, .2});
    work.beginFrame(8s, 10s, SubjectKind::cgroup);
    work.record({unit, noReading, 20, 5});

    const TimeRange view{1500ms, 12s};
    HoverContributors ranking;
    const auto at = [&](ContributorScope scope, Milliseconds time) {
        return hoveredContributors(&work, scope, time, view, true, ranking);
    };
    const auto covers = [&](ContributorScope scope, Milliseconds time, Milliseconds begin, Milliseconds end) {
        const auto reading = at(scope, time);
        return reading.highlight && reading.highlight->begin == begin && reading.highlight->end == end;
    };
    const ContributorScope ram{.resource = Resource::memory};
    const ContributorScope disk{.resource = Resource::disk};
    const ContributorScope namedDisk{.resource = Resource::disk, .device = 1};
    const ContributorScope otherDisk{.resource = Resource::disk, .device = 2};
    const ContributorScope jobDisk{.resource = Resource::disk, .lane = work.metadata(job).ref};
    return covers(ram, 3s, 1500ms, 4s) && covers(disk, 3s, 2s, 5s) && covers(jobDisk, 3s, 1500ms, 4s) &&
           covers(namedDisk, 3s, 2s, 5s) && !at(otherDisk, 3s).highlight && !at(ram, 4s).highlight &&
           !at(disk, 5s).highlight && !at(ram, 7500ms).highlight && !at(disk, 7500ms).highlight &&
           covers(ram, 9s, 8s, 10s) && !at(disk, 9s).highlight && !at(ram, 10500ms).highlight;
}

bool cpuHoverBand(procglass::WorkloadCounterSource source) {
    using namespace procglass;
    using namespace std::chrono_literals;
    HardwareHistory history(64);
    HardwareInterval interval{0s, 60s, {}};
    interval.measured[Metric::cpu] = .25;
    if (!history.append(interval))
        return false;
    WorkloadHistory work;
    const auto scan = [&](Milliseconds begin, Milliseconds end) {
        work.beginFrame(begin, end);
        work.coverage().source = source;
        work.coverage().processScan = true;
    };
    scan(29s, 36s);
    scan(36s, 40s);
    scan(43s, 46s);
    HardwareTimeline timeline;
    timeline.appearance().animateTransitions = false;
    timeline.appearance().apply(true);
    TestPainter painter;
    ChartLayer layer;
    const auto full = [&](bool retain) {
        ImGui::NewFrame();
        layer.clear();
        timeline.draw(history, 60s, {}, &work, 12., nullptr, {}, &painter, retain ? &layer : nullptr);
        ImGui::Render();
    };
    auto& io = ImGui::GetIO();
    io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
    full(false);
    full(false);
    const auto bounds = plottedRow(timeline, 0);
    const auto range = timeline.displayedRange();
    const auto xAt = [&](Milliseconds time) {
        return bounds.Min.x + bounds.GetWidth() * (time - range.begin).count() / (range.end - range.begin).count();
    };
    const auto point = [&](Milliseconds time) { return ImVec2{xAt(time), bounds.GetCenter().y}; };
    const auto band = [&](const ImDrawList& list, std::optional<TimeRange> expected) {
        ImRect actual{FLT_MAX, FLT_MAX, -FLT_MAX, -FLT_MAX};
        unsigned count = 0;
        for (const auto& v : list.VtxBuffer)
            if (v.col == timeline.appearance().palette().contributorFill) {
                actual.Add(v.pos);
                ++count;
            }
        return !expected ? count == 0
                         : count == 4 && std::abs(actual.Min.x - xAt(expected->begin)) < .01f &&
                               std::abs(actual.Max.x - xAt(expected->end)) < .01f && actual.Min.y == bounds.Min.y &&
                               actual.Max.y >= bounds.Max.y;
    };
    const auto check = [&](Milliseconds time, TimeRange expected) {
        const auto pos = point(time);
        io.AddMousePosEvent(pos.x, pos.y);
        full(false);
        const auto* window = ImGui::FindWindowByName("Hardware history");
        if (!band(*window->DrawList, expected))
            return false;
        for (int i = 0; i < 4; ++i)
            full(true);
        const auto before = ImGui::GetFrameCount();
        const auto next = point(time + 500ms);
        return layer.tooltip && band(layer.plots, expected) &&
               timeline.drawMotion(history, 60s, 12., painter, layer, &work, nullptr, next) &&
               ImGui::GetFrameCount() == before && band(layer.plots, expected) && layer.scrollBounds.z == 0;
    };
    const bool procfs = source == WorkloadCounterSource::procfs;
    if (!check(32s, {30s, 36s}) || !check(38s, {36s, 40s}) ||
        !(procfs ? check(44s, {43s, 46s}) : check(55s, {43s, 60s})))
        return false;
    const auto noBand = [&](Milliseconds time) {
        const auto pos = point(time);
        io.AddMousePosEvent(pos.x, pos.y);
        full(true);
        return band(layer.plots, {});
    };
    if (!noBand(41s) || (procfs && !noBand(55s)))
        return false;
    if (procfs) {
        work.beginFrame(47s, 50s); // Coverage is false even with stored start and end timestamps.
        if (!noBand(48s))
            return false;
    }
    work.beginFrame(53s, 53s);
    work.coverage().source = WorkloadCounterSource::missing;
    if (!noBand(55s))
        return false;
    auto preferences = timeline.settings().preferences;
    preferences.hoverContributors = 0;
    timeline.setPreferences(preferences);
    const auto disabled = point(32s);
    io.AddMousePosEvent(disabled.x, disabled.y);
    full(true);
    return !layer.tooltip && band(layer.plots, {});
}

bool retainedHover() {
    using namespace procglass;
    using namespace std::chrono_literals;
    HardwareTimeline timeline;
    timeline.appearance().animateTransitions = false;
    timeline.appearance().apply(true);
    TestPainter painter;
    ChartLayer layer;
    HardwareHistory history(64);
    WorkloadHistory work;
    CpuStackHistory stacks(64);
    auto& io = ImGui::GetIO();
    const auto full = [&](Milliseconds capture, bool retain = true) {
        ImGui::NewFrame();
        layer.clear();
        timeline.draw(history, capture, {}, &work, 12., &stacks, {}, &painter, retain ? &layer : nullptr);
        ImGui::Render();
    };
    io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
    full(50s, false);
    full(50s, false);
    const auto bounds = plottedRow(timeline, 0);
    const float x = std::floor(bounds.GetCenter().x);
    const auto range = timeline.displayedRange();
    const auto fraction = (x - bounds.Min.x) / bounds.GetWidth();
    const auto hit =
        range.begin + Milliseconds{static_cast<Milliseconds::rep>(fraction * (range.end - range.begin).count())};
    work.beginFrame(hit - 4s, hit + 40ms);
    work.beginFrame(hit + 40ms, hit + 4s);
    const auto add = [&](Milliseconds begin, Milliseconds end, double busy) {
        HardwareInterval interval{begin, end, {}};
        interval.measured[Metric::cpu] = busy;
        return history.append(interval);
    };
    if (!add(0s, hit + 12ms, .25) || !add(hit + 12ms, hit + 65ms, .75) || !add(hit + 85ms, 51s, .5))
        return false;
    io.AddMousePosEvent(x, bounds.GetCenter().y);
    const auto settle = [&](Milliseconds captured) {
        for (int i = 0; i < 4; ++i)
            full(captured);
    };
    const auto motion = [&](Milliseconds capture) {
        return timeline.drawMotion(history, capture, 12., painter, layer, &work, &stacks);
    };
    settle(50s);
    const auto initial = vertices(layer.numbers);
    const auto frame = ImGui::GetFrameCount();
    if (initial.empty() || !motion(50020ms) || ImGui::GetFrameCount() != frame || sameVertices(layer.numbers, initial))
        return false;
    const auto updated = vertices(layer.numbers), plots = vertices(layer.plots);
    full(50020ms);
    if (!sameVertices(layer.plots, plots) || !sameVertices(layer.numbers, updated))
        return false;
    // A changed contributor scan, gap, or core reading replaces only the popup's local mesh.
    // Compare with a fresh layout, then confirm the stock tooltip settles to the same position.
    const auto compareTooltip = [&](Milliseconds end, bool changed) {
        const auto revision = layer.tooltipRevision;
        const auto before = ImGui::GetFrameCount();
        if (!motion(end) || !layer.tooltip || ImGui::GetFrameCount() != before ||
            (layer.tooltipRevision != revision) != changed)
            return false;
        const auto mesh = vertices(layer.inspection);
        const auto pos = layer.tooltipOffset;
        if (mesh.empty())
            return false;
        full(end);
        if (!sameVertices(layer.inspection, mesh) || pos.x != layer.tooltipOffset.x || pos.y != layer.tooltipOffset.y)
            return false;
        for (int i = 0; i < 3; ++i)
            full(end, false);
        const auto* stock = ImGui::GetCurrentContext()->TooltipPreviousWindow;
        if (!stock || stock->Pos.x != pos.x || stock->Pos.y != pos.y)
            return false;
        settle(end);
        return true;
    };
    for (auto end : {50045ms, 50070ms, 50090ms})
        if (!compareTooltip(end, true) || !compareTooltip(end + 1ms, false))
            return false;
    work.beginFrame(hit + 4s, hit + 8s);
    if (!compareTooltip(50092ms, true))
        return false;
    auto preferences = timeline.settings().preferences;
    preferences.hoverContributors = 0;
    timeline.setPreferences(preferences);
    settle(50s);
    if (!motion(50045ms) || !motion(50070ms) || !motion(50090ms))
        return false;

    const std::uint8_t first[]{100, 50}, second[]{50, 100};
    if (!stacks.append(0s, hit + 30ms, first) || !stacks.append(hit + 30ms, hit + 60ms, second) ||
        !stacks.append(hit + 85ms, 51s, first))
        return false;
    ImGui::ActivateItemByID(ImGui::FindWindowByName("ProcGlass title bar")->GetID("Settings"));
    full(50s);
    full(50s);
    auto* dialog = ImGui::FindWindowByName("Settings###Settings dialog");
    if (!dialog || !timeline.settings().open())
        return false;
    ImGui::ActivateItemByID(ImHashStr("##Enabled", 0, dialog->GetID("Stack CPU by core")));
    full(50s);
    ImGui::ActivateItemByID(dialog->GetID("×###Close settings"));
    settle(50s);
    const auto before = painter.stacks;
    if (!timeline.settings().stackCpuByCore() || !motion(50020ms) || painter.stacks != before + 1 ||
        !compareTooltip(50035ms, true) || !compareTooltip(50045ms, false) || !compareTooltip(50065ms, true))
        return false;
    // The gap tooltip prints the exact cursor time. Its text changes on the next millisecond.
    if (!compareTooltip(50066ms, true) || !compareTooltip(50090ms, true) || !compareTooltip(50091ms, false))
        return false;

    std::array<std::uint8_t, 16> many;
    many.fill(CpuStackHistory::full);
    many[3] = CpuStackHistory::offline;
    stacks = CpuStackHistory(16);
    if (!stacks.append(0s, 51s, many))
        return false;
    settle(50s);
    const auto middle = vertices(layer.inspection);
    const auto revision = layer.tooltipRevision;
    const auto upper = ImTrunc({x, bounds.Min.y + 2});
    const auto move = [&](ImVec2 to) {
        return timeline.drawMotion(history, 50s, 12., painter, layer, &work, &stacks, to);
    };
    if (!move(upper) || layer.tooltipRevision != revision + 1 || sameVertices(layer.inspection, middle) ||
        !move({x + 1, upper.y}) || layer.tooltipRevision != revision + 1)
        return false;
    const auto upperBand = vertices(layer.inspection);
    io.AddMousePosEvent(x + 1, upper.y);
    full(50s);
    if (!sameVertices(layer.inspection, upperBand))
        return false;

    // A tall list of individually named cores still uses ImGui's clipped, auto-sized window.
    stacks = CpuStackHistory(16);
    if (!stacks.append(0s, 51s, std::span(many).first(12)))
        return false;
    const auto originalSize = io.DisplaySize;
    io.DisplaySize.y = 208;
    full(50s, false);
    const auto shortHit = ImTrunc(plottedRow(timeline, 0).GetCenter());
    io.AddMousePosEvent(shortHit.x, shortHit.y);
    settle(50s);
    const auto* clipped = ImGui::GetCurrentContext()->TooltipPreviousWindow;
    const bool native = !layer.tooltip && clipped && motion(50020ms) && !move({shortHit.x + 1, shortHit.y});
    const auto clippedPlots = vertices(layer.plots);
    full(50020ms);
    const bool matches = sameVertices(layer.plots, clippedPlots);
    io.DisplaySize = originalSize;
    full(50s);
    return native && matches;
}

bool retainedPointer() {
    using namespace procglass;
    using namespace std::chrono_literals;
    HardwareHistory history(64);
    for (int i = 0; i < 60; ++i) {
        HardwareInterval interval{i * 1s, (i + 1) * 1s, {}};
        interval.measured[Metric::cpu] = (i % 7) / 7.;
        if (!history.append(interval))
            return false;
    }
    HardwareTimeline timeline;
    timeline.appearance().animateTransitions = false;
    timeline.appearance().apply(true);
    TestPainter painter;
    WorkloadHistory* source = nullptr;
    ChartLayer layer;
    auto& io = ImGui::GetIO();
    const auto full = [&](bool retain = true) {
        ImGui::NewFrame();
        layer.clear();
        timeline.draw(history, 60s, {}, source, 12., nullptr, {}, &painter, retain ? &layer : nullptr);
        ImGui::Render();
    };
    io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
    full(false);
    full(false);
    const auto cpu = plottedRow(timeline, 0), ram = plottedRow(timeline, 1);
    auto point = ImTrunc(cpu.GetCenter());
    const auto pan = [&](ImVec2 to) {
        return timeline.drawMotion(history, 60s, 12., painter, layer, source, nullptr, to);
    };
    const auto settle = [&](ImVec2 at) {
        io.AddMousePosEvent(at.x, at.y);
        for (int i = 0; i < 4; ++i)
            full();
    };
    settle(point);
    const auto compare = [&](ImVec2 to, bool popup = true) {
        const auto frame = ImGui::GetFrameCount();
        if (!pan(to) || ImGui::GetFrameCount() != frame || bool(layer.tooltip) != popup)
            return false;
        const auto plotted = vertices(layer.plots), numbers = vertices(layer.numbers),
                   inspection = vertices(layer.inspection);
        const auto end = timeline.displayedRange().end;
        const auto pos = layer.tooltipOffset;
        io.AddMousePosEvent(to.x, to.y);
        full();
        return bool(layer.tooltip) == popup &&
               (!popup || (sameVertices(layer.inspection, inspection) && pos.x == layer.tooltipOffset.x &&
                           pos.y == layer.tooltipOffset.y)) &&
               sameVertices(layer.plots, plotted) && sameVertices(layer.numbers, numbers) &&
               timeline.displayedRange().end == end;
    };
    if (!compare({point.x - 25, point.y + 3}) || !compare(ImTrunc(ram.GetCenter())) ||
        !compare({point.x, std::ceil(cpu.Max.y)}, false) || !compare(point))
        return false;
    io.AddMouseButtonEvent(ImGuiMouseButton_Middle, true);
    full();
    ImVec2 across{point.x + 5, point.y};
    if (pan(across) || timeline.view().following())
        return false; // Leaving live adds a toolbar button.
    settle(across);
    const auto end = timeline.displayedRange().end;
    if (!compare({across.x + 33, across.y - 2}) || timeline.displayedRange().end >= end || !compare(across) ||
        timeline.displayedRange().end != end || pan({point.x, -1}))
        return false;
    // A data notification during the grab compares with the last *translated* view.
    if (!pan({across.x + 17, across.y}) || !timeline.pinUnchanged(history, 60s, {}, nullptr, nullptr))
        return false;
    HardwareInterval later{60s, 61s, {}};
    later.measured[Metric::cpu] = .5;
    if (!history.append(later) || !timeline.pinUnchanged(history, 61s, {}, nullptr, nullptr))
        return false;
    if (!pan(across) || timeline.displayedRange().end != end)
        return false;
    io.AddMouseButtonEvent(ImGuiMouseButton_Middle, false);
    full();
    if (!compare(point) || timeline.displayedRange().end != end)
        return false;

    // A selected interval keeps its summary while the hardware cursor changes rows.
    io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
    full();
    io.AddMousePosEvent(point.x + 30, point.y);
    full();
    io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
    full();
    full(false);
    const auto selected = timeline.view().selection();
    if (!selected || selected->begin >= selected->end)
        return false;
    const auto high = ImTrunc(plottedRow(timeline, 0).GetCenter());
    const auto low = ImTrunc(plottedRow(timeline, 1).GetCenter());
    settle(high);
    if (!compare(low) || !compare(high))
        return false;
    WorkloadHistory work;
    work.beginFrame(20s, 60s);
    source = &work;
    auto prefs = timeline.settings().preferences;
    prefs.hoverContributors = 0;
    timeline.setPreferences(prefs);
    settle(low);
    if (!compare(high, false) || !compare(low, false))
        return false;
    const auto remains = timeline.view().selection();
    if (!remains || remains->begin != selected->begin || remains->end != selected->end)
        return false;
    const DeviceNames devices;
    const auto publication = [&](Milliseconds capture) {
        return timeline.drawMotion(history, capture, 12., painter, layer, source, nullptr, {}, &devices);
    };
    if (!publication(61s))
        return false;
    // The catalog can change the ranked list even when the hover popup is disabled.
    work.beginFrame(60s, 64s);
    if (publication(64s))
        return false;
    settle({-FLT_MAX, -FLT_MAX});
    if (layer.tooltip || !publication(64s))
        return false;
    return !publication(400s);
}

bool retainedDetail(bool swap) {
    using namespace procglass;
    using namespace std::chrono_literals;
    HardwareTimeline timeline;
    timeline.appearance().animateTransitions = false;
    timeline.appearance().apply(true);
    WorkloadHistory work;
    HardwareHistory history(64);
    HardwareInterval machine{0s, 60s, {}};
    machine.measured[Metric::cpu] = .5;
    machine.measured[Metric::cores] = 4;
    if (swap) {
        machine.measured[Metric::swapFraction] = .25;
        machine.measured[Metric::swapUsed] = 4e6;
        machine.measured[Metric::swapTotal] = 16e6;
    }
    if (!history.append(machine))
        return false;
    SubjectSlot job = noSubject, worker = noSubject;
    for (int i = 0; i < 8; ++i) {
        if (i == 5)
            continue;
        work.beginFrame(30s + i * 4s, 34s + i * 4s);
        work.coverage().source = WorkloadCounterSource::bpf;
        work.coverage().processScan = true;
        if (!i) {
            job = work.create(SubjectKind::process, noSubject, LaneBoundary::root);
            worker = work.create(SubjectKind::process, job, LaneBoundary::inherited);
            work.metadata(job).command = "build";
            work.metadata(worker).command = "compiler";
        }
        work.record({job, .25, 3000. * i, 2000., 2.e6});
        WorkSample task{worker, double(i + 1), noReading, noReading, 1.e6 * i};
        if (swap)
            task.setSwapBytes(1024 * 1024 * (10 - i));
        work.record(task);
    }
    DeviceNames devices;
    ChartLayer layer;
    TestPainter painter;
    auto& io = ImGui::GetIO();
    const auto full = [&](bool retain = true) {
        ImGui::NewFrame();
        layer.clear();
        timeline.draw(history, 60s, devices, &work, 12., nullptr, {}, &painter, retain ? &layer : nullptr);
        ImGui::Render();
    };
    const auto settle = [&](ImVec2 xy, bool retain = true) {
        io.AddMousePosEvent(xy.x, xy.y);
        for (int i = 0; i < 4; ++i)
            full(retain);
    };
    const ImVec2 away{-FLT_MAX, -FLT_MAX};
    settle(away, false);
    auto* host = ImGui::FindWindowByName("Hardware history");
    ImGui::SetScrollY(host, 0);
    full(false);
    const auto cpu = plottedRow(timeline, 0);
    settle(ImTrunc(cpu.GetCenter()), false);
    io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
    full(false);
    io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
    settle(away, false);
    if (!timeline.view().selection())
        return false;
    ImGui::SetScrollY(host, host->ScrollMax.y);
    full(false);
    ImGuiWindow* child = nullptr;
    for (auto* window : ImGui::GetCurrentContext()->Windows)
        if (window->Active && window->ChildId == host->GetID("##Contributors"))
            child = window;
    if (!child)
        return false;
    ImGui::ActivateItemByID(ImHashStr("##lane", 0, child->GetID(int(job))));
    settle(away, false);
    if (timeline.selectedLane() != work.metadata(job).ref)
        return false;
    ImGui::SetScrollY(host, host->ScrollMax.y);
    full(false);
    const auto running = plottedRow(timeline, 0), storage = plottedRow(timeline, 1), ram = plottedRow(timeline, 2);
    const auto at = [](ImRect plot, float fraction) {
        return ImTrunc({plot.Min.x + plot.GetWidth() * fraction, plot.GetCenter().y});
    };
    settle(at(running, .12f));
    settle(at(running, .16f));
    const auto move = [&](ImVec2 point) {
        return timeline.drawMotion(history, 60s, 12., painter, layer, &work, nullptr, point);
    };
    const auto compare = [&](ImVec2 point) {
        const auto frame = ImGui::GetFrameCount();
        const auto before = painter.workloadDraws;
        FrameWork counters;
        FrameWork::current = &counters;
        const bool updated = move(point);
        FrameWork::current = nullptr;
        if (!updated || before + (swap ? 5 : 4) != painter.workloadDraws || ImGui::GetFrameCount() != frame ||
            !layer.tooltip || counters.plotScans || counters.tessellations || counters.workloadReadings)
            return false;
        const auto plots = vertices(layer.plots), numbers = vertices(layer.numbers), popup = vertices(layer.inspection);
        const auto pos = layer.tooltipOffset;
        io.AddMousePosEvent(point.x, point.y);
        full();
        return layer.tooltip && pos.x == layer.tooltipOffset.x && pos.y == layer.tooltipOffset.y &&
               sameVertices(layer.plots, plots) && sameVertices(layer.numbers, numbers) &&
               sameVertices(layer.inspection, popup);
    };
    if ((swap && !compare(at(ram, .34f))) || !compare(at(storage, .42f)) || !compare(at(running, .81f)))
        return false;
    const auto rev = layer.numberRevision();
    if (!move(at(running, .82f)) || rev != layer.numberRevision())
        return false;
    // The missing workload scan removes a coverage line, changing the window's scroll extent.
    if (move(at(running, .73f)))
        return false;
    settle(at(running, .73f));
    if (!compare(at(storage, .74f)))
        return false;
    settle(at(running, .38f));
    io.AddMouseButtonEvent(ImGuiMouseButton_Middle, true);
    full();
    const auto right = timeline.displayedRange().end;
    if (!timeline.panning() || !compare(at(running, .44f)) || timeline.displayedRange().end >= right)
        return false;
    io.AddMouseButtonEvent(ImGuiMouseButton_Middle, false);
    full();
    work.beginFrame(62s, 66s);
    const bool catalogChanged = !timeline.drawMotion(history, 66s, 12., painter, layer, &work, nullptr, {}, &devices);
    ImGui::SetScrollY(host, 0);
    settle(away, false);
    return catalogChanged;
}

ImVec2 titleButton(const procglass::HardwareTimeline& timeline, int index) {
    const auto slot = timeline.titleBar().height();
    const float right = ImGui::GetIO().DisplaySize.x - 3 * std::round(slot * 1.25f) - std::round(slot * .25f);
    return {right - (2.5f - index) * slot, slot * .5f};
}

bool titleToggles(const procglass::HardwareHistory& history) {
    using namespace procglass;
    using namespace std::chrono_literals;
    HardwareTimeline timeline;
    timeline.appearance().apply(true);
    auto& io = ImGui::GetIO();
    io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
    const auto frame = [&](Milliseconds end, double now) {
        ImGui::NewFrame();
        timeline.draw(history, end, {}, nullptr, now);
        ImGui::Render();
    };
    frame(50s, 1.);
    frame(50100ms, 1.1);
    auto* bar = ImGui::FindWindowByName("ProcGlass title bar");
    const auto follow = bar->GetID("Follow live"), edit = bar->GetID("Edit graphs");
    ImGui::ActivateItemByID(follow);
    frame(50100ms, 1.14);
    frame(55s, 6.);
    if (timeline.view().targetingLive() || timeline.view().selection() || timeline.displayedRange().end != 50040ms)
        return false;
    ImGui::ActivateItemByID(edit);
    frame(55s, 6.01);
    if (!timeline.editing())
        return false;
    ImGui::ActivateItemByID(edit);
    frame(55s, 6.02);
    if (timeline.editing() || timeline.displayedRange().end != 50040ms)
        return false;
    // Reversing the toggle during the ease back to live must freeze at the displayed time.
    ImGui::ActivateItemByID(follow);
    frame(55s, 6.03);
    if (!timeline.view().targetingLive() || !timeline.view().zooming())
        return false;
    ImGui::ActivateItemByID(follow);
    frame(55s, 6.07);
    const auto paused = timeline.displayedRange().end;
    frame(56s, 7.);
    if (paused <= 50040ms || paused >= 55s || timeline.displayedRange().end != paused)
        return false;
    io.AddKeyEvent(ImGuiKey_F10, true);
    frame(56s, 7.01);
    io.AddKeyEvent(ImGuiKey_F10, false);
    frame(56s, 7.02);
    if (ImGui::GetCurrentContext()->NavId != follow)
        return false;
    io.AddKeyEvent(ImGuiKey_Enter, true);
    frame(56s, 7.03);
    io.AddKeyEvent(ImGuiKey_Enter, false);
    frame(56s, 7.04);
    frame(57s, 8.);
    return timeline.view().following() && timeline.displayedRange().end == 57s && !timeline.view().selection();
}

bool retainedSettings() {
    using namespace procglass;
    using namespace std::chrono_literals;
    HardwareTimeline timeline;
    timeline.appearance().animateTransitions = false;
    timeline.appearance().apply(true);
    HardwareHistory history(64);
    HardwareInterval interval{0ms, 60s, {}};
    interval.measured[Metric::cpu] = .5;
    if (!history.append(interval))
        return false;
    TestPainter painter;
    ChartLayer layer;
    auto& io = ImGui::GetIO();
    io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
    const auto full = [&](Milliseconds end) {
        ImGui::NewFrame();
        layer.clear();
        timeline.draw(history, end, {}, nullptr, ImGui::GetTime(), nullptr, {}, &painter, &layer);
        ImGui::Render();
    };
    for (int i = 0; i < 4; ++i)
        full(50s);
    auto* host = ImGui::FindWindowByName("ProcGlass title bar");
    const auto gear = titleButton(timeline, 2);
    io.AddMousePosEvent(gear.x, gear.y);
    full(50s);
    if (timeline.drawMotion(history, 50050ms, ImGui::GetTime(), painter, layer))
        return false; // The delayed Settings hint still needs an ImGui frame.
    for (int i = 0; i < 45; ++i)
        full(50s);
    const auto* hint = ImGui::GetCurrentContext()->TooltipPreviousWindow;
    if (!hint || !hint->Active || !timeline.drawMotion(history, 50050ms, ImGui::GetTime(), painter, layer))
        return false;
    const auto text = vertices(*hint->DrawList);
    const auto hintedPlots = vertices(layer.plots);
    full(50050ms);
    if (!sameVertices(*hint->DrawList, text) || !sameVertices(layer.plots, hintedPlots))
        return false;
    io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
    full(50s);
    ImGui::ActivateItemByID(host->GetID("Settings"));
    for (int i = 0; i < 45; ++i)
        full(50s);
    auto* dialog = ImGui::FindWindowByName("Settings###Settings dialog");
    if (!dialog || !dialog->Active || !timeline.settings().open())
        return false;
    ImGui::ActivateItemByID(dialog->GetID("##Theme"));
    for (int i = 0; i < 10; ++i)
        full(50s);
    auto& popups = ImGui::GetCurrentContext()->OpenPopupStack;
    if (popups.Size != 2 || !popups.back().Window)
        return false;
    const auto menu = vertices(*popups.back().Window->DrawList);
    if (!timeline.drawMotion(history, 50050ms, ImGui::GetTime(), painter, layer))
        return false;
    full(50050ms);
    if (popups.Size != 2 || !sameVertices(*popups.back().Window->DrawList, menu))
        return false;
    ImGui::ActivateItemByID(ImHashStr("System", 0, popups.back().Window->GetID(0)));
    for (int i = 0; i < 25; ++i)
        full(50s);
    if (popups.Size != 1 || !timeline.settings().open())
        return false;
    const auto controls = vertices(*dialog->DrawList);
    const auto frame = ImGui::GetFrameCount();
    if (!timeline.drawMotion(history, 50125ms, ImGui::GetTime(), painter, layer) || ImGui::GetFrameCount() != frame ||
        layer.scrollBounds.z != 0)
        return false;
    const auto plots = vertices(layer.plots);
    full(50125ms);
    if (!sameVertices(layer.plots, plots) || !sameVertices(*dialog->DrawList, controls))
        return false;
    // The modal owns pointer input, even over positions where the chart underneath can be inspected.
    if (timeline.drawMotion(history, 50125ms, ImGui::GetTime(), painter, layer, nullptr, nullptr, dialog->Pos))
        return false;
    ImGui::ActivateItemByID(dialog->GetID("×###Close settings"));
    for (int i = 0; i < 4; ++i)
        full(50125ms);
    return !timeline.settings().open();
}

bool retainedPublication() {
    using namespace procglass;
    using namespace std::chrono_literals;
    HardwareHistory history(64);
    HardwareTimeline timeline;
    timeline.appearance().animateTransitions = false;
    timeline.appearance().apply(true);
    TestPainter painter;
    ChartLayer layer;
    DeviceNames devices;
    devices.gpus.push_back({"A", true, "slot-0"});
    const auto full = [&](Milliseconds end, bool retain = true) {
        ImGui::NewFrame();
        layer.clear();
        timeline.draw(history, end, devices, nullptr, 12., nullptr, {}, &painter, retain ? &layer : nullptr);
        ImGui::Render();
    };
    const auto update = [&](Milliseconds end) {
        return timeline.drawMotion(history, end, 12., painter, layer, nullptr, nullptr, {}, &devices);
    };
    ImGui::GetIO().AddMousePosEvent(-FLT_MAX, -FLT_MAX);
    HardwareInterval first{0s, 30s, {}};
    first.measured[Metric::cpu] = .25;
    if (!history.append(first))
        return false;
    for (int i = 0; i < 4; ++i)
        full(30s);
    const auto old = vertices(layer.numbers);
    HardwareInterval next{30s, 31s, {}};
    next.measured[Metric::cpu] = .95;
    next.gpu.percent[0] = 87;
    if (!history.append(next))
        return false;
    history.observeVram(0, 29s, 31s, {1024, 8192}, {4096, 8192});
    const auto frame = ImGui::GetFrameCount();
    if (!update(31s) || frame != ImGui::GetFrameCount() || sameVertices(layer.numbers, old))
        return false;
    const auto plotted = vertices(layer.plots), numbers = vertices(layer.numbers);
    full(31s);
    if (!sameVertices(layer.plots, plotted) || !sameVertices(layer.numbers, numbers))
        return false;
    // A metadata-only publication can change a graph label or introduce the adapter picker.
    devices.gpus[0].label = "renamed";
    if (update(31s))
        return false;
    full(31s);
    if (!update(31s))
        return false;
    devices.gpus.push_back({"B", true, "slot-1"});
    if (update(31s))
        return false;
    full(31s);
    full(31s);
    if (!update(31s))
        return false;

    // In a compact layout the device name can overlap the chart's input rectangle.
    // Entering a truncated name hands the pointer to its ImGui tooltip. A normal gutter stays retained.
    auto& io = ImGui::GetIO();
    const auto originalSize = io.DisplaySize;
    io.DisplaySize = {395, 1000};
    devices.gpus[0].label.assign(180, 'W');
    full(31s, false);
    full(31s, false);
    const auto previous = plottedRow(timeline, 1), gpu = plottedRow(timeline, 2);
    const float x = gpu.Min.x + 5;
    io.AddMousePosEvent(x, gpu.GetCenter().y);
    for (int i = 0; i < 4; ++i)
        full(31s);
    const auto move = [&](float y) {
        return timeline.drawMotion(history, 31s, 12., painter, layer, nullptr, nullptr, ImVec2{x, y});
    };
    bool sawHint = false, sawGutter = false;
    for (float y = std::ceil(previous.Max.y); y < gpu.Min.y; ++y) {
        if (move(y)) {
            sawGutter = true;
            continue;
        }
        io.AddMousePosEvent(x, y);
        full(31s);
        full(31s);
        sawHint = ImGui::GetCurrentContext()->TooltipPreviousWindow && !move(gpu.GetCenter().y);
        break;
    }
    io.DisplaySize = originalSize;
    io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
    full(31s);
    return sawHint && sawGutter;
}

bool liveObservationCrossing() {
    using namespace procglass;
    using namespace std::chrono_literals;
    HardwareHistory history(64);
    DeviceNames devices;
    devices.gpus.push_back({"Fixture GPU", true});
    for (int i = 0; i < 52; ++i) {
        HardwareInterval interval{i * 1s, (i + 1) * 1s, {}};
        interval.measured[Metric::cpu] = i * .01;
        if (!history.append(interval))
            return false;
        const VramReading v{static_cast<std::uint64_t>(1 + i % 3) << 30, 8ull << 30};
        history.observeVram(0, i * 1s + 55ms, (i + 1) * 1s + 55ms, v, v);
    }
    HardwareTimeline timeline;
    timeline.appearance().apply(true);
    ChartLayer layer;
    TestPainter painter;
    ImGui::GetIO().AddMousePosEvent(-FLT_MAX, -FLT_MAX);
    const auto full = [&](Milliseconds captured, double now) {
        ImGui::NewFrame();
        layer.clear();
        timeline.draw(history, captured, devices, nullptr, now, nullptr, {}, &painter, &layer);
        ImGui::Render();
    };
    for (int i = 0; i < 3; ++i)
        full(50s, 8.);
    full(50100ms, 8.1);
    const auto motion = [&](double now, bool expectReuse, bool samePublication = true) {
        FrameWork work{};
        ScrollDamage damage;
        FrameWork::current = &work;
        const bool ok = timeline.drawMotion(history, 50100ms, now, painter, layer, nullptr, nullptr, {}, nullptr,
                                            samePublication, &damage);
        FrameWork::current = nullptr;
        const ImRect bounds(layer.scrollBounds);
        for (const auto& vertex : layer.plots.VtxBuffer)
            if (vertex.pos.y < ImGui::GetIO().DisplaySize.y && !bounds.Contains(vertex.pos))
                return false;
        return ok && (work.rowReuses > 0) == expectReuse && (damage.count != 0) == expectReuse && bounds.Min.x > 0 &&
               bounds.Max.x < ImGui::GetIO().DisplaySize.x;
    };
    if (!motion(8.13, false) || !motion(8.14, true))
        return false;
    const auto original = vertices(layer.numbers);
    if (!motion(8.155, false) || !motion(8.16, false) || sameVertices(layer.numbers, original) || !motion(8.17, true))
        return false;
    if (!motion(8.17, false, false))
        return false;
    const auto numbers = vertices(layer.numbers), plots = vertices(layer.plots);
    full(50100ms, 8.17);
    return layer.scrollBounds.z == 0 && sameVertices(layer.numbers, numbers) && sameVertices(layer.plots, plots);
}

bool retainedOverview(const procglass::HardwareHistory& history) {
    using namespace procglass;
    using namespace std::chrono_literals;
    TestPainter painter;
    HardwareTimeline timeline;
    timeline.appearance().apply(true);
    ChartLayer layer;
    auto& io = ImGui::GetIO();
    io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
    const auto full = [&](Milliseconds capture, double now) {
        ImGui::NewFrame();
        layer.clear();
        timeline.draw(history, capture, {}, nullptr, now, nullptr, {}, &painter, &layer);
        ImGui::Render();
    };
    for (int i = 0; i < 3; ++i)
        full(50s, 8.);
    full(50100ms, 8.1);
    const auto previous = vertices(layer.numbers);
    const int frame = ImGui::GetFrameCount();
    // The last visible tick stays on screen over these two frames. Its glyphs
    // should travel the same fraction of a pixel as the 30-second plot.
    if (!timeline.drawMotion(history, 50100ms, 8.13, painter, layer) || layer.plots.VtxBuffer.empty())
        return false;
    const auto tick = layer.plots.VtxBuffer.back();
    if (previous.empty() || !timeline.drawMotion(history, 50100ms, 8.14, painter, layer) ||
        timeline.displayedRange().end != 50040ms || ImGui::GetFrameCount() != frame ||
        sameVertices(layer.numbers, previous))
        return false;
    const auto next = layer.plots.VtxBuffer.back();
    const float travel = painter.plotWidth * 10 / 30000;
    if (travel <= 0 || travel >= 1 || tick.col != ImGui::GetColorU32(ImGuiCol_TextDisabled) ||
        tick.pos.y != next.pos.y || std::abs(tick.pos.x - next.pos.x - travel) > .001f)
        return false;
    const auto numbers = vertices(layer.numbers), plots = vertices(layer.plots);
    auto* data = ImGui::GetDrawData();
    const auto lists = data->CmdListsCount, total = data->TotalVtxCount;
    layer.appendTo(*data);
    if (data->CmdListsCount != lists + 2 ||
        data->TotalVtxCount != total + layer.numbers.VtxBuffer.Size + layer.plots.VtxBuffer.Size)
        return false;
    layer.detachFrom(*data);
    if (data->CmdListsCount != lists || data->TotalVtxCount != total)
        return false;
    full(50100ms, 8.14);
    if (!sameVertices(layer.numbers, numbers) || !sameVertices(layer.plots, plots))
        return false;
    // Keyboard focus shows the navigation hints even with the pointer outside the plot.
    // It must not synthesize a pointer hit or invalidate every subsequent animation frame.
    const auto flags = io.ConfigFlags;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    full(50100ms, 8.15);
    io.AddKeyEvent(ImGuiKey_F6, true);
    full(50100ms, 8.16);
    io.AddKeyEvent(ImGuiKey_F6, false);
    full(50100ms, 8.17);
    full(50100ms, 8.18);
    const bool retained = timeline.plotFocused() && timeline.drawMotion(history, 50100ms, 8.19, painter, layer);
    io.ConfigFlags = flags;
    return retained;
}

bool independentPeakBudgets() {
    using namespace procglass;
    using namespace std::chrono_literals;
    ChartPeaks busy, thermal;
    busy.add({1s, .9, .9});
    busy.add({2s, .8, .8});
    busy.add({3s, .7, .7});
    thermal.add({4s, 72, 72});
    thermal.add({5s, 66, 66});
    thermal.add({6s, 54, 54});
    ChartPeaks bandwidth;
    bandwidth.add({1s, .1, .1});
    bandwidth.add({4s, .2, .2});
    bandwidth.add({5s, .3, .3});
    const std::array counters{PeakSeries{busy, "Execution", Unit::percent, 1, 0, 0, 100},
                              PeakSeries{bandwidth, "DRAM BW", Unit::percent, 1, 0, 0, 100, true},
                              PeakSeries{thermal, "Temp", Unit::celsius, 120, 0, 0, 100}};
    const std::array series{PeakSeries{busy, "Busy", Unit::percent, 1, 0, 0, 100},
                            PeakSeries{thermal, "Temp", Unit::celsius, 120, 0, 0, 100}};
    for (unsigned chart = 0; chart <= 3; ++chart)
        for (unsigned temperature = 0; temperature <= 3; ++temperature) {
            const auto gpu = rankPeakLabels(counters, {chart, temperature});
            if (gpu.count != 2 * chart + temperature)
                return false;
            for (unsigned i = 0; i < chart; ++i)
                if (gpu.peaks[2 * i].series != 0 || gpu.peaks[2 * i].time != busy.entries()[i].time ||
                    gpu.peaks[2 * i + 1].series != 1 || gpu.peaks[2 * i + 1].time != bandwidth.entries()[i].time)
                    return false;
            for (unsigned i = 0; i < temperature; ++i)
                if (gpu.peaks[2 * chart + i].series != 2 || gpu.peaks[2 * chart + i].time != thermal.entries()[i].time)
                    return false;
            const auto ranked = rankPeakLabels(series, {chart, temperature});
            const auto peaks = ranked.entries();
            if (peaks.size() != chart + temperature ||
                !std::ranges::all_of(peaks.first(chart), [](const auto& p) { return p.series == 0; }) ||
                !std::ranges::all_of(peaks.last(temperature), [](const auto& p) { return p.series == 1; }))
                return false;
            if (temperature && (peaks[chart].time != 4s || peaks[chart].value != 72))
                return false;
        }
    return true;
}

int main() {
    if (!independentPeakBudgets())
        return 1;
    using namespace std::chrono_literals;
    ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.DisplaySize = {640, 580};
    io.IniFilename = nullptr;
    io.DeltaTime = 1.0f / 60;
    unsigned char* pixels = nullptr;
    int width{}, height{};
    io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
    procglass::HardwareHistory history(300);
    for (int i = 0; i < 60; ++i) {
        procglass::HardwareInterval item{i * 1s, (i + 1) * 1s, {}};
        item.measured[procglass::Metric::cpu] = i / 60.0;
        if (i != 40 && !history.append(item))
            return 1;
    }
    if (!middlePan(history, false) || !middlePan(history, true))
        return 1;
    auto timelineOwner = std::make_unique<procglass::HardwareTimeline>();
    auto& timeline = *timelineOwner;
    timeline.appearance().animateTransitions = false;
    timeline.appearance().apply(true);
    auto frame = [&](procglass::Milliseconds end) {
        ImGui::NewFrame();
        timeline.draw(history, end, {});
        ImGui::Render();
    };
    frame(60s);
    frame(60s);
    const auto plotY = plottedRow(timeline, 0).GetCenter().y;
    io.AddMousePosEvent(210, plotY);
    frame(60s);
    frame(60s);
    io.AddMouseButtonEvent(0, true);
    frame(60s);
    const auto pin = timeline.view().selection();
    if (!pin || pin->begin != pin->end || pin->begin < 30s) {
        std::fputs("Pressing the plot did not pin the observed instant\n", stderr);
        return 1;
    }
    io.AddMousePosEvent(390, plotY);
    frame(61s);
    io.AddMouseButtonEvent(0, false);
    frame(62s);
    const auto range = timeline.view().selection();
    if (!range || range->begin != pin->begin || range->end <= range->begin ||
        timeline.view().visibleRange(62s, 0ms).end != 60s)
        return 1;
    // Select the memory heading. The range is independent of the resource in focus.
    io.AddMousePosEvent(210, plottedRow(timeline, 1).Min.y - 2);
    frame(63s);
    io.AddMouseButtonEvent(0, true);
    frame(63s);
    io.AddMouseButtonEvent(0, false);
    frame(63s);
    if (timeline.focus() != procglass::Resource::memory || timeline.view().selection()->begin != range->begin ||
        timeline.view().selection()->end != range->end)
        return 1;
    frame(400s);
    const auto expired = timeline.view().selection();
    if (!expired || expired->end != range->end || expired->end >= 100s)
        return 1;
    // A release can be delivered on the following tick while the initial viewport is only partly filled.
    auto startupOwner = std::make_unique<procglass::HardwareTimeline>();
    auto& startup = *startupOwner;
    startup.appearance().apply(true);
    auto earlyFrame = [&](procglass::Milliseconds end) {
        ImGui::NewFrame();
        startup.draw(history, end, {});
        ImGui::Render();
    };
    earlyFrame(15s);
    earlyFrame(15s);
    const auto earlyY = plottedRow(startup, 0).GetCenter().y;
    io.AddMousePosEvent(500, earlyY);
    earlyFrame(15s);
    io.AddMouseButtonEvent(0, true);
    earlyFrame(15s);
    io.AddMousePosEvent(560, earlyY);
    earlyFrame(15s);
    const auto beforeRelease = startup.view().selection();
    io.AddMouseButtonEvent(0, false);
    earlyFrame(16s);
    const auto afterRelease = startup.view().selection();
    if (!beforeRelease || !afterRelease || beforeRelease->end != afterRelease->end ||
        startup.view().visibleRange(16s, 0ms).end != 15s)
        return 1;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    auto keyboardOwner = std::make_unique<procglass::HardwareTimeline>();
    auto& keyboard = *keyboardOwner;
    keyboard.appearance().animateTransitions = false;
    auto nextFrame = [&] {
        ImGui::NewFrame();
        keyboard.draw(history, 60s, {});
        ImGui::Render();
    };
    nextFrame();
    auto key = [&](ImGuiKey code) {
        io.AddKeyEvent(code, true);
        nextFrame();
        io.AddKeyEvent(code, false);
        nextFrame();
        nextFrame();
    };
    key(ImGuiKey_F6);
    if (!keyboard.plotFocused()) {
        std::fputs("F6 did not focus the timeline\n", stderr);
        return 1;
    }
    key(ImGuiKey_Space);
    const auto anchor = keyboard.view().selection();
    if (!anchor || anchor->begin != 59999ms || anchor->end != anchor->begin)
        return 1;
    io.AddKeyEvent(ImGuiMod_Shift, true);
    nextFrame();
    key(ImGuiKey_LeftArrow);
    io.AddKeyEvent(ImGuiMod_Shift, false);
    nextFrame();
    auto expanded = keyboard.view().selection();
    if (!expanded || expanded->begin != anchor->begin - 1s || expanded->end != anchor->end || !keyboard.plotFocused()) {
        std::fputs("Keyboard range or focus was lost\n", stderr);
        return 1;
    }
    key(ImGuiKey_DownArrow);
    key(ImGuiKey_Z);
    if (keyboard.focus() != procglass::Resource::memory || keyboard.view().duration() != 5min ||
        keyboard.view().selection()->begin != expanded->begin)
        return 1;
    io.AddKeyEvent(ImGuiMod_Ctrl, true);
    nextFrame();
    key(ImGuiKey_T);
    io.AddKeyEvent(ImGuiMod_Ctrl, false);
    nextFrame();
    if (keyboard.appearance().choice() != procglass::ThemeChoice::light || !keyboard.plotFocused() ||
        keyboard.view().selection()->end != expanded->end)
        return 1;
    key(ImGuiKey_Space);
    if (keyboard.view().selection())
        return 1;
    keyboard.appearance().animateTransitions = true;
    const auto motionFrame = [&](double now) {
        keyboard.appearance().apply(false, now);
        ImGui::NewFrame();
        keyboard.draw(history, 60s, {}, nullptr, now);
        ImGui::Render();
    };
    const auto gear = titleButton(keyboard, 2);
    io.AddMousePosEvent(gear.x, gear.y);
    motionFrame(2);
    io.AddMouseButtonEvent(0, true);
    motionFrame(2.01);
    io.AddMouseButtonEvent(0, false);
    motionFrame(2.02);
    motionFrame(2.07);
    const auto opening = keyboard.settings().opacity();
    if (!keyboard.settings().open() || opening <= 0 || opening >= 1)
        return 1;
    io.AddKeyEvent(ImGuiKey_Escape, true);
    motionFrame(2.08);
    io.AddKeyEvent(ImGuiKey_Escape, false);
    motionFrame(2.11);
    if (!keyboard.settings().moving() || keyboard.settings().opacity() >= opening)
        return 1;
    keyboard.appearance().animateTransitions = false;
    motionFrame(2.12);
    if (keyboard.animating() || keyboard.settings().open() || keyboard.settings().opacity() != 0)
        return 1;
    motionFrame(2.13);
    if (!keyboard.settings().buttonFocused())
        return 1;
    auto liveOwner = std::make_unique<procglass::HardwareTimeline>();
    auto& live = *liveOwner;
    auto liveFrame = [&](procglass::Milliseconds captured, double now) {
        ImGui::NewFrame();
        live.draw(history, captured, {}, nullptr, now);
        ImGui::Render();
    };
    io.AddKeyEvent(ImGuiKey_F6, true);
    liveFrame(50s, 8);
    io.AddKeyEvent(ImGuiKey_F6, false);
    liveFrame(50100ms, 8.1);
    liveFrame(50100ms, 8.14);
    if (live.displayedRange().end != 50040ms || !live.animating())
        return 1;
    io.AddKeyEvent(ImGuiKey_Space, true);
    liveFrame(50100ms, 8.15);
    io.AddKeyEvent(ImGuiKey_Space, false);
    liveFrame(50200ms, 8.2);
    const auto frozen = live.view().selection();
    if (!frozen || frozen->begin != 50049ms || live.displayedRange().end != 50050ms)
        return 1;
    for (auto ui : {75, 100, 200})
        for (auto font : {75, 100, 200})
            if (!closeSettingsAtScale(ui, font)) {
                std::fprintf(stderr, "Settings header close failed at %d%% UI and %d%% font\n", ui, font);
                return 1;
            }
    if (!stableChartReadouts(610, 100, 100) || !stableChartReadouts(300, 75, 150) || !stableChartReadouts(340, 175, 75))
        return 1;
    io.DisplaySize = {1100, 800};
    if (!titleToggles(history)) {
        std::fputs("Title-bar editing or live pause/resume failed\n", stderr);
        return 1;
    }
    if (!wideChartInput(history, false) || !wideChartInput(history, true) || !stableChartReadouts(1050, 100, 100)) {
        std::fputs("Wide chart anchors or time selection moved outside the plot\n", stderr);
        return 1;
    }
    if (!toggleTrayGraph(history, {1100, 800}) || !toggleTrayGraph(history, {420, 800})) {
        std::fputs("The chart tray toggle failed in the wide or compact layout\n", stderr);
        return 1;
    }
    if (!editGraphRows(history)) {
        std::fputs("Edit-mode reorder, cancellation, removal or empty picker failed\n", stderr);
        return 1;
    }
    if (!graphEditTransitions(history, false) || !graphEditTransitions(history, true)) {
        std::fputs("Edit-mode gutters or graph insertion/removal ignored the motion setting\n", stderr);
        return 1;
    }
    if (!graphDragMotion(history, false) || !graphDragMotion(history, true)) {
        std::fputs("Graph drag lost pointer alignment or failed to settle with the selected motion setting\n", stderr);
        return 1;
    }
    ImGui::DestroyContext();
    ImGui::CreateContext();
    auto& motionIo = ImGui::GetIO();
    motionIo.DisplaySize = {1100, 800};
    motionIo.IniFilename = nullptr;
    motionIo.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
    const bool peaksMatch = cachedChartGlyphs() && cachedPeakLabels();
    const bool retained = retainedOverview(history) && liveObservationCrossing();
    const bool hoverMatches = retainedHover();
    const bool cpuJobs = cpuJobContributors() && windowsCycleSelection();
    const bool hoverBands = transferContributors() && windowsGpuLabels() && gpuContributorLists() &&
                            timedContributorHover() && ramAndDiskHoverIntervals() &&
                            cpuHoverBand(procglass::WorkloadCounterSource::bpf) &&
                            cpuHoverBand(procglass::WorkloadCounterSource::procfs);
    const bool pointerMatches = retainedPointer();
    const bool detailMatches = retainedDetail(false) && retainedDetail(true);
    const bool modalMatches = retainedSettings();
    const bool published = retainedPublication();
    const bool observationsStable = pinnedObservations();
    if (!swapInspection())
        return 1;
    const bool gpuWindows = gpuInspectionWindows();
    const bool warmed = warmedWindowsTimeline();
    ImGui::DestroyContext();
    if (!warmed)
        return 1;
    if (!gpuWindows) {
        std::fputs("GPU inspection lost the separate busy and counter windows or reused a stale range\n", stderr);
        return 1;
    }
    if (!peaksMatch) {
        std::fputs("Cached peak annotations differ from fresh labels or repeat preparation\n", stderr);
        return 1;
    }
    if (!modalMatches) {
        std::fputs("Settled Settings dialog diverged from a fresh chart frame\n", stderr);
        return 1;
    }
    if (!detailMatches) {
        std::fputs("Expanded workload charts diverged from a fresh inspection frame\n", stderr);
        return 1;
    }
    if (!published) {
        std::fputs("A newly published reading or device layout was stale\n", stderr);
        return 1;
    }
    if (!pointerMatches) {
        std::fputs("Retained mouse input diverged from a fresh chart or tooltip\n", stderr);
        return 1;
    }
    if (!hoverMatches) {
        std::fputs("Retained hover diverged from the inspected reading or contributor scan\n", stderr);
        return 1;
    }
    if (!cpuJobs) {
        std::fputs("CPU tooltips lost the job total or busiest process ancestry\n", stderr);
        return 1;
    }
    if (!hoverBands) {
        std::fputs("Contributor hover band spans the wrong observation or viewport bounds\n", stderr);
        return 1;
    }
    if (!observationsStable) {
        std::fputs("Pinned view missed a visible change or rejected a stable interval\n", stderr);
        return 1;
    }
    if (!retained) {
        std::fputs("Retained viewport or readout disagrees with a fresh layout\n", stderr);
        return 1;
    }
    return 0;
}
