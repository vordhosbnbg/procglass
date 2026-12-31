#include "app/IntervalInspector.hpp"
#include "app/GpuReadout.hpp"
#include "app/MetricFormat.hpp"
#include "app/Typography.hpp"
#include <cmath>
#include <imgui.h>
namespace procglass {
namespace {
struct Measure {
    const char* label;
    Metric metric;
    Unit unit;
    enum Statistic { mean, integral, peak, start, end, change } statistic;
};
constexpr Measure cpu[]{{"Machine CPU mean", Metric::cpu, Unit::percent, Measure::mean},
                        {"CPU work", Metric::cores, Unit::coreSeconds, Measure::integral},
                        {"Peak ready threads", Metric::readyThreads, Unit::count, Measure::peak},
                        {"System CPU stall", Metric::cpuStall, Unit::seconds, Measure::integral},
                        {"Peak temperature", Metric::cpuTemperature, Unit::celsius, Measure::peak}};
constexpr Measure memory[]{{"Used RAM at start", Metric::usedRam, Unit::bytes, Measure::start},
                           {"Used RAM peak", Metric::usedRam, Unit::bytes, Measure::peak},
                           {"Used RAM at end", Metric::usedRam, Unit::bytes, Measure::end},
                           {"Used RAM change", Metric::usedRam, Unit::bytes, Measure::change},
                           {"Anon resident at start", Metric::residentAnon, Unit::bytes, Measure::start},
                           {"Anon resident peak", Metric::residentAnon, Unit::bytes, Measure::peak},
                           {"Anon resident at end", Metric::residentAnon, Unit::bytes, Measure::end},
                           {"Anon resident change", Metric::residentAnon, Unit::bytes, Measure::change},
                           {"Available at start", Metric::available, Unit::bytes, Measure::start},
                           {"Available peak", Metric::available, Unit::bytes, Measure::peak},
                           {"Available at end", Metric::available, Unit::bytes, Measure::end},
                           {"Available change", Metric::available, Unit::bytes, Measure::change},
                           {"Swap used at start", Metric::swapUsed, Unit::bytes, Measure::start},
                           {"Swap used peak", Metric::swapUsed, Unit::bytes, Measure::peak},
                           {"Swap used at end", Metric::swapUsed, Unit::bytes, Measure::end},
                           {"Swap used change", Metric::swapUsed, Unit::bytes, Measure::change},
                           {"Mean swap-in rate", Metric::swapIn, Unit::bytesPerSecond, Measure::mean},
                           {"Mean swap-out rate", Metric::swapOut, Unit::bytesPerSecond, Measure::mean},
                           {"Low memory signaled", Metric::lowMemory, Unit::yesNo, Measure::peak},
                           {"System memory stall", Metric::memoryStall, Unit::seconds, Measure::integral}};
constexpr Measure disk[]{{"Bytes read", Metric::diskRead, Unit::bytes, Measure::integral},
                         {"Bytes written", Metric::diskWrite, Unit::bytes, Measure::integral},
                         {"Peak read rate", Metric::diskRead, Unit::bytesPerSecond, Measure::peak},
                         {"Peak write rate", Metric::diskWrite, Unit::bytesPerSecond, Measure::peak},
                         {"Peak outstanding requests", Metric::outstandingIo, Unit::count, Measure::peak},
                         {"System I/O stall", Metric::ioStall, Unit::seconds, Measure::integral},
                         {"Peak temperature", Metric::diskTemperature, Unit::celsius, Measure::peak}};
constexpr Measure network[]{{"Bytes received", Metric::receive, Unit::bytes, Measure::integral},
                            {"Bytes sent", Metric::transmit, Unit::bytes, Measure::integral},
                            {"Peak receive rate", Metric::receive, Unit::bytesPerSecond, Measure::peak},
                            {"Peak transmit rate", Metric::transmit, Unit::bytesPerSecond, Measure::peak}};
constexpr Measure gpu[]{{"Mean execution", Metric::gpuExecution, Unit::percent, Measure::mean},
                        {"Peak execution", Metric::gpuExecution, Unit::percent, Measure::peak},
                        {"Mean DRAM bandwidth", Metric::gpuBandwidth, Unit::percent, Measure::mean},
                        {"Peak DRAM bandwidth", Metric::gpuBandwidth, Unit::percent, Measure::peak},
                        {"Mean GPU busy", Metric::gpuBusy, Unit::percent, Measure::mean},
                        {"Peak GPU busy", Metric::gpuBusy, Unit::percent, Measure::peak},
                        {"Peak temperature", Metric::gpuTemperature, Unit::celsius, Measure::peak}};
constexpr Measure activity[]{
    {"Mean render / compute", Metric::gpuRender, Unit::percent, Measure::mean},
    {"Peak render / compute", Metric::gpuRender, Unit::percent, Measure::peak},
    {"Mean copy", Metric::gpuCopy, Unit::percent, Measure::mean},
    {"Peak copy", Metric::gpuCopy, Unit::percent, Measure::peak},
    {"Mean video", Metric::gpuVideo, Unit::percent, Measure::mean},
    {"Peak video", Metric::gpuVideo, Unit::percent, Measure::peak},
    {"Mean video enhancement", Metric::gpuEnhance, Unit::percent, Measure::mean},
    {"Peak video enhancement", Metric::gpuEnhance, Unit::percent, Measure::peak},
    {"Mean clock", Metric::gpuClock, Unit::megahertz, Measure::mean},
    {"Peak clock", Metric::gpuClock, Unit::megahertz, Measure::peak},
    {"Time in RC6", Metric::gpuSleep, Unit::seconds, Measure::integral},
    {"Mean graphics traffic", Metric::gpuTraffic, Unit::bytesPerSecond, Measure::mean},
    {"Peak graphics traffic", Metric::gpuTraffic, Unit::bytesPerSecond, Measure::peak},
    {"Mean GPU power", Metric::gpuPower, Unit::watts, Measure::mean},
    {"Peak GPU power", Metric::gpuPower, Unit::watts, Measure::peak},
};
constexpr Measure vram[]{{"Used VRAM at start", Metric::vramUsed, Unit::bytes, Measure::start},
                         {"Used VRAM peak", Metric::vramUsed, Unit::bytes, Measure::peak},
                         {"Used VRAM at end", Metric::vramUsed, Unit::bytes, Measure::end},
                         {"Capacity at end", Metric::vramTotal, Unit::bytes, Measure::end}};
constexpr Measure gpuRam[]{{"Client sum at start", Metric::gpuResident, Unit::bytes, Measure::start},
                           {"Peak client sum", Metric::gpuResident, Unit::bytes, Measure::peak},
                           {"Client sum at end", Metric::gpuResident, Unit::bytes, Measure::end}};
std::span<const Measure> measures(Resource resource, bool engines, bool buffers) {
    switch (resource) {
    case Resource::cpu:
        return cpu;
    case Resource::memory:
        return memory;
    case Resource::disk:
        return disk;
    case Resource::network:
        return network;
    case Resource::gpu:
        if (engines)
            return activity;
        return gpu;
    case Resource::vram:
        if (buffers)
            return gpuRam;
        return vram;
    }
    return {};
}
bool sampledDiagnostic(Metric metric) {
    return metric == Metric::readyThreads || metric == Metric::lowMemory || metric == Metric::outstandingIo;
}
void drawGpuPin(const HardwareHistory& history, Milliseconds time, std::size_t slot) {
    ImGui::Text("Pinned at %.3f s", time.count() / 1000.);
    if (history.hasActivity(slot)) {
        const auto* entry = history.activityAt(slot, time);
        if (visitGpuFields(entry, false,
                           [](const char* name, const Label& value) { ImGui::Text("%s  %s", name, value.data()); }))
            ImGui::TextDisabled("%.3f to %.3f s", entry->begin.count() / 1000., entry->end.count() / 1000.);
        else
            ImGui::TextDisabled("No GPU observation at this time");
        return;
    }
    history.forMetric(Metric::gpuExecution, slot, [&](const auto& ring) {
        if (const auto* row = ring.at(time))
            ImGui::TextWrapped("Execution  %s    DRAM bandwidth  %s    %.3f to %.3f s",
                               formatValue(row->value(Metric::gpuExecution, slot), Unit::percent).data(),
                               formatValue(row->value(Metric::gpuBandwidth, slot), Unit::percent).data(),
                               row->begin.count() / 1000., row->end.count() / 1000.);
    });
    history.forMetric(Metric::gpuBusy, slot, [&](const auto& ring) {
        const auto* row = ring.at(time);
        const auto busy = row ? row->value(Metric::gpuBusy, slot) : noReading;
        if (row && std::isfinite(busy))
            ImGui::TextWrapped("GPU busy  %s    %.3f to %.3f s", formatValue(busy, Unit::percent).data(),
                               row->begin.count() / 1000., row->end.count() / 1000.);
        else
            ImGui::TextDisabled("GPU busy  n/a");
    });
}

double result(const MetricSummary& s, Measure::Statistic statistic) {
    if (s.covered == Milliseconds::zero())
        return noReading;
    switch (statistic) {
    case Measure::mean:
        return s.mean;
    case Measure::integral:
        return s.integral;
    case Measure::peak:
        return s.peak;
    case Measure::start:
        return s.start;
    case Measure::end:
        return s.end;
    case Measure::change:
        return s.end - s.start;
    }
    return noReading;
}
} // namespace

void IntervalInspector::prepare(const HardwareHistory& history, TimeRange selection, Milliseconds latest,
                                Resource resource, std::size_t gpuSlot, std::size_t ioSlot, bool buffers) {
    // Device windows append and expire independently of the hardware clock.
    const auto bounds = [&](Metric metric) {
        SeriesBounds result;
        if (resource == Resource::gpu || buffers)
            history.forMetric(metric, gpuSlot, [&](const auto& ring) {
                const auto parts = ring.intervals();
                if (!parts[0].empty()) {
                    const auto& tail = parts[1].empty() ? parts[0] : parts[1];
                    result = {ring.identity(), parts[0].front().begin, tail.back().end};
                }
            });
        return result;
    };
    const auto busy = bounds(buffers ? Metric::gpuResident : Metric::gpuBusy), counters = bounds(Metric::gpuExecution);
    if (busy_ == busy && counters_ == counters && latest_ == latest && range_.begin == selection.begin &&
        range_.end == selection.end && resource_ == resource && preparedComparison_ == comparing_ &&
        gpuSlot_ == gpuSlot && ioSlot_ == ioSlot && buffers_ == buffers)
        return;
    busy_ = busy;
    counters_ = counters;
    latest_ = latest;
    gpuSlot_ = gpuSlot;
    buffers_ = buffers;
    ioSlot_ = ioSlot;
    range_ = selection;
    resource_ = resource;
    preparedComparison_ = comparing_;
    std::array<bool, static_cast<unsigned>(Metric::count)> ready{};
    const auto duration = selection.end - selection.begin;
    for (const auto& measure : measures(resource, history.hasActivity(gpuSlot), buffers)) {
        const auto i = static_cast<unsigned>(measure.metric);
        if (ready[i])
            continue;
        selected_[i] = summarizeHardware(history, measure.metric, selection.begin, selection.end, gpuSlot, ioSlot);
        if (comparing_)
            previous_[i] = summarizeHardware(history, measure.metric, selection.begin - duration, selection.begin,
                                             gpuSlot, ioSlot);
        ready[i] = true;
    }
}

void IntervalInspector::draw(const HardwareHistory& history, TimeRange selection, Milliseconds latest,
                             Resource resource, std::size_t gpuSlot, std::size_t ioSlot, bool buffers) {
    const auto duration = selection.end - selection.begin;
    {
        ValueFont values;
        if (duration.count() == 0) {
            if (resource == Resource::gpu)
                return drawGpuPin(history, selection.begin, gpuSlot);
            if (buffers) {
                const auto latest = history.latestGpuResident(gpuSlot);
                if (selection.begin >= latest.time && selection.begin < latest.until && std::isfinite(latest.value)) {
                    ImGui::Text("GPU buffers in system RAM  %s    Observed at %.3f s",
                                formatValue(latest.value, Unit::bytes).data(), latest.time.count() / 1000.);
                    return;
                }
                const auto bytes = history.valueAt(Metric::gpuResident, selection.begin, gpuSlot);
                ImGui::Text("GPU buffers in system RAM at %.3f s  %s", selection.begin.count() / 1000.,
                            formatValue(bytes, Unit::bytes).data());
                return;
            }
            const auto* observed = history.at(selection.begin);
            if (observed)
                ImGui::TextWrapped("Pinned at %.3f s. Sample interval %.3f to %.3f s.", selection.begin.count() / 1000.,
                                   observed->begin.count() / 1000., observed->end.count() / 1000.);
            else
                ImGui::Text("No observation at %.3f s", selection.begin.count() / 1000.);
            for (const auto& measure : measures(resource, history.hasActivity(gpuSlot), buffers)) {
                if (!sampledDiagnostic(measure.metric))
                    continue;
                const auto value = history.valueAt(measure.metric, selection.begin, gpuSlot, ioSlot);
                if (std::isfinite(value)) {
                    const char* label = resource == Resource::cpu    ? "Ready threads"
                                        : resource == Resource::disk ? "Outstanding requests"
                                                                     : "Low memory signaled";
                    ImGui::Text("%s  %s", label, formatValue(value, measure.unit).data());
                }
            }
            if (resource == Resource::memory && observed) {
                const auto used = history.valueAt(Metric::swapUsed, selection.begin, 0);
                if (std::isfinite(used))
                    ImGui::TextWrapped(
                        "Swap used  %s / %s    In  %s    Out  %s", formatValue(used, Unit::bytes).data(),
                        formatValue(history.valueAt(Metric::swapTotal, selection.begin, 0), Unit::bytes).data(),
                        formatValue(history.valueAt(Metric::swapIn, selection.begin, 0), Unit::bytesPerSecond).data(),
                        formatValue(history.valueAt(Metric::swapOut, selection.begin, 0), Unit::bytesPerSecond).data());
            }
            if (resource == Resource::vram && observed)
                ImGui::Text(
                    "Used VRAM  %s    Capacity  %s",
                    formatValue(history.valueAt(Metric::vramUsed, selection.begin, gpuSlot), Unit::bytes).data(),
                    formatValue(history.valueAt(Metric::vramTotal, selection.begin, gpuSlot), Unit::bytes).data());
            return;
        }
        ImGui::TextWrapped("Selected %.3f to %.3f s  (%.3f s)", selection.begin.count() / 1000.,
                           selection.end.count() / 1000., duration.count() / 1000.);
    }
    ImGui::Checkbox("Compare previous interval", &comparing_);
    if (comparing_) {
        ValueFont values;
        if (ImGui::GetContentRegionAvail().x >
            valueTextWidth("99999.999 to 99999.999 s") + ImGui::GetItemRectSize().x + ImGui::GetStyle().ItemSpacing.x)
            ImGui::SameLine();
        ImGui::TextDisabled("%.3f to %.3f s", (selection.begin - duration).count() / 1000.,
                            selection.begin.count() / 1000.);
    }
    prepare(history, selection, latest, resource, gpuSlot, ioSlot, buffers);
    if (!ImGui::BeginTable("Interval measurements", comparing_ ? 3 : 2,
                           ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp))
        return;
    ImGui::TableSetupColumn("Measure", ImGuiTableColumnFlags_WidthStretch, 1.3f);
    ImGui::TableSetupColumn("Selected", ImGuiTableColumnFlags_WidthStretch, 1);
    if (comparing_)
        ImGui::TableSetupColumn("Previous", ImGuiTableColumnFlags_WidthStretch, 1);
    ImGui::TableHeadersRow();
    ImGui::PushTextWrapPos(0);
    for (const auto& measure : measures(resource, history.hasActivity(gpuSlot), buffers)) {
        const auto index = static_cast<unsigned>(measure.metric);
        if ((isGpuCounter(measure.metric) || isEngineMetric(measure.metric) || sampledDiagnostic(measure.metric) ||
             (measure.metric >= Metric::swapUsed && measure.metric <= Metric::swapOut)) &&
            selected_[index].covered.count() == 0 && (!comparing_ || previous_[index].covered.count() == 0))
            continue;
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::TextUnformatted(measure.label);
        const auto i = static_cast<unsigned>(measure.metric);
        auto cell = [&](const MetricSummary& s) {
            ImGui::TableNextColumn();
            if (s.covered.count() == 0) {
                ImGui::TextDisabled("No observations");
                return;
            }
            const auto v = result(s, measure.statistic);
            if (!std::isfinite(v))
                ImGui::TextDisabled("Endpoint unavailable");
            else {
                ValueFont values;
                ImGui::TextUnformatted(formatValue(v, measure.unit).data());
            }
            if (s.covered != duration) {
                ValueFont values;
                ImGui::TextDisabled("%.3f s observed", s.covered.count() / 1000.);
            }
        };
        cell(selected_[i]);
        if (comparing_)
            cell(previous_[i]);
    }
    ImGui::PopTextWrapPos();
    ImGui::EndTable();
    ImGui::PushTextWrapPos(0);
    ImGui::TextDisabled("Values use the full selected duration unless marked with observed time.");
    ImGui::PopTextWrapPos();
}
} // namespace procglass
