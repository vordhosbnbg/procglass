#include "core/GraphLayout.hpp"
using namespace procglass;
int main() {
    DeviceNames devices{"diskB",
                        "netA",
                        {{"GPU A", false, "a"}, {"GPU B", true, "b"}},
                        {{"diskA", "uuid-a", DeviceKind::disk}, {"diskB", "uuid-b", DeviceKind::disk}},
                        {{"netA", "eth-a", DeviceKind::interface}, {"netB", "eth-b", DeviceKind::interface}}};
    const auto defaults = resolveGraphs({}, devices);
    if (defaults.count != 6 || defaults.rows[2].slot != 1 || defaults.rows[3].slot != 1 || defaults.rows[4].slot != 1 ||
        defaults.tracking.gpuBusy.count() != 2 || defaults.tracking.vram.count() != 2 ||
        defaults.tracking.disks.to_ulong() != 2 || defaults.tracking.interfaces.to_ulong() != 1)
        return 1;
    GraphLayout custom;
    custom.rows.emplace(std::initializer_list<GraphSpec>{{Resource::network, "eth-b"},
                                                         {Resource::disk, "uuid-a"},
                                                         {Resource::vram, "a"},
                                                         {Resource::gpu, "b"},
                                                         {Resource::disk, "removed"},
                                                         {Resource::disk, "uuid-b"}});
    auto graphs = resolveGraphs(custom, devices);
    if (graphs.rows[0].slot != 1 || graphs.rows[1].slot != 0 || graphs.rows[4].slot != missingDevice ||
        graphs.tracking.cpuDetails || graphs.tracking.ram || graphs.tracking.gpuBusy.to_ulong() != 2 ||
        graphs.tracking.vram.to_ulong() != 1 || graphs.tracking.disks.to_ulong() != 3 ||
        graphs.tracking.interfaces.to_ulong() != 2)
        return 1;
    std::ranges::reverse(*custom.rows);
    if (resolveGraphs(custom, devices).tracking != graphs.tracking)
        return 1;
    custom.rows->clear();
    return resolveGraphs(custom, devices).count != 0 || resolveGraphs(custom, devices).tracking != TrackingSources{};
}
