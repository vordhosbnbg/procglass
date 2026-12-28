#include "core/GraphLayout.hpp"

namespace procglass {
ResolvedGraphs resolveGraphs(const GraphLayout& layout, const DeviceNames& devices, unsigned adapter) {
    ResolvedGraphs resolved;
    const auto gpuCount = std::min(devices.gpus.size(), GpuPercentages::capacity);
    const auto gpus = std::span(devices.gpus).first(gpuCount);
    if (adapter >= gpuCount) {
        const auto first = std::ranges::find(gpus, true, &GpuAdapter::hasUtilization);
        adapter = first != gpus.end() ? static_cast<unsigned>(first - gpus.begin()) : (gpuCount ? 0u : missingDevice);
    }
    const auto bind = [&](Resource resource, std::string_view id) {
        if (resolved.count == GraphLayout::limit)
            return;
        auto& row = resolved.rows[resolved.count++];
        row.resource = resource;
        auto& sources = resolved.tracking;
        switch (resource) {
        case Resource::cpu:
            sources.cpuDetails = true;
            break;
        case Resource::memory:
            sources.ram = true;
            break;
        case Resource::disk:
        case Resource::network: {
            const bool disk = resource == Resource::disk;
            const auto& catalog = disk ? devices.disks : devices.interfaces;
            const auto& startup = disk ? devices.disk : devices.network;
            const auto match = id.empty() ? std::ranges::find(catalog, startup, &IoDevice::name)
                                          : std::ranges::find(catalog, id, &IoDevice::id);
            if (match != catalog.end() && match - catalog.begin() < static_cast<int>(DeviceNames::maxIoDevices)) {
                row.slot = static_cast<unsigned>(match - catalog.begin());
                (disk ? sources.disks : sources.interfaces).set(row.slot);
            }
            break;
        }
        case Resource::gpu:
        case Resource::vram: {
            auto& mask = resource == Resource::gpu ? sources.gpuBusy : sources.vram;
            row.followsAdapter = id.empty();
            if (row.followsAdapter) {
                row.slot = adapter;
                for (std::size_t i = 0; i < gpuCount; ++i)
                    mask.set(i);
            } else if (const auto match = std::ranges::find(gpus, id, &GpuAdapter::id); match != gpus.end()) {
                row.slot = static_cast<unsigned>(match - gpus.begin());
                mask.set(row.slot);
            }
            if (row.slot < gpuCount)
                row.bindAdapter(row.slot, gpus[row.slot]);
            break;
        }
        }
    };
    if (layout.rows) {
        for (const auto& spec : *layout.rows)
            bind(spec.resource, spec.device);
    } else {
        for (auto resource : defaultGraphOrder)
            if (!usesGpuAdapter(resource) || gpuCount)
                bind(resource, {});
    }
    return resolved;
}
} // namespace procglass
