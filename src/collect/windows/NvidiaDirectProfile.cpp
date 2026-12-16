#include "collect/windows/NvidiaDirectProfile.hpp"
#include "collect/windows/NativeHandle.hpp"
#include "collect/windows/NvidiaDirectAssembler.hpp"
#include <dpapi.h>
#include <type_traits>

namespace procglass::windows::detail::direct {
namespace {
namespace fs = std::filesystem;

struct Ga10xModel {
    static constexpr Word groups = topology::maxGpcs;
    using Output = Profile;
    static constexpr auto& fixed = assembly::seed::fixed;
    static constexpr auto& sm = assembly::seed::sm;

    static bool accepts(const topology::Layout& layout, const Profile& profile) {
        return profile.wellFormed() && (layout != topology::expectedLayout || profile.matchesReference());
    }
};
using Assembler = assembly::Assembler<Ga10xModel>;

// Single-entry, per-user cache. Bind DPAPI to the precise supported identity
// and layout, never to a transient LUID. The session checks both again on every open.
constexpr DWORD cacheLimit = 64 * 1024;
static_assert(std::has_unique_object_representations_v<Profile> && std::is_trivially_copyable_v<Profile> &&
              sizeof(Profile) < cacheLimit - 4096 && std::has_unique_object_representations_v<topology::Layout>);

std::string cacheKey(const Target& target) {
    std::string key("ProcGlass/GA10x/v4/");
    // Serialize the fields individually so that neither ABI padding nor a
    // transient OS identifier participates in the key.
    const auto add = [&](const auto& value) {
        static_assert(std::has_unique_object_representations_v<std::remove_cvref_t<decltype(value)>>);
        key.append(reinterpret_cast<const char*>(&value), sizeof(value));
    };
    add(target.driver);
    add(target.uuid);
    add(target.bios);
    add(std::array{target.device, target.subsystem, target.revision, target.bus, target.slot, target.function,
                   target.architecture, target.implementation, target.cores, target.smMHz, target.memoryMHz,
                   target.busWidth});
    add(target.layout);
    return key;
}

bool readManagement(Target& target) {
    using Init = int (*)();
    using Find = int (*)(const char*, void**);
    using Read = int (*)(void*, char*, Word);
    using Number = int (*)(void*, Word*);
    using Clock = int (*)(void*, Word, Word*);
    const auto dll = LoadLibraryExW(L"nvml.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!dll)
        return false;
    const std::unique_ptr<std::remove_pointer_t<HMODULE>, decltype(&FreeLibrary)> module(dll, FreeLibrary);
    const auto init = reinterpret_cast<Init>(GetProcAddress(dll, "nvmlInit_v2"));
    const auto shutdown = reinterpret_cast<Init>(GetProcAddress(dll, "nvmlShutdown"));
    const auto find = reinterpret_cast<Find>(GetProcAddress(dll, "nvmlDeviceGetHandleByPciBusId_v2"));
    const auto uuid = reinterpret_cast<Read>(GetProcAddress(dll, "nvmlDeviceGetUUID"));
    const auto bios = reinterpret_cast<Read>(GetProcAddress(dll, "nvmlDeviceGetVbiosVersion"));
    const auto family = reinterpret_cast<Number>(GetProcAddress(dll, "nvmlDeviceGetArchitecture"));
    const auto cores = reinterpret_cast<Number>(GetProcAddress(dll, "nvmlDeviceGetNumGpuCores"));
    const auto width = reinterpret_cast<Number>(GetProcAddress(dll, "nvmlDeviceGetMemoryBusWidth"));
    const auto maxClock = reinterpret_cast<Clock>(GetProcAddress(dll, "nvmlDeviceGetMaxClockInfo"));
    if (!init || !shutdown || !find || !uuid || !bios || !family || !cores || !width || !maxClock || init())
        return false;
    char address[32]{};
    std::snprintf(address, sizeof(address), "0000:%02x:%02x.%x", target.bus, target.slot, target.function);
    void* gpu{};
    Word architecture{};
    constexpr Word ampere = 7, sm = 1, memory = 2;
    const bool ok = !find(address, &gpu) && gpu && !family(gpu, &architecture) && architecture == ampere &&
                    !uuid(gpu, target.uuid.data(), 95) && !bios(gpu, target.bios.data(), 95) &&
                    !cores(gpu, &target.cores) && !width(gpu, &target.busWidth) && !maxClock(gpu, sm, &target.smMHz) &&
                    !maxClock(gpu, memory, &target.memoryMHz);
    return !shutdown() && ok;
}

bool restore(const Target& target, const fs::path& path, Profile& result) {
    auto file = ownHandle(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr,
                                      OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    LARGE_INTEGER size{};
    if (!file || GetFileType(file.get()) != FILE_TYPE_DISK || !GetFileSizeEx(file.get(), &size) || size.QuadPart <= 0 ||
        size.QuadPart > cacheLimit)
        return false;
    std::array<BYTE, cacheLimit> bytes;
    DWORD read{};
    if (!ReadFile(file.get(), bytes.data(), static_cast<DWORD>(size.QuadPart), &read, nullptr) || read != size.QuadPart)
        return false;

    auto key = cacheKey(target);
    DATA_BLOB entropy{static_cast<DWORD>(key.size()), reinterpret_cast<BYTE*>(key.data())};
    DATA_BLOB encrypted{read, bytes.data()}, plain{};
    if (!CryptUnprotectData(&encrypted, nullptr, &entropy, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &plain))
        return false;
    const std::unique_ptr<void, decltype(&LocalFree)> owner(plain.pbData, LocalFree);
    if (plain.cbData != sizeof(result))
        return false;
    std::memcpy(&result, plain.pbData, sizeof(result));
    return Assembler(target.layout).verify(result);
}
} // namespace

bool compatible(const Target& target) {
    Word partitions{};
    for (auto mask : target.layout.subpartitions)
        partitions += std::popcount(mask);
    return target.driver && target.device && target.uuid.back() == 0 &&
           std::string_view(target.uuid.data()).starts_with("GPU-") && target.bios.front() && target.bios.back() == 0 &&
           topology::supportedChip(target.architecture, target.implementation) && target.smMHz && target.memoryMHz &&
           topology::valid(target.layout) && topology::fits(target.layout, target.implementation) &&
           target.cores == target.layout.smCount * 128 && target.busWidth == 32 * partitions;
}

bool identify(Device& device, std::uint64_t luid, std::string_view adapterId, Target& target) {
    DXGI_ADAPTER_DESC1 desc{};
    LARGE_INTEGER version{};
    D3DKMT_ADAPTERADDRESS pci{};
    if (!device.openSelected(luid, desc, version, pci))
        return false;
    Target candidate{static_cast<std::uint64_t>(version.QuadPart),
                     desc.DeviceId,
                     desc.SubSysId,
                     desc.Revision,
                     pci.BusNumber,
                     pci.DeviceNumber,
                     pci.FunctionNumber};
    if (!readManagement(candidate) || !adapterId.starts_with("nvml:") || adapterId.substr(5) != candidate.uuid.data())
        return false;
    if (!topology::readChip(device, candidate.architecture, candidate.implementation) ||
        !topology::supportedChip(candidate.architecture, candidate.implementation) ||
        !topology::discover(device, candidate.layout, candidate.implementation) || !compatible(candidate))
        return false;
    target = candidate;
    return true;
}

ProfileSource resolveProfile(const Target& target, const fs::path& path, Profile& result) {
    if (!compatible(target))
        return ProfileSource::rejected;
    if (!path.empty() && restore(target, path, result))
        return ProfileSource::cached;
    if (!Assembler(target.layout).generate(result))
        return ProfileSource::rejected;
    return ProfileSource::generated;
}

bool saveProfile(const Target& target, const fs::path& path, const Profile& profile) {
    if (path.empty() || !compatible(target) || !Assembler(target.layout).verify(profile))
        return false;
    auto key = cacheKey(target);
    DATA_BLOB entropy{static_cast<DWORD>(key.size()), reinterpret_cast<BYTE*>(key.data())};
    DATA_BLOB plain{sizeof(profile), reinterpret_cast<BYTE*>(const_cast<Profile*>(&profile))}, encrypted{};
    if (!CryptProtectData(&plain, nullptr, &entropy, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &encrypted))
        return false;
    const std::unique_ptr<void, decltype(&LocalFree)> owner(encrypted.pbData, LocalFree);
    if (!encrypted.cbData || encrypted.cbData > cacheLimit)
        return false;
    std::error_code error;
    fs::create_directories(path.parent_path(), error);
    if (error)
        return false;
    auto tmp = path;
    tmp += L".tmp." + std::to_wstring(GetCurrentProcessId()) + L"." + std::to_wstring(GetTickCount64());
    auto file =
        ownHandle(CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!file)
        return false;
    DWORD written{};
    const bool ready = WriteFile(file.get(), encrypted.pbData, encrypted.cbData, &written, nullptr) &&
                       written == encrypted.cbData && FlushFileBuffers(file.get());
    file.reset();
    if (ready && MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        return true;
    DeleteFileW(tmp.c_str());
    return false;
}
} // namespace procglass::windows::detail::direct
