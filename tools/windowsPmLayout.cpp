// Read-only diagnostic for the same single GA102 board type and 616.64 as
// Device::open. No profiling object, counter program, stream or CUDA context.
#include "collect/windows/NvidiaDirectDriver.hpp"

#include <bit>

using namespace procglass::windows::detail::direct;
namespace {
// NV2080 GET controls and inline parameter sizes from ctrl2080gr.h and
// ctrl2080fb.h. The WDDM subdevice selector is specific to this driver.
constexpr Word subdevice = 0xff030000;
constexpr Word grInfo = 0x20801228, gpcMask = 0x2080122a, tpcMask = 0x2080122b, smMap = 0x2080120f;
constexpr Word fbInfo = 0x20801303, fbLayout = 0x20801346;
constexpr Word fbpaQuery = 4, subpartitionQuery = 10;
constexpr Word maxGpcs = 7, maxTpcs = 6, maxFbps = 6, smsPerTpc = 2;
// The largest response holds 512 pairs, a count, padding and a 16-byte route.
using Query = DriverRequest<1030>;
static_assert(sizeof(Query) == 4188 && offsetof(Query, payload) == 68);

struct Layout {
    Word gpcs{}, fbps{}, smCount{};
    std::array<Word, maxGpcs> tpcs{};
    std::array<Word, maxFbps> fbpas{}, subpartitions{};
    std::array<std::array<Word, 2>, maxGpcs * maxTpcs * smsPerTpc> mapping{};
};

Query query(Word command, Word bytes) {
    return {.bytes = 68 + bytes, .operation = control, .fields = {0, subdevice, command, bytes}};
}

template <class Transport> bool read(Transport& device, Query& q) {
    const auto fields = q.fields;
    const auto bytes = q.bytes;
    return device.submit(q) && q.received == 1 && q.status == 1 && q.operation == control && q.bytes == bytes &&
           q.fields == fields; // Also checks the RM result in fields[4].
}

template <class Transport, size_t N> bool info(Transport& device, Query& q, const std::array<Word, N>& keys) {
    q.payload[0] = static_cast<Word>(N);
    for (size_t i = 0; i < N; ++i)
        q.payload[1 + i * 2] = keys[i];
    if (!read(device, q) || q.payload[0] != N)
        return false;
    for (size_t i = 0; i < N; ++i)
        if (q.payload[1 + i * 2] != keys[i])
            return false;
    return true;
}

template <class Transport> bool graphics(Transport& device, Layout& layout) {
    // Limit interpretation to the observed GA102 geometry with all GPCs present.
    auto gr = query(grInfo, 528);
    if (!info(device, gr, std::array{0x14u, 0x17u, 0x20u}) || gr.payload[2] != maxGpcs || gr.payload[4] != maxTpcs ||
        gr.payload[6] != smsPerTpc)
        return false;
    auto gpc = query(gpcMask, 24);
    if (!read(device, gpc) || gpc.payload[4] != (1u << maxGpcs) - 1)
        return false;
    layout.gpcs = gpc.payload[4];
    Word count{};
    for (Word i = 0; i < maxGpcs; ++i) {
        auto tpc = query(tpcMask, 24);
        tpc.payload[4] = i;
        if (!read(device, tpc) || tpc.payload[4] != i || !tpc.payload[5] || tpc.payload[5] >= (1u << maxTpcs))
            return false;
        layout.tpcs[i] = tpc.payload[5];
        count += static_cast<Word>(std::popcount(layout.tpcs[i])) * smsPerTpc;
    }
    auto map = query(smMap, 4120);
    if (!read(device, map) || map.payload[1024] != count)
        return false;
    layout.smCount = count;
    // The returned TPC number is an ordinal among the enabled bits of this GPC.
    std::array<Word, maxGpcs> seen{};
    for (Word i = 0; i < count; ++i) {
        const Word group = map.payload[2 * i], ordinal = map.payload[2 * i + 1];
        if (group >= maxGpcs || ordinal >= static_cast<Word>(std::popcount(layout.tpcs[group])))
            return false;
        layout.mapping[i] = {group, ordinal};
        if (i % 2 == 0) {
            if (seen[group] & (1u << ordinal))
                return false;
            seen[group] |= 1u << ordinal;
        } else if (layout.mapping[i] != layout.mapping[i - 1])
            return false;
    }
    return true;
}

template <class Transport> bool memory(Transport& device, Layout& layout) {
    auto fb = query(fbInfo, 1028);
    if (!info(device, fb, std::array{0x19u, 0x1au, 4u, 0x14u}) || fb.payload[2] != maxFbps ||
        fb.payload[4] != (1u << maxFbps) - 1 || fb.payload[6] != maxFbps || fb.payload[8] != fb.payload[4])
        return false;
    layout.fbps = fb.payload[4];
    // FB_GET_FS_INFO has a separate status in every 32-byte query. A successful
    // escape and RM status alone do not guarantee that any data was returned.
    auto fs = query(fbLayout, 3848);
    constexpr Word entries = maxFbps * 2;
    fs.payload[0] = entries;
    for (Word i = 0; i < entries; ++i) {
        auto* row = &fs.payload[2 + 8 * i];
        row[0] = i % 2 ? subpartitionQuery : fbpaQuery;
        row[2] = i / 2;
    }
    if (!read(device, fs) || fs.payload[0] != entries)
        return false;
    for (Word i = 0; i < entries; ++i) {
        const auto* row = &fs.payload[2 + 8 * i];
        if (row[0] != (i % 2 ? subpartitionQuery : fbpaQuery) || row[1] || row[2] != i / 2)
            return false;
        if (i % 2) {
            if (!row[3] || row[3] > 3)
                return false;
            layout.subpartitions[i / 2] = row[3];
        } else {
            if (row[3] != 1)
                return false;
            layout.fbpas[i / 2] = row[3];
        }
    }
    return true;
}

template <class Transport> bool discover(Transport& device, Layout& result) {
    Layout layout{};
    if (!graphics(device, layout) || !memory(device, layout))
        return false;
    result = layout;
    return true;
}

void print(const Layout& layout) {
    const auto list = [](std::span<const Word> masks) {
        for (size_t i = 0; i < masks.size(); ++i)
            std::printf("%s%u", i ? "," : "", masks[i]);
    };
    std::printf("{\"gpc\":%u,\"tpc\":[", layout.gpcs);
    list(layout.tpcs);
    std::printf("],\"fbp\":%u,\"fbpa\":[", layout.fbps);
    list(layout.fbpas);
    std::printf("],\"subp\":[");
    list(layout.subpartitions);
    std::printf("],\"sm\":[");
    for (Word i = 0; i < layout.smCount; ++i)
        std::printf("%s[%u,%u]", i ? "," : "", layout.mapping[i][0], layout.mapping[i][1]);
    std::puts("]}");
}

// Deliberately put the missing pair in a different position than on the host.
struct Fixture {
    Word failAt{}, calls{};
    enum class Fault { none, driver, shortReply, duplicate, mismatch, oversize, partial, reordered } fault{};
    bool submit(Query& q) {
        const auto cmd = q.fields[2];
        if (++calls == failAt || q.operation != control || q.fields[0] || q.fields[1] != subdevice ||
            q.fields[3] + 68 != q.bytes)
            return false;
        q.received = q.status = 1;
        auto& p = q.payload;
        switch (cmd) {
        case grInfo:
            if (fault == Fault::driver)
                q.fields[4] = 1;
            p[2] = 7;
            p[4] = 6;
            p[6] = 2;
            return q.fields[3] == 528;
        case gpcMask:
            p[4] = 127;
            return q.fields[3] == 24;
        case tpcMask:
            p[5] = p[4] < 2 ? 0x3b : 0x3f;
            return q.fields[3] == 24;
        case smMap:
            if (fault == Fault::shortReply)
                q.bytes -= 4;
            for (Word i = 0; i < 80; ++i) {
                p[2 * i] = i < 20 ? i / 10 : 2 + (i - 20) / 12;
                p[2 * i + 1] = (i < 20 ? i % 10 : (i - 20) % 12) / 2;
            }
            p[1024] = fault == Fault::oversize ? 513 : 80;
            if (fault == Fault::duplicate)
                p[5] = p[7] = 0;
            if (fault == Fault::mismatch)
                p[3] = 1;
            return q.fields[3] == 4120;
        case fbInfo:
            p[2] = p[6] = 6;
            p[4] = p[8] = 63;
            return q.fields[3] == 1028;
        case fbLayout:
            if (p[0] != 12 || q.fields[3] != 3848)
                return false;
            for (Word i = 0; i < 12; ++i) {
                auto* row = &p[2 + 8 * i];
                if (row[0] != (i % 2 ? 10u : 4u) || row[2] != i / 2)
                    return false;
                row[3] = i % 2 ? 3 : 1;
            }
            if (fault == Fault::partial)
                p[2 + 8 * 11 + 1] = 0x56;
            if (fault == Fault::reordered)
                p[2 + 8 * 11 + 2] = 0;
            return true;
        default:
            return false;
        }
    }
};

bool selfTest() {
    Fixture good;
    Layout result{};
    if (!discover(good, result) || good.calls != 12 || result.smCount != 80 || result.tpcs[1] != 0x3b ||
        result.mapping[79] != std::array{6u, 5u} || result.subpartitions[5] != 3)
        return false;
    auto rejected = [](Fixture fake) {
        Layout empty{};
        return !discover(fake, empty) && !empty.smCount && !empty.fbps && !empty.gpcs;
    };
    for (Word i = 1; i <= good.calls; ++i)
        if (!rejected(Fixture{.failAt = i}))
            return false;
    using enum Fixture::Fault;
    for (auto fault : {driver, shortReply, duplicate, mismatch, oversize, partial, reordered})
        if (!rejected(Fixture{.fault = fault}))
            return false;
    return true;
}
} // namespace

int main(int argc, char** argv) {
    if (argc == 2 && std::string_view(argv[1]) == "--self-test")
        return selfTest() ? 0 : 1;
    if (argc != 2 || std::string_view(argv[1]) != "--read") {
        std::fputs("Use --read or --self-test.\n", stderr);
        return 2;
    }
    Device device;
    Layout layout{};
    if (!device.open() || !discover(device, layout) || !device.close()) {
        std::fputs("No complete layout for the tested adapter and driver.\n", stderr);
        return 1;
    }
    print(layout);
    return 0;
}
