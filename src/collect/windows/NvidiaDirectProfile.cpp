#include "collect/windows/NvidiaDirectProfile.hpp"
#include "collect/windows/NativeHandle.hpp"
#include <dpapi.h>
#include <type_traits>

namespace procglass::windows::detail::direct {
namespace {
namespace seed {
#include "WindowsCounterSeed.inc"
}
namespace fs = std::filesystem;

// Keep the operation order independent of the order of the logical SM routes.
// Each enabled physical TPC supplies two SMs and one auxiliary setup block.
class Assembler {
  public:
    Assembler(const topology::Layout& layout, Profile& output) : layout_(layout), output_(output) {}

    bool build() {
        sweep(0);
        credit();
        auto setup = std::span<const Setting>(seed::setup);
        for (auto length : {1u, 1u, 1u, 1u, 4u, 33u, 3u, 1u, 1u, 3u}) {
            if (length > setup.size())
                return false;
            phase(setup.first(length));
            setup = setup.subspan(length);
        }
        sweep(1);
        phase(seed::beforeUnits);
        common(std::span(seed::common).first<5>());
        sweep(2);
        credit();
        phase(seed::beforeCredits);
        sweep(3);
        credit();

        phase(seed::beforeMetrics);
        for (Word half : {0u, 6u})
            graphics(half, [&](Word unit) { metric(seed::smBase, unit, seed::sm); });
        memory([&](Word unit) { metric(seed::dramBase, unit, seed::dram); });
        for (auto row : seed::startStop)
            phase({&row, 1});
        common(std::span(seed::common).subspan<5>());
        phase(seed::cleanup);
        return ok_ && setup.empty() && used_ == output_.operations.size() && count_ == output_.requests.size();
    }

  private:
    void credit() {
        if (count_ == output_.requests.size()) {
            ok_ = false;
            return;
        }
        output_.requests[count_++] = {};
    }

    // Start a fresh request at every phase, every 1,024-operation page
    // within that phase and after 124 entries in a single request.
    void append(Setting row, Word block = 0) {
        if (!ok_ || used_ == output_.operations.size()) {
            ok_ = false;
            return;
        }
        if (position_ % 1024 == 0 || output_.requests[count_ - 1].count == 124) {
            if (count_ == output_.requests.size()) {
                ok_ = false;
                return;
            }
            output_.requests[count_++] = {used_, 0};
        }
        row.offset += block * 512;
        output_.operations[used_++] = row;
        ++output_.requests[count_ - 1].count;
        ++position_;
    }
    void phase(std::span<const Setting> rows) {
        position_ = 0;
        for (auto row : rows)
            append(row);
    }
    void sweep(Word index) {
        position_ = 0;
        const auto row = seed::group[index];
        append(row, seed::groupBases[0]);
        for (Word i = 0; i < topology::maxFbps; ++i)
            append(row, seed::groupBases[1] + i);
        for (Word i = 0; i < topology::maxGpcs; ++i)
            append(row, seed::groupBases[2] + i);
    }
    void graphics(Word shift, auto visit) const {
        for (Word g = 0; g < layout_.tpcs.size(); ++g)
            for (Word t = 0; t < topology::maxTpcs; ++t)
                if (layout_.tpcs[g] & (1u << t))
                    visit(g * 32 + 2 + t + shift);
    }
    void memory(auto visit) const {
        for (Word g = 0; g < layout_.subpartitions.size(); ++g)
            for (Word bit = 0; bit < 2; ++bit)
                if (layout_.subpartitions[g] & (1u << bit))
                    visit(g * 32 + 2 + bit);
    }
    void common(std::span<const Setting> rows) {
        position_ = 0;
        const auto block = [&](Word id) {
            for (auto row : rows)
                append(row, id);
        };
        const auto sm = [&](Word unit) { block(seed::smBase + unit); };
        const auto dram = [&](Word unit) { block(seed::dramBase + unit); };
        for (Word lane : {0u, 1u})
            for (Word g = 0; g < topology::maxGpcs; ++g)
                sm(g * 32 + lane);
        graphics(0, sm);
        for (Word g = 0; g < topology::maxFbps; ++g)
            dram(g * 32);
        for (Word g = 0; g < topology::maxGpcs; ++g)
            for (Word lane : {20u, 21u})
                sm(g * 32 + lane);
        for (Word i = 0; i < 8; ++i)
            block(seed::fixed[i]);
        graphics(6, sm);
        graphics(12, sm);
        for (Word g = 0; g < topology::maxFbps; ++g)
            for (Word lane = 4; lane < 12; ++lane)
                dram(g * 32 + lane);
        block(seed::fixed[8]);
        for (Word g = 0; g < topology::maxFbps; ++g)
            dram(g * 32 + 1);
        memory(dram);
        block(seed::fixed[9]);
        block(seed::fixed[10]);
    }
    void metric(Word base, Word unit, std::span<const Setting> rows) {
        for (size_t i = 0; i < rows.size(); ++i) {
            auto row = rows[i];
            if (i == 26)
                row.value |= unit;
            append(row, base + unit);
        }
    }

    const topology::Layout& layout_;
    Profile& output_;
    Word used_{}, count_{}, position_{};
    bool ok_{true};
};

// Single-entry, per-user cache. Bind DPAPI to the precise supported identity
// and layout, never to a transient LUID. The session checks both again on every open.
constexpr DWORD cacheLimit = 64 * 1024;
static_assert(std::has_unique_object_representations_v<Profile> && std::is_trivially_copyable_v<Profile> &&
              sizeof(Profile) == 49488 && std::has_unique_object_representations_v<topology::Layout>);

std::string cacheKey(const Target& target) {
    std::string key("ProcGlass/GA102/v2/");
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
    return result.approved();
}
} // namespace

bool compatible(const Target& target) {
    return target.driver && target.device && target.uuid.back() == 0 &&
           std::string_view(target.uuid.data()).starts_with("GPU-") && target.bios.front() && target.bios.back() == 0 &&
           target.architecture == 0x170 && target.implementation == 2 && target.smMHz && target.memoryMHz &&
           target.cores == target.layout.smCount * 128 && target.busWidth == 384 &&
           target.layout == topology::expectedLayout;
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
    // NV2080_CTRL_CMD_MC_GET_ARCH_INFO. Ampere includes incompatible
    // implementations. Identify the chip before any layout-specific requests.
    auto chip = topology::query(0x20801701, 16);
    if (!topology::read(device, chip) || chip.payload[0] != 0x170 || chip.payload[1] != 2)
        return false;
    candidate.architecture = chip.payload[0];
    candidate.implementation = chip.payload[1];
    if (!topology::discover(device, candidate.layout) || !compatible(candidate))
        return false;
    target = candidate;
    return true;
}

ProfileSource resolveProfile(const Target& target, const fs::path& path, Profile& result) {
    if (!compatible(target))
        return ProfileSource::rejected;
    if (!path.empty() && restore(target, path, result))
        return ProfileSource::cached;
    if (!Assembler(target.layout, result).build() || !result.approved())
        return ProfileSource::rejected;
    return ProfileSource::generated;
}

bool saveProfile(const Target& target, const fs::path& path, const Profile& profile) {
    if (path.empty() || !compatible(target) || !profile.approved())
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
