#include "collect/windows/WddmClients.hpp"
#include "collect/windows/GpuSampler.hpp"
#include "collect/windows/PerformanceQuery.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace procglass::windows {
namespace {
// The Windows SDK defines these x64 GDI entry points in d3dkmthk.h, absent from LLVM-MinGW.
// Keep the ABI private and allow missing exports without affecting NVML.
struct Adapter {
    unsigned handle;
    LUID luid;
    ULONG sources;
    BOOL precise;
};
struct Enumeration {
    unsigned count;
    Adapter* adapters;
};
struct Query {
    unsigned handle, type;
    void* data;
    unsigned size;
};
struct Address {
    unsigned bus, device, function;
};
static_assert(sizeof(Adapter) == 20 && sizeof(Query) == 24 && sizeof(Enumeration) == 16);
struct Graphics {
    HMODULE module = LoadLibraryExW(L"gdi32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    template <class T> T symbol(const char* name) const {
        return module ? reinterpret_cast<T>(GetProcAddress(module, name)) : nullptr;
    }
    LONG(WINAPI* enumerate)(Enumeration*) = symbol<decltype(enumerate)>("D3DKMTEnumAdapters2");
    LONG(WINAPI* query)(const Query*) = symbol<decltype(query)>("D3DKMTQueryAdapterInfo");
    LONG(WINAPI* close)(const unsigned*) = symbol<decltype(close)>("D3DKMTCloseAdapter");
    ~Graphics() {
        if (module)
            FreeLibrary(module);
    }
};
AdapterLuids discover(const GpuSampler& gpu) {
    AdapterLuids result{};
    Graphics graphics;
    std::array<Adapter, 64> records{};
    Enumeration list{};
    if (!graphics.enumerate || !graphics.query || !graphics.close || graphics.enumerate(&list) != 0 || !list.count ||
        list.count > records.size())
        return result;
    list.adapters = records.data();
    if (graphics.enumerate(&list) != 0)
        return result;
    std::bitset<GpuPercentages::capacity> seen;
    for (const auto& record : std::span(records).first(list.count)) {
        constexpr unsigned adapterAddress = 6, physicalAdapterCount = 30;
        Address address{};
        unsigned count{};
        const Query pci{record.handle, adapterAddress, &address, sizeof(address)};
        const Query nodes{record.handle, physicalAdapterCount, &count, sizeof(count)};
        const bool valid = graphics.query(&nodes) == 0 && count == 1 && graphics.query(&pci) == 0;
        graphics.close(&record.handle);
        if (!valid)
            continue;
        if (const auto slot = gpu.pciAdapter(address.bus, address.device, address.function)) {
            const auto luid = (std::uint64_t{static_cast<unsigned>(record.luid.HighPart)} << 32) | record.luid.LowPart;
            result[*slot] = seen[*slot] ? 0 : luid;
            seen.set(*slot);
        }
    }
    return result;
}

bool number(std::wstring_view& name, unsigned& result, unsigned base = 10) {
    result = 0;
    const auto length = name.size();
    while (!name.empty()) {
        auto c = name.front();
        if (c >= L'A' && c <= L'F')
            c += L'a' - L'A';
        const unsigned digit = c >= L'0' && c <= L'9' ? c - L'0' : c >= L'a' && c <= L'f' ? c - L'a' + 10 : 16;
        if (digit >= base)
            break;
        if (result > (std::numeric_limits<unsigned>::max() - digit) / base)
            return false;
        result = result * base + digit;
        name.remove_prefix(1);
    }
    return name.size() != length;
}
} // namespace

std::optional<detail::Instance> detail::parseInstance(std::wstring_view name, bool engine) {
    const auto consume = [&](std::wstring_view prefix) {
        if (!name.starts_with(prefix))
            return false;
        name.remove_prefix(prefix.size());
        return true;
    };
    Instance result;
    unsigned high{}, low{}, physical{};
    if (!consume(L"pid_") || !number(name, result.pid) || !result.pid || !consume(L"_luid_0x") ||
        !number(name, high, 16) || !consume(L"_0x") || !number(name, low, 16) || !consume(L"_phys_") ||
        !number(name, physical) || physical)
        return {};
    result.luid = (std::uint64_t{high} << 32) | low;
    if (!result.luid ||
        (engine && (!consume(L"_eng_") || !number(name, result.engine) || !consume(L"_engtype_") || name.empty())) ||
        (!engine && !name.empty()))
        return {};
    return result;
}

void detail::ClientList::reset() {
    values.clear();
    omitted = 0;
    available = false;
}
void detail::ClientList::addEngine(unsigned pid, double amount) {
    available = true;
    if (amount <= 0)
        return;
    if (!values.empty() && values.back().pid == pid)
        values.back().amount = std::max(values.back().amount, amount);
    else if (values.size() < AdapterClients::limit)
        values.emplace_back(pid, amount);
    else
        ++omitted;
}
void detail::ClientList::appendMemory(unsigned pid, double bytes) {
    // Keep zero and invalid rows until the entire adapter batch is known.
    // Once full, a later duplicate must still invalidate its retained peer.
    if (values.size() < AdapterClients::limit) {
        values.emplace_back(pid, bytes);
        if (values.size() == AdapterClients::limit)
            std::ranges::sort(values, {}, &GpuClientAmount::pid);
        return;
    }
    ++omitted;
    auto match = std::ranges::lower_bound(values, pid, {}, &GpuClientAmount::pid);
    if (match != values.end() && match->pid == pid)
        match->amount = noReading;
}

void detail::ClientList::finishMemory() {
    if (values.size() < AdapterClients::limit)
        std::ranges::sort(values, {}, &GpuClientAmount::pid);
    auto output = values.begin();
    for (auto first = values.begin(); first != values.end();) {
        auto end = first + 1;
        while (end != values.end() && end->pid == first->pid)
            ++end;
        if (end != first + 1 || !std::isfinite(first->amount))
            omitted += static_cast<unsigned>(end - first);
        else {
            available = true;
            if (first->amount > 0)
                *output++ = *first;
        }
        first = end;
    }
    values.erase(output, values.end());
}

void detail::Engines::begin(bool continuous) {
    current_.clear();
    if (!continuous)
        previous_.clear();
}
bool detail::Engines::append(EngineCounter reading) {
    if (current_.size() == limit)
        return false;
    current_.push_back(reading);
    return true;
}
void detail::Engines::finish(const AdapterLuids& adapters, std::span<ClientList> output) {
    std::ranges::sort(current_, {}, &EngineCounter::key);
    const auto listFor = [&](std::uint64_t luid) -> ClientList* {
        const auto adapter = std::ranges::find(adapters, luid);
        const auto slot = static_cast<std::size_t>(adapter - adapters.begin());
        return luid && slot < adapters.size() && slot < output.size() ? &output[slot] : nullptr;
    };
    auto old = previous_.begin();
    const auto disappeared = [&] {
        if (auto* list = listFor(old->key.luid))
            ++list->omitted;
        ++old;
    };
    bool duplicates{};
    for (auto it = current_.begin(); it != current_.end(); ++it) {
        auto& sample = *it;
        const auto& key = sample.key;
        while (old != previous_.end() && old->key < key)
            disappeared();
        auto* list = listFor(key.luid);
        if (!list)
            continue;
        // No instance ordering can disambiguate duplicate rows for the
        // same engine. Keep one invalid baseline at their latest timestamp.
        while (it + 1 != current_.end() && (it + 1)->key == key) {
            ++it;
            sample.time = std::max(sample.time, it->time);
            sample.running = EngineCounter::invalid;
            ++list->omitted;
            duplicates = true;
        }
        if (old == previous_.end() || old->key != key) {
            ++list->omitted;
            continue;
        }
        const auto& prior = *old++;
        if (sample.time <= prior.time) {
            sample.time = prior.time;
            sample.running = EngineCounter::invalid;
        }
        if (prior.time <= 0 || prior.running == EngineCounter::invalid || sample.running < prior.running ||
            sample.time - prior.time > 20000000 || sample.running - prior.running > sample.time - prior.time) {
            ++list->omitted;
            continue;
        }
        list->addEngine(key.process.pid,
                        static_cast<double>(sample.running - prior.running) / (sample.time - prior.time));
    }
    while (old != previous_.end())
        disappeared();
    if (duplicates)
        current_.erase(std::ranges::unique(current_, {}, &EngineCounter::key).begin(), current_.end());
    current_.swap(previous_);
}

ClientReadings::ClientReadings(const AdapterLuids& adapters) {
    // The set of nonzero clients can grow even with identical process and
    // counter inventories. Only matched adapters need this scratch space.
    for (std::size_t i = 0; i < adapters.size(); ++i)
        if (adapters[i]) {
            activity[i].values.reserve(AdapterClients::limit);
            memory[i].values.reserve(AdapterClients::limit);
        }
}

struct WddmClients::State {
    AdapterLuids adapters;
    detail::PerformanceQuery activityQuery, memoryQuery;
    detail::SnapshotClock memoryClock;
    detail::CounterArray activity, memory;
    detail::Engines engines;
    ClientReadings readings{adapters};
    explicit State(const GpuSampler& gpu) : adapters(discover(gpu)) {
        if (std::ranges::any_of(adapters, [](auto luid) { return luid != 0; })) {
            activityQuery.add(L"\\GPU Engine(*)\\Utilization Percentage", activity.counter);
            memoryQuery.add(L"\\GPU Process Memory(*)\\Dedicated Usage", memory.counter);
        }
    }
    void readRows(std::span<const ProcessKey> processes, const TrackingSources& sources, bool busy) {
        auto& counter = busy ? activity : memory;
        if (!counter.counter)
            return;
        const auto rows = counter.read();
        if (!rows || rows->empty())
            return;
        const auto timestamp = [](const FILETIME& time) {
            return (std::uint64_t{time.dwHighDateTime} << 32) | time.dwLowDateTime;
        };
        const auto stamp = timestamp(rows->front().RawValue.TimeStamp);
        if (!busy && !memoryClock.accept(stamp))
            return;
        auto& lists = busy ? readings.activity : readings.memory;
        const auto& enabled = busy ? sources.gpuBusy : sources.vram;
        for (const auto& row : *rows) {
            if (!row.szName)
                continue;
            const auto instance = detail::parseInstance(row.szName, busy);
            if (!instance)
                continue;
            const auto slot = static_cast<std::size_t>(std::ranges::find(adapters, instance->luid) - adapters.begin());
            if (slot == adapters.size() || !enabled[slot])
                continue;
            auto& out = lists[slot];
            const auto& raw = row.RawValue;
            const bool valid = detail::validCounter(raw.CStatus) && raw.FirstValue >= 0;
            if (!busy) {
                out.appendMemory(instance->pid, valid && timestamp(raw.TimeStamp) == stamp
                                                    ? static_cast<double>(raw.FirstValue)
                                                    : noReading);
                continue;
            }
            if (!valid || raw.SecondValue <= 0) {
                ++out.omitted;
                continue;
            }
            const auto process = std::ranges::lower_bound(processes, instance->pid, {}, &ProcessKey::pid);
            if (process == processes.end() || process->pid != instance->pid ||
                !engines.append({{instance->luid, *process, instance->engine}, raw.FirstValue, raw.SecondValue}))
                ++out.omitted;
        }
    }
};
WddmClients::WddmClients(const GpuSampler& gpu) : state_(std::make_unique<State>(gpu)) {}
WddmClients::~WddmClients() = default;
const AdapterLuids& WddmClients::adapters() const {
    return state_->adapters;
}
const ClientReadings& WddmClients::readings() const {
    return state_->readings;
}
void WddmClients::readActivity(std::span<const ProcessKey> processes, const TrackingSources& sources, bool continuous) {
    auto& state = *state_;
    auto& out = state.readings;
    for (auto& list : out.activity)
        list.reset();
    state.engines.begin(continuous);
    if (state.activity.counter && state.activityQuery.collect())
        state.readRows(processes, sources, true);
    state.engines.finish(state.adapters, out.activity);
}
void WddmClients::readMemory(const TrackingSources& sources) {
    auto& state = *state_;
    for (auto& list : state.readings.memory)
        list.reset();
    if (state.memory.counter && state.memoryQuery.collect())
        state.readRows({}, sources, false);
    for (auto& list : state.readings.memory)
        if (!list.values.empty())
            list.finishMemory();
}
} // namespace procglass::windows
