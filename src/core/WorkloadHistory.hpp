#pragma once

#include "core/HardwareHistory.hpp"
#include "core/ProcessKey.hpp"
#include <cstdint>
#include <span>
#include <string_view>

namespace procglass {
using SubjectSlot = std::uint16_t;
inline constexpr SubjectSlot noSubject = UINT16_MAX;

enum class SubjectKind { process, cgroup };
enum class LaneBoundary { inherited, terminalSession, processGroup, unit, missingParent, root };

struct SubjectRef {
    SubjectSlot slot{noSubject};
    std::uint64_t serial{};
    bool operator==(const SubjectRef&) const = default;
};
struct SubjectInfo {
    SubjectRef ref;
    SubjectKind kind{};
    ProcessKey process;
    std::uint64_t groupId{};
    std::uint32_t parentPid{};
    SubjectSlot parent{noSubject}, lane{noSubject};
    LaneBoundary boundary{LaneBoundary::root};
    Milliseconds first{}, last{};
    std::string command, executable, arguments, cgroup;
    bool executableClipped{}, argumentsClipped{}, reparented{};
    [[nodiscard]] std::string_view name() const;
    [[nodiscard]] std::string_view unit() const;
};

// Each process contributes its own work. Group records use the residual after observed descendants.
// Process I/O is across devices. Group I/O uses the hardware row's selected device.
struct WorkSample {
    SubjectSlot subject{noSubject};
    double cpuCores{noReading}, readRate{noReading}, writeRate{noReading}, residentBytes{noReading};
};
struct Contribution {
    SubjectRef subject;
    double amount{};
};

struct ContributorList {
    void add(Contribution contribution);
    [[nodiscard]] std::span<const Contribution> rows(unsigned limit) const {
        return std::span(ranked).first(std::min(count, limit));
    }
    std::array<Contribution, 3> ranked{};
    unsigned count{};
    bool measured{};
};
struct DeviceContributors {
    Resource resource{};
    std::size_t device{};
    ContributorList list;
};
enum class WorkloadCounterSource { procfs, bpf, missing };
struct WorkCoverage {
    unsigned missedProcesses{}, missedGroups{}, missingTaskIo{}, missingGroupIo{}, omitted{}, skew{};
    bool processScan{}, groupScan{};
    WorkloadCounterSource source{WorkloadCounterSource::procfs};
    unsigned missingTaskCpu{};
};
struct WorkFrame {
    std::uint64_t id{};
    Milliseconds begin{}, end{};
    WorkCoverage coverage;
    std::vector<WorkSample> samples;
    std::vector<DeviceContributors> devices;
};

class WorkloadHistory {
  public:
    static constexpr unsigned catalogLimit = 6144, frameLimit = 76, samplesPerFrame = 3072;
    static constexpr Milliseconds retention = std::chrono::minutes(5);
    static constexpr unsigned fastFrameLimit = 3001;
    explicit WorkloadHistory(unsigned capacity = frameLimit);
    // Publish owned frame storage. Returns the number of numeric sample records copied.
    unsigned publishTo(WorkloadHistory& destination) const;
    [[nodiscard]] std::uint64_t latestFrameId() const {
        return count_ ? frames_[current_].id : 0;
    }
    void beginFrame(Milliseconds begin, Milliseconds end);
    // A created subject must receive an observation in the current frame.
    [[nodiscard]] SubjectSlot create(SubjectKind kind, SubjectSlot parent, LaneBoundary boundary);
    void record(WorkSample sample);
    void record(DeviceContributors contributors);
    void markReparented(SubjectSlot slot) {
        subjects_[slot].reparented = true;
    }
    [[nodiscard]] SubjectInfo& metadata(SubjectSlot slot) {
        return subjects_[slot];
    }
    [[nodiscard]] const SubjectInfo& metadata(SubjectSlot slot) const {
        return subjects_[slot];
    }
    [[nodiscard]] SubjectSlot owningUnit(SubjectSlot group) const;
    [[nodiscard]] bool contains(SubjectRef ref) const;
    [[nodiscard]] std::size_t slots() const {
        return subjects_.size();
    }
    [[nodiscard]] std::size_t frameCapacity() const {
        return frames_.size();
    }
    [[nodiscard]] std::size_t frameCount() const {
        return count_;
    }
    [[nodiscard]] const WorkFrame& frame(std::size_t chronological) const {
        return frames_[(first_ + chronological) % frames_.size()];
    }
    [[nodiscard]] const WorkFrame* at(Milliseconds time) const;
    WorkCoverage& coverage() {
        if (!writer_.owned)
            identifyFrame();
        return frames_[current_].coverage;
    }
    [[nodiscard]] std::uint64_t revision() const {
        return revision_;
    }

  private:
    // Copies can share the identity of a completed scan. Editing the copied scan forks it.
    struct ActiveWriter {
        bool owned{};
        ActiveWriter() = default;
        ActiveWriter(const ActiveWriter&) {}
        ActiveWriter& operator=(const ActiveWriter&) {
            owned = false;
            return *this;
        }
    } writer_;
    void identifyFrame();
    void removeOldest();
    void release(SubjectSlot slot);
    std::vector<SubjectInfo> subjects_;
    std::vector<std::uint32_t> references_;
    std::vector<SubjectSlot> free_;
    std::vector<WorkFrame> frames_;
    std::size_t first_{}, count_{}, current_{};
    std::uint64_t nextSerial_{1}, revision_{};
};
} // namespace procglass
