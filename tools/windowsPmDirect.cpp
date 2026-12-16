// Standalone R-095 experiment. Only the tested Windows driver and board may
// receive these private requests. No counter programming or desktop dependency.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <winternl.h>

#include <d3dkmthk.h>
#include <dxgi1_3.h>
#include <wrl/client.h>

#include <array>
#include <cstdio>
#include <string_view>
#include <utility>

namespace {
using Microsoft::WRL::ComPtr;
using Word = unsigned;
static_assert(sizeof(Word) == 4 && sizeof(void*) == 8);
constexpr Word create = 0x01000165, destroy = 0x01000166, control = 0x0500002b;
constexpr Word reserveSm = 0xb0cc0103, reserveHw = 0xb0cc0101, bindPm = 0xb0cc0107;
constexpr Word releaseSm = 0xb0cc0104, releaseHw = 0xb0cc0102, unbindPm = 0xb0cc0108;
constexpr Word getCredits = 0xb0cc010d;
constexpr Word profilerClass = 0xb2cc;
constexpr Word deviceClient = 0xff020010; // Device-scoped selector observed on 616.64.
constexpr Word headerBytes = 12 * sizeof(Word);

struct Request {
    Word signature = 0x4e564441;
    Word version = 0x10002;
    Word bytes;
    Word marker = 0x4e562a2a;
    Word operation;
    Word received{};
    Word reserved[5]{};
    Word status{};
    // Object requests and RM controls each have five words after the header.
    std::array<Word, 5> fields{};
    Word value{};
};
static_assert(offsetof(Request, fields) == headerBytes && offsetof(Request, value) == 68 && sizeof(Request) == 72);

bool matchesBoard(const DXGI_ADAPTER_DESC1& info, LONGLONG version) {
    return info.VendorId == 0x10de && info.DeviceId == 0x2208 && info.SubSysId == 0x39673842 && info.Revision == 0xa1 &&
           version == 0x0020000000100680LL;
}

class Device {
  public:
    Device() = default;
    Device(const Device&) = delete;
    Device& operator=(const Device&) = delete;
    ~Device() {
        close();
    }

    bool open() {
        ComPtr<IDXGIFactory1> factory;
        ComPtr<IDXGIAdapter1> adapter;
        DXGI_ADAPTER_DESC1 info{};
        LARGE_INTEGER version{};
        if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))) || FAILED(factory->EnumAdapters1(0, &adapter)) ||
            FAILED(adapter->GetDesc1(&info)) ||
            FAILED(adapter->CheckInterfaceSupport(__uuidof(IDXGIDevice), &version)) ||
            !matchesBoard(info, version.QuadPart))
            return false;
        // A second hardware adapter would require independent device selection tests.
        for (UINT i = 1;; ++i) {
            ComPtr<IDXGIAdapter1> other;
            DXGI_ADAPTER_DESC1 desc{};
            const auto result = factory->EnumAdapters1(i, &other);
            if (result == DXGI_ERROR_NOT_FOUND)
                break;
            if (FAILED(result) || FAILED(other->GetDesc1(&desc)) || !(desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE))
                return false;
        }
        std::printf("device=%04x subsystem=%08x driver=%016llx luid=%08lx%08lx\n", info.DeviceId, info.SubSysId,
                    version.QuadPart, static_cast<ULONG>(info.AdapterLuid.HighPart), info.AdapterLuid.LowPart);
        D3DKMT_OPENADAPTERFROMLUID open{};
        open.AdapterLuid = info.AdapterLuid;
        if (D3DKMTOpenAdapterFromLuid(&open))
            return false;
        adapter_ = open.hAdapter;
        D3DKMT_CREATEDEVICE device{};
        device.hAdapter = adapter_;
        if (D3DKMTCreateDevice(&device))
            return false;
        device_ = device.hDevice;
        return true;
    }

    bool close() {
        bool ok = true;
        if (device_) {
            D3DKMT_DESTROYDEVICE d{std::exchange(device_, 0u)};
            ok = D3DKMTDestroyDevice(&d) == 0;
        }
        if (adapter_) {
            D3DKMT_CLOSEADAPTER a{std::exchange(adapter_, 0u)};
            ok &= D3DKMTCloseAdapter(&a) == 0;
        }
        return ok;
    }

    bool submit(Request& request) const {
        D3DKMT_ESCAPE escape{};
        escape.hAdapter = adapter_;
        escape.hDevice = device_;
        escape.Type = D3DKMT_ESCAPE_DRIVERPRIVATE;
        escape.pPrivateDriverData = &request;
        escape.PrivateDriverDataSize = request.bytes;
        const auto command = request.operation == control ? request.fields[2] : request.operation;
        const auto result = D3DKMTEscape(&escape);
        std::printf("command=%08x nt=%08lx driver=%08x rm=%08x\n", command, static_cast<ULONG>(result), request.status,
                    request.operation == control ? request.fields[4] : 0u);
        return result == 0;
    }

  private:
    D3DKMT_HANDLE adapter_{}, device_{};
};

// The driver may reject a request even when the WDDM call succeeded. Track
// each acquisition separately so any successful prefix can be unwound.
template <class Transport> class Lease {
  public:
    explicit Lease(Transport& device) : device_(device) {}
    Lease(const Lease&) = delete;
    Lease& operator=(const Lease&) = delete;
    ~Lease() {
        close();
    }
    bool acquire(bool partial = false) {
        Request object{.bytes = 68, .operation = create, .fields = {0, profilerClass}};
        if (profiler_ || !send(object) || !object.fields[4])
            return false;
        profiler_ = object.fields[4];
        if (!(sm_ = command(reserveSm, 1)))
            return false;
        if (partial)
            return true;
        if (!(hw_ = command(reserveHw, 1)))
            return false;
        if (!(bound_ = command(bindPm)))
            return false;
        return command(getCredits, 4, &credits_) && credits_ == 256;
    }
    Word credits() const {
        return credits_;
    }
    bool close() {
        bool ok = true;
        if (std::exchange(bound_, false))
            ok &= command(unbindPm);
        if (std::exchange(hw_, false))
            ok &= command(releaseHw);
        if (std::exchange(sm_, false))
            ok &= command(releaseSm);
        if (profiler_) {
            Request request{
                .bytes = 68, .operation = destroy, .fields = {0, profilerClass, 0, std::exchange(profiler_, 0u)}};
            ok &= send(request);
        }
        return ok;
    }

  private:
    bool send(Request& request) {
        const auto size = request.operation == control ? request.bytes : headerBytes;
        return device_.submit(request) && request.received == 1 && request.status == 1 && request.bytes == size;
    }
    bool command(Word code, Word length = 0, Word* value = nullptr) {
        Request request{.bytes = 68 + length, .operation = control, .fields = {deviceClient, profiler_, code, length}};
        if (!send(request) || request.fields[4])
            return false;
        if (value)
            *value = request.value;
        return true;
    }
    Transport& device_;
    Word profiler_{}, credits_{};
    bool sm_{}, hw_{}, bound_{};
};

struct TestDevice {
    Word fail;
    std::array<Word, 9> calls{};
    size_t count{};
    bool submit(Request& r) {
        const Word op = r.operation == control ? r.fields[2] : r.operation;
        if (count == calls.size())
            return false;
        calls[count++] = op;
        r.received = 1;
        r.status = 1;
        if (r.operation == control) {
            if (r.fields[1] != 42 || r.bytes != 68 + r.fields[3])
                return false;
            if (op == fail)
                r.fields[4] = 1;
            if (op == getCredits)
                r.value = 256;
        } else {
            if (r.fields[1] != profilerClass || r.bytes != 68)
                return false;
            if (op == create)
                r.fields[4] = 42;
            if (op == destroy && r.fields[3] != 42)
                return false;
            if (op == fail)
                r.status = 0xffffffcb;
            r.bytes = headerBytes;
        }
        return true;
    }
};

bool selfTest() {
    constexpr std::array sequence{create,   reserveSm, reserveHw, bindPm, getCredits,
                                  unbindPm, releaseHw, releaseSm, destroy};
    for (size_t fail = 0; fail <= sequence.size(); ++fail) {
        TestDevice fake{fail < sequence.size() ? sequence[fail] : 0};
        Lease lease(fake);
        if (lease.acquire() != (fail > 4) || lease.close() != (fail < 5 || fail == sequence.size()) || !lease.close())
            return false;
        size_t pos = 0;
        for (size_t i = 0; i < sequence.size(); ++i) {
            if (fail < 4 && i > fail && i < sequence.size() - fail)
                continue;
            if (fake.calls[pos++] != sequence[i])
                return false;
        }
        if (pos != fake.count)
            return false;
    }
    TestDevice fake{0};
    {
        Lease partial(fake);
        if (!partial.acquire(true))
            return false;
    }
    return fake.calls == std::array<Word, 9>{create, reserveSm, releaseSm, destroy};
}
} // namespace

int main(int argc, char** argv) {
    const std::string_view mode = argc == 2 ? argv[1] : "";
    if (mode == "--self-test")
        return selfTest() ? 0 : 1;
    if (mode != "--lease" && mode != "--hold" && mode != "--partial") {
        std::fputs("Use --lease, --hold (5 s), --partial or --self-test.\n", stderr);
        return 2;
    }
    Device device;
    if (!device.open()) {
        std::fputs("An exact match for the single tested adapter and driver is required.\n", stderr);
        return 2;
    }
    Lease lease(device);
    const bool acquired = lease.acquire(mode == "--partial");
    std::printf("acquired=%d partial=%d credits=%u\n", acquired, mode == "--partial", lease.credits());
    std::fflush(stdout);
    if (acquired && mode == "--hold")
        Sleep(5000);
    const bool released = lease.close();
    const bool closed = device.close();
    std::printf("released=%d closed=%d\n", released, closed);
    if (!released || !closed)
        return 3;
    return acquired ? 0 : 1;
}
