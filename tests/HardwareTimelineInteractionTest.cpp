#include "app/HardwareTimeline.hpp"

#include <imgui.h>

#include <chrono>
#include <cstdio>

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
    procglass::HardwareTimeline timeline;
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
    ImGui::DestroyContext();
    return 0;
}
