#include "collect/linux/CpuRecorder.hpp"
#include "collect/linux/BackgroundReads.hpp"
#include "collect/linux/CaptureSchedule.hpp"
#include "collect/linux/CollectorClient.hpp"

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
template <typename Duration = Milliseconds> Duration clockTime(clockid_t id) {
    timespec ts{};
    clock_gettime(id, &ts);
    return std::chrono::duration_cast<Duration>(std::chrono::seconds(ts.tv_sec) + std::chrono::nanoseconds(ts.tv_nsec));
}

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
void retainTemperatures(Temperatures& readings, const TrackingSources& sources) {
    if (!sources.cpuDetails)
        readings.cpu = noReading;
    for (std::size_t i = 0; i < readings.gpus.size(); ++i)
        if (!sources.gpuBusy[i])
            readings.gpus[i] = noReading;
    for (std::size_t i = 0; i < readings.disks.size(); ++i)
        if (!sources.disks[i])
            readings.disks[i] = noReading;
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
        readyCount_ = 0;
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
        return cached.observation.invocationObserved ? &cached.observation : nullptr;
    }

    void submit(std::span<const collector::ProcessCounters> processes, Milliseconds elapsed) {
        std::array<Request, Worker::batchLimit> requests;
        unsigned count = 0;
        // Give first sightings priority over revalidation of known invocations.
        for (const bool revalidate : {false, true}) {
            for (const auto& process : processes) {
                if (count == requests.size())
                    break;
                const ProcessKey key{process.pid, process.startTicks};
                const auto entry = cache_.find(key);
                if (entry != cache_.end() && elapsed >= entry->second.nextRead &&
                    entry->second.observation.invocationObserved.has_value() == revalidate)
                    requests[count++] = {key, readMembership_};
            }
        }
        const auto batch = std::span(requests).first(count);
        if (worker_.submit(batch))
            for (const auto request : batch)
                cache_.find(request.key)->second.nextRead = elapsed + 1s;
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

CpuCapture::CpuCapture(DeviceNames devices, long ticksPerSecond) : ticksPerSecond_(ticksPerSecond) {
    const auto defaults = resolveGraphs({}, devices);
    for (const auto& row : std::span(defaults.rows).first(defaults.count)) {
        if (row.resource == Resource::disk)
            defaultDisk_ = row.slot;
        if (row.resource == Resource::network)
            defaultInterface_ = row.slot;
    }
    snapshot_.hardware.setPrimaryIoDevices(defaultDisk_, defaultInterface_);
    snapshot_.devices = std::move(devices);
}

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
    Milliseconds requestedSlot{}, helperDeadline{}, helperRequestAt{}, fallbackAt{}, metadataAt{};
    Milliseconds topologyAt{};
    bool hadHelper{}, legacyHelper{}, gap{}, failureReported{};

    explicit WorkloadSampler(WorkloadOptions options)
        : capture(sysconf(_SC_CLK_TCK), options.fast ? WorkloadHistory::fastFrameLimit : WorkloadHistory::frameLimit),
          period(options.fast ? 100ms : AttributionCapture::cadence),
          servicePeriod(options.fast ? AttributionCapture::fastServiceCadence : AttributionCapture::cadence),
          fallback(options.fallback), automatic(!options.alternateCollectorSocket.empty()),
          collectorFields(collector::cpu | (options.kernelMembership ? collector::cgroup : 0u) |
                          (options.kernelResident ? collector::resident : 0u) |
                          (options.schedulerEvents ? collector::scheduler : 0u)),
          status(options.collectorSocket.empty()
                     ? WorkloadCaptureStatus{WorkloadCaptureMode::procfs, CollectorIssue::none,
                                             static_cast<std::uint16_t>(period.count())}
                     : inactiveStatus()) {
        if (!options.collectorSocket.empty()) {
            client = std::make_unique<collector::Client>(options.collectorSocket, options.alternateCollectorSocket);
            records = std::make_unique<std::array<collector::ProcessCounters, collector::recordLimit>>();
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
        legacyHelper = false;
        client->disconnect();
        helperRequestAt = elapsed + 1s;
    }

    std::optional<collector::SnapshotHeader> receive(Milliseconds elapsed) {
        if (pendingFd() < 0)
            return {};
        const auto snapshot = client->receive(*records);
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
        if (!snapshot && snapshot.error() == ECONNRESET && !hadHelper && !legacyHelper &&
            (collectorFields & collector::resident) && elapsed < helperDeadline) {
            // Older helpers close the socket when they receive an unknown request field.
            legacyHelper = true;
            return {};
        }
        if (elapsed >= helperDeadline)
            loseHelper(elapsed, ETIMEDOUT, CollectorIssue::timedOut);
        else if (snapshot)
            loseHelper(elapsed, EIO, CollectorIssue::rejectedSnapshot);
        else if (snapshot.error() != EAGAIN)
            loseHelper(elapsed, snapshot.error(), collectorIssue(snapshot.error()));
        return {};
    }

    void request(Milliseconds elapsed) {
        if (pendingFd() >= 0 || elapsed < helperRequestAt)
            return;
        const auto fields = legacyHelper ? collectorFields & ~collector::resident : collectorFields;
        if (const auto sent = client->request(static_cast<std::uint16_t>(fields)); sent) {
            requestedSlot = elapsed - elapsed % period;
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
                out = *invocation;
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
        invocations->submit(std::span(*records).first(snapshot.count), elapsed);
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

    void readDeviceClients(HardwareSampler& sampler, const TrackingSources& sources, bool gpuUsage, bool gpuMemory) {
        if (gpuUsage) {
            sampler.readGpuClientUsage(sources, usage);
            consumedUsage.fill(0);
            pendingUsage = true;
        }
        if (gpuMemory) {
            sampler.readGpuClientMemory(sources, memories);
            pendingMemory = true;
        }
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
                                       snapshot.omitted);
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
    : requestedTracking_(resolveGraphs(layout, sampler_.devices()).tracking),
      capture_(sampler_.devices(), sysconf(_SC_CLK_TCK)) {
    if (workloads)
        workloads_ = std::make_unique<WorkloadSampler>(options);
}

void CpuSnapshot::publishTo(CpuSnapshot& destination, bool includeHardware, bool includeTrayHardware) const {
    destination.end = end;
    destination.history = history;
    if (includeHardware) {
        destination.hardware = hardware;
        destination.devices = devices;
        destination.stacks.syncFrom(stacks);
    } else if (includeTrayHardware)
        hardware.publishTrayTo(destination.hardware);
}

void CpuCapture::appendStack(Milliseconds end, std::span<const std::optional<CpuCounters>> logical) {
    if (logical.empty() || logical.size() != previousLogical_.size())
        return;
    units_.resize(logical.size());
    for (std::size_t id = 0; id < logical.size(); ++id) {
        const auto& before = previousLogical_[id];
        const auto& after = logical[id];
        // A topology change inside this interval makes its capacity unknown.
        if (before.has_value() != after.has_value())
            return;
        if (!after) {
            units_[id] = CpuStackHistory::offline;
            continue;
        }
        const auto busy = cpuBusyFraction(*before, *after);
        if (!busy)
            return;
        units_[id] = static_cast<std::uint8_t>(std::lround(*busy * CpuStackHistory::full));
    }
    (void)snapshot_.stacks.append(snapshot_.end, end, units_);
}

void CpuCapture::retainSources(const TrackingSources& sources, HardwareReading* inFlight) {
    previousHardware_.retainSources(sources, defaultDisk_, defaultInterface_);
    if (!sources.cpuDetails)
        snapshot_.hardware.invalidateTemperature(Metric::cpuTemperature, 0);
    for (std::size_t slot = 0; slot < sources.gpuBusy.size(); ++slot)
        if (!sources.gpuBusy[slot])
            snapshot_.hardware.invalidateTemperature(Metric::gpuTemperature, slot);
    for (std::size_t slot = 0; slot < sources.disks.size(); ++slot)
        if (!sources.disks[slot])
            snapshot_.hardware.invalidateTemperature(Metric::diskTemperature, slot);
    if (!sources.cpuDetails)
        previousLogical_.clear();
    if (inFlight)
        inFlight->retainSources(sources, defaultDisk_, defaultInterface_);
}
TemperatureTiming CpuCapture::TemperatureClock::advance(Milliseconds boot, Milliseconds awake, Milliseconds period) {
    const auto elapsed = boot - lastBoot;
    const bool continuous = lastBoot >= 0ms && elapsed > 0ms && elapsed <= 2 * std::max(period, lastPeriod) &&
                            std::abs((elapsed - (awake - lastAwake)).count()) <= 2;
    lastBoot = boot;
    lastAwake = awake;
    lastPeriod = period;
    return {boot, boot + 2 * period, continuous};
}
void CpuCapture::observeTemperatures(Milliseconds boot, Milliseconds awake, Temperatures readings,
                                     const TrackingSources& sources, Milliseconds period, bool disksDue) {
    retainTemperatures(readings, sources);
    std::optional<TemperatureTiming> disk;
    if (disksDue)
        disk = diskThermals_.advance(boot, awake, std::max(period, 1000ms));
    snapshot_.hardware.observeTemperatures(readings, fastThermals_.advance(boot, awake, period), disk);
}
void CpuCapture::observe(Milliseconds bootTime, Milliseconds awakeTime, std::optional<CpuCounters> counters,
                         const HardwareReading& hardware, SamplingInterval interval,
                         std::span<const std::optional<CpuCounters>> logical) {
    if (logical.size() > CpuStackHistory::maxWidth)
        logical = {};
    const auto elapsed = bootTime - snapshot_.end;
    const auto awake = awakeTime - lastAwake_;
    if (elapsed < 0ms || awake < 0ms)
        return;
    if (interval != previousInterval_) {
        const auto capacity = 1 + CpuSnapshot::retention / interval.duration();
        snapshot_.hardware.ensureCapacity(capacity);
        snapshot_.history.ensureCapacity(capacity);
    }
    const auto expected = std::max(interval.duration(), previousInterval_.duration());
    previousInterval_ = interval;
    if (elapsed > 0ms && elapsed <= 2 * expected && std::abs((elapsed - awake).count()) <= 2) {
        auto interval = hardwareInterval(snapshot_.end, bootTime, previousHardware_, hardware);
        if (previous_ && counters) {
            if (auto busy = cpuBusyFraction(*previous_, *counters)) {
                const auto busyTicks = counters->busyTicks - previous_->busyTicks;
                const double idleTicks = counters->idleTicks - previous_->idleTicks;
                const double capacity = ticksPerSecond_ > 0 ? (static_cast<double>(busyTicks) + idleTicks) * 1000. /
                                                                  ticksPerSecond_ / elapsed.count()
                                                            : 0.;
                (void)snapshot_.history.append({snapshot_.end, bootTime, *busy, capacity});
                interval.measured[Metric::cpu] = *busy;
                appendStack(bootTime, logical);
                if (ticksPerSecond_ > 0 && counters->stealTicks >= previous_->stealTicks) {
                    const auto stolen = counters->stealTicks - previous_->stealTicks;
                    if (busyTicks >= stolen)
                        interval.measured[Metric::cores] =
                            static_cast<double>(busyTicks - stolen) / ticksPerSecond_ * 1000.0 / elapsed.count();
                }
            }
        }
        (void)snapshot_.hardware.append(interval);
        const auto appendRates = [&](Resource resource, const auto& before, const auto& after, unsigned primary,
                                     unsigned bytes, std::size_t count) {
            for (std::size_t i = 0; i < std::min(count, after.size()); ++i) {
                if (i == primary || !before[i] || !after[i])
                    continue;
                if (const auto rate = transferRates(*before[i], *after[i], elapsed, bytes))
                    snapshot_.hardware.appendIo(
                        resource, i, {snapshot_.end, bootTime, rate->readBytesPerSecond, rate->writtenBytesPerSecond});
            }
        };
        appendRates(Resource::disk, previousHardware_.disks, hardware.disks, defaultDisk_, 512,
                    snapshot_.devices.disks.size());
        appendRates(Resource::network, previousHardware_.interfaces, hardware.interfaces, defaultInterface_, 1,
                    snapshot_.devices.interfaces.size());
        const auto count = std::min(snapshot_.devices.gpus.size(), hardware.vram.size());
        for (std::size_t i = 0; i < count; ++i)
            snapshot_.hardware.observeVram(i, snapshot_.end, bootTime, previousHardware_.vram[i], hardware.vram[i]);
    }
    previousLogical_.assign(logical.begin(), logical.end());
    snapshot_.stacks.discardBefore(bootTime - CpuSnapshot::retention);
    previousHardware_ = hardware;
    snapshot_.hardware.discardBefore(bootTime - CpuSnapshot::retention);
    snapshot_.end = bootTime;
    snapshot_.history.discardBefore(bootTime - CpuSnapshot::retention);
    lastAwake_ = awakeTime;
    previous_ = counters;
}

std::expected<std::unique_ptr<CpuRecorder>, std::string> CpuRecorder::start(bool workloads, const GraphLayout& layout,
                                                                            WorkloadOptions options) {
    try {
        auto recorder = std::unique_ptr<CpuRecorder>(new CpuRecorder(workloads, layout, options));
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

void CpuRecorder::setGraphLayout(const GraphLayout& layout) {
    const auto next = resolveGraphs(layout, sampler_.devices()).tracking;
    std::lock_guard lock(mutex_);
    if (requestedTracking_ == next)
        return;
    capture_.retainSources(next);
    continuousWorkSources_.intersect(next);
    continuousServiceSources_.intersect(next);
    if (workInFlight_)
        workInFlight_->intersect(next);
    if (serviceInFlight_)
        serviceInFlight_->intersect(next);
    if (inFlight_)
        inFlight_->intersect(next);
    requestedTracking_ = next;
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
    Milliseconds diskTemperaturesAt{};
    do {
        const int step = requestedStep_.load();
        if (step == 0)
            return;
        const SamplingInterval interval{step};
        const auto elapsed = clockTime(CLOCK_BOOTTIME) - bootOrigin;
        schedule.setInterval(interval, elapsed);
        const auto snapshot = bpf ? workloads_->receive(elapsed) : std::nullopt;
        const auto workSlot = snapshot ? workloads_->requestedSlot : elapsed;
        if (bpf) {
            workloads_->request(elapsed);
            schedule.setServicePeriod(workloads_->activeServicePeriod(), elapsed);
        }
        const auto due = schedule.takeDue(elapsed);
        const bool gap = bpf && std::exchange(workloads_->gap, false);
        const bool scan = bpf ? !snapshot && !gap && workloads_->useFallback(elapsed) : due.workloads.has_value();
        if (!due.hardware && !due.services && !due.gpuUsage && !due.gpuMemory && !snapshot && !scan && !gap)
            continue;
        HardwareReading hardware;
        Temperatures temperatures;
        bool disksDue = false;
        std::optional<CpuCounters> cpu;
        TrackingSources sources;
        {
            std::lock_guard lock(mutex_);
            sources = requestedTracking_;
            if (due.hardware)
                inFlight_ = sources;
            if (scan || snapshot || gap)
                workInFlight_ = sources;
            if (due.services)
                serviceInFlight_ = sources;
            if (due.gpuUsage || due.gpuMemory)
                workloads_->publishDeviceClients(bootOrigin, due.gpuUsage.has_value(), due.gpuMemory.has_value());
        }
        if (due.hardware) {
            sampler_.setTracking(sources);
            if (!sources.cpuDetails)
                logical.clear();
            if (const auto value = readSystemCpu(sources.cpuDetails ? &logical : nullptr))
                cpu = *value;
            hardware = sampler_.read(&temperatures);
            if (elapsed >= diskTemperaturesAt) {
                sampler_.readDiskTemperatures(hardware, temperatures);
                diskTemperaturesAt = elapsed + 1s;
                disksDue = true;
            }
        }
        const auto boot = clockTime(CLOCK_BOOTTIME) - bootOrigin;
        const auto awake = clockTime(CLOCK_MONOTONIC) - awakeOrigin;
        std::optional<WorkloadSampler::ServiceSample> services;
        if (due.services)
            services = workloads_->readServices(sampler_, sources, due.hardware ? &hardware : nullptr, *due.services,
                                                workloads_->activeServicePeriod());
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
            const auto processStartBoot = services && !snapshot ? clockTime(CLOCK_BOOTTIME) - bootOrigin : boot;
            const auto processStartAwake = services && !snapshot ? clockTime(CLOCK_MONOTONIC) - awakeOrigin : awake;
            const auto readStart = traceWork ? clockTime<Microseconds>(CLOCK_MONOTONIC) : Microseconds{};
            work = workloads_->read(snapshot, elapsed, bootOrigin);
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
        if (due.gpuUsage || due.gpuMemory)
            workloads_->readDeviceClients(sampler_, sources, due.gpuUsage.has_value(), due.gpuMemory.has_value());
        {
            std::lock_guard lock(mutex_);
            if (work) {
                continuousWorkSources_.intersect(*workInFlight_);
                work->continuous = &continuousWorkSources_;
                workloads_->capture.observe(workBoot, workAwake, *work);
                continuousWorkSources_ = *workInFlight_;
                workInFlight_.reset();
            }
            if (services) {
                continuousServiceSources_.intersect(*serviceInFlight_);
                services->input.continuous = &continuousServiceSources_;
                workloads_->capture.observeServices(services->boot - bootOrigin, services->awake - awakeOrigin,
                                                    services->input);
                continuousServiceSources_ = *serviceInFlight_;
                serviceInFlight_.reset();
            }
            if (due.hardware) {
                if (*inFlight_ != sources) {
                    capture_.retainSources(*inFlight_, &hardware);
                    if (!inFlight_->cpuDetails)
                        logical.clear();
                }
                capture_.observe(boot, awake, cpu, hardware, interval, logical);
                capture_.observeTemperatures(boot, awake, temperatures, *inFlight_, interval.duration(), disksDue);
                inFlight_.reset();
                if (workloads_)
                    workloads_->capture.advance(boot);
            }
            if (workloads_)
                workloads_->publishDeviceClients(bootOrigin);
        }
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
        notify(ready_);
    } while (waitForDeadline(timer_, control_,
                             bootOrigin + (bpf ? std::min(schedule.nextDeadline(), workloads_->nextHelperDeadline())
                                               : schedule.nextDeadline()),
                             bpf ? workloads_->pendingFd() : -1));
    {
        std::lock_guard lock(mutex_);
        failed_ = true;
    }
    notify(ready_);
}

void CpuRecorder::inspectWorkloads(void* context, void (*inspect)(void*, const WorkloadHistory&)) {
    std::lock_guard lock(mutex_);
    if (workloads_)
        inspect(context, workloads_->capture.history());
}

bool CpuRecorder::readLatest(CpuSnapshot& destination, bool includeHardware, WorkloadHistory* workloads,
                             bool includeTrayHardware) {
    eventfd_t count{};
    while (eventfd_read(ready_, &count) < 0 && errno == EINTR) {
    }
    std::lock_guard lock(mutex_);
    capture_.snapshot().publishTo(destination, includeHardware, includeTrayHardware);
    if (workloads && workloads_ && workloads->publicationId() != workloads_->capture.history().publicationId())
        workloads_->capture.history().publishTo(*workloads);
    return !failed_;
}
} // namespace procglass
