// Standalone R-095 experiment. Only the tested Windows driver and board may
// receive these private requests. No desktop dependency.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <winternl.h>

#include <d3dkmthk.h>
#include <dxgi1_3.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <span>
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
    std::array<Word, 995> payload{};
};
static_assert(offsetof(Request, fields) == headerBytes && offsetof(Request, payload) == 68 && sizeof(Request) == 4048);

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

    D3DKMT_HANDLE handle() const {
        return device_;
    }
    bool submit(Request& request) const {
        if (request.bytes > sizeof(request))
            return false;
        D3DKMT_ESCAPE escape{};
        escape.hAdapter = adapter_;
        escape.hDevice = device_;
        escape.Type = D3DKMT_ESCAPE_DRIVERPRIVATE;
        escape.pPrivateDriverData = &request;
        escape.PrivateDriverDataSize = request.bytes;
        const auto command = request.operation == control ? request.fields[2] : request.operation;
        const auto result = D3DKMTEscape(&escape);
        if ((request.bytes < 324 && command != 0xb0cc0109) || result || request.status != 1 || request.fields[4])
            std::printf("command=%08x nt=%08lx driver=%08x rm=%08x\n", command, static_cast<ULONG>(result),
                        request.status, request.operation == control ? request.fields[4] : 0u);
        return result == 0;
    }

  private:
    D3DKMT_HANDLE adapter_{}, device_{};
};

constexpr Word ringBytes = 4 * 1024 * 1024;
constexpr Word pageBytes = 4096;
constexpr Word triggerBytes = 93 * 32;
constexpr Word sampleBytes = 60 * triggerBytes;

// Each successful acknowledgement advances the driver's reader by exactly
// the bytes copied. A trigger can straddle the end of the ring.
bool copyRing(std::span<const unsigned char> ring, size_t offset, std::span<unsigned char> target) {
    if (offset >= ring.size() || target.size() > ring.size())
        return false;
    const auto first = std::min(target.size(), ring.size() - offset);
    std::copy_n(ring.begin() + offset, first, target.begin());
    std::copy_n(ring.begin(), target.size() - first, target.begin() + first);
    return true;
}

// Exact 616.64 private allocation descriptor. Keep the two tested sizes
// fixed. Every handle and address comes from this device and this run.
auto descriptor(bool statusPage) {
    std::array<Word, 147> attr{};
    attr[0] = 0x4e564441;
    attr[1] = 0x10004;
    attr[2] = 586;
    attr[3] = 0x4e562a2a;
    attr[5] = 0x40000;
    attr[6] = 0x8800000;
    attr[8] = 0x8000;
    attr[10] = 0x42;
    attr[12] = 1;
    attr[13] = statusPage ? pageBytes : ringBytes;
    for (auto index : {26, 27, 36, 48, 59, 76, 77, 78})
        attr[index] = 0x10000;
    attr[28] = attr[29] = attr[30] = 0x400000;
    attr[46] = 0x20000;
    attr[72] = 0x80;
    // The four sizes are unaligned little-endian 64-bit fields.
    for (auto index : {49, 51, 67, 69}) {
        const std::uint64_t size = attr[13];
        std::memcpy(reinterpret_cast<char*>(attr.data() + index) + 2, &size, sizeof(size));
    }
    return attr;
}

struct Buffer {
    D3DKMT_HANDLE resource{}, allocation{};
    void* data{};
};

class Stream {
  public:
    explicit Stream(const Device& device) : device_(device) {}
    Stream(const Stream&) = delete;
    Stream& operator=(const Stream&) = delete;
    ~Stream() {
        close();
    }

    bool open(Word profiler) {
        profiler_ = profiler;
        queue_.hDevice = device_.handle();
        if (D3DKMTCreatePagingQueue(&queue_) || !allocate(ring_, false) || !allocate(status_, true))
            return false;
        Request attach{.bytes = 101, .operation = 0x01000167, .fields = {deviceClient, ring_.allocation}};
        attach.payload[0] = status_.allocation;
        auto* raw = reinterpret_cast<char*>(&attach);
        std::memcpy(raw + 85, &profiler_, sizeof(profiler_));
        if (!exchange(attach))
            return false;
        attached_ = true;
        std::uint64_t address{};
        Word channel{};
        std::memcpy(&address, raw + 89, sizeof(address));
        std::memcpy(&channel, raw + 97, sizeof(channel));
        if (channel != 0 || address != 0x100000000ULL || !map(ring_, ringBytes) || !map(status_, pageBytes))
            return false;
        std::printf("ring_bytes=%u status_bytes=%u channel=%u\n", ringBytes, pageBytes, channel);
        return true;
    }

    bool close() {
        bool ok = true;
        for (auto* b : {&ring_, &status_}) {
            if (!std::exchange(b->data, nullptr))
                continue;
            D3DKMT_UNLOCK2 unlock{device_.handle(), b->allocation};
            ok &= D3DKMTUnlock2(&unlock) == 0;
        }
        if (std::exchange(attached_, false)) {
            Request detach{.bytes = 56, .operation = 0x01000168, .fields = {deviceClient, profiler_}};
            ok &= exchange(detach);
        }
        for (auto* b : {&ring_, &status_}) {
            if (!b->resource)
                continue;
            D3DKMT_DESTROYALLOCATION release{};
            release.hDevice = device_.handle();
            release.hResource = std::exchange(b->resource, 0u);
            ok &= D3DKMTDestroyAllocation(&release) == 0;
        }
        if (queue_.hPagingQueue) {
            D3DDDI_DESTROYPAGINGQUEUE release{std::exchange(queue_.hPagingQueue, 0u)};
            ok &= D3DKMTDestroyPagingQueue(&release) == 0;
        }
        return ok;
    }

    bool available(Word& size) {
        Request poll{.bytes = 116, .operation = control, .fields = {deviceClient, profiler_, 0xb0cc0109, 48}};
        poll.payload[2] = 1; // Update bytes available, bounded CPU wait below.
        if (!exchange(poll) || poll.payload[11])
            return false;
        const auto* count = static_cast<const volatile Word*>(status_.data);
        for (unsigned i = 0; i < 200 && *count == 0xffffffffu; ++i)
            Sleep(1);
        size = *count;
        return size <= ringBytes;
    }
    bool drain(std::span<unsigned char> output, size_t& copied) {
        Word bytes{};
        if (!available(bytes) || copied > output.size() || bytes > output.size() - copied)
            return false;
        if (!bytes)
            return true;
        MemoryBarrier();
        const std::span ring(static_cast<const unsigned char*>(ring_.data), ringBytes);
        if (!copyRing(ring, copied % ringBytes, output.subspan(copied, bytes)))
            return false;
        Request consume{.bytes = 116, .operation = control, .fields = {deviceClient, profiler_, 0xb0cc0109, 48}};
        consume.payload[0] = bytes;
        if (!exchange(consume) || consume.payload[11])
            return false;
        copied += bytes;
        return true;
    }

    bool exchange(Request& request) const {
        const auto length = request.operation == control ? request.bytes : headerBytes;
        return device_.submit(request) && request.received == 1 && request.status == 1 && request.bytes == length &&
               (request.operation != control || !request.fields[4]);
    }
    Word profiler() const {
        return profiler_;
    }

  private:
    bool allocate(Buffer& buffer, bool status) {
        auto attr = descriptor(status);
        D3DDDI_ALLOCATIONINFO2 info{};
        info.pPrivateDriverData = attr.data();
        info.PrivateDriverDataSize = attr[2];
        D3DKMT_CREATEALLOCATION a{};
        a.hDevice = device_.handle();
        a.NumAllocations = 1;
        a.pAllocationInfo2 = &info;
        a.Flags.CreateResource = 1;
        a.Flags.CreateShared = 1;
        a.Flags.NtSecuritySharing = 1;
        if (D3DKMTCreateAllocation2(&a))
            return false;
        buffer.resource = a.hResource;
        buffer.allocation = info.hAllocation;
        D3DDDI_MAKERESIDENT m{};
        m.hPagingQueue = queue_.hPagingQueue;
        m.NumAllocations = 1;
        m.AllocationList = &buffer.allocation;
        const auto rc = D3DKMTMakeResident(&m);
        if (m.NumAllocations != 1)
            return false;
        if (rc == 0x103 && queue_.FenceValueCPUVirtualAddress) {
            auto* completed = static_cast<const volatile std::uint64_t*>(queue_.FenceValueCPUVirtualAddress);
            for (unsigned i = 0; i < 1000; ++i) {
                if (*completed >= m.PagingFenceValue)
                    return true;
                Sleep(1);
            }
        }
        return rc == 0;
    }
    bool map(Buffer& buffer, Word bytes) const {
        D3DKMT_LOCK2 lock{};
        lock.hDevice = device_.handle();
        lock.hAllocation = buffer.allocation;
        if (D3DKMTLock2(&lock) || !lock.pData)
            return false;
        buffer.data = lock.pData;
        MEMORY_BASIC_INFORMATION memory{};
        return VirtualQuery(buffer.data, &memory, sizeof(memory)) && memory.BaseAddress == buffer.data &&
               memory.RegionSize == bytes && memory.State == MEM_COMMIT && memory.Protect == PAGE_READWRITE;
    }
    const Device& device_;
    D3DKMT_CREATEPAGINGQUEUE queue_{};
    Buffer ring_, status_;
    Word profiler_{};
    bool attached_{};
};

#ifdef PROCGLASS_DIRECT_PROFILE
struct Setting {
    Word offset, value, mask;
};
struct Batch {
    Word first, count;
};
#include "WindowsCounterProfile.inc"
// Two optional batches rejected by the reference driver are absent.
static_assert(std::size(settings) == 4084 && std::size(batches) == 60);
constexpr size_t startIndex = 53, stopIndex = 55, resetIndex = 57;

bool matchesCard() {
    // Use the installed management library solely for card identity.
    const auto dll = LoadLibraryExW(L"nvml.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!dll)
        return false;
    using Init = int (*)();
    using Find = int (*)(const char*, void**);
    using Read = int (*)(void*, char*, unsigned);
    const auto init = reinterpret_cast<Init>(GetProcAddress(dll, "nvmlInit_v2"));
    const auto shutdown = reinterpret_cast<Init>(GetProcAddress(dll, "nvmlShutdown"));
    const auto find = reinterpret_cast<Find>(GetProcAddress(dll, "nvmlDeviceGetHandleByPciBusId_v2"));
    const auto uuid = reinterpret_cast<Read>(GetProcAddress(dll, "nvmlDeviceGetUUID"));
    const auto bios = reinterpret_cast<Read>(GetProcAddress(dll, "nvmlDeviceGetVbiosVersion"));
    bool ok = false;
    if (init && shutdown && find && uuid && bios && !init()) {
        void* gpu{};
        char id[96]{}, version[96]{};
        ok = !find("0000:03:00.0", &gpu) && !uuid(gpu, id, 95) && !bios(gpu, version, 95) &&
             std::string_view(id) == expectedGpu && std::string_view(version) == "94.02.71.00.af";
        ok &= shutdown() == 0;
    }
    FreeLibrary(dll);
    return ok;
}

// Only the pinned, two-metric, single-pass program. No user-supplied
// operations. The driver's PM reservation and all-or-none validation apply.
bool configureBatch(Stream& stream, size_t index) {
    const auto [first, count] = batches[index];
    if (count == 0) {
        Request credits{
            .bytes = 324, .operation = control, .fields = {deviceClient, stream.profiler(), 0xb0cc010e, 256}};
        auto& payload = credits.payload;
        Word n = 0;
        auto add = [&](Word kind, Word id, Word amount) { payload[++n] = kind | (id << 8) | (amount << 16); };
        if (index == 29) {
            add(3, 0, 0);
            for (Word i = 0; i < 6; ++i)
                add(1, i, 5);
            for (Word i = 0; i < 7; ++i)
                add(2, i, i < 2 ? 28 : 34);
        } else if (index == 1 || index == 26) {
            for (Word i = 0; i < 7; ++i)
                add(2, i, 0);
            for (Word i = 0; i < 6; ++i)
                add(1, i, 0);
            add(3, 0, 0);
        } else
            return false;
        payload[0] = n << 8;
        return stream.exchange(credits) && !(payload[0] & 0xff0000u);
    }
    if (count > 124 || first + count > std::size(settings))
        return false;
    Request batch{.bytes = 4048, .operation = control, .fields = {deviceClient, stream.profiler(), 0xb0cc010a, 3980}};
    batch.payload[0] = count;
    for (Word i = 0; i < count; ++i) {
        auto* op = &batch.payload[3 + 8 * i];
        const auto setting = settings[first + i];
        op[0] = 1;
        op[3] = setting.offset;
        op[5] = setting.value;
        op[7] = setting.mask;
    }
    if (!stream.exchange(batch))
        return false;
    for (Word i = 0; i < count; ++i)
        if (batch.payload[3 + 8 * i] & 0x00ff0000u)
            return false;
    return true;
}

bool collect(Stream& stream, std::span<unsigned char> output, LONGLONG deadline) {
    size_t copied = 0;
    LARGE_INTEGER now{};
    while (copied < output.size()) {
        Sleep(10);
        const auto previous = copied;
        if (!stream.drain(output, copied) || !QueryPerformanceCounter(&now) || now.QuadPart > deadline)
            return false;
        if (previous != copied)
            std::printf("received=%zu qpc=%lld\n", copied, now.QuadPart);
    }
    return true;
}

bool record(Stream& stream, std::span<unsigned char> output, Word seconds) {
    LARGE_INTEGER hz{}, before{}, after{}, end{};
    if (!QueryPerformanceFrequency(&hz))
        return false;
    bool ok = true;
    for (size_t i = 0; i < startIndex; ++i) {
        if (!configureBatch(stream, i)) {
            std::printf("setup_failed=%zu\n", i);
            ok = false;
            break;
        }
    }
    if (ok) {
        QueryPerformanceCounter(&before);
        ok = configureBatch(stream, startIndex) && configureBatch(stream, startIndex + 1);
        QueryPerformanceCounter(&after);
        if (ok) {
            std::printf("started=%lld qpc_end=%lld qpc_hz=%lld\n", before.QuadPart, after.QuadPart, hz.QuadPart);
            std::fflush(stdout);
            if (seconds)
                ok = collect(stream, output, after.QuadPart + (seconds + 2) * hz.QuadPart);
            else
                Sleep(6020);
        }
        ok &= configureBatch(stream, stopIndex);
        Sleep(1);
        ok &= configureBatch(stream, stopIndex + 1);
        QueryPerformanceCounter(&end);
        std::printf("stopped=%lld\n", end.QuadPart);
        if (ok && !seconds) {
            size_t copied = 0;
            ok = stream.drain(output, copied) && copied == output.size();
            std::printf("available=%zu expected=%u\n", copied, sampleBytes);
        }
    }
    for (size_t i = resetIndex; i < std::size(batches); ++i)
        ok &= configureBatch(stream, i);
    return ok;
}
#endif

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
    bool acquire(bool partial = false, Stream* stream = nullptr) {
        Request object{.bytes = 68, .operation = create, .fields = {0, profilerClass}};
        if (profiler_ || !send(object) || !object.fields[4])
            return false;
        profiler_ = object.fields[4];
        stream_ = stream;
        if (stream_ && !stream_->open(profiler_))
            return false;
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
        if (auto* stream = std::exchange(stream_, nullptr))
            ok &= stream->close();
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
            *value = request.payload[0];
        return true;
    }
    Transport& device_;
    Stream* stream_{};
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
                r.payload[0] = 256;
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
    const std::array<unsigned char, 5> ring{1, 2, 3, 4, 5};
    std::array<unsigned char, 5> result{};
    std::array<unsigned char, 6> oversize{};
    if (!copyRing(ring, 0, result) || result != ring || !copyRing(ring, 3, result) ||
        result != std::array<unsigned char, 5>{4, 5, 1, 2, 3} || copyRing(ring, 0, oversize) ||
        copyRing(ring, 5, result) || copyRing({}, 0, result))
        return false;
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
    const std::string_view mode = argc >= 2 ? argv[1] : "";
    if (argc == 2 && mode == "--self-test")
        return selfTest() ? 0 : 1;
    Word seconds{};
    if (argc == 4 && mode == "--stream") {
        const std::string_view value(argv[3]);
        const auto* end = value.data() + value.size();
        const auto parsed = std::from_chars(value.data(), end, seconds);
        if (parsed.ec != std::errc{} || parsed.ptr != end || seconds < 6 || seconds > 300)
            return 2;
    }
    const bool capture = (argc == 3 && mode == "--capture") || seconds != 0;
    if (!capture &&
        (argc != 2 || (mode != "--lease" && mode != "--hold" && mode != "--partial" && mode != "--buffers"))) {
        std::fputs(
            "Use --lease, --hold (5 s), --partial, --buffers, --capture FILE, --stream FILE SECONDS or --self-test.\n",
            stderr);
        return 2;
    }
#ifndef PROCGLASS_DIRECT_PROFILE
    if (capture) {
        std::fputs("This build has no matching local NVIDIA profile.\n", stderr);
        return 2;
    }
#else
    if (capture && !matchesCard()) {
        std::fputs("This profile requires the original board, PCI address and video BIOS.\n", stderr);
        return 2;
    }
    // Streaming includes the initial boundary in addition to the scored intervals.
    const size_t bytes = seconds ? (seconds * 10 + 1) * triggerBytes : sampleBytes;
    std::unique_ptr<unsigned char[]> owner;
    if (capture) {
        owner.reset(new (std::nothrow) unsigned char[bytes]);
        if (!owner)
            return 2;
    }
#endif
    Device device;
    if (!device.open()) {
        std::fputs("An exact match for the single tested adapter and driver is required.\n", stderr);
        return 2;
    }
    Stream stream(device);
    Lease lease(device);
    const bool buffers = capture || mode == "--buffers";
    const bool acquired = lease.acquire(mode == "--partial", buffers ? &stream : nullptr);
    std::printf("acquired=%d partial=%d credits=%u\n", acquired, mode == "--partial", lease.credits());
    std::fflush(stdout);
    bool ok = acquired;
    if (ok && mode == "--hold")
        Sleep(5000);
    if (ok && mode == "--buffers") {
        Word available{};
        ok = stream.available(available) && !available;
        std::printf("available=%u expected=0\n", available);
    }
#ifdef PROCGLASS_DIRECT_PROFILE
    if (ok && capture)
        ok = record(stream, {owner.get(), bytes}, seconds);
#endif
    const bool released = lease.close();
    const bool closed = device.close();
    std::printf("released=%d closed=%d\n", released, closed);
    if (!released || !closed)
        return 3;
#ifdef PROCGLASS_DIRECT_PROFILE
    if (ok && capture) {
        std::FILE* file{};
        if (fopen_s(&file, argv[2], "wbx"))
            return 4;
        const auto written = std::fwrite(owner.get(), 1, bytes, file);
        if (std::fclose(file) || written != bytes)
            return 4;
    }
#endif
    return ok ? 0 : 1;
}
