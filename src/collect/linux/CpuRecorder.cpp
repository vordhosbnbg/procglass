#include "collect/linux/CpuRecorder.hpp"
#include "collect/BackgroundReads.hpp"
#include "collect/CaptureSchedule.hpp"
#include "collect/linux/CgroupScan.hpp"
#include "collect/linux/Clock.hpp"
#include "collect/linux/CollectorClient.hpp"
#include "collect/linux/IntelFeed.hpp"
#include "collect/linux/NvidiaCounters.hpp"
#include "collect/linux/ProcessScan.hpp"
#include "collect/linux/SystemCpu.hpp"

#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <poll.h>
#include <sys/eventfd.h>
#include <sys/timerfd.h>
#include <system_error>
#include <time.h>
#include <unistd.h>
#include <unordered_map>
#include <utility>

namespace procglass {
using namespace std::chrono_literals;
namespace {
void notify(int fd) {
    while (eventfd_write(fd, 1) < 0 && errno == EINTR) {
    }
}
CollectorIssue collectorIssue(int error) {
    switch (error) {
    case ENOENT:
        return CollectorIssue::missingSocket;
    case EACCES:
    case EPERM:
        return CollectorIssue::accessDenied;
    case ECONNREFUSED:
        return CollectorIssue::inactiveSocket;
    case ETIMEDOUT:
        return CollectorIssue::timedOut;
    case EPROTO:
    case EMSGSIZE:
        return CollectorIssue::incompatibleReply;
    case ECONNRESET:
    case EPIPE:
        return CollectorIssue::disconnected;
    default:
        return CollectorIssue::systemError;
    }
}
bool waitForDeadline(int timer, int control, Milliseconds deadline, int collectorFd) {
    const itimerspec schedule{{}, {deadline.count() / 1000, (deadline.count() % 1000) * 1000000}};
    if (timerfd_settime(timer, TFD_TIMER_ABSTIME, &schedule, nullptr) < 0)
        return false;
    pollfd input[]{{control, POLLIN, 0}, {timer, POLLIN, 0}, {collectorFd, POLLIN, 0}};
    int count;
    do {
        count = poll(input, std::size(input), -1);
    } while (count < 0 && errno == EINTR);
    if (count < 0)
        return false;
    for (const auto& source : std::span(input).first<2>()) {
        if (source.revents & (POLLERR | POLLHUP | POLLNVAL))
            return false;
        if (source.revents & POLLIN) {
            std::uint64_t signals;
            ssize_t bytes;
            do {
                bytes = read(source.fd, &signals, sizeof(signals));
            } while (bytes < 0 && errno == EINTR);
            if (bytes != sizeof(signals))
                return false;
        }
    }
    return true;
}

using CgroupDiscovery = BackgroundReads<CgroupMember, ResolvedCgroupPath, 32>;

class InvocationCache {
  public:
    explicit InvocationCache(bool readMembership)
        : readMembership_(readMembership), worker_([](Request request, ProcessObservation& result) {
              if (readProcessInvocation(request.key, request.readMembership, result))
                  result.invocationObserved = clockTime(CLOCK_BOOTTIME);
          }) {
        cache_.reserve(limit);
    }

    void receive(Milliseconds elapsed, Milliseconds origin) {
        readyCount_ = freshCount_ = refreshCount_ = 0;
        if (elapsed >= pruneAt_) {
            std::erase_if(cache_, [&](const auto& entry) { return elapsed - entry.second.lastSeen > 2s; });
            pruneAt_ = elapsed + 1s;
        }
        const auto count = worker_.receive(results_);
        for (auto& result : std::span(results_).first(count)) {
            const auto entry = cache_.find(result.key);
            if (result.invocationObserved) {
                *result.invocationObserved -= origin;
                if (entry != cache_.end()) {
                    std::swap(entry->second.observation, result);
                    entry->second.nextRead = elapsed + 5s;
                    ready_[readyCount_++] = &entry->second.observation;
                } else {
                    ready_[readyCount_++] = &result;
                }
            } else if (entry != cache_.end()) {
                entry->second.nextRead = elapsed + 1s;
            }
        }
    }

    [[nodiscard]] std::span<const ProcessObservation* const> resolved() const {
        return std::span(ready_).first(readyCount_);
    }

    const ProcessObservation* observe(ProcessKey key, Milliseconds elapsed) {
        auto entry = cache_.find(key);
        if (entry == cache_.end()) {
            if (cache_.size() == limit)
                return nullptr;
            entry = cache_.try_emplace(key).first;
        }
        auto& cached = entry->second;
        cached.lastSeen = elapsed;
        if (elapsed >= cached.nextRead) {
            // Collect both priorities while the entry is hot. No second walk of the process table.
            const bool known = cached.observation.invocationObserved.has_value();
            auto& count = known ? refreshCount_ : freshCount_;
            if (count < Worker::batchLimit)
                (known ? refresh_ : fresh_)[count++] = {key, &cached};
        }
        return cached.observation.invocationObserved ? &cached.observation : nullptr;
    }

    void submit(Milliseconds elapsed) {
        if (!freshCount_ && !refreshCount_)
            return;
        std::array<Request, Worker::batchLimit> requests;
        const auto count = std::min<unsigned>(requests.size(), freshCount_ + refreshCount_);
        const auto candidate = [&](unsigned i) { return i < freshCount_ ? fresh_[i] : refresh_[i - freshCount_]; };
        for (unsigned i = 0; i < count; ++i)
            requests[i] = {candidate(i).key, readMembership_};
        if (worker_.submit(std::span(requests).first(count)))
            for (unsigned i = 0; i < count; ++i)
                candidate(i).entry->nextRead = elapsed + 1s;
    }

  private:
    struct Request {
        ProcessKey key;
        bool readMembership{};
    };
    using Worker = BackgroundReads<Request, ProcessObservation, 64>;
    struct Entry {
        ProcessObservation observation;
        Milliseconds lastSeen{}, nextRead{};
    };
    // Node addresses survive unordered_map growth. Pruning precedes collection and
    // the background thread only receives keys, never pointers into the cache.
    struct Candidate {
        ProcessKey key;
        Entry* entry;
    };
    std::array<Candidate, Worker::batchLimit> fresh_, refresh_;
    unsigned freshCount_{}, refreshCount_{};
    static constexpr unsigned limit = 2 * ProcessScan::limit;
    bool readMembership_;
    std::unordered_map<ProcessKey, Entry, ProcessKeyHash> cache_;
    std::array<ProcessObservation, Worker::batchLimit> results_;
    std::array<const ProcessObservation*, Worker::batchLimit> ready_{};
    unsigned readyCount_{};
    Milliseconds pruneAt_{};
    Worker worker_;
};
} // namespace

struct CpuRecorder::WorkloadSampler {
    ProcessScan tasks;
    CgroupScan groups;
    AttributionCapture capture;
    const Milliseconds period, servicePeriod;
    const bool fallback, automatic;
    const std::uint16_t collectorFields;
    std::atomic<WorkloadCaptureStatus> status;
    std::unique_ptr<collector::Client> client;
    std::unique_ptr<std::array<collector::ProcessCounters, collector::recordLimit>> records;
    std::unique_ptr<collector::IoBatch> io;
    IntelFeed intel;
    IntelSample gpu;
    std::vector<TransferCounter> transfers;
    std::unique_ptr<ProcessScan> cpuTasks;
    std::unique_ptr<InvocationCache> invocations;
    std::vector<const ProcessObservation*> identities;
    using GroupPath = std::pair<std::uint64_t, std::string_view>;
    std::vector<GroupPath> groupPaths;
    struct GroupLookup {
        std::uint64_t id{};
        std::string path;
        Milliseconds retryAt{};
    };
    static constexpr unsigned groupLookupLimit = 128;
    std::vector<GroupLookup> groupLookups;
    std::unique_ptr<CgroupDiscovery> discovery;
    std::array<ResolvedCgroupPath, CgroupDiscovery::batchLimit> discoveredPaths;
    std::vector<ProcessObservation> merged;
    Milliseconds requestedSlot{}, requestedAt{}, helperDeadline{}, helperRequestAt{}, fallbackAt{}, metadataAt{};
    Milliseconds topologyAt{};
    bool hadHelper{}, gap{}, failureReported{};
    bool trackTransfers{};
    std::uint16_t unsupported{}, requestedFields{};

    WorkloadSampler(WorkloadOptions options, const DeviceNames& devices)
        : capture(sysconf(_SC_CLK_TCK), options.fast ? WorkloadHistory::fastFrameLimit : WorkloadHistory::frameLimit),
          period(options.fast ? 100ms : AttributionCapture::cadence),
          servicePeriod(options.fast ? AttributionCapture::fastServiceCadence : AttributionCapture::cadence),
          fallback(options.fallback), automatic(!options.alternateCollectorSocket.empty()),
          collectorFields(collector::cpu | (options.kernelMembership ? collector::cgroup : 0u) |
                          (options.kernelResident ? collector::resident : 0u) |
                          (options.kernelDeviceIo && !options.schedulerEvents ? collector::deviceIo : 0u) |
                          (options.schedulerEvents ? collector::scheduler : 0u)),
          status(options.collectorSocket.empty()
                     ? WorkloadCaptureStatus{WorkloadCaptureMode::procfs, CollectorIssue::none,
                                             static_cast<std::uint16_t>(period.count())}
                     : inactiveStatus()),
          intel(options.kernelGpu && !options.schedulerEvents ? std::span(devices.gpus)
                                                              : std::span<const GpuAdapter>{}) {
        if (!options.collectorSocket.empty()) {
            client = std::make_unique<collector::Client>(options.collectorSocket, options.alternateCollectorSocket);
            records = std::make_unique<std::array<collector::ProcessCounters, collector::recordLimit>>();
            if (collectorFields & collector::deviceIo) {
                io = std::make_unique<collector::IoBatch>();
                transfers.reserve(collector::IoBatch::limit);
            }
            invocations = std::make_unique<InvocationCache>(!(collectorFields & collector::cgroup));
            if (collectorFields & collector::cgroup) {
                groupPaths.reserve(CgroupScan::limit);
                groupLookups.reserve(groupLookupLimit);
                discovery = std::make_unique<CgroupDiscovery>([](CgroupMember member, ResolvedCgroupPath& result) {
                    result.id = member.id;
                    (void)readCgroupPath(member, result.path);
                });
            }
        }
        if (options.cpuOnly)
            cpuTasks = std::make_unique<ProcessScan>();
        if (client || cpuTasks) {
            identities.reserve(ProcessScan::limit);
            merged.reserve(ProcessScan::limit);
        }
    }

    int pendingFd() const {
        return client ? client->pendingFd() : -1;
    }

    Milliseconds nextHelperDeadline() const {
        const auto next = pendingFd() >= 0 ? helperDeadline : helperRequestAt;
        return fallback && !hadHelper ? std::min(next, fallbackAt) : next;
    }

    Milliseconds activeServicePeriod() const {
        return fallback && client && !hadHelper ? AttributionCapture::cadence : servicePeriod;
    }

    WorkloadCaptureStatus inactiveStatus(CollectorIssue issue = CollectorIssue::none, int systemError = 0) const {
        return {fallback ? WorkloadCaptureMode::fallback : WorkloadCaptureMode::waiting, issue,
                fallback ? static_cast<std::uint16_t>(AttributionCapture::cadence.count()) : std::uint16_t{},
                systemError};
    }

    void loseHelper(Milliseconds elapsed, int error, CollectorIssue issue) {
        if (hadHelper || (!fallback && !failureReported))
            gap = true;
        if (hadHelper)
            fallbackAt = elapsed + 1ms;
        const bool unavailable = error == ENOENT || error == EACCES || error == ECONNREFUSED;
        if (!failureReported && (!automatic || hadHelper || !unavailable))
            std::fprintf(stderr, "ProcGlass workload helper: %s\n", std::strerror(error));
        status.store(inactiveStatus(issue, error), std::memory_order_relaxed);
        failureReported = true;
        hadHelper = false;
        unsupported = 0;
        client->disconnect();
        helperRequestAt = elapsed + 1s;
    }

    std::optional<collector::SnapshotHeader> receive(Milliseconds elapsed) {
        if (pendingFd() < 0)
            return {};
        const auto snapshot = client->receive(*records, io.get(), &gpu);
        if (snapshot && snapshot->status == collector::Status::ok && elapsed < helperDeadline) {
            if (!hadHelper)
                status.store(
                    {collectorFields & collector::scheduler ? WorkloadCaptureMode::scheduler : WorkloadCaptureMode::bpf,
                     CollectorIssue::none, static_cast<std::uint16_t>(period.count())},
                    std::memory_order_relaxed);
            hadHelper = true;
            failureReported = false;
            return *snapshot;
        }
        if (!snapshot && snapshot.error() == ECONNRESET && elapsed < helperDeadline) {
            // Retry the newest optional field first. Either may appear after a layout change.
            if ((requestedFields & collector::drmClient) ||
                ((requestedFields & collector::intelGpu) && !intel.active())) {
                unsupported |= (requestedFields & collector::drmClient) ? collector::drmClient : collector::intelGpu;
                if (hadHelper) {
                    gap = true;
                    hadHelper = false;
                    status.store(inactiveStatus(), std::memory_order_relaxed);
                }
                return {};
            }
            // An older helper closes on unknown fields. Preserve RSS when only device I/O is new.
            if (!hadHelper && (requestedFields & (collector::deviceIo | collector::resident))) {
                unsupported |= (requestedFields & collector::deviceIo) ? collector::deviceIo : collector::resident;
                return {};
            }
        }
        if (elapsed >= helperDeadline)
            loseHelper(elapsed, ETIMEDOUT, CollectorIssue::timedOut);
        else if (snapshot)
            loseHelper(elapsed, EIO, CollectorIssue::rejectedSnapshot);
        else if (snapshot.error() != EAGAIN)
            loseHelper(elapsed, snapshot.error(), collectorIssue(snapshot.error()));
        return {};
    }

    void request(Milliseconds elapsed, const TrackingSources& sources, Milliseconds hardwarePeriod, SamplesDue& due) {
        if (pendingFd() >= 0 || elapsed < helperRequestAt)
            return;
        requestedFields = collectorFields & ~unsupported;
        if (!trackTransfers)
            requestedFields &= ~collector::deviceIo;
        requestedSlot = elapsed - elapsed % period;
        if (!(unsupported & collector::intelGpu))
            requestedFields |= intel.request(sources, requestedSlot, hardwarePeriod);
        if (due.gpuMemory && !(unsupported & collector::drmClient) && intel.tracksMemory(sources))
            requestedFields |= collector::drmClient;
        if (const auto sent = client->request(requestedFields); sent) {
            if (requestedFields & collector::drmClient)
                due.gpuMemory.reset();
            requestedAt = elapsed;
            helperRequestAt = requestedSlot + period;
            // Socket activation can start and verify the iterator while procfs capture is running.
            helperDeadline = elapsed + (fallback && !hadHelper ? 3s : period);
        } else {
            loseHelper(elapsed, sent.error(), collectorIssue(sent.error()));
        }
    }

    bool useFallback(Milliseconds elapsed) {
        if (!fallback || hadHelper || elapsed < fallbackAt)
            return false;
        fallbackAt = elapsed + AttributionCapture::cadence;
        return true;
    }

    void refreshMetadata(Milliseconds elapsed) {
        if (elapsed < metadataAt)
            return;
        identities.clear();
        if (tasks.sample())
            for (const auto& observation : tasks.processes())
                identities.push_back(&observation);
        std::ranges::sort(identities, {}, [](const ProcessObservation* task) { return task->key; });
        metadataAt = elapsed + 1s;
    }

    void joinMetadata(ProcessObservation& out, ProcessKey key) {
        const auto at =
            std::ranges::lower_bound(identities, key, {}, [](const ProcessObservation* task) { return task->key; });
        if (at != identities.end() && (*at)->key == key) {
            out = **at;
        } else {
            out = {};
            out.key = key;
        }
    }

    std::span<const ProcessObservation> merge(const collector::SnapshotHeader& snapshot, Milliseconds elapsed,
                                              Milliseconds bootOrigin) {
        invocations->receive(elapsed, bootOrigin);
        merged.resize(snapshot.count);
        for (unsigned i = 0; i < snapshot.count; ++i) {
            const auto& row = (*records)[i];
            auto& out = merged[i];
            const ProcessKey key{row.pid, row.startTicks};
            if (const auto* invocation = invocations->observe(key, elapsed)) {
                // Rows often stay in the same position for thousands of samples. A
                // discovery or periodic metadata refresh supplies a new observation time.
                if (out.key != key || out.invocationObserved != invocation->invocationObserved)
                    out = *invocation;
                else if (discovery && !(row.available & collector::cgroup))
                    out.cgroup.clear();
            } else {
                out.key = key;
                out.parent = out.group = out.session = 0;
                out.terminal = 0;
                out.command.clear();
                out.executable.clear();
                out.arguments.clear();
                out.cgroup.clear();
                out.executableClipped = out.argumentsClipped = false;
                out.invocationObserved.reset();
            }
            out.cpuNanoseconds = row.available & collector::cpu ? std::optional{row.cpuNs} : std::nullopt;
            out.cgroupId = row.available & collector::cgroup ? row.cgroupId : 0;
            out.residentBytes = row.available & collector::resident ? std::optional{row.residentBytes} : std::nullopt;
            out.io = row.available & collector::storage ? std::optional{ProcessIo{row.readBytes, row.writtenBytes}}
                                                        : std::nullopt;
        }
        invocations->submit(elapsed);
        return merged;
    }

    void indexGroupPaths() {
        groupPaths.clear();
        for (const auto& group : groups.groups())
            groupPaths.emplace_back(group.id, group.path);
        std::ranges::sort(groupPaths, {}, &GroupPath::first);
        groupLookups.clear();
    }

    unsigned resolveMembership(Milliseconds elapsed) {
        const auto findLookup = [&](std::uint64_t id) {
            return std::ranges::lower_bound(groupLookups, id, {}, &GroupLookup::id);
        };
        const auto completed = discovery->receive(discoveredPaths);
        for (auto& result : std::span(discoveredPaths).first(completed)) {
            const auto entry = findLookup(result.id);
            if (entry != groupLookups.end() && entry->id == result.id)
                entry->path.swap(result.path);
        }
        std::array<CgroupMember, CgroupDiscovery::batchLimit> pending;
        unsigned count = 0, missing = 0;
        for (std::size_t i = 0; i < merged.size(); ++i) {
            const auto& row = (*records)[i];
            auto& path = merged[i].cgroup;
            if (!(row.available & collector::cgroup)) {
                path.clear();
                ++missing;
                continue;
            }
            const auto group = std::ranges::lower_bound(groupPaths, row.cgroupId, {}, &GroupPath::first);
            if (group != groupPaths.end() && group->first == row.cgroupId) {
                path = group->second;
                continue;
            }
            const auto found = findLookup(row.cgroupId);
            const auto* entry = found != groupLookups.end() && found->id == row.cgroupId ? &*found : nullptr;
            if (entry && !entry->path.empty()) {
                path = entry->path;
                continue;
            }
            path.clear();
            ++missing;
            if (count < pending.size() &&
                (entry ? elapsed >= entry->retryAt : groupLookups.size() < groupLookupLimit) &&
                std::ranges::none_of(
                    std::span(pending).first(count), [&](const auto member) { return member.id == row.cgroupId; }))
                pending[count++] = {row.cgroupId, row.pid};
        }
        const auto batch = std::span(pending).first(count);
        if (discovery->submit(batch))
            for (const auto member : batch) {
                const auto found = findLookup(member.id);
                if (found != groupLookups.end() && found->id == member.id)
                    found->retryAt = elapsed + 500ms;
                else if (groupLookups.size() < groupLookupLimit)
                    groupLookups.insert(found, {member.id, {}, elapsed + 500ms});
            }
        return missing;
    }

    GpuUsageBatches usage;
    GpuMemorySnapshots memories;
    std::array<std::size_t, GpuPercentages::capacity> consumedUsage{};
    std::vector<GpuClientAmount> usageClients;
    bool pendingUsage{}, pendingMemory{};
    std::array<Milliseconds, GpuPercentages::capacity> memoryPeriods{};

    void readDeviceClients(HardwareSampler& sampler, const TrackingSources& sources, bool gpuUsage, bool gpuMemory,
                           std::span<const unsigned> drmPids = {}) {
        if (gpuUsage) {
            sampler.readGpuClientUsage(sources, usage);
            consumedUsage.fill(0);
            pendingUsage = true;
        }
        if (gpuMemory) {
            sampler.readGpuClientMemory(sources, memories, drmPids);
            pendingMemory = true;
        }
    }

    struct BufferSample {
        std::size_t slot;
        Milliseconds boot, awake;
        float bytes;
    };
    std::optional<BufferSample> readBuffers(HardwareSampler& sampler, const TrackingSources& sources,
                                            Milliseconds bootOrigin, Milliseconds awakeOrigin, Milliseconds period,
                                            const std::optional<collector::SnapshotHeader>& snapshot) {
        const auto& gpus = sampler.devices().gpus;
        for (std::size_t i = 0; i < gpus.size(); ++i) {
            if (!sources.vram[i] || gpus[i].monitor == GpuMonitor::standard)
                continue;
            std::array<unsigned, collector::recordLimit> candidates;
            std::size_t count{};
            if (snapshot && !snapshot->omitted && (snapshot->request.fields & collector::drmClient))
                for (const auto& task : std::span(*records).first(snapshot->count))
                    if (task.available & collector::drmClient)
                        candidates[count++] = task.pid;
            // Only the integrated i915 adapter has a system-memory chart.
            // Its timestamp is the midpoint of the fdinfo scan, independent
            // of when a process label or the next hardware sample arrives.
            const auto before = clockTime(CLOCK_MONOTONIC) - awakeOrigin;
            const auto start = clockTime(CLOCK_BOOTTIME) - bootOrigin;
            readDeviceClients(sampler, sources, false, true, std::span(candidates).first(count));
            const auto finish = clockTime(CLOCK_BOOTTIME) - bootOrigin;
            const auto after = clockTime(CLOCK_MONOTONIC) - awakeOrigin;
            auto& memory = memories[i];
            memoryPeriods[i] = period;
            if (std::chrono::abs((after - before) - (finish - start)) > 2ms) {
                memory.available = false;
                memory.clients.clear();
            }
            const auto time = std::chrono::ceil<Milliseconds>(*memory.time - bootOrigin);
            const auto offset = ((before - start) + (after - finish)) / 2;
            double sum = 0;
            for (const auto& client : memory.clients)
                sum += client.amount;
            return BufferSample{i, time, time + offset,
                                memory.available ? static_cast<float>(sum) : GpuActivity::missing};
        }
        return {};
    }

    void publishDeviceClients(Milliseconds origin, bool flushUsage = false, bool flushMemory = false) {
        if (!pendingUsage && !pendingMemory)
            return;
        const auto& history = capture.history();
        const auto count = history.frameCount();
        const auto processEnd = count ? history.frame(count - 1).end : Milliseconds{};
        if (pendingUsage) {
            pendingUsage = false;
            for (std::size_t i = 0; i < usage.size(); ++i) {
                auto& batch = usage[i];
                if (batch.gap) {
                    capture.observeClients(Resource::gpu, i, *batch.gap - origin, {}, false, false, batch.omitted);
                    batch.gap.reset();
                }
                auto& consumed = consumedUsage[i];
                while (consumed < batch.points.size()) {
                    const auto time = batch.points[consumed].time - origin;
                    if (!flushUsage && time >= processEnd) {
                        pendingUsage = true;
                        break;
                    }
                    usageClients.clear();
                    do {
                        usageClients.push_back(batch.points[consumed++].client);
                    } while (consumed < batch.points.size() && batch.points[consumed].time - origin == time);
                    const auto omitted = consumed == batch.points.size() ? batch.omitted : 0;
                    capture.observeClients(Resource::gpu, i, time, usageClients, true, !omitted, omitted);
                }
            }
        }
        if (pendingMemory) {
            pendingMemory = false;
            for (std::size_t i = 0; i < memories.size(); ++i) {
                auto& snapshot = memories[i];
                if (!snapshot.time)
                    continue;
                const auto time = *snapshot.time - origin;
                if (!flushMemory && snapshot.available && time >= processEnd) {
                    pendingMemory = true;
                    continue;
                }
                capture.observeClients(Resource::vram, i, time, snapshot.clients, snapshot.available, snapshot.complete,
                                       snapshot.omitted, memoryPeriods[i]);
                snapshot.time.reset();
            }
        }
    }

    std::array<TrackedDisk, DeviceNames::maxIoDevices> disks;
    struct ServiceSample {
        ServiceAttributionInput input;
        Milliseconds boot{}, awake{};
    };

    ServiceSample readServices(HardwareSampler& sampler, const TrackingSources& sources,
                               const HardwareReading* hardware, Milliseconds slot, Milliseconds servicePeriod) {
        ServiceSample sample;
        auto& services = sample.input;
        unsigned diskCount = 0;
        const auto& devices = sampler.devices();
        for (unsigned i = 0; i < devices.disks.size(); ++i) {
            if (!sources.disks[i] || devices.disks[i].name == devices.disk)
                continue;
            if (const auto reading = hardware ? hardware->disks[i] : sampler.readDisk(i))
                disks[diskCount++] = {i, reading->identity, reading->generation};
        }
        services.otherDisks = std::span(disks).first(diskCount);
        services.primaryDisk = sampler.defaultDisk();
        const auto disk = services.primaryDisk < DeviceNames::maxIoDevices && sources.disks[services.primaryDisk]
                              ? (hardware ? hardware->disk : sampler.readDisk())
                              : std::nullopt;
        if (disk)
            services.disk = DiskStamp{disk->identity, disk->generation};
        const auto groupStartBoot = clockTime(CLOCK_BOOTTIME);
        const auto groupStartAwake = clockTime(CLOCK_MONOTONIC);
        const auto diskId = disk ? std::optional(disk->identity) : std::nullopt;
        const auto oldTopology = groups.topologyRevision();
        if (servicePeriod == AttributionCapture::fastServiceCadence) {
            const bool reconcile = slot >= topologyAt;
            if (reconcile)
                topologyAt = slot + 4s;
            services.coverage.groupScan = groups.sampleCached(diskId, services.otherDisks, reconcile);
        } else {
            services.coverage.groupScan = groups.sample(diskId, services.otherDisks);
        }
        sample.awake = (groupStartAwake + clockTime(CLOCK_MONOTONIC)) / 2;
        sample.boot = (groupStartBoot + clockTime(CLOCK_BOOTTIME)) / 2;
        services.period = servicePeriod;
        services.groups = groups.groups();
        if ((collectorFields & collector::cgroup) && oldTopology != groups.topologyRevision())
            indexGroupPaths();
        services.coverage.missedGroups = groups.coverage().missed;
        services.coverage.missingGroupIo = groups.coverage().missingIo;
        services.coverage.omitted = groups.coverage().overflow;
        return sample;
    }

    TransferScan deviceTransfers(const HardwareSampler& sampler, const TrackingSources& tracking) {
        TransferScan result{
            .primaryDisk = sampler.defaultDisk(), .diskLoss = io->blockLoss, .networkLoss = io->networkLoss};
        transfers.clear();
        // Device names are display labels. Use the same sysfs bindings as the hardware graphs.
        for (const bool network : {false, true}) {
            if (!(io->sources & (network ? collector::network : collector::block)))
                continue;
            const auto& tracked = network ? tracking.interfaces : tracking.disks;
            auto& available = network ? result.interfaces : result.disks;
            for (std::size_t slot = 0; slot < tracked.size(); ++slot) {
                if (!tracked[slot])
                    continue;
                const auto device = sampler.io().binding(network, slot);
                if (!device.identity || !device.generation)
                    continue;
                available.set(slot);
                for (const auto& row : std::span(io->records).first(io->count)) {
                    if ((row.source == collector::network) != network || row.identity != device.identity ||
                        row.generation != device.generation)
                        continue;
                    transfers.push_back(
                        {{{row.pid, row.startTicks}, static_cast<std::uint8_t>(slot), network}, row.input, row.output});
                }
            }
        }
        result.counters = transfers;
        return result;
    }

    AttributionInput read(const std::optional<collector::SnapshotHeader>& snapshot, Milliseconds elapsed,
                          Milliseconds bootOrigin) {
        AttributionInput input{};
        input.period = client && !snapshot ? AttributionCapture::cadence : period;
        if (snapshot) {
            input.coverage.source =
                collectorFields & collector::scheduler ? WorkloadCounterSource::scheduler : WorkloadCounterSource::bpf;
            input.coverage.processScan = true;
            input.coverage.omitted = snapshot->omitted;
            input.coverage.missingTaskCpu = snapshot->unavailable;
            input.processes = merge(*snapshot, elapsed, bootOrigin);
            input.resolvedInvocations = invocations->resolved();
            input.coverage.unlabeledTasks = static_cast<unsigned>(std::ranges::count_if(
                input.processes, [](const ProcessObservation& task) { return !task.invocationObserved; }));
            if (discovery && (snapshot->request.fields & collector::cgroup))
                input.coverage.unresolvedMembership = resolveMembership(elapsed);
            input.coverage.missingTaskIo = static_cast<unsigned>(
                std::ranges::count_if(input.processes, [](const ProcessObservation& task) { return !task.io; }));
        } else if (cpuTasks) {
            refreshMetadata(elapsed);
            input.coverage.processScan = cpuTasks->sample(ProcessRead::cpuOnly);
            const auto counters = cpuTasks->processes();
            merged.resize(counters.size());
            for (std::size_t i = 0; i < counters.size(); ++i) {
                auto& out = merged[i];
                joinMetadata(out, counters[i].key);
                out.cpuTicks = counters[i].cpuTicks;
                out.residentBytes.reset();
                out.io.reset();
            }
            input.processes = merged;
            input.coverage.missedProcesses = cpuTasks->coverage().missed;
            input.coverage.missingTaskIo = static_cast<unsigned>(merged.size());
            input.coverage.omitted = cpuTasks->coverage().overflow;
        } else {
            input.coverage.processScan = tasks.sample();
            input.processes = tasks.processes();
            input.coverage.missedProcesses = tasks.coverage().missed;
            input.coverage.missingTaskIo = tasks.coverage().missingIo;
            input.coverage.omitted = tasks.coverage().overflow;
            metadataAt = {};
        }
        return input;
    }
};
CpuRecorder::CpuRecorder(bool workloads, const GraphLayout& layout, WorkloadOptions options)
    : requestedTracking_(resolveGraphs(layout, sampler_.devices()).tracking), activeTracking_(requestedTracking_),
      capture_(sampler_.devices(), sysconf(_SC_CLK_TCK)) {
    capture_.snapshot().publishTo(published_, true);
    if (workloads) {
        workloads_ = std::make_unique<WorkloadSampler>(options, sampler_.devices());
        publishedWorkloads_ = std::make_unique<WorkloadHistory>(workloads_->capture.history().frameCapacity());
        workloads_->trackTransfers = requestedTracking_.disks.any() || requestedTracking_.interfaces.any();
    }
}

std::expected<std::unique_ptr<CpuRecorder>, std::string>
CpuRecorder::start(bool workloads, const GraphLayout& layout, WorkloadOptions options, bool nvidiaCounters) {
    try {
        auto recorder = std::unique_ptr<CpuRecorder>(new CpuRecorder(workloads, layout, options));
        recorder->nvidiaCounters_ = nvidiaCounters;
        recorder->timer_ = timerfd_create(CLOCK_BOOTTIME, TFD_CLOEXEC);
        recorder->ready_ = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
        recorder->control_ = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
        if (recorder->timer_ < 0 || recorder->ready_ < 0 || recorder->control_ < 0)
            return std::unexpected("Cannot create CPU recorder event descriptors");
        recorder->worker_ = std::thread(&CpuRecorder::collect, recorder.get());
        return recorder;
    } catch (const std::system_error& error) {
        return std::unexpected(std::string(error.what()));
    }
}

CpuRecorder::~CpuRecorder() {
    if (worker_.joinable()) {
        requestedStep_.store(0);
        notify(control_);
        worker_.join();
    }
    for (int fd : {timer_, ready_, control_})
        if (fd >= 0)
            close(fd);
}

void CpuRecorder::setSamplingInterval(SamplingInterval interval) {
    if (requestedStep_.exchange(interval.step()) != interval.step())
        notify(control_);
}

WorkloadCaptureStatus CpuRecorder::workloadCaptureStatus() const {
    return workloads_ ? workloads_->status.load(std::memory_order_relaxed) : WorkloadCaptureStatus{};
}

void CpuRecorder::setNvidiaCounters(bool enabled) {
    if (nvidiaCounters_.exchange(enabled) != enabled) {
        countersChanged_ = true;
        notify(control_);
    }
}

void CpuRecorder::setGraphLayout(const GraphLayout& layout) {
    const auto next = resolveGraphs(layout, sampler_.devices()).tracking;
    {
        std::lock_guard lock(layoutMutex_);
        if (requestedTracking_ == next)
            return;
        // A remove and re-add between samples must still break the old baseline.
        if (retained_)
            retained_->intersect(next);
        else
            retained_ = next;
        requestedTracking_ = next;
    }
    notify(control_);
}

void CpuRecorder::applyLayout(TrackingSources* inFlight) {
    std::unique_lock lock(layoutMutex_, std::try_to_lock);
    if (!lock || !retained_)
        return;
    const auto retained = *retained_;
    const auto next = requestedTracking_;
    retained_.reset();
    lock.unlock();

    capture_.retainSources(retained);
    sampler_.thermals().retainDisks(retained);
    sampler_.retainGpuSources(retained);
    continuousWorkSources_.intersect(retained);
    continuousServiceSources_.intersect(retained);
    if (inFlight)
        inFlight->intersect(retained);
    if (activeTracking_.gpuBusy != next.gpuBusy)
        countersChanged_ = true;
    if (workloads_) {
        for (std::size_t i = 0; i < workloads_->memories.size(); ++i)
            if (!retained.vram[i])
                workloads_->memories[i].time.reset();
        workloads_->intel.retain(retained, capture_);
        workloads_->trackTransfers = next.disks.any() || next.interfaces.any();
    }
    activeTracking_ = next;
}

void CpuRecorder::publish() {
    // Set this before trying the lock so the last reader cannot miss a deferred refresh.
    publicationPending_ = true;
    std::unique_lock lock(publicationMutex_, std::try_to_lock);
    if (!lock)
        return;
    publicationPending_ = false;
    capture_.snapshot().publishTo(published_, true);
    // Publish the hint with the snapshot. A later socket state could describe a different sample.
    published_.workloadPending = workloads_ && workloads_->hadHelper && workloads_->pendingFd() >= 0;
    if (workloads_ && publishedWorkloads_->publicationId() != workloads_->capture.history().publicationId())
        workloads_->capture.history().publishTo(*publishedWorkloads_);
    lock.unlock();
    notify(ready_);
}

void CpuRecorder::releasePublication(std::unique_lock<std::mutex>& lock) {
    lock.unlock();
    if (publicationPending_)
        notify(control_);
}

void CpuRecorder::collect() {
    using Microseconds = std::chrono::microseconds;
    const auto bootOrigin = clockTime(CLOCK_BOOTTIME);
    const auto awakeOrigin = clockTime(CLOCK_MONOTONIC);
    const bool bpf = workloads_ && workloads_->client;
    CaptureSchedule schedule{bool(workloads_), workloads_ && !bpf ? std::optional{workloads_->period} : std::nullopt,
                             workloads_ ? workloads_->activeServicePeriod() : AttributionCapture::cadence, true};
    const char* trace = std::getenv("PROCGLASS_TRACE_FRAMES");
    const bool traceWork = trace && std::string_view(trace) == "1";
    LogicalCpuCounters logical;
    NvidiaCounters counters;
    std::size_t counterSlot = GpuPercentages::capacity;
    std::bitset<GpuPercentages::capacity> attempted;
    Milliseconds drainAt = Milliseconds::max();
    do {
        const int step = requestedStep_.load();
        if (step == 0)
            return;
        applyLayout();
        const SamplingInterval interval{step};
        const auto elapsed = clockTime(CLOCK_BOOTTIME) - bootOrigin;
        schedule.setInterval(interval, elapsed);
        // A memory deadline can wait for its own process reply. On timeout or
        // rejection resume the same scan locally, without reusing older hints.
        const bool waitingForDrm =
            bpf && workloads_->pendingFd() >= 0 && (workloads_->requestedFields & collector::drmClient);
        const auto snapshot = bpf ? workloads_->receive(elapsed) : std::nullopt;
        const auto workSlot = snapshot ? workloads_->requestedSlot : elapsed;
        if (bpf) {
            if (snapshot && (snapshot->request.fields & collector::intelGpu)) {
                if (!workloads_->gpu.opened)
                    workloads_->unsupported |= collector::intelGpu;
                const auto received = clockTime(CLOCK_BOOTTIME) - bootOrigin;
                workloads_->intel.receive(capture_, workloads_->gpu, bootOrigin, awakeOrigin, workloads_->requestedAt,
                                          received, clockTime(CLOCK_MONOTONIC) - awakeOrigin);
            }
            schedule.setServicePeriod(workloads_->activeServicePeriod(), elapsed);
        }
        auto due = schedule.takeDue(elapsed);
        if (bpf) {
            const bool resumeMemory = waitingForDrm && workloads_->pendingFd() < 0;
            workloads_->request(elapsed, activeTracking_, interval.duration(), due);
            if (resumeMemory)
                due.gpuMemory = workSlot;
            // A send failure also ends the subscription before this hardware read.
            if (!workloads_->hadHelper && workloads_->intel.active())
                workloads_->intel.reset(capture_);
        }
        const bool gap = bpf && std::exchange(workloads_->gap, false);
        const bool scan = bpf ? !snapshot && !gap && workloads_->useFallback(elapsed) : due.workloads.has_value();
        const bool changed = countersChanged_.exchange(false);
        const bool pollCounters = changed || elapsed >= drainAt || (due.hardware && nvidiaCounters_);
        if (!pollCounters && !due.hardware && !due.services && !due.gpuUsage && !due.gpuMemory && !snapshot && !scan &&
            !gap) {
            if (publicationPending_)
                publish();
            continue;
        }
        HardwareReading hardware;
        Temperatures temperatures;
        std::optional<CpuCounters> cpu;
        const auto sources = activeTracking_;
        if (due.gpuUsage || due.gpuMemory)
            workloads_->publishDeviceClients(bootOrigin, due.gpuUsage.has_value(), due.gpuMemory.has_value());
        std::span<const GpuCounterInterval> samples;
        if (pollCounters) {
            const bool enabled = nvidiaCounters_.load();
            if (changed)
                attempted.reset();
            if (counters.running() && (!enabled || !sources.gpuBusy[counterSlot] || !sampler_.canProfile(counterSlot)))
                counters.stop();
            if (enabled && !counters.running()) {
                for (std::size_t i = 0; i < sampler_.devices().gpus.size(); ++i) {
                    if (!sources.gpuBusy[i] || attempted[i] || !sampler_.canProfile(i))
                        continue;
                    attempted.set(i);
                    if (counters.start(sampler_.devices().gpus[i].id, bootOrigin)) {
                        counterSlot = i;
                        break;
                    }
                }
            }
            samples = counters.read(clockTime(CLOCK_BOOTTIME) - bootOrigin);
            if (!counters.running())
                counterSlot = GpuPercentages::capacity;
            // Keep at most ten unread triggers even at a ten-second hardware cadence.
            drainAt = counters.running() ? elapsed + 1s : Milliseconds::max();
        }
        if (due.hardware) {
            auto local = sources;
            const auto asyncGpu = capture_.snapshot().hardware.timedActivity();
            if (asyncGpu < local.gpuBusy.size())
                local.gpuBusy.reset(asyncGpu);
            sampler_.setTracking(local);
            if (!sources.cpuDetails)
                logical.clear();
            if (const auto value = readSystemCpu(sources.cpuDetails ? &logical : nullptr))
                cpu = *value;
            hardware = sampler_.read(&temperatures);
        }
        const auto boot = clockTime(CLOCK_BOOTTIME) - bootOrigin;
        const auto awake = clockTime(CLOCK_MONOTONIC) - awakeOrigin;
        std::optional<WorkloadSampler::ServiceSample> services;
        if (due.services)
            services = workloads_->readServices(sampler_, sources, due.hardware ? &hardware : nullptr, *due.services,
                                                workloads_->activeServicePeriod());
        // Read fdinfo before the coincident process scan so even four-second
        // procfs capture can resolve clients against two process lifetimes.
        const auto buffers = due.gpuMemory ? workloads_->readBuffers(sampler_, sources, bootOrigin, awakeOrigin,
                                                                     schedule.memoryPeriod(), snapshot)
                                           : std::nullopt;
        std::optional<AttributionInput> work;
        Milliseconds workBoot{}, workAwake{};
        Microseconds desktopRead{};
        if (gap) {
            work.emplace();
            work->period = workloads_->period;
            work->coverage.source = WorkloadCounterSource::missing;
            workBoot = boot;
            workAwake = awake;
        } else if (scan || snapshot) {
            const auto processStartBoot =
                (services || buffers) && !snapshot ? clockTime(CLOCK_BOOTTIME) - bootOrigin : boot;
            const auto processStartAwake =
                (services || buffers) && !snapshot ? clockTime(CLOCK_MONOTONIC) - awakeOrigin : awake;
            const auto readStart = traceWork ? clockTime<Microseconds>(CLOCK_MONOTONIC) : Microseconds{};
            work = workloads_->read(snapshot, elapsed, bootOrigin);
            if (snapshot && (snapshot->request.fields & collector::deviceIo))
                work->transfers = workloads_->deviceTransfers(sampler_, sources);
            if (traceWork)
                desktopRead = clockTime<Microseconds>(CLOCK_MONOTONIC) - readStart;
            if (snapshot) {
                const auto midpoint = [](std::uint64_t begin, std::uint64_t end) {
                    return Milliseconds{(begin + (end - begin) / 2) / 1000000};
                };
                workBoot = midpoint(snapshot->bootBeginNs, snapshot->bootEndNs) - bootOrigin;
                workAwake = midpoint(snapshot->awakeBeginNs, snapshot->awakeEndNs) - awakeOrigin;
            } else {
                workBoot = (processStartBoot + clockTime(CLOCK_BOOTTIME) - bootOrigin) / 2;
                workAwake = (processStartAwake + clockTime(CLOCK_MONOTONIC) - awakeOrigin) / 2;
            }
        }
        if (due.gpuUsage || (due.gpuMemory && !buffers))
            workloads_->readDeviceClients(sampler_, sources, due.gpuUsage.has_value(), due.gpuMemory && !buffers);
        auto retained = sources;
        applyLayout(&retained);
        if (buffers && retained.vram[buffers->slot])
            capture_.observeGpuResident(buffers->slot, buffers->boot, buffers->awake, buffers->bytes,
                                        schedule.memoryPeriod());
        if (work) {
            continuousWorkSources_.intersect(retained);
            work->continuous = &continuousWorkSources_;
            workloads_->capture.observe(workBoot, workAwake, *work);
            continuousWorkSources_ = retained;
        }
        if (services) {
            continuousServiceSources_.intersect(retained);
            services->input.continuous = &continuousServiceSources_;
            workloads_->capture.observeServices(services->boot - bootOrigin, services->awake - awakeOrigin,
                                                services->input);
            continuousServiceSources_ = retained;
        }
        if (pollCounters) {
            const bool tracked =
                counterSlot < GpuPercentages::capacity && activeTracking_.gpuBusy[counterSlot] && nvidiaCounters_;
            capture_.observeGpuCounters(tracked ? counterSlot : GpuPercentages::capacity, samples);
        }
        if (due.hardware) {
            if (retained != sources) {
                capture_.retainSources(retained, &hardware);
                if (!retained.cpuDetails)
                    logical.clear();
            }
            capture_.observe(boot, awake, cpu, hardware, interval, logical);
            capture_.observeTemperatures(boot, awake, temperatures, retained, interval.duration(), false);
            for (const auto& disk : sampler_.thermals().pollDisks(retained, hardware.disks, interval.duration()))
                capture_.observeDiskTemperature(disk.slot, disk.boot - bootOrigin, disk.awake - awakeOrigin, disk.value,
                                                disk.period);
            if (workloads_)
                workloads_->capture.advance(boot);
        }
        if (workloads_)
            workloads_->publishDeviceClients(bootOrigin);
        if (traceWork && work) {
            const auto helperRead = snapshot ? (snapshot->awakeEndNs - snapshot->awakeBeginNs) / 1000 : 0;
            const auto completion = clockTime(CLOCK_BOOTTIME) - bootOrigin;
            std::fprintf(stderr,
                         "procglass workload-sample ms=%ld origin_ms=%ld observed_ms=%ld slot_ms=%ld completed_ms=%ld "
                         "desktop_us=%ld helper_us=%llu source=%d records=%zu omitted=%u missed=%u proc_missed=%u "
                         "scan_ok=%d unresolved_membership=%u unlabeled=%u\n",
                         clockTime(CLOCK_MONOTONIC).count(), awakeOrigin.count(), workBoot.count(),
                         due.workloads.value_or(workSlot).count(), completion.count(), desktopRead.count(),
                         static_cast<unsigned long long>(helperRead), static_cast<int>(work->coverage.source),
                         work->processes.size(), work->coverage.omitted, work->coverage.missingTaskCpu,
                         work->coverage.missedProcesses, work->coverage.processScan,
                         work->coverage.unresolvedMembership, work->coverage.unlabeledTasks);
        }
        if (traceWork && services)
            std::fprintf(stderr,
                         "procglass service-sample origin_ms=%ld observed_ms=%ld slot_ms=%ld scan_ok=%d groups=%zu "
                         "groups_missed=%u omitted=%u\n",
                         awakeOrigin.count(), (services->boot - bootOrigin).count(), due.services->count(),
                         services->input.coverage.groupScan, services->input.groups.size(),
                         services->input.coverage.missedGroups, services->input.coverage.omitted);
        publish();
    } while (waitForDeadline(
        timer_, control_,
        bootOrigin + std::min(drainAt, bpf ? std::min(schedule.nextDeadline(), workloads_->nextHelperDeadline())
                                           : schedule.nextDeadline()),
        bpf ? workloads_->pendingFd() : -1));
    failed_ = true;
    notify(ready_);
}

void CpuRecorder::inspectWorkloads(void* context, void (*inspect)(void*, const WorkloadHistory&)) {
    std::unique_lock lock(publicationMutex_);
    if (publishedWorkloads_)
        inspect(context, *publishedWorkloads_);
    releasePublication(lock);
}

bool CpuRecorder::readLatest(CpuSnapshot& destination, bool includeHardware, WorkloadHistory* workloads,
                             bool includeTrayHardware) {
    eventfd_t count{};
    while (eventfd_read(ready_, &count) < 0 && errno == EINTR) {
    }
    std::unique_lock lock(publicationMutex_);
    published_.publishTo(destination, includeHardware, includeTrayHardware);
    if (workloads && publishedWorkloads_ && workloads->publicationId() != publishedWorkloads_->publicationId())
        publishedWorkloads_->publishTo(*workloads);
    releasePublication(lock);
    return !failed_;
}
} // namespace procglass
