#include "AllocationCounter.hpp"
#include "app/TrayReadings.hpp"
#include "collect/AttributionCapture.hpp"
#include "collect/windows/ClientPoller.hpp"
#include "collect/windows/WddmClients.hpp"
#include <cstdio>

namespace {
using namespace procglass;
using namespace procglass::windows;
using namespace std::chrono_literals;
bool names() {
    const auto engine =
        windows::detail::parseInstance(L"pid_37_luid_0x00000001_0xABcd_phys_0_eng_11_engtype_Copy", true);
    const auto memory = windows::detail::parseInstance(L"pid_37_luid_0x00000001_0x0000abcd_phys_0", false);
    return engine && memory && engine->pid == 37 && engine->engine == 11 && engine->luid == 0x10000abcdULL &&
           memory->luid == engine->luid && !windows::detail::parseInstance(L"pid_37_luid_0x0_0x2_phys_1", false) &&
           !windows::detail::parseInstance(L"pid_37_luid_0x0_0x2_phys_0", true) &&
           !windows::detail::parseInstance(L"pid_4294967296_luid_0x0_0x2_phys_0", false) &&
           !windows::detail::parseInstance(L"_Total", false);
}
bool rates() {
    windows::detail::Engines counters;
    AdapterLuids adapters{4, 5};
    std::array<windows::detail::ClientList, GpuPercentages::capacity> out;
    const auto scan = [&](bool continuous, unsigned start, std::int64_t tick) {
        for (auto& row : out)
            row.reset();
        counters.begin(continuous);
        for (unsigned i = 0; i < 3; ++i) {
            const auto time = tick * 10000000;
            const auto amount = tick * (i == 0 ? 2500000 : i == 1 ? 8000000 : 5000000);
            if (!counters.append({{i == 2 ? 5ULL : 4ULL, {8, start}, i}, amount, time}))
                return false;
        }
        counters.finish(adapters, out);
        return true;
    };
    if (!scan(false, 2, 1) || out[0].available || !scan(true, 2, 2) || out[0].values.size() != 1 ||
        out[0].values.front().amount != .8 || out[1].values.size() != 1 || out[1].values.front().amount != .5 ||
        out[2].available)
        return false;
    if (!scan(true, 3, 3) || out[0].available || !scan(true, 3, 9) || out[0].available || !scan(false, 3, 10) ||
        out[1].available)
        return false;
    adapters[0] = 7;
    return scan(true, 3, 11) && !out[0].available && out[1].available;
}
bool engineDiscontinuities() {
    windows::detail::Engines engines;
    std::array<windows::detail::ClientList, 1> output;
    auto& client = output.front();
    AdapterLuids adapters{2};
    const auto sample = [&](std::int64_t tick, std::int64_t running, bool copy, bool continuous = true) {
        client.reset();
        engines.begin(continuous);
        if (!engines.append({{2, {9, 1}, 0}, running, tick}) ||
            (copy && !engines.append({{2, {9, 1}, 1}, tick / 4, tick})))
            return false;
        engines.finish(adapters, output);
        return true;
    };
    if (!sample(100, 50, false) || client.available || !sample(300, 50, false) || !client.available ||
        !client.values.empty() || !sample(400, 150, true) || client.omitted != 1 || client.values.size() != 1 ||
        client.values.front().amount != 1)
        return false;
    // Independent engines must not be summed. Losing one leaves partial coverage.
    if (!sample(600, 250, true) || client.omitted || client.values.size() != 1 || client.values.front().amount != .5 ||
        !sample(700, 300, false) || client.omitted != 1 || !client.available)
        return false;
    // A repeated timestamp invalidates the following interval as well.
    if (!sample(700, 310, false) || client.available || !sample(800, 315, false) || client.available ||
        !sample(900, 325, false) || !client.available || !sample(1000, 3, false) || client.available ||
        !sample(1100, 150, false) || client.available || !sample(1200, 155, false, false) || client.available)
        return false;
    adapters[0] = 3;
    return sample(1300, 160, false) && !client.available;
}

bool staleSeries() {
    // A replayed sequence can increase locally while still preceding the
    // last measured timestamp. Never charge the same interval twice.
    windows::detail::Engines engines;
    std::array<windows::detail::ClientList, 1> out;
    auto& client = out.front();
    const auto sample = [&](std::int64_t time, std::int64_t running, bool duplicate = false) {
        client.reset();
        engines.begin(true);
        const windows::detail::EngineKey key{4, {7, 9}, 1};
        if (!engines.append({key, running, time}) || (duplicate && !engines.append({key, running + 1, time})))
            return false;
        engines.finish(AdapterLuids{4}, out);
        return true;
    };
    if (!sample(100, 20) || client.available || !sample(200, 30) || !client.available)
        return false;
    for (auto tick : {200, 200, 200, 125, 150, 200, 300})
        if (!sample(tick, 30) || client.available || !client.omitted) {
            std::fprintf(stderr, "Stale engine counter at %d was allowed to contribute\n", tick);
            return false;
        }
    if (!sample(400, 130) || !client.available || client.values.size() != 1 || client.values[0].amount != 1)
        return false;
    // Two rows with the same adapter, lifetime and engine are ambiguous,
    // including as the baseline for the next (unique) row.
    return sample(500, 140, true) && !client.available && client.omitted && sample(600, 150) && !client.available &&
           sample(700, 150) && client.available && client.values.empty();
}

bool idleToActive() {
    // All process and engine identities are known while most clients are idle.
    // Publishing more positive deltas must not grow the two lists or the join buffer.
    AdapterLuids adapters{2, 0, 9};
    ClientReadings readings{adapters};
    windows::detail::Engines engines;
    AttributionCapture capture(100, 4);
    capture.reserveClientValues();
    WorkloadHistory reader;
    auto& activity = readings.activity[0];
    auto& memory = readings.memory[0];
    const auto sample = [&](unsigned tick, bool loaded) {
        engines.begin(tick > 1);
        activity.reset();
        memory.reset();
        for (unsigned pid = 1; pid <= AdapterClients::limit + 1; ++pid) {
            const auto running = pid == 1 ? tick : loaded ? 1u : 0u;
            if (!engines.append({{2, {pid, 1}, 0}, running, tick * 100}))
                return false;
            memory.appendMemory(pid, running);
        }
        memory.finishMemory();
        engines.finish(adapters, readings.activity);
        capture.observeClients(Resource::gpu, 0, tick * 100ms, activity.values, activity.available, !activity.omitted,
                               activity.omitted);
        capture.history().publishTo(reader);
        return true;
    };
    if (!sample(1, false) || !sample(2, false) || activity.values.size() != 1)
        return false;
    allocations = 0;
    counting = true;
    const auto full = sample(3, true);
    counting = false;
    if (allocations)
        std::fprintf(stderr, "Waking known GPU clients allocated %u C++ buffers\n", allocations);
    return full && !allocations && memory.values.size() == AdapterClients::limit &&
           activity.values.size() == AdapterClients::limit && memory.omitted == 1 && activity.omitted == 1 &&
           readings.activity[2].values.capacity() >= AdapterClients::limit &&
           readings.memory[2].values.capacity() >= AdapterClients::limit && !readings.activity[1].values.capacity() &&
           !readings.memory[1].values.capacity();
}

struct DelayedCounters {
    ClientReadings output{AdapterLuids{2}};
    std::binary_semaphore entered{0}, resume{0};
    enum class Stall { none, memory, activity } stall{};
    ClockReading clock{};
    unsigned memories{}, engines{};
    bool continued{};
    ProcessKey last{};
    ClockReading now() const {
        return clock;
    }
    void read(Stall query) {
        if (stall == query) {
            entered.release();
            resume.acquire();
        }
        clock.boot += 2ms;
        clock.awake += 2ms;
    }
    void readMemory(const TrackingSources&) {
        read(Stall::memory);
        auto& list = output.memory[0];
        list.reset();
        list.appendMemory(32, ++memories);
        list.finishMemory();
    }
    void readActivity(std::span<const ProcessKey> keys, const TrackingSources&, bool continuous) {
        read(Stall::activity);
        ++engines;
        last = keys.front();
        continued = continuous;
        auto& list = output.activity[0];
        list.reset();
        list.addEngine(last.pid, .75);
    }
    const ClientReadings& readings() const {
        return output;
    }
};

bool delayed(Milliseconds period) {
    using Stall = DelayedCounters::Stall;
    DelayedCounters counters;
    windows::detail::ClientPoller<DelayedCounters, DelayedCounters> polls(counters, counters);
    AttributionCapture capture(10000000, 64, ProcessGrouping::explicitBoundaries);
    ProcessObservation task;
    task.key = {32, 1};
    task.laneBoundary = LaneBoundary::root;
    AttributionInput input{std::span(&task, 1), {.processScan = true, .source = WorkloadCounterSource::windows}};
    input.period = period;
    TrackingSources sources;
    sources.vram.set(0);
    sources.gpuBusy.set(0);
    const auto& work = capture.history();
    const auto wait = [&] {
        while (!polls.idle())
            std::this_thread::yield();
    };
    unsigned generation{};
    const auto scan = [&](Milliseconds at, Stall stall = Stall::none) {
        capture.observe(at, at, input);
        if (polls.idle()) {
            counters.clock = {at + 1ms, at + 1ms};
            counters.stall = stall;
        }
        polls.sample(capture, {at, at}, true, at, period, sources, generation, input.processes);
    };
    for (auto at = 0ms; at < 1s; at += period) {
        scan(at);
        wait();
    }
    scan(1s, Stall::activity);
    counters.entered.acquire();
    // Reuse the scan's input while the engine query still owns its copy.
    ++task.key.started;
    scan(1s + period);
    const auto* memory = work.deviceObservation(Resource::vram, 0, 1s + period).reading;
    const auto* engine = work.deviceObservation(Resource::gpu, 0, 1s + period).reading;
    const bool independent = memory && memory->available && memory->begin == 1002ms && engine && !engine->available &&
                             engine->begin == 4ms && engine->end == 1s + period;
    counters.resume.release();
    wait();
    if (!independent || counters.last != ProcessKey{32, 1} || !counters.continued || polls.overruns() != 1 ||
        polls.requests() != counters.memories)
        return false;
    for (auto at = 1s + 2 * period; at <= 2s; at += period) {
        scan(at);
        wait();
    }
    if (counters.engines != 3 || counters.continued || counters.last != task.key)
        return false;
    scan(2s + period, Stall::memory);
    counters.entered.acquire();
    const auto prior = counters.memories;
    for (int i = 2; i < 6; ++i)
        scan(2s + i * period);
    const auto* gap = work.deviceObservation(Resource::vram, 0, 2s + 5 * period).reading;
    const bool missing = gap && !gap->available && gap->begin == 2s + period && work.at(2s + 4 * period);
    counters.resume.release();
    wait();
    if (!missing || counters.memories != prior + 1 || polls.requests() != prior + 1 || polls.overruns() != 2)
        return false;
    const auto retry = 2s + 6 * period;
    scan(retry);
    wait();
    if (counters.memories != prior + 2 || work.deviceObservation(Resource::vram, 0, retry).reading != gap)
        return false;
    scan(retry + period);
    wait();
    const auto* restored = work.deviceObservation(Resource::vram, 0, retry + period).reading;
    if (!restored || !restored->available || restored->begin != retry + 2ms)
        return false;
    const auto changed = retry + period + 5ms;
    capture.endClientGeneration(changed);
    ++generation;
    sources = {};
    scan(retry + 2 * period);
    const auto* ended = work.deviceObservation(Resource::vram, 0, retry + 2 * period).reading;
    return polls.idle() && ended && ended->begin == changed && !ended->available && counters.memories == prior + 3 &&
           polls.requests() == counters.memories && polls.overruns() == 2;
}

bool memoryLimits() {
    ClientReadings readings{AdapterLuids{2, 3}};
    auto& first = readings.memory[0];
    auto& second = readings.memory[1];
    // An ambiguous client is absent, even when the other row failed validation.
    first.appendMemory(42, noReading);
    first.appendMemory(42, 4096);
    first.finishMemory();
    if (first.available || first.omitted != 2 || !first.values.empty())
        return false;
    first.reset();
    allocations = 0;
    counting = true;
    for (unsigned pid = AdapterClients::limit; pid; --pid)
        first.appendMemory(pid, 4096);
    first.appendMemory(AdapterClients::limit + 1, 16384);
    first.appendMemory(1, 0);
    first.finishMemory();
    second.appendMemory(1, 8192);
    second.finishMemory();
    counting = false;
    return !allocations && first.available && first.omitted == 3 && first.values.size() == AdapterClients::limit - 1 &&
           first.values.front().pid == 2 && second.available && !second.omitted && second.values.size() == 1 &&
           second.values[0].pid == 1 && second.values[0].amount == 8192;
}

bool snapshots() {
    windows::detail::SnapshotClock stamp;
    if (stamp.accept(0) || !stamp.accept(9) || stamp.accept(9) || stamp.accept(0) || stamp.accept(9) ||
        stamp.accept(3) || stamp.accept(4) || stamp.accept(9) || !stamp.accept(10))
        return false;
    windows::detail::ClientList list;
    list.appendMemory(32, 0);
    list.finishMemory();
    if (!list.available || !list.values.empty())
        return false;
    for (const auto period : {100ms, 500ms}) {
        AttributionCapture capture(10000000, 12, ProcessGrouping::explicitBoundaries);
        std::array<ProcessObservation, 2> tasks{};
        for (unsigned i = 0; i < tasks.size(); ++i) {
            tasks[i].key = {32 + i, 1};
            tasks[i].laneBoundary = LaneBoundary::root;
        }
        AttributionInput input{tasks, {.processScan = true, .source = WorkloadCounterSource::windows}};
        input.period = period;
        for (int i = 0; i < 5; ++i)
            capture.observe(period * i, period * i, input);
        for (unsigned i = 0; i < 2; ++i) {
            const std::array values{GpuClientAmount{32 + i, 67108864}};
            capture.observeClients(Resource::vram, 0, (i + 1) * period + 3ms, values, true, true, 0, period);
        }
        WorkloadHistory reader;
        capture.history().publishTo(reader);
        HoverContributors hover;
        const ContributorScope scope{.resource = Resource::vram, .device = 0};
        for (unsigned i = 0; i < 2; ++i) {
            const auto time = (i + 1) * period + 3ms;
            const auto* frame = clientObservation(reader, scope, time).reading;
            const auto* ranking = trayContributors(hover, reader, scope, time);
            if (!frame || frame->period != period || frame->begin != time || !ranking || ranking->count != 1 ||
                reader.metadata(ranking->ranked[0].subject.slot).process.pid != 32 + i)
                return false;
        }
        if (!trayContributors(hover, reader, scope, 4 * period + 2ms) ||
            trayContributors(hover, reader, scope, 4 * period + 3ms))
            return false;
        // Two readings for the same PID and adapter cannot establish its dedicated bytes.
        // Keep an unrelated worker and mark the observation partial even when one duplicate is zero.
        for (const bool adjacent : {false, true}) {
            list.reset();
            list.appendMemory(32, 8192);
            if (!adjacent)
                list.appendMemory(33, 4096);
            list.appendMemory(32, adjacent ? 0 : 16384);
            if (adjacent)
                list.appendMemory(33, 4096);
            list.finishMemory();
            const auto time = 3 * period + (adjacent ? 4ms : 3ms);
            capture.observeClients(Resource::vram, 0, time, list.values, list.available, !list.omitted, list.omitted,
                                   period);
            capture.history().publishTo(reader);
            const auto* ranking = trayContributors(hover, reader, scope, time);
            if (!ranking || !ranking->partial || ranking->omitted != 2 || ranking->count != 1 ||
                ranking->ranked[0].amount != 4096 ||
                reader.metadata(ranking->ranked[0].subject.slot).process.pid != 33) {
                std::fprintf(stderr, "Duplicate VRAM rows, adjacent=%d, ranked=%u, omitted=%u\n", adjacent,
                             ranking ? ranking->count : 0u, ranking ? ranking->omitted : 0u);
                return false;
            }
        }
    }
    return true;
}
bool independent() {
    AttributionCapture capture(10000000, 8, ProcessGrouping::explicitBoundaries);
    ProcessObservation task;
    task.key = {17, 2};
    task.command = "test.exe";
    task.laneBoundary = LaneBoundary::root;
    AttributionInput input{std::span(&task, 1), {.processScan = true, .source = WorkloadCounterSource::windows}};
    input.period = 500ms;
    for (auto time : {0ms, 500ms, 1000ms})
        capture.observe(time, time, input);
    const auto& work = capture.history();
    HoverContributors hover;
    const ContributorScope gpu{.resource = Resource::gpu, .device = 1}, vram{.resource = Resource::vram, .device = 1};
    const std::array usage{GpuClientAmount{17, .7}}, memory{GpuClientAmount{17, 8192}};
    capture.observeClients(Resource::gpu, 1, 750ms, {}, false, false, 0);
    capture.observeClients(Resource::vram, 1, 750ms, memory, true, true, 0);
    const auto* list = trayContributors(hover, work, vram, 1s);
    if (!list || list->count != 1 || list->ranked[0].amount != 8192 || trayContributors(hover, work, gpu, 1s))
        return false;
    capture.observeClients(Resource::gpu, 1, 800ms, usage, true, true, 0);
    capture.observeClients(Resource::vram, 1, 800ms, {}, false, false, 0);
    list = trayContributors(hover, work, gpu, 1s);
    if (!list || list->count != 1 || list->ranked[0].amount != .7 || trayContributors(hover, work, vram, 1s))
        return false;
    const ProcessExit final{task.key, 100000};
    input.exits = std::span(&final, 1);
    input.processes = {};
    capture.observe(1500ms, 1500ms, input);
    if (work.at(1200ms)->samples.size() != 1 || !work.at(1200ms)->liveSamples().empty())
        return false;
    capture.observeClients(Resource::gpu, 1, 1200ms, usage, true, true, 0);
    list = trayContributors(hover, work, gpu, 1500ms);
    if (!list || list->unresolved != 1 || list->count)
        return false;
    input.exits = {};
    input.processes = std::span(&task, 1);
    ++task.key.started;
    capture.observe(2000ms, 2000ms, input);
    ++task.key.started;
    capture.observe(2500ms, 2500ms, input);
    capture.observeClients(Resource::gpu, 1, 2200ms, usage, true, true, 0);
    list = trayContributors(hover, work, gpu, 2500ms);
    return list && list->unresolved == 1 && !list->count && !trayContributors(hover, work, gpu, 5s);
}
} // namespace
int main() {
    if (!names() || !rates() || !engineDiscontinuities() || !staleSeries() || !idleToActive() || !memoryLimits() ||
        !snapshots() || !independent() || !delayed(100ms) || !delayed(500ms)) {
        std::fputs("WDDM identity, engine rates or independent GPU lists failed\n", stderr);
        return 1;
    }
}
