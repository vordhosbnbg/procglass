#include "collect/linux/NvidiaCounters.hpp"
#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <fstream>
#include <string>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <thread>
#include <unistd.h>
#include <utility>

// Use the matching installed open kernel module ABI, including its permission query.
#include <class/cl003e.h>
#include <class/cl0080.h>
#include <class/cl2080.h>
#include <class/clb0cd.h>
#include <class/clb2cc.h>
#include <ctrl/ctrl0000/ctrl0000gpu.h>
#include <ctrl/ctrl2080/ctrl2080tmr.h>
#include <ctrl/ctrlb0cc/ctrlb0ccprofiler.h>
#include <nv-ioctl.h>
#include <nv-unix-nvos-params-wrappers.h>
#include <nv_escape.h>
#include <nvos.h>
#include <nvtypes.h>

namespace procglass {
namespace {
#include "CounterProfile.inc"
using namespace std::chrono;
using namespace ga102;
static_assert(std::endian::native == std::endian::little);
struct File {
    File() = default;
    File(const File&) = delete;
    File& operator=(const File&) = delete;
    int fd = -1;
    ~File() {
        if (fd >= 0)
            close(fd);
    }
    bool acquire(const char* p, int mode = O_RDWR) {
        fd = open(p, mode | O_CLOEXEC);
        return fd >= 0;
    }
};
template <unsigned nr, class T> bool call(int fd, T& p) {
    int rc = ioctl(fd, _IOWR(NV_IOCTL_MAGIC, nr, T), &p);
    if (rc < 0) {
        return false;
    }
    return rc == 0;
}
struct Lifecycle {
    File ctl, card, cap;
    NvHandle client = 0;
    static constexpr NvHandle dev = 0xc0000001, sub = 0xc0000002, ev = 0xc0000003, prof = 0xc0000004, ring = 0xc0000005,
                              counter = 0xc0000006;
    static constexpr size_t capacity = 65536;
    struct Buffer {
        NvHandle memory;
        size_t length;
        void* ptr = MAP_FAILED;
        NvP64 token{};
    };
    Buffer records{ring, capacity}, available{counter, 4096};
    bool bound = false, stream = false, hw = false, sm = false;
    unsigned channel = 0;
    uint64_t profileAddress = 0;
    bool alloc(NvHandle parent, NvHandle object, NvU32 cls, void* args = nullptr) {
        NVOS64_PARAMETERS r{};
        r.hRoot = client;
        r.hObjectParent = parent;
        r.hObjectNew = object;
        r.hClass = cls;
        r.pAllocParms = (NvP64)args;
        if (!call<NV_ESC_RM_ALLOC>(ctl.fd, r) || r.status) {
            return false;
        }
        if (cls == NV01_ROOT_CLIENT)
            client = r.hObjectNew;
        return true;
    }
    bool request(NvHandle obj, NvU32 command, void* data = nullptr, NvU32 n = 0) {
        NVOS54_PARAMETERS p{};
        p.hClient = client;
        p.hObject = obj;
        p.cmd = command;
        p.params = (NvP64)data;
        p.paramsSize = n;
        if (!call<NV_ESC_RM_CONTROL>(ctl.fd, p) || p.status) {
            return false;
        }
        return true;
    }
    template <class T> bool control(NvU32 cmd, T& p) {
        return request(prof, cmd, &p, sizeof(p));
    }
    bool create() {
        if (!ctl.acquire("/dev/nvidiactl"))
            return false;
        nv_ioctl_card_info_t info[32]{};
        if (!call<NV_ESC_CARD_INFO>(ctl.fd, info))
            return false;
        if (!info[0].valid || info[0].pci_info.device_id != 0x2208 || info[0].minor_number != 0 ||
            std::any_of(info + 1, info + 32, [](const auto& entry) { return entry.valid; })) {
            return false;
        }
        if (!card.acquire("/dev/nvidia0"))
            return false;
        nv_ioctl_register_fd_t reg{ctl.fd};
        if (!call<NV_ESC_REGISTER_FD>(card.fd, reg))
            return false;
        if (!alloc(0, 0, NV01_ROOT_CLIENT) || !client)
            return false;
        NV0000_CTRL_GPU_GET_ID_INFO_V2_PARAMS id{};
        id.gpuId = info[0].gpu_id;
        if (!request(client, NV0000_CTRL_CMD_GPU_GET_ID_INFO_V2, &id, sizeof(id)))
            return false;
        NV0080_ALLOC_PARAMETERS d{};
        d.deviceId = id.deviceInstance;
        d.hClientShare = client;
        NV2080_ALLOC_PARAMETERS s{};
        s.subDeviceId = id.subDeviceInstance;
        if (!alloc(client, dev, NV01_DEVICE_0, &d) || !alloc(dev, sub, NV20_SUBDEVICE_0, &s))
            return false;
        std::ifstream path("/proc/driver/nvidia/capabilities/profiler-device");
        std::string label;
        int minor = -1;
        if (!(path >> label >> minor) || label != "DeviceFileMinor:" || minor < 0)
            return false;
        if (!cap.acquire(("/dev/nvidia-caps/nvidia-cap" + std::to_string(minor)).c_str(), O_RDONLY))
            return false;
        NVB0CD_ALLOC_PARAMETERS event{NvU64(cap.fd)};
        NVB2CC_ALLOC_PARAMETERS pr{};
        if (!alloc(sub, ev, PROFILER_DEVICE_EVENT, &event) || !alloc(sub, prof, MAXWELL_PROFILER_DEVICE, &pr))
            return false;
        NVB0CC_CTRL_PERMISSION_QUERY_PARAMS permission{};
        if (!control(NVB0CC_CTRL_CMD_PERMISSION_QUERY, permission))
            return false;
        return permission.bDevProfilingPermitted;
    }
    bool storage(Buffer& b, bool ro) {
        NV_MEMORY_ALLOCATION_PARAMS m{};
        m.owner = dev;
        m.size = b.length;
        m.flags = NVOS32_ALLOC_FLAGS_MEMORY_HANDLE_PROVIDED;
        m.attr = (NVOS32_ATTR_LOCATION_PCI << 25) | (NVOS32_ATTR_PHYSICALITY_NONCONTIGUOUS << 27) |
                 (NVOS32_ATTR_COHERENCY_CACHED << 29);
        if (ro)
            m.attr2 = NVOS32_ATTR2_PROTECTION_USER_READ_ONLY << 22;
        return alloc(dev, b.memory, NV01_MEMORY_SYSTEM, &m) && m.size >= b.length;
    }
    bool map(Buffer& b, bool ro) {
        File f;
        if (!f.acquire("/dev/nvidiactl"))
            return false;
        nv_ioctl_nvos33_parameters_with_fd w{};
        w.fd = f.fd;
        auto& m = w.params;
        m.hClient = client;
        m.hDevice = dev;
        m.hMemory = b.memory;
        m.length = b.length;
        m.flags = ro ? NVOS33_FLAGS_ACCESS_READ_ONLY : NVOS33_FLAGS_ACCESS_READ_WRITE;
        if (!call<NV_ESC_RM_MAP_MEMORY>(ctl.fd, w) || m.status) {
            return false;
        }
        b.token = m.pLinearAddress;
        b.ptr = mmap(nullptr, b.length, ro ? PROT_READ : (PROT_READ | PROT_WRITE), MAP_SHARED, f.fd, 0);
        if (b.ptr == MAP_FAILED) {
            return false;
        }
        return true;
    }
    bool prepare() {
        if (!storage(records, false) || !storage(available, true))
            return false;
        NVB0CC_CTRL_ALLOC_PMA_STREAM_PARAMS p{};
        p.hMemPmaBuffer = ring;
        p.pmaBufferSize = capacity;
        p.hMemPmaBytesAvailable = counter;
        if (!control(NVB0CC_CTRL_CMD_ALLOC_PMA_STREAM, p))
            return false;
        channel = p.pmaChannelIdx;
        profileAddress = p.pmaBufferVA;
        stream = true;
        if (!map(records, false) || !map(available, true))
            return false;
        NVB0CC_CTRL_RESERVE_PM_AREA_SMPC_PARAMS s{};
        NVB0CC_CTRL_RESERVE_HWPM_LEGACY_PARAMS h{};
        if (channel != 0 || profileAddress != 4294967296ULL)
            return false;
        if (!(sm = control(NVB0CC_CTRL_CMD_RESERVE_PM_AREA_SMPC, s)))
            return false;
        if (!(hw = control(NVB0CC_CTRL_CMD_RESERVE_HWPM_LEGACY, h)))
            return false;
        if (!(bound = request(prof, NVB0CC_CTRL_CMD_BIND_PM_RESOURCES)))
            return false;
        return true;
    }
    bool unmap(Buffer& b) {
        if (b.ptr == MAP_FAILED)
            return true;
        NVOS34_PARAMETERS u{};
        u.hClient = client;
        u.hDevice = dev;
        u.hMemory = b.memory;
        u.pLinearAddress = b.token;
        bool ok = call<NV_ESC_RM_UNMAP_MEMORY>(ctl.fd, u) && !u.status;
        if (munmap(b.ptr, b.length))
            ok = false;
        b.ptr = MAP_FAILED;
        return ok;
    }
};
bool matchingDevice(std::string_view bus) {
    if (bus != "0000:03:00.0" || geteuid() == 0)
        return false;
    std::ifstream version("/sys/module/nvidia/version");
    std::string v;
    if (!(version >> v) || v != "620.85.02")
        return false;
    std::ifstream file("/proc/driver/nvidia/gpus/0000:03:00.0/information");
    bool id = false, bios = false, firmware = false;
    for (std::string line; getline(file, line);) {
        if (line.starts_with("GPU UUID:") && line.ends_with(expectedGpu))
            id = true;
        if (line.starts_with("Video BIOS:") && line.ends_with("94.02.71.00.af"))
            bios = true;
        if (line.starts_with("GPU Firmware:") && line.ends_with(v))
            firmware = true;
    }
    return id && bios && firmware;
}
} // namespace
struct NvidiaCounters::Session : Lifecycle {
    Time started{};
    ga102::Decoder decoder{Time{}};
    unsigned next = 1;
    unsigned misses = 0;
    size_t offset = 0;
    bool configured = false, running = false;
    static_assert(sizeof(Record) == 3008);
    template <size_t N> bool profile(const Setting (&settings)[N], Batch group) {
        NVB0CC_CTRL_EXEC_REG_OPS_PARAMS p{};
        if (group.count > NVB0CC_REGOPS_MAX_COUNT || group.first + group.count > N)
            return false;
        p.mode = NVB0CC_REGOPS_MODE_ALL_OR_NONE;
        p.regOpCount = group.count;
        for (unsigned i = 0; i < group.count; i++) {
            const auto& item = settings[group.first + i];
            auto& op = p.regOps[i];
            op.regOp = NV2080_CTRL_GPU_REG_OP_WRITE_32;
            op.regOffset = item.offset;
            op.regValueLo = item.value;
            op.regAndNMaskLo = item.mask;
        }
        if (!control(NVB0CC_CTRL_CMD_EXEC_REG_OPS, p))
            return false;
        for (unsigned i = 0; i < group.count; i++)
            if (p.regOps[i].regStatus)
                return false;
        return true;
    }
    bool allocateCredits(bool enable) {
        NVB0CC_CTRL_SET_HS_CREDITS_PARAMS p{};
        p.pmaChannelIdx = channel;
        auto add = [&](NvU8 type, NvU8 index, NvU16 amount) { p.creditInfo[p.numEntries++] = {type, index, amount}; };
        if (enable) {
            NVB0CC_CTRL_GET_TOTAL_HS_CREDITS_PARAMS total{};
            if (!control(NVB0CC_CTRL_CMD_GET_TOTAL_HS_CREDITS, total) || total.numCredits != 256)
                return false;
            add(3, 0, 2);
            for (unsigned i = 0; i < 6; i++)
                add(1, i, 5);
            constexpr unsigned dist[] = {28, 28, 33, 33, 34, 34, 34};
            for (unsigned i = 0; i < 7; i++)
                add(2, i, dist[i]);
        } else {
            for (unsigned i = 0; i < 7; i++)
                add(2, i, 0);
            for (unsigned i = 0; i < 6; i++)
                add(1, i, 0);
            add(3, 0, 0);
        }
        return control(NVB0CC_CTRL_CMD_SET_HS_CREDITS, p) && p.statusInfo.status == 0;
    }
    bool begin() {
        // Binding is sufficient. Leave power features and timestamp frequency alone.
        if (!create() || !prepare())
            return false;
        size_t n = 0;
        for (auto g : beginBatches) {
            if (!profile(beginValues, g))
                return false;
            if (++n == 1 && !allocateCredits(false))
                return false;
        }
        configured = true;
        n = 0;
        for (auto g : configBatches) {
            if (!profile(configValues, g))
                return false;
            ++n;
            if (n == 1 && !allocateCredits(false))
                return false;
            if (n == 3 && !allocateCredits(true))
                return false;
        }
        return true;
    }
    bool gpuTime() {
        NV2080_CTRL_TIMER_GET_TIME_PARAMS t{};
        return request(sub, NV2080_CTRL_CMD_TIMER_GET_TIME, &t, sizeof(t)) && t.time_nsec;
    }
    bool start() {
        if (!configured || running)
            return false;
        for (auto g : startBatches) {
            if (!profile(startValues, g))
                return false;
            running = true;
        }
        return gpuTime();
    }
    bool closeSession() {
        bool ok = true;
        if (std::exchange(running, false)) {
            ok &= gpuTime();
            ok &= profile(stopValues, stopBatches[0]);
            std::this_thread::sleep_for(milliseconds(1));
            ok &= profile(stopValues, stopBatches[1]);
        }
        if (std::exchange(configured, false)) {
            for (auto g : endBatches)
                ok &= profile(endValues, g);
        }
        // A programmed session releases the stream while bound, then releases the
        // profiler object (and its reservations), in the SDK's teardown order.
        if (stream) {
            ok &= unmap(records);
            ok &= unmap(available);
            NVB0CC_CTRL_FREE_PMA_STREAM_PARAMS args{channel};
            ok &= control(NVB0CC_CTRL_CMD_FREE_PMA_STREAM, args);
            stream = false;
            for (auto handle : {ring, counter}) {
                NVOS00_PARAMETERS freeMemory{client, dev, handle, 0};
                ok &= call<NV_ESC_RM_FREE>(ctl.fd, freeMemory) && !freeMemory.status;
            }
        }
        if (bound || hw || sm) {
            NVOS00_PARAMETERS freeProfiler{client, sub, prof, 0};
            ok &= call<NV_ESC_RM_FREE>(ctl.fd, freeProfiler) && !freeProfiler.status;
            bound = hw = sm = false;
        }
        if (client) {
            NVOS00_PARAMETERS f{client, client, client, 0};
            ok &= call<NV_ESC_RM_FREE>(ctl.fd, f) && !f.status;
        }
        return ok;
    }
    ~Session() {
        if (!closeSession())
            std::fputs("ProcGlass could not fully release the NVIDIA profiling session.\n", stderr);
    }
    void snapshot(Record& dst, size_t off) const {
        auto src = static_cast<const unsigned char*>(records.ptr);
        const auto first = std::min(capacity - off, sizeof(Record));
        std::memcpy(&dst, src + off, first);
        if (first < sizeof(Record))
            std::memcpy(reinterpret_cast<unsigned char*>(&dst) + first, src, sizeof(Record) - first);
    }
};

NvidiaCounters::NvidiaCounters() = default;
NvidiaCounters::~NvidiaCounters() = default;
void NvidiaCounters::stop() {
    session_.reset();
}

bool NvidiaCounters::start(std::string_view bus, Time bootOrigin) {
    if (running() || !matchingDevice(bus))
        return false;
    auto session = std::make_unique<Session>();
    if (!session->begin() || !session->start())
        return false;
    timespec stamp{};
    if (clock_gettime(CLOCK_BOOTTIME, &stamp) != 0)
        return false;
    session->started = duration_cast<Time>(seconds(stamp.tv_sec) + nanoseconds(stamp.tv_nsec)) - bootOrigin;
    session->decoder = ga102::Decoder{session->started};
    session_ = std::move(session);
    return true;
}

std::span<const ga102::Interval> NvidiaCounters::read(Time now) {
    if (!running())
        return {};
    auto& session = *session_;
    static_assert(Session::capacity / sizeof(ga102::Record) == std::tuple_size_v<decltype(batch_)>);
    const auto due = (now - session.started) / ga102::Decoder::period;
    if (due < session.next)
        return {};
    // Never replay overwritten records after a stall or suspend. Tear down a broken stream
    // instead of keeping the profiler reserved indefinitely.
    if (due - session.next >= static_cast<long>(batch_.size()) - 1) {
        stop();
        return {};
    }
    size_t count = 0;
    while (session.next <= due) {
        ga102::Record first, second;
        session.snapshot(first, session.offset);
        std::atomic_thread_fence(std::memory_order_acquire);
        session.snapshot(second, session.offset);
        const auto reading = ga102::decode(first);
        if (first != second || !reading || reading->sequence != session.next) {
            if (session.next == due)
                break; // DMA can still be writing this trigger. Retry on the next poll.
            if (++session.misses >= 3) {
                stop();
                break;
            }
        } else {
            session.misses = 0;
            if (const auto interval = session.decoder.push(*reading))
                batch_[count++] = *interval;
        }
        ++session.next;
        session.offset = (session.offset + sizeof(ga102::Record)) % Session::capacity;
    }
    return std::span(batch_).first(count);
}
} // namespace procglass
