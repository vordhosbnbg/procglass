#pragma once
#include "collect/windows/NativeHandle.hpp"
#include "collect/windows/NvidiaSession.hpp"
#include <array>
#include <expected>

namespace procglass::windows::detail::sampler {
// The desktop creates one local pipe per explicit request. Exchange no paths,
// executable code, driver operations, shared pointers or writable mappings.
constexpr std::uint32_t magic = 0x50474e01; // PGN, protocol 1
struct Request {
    std::uint32_t version{magic}, reserved{};
    std::uint64_t luid{};
    CaptureClock::Origin origin{};
    std::array<char, 104> id{};
};
struct Interval {
    std::int64_t begin{}, end{};
    double execution{}, bandwidth{};
};
struct Packet {
    std::uint32_t version{magic}, count{};
    std::uint64_t luid{}, sequence{};
    std::uint32_t issue{}, reserved{};
    std::array<Interval, 4> rows{};
};
static_assert(sizeof(Request) == 136 && sizeof(Packet) == 160);

class Receiver {
  public:
    Receiver(std::uint64_t luid, Milliseconds earliest) : luid_(luid), last_(earliest) {}
    [[nodiscard]] NvidiaIssue accept(const Packet& packet, Milliseconds now, const PmPublish& publish);

  private:
    std::uint64_t luid_, sequence_{};
    Milliseconds last_;
};

using LaunchResult = std::expected<NativeHandle, NvidiaIssue>;
using Launch = LaunchResult (*)(const wchar_t* executable, const wchar_t* parameters);
[[nodiscard]] LaunchResult elevate(const wchar_t* executable, const wchar_t* parameters);
[[nodiscard]] NvidiaIssue receive(const CaptureClock& clock, PmAdapter adapter, const PmPublish& publish,
                                  Launch launch = elevate);
[[nodiscard]] NvidiaIssue receiveScheduled(const CaptureClock& clock, PmAdapter adapter, const PmPublish& publish);
[[nodiscard]] int serveScheduled();
// Only the dedicated command mode calls this in the application. Tests use
// their own executable and provider, without requesting privilege.
using Provider = decltype(&runNvidiaSession);
[[nodiscard]] int serve(std::string_view parent, std::string_view nonce, Provider provider);
[[nodiscard]] bool isElevated();
} // namespace procglass::windows::detail::sampler
