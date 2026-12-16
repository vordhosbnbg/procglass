// Offline comparison only. No driver transport or live profile.
#include "AllocationCounter.hpp"
#include "collect/windows/NvidiaAdaRecords.hpp"
#include <bcrypt.h>
#include <charconv>

using namespace procglass::windows::detail::direct;
using namespace procglass::windows::detail::direct::ada;
namespace {
bool readMask(const char* arg, Word limit, Word& mask) {
    const auto end = arg + std::strlen(arg);
    const auto result = std::from_chars(arg, end, mask);
    return result.ec == std::errc{} && result.ptr == end && mask < (1u << limit);
}

// The Linux traces supply graphics facts, not WDDM request envelopes.
// Project the global SM order onto the two fields returned by 0x2080120f.
// Leave ordinal order and physical mask indexing to production discovery.
struct Trace {
    Word gpcs{}, smCount{};
    std::array<Word, maxGroups> tpcs{};
    std::array<Word, maxGroups> physical{};
    std::array<std::array<Word, 2>, maxGroups * topology::maxTpcs> pairs{};

    bool submit(topology::Query& request) const {
        auto& p = request.payload;
        request.received = request.status = 1;
        switch (request.fields[2]) {
        case topology::grInfo:
            p[2] = maxGroups;
            p[4] = topology::maxTpcs;
            p[6] = 2;
            return true;
        case topology::gpcMask:
            p[4] = gpcs;
            return true;
        case topology::tpcMask:
            if (p[4] >= tpcs.size())
                return false;
            p[5] = tpcs[p[4]];
            return true;
        case 0x20803801:
            if (request.fields[3] != 1928 || p[0] != static_cast<Word>(std::popcount(gpcs)) || p[1])
                return false;
            for (Word i = 0; i < p[0]; ++i) {
                auto* row = &p[2 + 5 * i];
                if (row[0] != 2 || row[1] || row[2] != i || row[3] || row[4])
                    return false;
                row[3] = physical[i];
            }
            return true;
        case topology::smMap:
            p[1024] = smCount;
            for (Word i = 0; i < smCount; ++i) {
                p[2 * i] = pairs[i / 2][0];
                p[2 * i + 1] = pairs[i / 2][1];
            }
            return true;
        default:
            return false;
        }
    }
};

// Without --trace, synthesize logical pairs for the mask boundary tests.
// When replaying, require every mapping entry to be supplied by the caller.
bool readLayout(std::span<char*> args, Layout& layout, bool replay) {
    constexpr Word masks = maxGroups + topology::maxFbps;
    if (args.size() < masks || (!replay && args.size() != masks))
        return false;
    Trace trace;
    Word logical{};
    for (Word g = 0; g < maxGroups; ++g) {
        if (!readMask(args[g], topology::maxTpcs, trace.tpcs[g]))
            return false;
        if (!trace.tpcs[g])
            continue;
        trace.gpcs |= 1u << g;
        const auto count = static_cast<Word>(std::popcount(trace.tpcs[g]));
        if (!replay) {
            trace.physical[logical] = g;
            for (Word t = 0; t < count; ++t)
                trace.pairs[trace.smCount / 2 + t] = {logical, t};
        }
        trace.smCount += 2 * count;
        ++logical;
    }
    if (replay) {
        const auto routes = args.subspan(masks);
        if (routes.size() != logical + trace.smCount)
            return false;
        for (Word i = 0; i < logical; ++i)
            if (!readMask(routes[i], 4, trace.physical[i]))
                return false;
        for (Word i = 0; i < trace.smCount; ++i)
            if (!readMask(routes[logical + i], 4, trace.pairs[i / 2][i % 2]))
                return false;
    }
    if (!topology::graphics(trace, layout) || layout.gpcs != trace.gpcs || layout.tpcs != trace.tpcs ||
        layout.smCount != trace.smCount)
        return false;
    // No memory queries in either trace. Use separate synthetic masks.
    for (Word g = 0; g < layout.subpartitions.size(); ++g) {
        if (!readMask(args[maxGroups + g], 2, layout.subpartitions[g]))
            return false;
        if (layout.subpartitions[g]) {
            layout.fbps |= 1u << g;
            layout.fbpas[g] = 1;
        }
    }
    return topology::valid(layout);
}

bool check(const Layout& layout, Output& output) {
    if (!Builder(layout).generate(output))
        return false;
    auto permuted = layout;
    std::reverse(permuted.mapping.begin(), permuted.mapping.begin() + permuted.smCount);
    if (!topology::valid(permuted) || !Builder(permuted).verify(output))
        return false;
    auto& plan = output.plan;
    auto rejectsChange = [&](Word& field) {
        field ^= 1;
        const bool rejected = !Builder(layout).verify(output);
        field ^= 1;
        return rejected;
    };
    if (!rejectsChange(output.operations[plan.used - 1].value) || !rejectsChange(plan.requests[plan.install].count) ||
        !rejectsChange(plan.graphics.back()))
        return false;

    if (layout.smCount == 144 && std::ranges::all_of(layout.subpartitions, [](Word m) { return m == 3; })) {
        using ShortSettings = Ada<maxSettings - 1>;
        using ShortBatches = Ada<maxSettings, maxBatches - 1>;
        ShortSettings::Output shortSettings;
        ShortBatches::Output shortBatches;
        if (plan.used != maxSettings || plan.count != maxBatches ||
            assembly::Assembler<ShortSettings>(layout).generate(shortSettings) ||
            assembly::Assembler<ShortBatches>(layout).generate(shortBatches))
            return false;
    }
    return true;
}

bool checkCache(const Layout& layout) {
    Key key{0x190, 2, 1, 42, layout};
    Image image, scratch;
    const auto bytes = std::as_bytes(std::span{&image, 1});
    for (Word id : {2u, 3u, 4u, 6u, 7u}) {
        key.implementation = id;
        if (!generate(key, image) || !restore(key, bytes, scratch) || std::memcmp(&image, &scratch, sizeof(Image)))
            return false;
    }
    auto miss = [&](Word& field) {
        field ^= 1;
        const bool rejected = !restore(key, bytes, scratch);
        field ^= 1;
        return rejected;
    };
    auto& program = image.program;
    auto& plan = program.plan;
    if (restore(key, bytes.first(bytes.size() - 1), scratch) || !miss(image.format) || !miss(image.revision) ||
        !miss(key.board) || !miss(key.driver) || !miss(key.implementation) || !miss(key.architecture) ||
        !miss(image.key.layout.mapping[0][1]) || !miss(plan.count) || !miss(plan.used) || !miss(plan.install) ||
        !miss(plan.start) || !miss(plan.requests[plan.start].first) || !miss(plan.requests[plan.install].count) ||
        !miss(plan.memory.back()) || !miss(plan.graphics.front()) || !miss(program.operations.back().mask) ||
        !miss(program.operations[plan.used - 1].value))
        return false;
    std::array<std::byte, sizeof(Image) + 1> oversized{};
    std::memcpy(oversized.data(), &image, sizeof(Image));
    if (restore(key, oversized, scratch))
        return false;
    if (layout.smCount > 2) {
        std::reverse(key.layout.mapping.begin(), key.layout.mapping.begin() + layout.smCount);
        if (!key.valid() || restore(key, bytes, scratch))
            return false;
        key.layout = layout;
    }
    // A plausible total with the wrong distribution must still miss.
    auto& share = *std::ranges::max_element(plan.graphics);
    --share;
    ++plan.memory.front();
    if (restore(key, bytes, scratch))
        return false;
    plan.count = UINT32_MAX;
    if (restore(key, bytes, scratch))
        return false;
    key.layout = {};
    return !generate(key, scratch) && !restore(key, bytes, scratch);
}

using procglass::Milliseconds;
using procglass::windows::detail::Calibration;
using namespace std::chrono_literals;

std::span<const unsigned char> packetBytes(std::span<const Fixture::Packet> record) {
    return {reinterpret_cast<const unsigned char*>(record.data()), record.size_bytes()};
}

bool checkPackets(const Layout& layout, const Output& program) {
    auto fixture = Fixture::prepare(layout, program, requiredCredits);
    if (!fixture || Fixture::prepare(layout, program, requiredCredits - 1) ||
        Fixture::prepare(layout, program, UINT16_MAX + 1u))
        return false;
    const auto& expected = fixture->expected;
    const auto record = fixture->trigger(7, 9'000'000'000, 42, 91);
    const auto partitions = expected.packets - layout.smCount - 1;
    const procglass::ga102::Reading wanted{7, 9'000'000'000, layout.smCount * 42ull * 128, partitions * 91ull * 128};
    if (FixtureFormat::decode(record, expected) != wanted)
        return false;
    std::ranges::reverse(record);
    if (FixtureFormat::decode(record, expected) != wanted || FixtureFormat::decode(record.subspan(1), expected))
        return false;
    auto bad = [&](Word& field, Word value) {
        const auto old = std::exchange(field, value);
        const bool rejected = !FixtureFormat::decode(record, expected);
        field = old;
        return rejected;
    };
    auto& sm = record.back();
    auto& memory = record[1];
    if (!bad(sm.magic, 0) || !bad(sm.source, 0) || !bad(sm.source, UINT32_MAX) || !bad(sm.high, 1) ||
        !bad(sm.sequence, 8) || !bad(sm.source, record[record.size() - 2].source) || !bad(memory.source, 0x601) ||
        !bad(record[0].sequence, 0))
        return false;
    // The full layout includes group 8 and group 0 at the same lane.
    for (auto& packet : record)
        if (packet.source >= 0x500 && packet.source < 0x600 && !bad(packet.source, packet.source - 0x100))
            return false;
    auto starved = expected;
    starved.smCredits[(sm.source - 0x400) / 32] = 0;
    if (FixtureFormat::decode(record, starved))
        return false;
    starved = expected;
    starved.memoryCredits[(memory.source - 0x600) / 32] = 0;
    if (FixtureFormat::decode(record, starved))
        return false;
    memory.low = memory.high = UINT32_MAX;
    auto wide = FixtureFormat::decode(record, expected);
    if (!wide || wide->dramBytes != (2ull * UINT32_MAX + (partitions - 1) * 91ull) * 128)
        return false;
    return true;
}

constexpr Calibration anchor{10'000'000'000, 3'000'000'000};
constexpr std::uint64_t period = 100'000'000;

bool checkLoss(Fixture fixture) {
    ReplayDecoder fresh({}, anchor, fixture);
    const Calibration first{anchor.gpuNs + period, anchor.qpcNs + period};
    const auto bytes = packetBytes(fixture.trigger(1, first.gpuNs, 75, 35));
    const auto initial = fresh.drain({100ms, 100ms}, first, bytes);
    if (!initial || !initial->empty() || !fresh.complete())
        return false;
    const Calibration next{first.gpuNs + period, first.qpcNs + period};
    const procglass::windows::ClockReading now{200ms, 200ms};
    auto fails = [&](Word sequence, std::uint64_t end, Word load, bool overflow = false) {
        auto copy = fresh;
        const auto data = packetBytes(fixture.trigger(sequence, end, load, 0));
        return !copy.drain(now, next, data, overflow) && !copy.complete() &&
               !copy.drain(now, next, packetBytes(fixture.trigger(2, next.gpuNs, 1, 1)));
    };
    if (!fails(1, next.gpuNs, 1) || !fails(3, next.gpuNs, 1) || !fails(2, next.gpuNs - 1, 1) ||
        !fails(2, next.gpuNs, 101) || !fails(2, next.gpuNs, 1, true))
        return false;
    auto copy = fresh;
    const auto data = packetBytes(fixture.trigger(2, next.gpuNs, 85, 15));
    auto partial = copy.drain(now, next, data.first(data.size() - 1));
    if (!partial || !partial->empty() || copy.complete())
        return false;
    copy = fresh;
    if (copy.drain({200ms, 120ms}, next, data))
        return false;
    copy = fresh;
    for (Word i = 2; i <= 5; ++i) {
        const auto elapsed = Milliseconds{100 * i};
        const Calibration stamp{anchor.gpuNs + i * period, anchor.qpcNs + i * period};
        const auto idle = copy.drain({elapsed, elapsed}, stamp, {});
        if (i < 5 ? (!idle || !idle->empty()) : bool(idle))
            return false;
    }
    copy = fresh;
    std::array<unsigned char, 4 * sizeof(fixture.packets) + 1> oversized{};
    if (copy.drain(now, next, oversized))
        return false;
    // Even a valid first row in a drain must not escape after a later error.
    std::memcpy(oversized.data(), data.data(), data.size());
    std::memcpy(oversized.data() + data.size(), data.data(), data.size());
    return !fresh.drain(now, next, std::span(oversized).first(data.size() * 2));
}

bool checkStream(const Layout& layout, const Output& program) {
    auto fixture = Fixture::prepare(layout, program, requiredCredits);
    if (!fixture || !checkLoss(*fixture))
        return false;
    ReplayDecoder decoder({}, anchor, *fixture);
    const Word triggers = layout.smCount == 144 ? 3001 : 8;
    allocations = 0;
    counting = true;
    bool ok = true;
    for (Word i = 1; i <= triggers && ok; ++i) {
        const auto execution = i % 2 ? 80u : 20u;
        const auto elapsed = Milliseconds{100 * i};
        const Calibration stamp{anchor.gpuNs + i * period, anchor.qpcNs + i * period};
        auto record = fixture->trigger(i, stamp.gpuNs, execution, 100 - execution);
        if (i % 2)
            std::ranges::reverse(record);
        const auto bytes = packetBytes(record);
        const auto split = (i * 43) % bytes.size();
        const auto start = decoder.drain({elapsed, elapsed}, stamp, bytes.first(split));
        if (!start || !start->empty()) {
            ok = false;
            break;
        }
        const auto rows = decoder.drain({elapsed + 50ms, elapsed + 50ms},
                                        {stamp.gpuNs + period / 2, stamp.qpcNs + period / 2}, bytes.subspan(split));
        ok = rows && decoder.complete() && rows->size() == (i == 1 ? 0u : 1u);
        if (ok && i > 1) {
            const auto& row = rows->front();
            ok = row.begin == elapsed - 100ms && row.end == elapsed &&
                 std::abs(row.execution - execution / 100.) < 1e-10 &&
                 std::abs(row.bandwidth - (100 - execution) / 100.) < 1e-10;
        }
    }
    counting = false;
    return ok && !allocations;
}

bool report(const Output& output) {
    // Match Python's little-endian triples followed by batch pairs. Include
    // only used entries, never padding, credit arrays or scratch capacity.
    static_assert(std::endian::native == std::endian::little && sizeof(Setting) == 12 && sizeof(Batch) == 8);
    const auto& plan = output.plan;
    const auto settingBytes = plan.used * sizeof(Setting), requests = plan.count * sizeof(Batch);
    std::array<BYTE, maxSettings * sizeof(Setting) + maxBatches * sizeof(Batch)> bytes;
    std::memcpy(bytes.data(), output.operations.data(), settingBytes);
    std::memcpy(bytes.data() + settingBytes, plan.requests.data(), requests);
    std::array<BYTE, 32> digest{};
    if (BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0, bytes.data(), static_cast<ULONG>(settingBytes + requests),
                   digest.data(), static_cast<ULONG>(digest.size())) < 0)
        return false;
    for (auto byte : digest)
        std::printf("%02x", static_cast<unsigned>(byte));
    std::printf(" %u %u %u %u", plan.used, plan.count, plan.install, plan.start);
    for (Word n : plan.graphics)
        std::printf(" %u", n);
    for (Word n : plan.memory)
        std::printf(" %u", n);
    std::puts("");
    return true;
}
} // namespace

int main(int argc, char** argv) {
    Layout layout{};
    auto args = std::span(argv + 1, static_cast<size_t>(argc - 1));
    const bool replay = !args.empty() && std::string_view(args.front()) == "--trace";
    if (!readLayout(args.subspan(replay ? 1 : 0), layout, replay))
        return 2;
    Output output;
    if (!check(layout, output) || !checkCache(layout) || !checkPackets(layout, output) ||
        !checkStream(layout, output) || !report(output))
        return 1;
    if (replay) {
        for (Word i = 0; i < layout.smCount; ++i)
            std::printf("%u %u\n", layout.mapping[i][0], layout.mapping[i][1]);
    }
    return 0;
}
