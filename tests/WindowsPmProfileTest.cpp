#include "collect/windows/GpuSampler.hpp"
#include "collect/windows/NvidiaDirectRecords.hpp"
#include "collect/windows/Recorder.hpp"
#include "collect/windows/WddmClients.hpp"

#include "WindowsPmReport.hpp"
#include "collect/windows/NvidiaDirectProfile.hpp"

#include <fstream>
#include <random>

using namespace procglass::windows::detail::direct;
namespace fs = std::filesystem;
namespace {
// A complete stream fixture is built from physical masks, independent of
// the generator's sweep order. Exercise a split trigger and device rates.
bool decodeLayout(const Target& target) {
    using namespace procglass;
    using namespace procglass::windows::detail;
    using namespace std::chrono_literals;
    const auto sources = target.sources();
    std::array<ga102::Packet, DirectDecoder::maxPackets> packets{};
    size_t count{};
    for (Word group = 0; group < 6; ++group)
        for (Word bit = 0; bit < 2; ++bit)
            if (target.layout.subpartitions[group] & (1u << bit))
                packets[count++] = {0, (0x0c0102 + group * 32 + bit) << 8, 3, 4};
    const auto memory = count;
    for (Word group = 0; group < 7; ++group)
        for (Word slot = 0; slot < 12; ++slot)
            if (target.layout.tpcs[group] & (1u << (slot % 6)))
                packets[count++] = {0, (0x0a0102 + group * 32 + slot) << 8, 9};
    if (count + 1 != sources.packets)
        return false;
    constexpr std::uint64_t origin = 1'000'000'000;
    DirectDecoder decoder({}, {origin, origin}, {target.executionRate(), target.bandwidthRate()}, sources);
    for (Word seq = 1; seq <= 2; ++seq) {
        const auto now = 100ms * seq;
        const auto end = origin + DirectDecoder::period * seq;
        for (size_t i = 0; i < count; ++i)
            packets[i][6] = seq;
        packets[count] = {0, 0x0e00ff00, 0, 0, seq, 0, static_cast<Word>(end - 20'000'000)};
        const auto bytes =
            std::span(reinterpret_cast<const unsigned char*>(packets.data()), sources.packets * sizeof(ga102::Packet));
        const auto first = decoder.drain({now, now}, {end, end}, bytes.first(bytes.size() - 7));
        if (!first || !first->empty())
            return false;
        const auto rows = decoder.drain({now + 50ms, now + 50ms}, {end + 50'000'000, end + 50'000'000}, bytes.last(7));
        if (!rows || rows->size() != seq - 1)
            return false;
        if (seq == 2 && (std::abs(rows->front().execution -
                                  target.layout.smCount * 9 * 128 / (target.executionRate() * 0.1)) > 1e-14 ||
                         std::abs(rows->front().bandwidth - memory * 7 * 128 / (target.bandwidthRate() * 0.1)) > 1e-14))
            return false;
    }
    packets[0] = packets[1];
    return !ga102::decode(std::span(packets).first(sources.packets), sources);
}

bool alternatives(Target target, const Profile& reference, const fs::path& path) {
    Profile other;
    auto& layout = target.layout;
    // Same population, different physical slots. Two SM blocks of 34
    // operations and six auxiliary operations must move.
    layout.tpcs[0] = 0x3d;
    if (resolveProfile(target, path, other) != ProfileSource::generated || other.matchesReference() ||
        !other.wellFormed() || other.plan != reference.plan || !decodeLayout(target))
        return false;
    Word changed{};
    for (size_t i = 0; i < other.plan.used; ++i)
        changed += reference.operations[i] != other.operations[i];
    if (changed != 74 || saveProfile(target, path, reference))
        return false;

    const auto map = [&] {
        layout.mapping = {};
        layout.smCount = 0;
        for (Word g = 0; g < 7; ++g)
            for (int i = 0; i < std::popcount(layout.tpcs[g]); ++i)
                for (Word half = 0; half < 2; ++half)
                    layout.mapping[layout.smCount++] = {g, static_cast<Word>(i)};
        target.cores = 128 * layout.smCount;
    };
    layout.tpcs.fill(63);
    map();
    if (resolveProfile(target, path, other) != ProfileSource::generated || other.plan.used != 4232 ||
        !other.wellFormed() || target.sources().packets != 97 || !decodeLayout(target))
        return false;

    // Sparse physical groups, one partial memory group and a different clock.
    layout.gpcs &= ~(1u << 3);
    layout.tpcs[3] = 0;
    layout.fbps &= ~(1u << 1);
    layout.fbpas[1] = layout.subpartitions[1] = 0;
    layout.subpartitions[4] = 2;
    map();
    target.busWidth = 9 * 32;
    target.smMHz = 1800;
    target.memoryMHz = 8000;
    if (resolveProfile(target, path, other) != ProfileSource::generated || !other.wellFormed() ||
        other.plan.graphics[3] || other.plan.memory[1] || !other.plan.memory[4] ||
        other.plan.start >= reference.plan.start || target.sources().packets != 82 || !decodeLayout(target) ||
        !saveProfile(target, path, other) || resolveProfile(target, path, other) != ProfileSource::cached)
        return false;
    ++other.operations[12].offset;
    if (saveProfile(target, path, other))
        return false;
    ++target.cores;
    if (resolveProfile(target, path, other) != ProfileSource::rejected)
        return false;
    --target.cores;
    target.busWidth += 32;
    return resolveProfile(target, path, other) == ProfileSource::rejected;
}

// Exercise production validation, assembly, cache replacement and decoding.
// Report the actual settings and batches by digest for an independent expansion.
bool amperePrograms(const fs::path& path) {
    struct Case {
        Word implementation;
        std::array<Word, 7> tpcs;
        std::array<Word, 6> memory;
    };
    for (const auto& test : {Case{4, {15, 15, 15, 15, 15, 15}, {3, 3, 3, 3}},
                             Case{4, {15, 7, 0, 15, 13, 15}, {3, 0, 3, 2}}, Case{6, {31, 31, 31}, {3, 3, 3}},
                             Case{6, {31, 27, 31}, {3, 3}}, Case{7, {31, 31}, {3, 3}}, Case{7, {30, 29}, {1, 3}}}) {
        Target target{1, 2, 3, 4, 5, 6, 0, {"GPU-test"}, {"bios"}, 0x170, test.implementation, 0, 1750, 7000};
        auto& layout = target.layout;
        layout.tpcs = test.tpcs;
        layout.subpartitions = test.memory;
        for (Word g = 0; g < test.tpcs.size(); ++g) {
            if (test.tpcs[g])
                layout.gpcs |= 1u << g;
            for (int i = 0; i < 2 * std::popcount(test.tpcs[g]); ++i)
                layout.mapping[layout.smCount++] = {g, static_cast<Word>(i / 2)};
        }
        for (Word g = 0; g < test.memory.size(); ++g) {
            if (test.memory[g]) {
                layout.fbps |= 1u << g;
                layout.fbpas[g] = 1;
            }
            target.busWidth += 32 * std::popcount(test.memory[g]);
        }
        target.cores = 128 * layout.smCount;
        Profile output;
        if (resolveProfile(target, path, output) != ProfileSource::generated || !saveProfile(target, path, output) ||
            resolveProfile(target, path, output) != ProfileSource::cached || !decodeLayout(target) || !report(output))
            return false;
        // A cached program cannot authorize a different chip or invalid clock.
        target.implementation = 0;
        if (resolveProfile(target, path, output) != ProfileSource::rejected)
            return false;
        target.implementation = test.implementation;
        target.smMHz = 0;
        if (resolveProfile(target, path, output) != ProfileSource::rejected)
            return false;
    }
    return true;
}

bool offline(const fs::path& path) {
    Profile first, second;
    Target target{1,         2,     3, 4,     5,    6,    0,   {"GPU-synthetic"},
                  {"bios1"}, 0x170, 2, 10240, 2100, 9501, 384, topology::expectedLayout};
    if (target.executionRate() != 21504000000000. || target.bandwidthRate() != 912096000000.)
        return false;
    if (resolveProfile(target, path, first) != ProfileSource::generated || !first.matchesReference() ||
        fs::exists(path))
        return false;
    if (!saveProfile(target, path, first) || fs::file_size(path) > 65536 ||
        resolveProfile(target, path, second) != ProfileSource::cached || !second.matchesReference())
        return false;
    for (auto mutate :
         {+[](Target& t) { ++t.driver; }, +[](Target& t) { ++t.device; }, +[](Target& t) { ++t.subsystem; },
          +[](Target& t) { ++t.bus; }, +[](Target& t) { ++t.uuid[5]; }, +[](Target& t) { ++t.bios[4]; },
          +[](Target& t) { ++t.smMHz; }, +[](Target& t) { ++t.memoryMHz; }}) {
        auto other = target;
        mutate(other);
        if (resolveProfile(other, path, second) != ProfileSource::generated || !second.matchesReference())
            return false;
    }
    auto wrong = target;
    wrong.implementation = 4;
    if (resolveProfile(wrong, path, second) != ProfileSource::rejected)
        return false;
    wrong = target;
    std::swap(wrong.layout.mapping[0], wrong.layout.mapping[2]);
    if (resolveProfile(wrong, path, second) != ProfileSource::rejected)
        return false;
    second.operations[124].value ^= 1;
    if (second.matchesReference() || saveProfile(target, path, second))
        return false;
    second = first;
    ++second.plan.requests[22].count;
    if (second.matchesReference() || saveProfile(target, path, second) ||
        resolveProfile(target, path, second) != ProfileSource::cached)
        return false;

    // Damage the encrypted record, then exercise replacement and size bounds.
    {
        std::fstream file(path, std::ios::in | std::ios::out | std::ios::binary);
        file.seekg(-1, std::ios::end);
        const auto last = file.get();
        file.seekp(-1, std::ios::end);
        if (!file.put(static_cast<char>(last ^ 1)))
            return false;
    }
    if (resolveProfile(target, path, second) != ProfileSource::generated || !second.matchesReference() ||
        !saveProfile(target, path, second) || resolveProfile(target, path, first) != ProfileSource::cached)
        return false;
    for (auto size : {0, 17, 65537}) {
        fs::resize_file(path, size);
        if (resolveProfile(target, path, second) != ProfileSource::generated || !second.matchesReference())
            return false;
    }
    return resolveProfile(target, {}, first) == ProfileSource::generated && !saveProfile(target, {}, first) &&
           alternatives(target, first, path);
}

// Explicit opt-in only. Start two independent short sessions in a private
// temporary directory. No settings, tray, sustained workload or power events.
bool live(const fs::path& path) {
    using procglass::windows::Recorder;
    std::vector<procglass::GpuAdapter> adapters;
    procglass::windows::GpuSampler gpu(adapters);
    const auto ids = procglass::windows::WddmClients(gpu).adapters();
    Target target;
    std::string selected;
    for (size_t i = 0; i < adapters.size() && i < ids.size(); ++i) {
        Device device;
        if (!ids[i] || std::ranges::count(ids, ids[i]) != 1 || !identify(device, ids[i], adapters[i].id, target))
            continue;
        if (!selected.empty())
            return false; // The unattended smoke test must be unambiguous.
        selected = adapters[i].id;
    }
    if (selected.empty())
        return false;
    const procglass::GraphLayout graphs{std::vector<procglass::GraphSpec>{{procglass::Resource::gpu, selected}}};
    fs::file_time_type modified;
    for (int pass = 0; pass < 2; ++pass) {
        auto recorder = Recorder::start(false, graphs, {}, false, nullptr, path);
        if (!recorder || !(*recorder)->canOfferNvidiaProfile())
            return false;
        (*recorder)->setNvidiaCounters(true);
        const auto deadline = GetTickCount64() + 3000;
        while (!(*recorder)->statistics().nvidiaActive && GetTickCount64() < deadline)
            Sleep(25);
        if (!(*recorder)->statistics().nvidiaActive)
            return false;
        recorder->reset();
        Profile profile;
        if (resolveProfile(target, path, profile) != ProfileSource::cached)
            return false;
        if (pass && modified != fs::last_write_time(path))
            return false;
        modified = fs::last_write_time(path);
        std::printf("session=%d sms=%u packets=%u settings=%u requests=%u valid_cache=1\n", pass + 1,
                    target.layout.smCount, target.sources().packets, profile.plan.used, profile.plan.count);
    }
    return true;
}
} // namespace

int main(int argc, char** argv) {
    const auto root = fs::temp_directory_path() / ("procglass-profile-" + std::to_string(std::random_device{}()));
    if (!fs::create_directory(root))
        return 1;
    const auto path = root / "profile.bin";
    const bool success = argc == 1 ? offline(path)
                         : argc == 2 && std::string_view(argv[1]) == "--ampere"
                             ? amperePrograms(path)
                             : argc == 2 && std::string_view(argv[1]) == "--live" && live(path);
    std::error_code error;
    fs::remove(path, error);
    return success && fs::remove(root, error) ? 0 : 1;
}
