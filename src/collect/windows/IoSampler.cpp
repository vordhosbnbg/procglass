#include "collect/windows/IoSampler.hpp"
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "collect/windows/NativeHandle.hpp"
#include "collect/windows/PerformanceQuery.hpp"
#include <winsock2.h>
#include <ws2ipdef.h>

#include <cfgmgr32.h>
#include <combaseapi.h>
#include <initguid.h>
#include <iphlpapi.h>
#include <netioapi.h>
#include <setupapi.h>
#include <winioctl.h>
#undef interface

#include <algorithm>
#include <array>
#include <cwchar>
#include <string_view>

namespace procglass::windows {
namespace {
using detail::NativeHandle;
std::string utf8(std::wstring_view text) {
    if (text.empty())
        return {};
    const auto count = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()),
                                           nullptr, 0, nullptr, nullptr);
    if (count <= 0)
        return {};
    std::string result(static_cast<std::size_t>(count), '\0');
    WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), result.data(), count,
                        nullptr, nullptr);
    return result;
}
template <std::size_t Size> std::wstring_view text(const std::array<wchar_t, Size>& value) {
    return {value.data(), static_cast<std::size_t>(std::find(value.begin(), value.end(), L'\0') - value.begin())};
}
NativeHandle openDevice(const wchar_t* path) {
    return detail::ownHandle(
        CreateFileW(path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr));
}
std::optional<DWORD> diskNumber(HANDLE handle) {
    STORAGE_DEVICE_NUMBER number{};
    DWORD bytes{};
    if (!DeviceIoControl(handle, IOCTL_STORAGE_GET_DEVICE_NUMBER, nullptr, 0, &number, sizeof(number), &bytes,
                         nullptr) ||
        bytes < sizeof(number) || number.DeviceType != FILE_DEVICE_DISK)
        return {};
    return number.DeviceNumber;
}
std::optional<DWORD> systemDisk() {
    std::array<wchar_t, MAX_PATH> path{};
    if (!GetWindowsDirectoryW(path.data(), static_cast<UINT>(path.size())) || path[1] != L':')
        return {};
    const wchar_t volume[]{L'\\', L'\\', L'.', L'\\', path[0], L':', L'\0'};
    const auto handle = openDevice(volume);
    if (!handle)
        return {};
    // The first extent selects a physical source; spanned volumes are not summed as one disk.
    struct Extents {
        DWORD count;
        DISK_EXTENT first;
        std::array<DISK_EXTENT, 31> rest;
    } extents{};
    DWORD bytes{};
    if (!DeviceIoControl(handle.get(), IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS, nullptr, 0, &extents, sizeof(extents),
                         &bytes, nullptr) ||
        !extents.count)
        return {};
    return extents.first.DiskNumber;
}
std::optional<DWORD> instanceDisk(std::wstring_view name) {
    DWORD number{};
    unsigned digits{};
    for (const auto digit : name) {
        if (digit == L' ')
            break;
        if (digit < L'0' || digit > L'9' || number > (MAXDWORD - 9) / 10)
            return {};
        number = number * 10 + static_cast<DWORD>(digit - L'0');
        ++digits;
    }
    return digits ? std::optional{number} : std::nullopt;
}
std::optional<std::uint64_t> diskCounter(std::span<const PDH_RAW_COUNTER_ITEM_W> rows, DWORD number) {
    for (const auto& row : rows)
        if (instanceDisk(row.szName) == number && detail::validCounter(row.RawValue.CStatus))
            return static_cast<std::uint64_t>(row.RawValue.FirstValue);
    return {};
}
struct DeviceSet {
    HDEVINFO value{INVALID_HANDLE_VALUE};
    ~DeviceSet() {
        if (value != INVALID_HANDLE_VALUE)
            SetupDiDestroyDeviceInfoList(value);
    }
};
} // namespace

struct IoSampler::State {
    struct Disk {
        NativeHandle handle;
        std::wstring instance, path;
        DEVINST node{};
        DWORD number{};
        std::uint64_t generation{};
        bool present() const {
            ULONG status{}, problem{};
            if (CM_Get_DevNode_Status(&status, &problem, node, 0) != CR_SUCCESS || !(status & DN_STARTED) ||
                (status & DN_HAS_PROBLEM))
                return false;
            std::array<wchar_t, 1024> current{};
            return CM_Get_Device_IDW(node, current.data(), static_cast<ULONG>(current.size()), 0) == CR_SUCCESS &&
                   text(current) == instance;
        }
        bool validate() {
            if (!present()) {
                DEVINST current{};
                if (CM_Locate_DevNodeW(&current, instance.data(), CM_LOCATE_DEVNODE_NORMAL) != CR_SUCCESS)
                    return false;
                node = current;
                if (!present())
                    return false;
                handle = openDevice(path.c_str());
                ++generation;
                if (const auto observed = handle ? diskNumber(handle.get()) : std::nullopt)
                    number = *observed;
                return false; // The current PDH batch predates this rebind.
            }
            auto observed = handle ? diskNumber(handle.get()) : std::nullopt;
            if (!observed) {
                handle = openDevice(path.c_str());
                observed = handle ? diskNumber(handle.get()) : std::nullopt;
                ++generation;
                if (observed)
                    number = *observed;
                return false;
            }
            if (number != *observed)
                ++generation;
            number = *observed;
            return true;
        }
    };
    struct Network {
        GUID guid{};
        NET_LUID luid{};
        bool read(MIB_IF_ROW2& row) {
            row = {};
            row.InterfaceLuid = luid;
            if (GetIfEntry2(&row) != NO_ERROR || !IsEqualGUID(row.InterfaceGuid, guid)) {
                if (ConvertInterfaceGuidToLuid(&guid, &luid) != NO_ERROR)
                    return false;
                row = {};
                row.InterfaceLuid = luid;
                if (GetIfEntry2(&row) != NO_ERROR || !IsEqualGUID(row.InterfaceGuid, guid))
                    return false;
            }
            return row.OperStatus == IfOperStatusUp;
        }
    };
    IoDiscoveryCoverage coverage;
    std::vector<Disk> disks;
    std::vector<Network> networks;
    detail::PerformanceQuery diskQuery;
    std::array<detail::CounterArray, 2> diskCounters;
    detail::CounterArray diskQueue;

    void discoverDisks(DeviceNames& devices) {
        const auto primary = systemDisk();
        const DeviceSet set{
            SetupDiGetClassDevsW(&GUID_DEVINTERFACE_DISK, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE)};
        if (set.value == INVALID_HANDLE_VALUE)
            return;
        struct Discovered {
            Disk disk;
            std::string label, id;
        };
        std::vector<Discovered> discovered;
        discovered.reserve(DeviceNames::maxIoDevices);
        std::array<std::max_align_t, 4096 / sizeof(std::max_align_t)> detailStorage{};
        for (DWORD index = 0;; ++index) {
            SP_DEVICE_INTERFACE_DATA face{};
            face.cbSize = sizeof(face);
            if (!SetupDiEnumDeviceInterfaces(set.value, nullptr, &GUID_DEVINTERFACE_DISK, index, &face))
                break;
            auto* detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(detailStorage.data());
            detail->cbSize = sizeof(*detail);
            SP_DEVINFO_DATA info{};
            info.cbSize = sizeof(info);
            DWORD required{};
            if (!SetupDiGetDeviceInterfaceDetailW(set.value, &face, detail, sizeof(detailStorage), &required, &info)) {
                ++coverage.missedDisks;
                continue;
            }
            auto handle = openDevice(detail->DevicePath);
            const auto number = handle ? diskNumber(handle.get()) : std::nullopt;
            std::array<wchar_t, 1024> instance{};
            if (!number || !SetupDiGetDeviceInstanceIdW(set.value, &info, instance.data(),
                                                        static_cast<DWORD>(instance.size()), nullptr)) {
                ++coverage.missedDisks;
                continue;
            }
            Discovered item;
            auto& disk = item.disk;
            disk.handle = std::move(handle);
            disk.path = detail->DevicePath;
            disk.instance = text(instance);
            disk.node = info.DevInst;
            disk.number = *number;
            const auto stableId = utf8(disk.instance);
            if (stableId.empty()) {
                ++coverage.missedDisks;
                continue;
            }
            item.id = "windows-disk:" + stableId;
            std::array<wchar_t, 512> name{};
            DWORD type{};
            SetupDiGetDeviceRegistryPropertyW(set.value, &info, SPDRP_FRIENDLYNAME, &type,
                                              reinterpret_cast<BYTE*>(name.data()), sizeof(name), nullptr);
            item.label = "Disk " + std::to_string(*number);
            if (!text(name).empty())
                item.label += " (" + utf8(text(name)) + ")";
            if (discovered.size() < DeviceNames::maxIoDevices)
                discovered.push_back(std::move(item));
            else {
                ++coverage.omittedDisks;
                if (number == primary)
                    discovered.back() = std::move(item);
            }
        }
        std::ranges::sort(discovered, {}, [](const Discovered& item) { return item.disk.number; });
        disks.reserve(discovered.size());
        for (auto& item : discovered) {
            if (item.disk.number == primary)
                devices.disk = item.label;
            devices.disks.push_back({std::move(item.label), std::move(item.id), DeviceKind::disk});
            disks.push_back(std::move(item.disk));
        }
        if (devices.disk.empty() && !devices.disks.empty())
            devices.disk = devices.disks.front().name;
        if (!diskQuery.add(L"\\PhysicalDisk(*)\\Disk Read Bytes/sec", diskCounters[0].counter) ||
            !diskQuery.add(L"\\PhysicalDisk(*)\\Disk Write Bytes/sec", diskCounters[1].counter))
            diskQuery.close();
        coverage.diskCountersAvailable = static_cast<bool>(diskQuery);
        diskQuery.add(L"\\PhysicalDisk(*)\\Current Disk Queue Length", diskQueue.counter);
    }
    void discoverNetwork(DeviceNames& devices) {
        MIB_IF_TABLE2* raw{};
        if (GetIfTable2(&raw) != NO_ERROR)
            return;
        const std::unique_ptr<MIB_IF_TABLE2, decltype(&FreeMibTable)> table(raw, FreeMibTable);
        coverage.interfacesDiscovered = true;
        auto rows = std::span(table->Table, table->NumEntries);
        // Prefer useful defaults if a host has more interfaces than the retained limit.
        std::ranges::sort(rows, {}, [](const MIB_IF_ROW2& row) {
            return (row.Type == IF_TYPE_SOFTWARE_LOOPBACK ? 4 : 0) + (row.OperStatus == IfOperStatusUp ? 0 : 2) +
                   (row.InterfaceAndOperStatusFlags.HardwareInterface ? 0 : 1);
        });
        networks.reserve(DeviceNames::maxIoDevices);
        bool primary{};
        for (const auto& row : rows) {
            if (row.Type == IF_TYPE_SOFTWARE_LOOPBACK)
                continue;
            if (networks.size() == DeviceNames::maxIoDevices) {
                ++coverage.omittedInterfaces;
                continue;
            }
            std::array<wchar_t, 40> id{};
            if (!StringFromGUID2(row.InterfaceGuid, id.data(), static_cast<int>(id.size())))
                continue;
            auto label = utf8(row.Alias);
            if (label.empty())
                label = "Interface " + std::to_string(row.InterfaceIndex);
            devices.interfaces.push_back(
                {label, "windows-net:" + utf8(text(id)),
                 row.InterfaceAndOperStatusFlags.HardwareInterface ? DeviceKind::interface : DeviceKind::virtualInterface});
            networks.push_back({row.InterfaceGuid, row.InterfaceLuid});
            if (!primary && row.OperStatus == IfOperStatusUp && row.InterfaceAndOperStatusFlags.HardwareInterface) {
                devices.network = label;
                primary = true;
            }
        }
        if (devices.network.empty() && !devices.interfaces.empty())
            devices.network = devices.interfaces.front().name;
    }
};

IoSampler::IoSampler(DeviceNames& devices) : state_(std::make_unique<State>()) {
    devices.disk.clear();
    devices.network.clear();
    devices.disks.clear();
    devices.interfaces.clear();
    state_->discoverDisks(devices);
    state_->discoverNetwork(devices);
}
IoSampler::~IoSampler() = default;
IoDiscoveryCoverage IoSampler::coverage() const {
    return state_->coverage;
}
std::optional<unsigned> IoSampler::diskNumberAt(std::size_t slot) const {
    if (slot >= state_->disks.size())
        return {};
    return state_->disks[slot].number;
}
void IoSampler::read(const TrackingSources& sources, IoCounters& disks, IoCounters& interfaces) {
    disks.fill({});
    interfaces.fill({});
    if (sources.disks.any() && state_->diskQuery.collect()) {
        const auto input = state_->diskCounters[0].read(), output = state_->diskCounters[1].read();
        std::span<const PDH_RAW_COUNTER_ITEM_W> queues;
        if (state_->diskQueue.counter)
            queues = state_->diskQueue.read().value_or(std::span<const PDH_RAW_COUNTER_ITEM_W>{});
        if (input && output)
            for (std::size_t slot = 0; slot < state_->disks.size(); ++slot) {
                auto& disk = state_->disks[slot];
                if (!sources.disks[slot] || !disk.validate())
                    continue;
                const auto before = disk.number;
                const auto read = diskCounter(*input, before), written = diskCounter(*output, before);
                if (read && written && disk.validate() && disk.number == before) {
                    disks[slot] = DeviceCounters{slot + 1, *read, *written, disk.generation};
                    if (const auto depth = diskCounter(queues, before); depth && *depth <= UINT_MAX)
                        disks[slot]->outstanding = static_cast<unsigned>(*depth);
                }
            }
    }
    for (std::size_t slot = 0; slot < state_->networks.size(); ++slot) {
        if (!sources.interfaces[slot])
            continue;
        MIB_IF_ROW2 row{};
        if (state_->networks[slot].read(row))
            interfaces[slot] = DeviceCounters{row.InterfaceLuid.Value, row.InOctets, row.OutOctets};
    }
}
} // namespace procglass::windows
