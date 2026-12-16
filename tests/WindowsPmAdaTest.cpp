// Offline comparison only. No driver transport, cache or loadable profile.
#include "collect/windows/NvidiaDirectAssembler.hpp"
#include <bcrypt.h>
#include <charconv>
#include <type_traits>

using namespace procglass::windows::detail::direct;
namespace {
constexpr Word maxGroups = 12, maxSettings = 6598, maxBatches = 81;
using Layout = topology::PhysicalLayout<maxGroups>;

// Separate storage prevents the comparison from reaching the live GA102 API.
template <Word Settings, Word Batches> struct Candidate {
    static constexpr Word capacity = Settings;
    std::array<Setting, Settings> operations{};
    struct Plan {
        std::array<Batch, Batches> requests{};
        std::array<Word, maxGroups> graphics{};
        std::array<Word, topology::maxFbps> memory{};
        Word count{}, used{}, start{}, install{};
        bool operator==(const Plan&) const = default;
    } plan{};
};

template <Word Settings = maxSettings, Word Batches = maxBatches> struct Ada {
    using Output = Candidate<Settings, Batches>;
    static constexpr Word groups = maxGroups;
    // The pinned GA102 seed shares the two routes, memory source and unit
    // controls with the Ada hypothesis. Replace the system lanes and SM tag.
    static constexpr auto fixed = [] {
        std::array<Word, 12> lanes{0, 1, 2, 3, 14, 15, 18, 19, 21, 20, 16, 17};
        for (auto& lane : lanes)
            lane += assembly::seed::fixed[0];
        return lanes;
    }();
    static constexpr auto sm = [] {
        auto rows = std::to_array(assembly::seed::sm);
        static_assert(assembly::seed::sm[26].value == 0x500);
        rows[26].value = 0x400;
        return rows;
    }();

    static bool accepts(const Layout&, const Output& output) {
        const auto& plan = output.plan;
        return plan.used <= Settings && plan.count <= Batches && plan.install < plan.start && plan.start < plan.count &&
               plan.count - plan.start >= 6;
    }
};

using Output = Ada<>::Output;
using Builder = assembly::Assembler<Ada<>>;
static_assert(!std::is_convertible_v<Output*, Profile*>);

bool readMask(const char* arg, Word limit, Word& mask) {
    const auto end = arg + std::strlen(arg);
    const auto result = std::from_chars(arg, end, mask);
    return result.ec == std::errc{} && result.ptr == end && mask < (1u << limit);
}

bool readLayout(char** args, Layout& layout) {
    for (Word g = 0; g < maxGroups; ++g) {
        if (!readMask(*args++, topology::maxTpcs, layout.tpcs[g]))
            return false;
        if (!layout.tpcs[g])
            continue;
        layout.gpcs |= 1u << g;
        const auto count = static_cast<Word>(std::popcount(layout.tpcs[g]));
        for (Word t = 0; t < count; ++t)
            for (Word i = 0; i < topology::smsPerTpc; ++i)
                layout.mapping[layout.smCount++] = {g, t};
    }
    for (Word g = 0; g < layout.subpartitions.size(); ++g) {
        if (!readMask(*args++, 2, layout.subpartitions[g]))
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

bool report(const Output& output) {
    // Match Python's little-endian triples followed by batch pairs. Include
    // only used entries, never padding, credit arrays or scratch capacity.
    static_assert(std::endian::native == std::endian::little && sizeof(Setting) == 12 && sizeof(Batch) == 8);
    const auto& plan = output.plan;
    const auto settings = plan.used * sizeof(Setting), requests = plan.count * sizeof(Batch);
    std::array<BYTE, maxSettings * sizeof(Setting) + maxBatches * sizeof(Batch)> bytes;
    std::memcpy(bytes.data(), output.operations.data(), settings);
    std::memcpy(bytes.data() + settings, plan.requests.data(), requests);
    std::array<BYTE, 32> digest{};
    if (BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0, bytes.data(), static_cast<ULONG>(settings + requests),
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
    if (argc != static_cast<int>(1 + maxGroups + topology::maxFbps) || !readLayout(argv + 1, layout))
        return 2;
    Output output;
    return check(layout, output) && report(output) ? 0 : 1;
}
