#include "collect/AttributionCapture.hpp"
#include <cmath>

namespace procglass {
namespace {
double rate(std::optional<std::uint64_t> old, std::optional<std::uint64_t> now, double seconds) {
    return old && now && *now >= *old && seconds > 0 ? static_cast<double>(*now - *old) / seconds : noReading;
}
void ioRates(WorkSample& dst, const std::optional<ProcessIo>& old, const std::optional<ProcessIo>& now,
             double seconds) {
    if (old && now) {
        dst.readRate = rate(old->readBytes, now->readBytes, seconds);
        dst.writeRate = rate(old->writtenBytes, now->writtenBytes, seconds);
    }
}
bool continuous(Milliseconds elapsed, Milliseconds awakeElapsed, Milliseconds period) {
    return elapsed <= 2 * period && std::abs((elapsed - awakeElapsed).count()) <= 2;
}
struct InvocationText {
    std::string_view command, executable, arguments;
    bool executableClipped{}, argumentsClipped{};
};
InvocationText invocationText(const ProcessObservation& process) {
    const auto executable = std::string_view(process.executable).substr(0, 512);
    const auto arguments = std::string_view(process.arguments).substr(0, 384);
    return {std::string_view(process.command).substr(0, 63), executable, arguments,
            process.executableClipped || executable.size() != process.executable.size(),
            process.argumentsClipped || arguments.size() != process.arguments.size()};
}
void setInvocation(SubjectInfo& subject, InvocationText text, std::optional<Milliseconds> observed) {
    subject.command = text.command;
    subject.executable = text.executable;
    subject.arguments = text.arguments;
    subject.executableClipped = text.executableClipped;
    subject.argumentsClipped = text.argumentsClipped;
    subject.invocationObserved = observed;
}
} // namespace
AttributionCapture::AttributionCapture(long cpuTicksPerSecond, unsigned capacity, ProcessGrouping grouping)
    : history_(capacity, capacity == WorkloadHistory::fastFrameLimit
                             ? 1 + WorkloadHistory::retention / fastServiceCadence
                             : capacity),
      ticks_(cpuTicksPerSecond), grouping_(grouping) {
    for (auto* v : {&previousProcesses_, &currentProcesses_})
        v->reserve(ProcessObservation::limit);
    for (auto* v : {&previousGroups_, &currentGroups_})
        v->reserve(CgroupObservation::limit);
    processNodes_.reserve(ProcessObservation::limit);
    groupNodes_.reserve(CgroupObservation::limit);
}

SubjectSlot AttributionCapture::processIdentity(std::size_t index, unsigned depth) {
    auto& node = processNodes_[index];
    if (node.visited || depth >= 64)
        return node.slot;
    node.visited = true;
    const auto& p = *node.observation;
    const auto invocation = invocationText(p);
    const auto cgroup = p.cgroup.size() <= 1024 ? std::string_view(p.cgroup) : std::string_view{};
    const auto hint = parentIndex_[p.parent % parentIndex_.size()];
    auto parentNode = hint ? processNodes_.begin() + (hint - 1) : processNodes_.end();
    if (hint && parentNode->observation->key.pid != p.parent)
        parentNode = std::ranges::lower_bound(processNodes_, p.parent, {},
                                              [](const ProcessNode& n) { return n.observation->key.pid; });
    const bool parentObserved = parentNode != processNodes_.end() && parentNode->observation->key.pid == p.parent;
    SubjectSlot parent = noSubject;
    const auto known = knownProcesses_.find(p.key);
    const bool retained = known != knownProcesses_.end() && history_.contains(known->second);
    bool resolving = false;
    bool reparented = false;
    LaneBoundary boundary = LaneBoundary::missingParent;
    if (retained) {
        const auto& old = history_.metadata(known->second.slot);
        const bool pending = old.command.empty() && !old.invocationObserved;
        resolving = pending && p.invocationObserved && old.groupId == p.cgroupId;
        reparented = old.reparented || (!pending && old.parentPid != p.parent) ||
                     (old.parent != noSubject && parentObserved &&
                      history_.metadata(old.parent).process != parentNode->observation->key);
        // A returning worker may have lost its parent while unobservable. Keep the retained
        // ancestry and identity even if the scanner can now only classify it as a root.
        const bool sameBoundary = grouping_ == ProcessGrouping::posix || !p.laneBoundary ||
                                  old.boundary == *p.laneBoundary || (reparented && old.parent != noSubject);
        // A Windows snapshot carries the basename. A later path lookup enriches that
        // lifetime without making each subsequent basename-only scan a new invocation.
        const bool sameExecutable =
            (grouping_ == ProcessGrouping::explicitBoundaries && invocation.executable.empty()) ||
            (old.executable == invocation.executable && old.executableClipped == invocation.executableClipped);
        if (!resolving && sameBoundary && old.groupId == p.cgroupId && old.command == invocation.command &&
            sameExecutable && old.arguments == invocation.arguments && old.cgroup == cgroup &&
            old.argumentsClipped == invocation.argumentsClipped &&
            (old.boundary != LaneBoundary::missingParent || !parentObserved || reparented ||
             parentNode->observation->key.started > p.key.started)) {
            node.slot = old.ref.slot;
            if (old.parent != noSubject && old.boundary == LaneBoundary::inherited &&
                old.lane != history_.metadata(old.parent).lane)
                history_.updateAncestry(old.ref.slot, old.parent, old.boundary);
            if (reparented)
                history_.markReparented(node.slot);
            return node.slot;
        }
        // Keep the observed invocation ancestry if a surviving child was adopted after launch.
        if (reparented && old.cgroup == cgroup) {
            parent = old.parent;
            boundary = old.boundary;
        }
    }
    if (!reparented || parent == noSubject) {
        if (parentObserved && parentNode->observation->key.started <= p.key.started && p.parent != p.key.pid) {
            parent = processIdentity(parentNode - processNodes_.begin(), depth + 1);
            if (parent != noSubject) {
                if (grouping_ == ProcessGrouping::explicitBoundaries)
                    boundary = p.laneBoundary.value_or(LaneBoundary::inherited);
                else if (p.parent == 1 || p.cgroup != parentNode->observation->cgroup)
                    boundary = LaneBoundary::unit;
                else if (p.terminal && p.parent == p.session)
                    boundary = LaneBoundary::terminalSession;
                else if (p.group == p.key.pid && p.group != parentNode->observation->group) {
                    const auto enclosing = history_.metadata(history_.metadata(parent).lane).boundary;
                    // Build tools can start every command in its own process group. Preserve an observed job.
                    boundary = enclosing == LaneBoundary::terminalSession || enclosing == LaneBoundary::processGroup
                                   ? LaneBoundary::inherited
                                   : LaneBoundary::processGroup;
                } else
                    boundary = LaneBoundary::inherited;
            }
        } else if (!p.parent)
            boundary = LaneBoundary::root;
    }
    const auto slot = resolving ? known->second.slot : history_.create(SubjectKind::process, parent, boundary);
    if (slot == noSubject)
        return slot;
    auto& info = history_.metadata(slot);
    if (resolving)
        history_.updateAncestry(slot, parent, boundary);
    info.process = p.key;
    info.groupId = p.cgroupId;
    info.parentPid = p.parent;
    setInvocation(info, invocation, p.invocationObserved);
    info.cgroup = cgroup;
    info.reparented = reparented;
    knownProcesses_.insert_or_assign(p.key, info.ref);
    node.slot = slot;
    return slot;
}

void AttributionCapture::processSamples(const AttributionInput& input, double seconds) {
    processNodes_.clear();
    currentProcesses_.clear();
    if (input.coverage.processScan)
        for (const auto& p :
             input.processes.first(std::min<std::size_t>(input.processes.size(), ProcessObservation::limit)))
            processNodes_.push_back({&p});
    const auto key = [](const ProcessNode& n) { return n.observation->key; };
    if (!std::ranges::is_sorted(processNodes_, {}, key))
        std::ranges::sort(processNodes_, {}, key);
    parentIndex_.fill(0);
    for (auto i = processNodes_.size(); i > 0; --i)
        parentIndex_[key(processNodes_[i - 1]).pid % parentIndex_.size()] = static_cast<std::uint16_t>(i);
    auto prev = previousProcesses_.begin();
    const bool windows = input.coverage.source == WorkloadCounterSource::windows;
    auto charge = input.diskCharges.begin();
    unsigned matched{}, charged{}, timed{}, counted{}, resident{};
    const auto record = [&](const WorkSample& sample) {
        if (windows) {
            timed += std::isfinite(sample.cpuCores);
            counted += sample.cpuCycles(input.coverage.source).has_value();
            resident += std::isfinite(sample.residentBytes);
        }
        history_.record(sample);
    };
    const bool scheduler = input.coverage.source == WorkloadCounterSource::scheduler;
    const bool bpf = input.coverage.source == WorkloadCounterSource::bpf || scheduler;
    const auto ticks = bpf ? 1000000000L : ticks_;
    for (std::size_t i = 0; i < processNodes_.size(); ++i) {
        const auto slot = processIdentity(i, 0);
        if (slot == noSubject)
            continue;
        const auto& p = *processNodes_[i].observation;
        const auto ref = history_.metadata(slot).ref;
        WorkSample sample{slot};
        const auto cpu = bpf ? p.cpuNanoseconds : std::optional{p.cpuTicks};
        // The two scans are sorted by lifetime, including before and after PID reuse.
        while (prev != previousProcesses_.end() && prev->key < p.key)
            ++prev;
        if (prev != previousProcesses_.end() && prev->key == p.key && seconds > 0) {
            if (ticks > 0)
                sample.cpuCores = rate(prev->cpu, cpu, seconds) / ticks;
            // A process delta still measures its own work. Its partition between the two services is unknown.
            if (prev->groupId && p.cgroupId && prev->groupId != p.cgroupId && std::isfinite(sample.cpuCores))
                ++history_.coverage().migratingTasks;
            if (windows) {
                if (prev->cycles && p.cpuCycles && *p.cpuCycles >= *prev->cycles)
                    sample.setCpuCycles(*p.cpuCycles - *prev->cycles);
                ++matched;
                while (charge != input.diskCharges.end() && charge->key < p.key)
                    ++charge;
                if (charge != input.diskCharges.end() && charge->key == p.key) {
                    sample.readRate = static_cast<double>(charge->delta.readBytes) / seconds;
                    sample.writeRate = static_cast<double>(charge->delta.writtenBytes) / seconds;
                    ++charged;
                }
            } else
                ioRates(sample, prev->io, p.io, seconds);
            if (!windows && prev->swap && p.swapBytes)
                sample.setSwapBytes(*prev->swap);
            if (prev->resident && p.residentBytes)
                sample.residentBytes = static_cast<double>(*prev->resident);
        } else if ((scheduler || p.cpuFromBirth) && seconds > 0 && ticks > 0 && cpu) {
            // A complete scheduler stream or an independently bracketed birth proves
            // this lifetime had no accumulated CPU at the previous observation.
            sample.cpuCores = static_cast<double>(*cpu) / ticks / seconds;
            if (windows && p.cpuCycles)
                sample.setCpuCycles(*p.cpuCycles);
        }
        record(sample);
        currentProcesses_.push_back({p.key, ref, p.cgroupId, cpu, p.io, p.residentBytes, p.cpuCycles, p.swapBytes});
    }
    if (seconds > 0 && ticks > 0 && !input.exits.empty()) {
        // A final handle supplies CPU work over the full scan interval, including
        // zero work after exit. It cannot supply a working set or bracket a GPU client.
        auto& coverage = history_.coverage();
        const auto room = WorkloadHistory::samplesPerFrame - currentProcesses_.size();
        for (const auto& exit : input.exits) {
            const auto prior = std::ranges::lower_bound(previousProcesses_, exit.key, {}, &ProcessState::key);
            if (prior == previousProcesses_.end() || prior->key != exit.key || !history_.contains(prior->ref) ||
                std::ranges::binary_search(currentProcesses_, exit.key, {}, &ProcessState::key))
                continue;
            const auto cpu = rate(prior->cpu, exit.cpuTicks, seconds) / ticks;
            if (!std::isfinite(cpu))
                continue;
            if (coverage.exitedProcesses == room) {
                ++coverage.omitted;
                continue;
            }
            WorkSample sample{prior->ref.slot, cpu};
            if (windows && prior->cycles && exit.cpuCycles && *exit.cpuCycles >= *prior->cycles)
                sample.setCpuCycles(*exit.cpuCycles - *prior->cycles);
            record(sample);
            ++coverage.exitedProcesses;
        }
    }
    if (windows && seconds > 0) {
        // Count each lifetime present at either endpoint exactly once. A departed worker without
        // a final reading has no row, but still limits coverage for the interval.
        const auto lifetimes = static_cast<unsigned>(previousProcesses_.size() + currentProcesses_.size()) - matched;
        auto& coverage = history_.coverage();
        coverage.diskCharges = charged != 0;
        coverage.missingTaskIo = lifetimes - charged;
        coverage.missingTaskCpu = lifetimes - timed;
        coverage.missingTaskCycles = lifetimes - counted;
        coverage.cycleReadings = counted != 0;
        coverage.missingTaskMemory = lifetimes - resident;
    }
    previousProcesses_.swap(currentProcesses_);
}

void AttributionCapture::networkSamples(const AttributionInput& input, bool contiguous) {
    using namespace std::chrono_literals;
    if (!input.network || !input.coverage.processScan || input.network->totals.size() > ProcessObservation::limit ||
        input.network->exits.size() > ProcessObservation::limit) {
        priorNetwork_.clear();
        networkBoot_ = -1ms;
        return;
    }
    const auto& now = *input.network;
    if (priorNetwork_.capacity() < ProcessObservation::limit) {
        priorNetwork_.reserve(ProcessObservation::limit);
        charges_.reserve(ProcessObservation::limit);
    }
    const auto elapsed = now.boot - networkBoot_;
    if (contiguous && networkBoot_ >= 0ms && elapsed > 0ms && now.awake >= networkAwake_ &&
        continuous(elapsed, now.awake - networkAwake_, input.period)) {
        NetworkFrame frame{.begin = networkBoot_,
                           .end = now.boot,
                           .denied = now.denied,
                           .missing = now.missing + input.coverage.missedProcesses,
                           .omitted = history_.coverage().omitted};
        const auto seconds = elapsed.count() / 1000.;
        charges_.clear();
        const auto charge = [&](const NetworkCounters& prior, const NetworkCounters& current, SubjectSlot slot,
                                bool exited) {
            if (current.received < prior.received || current.sent < prior.sent) {
                ++frame.missing;
                return;
            }
            ++frame.measured;
            frame.exited += exited;
            const auto received = current.received - prior.received;
            const auto sent = current.sent - prior.sent;
            if (received || sent)
                charges_.push_back(
                    {slot, static_cast<double>(received) / seconds, static_cast<double>(sent) / seconds});
        };
        auto prior = priorNetwork_.begin();
        // processSamples has swapped the buffers. The old process states
        // still identify workers that have no live row in this scan.
        auto live = previousProcesses_.begin();
        for (const auto& total : now.totals) {
            while (prior != priorNetwork_.end() && prior->key < total.key)
                ++prior;
            while (live != previousProcesses_.end() && live->key < total.key)
                ++live;
            if (prior == priorNetwork_.end() || prior->key != total.key || live == previousProcesses_.end() ||
                live->key != total.key) {
                ++frame.missing;
                continue;
            }
            charge(prior->bytes, total.bytes, live->ref.slot, false);
        }
        // A signaled handle can outlast the process snapshot, even when
        // the CPU sampler has no exit row. Only a prior live baseline can
        // supply a delta. Never attribute old traffic to a reused PID.
        live = previousProcesses_.begin();
        auto exit = now.exits.begin();
        for (const auto& previous : priorNetwork_) {
            while (live != previousProcesses_.end() && live->key < previous.key)
                ++live;
            while (exit != now.exits.end() && exit->key < previous.key)
                ++exit;
            if (exit != now.exits.end() && exit->key == previous.key) {
                const auto old = std::ranges::lower_bound(currentProcesses_, previous.key, {}, &ProcessState::key);
                if (old == currentProcesses_.end() || old->key != previous.key || !history_.contains(old->ref) ||
                    std::ranges::binary_search(now.totals, previous.key, {}, &NetworkTotal::key))
                    ++frame.missing;
                else
                    charge(previous.bytes, exit->bytes, old->ref.slot, true);
            } else if (live == previousProcesses_.end() || live->key != previous.key)
                ++frame.missing; // A live but denied worker is counted separately.
        }
        (void)history_.recordNetwork(frame, charges_);
    }
    priorNetwork_.assign(now.totals.begin(), now.totals.end());
    networkBoot_ = now.boot;
    networkAwake_ = now.awake;
}

void AttributionCapture::transferSamples(const AttributionInput& input, double seconds) {
    const auto& scan = input.transfers;
    if (scan.counters.size() > TransferScan::limit || (!scan.disks.any() && !scan.interfaces.any())) {
        previousScan_ = {};
        previousTransfers_.clear();
        return;
    }
    auto& coverage = history_.coverage().transfers;
    coverage.primaryDisk = scan.primaryDisk;
    if (seconds > 0) {
        coverage.disks = scan.disks & previousScan_.disks;
        coverage.interfaces = scan.interfaces & previousScan_.interfaces;
        if (input.continuous) {
            coverage.disks &= input.continuous->disks;
            coverage.interfaces &= input.continuous->interfaces;
        }
        if (scan.diskLoss != previousScan_.diskLoss)
            coverage.partialDisks = coverage.disks;
        if (scan.networkLoss != previousScan_.networkLoss)
            coverage.partialInterfaces = coverage.interfaces;
        for (const auto& counter : scan.counters) {
            const auto& key = counter.key;
            if (!coverage.covers(key.network ? Resource::network : Resource::disk, key.device))
                continue;
            const auto it = std::ranges::lower_bound(previousTransfers_, key, {}, &TransferCounter::key);
            // A new key in a continuous cumulative map starts at zero.
            const bool known = it != previousTransfers_.end() && it->key == key;
            if (known && (counter.input < it->input || counter.output < it->output)) {
                (key.network ? coverage.partialInterfaces : coverage.partialDisks).set(key.device);
                continue;
            }
            const auto in = counter.input - (known ? it->input : 0);
            const auto out = counter.output - (known ? it->output : 0);
            if (!in && !out)
                continue;
            const auto found = knownProcesses_.find(key.process);
            const auto slot =
                found != knownProcesses_.end() && history_.contains(found->second) ? found->second.slot : noSubject;
            history_.recordTransfer(
                {slot, key.device, key.network, static_cast<float>(in / seconds), static_cast<float>(out / seconds)});
        }
    }
    previousTransfers_.assign(scan.counters.begin(), scan.counters.end());
    std::ranges::sort(previousTransfers_, {}, &TransferCounter::key);
    previousScan_ = scan;
    previousScan_.counters = {};
}

void AttributionCapture::resolveRetainedInvocations(std::span<const ProcessObservation* const> observations) {
    for (const auto* observation : observations) {
        const auto found = knownProcesses_.find(observation->key);
        if (found == knownProcesses_.end() || !observation->invocationObserved || !history_.contains(found->second))
            continue;
        auto& subject = history_.metadata(found->second.slot);
        // A successful read can reach the recorder after the task has exited.
        // Its label still belongs to the retained PID and start ticks.
        if (grouping_ == ProcessGrouping::explicitBoundaries && subject.executable.empty() &&
            !observation->executable.empty()) {
            const auto text = invocationText(*observation);
            subject.executable = text.executable;
            subject.executableClipped = text.executableClipped;
            subject.invocationObserved = observation->invocationObserved;
        } else if (!subject.invocationObserved && subject.command.empty())
            setInvocation(subject, invocationText(*observation), observation->invocationObserved);
    }
}

void AttributionCapture::gpuSamples(const AttributionInput& input) {
    // processSamples has swapped the buffers: previousProcesses_ holds this scan and
    // currentProcesses_ the preceding one. A PID must describe the same lifetime on both sides.
    for (std::size_t i = 0; i < input.gpuClients->size(); ++i) {
        const auto& device = (*input.gpuClients)[i];
        for (auto resource : {Resource::gpu, Resource::vram}) {
            const bool busy = resource == Resource::gpu;
            if (!(busy ? device.busyAvailable : device.memoryAvailable) ||
                (input.continuous && !(busy ? input.continuous->gpuBusy[i] : input.continuous->vram[i])))
                continue;
            ContributorList list;
            list.measured = device.clients.empty();
            for (const auto& p : device.clients) {
                const auto pid = [](const ProcessState& s) { return s.key.pid; };
                const auto current = std::ranges::lower_bound(previousProcesses_, p.pid, {}, pid);
                const auto before = std::ranges::lower_bound(currentProcesses_, p.pid, {}, pid);
                if (current != previousProcesses_.end() && current->key.pid == p.pid &&
                    before != currentProcesses_.end() && before->ref == current->ref)
                    list.add({current->ref, busy ? p.busy : p.bytes});
            }
            history_.record(DeviceContributors{resource, i, list});
        }
    }
}
void AttributionCapture::observeClients(Resource resource, std::size_t device, Microseconds time,
                                        std::span<const GpuClientAmount> clients, bool available, bool complete,
                                        unsigned omitted, Milliseconds period,
                                        std::optional<Microseconds> intervalBegin) {
    const auto* after = history_.at(std::chrono::floor<Milliseconds>(time));
    const auto* before = after ? history_.at(after->begin - Milliseconds{1}) : nullptr;
    if (before && before->end != after->begin)
        before = nullptr;
    const auto find = [&](const WorkFrame& frame, unsigned pid) -> SubjectSlot {
        const auto key = [&](const WorkSample& sample) { return history_.metadata(sample.subject).process.pid; };
        const auto live = frame.liveSamples();
        const auto client = std::ranges::lower_bound(live, pid, {}, key);
        if (client == live.end() || key(*client) != pid)
            return noSubject;
        const auto next = client + 1;
        return next != live.end() && key(*next) == pid ? noSubject : client->subject;
    };
    clientValues_.clear();
    for (const auto& client : clients) {
        auto subject = noSubject;
        if (before) {
            const auto older = find(*before, client.pid), newer = find(*after, client.pid);
            if (older != noSubject && newer != noSubject &&
                history_.metadata(older).process == history_.metadata(newer).process)
                subject = newer;
        }
        clientValues_.emplace_back(client.pid, subject, client.amount, client.memoryPercent);
    }
    (void)history_.recordClients(resource, device, time, clientValues_, available, complete, omitted, period,
                                 intervalBegin);
}

SubjectSlot AttributionCapture::groupIdentity(std::size_t i, unsigned depth) {
    auto& n = groupNodes_[i];
    if (n.visited || depth >= 64)
        return n.inclusive.subject;
    n.visited = true;
    const auto& g = *n.observation;
    if (g.path.size() > 1024) {
        ++history_.coverage().omitted;
        return noSubject;
    }
    const auto it =
        std::ranges::lower_bound(groupNodes_, g.parent, {}, [](const GroupNode& node) { return node.observation->id; });
    SubjectSlot parent = noSubject;
    if (g.parent && it != groupNodes_.end() && it->observation->id == g.parent && g.id != g.parent) {
        const auto j = it - groupNodes_.begin();
        parent = groupIdentity(j, depth + 1);
        if (parent != noSubject)
            n.parent = static_cast<int>(j);
    }
    const auto known = knownGroups_.find(g.id);
    if (known != knownGroups_.end() && history_.contains(known->second)) {
        const auto& old = history_.metadata(known->second.slot);
        if (old.cgroup == g.path && old.parent == parent)
            return n.inclusive.subject = old.ref.slot;
    }
    const auto slot = history_.create(SubjectKind::cgroup, parent, LaneBoundary::unit);
    if (slot != noSubject) {
        auto& info = history_.metadata(slot);
        info.groupId = g.id;
        info.cgroup = g.path;
        knownGroups_.insert_or_assign(g.id, info.ref);
    }
    return n.inclusive.subject = slot;
}
void AttributionCapture::groupSamples(const ServiceAttributionInput& input, double seconds) {
    groupNodes_.clear();
    currentGroups_.clear();
    if (input.coverage.groupScan)
        for (const auto& g : input.groups.first(std::min<std::size_t>(input.groups.size(), CgroupObservation::limit)))
            groupNodes_.push_back({&g, -1, {}, {}, false});
    std::ranges::sort(groupNodes_, {}, [](const GroupNode& n) { return n.observation->id; });
    for (std::size_t i = 0; i < groupNodes_.size(); ++i) {
        auto& n = groupNodes_[i];
        const auto& g = *n.observation;
        const auto slot = groupIdentity(i, 0);
        if (slot == noSubject)
            continue;
        const auto ref = history_.metadata(slot).ref;
        const auto prev = std::ranges::lower_bound(previousGroups_, g.id, {}, &GroupState::id);
        if (prev != previousGroups_.end() && prev->id == g.id && prev->ref == ref) {
            n.inclusive.cpuCores = rate(prev->cpu, g.cpuMicros, seconds) / 1e6;
            if (input.disk && disk_ == input.disk &&
                (!input.continuous ||
                 (input.primaryDisk < DeviceNames::maxIoDevices && input.continuous->disks[input.primaryDisk])))
                ioRates(n.inclusive, prev->io, g.deviceIo, seconds);
        }
        n.exclusive = n.inclusive;
        currentGroups_.push_back({g.id, ref, g.cpuMicros, g.deviceIo});
    }
    for (auto metric : {&WorkSample::cpuCores, &WorkSample::readRate, &WorkSample::writeRate})
        subtractGroupCounter(metric);
    for (const auto& n : groupNodes_)
        history_.record(n.exclusive);
    previousGroups_.swap(currentGroups_);
    disk_ = input.disk;
}
void AttributionCapture::subtractGroupCounter(double WorkSample::* counter) {
    // Each child's inclusive delta is counted once in its nearest measured ancestor.
    for (const auto& node : groupNodes_) {
        if (!std::isfinite(node.inclusive.*counter))
            continue;
        for (int p = node.parent; p >= 0; p = groupNodes_[p].parent) {
            auto& ancestor = groupNodes_[p];
            if (std::isfinite(ancestor.inclusive.*counter)) {
                ancestor.exclusive.*counter -= node.inclusive.*counter;
                break;
            }
        }
    }
    for (auto& node : groupNodes_)
        if (node.exclusive.*counter < 0) {
            node.exclusive.*counter = 0;
            ++history_.coverage().skew;
        }
}

void AttributionCapture::diskSamples(const ServiceAttributionInput& input, double seconds) {
    const auto revision = history_.frameRevision(SubjectKind::cgroup);
    for (const auto& source : input.otherDisks) {
        if (source.slot >= diskBaselines_.size())
            continue;
        auto& baseline = diskBaselines_[source.slot];
        const bool sameDevice =
            source == baseline.source && (!input.continuous || input.continuous->disks[source.slot]);
        baseline.source = source;
        baseline.counters.resize(history_.slots());
        unitRates_.assign(history_.slots(), noReading);
        for (auto& group : groupNodes_) {
            group.inclusive.readRate = group.inclusive.writeRate = group.exclusive.readRate =
                group.exclusive.writeRate = noReading;
            const auto& readings = group.observation->otherDisks;
            const auto reading = std::ranges::find(readings, source.slot, &GroupDiskIo::slot);
            const auto slot = group.inclusive.subject;
            if (slot == noSubject || reading == readings.end())
                continue;
            const auto serial = history_.metadata(slot).ref.serial;
            auto& prev = baseline.counters[slot];
            if (sameDevice && prev.revision + 1 == revision && prev.serial == serial) {
                ioRates(group.inclusive, prev.io, reading->io, seconds);
                group.exclusive.readRate = group.inclusive.readRate;
                group.exclusive.writeRate = group.inclusive.writeRate;
            }
            prev = {serial, revision, reading->io};
        }
        subtractGroupCounter(&WorkSample::readRate);
        subtractGroupCounter(&WorkSample::writeRate);
        ContributorList list;
        for (const auto& group : groupNodes_) {
            const auto amount = group.exclusive.readRate + group.exclusive.writeRate;
            if (std::isfinite(amount)) {
                const auto unit = history_.owningUnit(group.inclusive.subject);
                if (unit != noSubject)
                    unitRates_[unit] = std::fmax(0., unitRates_[unit]) + amount;
            }
        }
        for (SubjectSlot slot = 0; slot < unitRates_.size(); ++slot)
            list.add({history_.metadata(slot).ref, unitRates_[slot]});
        if (list.measured)
            history_.record(DeviceContributors{Resource::disk, source.slot, list});
    }
}
void AttributionCapture::observe(Milliseconds boot, Milliseconds awake, const AttributionInput& input) {
    using namespace std::chrono_literals;
    if (boot <= boot_ || awake < awake_)
        return;
    const auto elapsed = boot - boot_;
    const bool lost = !input.coverage.processScan ||
                      (input.coverage.source == WorkloadCounterSource::scheduler && input.coverage.omitted != 0);
    const bool contiguous = boot_ >= 0ms && source_ == input.coverage.source && !lost && !previousLoss_ &&
                            continuous(elapsed, awake - awake_, input.period);
    history_.beginFrame(contiguous ? boot_ : boot, boot);
    history_.coverage() = input.coverage;
    history_.coverage().exitedProcesses = 0;
    history_.coverage().diskCharges = false;
    if (input.processes.size() > ProcessObservation::limit)
        history_.coverage().omitted += input.processes.size() - ProcessObservation::limit;
    if (history_.retiredSubjects() != retiredAtPrune_) {
        std::erase_if(knownProcesses_, [&](const auto& p) { return !history_.contains(p.second); });
        retiredAtPrune_ = history_.retiredSubjects();
    }
    const double seconds = contiguous ? elapsed.count() / 1000.0 : 0;
    processSamples(input, seconds);
    if (input.network || networkBoot_.count() >= 0)
        networkSamples(input, contiguous);
    transferSamples(input, seconds);
    resolveRetainedInvocations(input.resolvedInvocations);
    if (seconds > 0 && input.gpuClients && input.coverage.processScan)
        gpuSamples(input);
    boot_ = boot;
    awake_ = awake;
    source_ = input.coverage.source;
    previousLoss_ = lost;
}
void AttributionCapture::observeServices(Milliseconds boot, Milliseconds awake, const ServiceAttributionInput& input) {
    using namespace std::chrono_literals;
    if (boot <= serviceBoot_ || awake < serviceAwake_)
        return;
    const auto elapsed = boot - serviceBoot_;
    const bool contiguous = serviceBoot_ >= 0ms && continuous(elapsed, awake - serviceAwake_, input.period);
    history_.beginFrame(contiguous ? serviceBoot_ : boot, boot, SubjectKind::cgroup);
    history_.coverage() = input.coverage;
    if (input.groups.size() > CgroupObservation::limit)
        history_.coverage().omitted += input.groups.size() - CgroupObservation::limit;
    std::erase_if(knownGroups_, [&](const auto& p) { return !history_.contains(p.second); });
    const auto seconds = contiguous ? elapsed.count() / 1000. : 0.;
    groupSamples(input, seconds);
    if (input.coverage.groupScan)
        diskSamples(input, seconds);
    serviceBoot_ = boot;
    serviceAwake_ = awake;
}
} // namespace procglass
