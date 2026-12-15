#pragma once
#include "windowsTraceWorker.hpp"

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <objbase.h>
#include <optional>
#include <string>
#include <string_view>
#include <winioctl.h>

namespace procglass::windows::probe {
struct VolumeBinding {
    DWORD disk{}, serial{}, cluster{};
    std::uint64_t volumeOffset{}, volumeBytes{};
    bool operator==(const VolumeBinding&) const = default;
};

inline bool validDrive(char letter) {
    return letter >= 'A' && letter <= 'Z';
}

// Restrict the fixture to local NTFS volumes with a single physical extent.
// This handle cannot read or write sectors.
inline std::optional<VolumeBinding> binding(char letter) {
    if (!validDrive(letter))
        return {};
    wchar_t root[] = L"A:\\";
    root[0] = letter;
    wchar_t device[] = L"\\\\.\\A:";
    device[4] = letter;
    wchar_t fs[32]{};
    DWORD serial{}, sectors{}, bytes{}, freeClusters{}, clusters{};
    ULARGE_INTEGER available{};
    if (GetDriveTypeW(root) != DRIVE_FIXED ||
        !GetVolumeInformationW(root, nullptr, 0, &serial, nullptr, nullptr, fs, 32) ||
        std::wstring_view(fs) != L"NTFS" || !GetDiskFreeSpaceW(root, &sectors, &bytes, &freeClusters, &clusters) ||
        !bytes || !sectors || bytes > 65536 || 65536 % bytes || sectors > 65536 / bytes ||
        !GetDiskFreeSpaceExW(root, &available, nullptr, nullptr) || available.QuadPart < (1ULL << 30))
        return {};
    auto volume = detail::ownHandle(
        CreateFileW(device, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr));
    VOLUME_DISK_EXTENTS extents{};
    DWORD count{};
    if (!volume ||
        !DeviceIoControl(volume.get(), IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS, nullptr, 0, &extents, sizeof(extents),
                         &count, nullptr) ||
        count < sizeof(extents) || extents.NumberOfDiskExtents != 1)
        return {};
    const auto& extent = extents.Extents[0];
    if (extent.StartingOffset.QuadPart < 0 || extent.ExtentLength.QuadPart <= 0)
        return {};
    return VolumeBinding{extent.DiskNumber, serial, bytes * sectors,
                         static_cast<std::uint64_t>(extent.StartingOffset.QuadPart),
                         static_cast<std::uint64_t>(extent.ExtentLength.QuadPart)};
}

struct FileRange {
    std::uint64_t begin{}, end{};
    bool operator==(const FileRange&) const = default;
};
struct Layout {
    std::array<FileRange, 128> ranges{};
    unsigned count{};
    bool operator==(const Layout&) const = default;
};
inline bool locate(HANDLE file, const VolumeBinding& device, unsigned length, Layout& layout) {
    struct Extent {
        LARGE_INTEGER next, lcn;
    };
    struct Mapping {
        DWORD count;
        LARGE_INTEGER start;
        std::array<Extent, 128> extents;
    } result{};
    static_assert(offsetof(Mapping, extents) == offsetof(RETRIEVAL_POINTERS_BUFFER, Extents));
    STARTING_VCN_INPUT_BUFFER input{};
    DWORD returned{};
    if (!DeviceIoControl(file, FSCTL_GET_RETRIEVAL_POINTERS, &input, sizeof(input), &result, sizeof(result), &returned,
                         nullptr) ||
        result.start.QuadPart || !result.count || result.count > result.extents.size() ||
        returned < offsetof(Mapping, extents) + result.count * sizeof(Extent))
        return false;
    const auto limit = device.volumeOffset + device.volumeBytes;
    LONGLONG previous{};
    for (unsigned i = 0; i < result.count; ++i) {
        const auto next = std::min<LONGLONG>(result.extents[i].next.QuadPart, length / device.cluster);
        const auto lcn = result.extents[i].lcn.QuadPart;
        if (next <= previous || lcn < 0 ||
            static_cast<std::uint64_t>(lcn) >= (limit - device.volumeOffset) / device.cluster)
            return false;
        const auto begin = device.volumeOffset + static_cast<std::uint64_t>(lcn) * device.cluster;
        const auto bytes = static_cast<std::uint64_t>(next - previous) * device.cluster;
        if (bytes > limit - begin)
            return false;
        layout.ranges[i] = {begin, begin + bytes};
        previous = next;
        layout.count = i + 1;
        if (previous == length / device.cluster)
            break;
    }
    return previous == length / device.cluster;
}

// An unnamed mapping is inherited only by the controlled child. No paths,
// offsets or IDs are serialized to the aggregate report.
struct DiskReference {
    VolumeBinding device;
    Layout layout;
    LONGLONG writeBegin{}, writeEnd{}, readBegin{}, readEnd{}, flushEnd{};
    unsigned stage{};
    bool waitBefore{}, waitAfter{};
    volatile LONG ready{}, run{}, done{}, release{};
};
struct Unmap {
    void operator()(DiskReference* p) const {
        UnmapViewOfFile(p);
    }
};
using ReferenceView = std::unique_ptr<DiskReference, Unmap>;
inline ReferenceView mapReference(HANDLE mapping) {
    return ReferenceView(
        static_cast<DiskReference*>(MapViewOfFile(mapping, FILE_MAP_WRITE, 0, 0, sizeof(DiskReference))));
}
constexpr unsigned blockBytes = 65536;
constexpr unsigned smallBytes = 4 * 1024 * 1024, largeBytes = 8 * 1024 * 1024;
struct FreePages {
    void operator()(unsigned char* p) const {
        VirtualFree(p, 0, MEM_RELEASE);
    }
};

inline bool exerciseFile(DiskReference& ref, char letter, unsigned length, bool cached) {
    ref.stage = 1;
    const auto target = binding(letter);
    if (!target || *target != ref.device || (length != smallBytes && length != largeBytes))
        return false;
    GUID guid{};
    wchar_t text[40]{};
    if (FAILED(CoCreateGuid(&guid)) || !StringFromGUID2(guid, text, 40))
        return false;
    std::wstring name = L"A:\\ProcGlass-";
    name[0] = letter;
    name += text;
    name += L".tmp";
    ref.stage = 2;
    const auto flags = FILE_FLAG_DELETE_ON_CLOSE | (cached ? 0u : (FILE_FLAG_NO_BUFFERING | FILE_FLAG_WRITE_THROUGH));
    auto file = detail::ownHandle(
        CreateFileW(name.c_str(), GENERIC_READ | GENERIC_WRITE | DELETE, 0, nullptr, CREATE_NEW, flags, nullptr));
    if (!file)
        return false;
    std::unique_ptr<unsigned char, FreePages> pages(
        static_cast<unsigned char*>(VirtualAlloc(nullptr, 2 * blockBytes, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE)));
    if (!pages)
        return false;
    auto* data = pages.get();
    auto* check = data + blockBytes;
    for (unsigned i = 0; i < blockBytes; ++i)
        data[i] = static_cast<unsigned char>(i * 31u + i / 53u);
    ref.stage = 3;
    ref.writeBegin = ticks();
    for (unsigned offset = 0; offset < length; offset += blockBytes) {
        DWORD done{};
        std::memcpy(data, &offset, sizeof(offset));
        if (!WriteFile(file.get(), data, blockBytes, &done, nullptr) || done != blockBytes)
            return false;
    }
    ref.writeEnd = ticks();
    ref.stage = 4;
    if (!locate(file.get(), *target, length, ref.layout) || !SetFilePointerEx(file.get(), {}, nullptr, FILE_BEGIN))
        return false;
    ref.stage = 5;
    ref.readBegin = ticks();
    for (unsigned offset = 0; offset < length; offset += blockBytes) {
        DWORD done{};
        std::memcpy(data, &offset, sizeof(offset));
        if (!ReadFile(file.get(), check, blockBytes, &done, nullptr) || done != blockBytes ||
            std::memcmp(data, check, blockBytes))
            return false;
    }
    ref.readEnd = ticks();
    ref.stage = 6;
    if (!FlushFileBuffers(file.get()))
        return false;
    ref.flushEnd = ticks();
    Layout finalLayout;
    if (!locate(file.get(), *target, length, finalLayout) || ref.layout != finalLayout || binding(letter) != target)
        return false;
    file.reset();
    ref.stage = 7;
    return GetFileAttributesW(name.c_str()) == INVALID_FILE_ATTRIBUTES && GetLastError() == ERROR_FILE_NOT_FOUND;
}

// The controller can be interrupted while a child is waiting for either
// recording edge. Never keep a child waiting indefinitely if the parent exits.
inline bool waitSignal(volatile LONG& signal, DWORD maxMs) {
    const auto deadline = GetTickCount64() + maxMs;
    do {
        const auto value = InterlockedCompareExchange(&signal, 0, 0);
        if (value)
            return value == 1;
        Sleep(10);
    } while (GetTickCount64() < deadline);
    return false;
}

inline int diskChild(std::string_view options, std::string_view number) {
    std::uintptr_t handle{};
    const auto parsed = std::from_chars(number.data(), number.data() + number.size(), handle);
    if (parsed.ec != std::errc{} || parsed.ptr != number.data() + number.size() || !handle || options.size() != 3 ||
        !validDrive(options[0]) || (options[1] != 'S' && options[1] != 'L') || (options[2] != 'C' && options[2] != 'D'))
        return 2;
    const auto view = mapReference(reinterpret_cast<HANDLE>(handle));
    if (!view)
        return 1;
    InterlockedExchange(&view->ready, 1);
    if (view->waitBefore && !waitSignal(view->run, 15000))
        return 1;
    if (!exerciseFile(*view, options[0], options[1] == 'S' ? smallBytes : largeBytes, options[2] == 'C'))
        return 1;
    InterlockedExchange(&view->done, 1);
    return !view->waitAfter || waitSignal(view->release, 15000) ? 0 : 1;
}
struct DiskWorker {
    Worker child;
    detail::NativeHandle mapping;
    ReferenceView reference;
    unsigned expected{};
    char drive{};
    ~DiskWorker() {
        if (reference && child.identity.pid && !child.after) {
            InterlockedExchange(&reference->run, -1);
            InterlockedExchange(&reference->release, -1);
            child.poll(2000);
        }
    }
    bool start(char letter, VolumeBinding target, unsigned length, bool cached, bool before = false,
               bool after = false) {
        SECURITY_ATTRIBUTES security{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
        mapping = detail::ownHandle(
            CreateFileMappingW(INVALID_HANDLE_VALUE, &security, PAGE_READWRITE, 0, sizeof(DiskReference), nullptr));
        if (!mapping)
            return false;
        reference = mapReference(mapping.get());
        if (!reference)
            return false;
        std::construct_at(reference.get());
        reference->device = target;
        reference->waitBefore = before;
        reference->waitAfter = after;
        expected = length;
        drive = letter;
        wchar_t args[128]{};
        if (swprintf_s(args, L"procglass_windows_trace_probe.exe --disk-worker %lc%lc%lc %llu", wint_t(letter),
                       wint_t(length == smallBytes ? L'S' : L'L'), wint_t(cached ? L'C' : L'D'),
                       static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>(mapping.get()))) < 0)
            return false;
        return child.start(args, mapping.get()) == ERROR_SUCCESS && (!before || waitSignal(reference->ready, 3000));
    }
    bool finish() {
        if (!reference)
            return false;
        if (reference->waitAfter) {
            child.poll();
            if (child.after || !InterlockedCompareExchange(&reference->done, 0, 0))
                return false;
            InterlockedExchange(&reference->release, 1);
        }
        child.poll(3000);
        return child.valid();
    }
};
} // namespace procglass::windows::probe
