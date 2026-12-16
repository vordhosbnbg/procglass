// Read-only diagnostic for the same single GA102 board type and 616.64 as
// Device::open. No profiling object, counter program, stream or CUDA context.
#include "collect/windows/NvidiaDirectLayout.hpp"

using namespace procglass::windows::detail::direct;
using namespace procglass::windows::detail::direct::topology;
namespace {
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
