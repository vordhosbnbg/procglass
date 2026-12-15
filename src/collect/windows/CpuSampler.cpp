#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include "collect/windows/CpuContinuity.hpp"
#include "collect/windows/PerformanceQuery.hpp"
#include "core/CpuStackHistory.hpp"
#include <pdh.h>
#include <pdhmsg.h>
#include <windows.h>

#include <bit>
#include <cstddef>
#include <limits>
#include <string_view>

namespace procglass::windows {
std::optional<unsigned> detail::cpuPosition(std::wstring_view name) {
    const auto comma = name.find(L',');
    if (comma == name.npos)
        return {};
    const auto number = [](std::wstring_view text) -> std::optional<unsigned> {
        if (text.empty())
            return {};
        unsigned value = 0;
        for (const auto digit : text) {
            if (digit < L'0' || digit > L'9' || value > 8192)
                return {};
            value = value * 10 + static_cast<unsigned>(digit - L'0');
        }
        return value;
    };
    const auto group = number(name.substr(0, comma)), cpu = number(name.substr(comma + 1));
    if (!group || !cpu || *cpu >= 64 || *group >= CpuStackHistory::maxWidth / 64)
        return {};
    return *group * 64 + *cpu;
}

bool detail::CpuContinuity::accept(CpuSource source, unsigned online, const LogicalCpuCounters& readings) {
    const bool baseline = source_ == CpuSource::unavailable;
    bool valid = source != CpuSource::unavailable && online && (baseline || (source == source_ && online == online_));
    if (source == CpuSource::performanceCounters) {
        unsigned count{};
        for (std::size_t i = 0; i < readings.size(); ++i) {
            if (!readings[i])
                continue;
            ++count;
            if (!baseline &&
                (i >= previous_.size() || !previous_[i] || readings[i]->busyTicks < previous_[i]->busyTicks ||
                 readings[i]->idleTicks < previous_[i]->idleTicks))
                valid = false;
        }
        valid &= count == online;
    }
    // Omit this observation. The next complete reading establishes a new baseline.
    source_ = valid ? source : CpuSource::unavailable;
    online_ = online;
    if (valid && source == CpuSource::performanceCounters)
        previous_.assign(readings.begin(), readings.end());
    else
        previous_.clear();
    return valid;
}

namespace {
bool add(std::uint64_t& total, std::uint64_t value) {
    if (value > std::numeric_limits<std::uint64_t>::max() - total)
        return false;
    total += value;
    return true;
}

std::uint64_t ticks(FILETIME value) {
    return (std::uint64_t{value.dwHighDateTime} << 32) | value.dwLowDateTime;
}
} // namespace

struct CpuSampler::State {
    detail::PerformanceQuery query;
    PDH_HCOUNTER queue{};
    detail::PerformanceQuery queueQuery;
    std::array<detail::CounterArray, 3> raw;
    LogicalCpuCounters logical;
    std::vector<unsigned char> seen;
    detail::CpuContinuity continuity;
    State() {
        if (!query)
            return;
        constexpr const wchar_t* paths[]{
            L"\\Processor Information(*)\\% Processor Time",
            L"\\Processor Information(*)\\% User Time",
            L"\\Processor Information(*)\\% Privileged Time",
        };
        for (unsigned i = 0; i < raw.size(); ++i)
            if (!query.add(paths[i], raw[i].counter)) {
                query.close();
                break;
            }
        queueQuery.add(L"\\System\\Processor Queue Length", queue);
    }
    bool readPerformance(CpuCounters& aggregate, unsigned expected) {
        if (!query.collect())
            return false;
        std::fill(logical.begin(), logical.end(), std::nullopt);
        std::fill(seen.begin(), seen.end(), 0);
        bool complete = true;
        for (unsigned field = 0; field < raw.size(); ++field) {
            const auto readings = raw[field].read();
            if (!readings)
                return false;
            for (const auto& item : *readings) {
                if (!item.szName)
                    return false;
                const auto position = detail::cpuPosition(item.szName);
                if (!position)
                    continue; // Exclude per-group and machine _Total instances.
                if (logical.size() <= *position) {
                    logical.resize(*position + 1);
                    seen.resize(*position + 1);
                }
                const auto bit = static_cast<unsigned char>(1 << field);
                if (!detail::validCounter(item.RawValue.CStatus) || item.RawValue.FirstValue < 0 ||
                    (seen[*position] & bit)) {
                    complete = false;
                    continue;
                }
                auto& value = logical[*position];
                if (!value)
                    value.emplace();
                seen[*position] |= bit;
                const auto native = static_cast<std::uint64_t>(item.RawValue.FirstValue);
                // Inverse % Processor Time exposes cumulative idle; the two direct timers expose busy time.
                if (field == 0)
                    value->idleTicks = native;
                else if (!add(value->busyTicks, native))
                    complete = false;
            }
        }
        unsigned online{};
        aggregate = {};
        for (unsigned i = 0; i < logical.size(); ++i) {
            if (!seen[i]) {
                logical[i].reset();
                continue;
            }
            if (seen[i] != 7 || !add(aggregate.busyTicks, logical[i]->busyTicks) ||
                !add(aggregate.idleTicks, logical[i]->idleTicks))
                complete = false;
            ++online;
        }
        return complete && online == expected;
    }
};

CpuSampler::CpuSampler() : state_(std::make_unique<State>()) {}
CpuSampler::~CpuSampler() = default;
std::optional<unsigned> CpuSampler::readyThreads() const {
    PDH_RAW_COUNTER reading{};
    if (state_->queue && state_->queueQuery.collect() &&
        PdhGetRawCounterValue(state_->queue, nullptr, &reading) == ERROR_SUCCESS &&
        detail::validCounter(reading.CStatus) && reading.FirstValue >= 0 && reading.FirstValue <= UINT_MAX)
        return static_cast<unsigned>(reading.FirstValue);
    return {};
}
CpuSource CpuSampler::source() const {
    return state_->continuity.source();
}
bool CpuSampler::read(CpuCounters& aggregate, LogicalCpuCounters* logical) {
    if (logical)
        logical->clear();
    auto next = CpuSource::unavailable;
    const auto online = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
    if (state_->readPerformance(aggregate, online))
        next = CpuSource::performanceCounters;
    else if (GetActiveProcessorGroupCount() == 1) {
        FILETIME idle{}, kernel{}, user{};
        if (GetSystemTimes(&idle, &kernel, &user)) {
            const auto idleTicks = ticks(idle), kernelTicks = ticks(kernel), userTicks = ticks(user);
            if (kernelTicks >= idleTicks && userTicks <= UINT64_MAX - (kernelTicks - idleTicks)) {
                aggregate = {kernelTicks - idleTicks + userTicks, idleTicks};
                next = CpuSource::systemTimes;
            }
        }
    }
    if (!state_->continuity.accept(next, online, state_->logical))
        return false;
    if (next == CpuSource::performanceCounters && logical)
        logical->assign(state_->logical.begin(), state_->logical.end());
    return true;
}

std::optional<MemoryReading> readMemory() {
    MEMORYSTATUSEX reading{};
    reading.dwLength = sizeof(reading);
    if (!GlobalMemoryStatusEx(&reading) || !reading.ullTotalPhys || reading.ullAvailPhys > reading.ullTotalPhys)
        return {};
    return MemoryReading{reading.ullTotalPhys, reading.ullAvailPhys, {}};
}
} // namespace procglass::windows
