// Read the last power state reported to Plug and Play. Do not send power commands or open disks in the observer.
#include "collect/windows/NativeHandle.hpp"
#include "collect/windows/Recorder.hpp"

#include <cfgmgr32.h>
#include <setupapi.h>

#include <initguid.h>

#include <array>
#include <chrono>
#include <cstdio>
#include <devguid.h>
#include <devpkey.h>
#include <span>
#include <string_view>
#include <thread>

namespace {
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;
struct Counts {
    unsigned working{}, low{}, unavailable{}, resumed{};
    DEVICE_POWER_STATE previous{PowerDeviceUnspecified};
    void add(DEVICE_POWER_STATE reading) {
        if (reading == PowerDeviceD0) {
            ++working;
            resumed += previous >= PowerDeviceD1 && previous <= PowerDeviceD3;
        } else if (reading >= PowerDeviceD1 && reading <= PowerDeviceD3)
            ++low;
        else
            ++unavailable;
        previous = reading;
    }
};
using Id = std::array<wchar_t, MAX_DEVICE_ID_LEN>;
struct Disk {
    DEVINST instance{};
    Id id{};
    Counts counts;
    DEVICE_POWER_STATE read() const {
        CM_POWER_DATA power{};
        ULONG size = sizeof(power);
        DEVPROPTYPE type{};
        Id current{};
        if (CM_Get_DevNode_PropertyW(instance, &DEVPKEY_Device_PowerData, &type, reinterpret_cast<PBYTE>(&power), &size,
                                     0) != CR_SUCCESS ||
            type != DEVPROP_TYPE_BINARY || size < sizeof(power) || power.PD_Size != sizeof(power) ||
            CM_Get_Device_IDW(instance, current.data(), MAX_DEVICE_ID_LEN, 0) != CR_SUCCESS || current != id)
            return PowerDeviceUnspecified;
        return power.PD_MostRecentPowerState;
    }
};
struct DeviceSet {
    HDEVINFO devices = SetupDiGetClassDevsW(&GUID_DEVCLASS_DISKDRIVE, nullptr, nullptr, DIGCF_PRESENT);
    DeviceSet() = default;
    DeviceSet(const DeviceSet&) = delete;
    DeviceSet& operator=(const DeviceSet&) = delete;
    ~DeviceSet() {
        if (devices != INVALID_HANDLE_VALUE)
            SetupDiDestroyDeviceInfoList(devices);
    }
};
int measure() {
    std::array<Disk, 32> disks{};
    DeviceSet set;
    if (set.devices == INVALID_HANDLE_VALUE)
        return 1;
    DWORD count = 0;
    for (;; ++count) {
        SP_DEVINFO_DATA info{};
        info.cbSize = sizeof(info);
        if (!SetupDiEnumDeviceInfo(set.devices, count, &info)) {
            if (GetLastError() != ERROR_NO_MORE_ITEMS)
                return 1;
            break;
        }
        if (count == disks.size()) {
            std::fputs("More than 32 devices. Trial aborted.\n", stderr);
            return 1;
        }
        auto& disk = disks[count];
        disk.instance = info.DevInst;
        if (CM_Get_Device_IDW(disk.instance, disk.id.data(), MAX_DEVICE_ID_LEN, 0) != CR_SUCCESS)
            return 1;
    }
    if (!count)
        return 1;
    auto active = std::span(disks).first(count);
    std::unique_ptr<procglass::windows::Recorder> recorder;
    bool complete = true;
    for (bool monitor : {false, true}) {
        for (auto& disk : active) {
            disk.counts = {};
            disk.counts.add(disk.read());
        }
        if (monitor) {
            auto started = procglass::windows::Recorder::start(true);
            if (!started) {
                std::fprintf(stderr, "%s\n", started.error().c_str());
                return 1;
            }
            recorder = std::move(*started);
        }
        const auto start = Clock::now();
        for (unsigned sample = 1; sample <= 120; ++sample) {
            const auto deadline = start + sample * 250ms;
            std::this_thread::sleep_until(deadline);
            for (auto& disk : active)
                disk.counts.add(Clock::now() >= deadline + 250ms ? PowerDeviceUnspecified : disk.read());
        }
        for (unsigned index = 0; index < count; ++index) {
            const auto& c = active[index].counts;
            std::printf("mode=%s ordinal=%u D0=%u lower=%u unavailable=%u returns_to_D0=%u\n",
                        monitor ? "recorder" : "baseline", index, c.working, c.low, c.unavailable, c.resumed);
            complete &= c.unavailable == 0;
        }
        std::fflush(stdout);
    }
    procglass::CpuSnapshot snapshot;
    if (!recorder->readLatest(snapshot) || snapshot.end <= 0ms)
        return 1;
    std::printf("capture_ms=%lld\n", static_cast<long long>(snapshot.end.count()));
    return complete ? 0 : 1;
}
bool selfTest() {
    Counts counts;
    for (auto state : {PowerDeviceD0, PowerDeviceD3, PowerDeviceUnspecified, PowerDeviceD0, PowerDeviceD2,
                       PowerDeviceD1, PowerDeviceD0, PowerDeviceD0, PowerDeviceD3, PowerDeviceD0})
        counts.add(state);
    return counts.working == 5 && counts.low == 4 && counts.unavailable == 1 && counts.resumed == 2;
}
} // namespace
int main(int argc, char** argv) {
    const std::string_view mode = argc == 2 ? argv[1] : "";
    if (mode == "--self-test")
        return selfTest() ? 0 : 1;
    if (mode == "--measure")
        return measure();
    std::fputs("Use --self-test or --measure for 30 seconds each without and with the Windows recorder.\n", stderr);
    return 2;
}
