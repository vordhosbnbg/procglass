// Read-only chip and topology discovery. No profiler, stream or CUDA context.
#include "collect/windows/NvidiaDirectLayout.hpp"
#include <charconv>
#include <optional>

using namespace procglass::windows::detail::direct;
using namespace procglass::windows::detail::direct::topology;
namespace {
template <Word Groups> void print(const PhysicalLayout<Groups>& layout, [[maybe_unused]] Word implementation) {
    const auto list = [](std::span<const Word> masks) {
        for (size_t i = 0; i < masks.size(); ++i)
            std::printf("%s%u", i ? "," : "", masks[i]);
    };
    std::putchar('{');
    if constexpr (Groups == adaGroups)
        std::printf("\"chip\":\"AD10%u\",", implementation);
    else if (implementation != ga102Implementation)
        std::printf("\"chip\":\"GA10%u\",", implementation);
    std::printf("\"gpc\":%u,\"tpc\":[", layout.gpcs);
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
    bool sparse{};
    Word groups{maxGpcs}, lanes{maxTpcs}, partitions{maxFbps};
    enum class Fault {
        none,
        driver,
        shortReply,
        duplicate,
        mismatch,
        oversize,
        partial,
        reordered,
        highMask,
        mapSize,
        mapType,
        mapError,
        mapIndex,
        mapDuplicate,
        mapOutside,
        mapInactive,
        permuted,
        badLogical
    } fault{};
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
            p[2] = groups;
            p[4] = lanes;
            p[6] = 2;
            return q.fields[3] == 528;
        case gpcMask:
            p[4] = (1u << groups) - 1;
            if (sparse)
                p[4] &= ~(1u << 3);
            if (fault == Fault::highMask)
                p[4] |= 1u << groups;
            return q.fields[3] == 24;
        case tpcMask:
            if (sparse && p[4] == 3)
                return false;
            p[5] = groups == maxGpcs && p[4] < 2 ? 0x3b : (1u << lanes) - 1;
            return q.fields[3] == 24;
        case grLayout: {
            const Word count = groups - Word(sparse);
            if (q.fields[3] != 1928 || p[0] != count || p[1])
                return false;
            for (Word logical = 0; logical < count; ++logical) {
                auto* row = &p[2 + logical * 5];
                if (row[0] != 2 || row[1] || row[2] != logical || row[3] || row[4])
                    return false;
                row[3] = logical + Word(sparse && logical >= 3);
            }
            switch (fault) {
            case Fault::mapSize:
                --p[0];
                break;
            case Fault::mapType:
                ++p[2];
                break;
            case Fault::mapError:
                p[3] = 0x1b;
                break;
            case Fault::mapIndex:
                ++p[4];
                break;
            case Fault::mapDuplicate:
                p[5] = p[10];
                break;
            case Fault::mapOutside:
                p[5] = UINT32_MAX;
                break;
            case Fault::mapInactive:
                p[5] = 3;
                break;
            case Fault::permuted:
                std::swap(p[5], p[10]);
                break;
            default:
                break;
            }
            return true;
        }
        case smMap:
            if (fault == Fault::shortReply)
                q.bytes -= 4;
            if (groups != maxGpcs) {
                for (Word g = 0; g < groups - Word(sparse); ++g) {
                    for (Word sm = 0; sm < 2 * lanes; ++sm) {
                        const auto i = p[1024]++;
                        p[2 * i] = (fault == Fault::badLogical && i < 2) ? groups - Word(sparse) : g;
                        p[2 * i + 1] = sm / 2;
                    }
                }
                return q.fields[3] == 4120;
            }
            for (Word i = 0; i < 80; ++i) {
                p[2 * i] = i < 20 ? i / 10 : 2 + (i - 20) / 12;
                p[2 * i + 1] = (i < 20 ? i % 10 : (i - 20) % 12) / 2;
            }
            p[1024] = fault == Fault::oversize ? 513 : sparse ? 68 : 80;
            if (fault == Fault::duplicate)
                p[5] = p[7] = 0;
            if (fault == Fault::mismatch)
                p[3] = 1;
            return q.fields[3] == 4120;
        case fbInfo:
            p[2] = p[6] = partitions - Word(sparse);
            p[4] = p[8] = ((1u << partitions) - 1) & ~(Word(sparse) << 1);
            return q.fields[3] == 1028;
        case fbLayout:
            if (p[0] != 2 * (partitions - Word(sparse)) || q.fields[3] != 3848)
                return false;
            for (Word i = 0; i < p[0]; ++i) {
                auto* row = &p[2 + 8 * i];
                if (row[0] != (i % 2 ? 10u : 4u) || row[2] != i / 2 + (sparse && i >= 2))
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

bool adaTest() {
    using AdaLayout = PhysicalLayout<adaGroups>;
    for (Word id : {2u, 3u, 4u, 6u, 7u})
        if (!adaChip(0x190, id) || supportedChip(0x190, id))
            return false;
    if (adaChip(0x190, 5) || adaChip(ampere, 2))
        return false;
    AdaLayout layout{};
    Fixture full{.groups = 12};
    if (!discover(full, layout) || layout.smCount != 144 || layout.mapping[143] != std::array{11u, 5u})
        return false;
    Fixture sparse{.sparse = true, .groups = 12};
    if (!discover(sparse, layout) || layout.smCount != 132 || layout.tpcs[3] || layout.tpcs[11] != 63 ||
        layout.mapping[131] != std::array{11u, 5u} || layout.subpartitions[1])
        return false;
    Fixture smaller{.groups = 5};
    if (!discover(smaller, layout) || layout.smCount != 60 || layout.tpcs[5])
        return false;
    using enum Fixture::Fault;
    Fixture swapped{.groups = 5, .fault = permuted};
    if (!discover(swapped, layout) || layout.mapping[0][0] != 1 || layout.mapping[12][0] != 0)
        return false;
    const auto previous = layout;
    for (auto fault : {mapSize, mapType, mapError, mapIndex, mapDuplicate, mapOutside, mapInactive, badLogical}) {
        Fixture bad{.sparse = true, .groups = 12, .fault = fault};
        if (discover(bad, layout) || layout != previous)
            return false;
    }
    Fixture tooWide{.groups = 13}, badMask{.groups = 5, .fault = Fixture::Fault::highMask};
    if (discover(tooWide, layout) || discover(badMask, layout) || layout != previous)
        return false;
    // The small desktop layout still rejects different physical maxima.
    Layout live{};
    return !discover(full, live) && !discover(smaller, live) && live == Layout{};
}

bool selfTest() {
    Fixture sparse{.sparse = true};
    Layout reduced{};
    if (!discover(sparse, reduced) || reduced.smCount != 68 || reduced.tpcs[3] || reduced.subpartitions[1] ||
        reduced.subpartitions[5] != 3 || reduced.mapping[67][0] != 6)
        return false;
    Fixture good;
    Layout result{};
    if (!discover(good, result) || good.calls != 13 || result.smCount != 80 || result.tpcs[1] != 0x3b ||
        result.mapping[79] != std::array{6u, 5u} || result.subpartitions[5] != 3)
        return false;
    auto accepts = [](const Layout& expected) {
        Fixture device;
        return matches(device, expected);
    };
    if (!accepts(result))
        return false;
    auto changed = result;
    changed.tpcs[0] = 0x3e;
    if (accepts(changed))
        return false;
    changed = result;
    std::swap(changed.mapping[0], changed.mapping[2]);
    std::swap(changed.mapping[1], changed.mapping[3]);
    if (accepts(changed))
        return false;
    changed = result;
    changed.subpartitions[5] = 1;
    if (accepts(changed))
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
    for (auto [id, groups, lanes, fbps] :
         {std::array{4u, 6u, 4u, 4u}, std::array{6u, 3u, 5u, 3u}, std::array{7u, 2u, 5u, 2u}}) {
        Fixture device{.groups = groups, .lanes = lanes, .partitions = fbps, .fault = permuted};
        Layout observed{};
        if (!supportedChip(ampere, id) || !discover(device, observed, id) || observed.smCount != groups * lanes * 2 ||
            observed.mapping[0][0] != 1 || observed.subpartitions[fbps - 1] != 3 || observed.subpartitions[fbps])
            return false;
        const auto saved = observed;
        ++device.partitions;
        if (discover(device, observed, id) || observed != saved)
            return false;
        --device.partitions;
        ++device.groups;
        if (discover(device, observed, id) || observed != saved)
            return false;
    }
    return !supportedChip(ampere, 0) && !supportedChip(ampere, 3) && adaTest();
}

template <Word Groups> int scan(bool list, std::optional<Word> wanted) {
    ComPtr<IDXGIFactory1> factory;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))))
        return 1;
    std::optional<PhysicalLayout<Groups>> selected;
    Word chip{};
    for (Word i = 0; i < 64; ++i) {
        ComPtr<IDXGIAdapter1> adapter;
        DXGI_ADAPTER_DESC1 desc{};
        const auto status = factory->EnumAdapters1(i, &adapter);
        if (status == DXGI_ERROR_NOT_FOUND)
            break;
        if (FAILED(status) || FAILED(adapter->GetDesc1(&desc)))
            return 1;
        if ((wanted && i != *wanted) || desc.VendorId != 0x10de || (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE))
            continue;
        const auto luid = (std::uint64_t(desc.AdapterLuid.HighPart) << 32) | desc.AdapterLuid.LowPart;
        Device device;
        D3DKMT_ADAPTERADDRESS pci{};
        LARGE_INTEGER driver{};
        Word architecture{}, implementation{};
        PhysicalLayout<Groups> layout{};
        const bool ok = device.openSelected(luid, desc, driver, pci) &&
                        readChip(device, architecture, implementation) &&
                        (Groups == adaGroups ? adaChip(architecture, implementation)
                                             : supportedChip(architecture, implementation)) &&
                        discover(device, layout, implementation);
        if (!device.close())
            return 1;
        if (list) {
            std::printf("dxgi=%u device=%04x driver=%016llx arch=%x impl=%x layout=%d sms=%u\n", i, desc.DeviceId,
                        driver.QuadPart, architecture, implementation, ok, layout.smCount);
        } else if (ok) {
            if (selected) {
                std::fputs("Multiple candidates. Select a DXGI index from --list.\n", stderr);
                return 2;
            }
            selected = layout;
            chip = implementation;
        }
    }
    if (list)
        return 0;
    if (!selected) {
        std::fprintf(stderr, "No compatible %s layout. Check --list.\n", Groups == adaGroups ? "Ada" : "GA10x");
        return 1;
    }
    print(*selected, chip);
    return 0;
}
} // namespace

int main(int argc, char** argv) {
    if (argc == 2 && std::string_view(argv[1]) == "--self-test")
        return selfTest() ? 0 : 1;
    const bool list = argc == 2 && std::string_view(argv[1]) == "--list";
    const bool ada = argc >= 2 && std::string_view(argv[1]) == "--read-ada";
    if (!list && ((argc != 2 && argc != 3) || (!ada && std::string_view(argv[1]) != "--read"))) {
        std::fputs("Use --list, --read [DXGI index], --read-ada [DXGI index] or --self-test.\n", stderr);
        return 2;
    }
    std::optional<Word> wanted;
    if (argc == 3) {
        const std::string_view index(argv[2]);
        const auto end = index.data() + index.size();
        Word value{};
        auto parsed = std::from_chars(index.data(), end, value);
        if (parsed.ec != std::errc{} || parsed.ptr != end || value >= 64)
            return 2;
        wanted = value;
    }
    return ada ? scan<adaGroups>(false, wanted) : scan<maxGpcs>(list, wanted);
}
