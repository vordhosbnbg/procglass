#include "collect/windows/NvidiaDirectRecords.hpp"
#include "collect/windows/NvidiaSession.hpp"

#include "collect/windows/NvidiaDirectDriver.hpp"
#ifdef PROCGLASS_WINDOWS_GENERATED
#include "collect/windows/NvidiaDirectProfile.hpp"
#endif
#include <chrono>
#include <d3d12.h>
#include <thread>

namespace procglass::windows::detail {
#ifdef PROCGLASS_WINDOWS_GENERATED
bool canGenerateProfile(PmAdapter adapter) {
    direct::Device device;
    direct::Target target;
    return direct::identify(device, adapter.luid, adapter.id, target);
}
#endif
namespace {
// The queue is only a clock source. Submit no GPU work and require the
// frequency used by the qualified profile on the very same adapter.
class DeviceClock {
  public:
    bool open(IDXGIAdapter1* adapter) {
        D3D12_COMMAND_QUEUE_DESC config{};
        UINT64 frequency{};
        LARGE_INTEGER hz{};
        if (FAILED(D3D12CreateDevice(adapter, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device_))) ||
            FAILED(device_->CreateCommandQueue(&config, IID_PPV_ARGS(&queue_))) ||
            FAILED(queue_->GetTimestampFrequency(&frequency)) || frequency != 1'000'000'000 ||
            !QueryPerformanceFrequency(&hz) || hz.QuadPart <= 0 || hz.QuadPart > 10'000'000'000LL)
            return false;
        hz_ = hz.QuadPart;
        return true;
    }

    std::optional<Calibration> read() const {
        LARGE_INTEGER before{}, after{};
        UINT64 gpu{}, cpu{};
        if (!QueryPerformanceCounter(&before) || FAILED(queue_->GetClockCalibration(&gpu, &cpu)) ||
            !QueryPerformanceCounter(&after) || cpu < static_cast<UINT64>(before.QuadPart) ||
            cpu > static_cast<UINT64>(after.QuadPart) || static_cast<UINT64>(after.QuadPart) - cpu > hz_ / 1000)
            return {};
        constexpr auto billion = 1'000'000'000ull;
        return Calibration{gpu, cpu / hz_ * billion + (cpu % hz_ * billion + hz_ / 2) / hz_};
    }

  private:
    direct::ComPtr<ID3D12Device> device_;
    direct::ComPtr<ID3D12CommandQueue> queue_;
    std::uint64_t hz_{};
};
} // namespace

NvidiaIssue runNvidiaSession(const CaptureClock& clock, PmAdapter adapter,
                             [[maybe_unused]] const std::filesystem::path& profileCache, const PmPublish& publish) {
    using namespace std::chrono;
#ifdef PROCGLASS_WINDOWS_GENERATED
    // The writer joins after releasing the lease and before destroying its
    // immutable input. No file I/O or encryption on the sampling path.
    direct::Target target;
    direct::Profile profile;
    std::jthread writer;
#endif
    direct::Device device;
    direct::Stream stream(device);
    direct::Lease lease(device);
    DeviceClock calibration;
#ifdef PROCGLASS_WINDOWS_GENERATED
    if (!direct::identify(device, adapter.luid, adapter.id, target))
        return NvidiaIssue::adapterUnavailable;
    const auto source = direct::resolveProfile(target, profileCache, profile);
    if (source == direct::ProfileSource::rejected)
        return NvidiaIssue::profileRejected;
    bool pending = source == direct::ProfileSource::generated && !profileCache.empty();
    direct::Program program(stream, &profile);
    const auto sources = target.sources();
    const NvidiaPm::Rates rates{target.executionRate(), target.bandwidthRate()};
#else
    if (!adapter.luid || !direct::matchesCard() || !device.open(adapter.luid))
        return NvidiaIssue::adapterUnavailable;
    direct::Program program(stream);
    constexpr auto sources = ga102::referenceSources;
    constexpr auto rates = NvidiaPm::reference;
#endif
    if (!lease.acquire(false, &stream))
        return lease.failure();
    if (!calibration.open(device.adapter()) || !program.prepare() || !publish({}))
        return NvidiaIssue::startupFailed;

    const auto first = calibration.read();
    if (!first)
        return NvidiaIssue::startupFailed;
    DirectDecoder decoder(clock.now(), *first, rates, sources);
    if (!program.start())
        return NvidiaIssue::startupFailed;
    static_assert(sizeof(DirectDecoder::Record) == direct::triggerBytes);
    std::array<unsigned char, 4 * DirectDecoder::maxPackets * sizeof(ga102::Packet)> bytes;
    // Keep clock pairs within one trigger period even with timer jitter.
    // The second poll normally follows a boundary by about 15 ms.
    auto next = steady_clock::now() + 65ms;
    for (;;) {
        std::this_thread::sleep_until(next);
        if (!publish({}))
            break;
        size_t used{};
        if (!stream.drain(bytes, used))
            break;
        const auto pair = calibration.read();
        if (!pair)
            break;
        const auto rows = decoder.drain(clock.now(), *pair, std::span(bytes).first(used));
        if (!rows || (!rows->empty() && !publish(*rows)))
            break;
#ifdef PROCGLASS_WINDOWS_GENERATED
        if (pending && !rows->empty()) {
            pending = false;
            try {
                writer = std::jthread([&] {
                    try {
                        (void)direct::saveProfile(target, profileCache, profile);
                    } catch (const std::exception&) {
                        // Cache persistence is optional. Retry on the next miss.
                    }
                });
            } catch (const std::exception&) {
                // Starting a writer must never end a live session.
            }
        }
#endif
        next += (1 + (steady_clock::now() - next) / 50ms) * 50ms;
    }
    return NvidiaIssue::interrupted;
}
} // namespace procglass::windows::detail
