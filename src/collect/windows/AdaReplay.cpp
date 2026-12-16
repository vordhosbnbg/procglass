#include "collect/windows/AdaReplay.hpp"
#include "collect/HardwareReplay.hpp"
#include "collect/windows/NvidiaAdaRecords.hpp"

namespace procglass::windows {
using namespace std::chrono_literals;
namespace ada = detail::direct::ada;

struct AdaReplay::State {
    ada::Fixture fixture;
    std::optional<ada::ReplayDecoder> decoder;
    unsigned sequence{};

    // Both clocks advance on the simulation grid with different epochs.
    static detail::Calibration clocks(Milliseconds at) {
        const auto elapsed = static_cast<std::uint64_t>(at.count()) * 1'000'000;
        return {10'000'000'000 + elapsed, 3'000'000'000 + elapsed};
    }
};

AdaReplay::AdaReplay() : state_(std::make_unique<State>()) {}
AdaReplay::~AdaReplay() = default;

DeviceNames AdaReplay::devices() {
    auto devices = replayDevices();
    devices.gpus[slot] = {"Simulated Ada AD102", true, "simulated-ada-ad102"};
    return devices;
}

Milliseconds AdaReplay::latestCounterEnd(const HardwareHistory& history) {
    Milliseconds end{};
    history.forMetric(Metric::gpuExecution, slot, [&](const auto& ring) {
        const auto parts = ring.intervals();
        const auto last = parts[1].empty() ? parts[0] : parts[1];
        if (!last.empty())
            end = last.back().end;
    });
    return end;
}

std::unique_ptr<AdaReplay> AdaReplay::create() {
    ada::Key key{0x190, 2, 1, 1, {}};
    auto& layout = key.layout;
    layout.gpcs = (1u << ada::maxGroups) - 1;
    layout.fbps = (1u << layout.subpartitions.size()) - 1;
    layout.tpcs.fill(63);
    layout.fbpas.fill(1);
    layout.subpartitions.fill(3);
    for (unsigned g = 0; g < layout.tpcs.size(); ++g)
        for (unsigned t = 0; t < detail::direct::topology::maxTpcs; ++t)
            for (unsigned i = 0; i < 2; ++i)
                layout.mapping[layout.smCount++] = {g, t};

    ada::Image image;
    if (!ada::generate(key, image))
        return {};
    auto fixture = ada::Fixture::prepare(layout, image.program, detail::direct::requiredCredits);
    if (!fixture)
        return {};
    auto replay = std::unique_ptr<AdaReplay>(new AdaReplay);
    replay->state_->fixture = std::move(*fixture);
    return replay;
}

bool AdaReplay::advance(CpuCapture& capture, Milliseconds now, bool enabled) {
    constexpr auto tick = 100ms;
    if (now < next_)
        return false;
    const auto at = now / tick * tick;
    const bool late = at != next_;
    next_ = at + tick;
    auto& state = *state_;
    auto stop = [&] {
        state.decoder.reset();
        const auto active = capture.snapshot().hardware.usingGpuCounters(slot);
        if (active)
            capture.observeGpuCounters(GpuPercentages::capacity, {});
        return active;
    };
    // A missed tick or an injected overflow breaks continuity. Leave the
    // old rows in history and wait for a new boundary before publishing.
    const auto phase = at % 20s;
    if (!enabled || late || (phase > 12s && phase < 14s))
        return stop();
    if (!state.decoder) {
        state.sequence = 0;
        const auto origin = at - tick;
        state.decoder.emplace(ClockReading{origin, origin}, State::clocks(origin), state.fixture);
    }
    const auto pair = State::clocks(at);
    const auto execution = phase == 3s ? 97u : phase < 6s ? 64u : 8u;
    const auto bandwidth = phase >= 6s && phase < 10s ? 86u : 12u;
    const auto record = state.fixture.trigger(++state.sequence, pair.gpuNs, execution, bandwidth);
    const auto bytes = std::span(reinterpret_cast<const unsigned char*>(record.data()), record.size_bytes());
    const auto rows = state.decoder->drain({at, at}, pair, bytes, phase == 12s);
    if (!rows || !state.decoder->complete())
        return stop();
    if (rows->empty())
        return false;
    capture.observeGpuCounters(slot, *rows);
    return true;
}
} // namespace procglass::windows
