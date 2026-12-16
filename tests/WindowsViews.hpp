#pragma once
#include "core/CpuHistory.hpp"
#include "core/WorkloadHistory.hpp"

namespace procglass::test {
struct WindowsViews {
    CpuHistory cpu{64};
    HardwareHistory hardware{64};
    WorkloadHistory work{64};
    DeviceNames devices{"Disk",
                        "Ethernet",
                        {{"GPU", true, "gpu"}},
                        {{"Disk", "disk", DeviceKind::disk}},
                        {{"Ethernet", "nic", DeviceKind::interface}}};
    Milliseconds end{};
    SubjectSlot job{}, worker{};

    WindowsViews() {
        hardware.setPrimaryIoDevices(0, 0);
        work.reserveProcessSamples(2);
    }
    bool advance(bool zeroTime = false) {
        using namespace std::chrono_literals;
        const auto begin = end;
        end += 100ms;
        const double busy = end % 200ms == 0ms ? .75 : .25;
        HardwareInterval interval{begin, end, {}};
        interval.measured[Metric::cpu] = busy;
        interval.measured[Metric::cores] = busy * 4;
        interval.measured[Metric::usedRam] = interval.usedRamAtEnd = 4000000;
        interval.measured[Metric::available] = interval.availableAtEnd = 4000000;
        interval.measured[Metric::ramTotal] = 8000000;
        interval.measured[Metric::diskRead] = interval.measured[Metric::receive] = 1024;
        interval.measured[Metric::diskWrite] = interval.measured[Metric::transmit] = 2048;
        if (!cpu.append({begin, end, busy, 4}) || !hardware.append(interval))
            return false;
        hardware.observeVram(0, begin, end, {1024, 4096}, {1024, 4096});
        if (end % 200ms == 0ms) {
            const std::array readings{GaugeInterval{end - 200ms, end, .25f, .25f}};
            hardware.observeBusy(0, readings);
        }
        work.beginFrame(begin, end);
        work.coverage().source = WorkloadCounterSource::windows;
        work.coverage().processScan = work.coverage().diskCharges = true;
        if (begin == 0ms) {
            job = work.create(SubjectKind::process, noSubject, LaneBoundary::root);
            worker = work.create(SubjectKind::process, job, LaneBoundary::inherited);
            work.metadata(job).command = "build.exe";
            work.metadata(worker).command = "worker.exe";
            work.metadata(worker).process = {101, 1};
        }
        WorkSample root{job, 0., 0., 0., 1000}, member{worker, zeroTime ? 0. : busy, 1024., 2048., 2000};
        root.setCpuCycles(0);
        member.setCpuCycles(end % 200ms == 0ms ? 79000000 : 17000000);
        work.record(root);
        work.record(member);
        const std::array traffic{NetworkCharge{worker, 1024, 2048}};
        const std::array vram{DeviceClientValue{101, worker, 1024}};
        const std::array gpu{DeviceClientValue{101, worker, .25}};
        return work.recordNetwork({.begin = begin, .end = end, .measured = 2, .denied = 3}, traffic) &&
               work.recordClients(Resource::vram, 0, begin + 5ms, vram, true, true, 0, 100ms) &&
               (end % 1s != 0ms || work.recordClients(Resource::gpu, 0, end, gpu, true, true, 0, 1s, end - 1s));
    }
};
} // namespace procglass::test
