// Read-only chip and topology discovery. No profiler, stream or CUDA context.
#include "NvidiaTopology.hpp"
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
        return test::selfTest() ? 0 : 1;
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
