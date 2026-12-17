#pragma once
// Private WDDM requests for opt-in direct NVIDIA sampling.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <winternl.h>

#include "collect/windows/DirectKmt.hpp"
#include "collect/windows/NvidiaIssue.hpp"
#include <dxgi1_4.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <span>
#include <string_view>
#include <utility>

namespace procglass::windows::detail::direct {
using Microsoft::WRL::ComPtr;
using Word = unsigned;
static_assert(sizeof(Word) == 4 && sizeof(void*) == 8);
constexpr Word create = 0x01000165, destroy = 0x01000166, control = 0x0500002b;
constexpr Word reserveSm = 0xb0cc0103, reserveHw = 0xb0cc0101, bindPm = 0xb0cc0107;
constexpr Word releaseSm = 0xb0cc0104, releaseHw = 0xb0cc0102, unbindPm = 0xb0cc0108;
constexpr Word getCredits = 0xb0cc010d;
constexpr Word requiredCredits = 256;
constexpr Word profilerClass = 0xb2cc;
constexpr Word deviceClient = 0xff020010; // Device-scoped selector observed on 616.64.
constexpr Word headerBytes = 12 * sizeof(Word);

template <size_t Words> struct DriverRequest {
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
    std::array<Word, Words> payload{};
};
using Request = DriverRequest<995>;
static_assert(offsetof(Request, fields) == headerBytes && offsetof(Request, payload) == 68 && sizeof(Request) == 4048);

// Only the raw capture diagnostic and original static program use reference identity.
constexpr LONGLONG qualifiedDriver = 0x0020000000100680LL;
constexpr char qualifiedBios[] = "94.02.71.00.af";
constexpr char qualifiedPci[] = "0000:03:00.0";

inline bool matchesBoard(const DXGI_ADAPTER_DESC1& info, LONGLONG version) {
    return info.VendorId == 0x10de && info.DeviceId == 0x2208 && info.SubSysId == 0x39673842 && info.Revision == 0xa1 &&
           version == qualifiedDriver;
}

class Device {
  public:
    explicit Device(bool verbose = false) : verbose_(verbose) {}
    Device(const Device&) = delete;
    Device& operator=(const Device&) = delete;
    ~Device() {
        close();
    }

    // Resolve the requested hardware node directly, regardless of enumeration
    // order or the presence of unrelated integrated and discrete adapters.
    bool openSelected(std::uint64_t luid, DXGI_ADAPTER_DESC1& info, LARGE_INTEGER& version,
                      D3DKMT_ADAPTERADDRESS& pci) {
        ComPtr<IDXGIFactory4> factory;
        ComPtr<IDXGIAdapter1> adapter;
        LUID id{static_cast<DWORD>(luid), static_cast<LONG>(luid >> 32)};
        if (!luid || FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))) ||
            FAILED(factory->EnumAdapterByLuid(id, IID_PPV_ARGS(&adapter))) || FAILED(adapter->GetDesc1(&info)) ||
            info.AdapterLuid.HighPart != id.HighPart || info.AdapterLuid.LowPart != id.LowPart ||
            info.VendorId != 0x10de || (info.Flags & (DXGI_ADAPTER_FLAG_SOFTWARE | DXGI_ADAPTER_FLAG_REMOTE)) ||
            FAILED(adapter->CheckInterfaceSupport(__uuidof(IDXGIDevice), &version)) || version.QuadPart <= 0 ||
            !attach(std::move(adapter), id))
            return false;
        UINT nodes{};
        D3DKMT_QUERYADAPTERINFO physical{adapter_, KMTQAITYPE_PHYSICALADAPTERCOUNT, &nodes, sizeof(nodes)};
        D3DKMT_QUERYADAPTERINFO address{adapter_, KMTQAITYPE_ADAPTERADDRESS, &pci, sizeof(pci)};
        return !api_.queryAdapterInfo(&physical) && nodes == 1 && !api_.queryAdapterInfo(&address) &&
               pci.BusNumber <= 255 && pci.DeviceNumber < 32 && pci.FunctionNumber < 8;
    }

    bool open(std::uint64_t expectedLuid = 0) {
        ComPtr<IDXGIFactory1> factory;
        ComPtr<IDXGIAdapter1> adapter;
        DXGI_ADAPTER_DESC1 info{};
        LARGE_INTEGER version{};
        if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))) || FAILED(factory->EnumAdapters1(0, &adapter)) ||
            FAILED(adapter->GetDesc1(&info)) ||
            FAILED(adapter->CheckInterfaceSupport(__uuidof(IDXGIDevice), &version)) ||
            !matchesBoard(info, version.QuadPart))
            return false;
        const auto luid = (std::uint64_t(info.AdapterLuid.HighPart) << 32) | info.AdapterLuid.LowPart;
        if (expectedLuid && expectedLuid != luid)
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
        if (verbose_)
            std::printf("device=%04x subsystem=%08x driver=%016llx luid=%08lx%08lx\n", info.DeviceId, info.SubSysId,
                        version.QuadPart, static_cast<ULONG>(info.AdapterLuid.HighPart), info.AdapterLuid.LowPart);
        return attach(std::move(adapter), info.AdapterLuid);
    }

  private:
    bool attach(ComPtr<IDXGIAdapter1> adapter, LUID id) {
        if (!api_)
            return false;
        dxgi_ = std::move(adapter);
        D3DKMT_OPENADAPTERFROMLUID open{};
        open.AdapterLuid = id;
        if (api_.openAdapterFromLuid(&open))
            return false;
        adapter_ = open.hAdapter;
        D3DKMT_CREATEDEVICE device{};
        device.hAdapter = adapter_;
        if (api_.createDevice(&device))
            return false;
        device_ = device.hDevice;
        return true;
    }

  public:
    bool close() {
        bool ok = true;
        if (device_) {
            D3DKMT_DESTROYDEVICE d{std::exchange(device_, 0u)};
            ok = api_.destroyDevice(&d) == 0;
        }
        if (adapter_) {
            D3DKMT_CLOSEADAPTER a{std::exchange(adapter_, 0u)};
            ok &= api_.closeAdapter(&a) == 0;
        }
        return ok;
    }

    IDXGIAdapter1* adapter() const {
        return dxgi_.Get();
    }
    bool verbose() const {
        return verbose_;
    }
    const KmtApi& api() const {
        return api_;
    }
    D3DKMT_HANDLE handle() const {
        return device_;
    }
    template <size_t Words> bool submit(DriverRequest<Words>& request) const {
        if (request.bytes > sizeof(request))
            return false;
        D3DKMT_ESCAPE escape{};
        escape.hAdapter = adapter_;
        escape.hDevice = device_;
        escape.Type = D3DKMT_ESCAPE_DRIVERPRIVATE;
        escape.pPrivateDriverData = &request;
        escape.PrivateDriverDataSize = request.bytes;
        const auto command = request.operation == control ? request.fields[2] : request.operation;
        const auto result = api_.escape(&escape);
        if (verbose_ &&
            ((request.bytes < 324 && command != 0xb0cc0109) || result || request.status != 1 || request.fields[4]))
            std::printf("command=%08x nt=%08lx driver=%08x rm=%08x\n", command, static_cast<ULONG>(result),
                        request.status, request.operation == control ? request.fields[4] : 0u);
        return result == 0;
    }

  private:
    KmtApi api_;
    bool verbose_;
    ComPtr<IDXGIAdapter1> dxgi_;
    D3DKMT_HANDLE adapter_{}, device_{};
};

constexpr Word ringBytes = 4 * 1024 * 1024;
constexpr Word pageBytes = 4096;
constexpr Word triggerBytes = 93 * 32;

// Each successful acknowledgement advances the driver's reader by exactly
// the bytes copied. A trigger can straddle the end of the ring.
inline bool copyRing(std::span<const unsigned char> ring, size_t offset, std::span<unsigned char> target) {
    if (offset >= ring.size() || target.size() > ring.size())
        return false;
    const auto first = std::min(target.size(), ring.size() - offset);
    std::copy_n(ring.begin() + offset, first, target.begin());
    std::copy_n(ring.begin(), target.size() - first, target.begin() + first);
    return true;
}

// Exact 616.64 private allocation descriptor. Keep the two tested sizes
// fixed. Every handle and address comes from this device and this run.
inline auto descriptor(bool statusPage) {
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
        if (device_.api().createPagingQueue(&queue_) || !allocate(ring_, false) || !allocate(status_, true))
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
        if (device_.verbose())
            std::printf("ring_bytes=%u status_bytes=%u channel=%u\n", ringBytes, pageBytes, channel);
        return true;
    }

    bool close() {
        bool ok = true;
        for (auto* b : {&ring_, &status_}) {
            if (!std::exchange(b->data, nullptr))
                continue;
            D3DKMT_UNLOCK2 unlock{device_.handle(), b->allocation};
            ok &= device_.api().unlock2(&unlock) == 0;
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
            ok &= device_.api().destroyAllocation(&release) == 0;
        }
        if (queue_.hPagingQueue) {
            D3DDDI_DESTROYPAGINGQUEUE release{std::exchange(queue_.hPagingQueue, 0u)};
            ok &= device_.api().destroyPagingQueue(&release) == 0;
        }
        return ok;
    }

    bool available(Word& size) {
        Request poll{.bytes = 116, .operation = control, .fields = {deviceClient, profiler_, 0xb0cc0109, 48}};
        poll.payload[2] = 1; // Update bytes available, bounded CPU wait below.
        if (overflow_ || !exchange(poll))
            return false;
        if (poll.payload[11]) {
            overflow_ = true;
            return false;
        }
        const auto* count = static_cast<const volatile Word*>(status_.data);
        for (unsigned i = 0; i < 200 && *count == 0xffffffffu; ++i)
            Sleep(1);
        size = *count;
        return size <= ringBytes;
    }
    bool overflowed() const {
        return overflow_;
    }
    bool drain(std::span<unsigned char> output, size_t& copied) {
        Word bytes{};
        if (!available(bytes) || copied > output.size() || bytes > output.size() - copied)
            return false;
        if (!bytes)
            return true;
        MemoryBarrier();
        const std::span ring(static_cast<const unsigned char*>(ring_.data), ringBytes);
        if (!copyRing(ring, offset_, output.subspan(copied, bytes)))
            return false;
        Request consume{.bytes = 116, .operation = control, .fields = {deviceClient, profiler_, 0xb0cc0109, 48}};
        consume.payload[0] = bytes;
        if (!exchange(consume))
            return false;
        if (consume.payload[11]) {
            overflow_ = true;
            return false;
        }
        offset_ = (offset_ + bytes) % ringBytes;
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
        if (device_.api().createAllocation2(&a))
            return false;
        buffer.resource = a.hResource;
        buffer.allocation = info.hAllocation;
        D3DDDI_MAKERESIDENT m{};
        m.hPagingQueue = queue_.hPagingQueue;
        m.NumAllocations = 1;
        m.AllocationList = &buffer.allocation;
        const auto rc = device_.api().makeResident(&m);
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
        if (device_.api().lock2(&lock) || !lock.pData)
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
    size_t offset_{};
    bool attached_{}, overflow_{};
};

struct Setting {
    Word offset, value, mask;
    bool operator==(const Setting&) const = default;
};
struct Batch {
    Word first, count;
    bool operator==(const Batch&) const = default;
};
template <class Plan> bool validSchedule(const Plan& plan, size_t capacity) {
    if (!plan.start || plan.count > plan.requests.size() || plan.start >= plan.count || plan.count - plan.start < 6 ||
        !plan.install || plan.install >= plan.start || plan.used > capacity)
        return false;
    Word next{}, markers{};
    std::uint64_t credits{};
    for (auto amount : plan.graphics)
        credits += amount;
    for (auto amount : plan.memory)
        credits += amount;
    if (credits != requiredCredits)
        return false;
    for (Word i = 0; i < plan.count; ++i) {
        const auto [first, count] = plan.requests[i];
        if (!count) {
            ++markers;
            if (first || i > plan.install || (i == plan.install && markers != 3))
                return false;
        } else {
            if (i == plan.install || first != next || count > 124 ||
                (i >= plan.start && i < plan.start + 4 && count != 1))
                return false;
            next += count;
        }
    }
    return markers == 3 && next == plan.used;
}

struct Schedule {
    // At most 84 SMs and 12 memory sources. Keep resets distinct from the
    // final credit installation, whose index depends on the setup length.
    std::array<Batch, 64> requests{};
    std::array<Word, 7> graphics{};
    std::array<Word, 6> memory{};
    Word count{}, used{}, start{}, install{};
    bool operator==(const Schedule&) const = default;
};

struct Profile {
    // Two more TPCs than the reference, each with 2 x 34 metric settings
    // and six auxiliary operations. No growth after discovery.
    static constexpr Word capacity = 4232;
    std::array<Setting, capacity> operations{};
    Schedule plan{};

    bool wellFormed() const {
        return validSchedule(plan, operations.size());
    }
    bool matchesReference() const;
};

#ifdef PROCGLASS_DIRECT_PROFILE
#include "WindowsCounterProfile.inc"
// Two optional batches rejected by the reference driver are absent.
static_assert(std::size(settings) == 4084 && std::size(batches) == 60);
constexpr size_t startIndex = 53;

inline bool Profile::matchesReference() const {
    return plan.used == std::size(settings) && plan.count == std::size(batches) && plan.start == startIndex &&
           plan.install == 29 && std::ranges::equal(std::span(operations).first(plan.used), settings) &&
           std::ranges::equal(std::span(plan.requests).first(plan.count), batches) &&
           plan.graphics == std::array{28u, 28u, 34u, 34u, 34u, 34u, 34u} &&
           plan.memory == std::array{5u, 5u, 5u, 5u, 5u, 5u};
}

inline bool matchesCard() {
    // The SDK-only desktop uses live adapter discovery. Its standalone
    // static probe has no approved board identity and cannot capture.
    if constexpr (sizeof(expectedGpu) == 1)
        return false;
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
        ok = !find(qualifiedPci, &gpu) && !uuid(gpu, id, 95) && !bios(gpu, version, 95) &&
             std::string_view(id) == expectedGpu && std::string_view(version) == qualifiedBios;
        ok &= shutdown() == 0;
    }
    FreeLibrary(dll);
    return ok;
}

// Only the pinned, two-metric, single-pass program. No user-supplied
// operations. The driver's PM reservation and all-or-none validation apply.
inline bool configureBatch(Stream& stream, size_t index, const Profile* profile) {
    const auto [first, count] = profile ? profile->plan.requests[index] : batches[index];
    if (count == 0) {
        Request credits{
            .bytes = 324, .operation = control, .fields = {deviceClient, stream.profiler(), 0xb0cc010e, 256}};
        auto& payload = credits.payload;
        Word n = 0;
        auto add = [&](Word kind, Word id, Word amount) { payload[++n] = kind | (id << 8) | (amount << 16); };
        const bool install = index == (profile ? profile->plan.install : 29);
        constexpr std::array referenceGraphics{28u, 28u, 34u, 34u, 34u, 34u, 34u};
        constexpr std::array referenceMemory{5u, 5u, 5u, 5u, 5u, 5u};
        const auto group = [&](Word kind, const auto& amounts) {
            for (Word i = 0; i < amounts.size(); ++i)
                if (amounts[i])
                    add(kind, i, install ? amounts[i] : 0);
        };
        const auto& memory = profile ? profile->plan.memory : referenceMemory;
        const auto& graphics = profile ? profile->plan.graphics : referenceGraphics;
        if (install) {
            add(3, 0, 0);
            group(1, memory);
            group(2, graphics);
        } else {
            group(2, graphics);
            group(1, memory);
            add(3, 0, 0);
        }
        payload[0] = n << 8;
        return stream.exchange(credits) && !(payload[0] & 0xff0000u);
    }
    if (count > 124 || first + count > (profile ? profile->plan.used : std::size(settings)))
        return false;
    Request batch{.bytes = 4048, .operation = control, .fields = {deviceClient, stream.profiler(), 0xb0cc010a, 3980}};
    batch.payload[0] = count;
    for (Word i = 0; i < count; ++i) {
        auto* op = &batch.payload[3 + 8 * i];
        const auto setting = profile ? profile->operations[first + i] : settings[first + i];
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

// One program per lease. Undo even a partial setup or start, then
// release the lease before destroying the device and its allocations.
class Program {
  public:
    explicit Program(Stream& stream, const Profile* profile = nullptr) : stream_(stream), profile_(profile) {}
    Program(const Program&) = delete;
    Program& operator=(const Program&) = delete;
    ~Program() {
        reset();
    }
    bool prepare() {
        if (profile_ && !profile_->wellFormed())
            return false;
        configured_ = true;
        for (size_t i = 0; i < startAt(); ++i)
            if (!apply(i))
                return false;
        return true;
    }
    bool start() {
        if (!configured_)
            return false;
        armed_ = true;
        return apply(startAt()) && apply(startAt() + 1);
    }
    bool stop() {
        if (!std::exchange(armed_, false))
            return true;
        bool ok = apply(startAt() + 2);
        Sleep(1);
        ok &= apply(startAt() + 3);
        return ok;
    }
    bool reset() {
        bool ok = stop();
        if (std::exchange(configured_, false))
            for (size_t i = startAt() + 4; i < (profile_ ? profile_->plan.count : std::size(batches)); ++i)
                ok &= apply(i);
        return ok;
    }

  private:
    size_t startAt() const {
        return profile_ ? profile_->plan.start : startIndex;
    }
    bool apply(size_t index) {
        return configureBatch(stream_, index, profile_);
    }
    Stream& stream_;
    const Profile* profile_;
    bool configured_{}, armed_{};
};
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
        failure_ = NvidiaIssue::startupFailed;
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
        return command(getCredits, 4, &credits_) && credits_ >= requiredCredits && credits_ <= UINT16_MAX;
    }
    NvidiaIssue failure() const {
        return failure_;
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
        const auto command = request.operation == control ? request.fields[2] : request.operation;
        if (!device_.submit(request))
            return false;
        // Only classify the specific driver responses observed on 616.64.
        // A failed WDDM call or an unrelated RM error gives no permission evidence.
        if (command == create && request.status == 0xffffffcb)
            failure_ = NvidiaIssue::accessDenied;
        else if (command == reserveSm && request.status == 0xffffffed && request.fields[4] == 0x63)
            failure_ = NvidiaIssue::inUse;
        return request.received == 1 && request.status == 1 && request.bytes == size;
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
    NvidiaIssue failure_{NvidiaIssue::startupFailed};
    Stream* stream_{};
    Word profiler_{}, credits_{};
    bool sm_{}, hw_{}, bound_{};
};

} // namespace procglass::windows::detail::direct
