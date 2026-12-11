#include "app/GraphEditor.hpp"
#include <cstdio>
#include <imgui.h>

namespace procglass {
namespace {
const IoDevice* ioDevice(GraphRow row, const DeviceNames& devices) {
    const auto& catalog = row.resource == Resource::disk ? devices.disks : devices.interfaces;
    return row.slot < catalog.size() ? &catalog[row.slot] : nullptr;
}
std::string_view defaultDeviceId(GraphRow row, const DeviceNames& devices) {
    if (row.resource == Resource::disk || row.resource == Resource::network)
        if (const auto* io = ioDevice(row, devices))
            return io->id;
    return {};
}
const char* description(GraphRow row, const DeviceNames& devices) {
    if (usesGpuAdapter(row.resource)) {
        if (row.followsAdapter)
            return "GPU adapter selector";
        if (row.slot < devices.gpus.size())
            return devices.gpus[row.slot].label.c_str();
        return "Unavailable";
    }
    if (row.resource == Resource::disk || row.resource == Resource::network) {
        if (const auto* device = ioDevice(row, devices))
            return device->name.c_str();
        return "Unavailable";
    }
    return "Machine";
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
bool GraphEditor::draw(GraphLayout& layout, const DeviceNames& devices, const ResolvedGraphs& resolved, int& focus) {
    const auto rows = std::span(resolved.rows).first(resolved.count);
    auto editable = [&]() -> std::vector<GraphSpec>& {
        if (!layout.rows) {
            auto& specs = layout.rows.emplace();
            specs.reserve(GraphLayout::limit);
            for (const auto& row : rows)
                specs.push_back({row.resource, std::string(defaultDeviceId(row, devices))});
        }
        return *layout.rows;
    };
    bool changed = false;
    const auto height = ImGui::GetFrameHeight();
    ImGui::BeginDisabled(rows.size() == GraphLayout::limit);
    if (ImGui::Button("+##Add graph", {height * 1.35f, height}))
        ImGui::OpenPopup("Available graphs");
    ImGui::SetItemTooltip("Add graph");
    ImGui::EndDisabled();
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
    if (ImGui::IsKeyPressed(ImGuiKey_Escape))
        dragCancelled_ = true;
    int remove = -1, from = -1, insert = -1;
    for (int i = 0; i < static_cast<int>(rows.size()); ++i) {
        const auto row = rows[i];
        ImGui::PushID(i);
        ImGui::BeginGroup();
        const auto start = ImGui::GetCursorScreenPos();
        const auto width = ImGui::GetContentRegionAvail().x;
        const float button = height * 1.35f;
        ImGui::InvisibleButton("Reorder graph", {button, height}, ImGuiButtonFlags_EnableNav);
        if (ImGui::IsItemActivated())
            dragCancelled_ = false;
        auto* draw = ImGui::GetWindowDrawList();
        const auto ink = ImGui::GetColorU32(ImGui::IsItemHovered() ? ImGuiCol_Text : ImGuiCol_TextDisabled);
        for (float line : {.34f, .5f, .66f})
            draw->AddLine({start.x + button * .24f, start.y + height * line},
                          {start.x + button * .76f, start.y + height * line}, ink, 1.5f);
        ImGui::SetItemTooltip("Drag to reorder");
        if (ImGui::BeginDragDropSource()) {
            ImGui::SetDragDropPayload("PROCGLASS_GRAPH", &i, sizeof i);
            ImGui::Text("%s   %s", resourceLabel(row.resource), description(row, devices));
            ImGui::EndDragDropSource();
        }
        ImGui::SameLine();
        const auto* label = description(row, devices);
        const auto pos = ImGui::GetCursorScreenPos();
        const ImVec4 clip{pos.x, pos.y, start.x + width - button - ImGui::GetStyle().ItemSpacing.x, pos.y + height};
        char text[512];
        std::snprintf(text, sizeof text, "%s   %s", resourceLabel(row.resource), label);
        draw->AddText(nullptr, 0, {pos.x, pos.y + (height - ImGui::GetTextLineHeight()) * .5f},
                      ImGui::GetColorU32(ImGuiCol_Text), text, nullptr, 0, &clip);
        ImGui::SetCursorScreenPos({std::max(pos.x, start.x + width - button), start.y});
        if (ImGui::Button("-##Remove", {button, height}))
            remove = i;
        ImGui::SetItemTooltip("Remove graph");
        ImGui::EndGroup();
        if (ImGui::BeginDragDropTarget()) {
            if (const auto* payload =
                    ImGui::AcceptDragDropPayload("PROCGLASS_GRAPH", ImGuiDragDropFlags_AcceptBeforeDelivery |
                                                                        ImGuiDragDropFlags_AcceptNoDrawDefaultRect);
                payload && !dragCancelled_) {
                const bool below = ImGui::GetMousePos().y > start.y + height * .5f;
                const auto y = start.y + (below ? height : 0.f);
                draw->AddLine({start.x, y}, {start.x + width, y}, ImGui::GetColorU32(ImGuiCol_NavCursor), 2.f);
                if (payload->IsDelivery()) {
                    from = *static_cast<const int*>(payload->Data);
                    insert = i + int(below);
                }
            }
            ImGui::EndDragDropTarget();
        }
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
    if (from >= 0 && insert >= 0) {
        const auto to = insert - int(insert > from);
        if (from == to)
            return false;
        auto& specs = editable();
        if (from < to)
            std::rotate(specs.begin() + from, specs.begin() + from + 1, specs.begin() + to + 1);
        else
            std::rotate(specs.begin() + to, specs.begin() + from, specs.begin() + from + 1);
        if (focus == from)
            focus = to;
        else if (from < focus && focus <= to)
            --focus;
        else if (to <= focus && focus < from)
            ++focus;
        return true;
    }
    return false;
}
} // namespace procglass
