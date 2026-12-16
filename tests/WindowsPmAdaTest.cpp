// Offline comparison only. No driver transport or live profile.
#include "collect/windows/NvidiaAdaProfile.hpp"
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
    return check(layout, output) && checkCache(layout) && report(output) ? 0 : 1;
}
