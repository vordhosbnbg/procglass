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
int GraphEditor::position(int row) const {
    if (row == source_)
        return target_;
    if (source_ < row && row <= target_)
        return row - 1;
    if (target_ <= row && row < source_)
        return row + 1;
    return row;
}

void GraphEditor::updateDrag(Area area, int count) {
    if (!dragging())
        return;
    scrolling_ = false;
    if (source_ >= count || target_ >= count ||
        (!ImGui::IsMouseDown(ImGuiMouseButton_Left) && !ImGui::IsMouseReleased(ImGuiMouseButton_Left))) {
        cancelDrag();
        return;
    }
    const auto mouse = ImGui::GetMousePos();
    // At the scroll limits the ruler or window padding can move under a stationary pointer.
    const auto bounds = ImGui::GetCurrentWindow()->ClipRect;
    if (!bounds.Contains(mouse)) {
        target_ = source_;
        return;
    }
    ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
    if (!ImGui::IsMouseDragPastThreshold(ImGuiMouseButton_Left))
        return;
    target_ = std::clamp(static_cast<int>((mouse.y - area.origin.y) / area.rowHeight), 0, count - 1);
    // Keep scrolling while held at the edge, including when the timeline is paused.
    if (ImGui::IsMouseDown(ImGuiMouseButton_Left) && ImGui::GetScrollMaxY() > 0) {
        const float edge = std::min(ImGui::GetFrameHeight(), bounds.GetHeight() * .25f);
        const int direction = int(mouse.y > bounds.Max.y - edge) - int(mouse.y < bounds.Min.y + edge);
        const float delta = direction * std::max(1.f, area.rowHeight * std::min(.2f, ImGui::GetIO().DeltaTime * 5));
        const auto next = std::clamp(ImGui::GetScrollY() + delta, 0.f, ImGui::GetScrollMaxY());
        scrolling_ = next != ImGui::GetScrollY();
        if (scrolling_)
            ImGui::SetScrollY(next);
    }
}

bool GraphEditor::draw(DesktopPreferences& preferences, const DeviceNames& devices, const ResolvedGraphs& resolved,
                       int& focus, Area area, bool add) {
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
                ImGui::SeparatorText(resourceLabel(resource));
                choice(resource, {}, "GPU adapter selector", "");
                for (const auto& device : devices.gpus)
                    choice(resource, device.id, device.label.c_str(), "");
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
    if (changed)
        return true;
    const auto [origin, width, rowHeight] = area;
    const float size = ImGui::GetFrameHeight();
    int remove = -1;
    for (int i = 0; i < static_cast<int>(rows.size()); ++i) {
        const float top = origin.y + position(i) * rowHeight;
        const float y = top + (rowHeight - size) * .5f;
        const ImVec2 min{origin.x, top}, max{origin.x + width, top + rowHeight - 1};
        if (i != source_ && !ImGui::IsRectVisible(min, max))
            continue;
        ImGui::PushID(i);
        // The tray pin is submitted first and keeps priority over the row's larger drag target.
        ImGui::SetCursorScreenPos(min);
        ImGui::InvisibleButton("Reorder graph", {std::max(1.f, width - size), rowHeight});
        if (ImGui::IsItemActivated())
            source_ = target_ = i;
        const bool active = i == source_ && ImGui::IsMouseDown(ImGuiMouseButton_Left);
        const bool hovered = ImGui::IsItemHovered() && ImGui::GetHoveredID() == ImGui::GetItemID();
        if (hovered)
            ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
        if (!dragging() && hovered && ImGui::GetMousePos().x < origin.x + size)
            ImGui::SetItemTooltip("Drag to reorder");
        auto* draw = ImGui::GetWindowDrawList();
        const auto accent = ImGui::GetColorU32(ImGuiCol_CheckMark);
        drawGrip({origin.x + size * .5f, y + size * .5f}, size,
                 hovered || active ? accent : ImGui::GetColorU32(ImGuiCol_Text));
        if (active)
            draw->AddRect(min, max, accent, ImGui::GetStyle().FrameRounding, std::max(1.5f, size * .07f));
        ImGui::SetCursorScreenPos({origin.x + width - size, y});
        if (iconButton("Remove graph", {size, size}, false, drawMinus))
            remove = i;
        ImGui::SetItemTooltip("Remove %s graph", resourceLabel(rows[i].resource));
        ImGui::PopID();
    }
    if (remove >= 0) {
        auto& specs = editable();
        specs.erase(specs.begin() + remove);
        if (focus > remove)
            --focus;
        focus = std::clamp(focus, 0, std::max(0, static_cast<int>(specs.size()) - 1));
        return true;
    }
    if (dragging() && ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
        const int from = source_, to = target_;
        focus = position(focus);
        cancelDrag();
        if (from == to)
            return false;
        auto& specs = editable();
        if (from < to)
            std::rotate(specs.begin() + from, specs.begin() + from + 1, specs.begin() + to + 1);
        else
            std::rotate(specs.begin() + to, specs.begin() + from, specs.begin() + from + 1);
        return true;
    }
    return false;
}
} // namespace procglass
