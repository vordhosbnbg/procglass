#include "collect/linux/Clock.hpp"
#include "collect/linux/NvidiaCounters.hpp"
#include "collect/linux/NvidiaRecords.hpp"
#include "collect/linux/NvidiaRm.hpp"
#include "collect/linux/NvmlLibrary.hpp"
#include "collect/nvidia/Assembler.hpp"
#include "collect/nvidia/Target.hpp"
#include <bit>
#include <chrono>
#include <cstdio>
#include <fcntl.h>
#include <fstream>
#include <string>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <thread>
#include <unistd.h>

namespace procglass {
namespace {
using namespace std::chrono;
using namespace nvidia;
static_assert(std::endian::native == std::endian::little && sizeof(void*) == 8);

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
    return ioctl(fd, _IOWR(rm::magic, nr, T), &p) == 0;
}

// Resolve the same live device independently through NVML and the RM card
// table. Read peak clocks only at session creation, never the idle clocks.
bool readManagement(const std::string& bus, const rm::Card& card, Target& target) {
    using Number = int (*)(nvml::DeviceHandle*, unsigned*);
    using Clock = int (*)(nvml::DeviceHandle*, unsigned, unsigned*);
    using Text = int (*)(nvml::DeviceHandle*, char*, unsigned);
    nvml::Library lib;
    const auto family = lib.symbol<Number>("nvmlDeviceGetArchitecture");
    const auto minor = lib.symbol<Number>("nvmlDeviceGetMinorNumber");
    const auto cores = lib.symbol<Number>("nvmlDeviceGetNumGpuCores");
    const auto width = lib.symbol<Number>("nvmlDeviceGetMemoryBusWidth");
    const auto maxClock = lib.symbol<Clock>("nvmlDeviceGetMaxClockInfo");
    const auto uuid = lib.symbol<Text>("nvmlDeviceGetUUID");
    const auto bios = lib.symbol<Text>("nvmlDeviceGetVbiosVersion");
    nvml::DeviceHandle* gpu{};
    constexpr Word ampere = 7, sm = 1, memory = 2;
    Word architecture{}, number{};
    if (!lib.ready || !family || !minor || !cores || !width || !maxClock || !uuid || !bios ||
        lib.byBus(bus.c_str(), &gpu) || !gpu || family(gpu, &architecture) || architecture != ampere ||
        minor(gpu, &number) || number != card.minor || cores(gpu, &target.cores) || width(gpu, &target.busWidth) ||
        maxClock(gpu, sm, &target.smMHz) || maxClock(gpu, memory, &target.memoryMHz) ||
        uuid(gpu, target.uuid.data(), target.uuid.size() - 1) || bios(gpu, target.bios.data(), target.bios.size() - 1))
        return false;
    const std::string_view id(target.uuid.data()), version(target.bios.data());
    if (!id.starts_with("GPU-") || version.empty())
        return false;
    std::ifstream file("/proc/driver/nvidia/gpus/" + bus + "/information");
    bool sameId = false, sameBios = false;
    for (std::string line; std::getline(file, line);) {
        if (line.starts_with("GPU UUID:"))
            sameId = rm::matchesField(line, "GPU UUID:", id);
        if (line.starts_with("Video BIOS:"))
            sameBios = rm::matchesField(line, "Video BIOS:", version);
    }
    return sameId && sameBios;
}

struct Lifecycle {
    File ctl, card, cap;
    Word client{};
    static constexpr Word dev = 0xc0000001, sub = 0xc0000002, ev = 0xc0000003, prof = 0xc0000004, ring = 0xc0000005,
                          counter = 0xc0000006;
    static constexpr size_t capacity = ga102::CounterRing::capacity;
    struct Buffer {
        Word memory;
        size_t length;
        void* ptr = MAP_FAILED;
        uint64_t token{};
    };
    Buffer records{ring, capacity}, available{counter, 4096};
    bool stream = false, profiler = false;
    unsigned channel = 0;

    bool alloc(Word parent, Word object, Word type, void* args = nullptr) {
        rm::Allocation r{.client = client, .parent = parent, .object = object, .type = type, .args = args};
        if (!call<rm::allocate>(ctl.fd, r) || r.status)
            return false;
        if (type == rm::rootClient)
            client = r.object;
        return true;
    }
    bool request(Word obj, Word command, void* data = nullptr, Word n = 0) {
        rm::Control p{.client = client, .object = obj, .command = command, .params = data, .size = n};
        return call<rm::control>(ctl.fd, p) && !p.status;
    }
    template <class T> bool control(Word cmd, T& p) {
        return request(prof, cmd, &p, sizeof(p));
    }
    bool submit(topology::Query& q) {
        return request(sub, q.command, q.payload.data(), q.bytes);
    }

    bool identify(std::string_view bus, Target& target) {
        if (!ctl.acquire("/dev/nvidiactl"))
            return false;
        std::array<rm::Card, 32> cards{};
        if (!call<rm::cardInfo>(ctl.fd, cards))
            return false;
        const auto* selected = rm::selectCard(cards, bus);
        if (!selected || !card.acquire(("/dev/nvidia" + std::to_string(selected->minor)).c_str()))
            return false;
        int reg = ctl.fd;
        if (!call<rm::registerFd>(card.fd, reg) || !alloc(0, 0, rm::rootClient) || !client)
            return false;
        rm::GpuId id{.gpu = selected->gpu};
        if (!request(client, rm::getId, &id, sizeof(id)) || id.gpu != selected->gpu || (id.flags & 2u))
            return false; // Linked devices do not identify a single physical counter domain.
        rm::Device d{.instance = id.deviceInstance, .share = client};
        return alloc(client, dev, rm::device, &d) && alloc(dev, sub, rm::subdevice, &id.subDeviceInstance) &&
               topology::readChip(*this, target.architecture, target.implementation) &&
               topology::supportedChip(target.architecture, target.implementation) &&
               readManagement(std::string(bus), *selected, target) &&
               topology::discover(*this, target.layout, target.implementation) && target.validHardware();
    }

    bool permitted() {
        std::ifstream path("/proc/driver/nvidia/capabilities/profiler-device");
        std::string label;
        int minor = -1;
        if (!(path >> label >> minor) || label != "DeviceFileMinor:" || minor < 0)
            return false;
        if (!cap.acquire(("/dev/nvidia-caps/nvidia-cap" + std::to_string(minor)).c_str(), O_RDONLY))
            return false;
        uint64_t descriptor = cap.fd;
        std::array<Word, 2> params{};
        if (!alloc(sub, ev, rm::profilerEvent, &descriptor) || !alloc(sub, prof, rm::profiler, &params))
            return false;
        profiler = true;
        rm::Permission permission{};
        return control(rm::permissionQuery, permission) && permission.allowed == 1;
    }
    bool storage(Buffer& b, bool ro) {
        // NVOS32: caller-provided handle, cached noncontiguous PCI memory.
        rm::Memory m{.owner = dev,
                     .flags = 0x4000,
                     .attr = (1u << 25) | (1u << 27) | (1u << 29),
                     .attr2 = ro ? 1u << 22 : 0u,
                     .size = b.length};
        return alloc(dev, b.memory, rm::systemMemory, &m) && m.size >= b.length;
    }
    bool map(Buffer& b, bool ro) {
        File f;
        if (!f.acquire("/dev/nvidiactl"))
            return false;
        rm::Map m{
            .client = client, .device = dev, .memory = b.memory, .length = b.length, .flags = Word(ro), .fd = f.fd};
        if (!call<rm::mapMemory>(ctl.fd, m) || m.status)
            return false;
        b.token = m.token;
        b.ptr = mmap(nullptr, b.length, ro ? PROT_READ : (PROT_READ | PROT_WRITE), MAP_SHARED, f.fd, 0);
        return b.ptr != MAP_FAILED;
    }
    bool prepare() {
        if (!storage(records, false) || !storage(available, true))
            return false;
        rm::Stream p{.buffer = ring, .size = capacity, .available = counter};
        if (!control(rm::allocateStream, p))
            return false;
        channel = p.channel;
        stream = true;
        if (channel != 0 || p.address != 0x100000000ULL || !map(records, false) || !map(available, true))
            return false;
        rm::U8 sm{}, hw{};
        Word total{};
        return control(rm::reserveSm, sm) && control(rm::reserveHw, hw) && request(prof, rm::bind) &&
               control(rm::getCredits, total) && total == requiredCredits;
    }
    bool unmap(Buffer& b) {
        if (b.ptr == MAP_FAILED)
            return true;
        rm::Unmap u{.client = client, .device = dev, .memory = b.memory, .token = b.token};
        bool ok = call<rm::unmapMemory>(ctl.fd, u) && !u.status;
        if (munmap(b.ptr, b.length))
            ok = false;
        b.ptr = MAP_FAILED;
        return ok;
    }
    bool release(Word parent, Word handle) {
        rm::Release args{client, parent, handle, 0};
        return call<rm::release>(ctl.fd, args) && !args.status;
    }
    ~Lifecycle() {
        bool ok = true;
        if (stream) {
            ok &= unmap(records);
            ok &= unmap(available);
            ok &= control(rm::freeStream, channel);
            ok &= release(dev, ring);
            ok &= release(dev, counter);
        }
        if (profiler)
            ok &= release(sub, prof);
        if (client)
            ok &= release(client, client);
        if (!ok)
            std::fputs("ProcGlass could not fully release the NVIDIA profiling session.\n", stderr);
    }
};
} // namespace

struct NvidiaCounters::Session : Lifecycle {
    std::optional<ga102::CounterRing> reader;
    Time bootOrigin{};
    Profile program;
    bool configured{}, armed{};

    bool apply(Word index) {
        const auto [first, count] = program.plan.requests[index];
        if (!count)
            return allocateCredits(index == program.plan.install);
        rm::Operations p{}; // All-or-none mode.
        if (count > p.rows.size() || first + count > program.plan.used)
            return false;
        p.count = count;
        for (Word i = 0; i < count; ++i) {
            const auto& item = program.operations[first + i];
            auto& op = p.rows[i];
            op.operation = 1; // NV2080_CTRL_GPU_REG_OP_WRITE_32
            op.offset = item.offset;
            op.value = item.value;
            op.mask = item.mask;
        }
        if (!control(rm::execute, p) || p.count != count)
            return false;
        return std::ranges::all_of(std::span(p.rows).first(count), [](auto& row) { return !row.status; });
    }
    bool allocateCredits(bool install) {
        rm::Credits p{};
        auto add = [&](rm::U8 type, rm::U8 index, rm::U16 amount) { p.entries[p.count++] = {type, index, amount}; };
        visitCredits(install, program.plan.memory, program.plan.graphics, add);
        return control(rm::setCredits, p) && !p.status;
    }
    bool begin(std::string_view bus, Target& target) {
        using Generator = assembly::Assembler<assembly::Ampere, assembly::StreamMode::circular>;
        if (!identify(bus, target) || !Generator(target.layout).generate(program) || !permitted() || !prepare())
            return false;
        // Leave power features and timestamp frequency alone. Unwind a partially
        // installed program before releasing the profiling lease.
        configured = true;
        for (Word i = 0; i < program.plan.start; ++i)
            if (!apply(i))
                return false;
        armed = true;
        return apply(program.plan.start) && apply(program.plan.start + 1);
    }
    uint64_t gpuTime() {
        uint64_t t{};
        return request(sub, rm::getTime, &t, sizeof(t)) ? t : 0;
    }
    std::optional<ga102::ClockPair> clocks() {
        // Bracket the driver query. Retry once if the thread was descheduled.
        for (int attempt = 0; attempt < 2; ++attempt) {
            const auto before = clockTime<nanoseconds>(CLOCK_BOOTTIME);
            const auto gpu = gpuTime();
            const auto after = clockTime<nanoseconds>(CLOCK_BOOTTIME);
            if (!gpu || gpu > INT64_MAX || before < bootOrigin || after < before)
                return {};
            if (after - before <= 1ms)
                return ga102::ClockPair{before - bootOrigin + (after - before) / 2, nanoseconds(gpu)};
        }
        return {};
    }
    ~Session() {
        bool ok = true;
        if (armed) {
            ok &= gpuTime() != 0;
            ok &= apply(program.plan.start + 2);
            std::this_thread::sleep_for(milliseconds(1));
            ok &= apply(program.plan.start + 3);
        }
        if (configured)
            for (Word i = program.plan.start + 4; i < program.plan.count; ++i)
                ok &= apply(i);
        if (!ok)
            std::fputs("ProcGlass could not fully reset the NVIDIA counter program.\n", stderr);
    }
};

NvidiaCounters::NvidiaCounters() = default;
NvidiaCounters::~NvidiaCounters() = default;
void NvidiaCounters::stop() {
    session_.reset();
}

bool NvidiaCounters::start(std::string_view bus, Time bootOrigin) {
    if (running() || bus.size() != 12 || geteuid() == 0)
        return false;
    auto session = std::make_unique<Session>();
    Target target;
    if (!session->begin(bus, target))
        return false;
    session->bootOrigin = bootOrigin;
    const auto start = session->clocks();
    if (!start)
        return false;
    session->reader.emplace(*start, target.sources(), target.executionRate(), target.bandwidthRate());
    session_ = std::move(session);
    return true;
}

std::span<const GpuCounterInterval> NvidiaCounters::read(Time now) {
    if (!running())
        return {};
    auto& reader = *session_->reader;
    if (reader.needsCalibration(now)) {
        const auto pair = session_->clocks();
        if (!pair || !reader.calibrate(*pair)) {
            std::fputs("ProcGlass NVIDIA counters stopped due to a failed clock calibration.\n", stderr);
            stop();
            return {};
        }
        now = duration_cast<Time>(pair->boot);
    }
    const auto* data = static_cast<const std::byte*>(session_->records.ptr);
    const auto batch = reader.drain(now, {data, Session::capacity});
    if (batch)
        return *batch;
    std::fprintf(stderr, "ProcGlass NVIDIA counters stopped due to %s.\n", batch.error());
    stop();
    return {};
}
} // namespace procglass
