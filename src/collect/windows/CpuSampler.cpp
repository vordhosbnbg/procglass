#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include "collect/windows/CpuSampler.hpp"
#include "core/CpuStackHistory.hpp"
#include <pdh.h>
#include <pdhmsg.h>
#include <windows.h>

#include <bit>
#include <cstddef>
#include <limits>
#include <string_view>

namespace procglass::windows {
namespace {
bool validStatus(DWORD status) {
    return status == PDH_CSTATUS_VALID_DATA || status == PDH_CSTATUS_NEW_DATA;
}

std::optional<unsigned> cpuPosition(std::wstring_view name) {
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
    // Reused arrays grow on counter discovery, retaining no more than 1 MiB per counter.
    struct RawArray {
        static constexpr DWORD byteLimit = 1024 * 1024;
        std::vector<std::max_align_t> storage;
        PDH_HCOUNTER counter{};
        bool read(DWORD& count) {
            DWORD bytes = static_cast<DWORD>(storage.size() * sizeof(std::max_align_t));
            auto result = PdhGetRawCounterArrayW(counter, &bytes, &count, data());
            if (result == static_cast<PDH_STATUS>(PDH_MORE_DATA) && bytes && bytes <= byteLimit) {
                const auto capacity = std::min<DWORD>(std::bit_ceil(bytes), byteLimit);
                storage.resize((capacity + sizeof(std::max_align_t) - 1) / sizeof(std::max_align_t));
                bytes = static_cast<DWORD>(storage.size() * sizeof(std::max_align_t));
                result = PdhGetRawCounterArrayW(counter, &bytes, &count, data());
            }
            return result == ERROR_SUCCESS &&
                   count <= storage.size() * sizeof(std::max_align_t) / sizeof(PDH_RAW_COUNTER_ITEM_W);
        }
        PDH_RAW_COUNTER_ITEM_W* data() {
            return storage.empty() ? nullptr : reinterpret_cast<PDH_RAW_COUNTER_ITEM_W*>(storage.data());
        }
    };
    PDH_HQUERY query{};
    std::array<RawArray, 3> raw;
    LogicalCpuCounters logical;
    std::vector<unsigned char> seen;
    CpuSource source{CpuSource::unavailable};
    bool sampled{};
    State() {
        if (PdhOpenQueryW(nullptr, 0, &query) != ERROR_SUCCESS)
            return;
        constexpr const wchar_t* paths[]{
            L"\\Processor Information(*)\\% Processor Time",
            L"\\Processor Information(*)\\% User Time",
            L"\\Processor Information(*)\\% Privileged Time",
        };
        for (unsigned i = 0; i < raw.size(); ++i)
            if (PdhAddEnglishCounterW(query, paths[i], 0, &raw[i].counter) != ERROR_SUCCESS) {
                PdhCloseQuery(query);
                query = nullptr;
                break;
            }
    }
    ~State() {
        if (query)
            PdhCloseQuery(query);
    }
    bool readPerformance(CpuCounters& aggregate, LogicalCpuCounters* output) {
        if (!query || PdhCollectQueryData(query) != ERROR_SUCCESS)
            return false;
        std::fill(logical.begin(), logical.end(), std::nullopt);
        std::fill(seen.begin(), seen.end(), 0);
        bool complete = true;
        for (unsigned field = 0; field < raw.size(); ++field) {
            DWORD count{};
            if (!raw[field].read(count))
                return false;
            for (const auto& item : std::span(raw[field].data(), count)) {
                const auto position = cpuPosition(item.szName);
                if (!position)
                    continue; // Exclude per-group and machine _Total instances.
                if (logical.size() <= *position) {
                    logical.resize(*position + 1);
                    seen.resize(*position + 1);
                }
                const auto bit = static_cast<unsigned char>(1 << field);
                if (!validStatus(item.RawValue.CStatus) || item.RawValue.FirstValue < 0 || (seen[*position] & bit)) {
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
        unsigned online = 0;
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
        const auto expected = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
        if (!complete || !expected || online != expected)
            return false;
        if (output)
            output->assign(logical.begin(), logical.end());
        return true;
    }
};

CpuSampler::CpuSampler() : state_(std::make_unique<State>()) {}
CpuSampler::~CpuSampler() = default;
CpuSource CpuSampler::source() const {
    return state_->source;
}
bool CpuSampler::read(CpuCounters& aggregate, LogicalCpuCounters* logical) {
    if (logical)
        logical->clear();
    auto next = CpuSource::unavailable;
    if (state_->readPerformance(aggregate, logical))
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
    if (next != CpuSource::performanceCounters && logical)
        logical->clear();
    const bool changed = state_->sampled && state_->source != CpuSource::unavailable && next != state_->source;
    state_->source = next;
    state_->sampled = true;
    return next != CpuSource::unavailable && !changed;
}

std::optional<MemoryReading> readMemory() {
    MEMORYSTATUSEX reading{};
    reading.dwLength = sizeof(reading);
    if (!GlobalMemoryStatusEx(&reading) || !reading.ullTotalPhys || reading.ullAvailPhys > reading.ullTotalPhys)
        return {};
    return MemoryReading{reading.ullTotalPhys, reading.ullAvailPhys, {}};
}
} // namespace procglass::windows
