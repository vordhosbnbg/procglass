#include "app/GraphEditor.hpp"
#include "app/IconButton.hpp"
#include <cstdio>
#include <imgui_internal.h>

namespace procglass {
namespace {
void drawGrip(ImVec2 center, float size, ImU32 color) {
    auto* draw = ImGui::GetWindowDrawList();
    const float step = size * .21f;
    for (float dx : {-.5f, .5f})
        for (int dy : {-1, 0, 1})
            draw->AddCircleFilled({center.x + dx * step, center.y + dy * step}, size * .065f, color, 10);
}
void drawMinus(ImVec2 center, float size, ImU32 color) {
    const float r = size * .23f;
    ImGui::GetWindowDrawList()->AddLine({center.x - r, center.y}, {center.x + r, center.y}, color,
                                        std::max(1.5f, size * .075f));
}
std::string_view defaultDeviceId(GraphRow row, const DeviceNames& devices) {
    if (row.resource != Resource::disk && row.resource != Resource::network)
        return {};
    const auto& catalog = row.resource == Resource::disk ? devices.disks : devices.interfaces;
    return row.slot < catalog.size() ? std::string_view(catalog[row.slot].id) : std::string_view{};
}
const char* deviceKind(DeviceKind kind) {
    switch (kind) {
    case DeviceKind::disk:
        return "Whole disk";
    case DeviceKind::partition:
        return "Partition";
    case DeviceKind::virtualDisk:
        return "Virtual disk";
    case DeviceKind::interface:
        return "Interface";
    case DeviceKind::virtualInterface:
        return "Virtual interface";
    }
    return "";
}
} // namespace
void GraphEditor::advance(bool editing, double now, bool animate) {
    controls_.approach(editing, now, animate);
    if (change_.progress.moving() && change_.progress.approach(1, now, animate) == 1)
        change_.removed.reset();
}

void GraphEditor::startChange(int index, int count, float height, double now, bool animate) {
    cancelDrag();
    change_.removed.reset();
    change_.index = index;
    change_.count = count;
    change_.previousHeight = height;
    change_.progress.snap(0);
    change_.progress.approach(1, now, animate);
}

int GraphEditor::displayRows(ResolvedGraphs& graphs) {
    const int count = static_cast<int>(graphs.count);
    if (change_.progress.moving() && change_.count != count)
        change_ = {};
    // Keep the outgoing row in a spare display slot. Tracking and preferences already use the new order.
    if (removing()) {
        graphs.rows[count] = change_.row;
        return count + 1;
    }
    return count;
}

GraphEditor::Area GraphEditor::arrange(Area area) const {
    if (!change_.progress.moving())
        return area;
    const float t = static_cast<float>(change_.progress.value());
    area.gap = change_.index;
    area.changing = removing() ? change_.count : change_.index;
    area.full = removing() ? change_.previousHeight : area.rowHeight;
    area.opening = area.full * (removing() ? 1.f - t : t);
    area.rowHeight = std::lerp(change_.previousHeight, area.rowHeight, t);
    return area;
}

float GraphEditor::top(const Area& area, int row) const {
    if (row == area.changing)
        return area.origin.y + area.gap * area.rowHeight;
    return area.origin.y + position(row) * area.rowHeight + (row >= area.gap ? area.opening : 0.f);
}

int GraphEditor::destination(int row) const {
    if (!dragging())
        return row;
    if (row == raised_)
        return target_;
    if (raised_ < row && row <= target_)
        return row - 1;
    if (target_ <= row && row < raised_)
        return row + 1;
    return row;
}

void GraphEditor::updateDrag(Area area, int count, double now, bool animate) {
    if (raised_ < 0)
        return;
    // The automatic layout can gain or lose GPU rows while a device is being discovered.
    if (count != rowCount_) {
        cancelDrag();
        return;
    }
    moving_ = false;
    if (dragging())
        followPointer(area, count);
    // Keep positions in row units so scrolling or resizing does not change the destination.
    for (int i = 0; i < count; ++i) {
        if (i == raised_ && dragging() && ImGui::IsMouseDown(ImGuiMouseButton_Left))
            continue;
        positions_[i].approach(destination(i), now, animate);
        moving_ |= positions_[i].moving();
    }
    // A same-slot release has no preference change to trigger a second layout.
    if (!moving_ && (!dragging() || (target_ == raised_ && ImGui::IsMouseReleased(ImGuiMouseButton_Left))))
        cancelDrag();
}

void GraphEditor::followPointer(Area area, int count) {
    const auto mouse = ImGui::GetMousePos();
    const auto bounds = ImGui::GetCurrentWindow()->ClipRect;
    const bool held = ImGui::IsMouseDown(ImGuiMouseButton_Left);
    if (!held && (!ImGui::IsMouseReleased(ImGuiMouseButton_Left) || !bounds.Contains(mouse))) {
        returnToOrigin();
        return;
    }
    ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
    if (!ImGui::IsMousePosValid(&mouse))
        return;
    // The pointer owns the grabbed point directly. Only the space for the row moves in whole slots.
    const float top = std::clamp((mouse.y - area.origin.y) / area.rowHeight - grip_, 0.f, float(count - 1));
    if (held)
        positions_[raised_].snap(top);
    target_ = static_cast<int>(std::round(top));
    if (!held || !bounds.Contains(mouse) || !ImGui::IsMouseDragPastThreshold(ImGuiMouseButton_Left))
        return;
    // Keep scrolling while held at the edge, including when the timeline is paused.
    if (ImGui::GetScrollMaxY() > 0) {
        const float edge = std::min(ImGui::GetFrameHeight(), bounds.GetHeight() * .25f);
        const int direction = int(mouse.y > bounds.Max.y - edge) - int(mouse.y < bounds.Min.y + edge);
        const float delta = direction * std::max(1.f, area.rowHeight * std::min(.2f, ImGui::GetIO().DeltaTime * 5));
        const auto next = std::clamp(ImGui::GetScrollY() + delta, 0.f, ImGui::GetScrollMaxY());
        moving_ = next != ImGui::GetScrollY();
        if (moving_)
            ImGui::SetScrollY(next);
    }
}

bool GraphEditor::draw(DesktopPreferences& preferences, const DeviceNames& devices, const ResolvedGraphs& resolved,
                       int& focus, Area area, bool add, double now, bool animate) {
    auto& layout = preferences.graphs;
    const auto rows = std::span(resolved.rows).first(resolved.count);
    auto editable = [&]() -> std::vector<GraphSpec>& {
        if (!layout.rows) {
            auto& specs = layout.rows.emplace();
            specs.reserve(GraphLayout::limit);
            for (const auto& row : rows) {
                const auto id = defaultDeviceId(row, devices);
                specs.push_back({row.resource, std::string(id)});
                // Default disk and interface pins use the empty key until a layout binds them by ID.
                if (!id.empty() &&
                    preferences.trayEnabled(row.resource, {}) != preferences.trayEnabled(row.resource, id))
                    preferences.toggleTray(row.resource, id);
            }
        }
        return *layout.rows;
    };
    bool changed = false;
    if (add)
        ImGui::OpenPopup("Available graphs");
    if (ImGui::BeginPopup("Available graphs")) {
        const auto choice = [&](Resource resource, std::string_view id, const char* name, const char* detail) {
            const bool present = std::ranges::any_of(rows, [&](const GraphRow& row) {
                const auto index = static_cast<std::size_t>(&row - rows.data());
                const auto existing =
                    layout.rows ? std::string_view((*layout.rows)[index].device) : defaultDeviceId(row, devices);
                return row.resource == resource && existing == id;
            });
            char label[512];
            std::snprintf(label, sizeof label, "%s   %s", name, detail);
            ImGui::PushID(static_cast<int>(resource));
            ImGui::PushID(id.empty() ? "automatic" : id.data());
            if (ImGui::Selectable(label, present, present ? ImGuiSelectableFlags_Disabled : 0)) {
                editable().push_back({resource, std::string(id)});
                changed = true;
            }
            ImGui::PopID();
            ImGui::PopID();
        };
        choice(Resource::cpu, {}, "CPU", "Machine");
        choice(Resource::memory, {}, "RAM", "Machine");
        if (devices.gpus.empty()) {
            ImGui::TextDisabled("GPU and VRAM counters unavailable");
        } else {
            for (auto resource : {Resource::gpu, Resource::vram}) {
                const bool buffers =
                    resource == Resource::vram && std::ranges::any_of(devices.gpus, [](const auto& gpu) {
                        return gpu.monitor != GpuMonitor::standard;
                    });
                ImGui::SeparatorText(buffers ? "GPU memory" : resourceLabel(resource));
                choice(resource, {}, "GPU adapter selector", "");
                for (const auto& device : devices.gpus)
                    choice(resource, device.id, device.label.c_str(),
                           buffers ? (device.monitor == GpuMonitor::standard ? "VRAM" : "System RAM") : "");
            }
        }
        for (auto resource : {Resource::disk, Resource::network}) {
            const auto& catalog = resource == Resource::disk ? devices.disks : devices.interfaces;
            if (catalog.empty())
                continue;
            ImGui::SeparatorText(resourceLabel(resource));
            for (const auto& device : catalog)
                choice(resource, device.id, device.name.c_str(), deviceKind(device.kind));
        }
        ImGui::EndPopup();
    }
    if (changed) {
        const int index = static_cast<int>(rows.size());
        startChange(index, index + 1, area.rowHeight, now, animate);
        return true;
    }
    const auto origin = area.origin;
    const auto width = area.width, rowHeight = area.rowHeight;
    const float size = ImGui::GetFrameHeight();
    const int raised = raised_;
    auto* draw = ImGui::GetWindowDrawList();
    if (transitioning()) {
        // Partial controls are visual only. Keep hit targets out of the chart as the gutters close.
        const float side = size * controls();
        for (int i = 0; i < static_cast<int>(rows.size()) + int(removing()); ++i) {
            const float amount = i == area.changing ? area.opening / area.full : 1.f;
            const float y = top(area, i) + area.height(i) * amount * .5f;
            const auto ink = ImGui::GetColorU32(ImGuiCol_Text, controls() * amount);
            drawGrip({origin.x + side * .5f, y}, side * amount, ink);
            drawMinus({origin.x + width - side * .5f, y}, side * amount, ink);
        }
        return false;
    }
    int remove = -1;
    for (int i = 0; i < static_cast<int>(rows.size()); ++i) {
        const float top = this->top(area, i);
        const float y = top + (rowHeight - size) * .5f;
        const ImVec2 min{origin.x, top}, max{origin.x + width, top + rowHeight - 1};
        if (i != raised && !ImGui::IsRectVisible(min, max))
            continue;
        if (i == raised)
            draw->ChannelsSetCurrent(1);
        ImGui::PushID(i);
        // The tray pin is submitted first and keeps priority over the row's larger drag target.
        ImGui::SetCursorScreenPos(min);
        ImGui::InvisibleButton("Reorder graph", {std::max(1.f, width - size), rowHeight});
        if (ImGui::IsItemActivated()) {
            rowCount_ = static_cast<int>(rows.size());
            if (raised_ < 0)
                for (int j = 0; j < rowCount_; ++j)
                    positions_[j].snap(j);
            grip_ = (ImGui::GetMousePos().y - top) / rowHeight;
            raised_ = target_ = i;
        }
        const bool active = dragging() && i == raised_ && ImGui::IsMouseDown(ImGuiMouseButton_Left);
        const bool hovered = ImGui::IsItemHovered() && ImGui::GetHoveredID() == ImGui::GetItemID();
        if (hovered)
            ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
        if (!dragging() && hovered && ImGui::GetMousePos().x < origin.x + size)
            ImGui::SetItemTooltip("Drag to reorder");
        const auto accent = ImGui::GetColorU32(ImGuiCol_CheckMark);
        drawGrip({origin.x + size * .5f, y + size * .5f}, size,
                 hovered || active ? accent : ImGui::GetColorU32(ImGuiCol_Text));
        if (active)
            draw->AddRect(min, max, accent, ImGui::GetStyle().FrameRounding, std::max(1.5f, size * .07f));
        ImGui::SetCursorScreenPos({origin.x + width - size, y});
        if (iconButton("Remove graph", {size, size}, false, drawMinus))
            remove = i;
        ImGui::SetItemTooltip("Remove %s graph", rows[i].label());
        ImGui::PopID();
        if (i == raised)
            draw->ChannelsSetCurrent(0);
    }
    if (remove >= 0) {
        auto& specs = editable();
        startChange(remove, static_cast<int>(rows.size()) - 1, rowHeight, now, animate);
        if (animate) {
            change_.removed = std::move(specs[remove]);
            change_.row = rows[remove];
        }
        specs.erase(specs.begin() + remove);
        if (focus > remove)
            --focus;
        focus = std::clamp(focus, 0, std::max(0, static_cast<int>(specs.size()) - 1));
        return true;
    }
    if (dragging() && ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
        const int from = raised_, to = target_;
        focus = destination(focus);
        raised_ = moving_ ? to : -1;
        target_ = -1;
        if (from == to)
            return false;
        // Keep in-flight easing attached to each graph across the committed layout change.
        const auto reorder = [=](auto& items) {
            if (from < to)
                std::rotate(items.begin() + from, items.begin() + from + 1, items.begin() + to + 1);
            else
                std::rotate(items.begin() + to, items.begin() + from, items.begin() + from + 1);
        };
        reorder(editable());
        reorder(positions_);
        return true;
    }
    return false;
}
} // namespace procglass
