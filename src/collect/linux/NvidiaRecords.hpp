#pragma once
#include "collect/Ga102Packets.hpp"
#include "core/HardwareHistory.hpp"
#include <array>
#include <chrono>
#include <cstdint>
#include <optional>

namespace procglass::ga102 {
using std::uint32_t;
using std::uint64_t;
using namespace std::chrono_literals;
using Record = std::array<Packet, 94>;

// The first trigger supplies only a boundary. A gap requires a fresh pair.
// Anchor the device clock to the session start on CLOCK_BOOTTIME, never to the poll time.
class Decoder {
  public:
    static constexpr auto period = 100ms;
    explicit Decoder(std::chrono::milliseconds start) : start_(start) {}
    [[nodiscard]] std::optional<GpuCounterInterval> push(const Reading& current) {
        const auto previous = previous_;
        previous_ = current;
        if (!previous.sequence || current.sequence != previous.sequence + 1 || current.endNs <= previous.endNs ||
            current.endNs - previous.endNs != 100'000'000)
            return {};
        const auto end = start_ + period * current.sequence;
        // Fixed peak rates for this profile, independent of the current power state.
        constexpr double maxInstructions = 10240. * 2'100'000'000. * .1;
        constexpr double maxBytes = 912'096'000'000. * .1;
        return GpuCounterInterval{end - period, end, current.instructions / maxInstructions,
                                  current.dramBytes / maxBytes};
    }

  private:
    std::chrono::milliseconds start_;
    Reading previous_{};
};
} // namespace procglass::ga102
