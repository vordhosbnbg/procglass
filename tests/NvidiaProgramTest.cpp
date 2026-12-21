#include "NvidiaTopology.hpp"
#include "collect/nvidia/Assembler.hpp"
#include "collect/nvidia/Target.hpp"

namespace procglass::nvidia::topology {
#include "WindowsCounterLayout.inc"
}

using namespace procglass::nvidia;
namespace {
using Circular = assembly::Assembler<assembly::Ampere, assembly::StreamMode::circular>;

bool credits(const topology::Layout& layout, const Schedule& plan, bool install) {
    Word sum{}, memory{}, graphics{}, reference{}, previous{};
    bool ok = true;
    visitCredits(install, plan.memory, plan.graphics, [&](Word type, Word index, Word amount) {
        if (type == 3) {
            ok &= !index && !amount;
            ++reference;
        } else {
            ok &= bool(amount) == install;
            auto& seen = type == 1 ? memory : graphics;
            ok &= !(seen & (1u << index));
            seen |= 1u << index;
            sum += amount;
        }
        const Word order = install ? (type == 3 ? 1 : type + 1) : (type == 3 ? 3 : 3 - type);
        ok &= order >= previous;
        previous = order;
    });
    return ok && reference == 1 && sum == (install ? requiredCredits : 0) && memory == layout.fbps &&
           graphics == layout.gpcs;
}

bool check(const Target& target) {
    Profile normal, circular;
    if (!target.validHardware() || !assembly::Assembler<assembly::Ampere>(target.layout).generate(normal) ||
        !Circular(target.layout).generate(circular) || !Circular(target.layout).verify(circular) ||
        normal.plan != circular.plan || Circular(target.layout).verify(normal) ||
        !credits(target.layout, circular.plan, true) || !credits(target.layout, circular.plan, false))
        return false;
    unsigned differences{};
    for (Word i = 0; i < normal.plan.used; ++i) {
        if (normal.operations[i] == circular.operations[i])
            continue;
        ++differences;
        if (normal.operations[i] != Setting{0x24a640, 0x40, 0xffffffff} ||
            circular.operations[i] != Setting{0x24a640, 0x44, 0xffffffff})
            return false;
    }
    const auto sources = target.sources();
    unsigned sms{};
    for (auto mask : sources.ids)
        sms += std::popcount(mask);
    return differences == 1 && sms == target.layout.smCount && sources.packets == 1 + sms + target.busWidth / 32 &&
           static_cast<Word>(std::popcount(sources.partitions)) == target.busWidth / 32;
}
} // namespace

int main() {
    if (!topology::test::selfTest())
        return 1;
    Target target{.architecture = topology::ampere,
                  .implementation = 2,
                  .cores = 10240,
                  .smMHz = 2100,
                  .memoryMHz = 9501,
                  .busWidth = 384,
                  .layout = topology::expectedLayout};
    if (!check(target) || target.sources().ids != procglass::ga102::expectedIds ||
        target.sources().partitions != 4095 || target.sources().packets != 93 ||
        target.executionRate() != 21504000000000. || target.bandwidthRate() != 912096000000.)
        return 1;
    for (Word chip : {2u, 4u, 6u, 7u}) {
        auto [groups, lanes, fbps] = topology::limits(chip);
        for (bool sparse : {false, true}) {
            if (sparse && groups <= 3)
                continue; // This fixture removes physical GPC 3.
            topology::test::Fixture fixture{.sparse = sparse, .groups = groups, .lanes = lanes, .partitions = fbps};
            if (!topology::discover(fixture, target.layout, chip))
                return 1;
            target.implementation = chip;
            target.cores = 128 * target.layout.smCount;
            target.busWidth = 64 * (fbps - unsigned(sparse));
            if (!check(target))
                return 1;
            ++target.cores;
            if (target.validHardware())
                return 1;
            --target.cores;
            ++target.busWidth;
            if (target.validHardware())
                return 1;
        }
    }
    Profile output;
    if (Circular(topology::Layout{}).generate(output))
        return 1;
    target.layout = topology::expectedLayout;
    target.implementation = 2;
    target.cores = 10240;
    target.busWidth = 384;
    target.smMHz = 0;
    if (target.validHardware())
        return 1;
    target.smMHz = 2100;
    target.architecture = 0x190;
    return target.validHardware();
}
