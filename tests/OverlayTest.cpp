#include "app/ChartPipeline.hpp"
#include "app/VulkanGrid.hpp"
#include "app/VulkanMarks.hpp"
#include "app/VulkanUi.hpp"
#include <cmath>
#include <cstring>
#include <imgui_internal.h>

namespace procglass {
// Exercise the real slot cache and indirect parameters without a graphics device.
bool DeviceBuffer::create(VkDevice, const VkPhysicalDeviceMemoryProperties&, VkDeviceSize, VkBufferUsageFlags,
                          VkMemoryPropertyFlags) {
    handle = reinterpret_cast<VkBuffer>(1);
    return true;
}
void DeviceBuffer::destroy(VkDevice) {}
VkCommandBuffer chartCommand(const ImDrawCmd&) {
    return {};
}
} // namespace procglass

namespace {
using namespace procglass;
unsigned writes{};
void VKAPI_CALL recordWrite(VkCommandBuffer, VkBuffer, VkDeviceSize, VkDeviceSize, const void*) {
    ++writes;
}
bool matchesImGui(const DrawPlan::Params& p, ImDrawList& list, const OverlayMark& line) {
    if (p.view[12] != static_cast<unsigned>(p.draws[0].vertexOffset) + 1)
        return false;
    std::array<ImVec2, 4> stroke;
    std::memcpy(stroke.data(), p.view.data() + 4, sizeof(stroke));
    line.paint(list);
    if (list.VtxBuffer.Size != 4)
        return false;
    for (unsigned i = 0; i < 4; ++i) {
        const auto center = stroke[i / 2], normal = stroke[2 + i / 2];
        const float side = i % 2 ? -1 : 1;
        const auto actual = list.VtxBuffer[i].pos;
        if (std::abs(center.x + side * normal.x - actual.x) > .0001f ||
            std::abs(center.y + side * normal.y - actual.y) > .0001f)
            return false;
    }
    return true;
}

bool textureRetirement() {
    ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.DisplaySize = {640, 480};
    io.IniFilename = nullptr;
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
    const auto frame = [] {
        ImGui::NewFrame();
        ImGui::Render();
        return VulkanUi::retiringTextures(*ImGui::GetDrawData());
    };
    bool ok = !frame();
    auto* old = io.Fonts->TexData;
    old->SetTexID(1);
    old->SetStatus(ImTextureStatus_OK);
    // Force atlas growth after the first texture has reached the backend.
    io.Fonts->AddCustomRect(old->Width + 1, 16);
    ok &= io.Fonts->TexData != old;
    for (int age = 1; age <= 3; ++age)
        ok &= frame() && old->Status == ImTextureStatus_WantDestroy && old->UnusedFrames == age;
    old->SetTexID(ImTextureID_Invalid);
    old->SetStatus(ImTextureStatus_Destroyed);
    ok &= VulkanUi::retiringTextures(*ImGui::GetDrawData()) && !frame();
    ImGui::DestroyContext();
    return ok;
}

bool gridReplay() {
    VulkanGrid grid;
    DrawPlan plan;
    ImDrawData data;
    data.DisplaySize = {640, 480};
    data.FramebufferScale = {2, 2};
    ImDrawList list(ImGui::GetDrawListSharedData());
    GridStyle style{{16, 20.5f}, {420, 120}, 100, IM_COL32_WHITE, IM_COL32_BLACK};
    const auto frame = [&](bool split) {
        grid.beginFrame(split);
        plan.begin(data);
        list._ResetForNewFrame();
        list.PushTexture(ImGui::GetIO().Fonts->TexRef);
        list.PushClipRect({0, 0}, data.DisplaySize);
        if (!grid.queue({}, {}, 0, list, style, {Milliseconds{0}, Milliseconds{30000}}))
            return false;
        const auto& cmd = list.CmdBuffer.front();
        return plan.clip(cmd.ClipRect) && VulkanGrid::describe(plan, cmd) && plan.valid() && plan.params.size() == 2;
    };
    if (!frame(false) || !plan.grids.empty())
        return false;
    const auto normal = plan.params.front().draws.front().indexCount;
    if (!frame(true) || plan.grids.size() != 1 || plan.grids.front().top != 41 ||
        plan.params.front().draws.front().indexCount != normal - 6 + 4 * 6)
        return false;
    grid.upload({});
    const auto clears = plan.grids;
    if (!frame(true) || grid.needsUpload() || plan.grids != clears)
        return false;
    style.background = IM_COL32_BLACK;
    if (!frame(true) || plan.grids == clears)
        return false;
    style.background = IM_COL32(0, 0, 0, 127);
    return frame(true) && plan.grids.empty() && plan.params.front().draws.front().indexCount == normal;
}

bool textReplay() {
    VulkanMarks marks;
    DrawPlan plan;
    ImDrawData data;
    data.DisplaySize = {640, 480};
    data.FramebufferScale = {1.5f, 1.5f};
    ImDrawList list(ImGui::GetDrawListSharedData());
    OverlayMark label{OverlayMark::Kind::text, {80.75f, 32.5f}, {}, IM_COL32_WHITE, 13, ImGui::GetFont(), "5.0 s"};
    const auto frame = [&](float shiftX) {
        marks.beginFrame();
        plan.begin(data);
        list._ResetForNewFrame();
        list.PushTexture(ImGui::GetIO().Fonts->TexRef);
        list.PushClipRect({0, 0}, data.DisplaySize);
        if (!marks.queue(list, label) || !plan.clip({0, 0, 640, 480}) ||
            !VulkanMarks::describe(plan, list.CmdBuffer.front()) || !plan.valid() || plan.params.size() != 1)
            return false;
        const auto expected = plan.translation({shiftX, 0});
        return std::memcmp(plan.params.front().view.data() + 2, &expected, sizeof(expected)) == 0;
    };
    // Include the first fractional position, crossing a pixel, and stopping at a fixed anchor.
    label.motion = TextMotion::scrolling;
    if (!frame(.75f) || !marks.needsUpload())
        return false;
    marks.upload({});
    const auto bindings = plan.bindings;
    for (int step = 1; step <= 6; ++step) {
        label.origin.x -= .25f;
        if (!frame(.75f - .25f * step) || marks.needsUpload() || plan.bindings != bindings)
            return false;
    }
    label.motion = TextMotion::fixed;
    if (!frame(-1) || marks.needsUpload())
        return false;
    label.motion = TextMotion::scrolling;
    label.text = "10.0 s";
    return frame(.25f) && marks.needsUpload();
}

bool replay() {
    VulkanMarks marks;
    DrawPlan plan;
    ImDrawData data;
    data.DisplaySize = {640, 480};
    data.FramebufferScale = {1.5f, 1.5f};
    ImDrawList list(ImGui::GetDrawListSharedData());
    const ImVec4 clip{20, 20, 420, 160};
    OverlayMark line{OverlayMark::Kind::line, {410, 40}, {350, 36}, IM_COL32_WHITE};
    const char* text = "Busy 80%";
    bool textured = true;
    const auto frame = [&] {
        marks.beginFrame();
        plan.begin(data);
        list._ResetForNewFrame();
        if (!textured)
            list.Flags &= ~ImDrawListFlags_AntiAliasedLinesUseTex;
        list.PushTexture(ImGui::GetIO().Fonts->TexRef);
        list.PushClipRect({clip.x, clip.y}, {clip.z, clip.w});
        if (!marks.queue(list, {OverlayMark::Kind::dot, line.origin, {}, line.color, 2}) || !marks.queue(list, line) ||
            !marks.queue(list, {OverlayMark::Kind::text, line.end, {}, IM_COL32_WHITE, 13, ImGui::GetFont(), text}))
            return false;
        return plan.clip(clip) && VulkanMarks::describe(plan, list.CmdBuffer.front()) && plan.valid() &&
               plan.params.size() == 3;
    };
    if (!frame() || !marks.needsUpload())
        return false;
    marks.upload({});
    const auto bindings = plan.bindings;
    const auto initial = writes;
    // A clamped box keeps its left edge while its peak crosses it, including a zero-length segment.
    for (unsigned i = 1; i <= 160; ++i) {
        line.origin.x = 410.f - .5f * i;
        line.end.y = i == 120 ? 40.f : 36.f;
        if (!frame() || marks.needsUpload() || plan.bindings != bindings || !matchesImGui(plan.params[1], list, line))
            return false;
    }
    if (writes != initial || !marks.prepareFallback() || !marks.needsUpload())
        return false;
    marks.upload({});
    if (writes != initial + 1 || !frame() || marks.needsUpload() || plan.params[1].view[12])
        return false;
    text = "Busy 34%";
    if (!frame() || !marks.needsUpload())
        return false;
    marks.upload({});
    line.color = IM_COL32(128, 45, 80, 255);
    line.origin.x += 3;
    if (!frame() || !marks.needsUpload() || plan.params[1].view[12])
        return false;
    marks.upload({});
    textured = false;
    if (!frame() || !marks.needsUpload())
        return false;
    marks.upload({});
    line.origin.x += 1;
    return frame() && marks.needsUpload() && !plan.params[1].view[12];
}
} // namespace

int main() {
    vkCmdUpdateBuffer = recordWrite;
    ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.DisplaySize = {640, 480};
    io.IniFilename = nullptr;
    io.Fonts->Build();
    io.Fonts->SetTexID(1);
    ImGui::GetPlatformIO().DrawCallback_ResetRenderState = [](const ImDrawList*, const ImDrawCmd*) {};
    ImGui::NewFrame();
    const auto ok = replay() && gridReplay() && textReplay();
    ImGui::EndFrame();
    ImGui::DestroyContext();
    return ok && textureRetirement() ? 0 : 1;
}
