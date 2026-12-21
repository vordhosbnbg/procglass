#pragma once
#include "collect/Ga102Packets.hpp"
#include "collect/nvidia/Topology.hpp"

namespace procglass::nvidia {
// Per-session device facts. Only the Windows profile cache persists an identity.
struct Target {
    std::uint64_t driver{};
    Word device{}, subsystem{}, revision{}, bus{}, slot{}, function{};
    std::array<char, 96> uuid{}, bios{};
    Word architecture{}, implementation{}, cores{}, smMHz{}, memoryMHz{}, busWidth{};
    topology::Layout layout{};
    bool validHardware() const {
        Word partitions{};
        for (auto mask : layout.subpartitions)
            partitions += std::popcount(mask);
        return topology::supportedChip(architecture, implementation) && smMHz && memoryMHz && topology::valid(layout) &&
               topology::fits(layout, implementation) && cores == layout.smCount * 128 && busWidth == 32 * partitions;
    }
    // Build the expected packet set independently from the programming order.
    ga102::Sources sources() const {
        ga102::Sources result{};
        result.packets = 1;
        for (Word g = 0; g < layout.tpcs.size(); ++g)
            for (Word t = 0; t < topology::maxTpcs; ++t)
                if (layout.tpcs[g] & (1u << t)) {
                    for (Word half : {0u, 6u}) {
                        const auto id = 32 * g + 2 + t + half;
                        result.ids[id / 64] |= 1ull << (id % 64);
                        ++result.packets;
                    }
                }
        for (Word i = 0; i < layout.subpartitions.size(); ++i) {
            result.partitions |= layout.subpartitions[i] << (2 * i);
            result.packets += std::popcount(layout.subpartitions[i]);
        }
        return result;
    }
    double executionRate() const {
        return cores * 1e6 * smMHz;
    }
    double bandwidthRate() const {
        return busWidth / 8.0 * 2e6 * memoryMHz;
    }
};
} // namespace procglass::nvidia
