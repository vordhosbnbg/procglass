#include "app/ChartReadouts.hpp"
#include "app/HardwareTimeline.hpp"

#include <imgui.h>
#include <imgui_internal.h>

#include <chrono>
#include <cstdio>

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
        const auto r = draw->VtxBuffer[start].pos, w = draw->VtxBuffer[next].pos;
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

bool closeSettingsAtScale(int uiScale, int fontScale) {
    procglass::SettingsDialog dialog;
    procglass::Appearance appearance;
    appearance.animateTransitions = false;
    appearance.setScales(uiScale, fontScale);
    appearance.apply(true);
    auto& io = ImGui::GetIO();
    auto frame = [&](bool open = false) {
        ImGui::NewFrame();
        ImGui::Begin("Settings test host");
        if (open)
            ImGui::OpenPopup("Settings###Settings dialog");
        dialog.draw(ImGui::GetCursorScreenPos(), appearance, ImGui::GetTime());
        ImGui::Dummy({0, 0});
        ImGui::End();
        ImGui::Render();
    };
    frame(true);
    frame();
    frame();
    const auto* popup = ImGui::FindWindowByName("Settings###Settings dialog");
    if (!popup || !dialog.open())
        return false;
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

bool middlePan(const procglass::HardwareHistory& history, bool animate) {
    using namespace std::chrono_literals;
    procglass::HardwareTimeline timeline;
    timeline.appearance().animateTransitions = animate;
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
    move(210, 70);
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
    move(330, 70);
    const auto first = timeline.displayedRange().end;
    move(270, 70);
    const auto second = timeline.displayedRange().end;
    if (first >= second || std::abs((100s - first - 2 * (100s - second)).count()) > 1)
        return false;
    move(310, 570);
    button(ImGuiMouseButton_Middle, false);
    const auto stopped = timeline.displayedRange().end;
    move(200, 70);
    if (stopped >= second || timeline.displayedRange().end != stopped)
        return false;
    button(ImGuiMouseButton_Middle, true);
    timeline.cancelDrag();
    move(320, 70);
    button(ImGuiMouseButton_Middle, false);
    const auto selection = timeline.view().selection();
    return timeline.displayedRange().end == stopped && selection && selection->begin == pin->begin &&
           selection->end == pin->end;
}

int main() {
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
    procglass::HardwareTimeline timeline;
    timeline.appearance().animateTransitions = false;
    auto frame = [&](procglass::Milliseconds end) {
        ImGui::NewFrame();
        timeline.draw(history, end, {});
        ImGui::Render();
    };
    io.AddMousePosEvent(210, 70);
    frame(60s);
    frame(60s);
    io.AddMouseButtonEvent(0, true);
    frame(60s);
    const auto pin = timeline.view().selection();
    if (!pin || pin->begin != pin->end || pin->begin < 30s) {
        std::fputs("Pressing the plot did not pin the observed instant\n", stderr);
        return 1;
    }
    io.AddMousePosEvent(390, 70);
    frame(61s);
    io.AddMouseButtonEvent(0, false);
    frame(62s);
    const auto range = timeline.view().selection();
    if (!range || range->begin != pin->begin || range->end <= range->begin ||
        timeline.view().visibleRange(62s, 0ms).end != 60s)
        return 1;
    // Select the memory heading. The range is independent of the resource in focus.
    io.AddMousePosEvent(210, 115);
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
    procglass::HardwareTimeline startup;
    auto earlyFrame = [&](procglass::Milliseconds end) {
        ImGui::NewFrame();
        startup.draw(history, end, {});
        ImGui::Render();
    };
    io.AddMousePosEvent(500, 70);
    earlyFrame(15s);
    io.AddMouseButtonEvent(0, true);
    earlyFrame(15s);
    io.AddMousePosEvent(560, 70);
    earlyFrame(15s);
    const auto beforeRelease = startup.view().selection();
    io.AddMouseButtonEvent(0, false);
    earlyFrame(16s);
    const auto afterRelease = startup.view().selection();
    if (!beforeRelease || !afterRelease || beforeRelease->end != afterRelease->end ||
        startup.view().visibleRange(16s, 0ms).end != 15s)
        return 1;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    procglass::HardwareTimeline keyboard;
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
    io.AddMousePosEvent(619, 17);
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
    procglass::HardwareTimeline live;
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
    for (auto ui : {75, 200})
        for (auto font : {75, 200})
            if (!closeSettingsAtScale(ui, font)) {
                std::fprintf(stderr, "Settings header close failed at %d%% UI and %d%% font\n", ui, font);
                return 1;
            }
    if (!stableChartReadouts(610, 100, 100) || !stableChartReadouts(300, 75, 150) || !stableChartReadouts(340, 175, 75))
        return 1;
    ImGui::DestroyContext();
    return 0;
}
