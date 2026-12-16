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

std::string cacheKey() {
    std::string key("ProcGlass/GA102/v1/");
    key += expectedGpu;
    key += qualifiedBios;
    key += qualifiedPci;
    key.append(reinterpret_cast<const char*>(&qualifiedDriver), sizeof(qualifiedDriver));
    key.append(reinterpret_cast<const char*>(&topology::expectedLayout), sizeof(topology::Layout));
    return key;
}

bool restore(const fs::path& path, Profile& result) {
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

    auto key = cacheKey();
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

ProfileSource resolveProfile(const topology::Layout& layout, const fs::path& path, Profile& result) {
    if (layout != topology::expectedLayout)
        return ProfileSource::rejected;
    if (!path.empty() && restore(path, result))
        return ProfileSource::cached;
    if (!Assembler(layout, result).build() || !result.approved())
        return ProfileSource::rejected;
    return ProfileSource::generated;
}

bool saveProfile(const fs::path& path, const Profile& profile) {
    if (path.empty() || !profile.approved())
        return false;
    auto key = cacheKey();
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
