#pragma once
#include "collect/WorkloadValues.hpp"
#include <expected>
#include <memory>

namespace procglass::windows {
namespace detail {
enum class NetworkError { unavailable, denied, failed };
using NetworkResult = std::expected<NetworkCounters, NetworkError>;
[[nodiscard]] NetworkResult decodeNetworkCounters(unsigned build, long status, unsigned length, NetworkCounters data);
[[nodiscard]] NetworkResult readNetworkCounters(void* handle);
} // namespace detail

struct NetworkCoverage {
    unsigned denied{}, missing{}, opened{}, retained{}, reused{}, cachedDenials{};
    unsigned exitedDuringScan{}; // Present in the snapshot, signaled by the network read.
    bool supported{};
};
enum class NetworkHandles { reuse, reopen };
class NetworkScan {
  public:
    static constexpr unsigned handleLimit = 256;
    explicit NetworkScan(NetworkHandles handles = NetworkHandles::reuse);
    ~NetworkScan();
    NetworkScan(const NetworkScan&) = delete;
    NetworkScan& operator=(const NetworkScan&) = delete;
    // Both input and output are ordered by lifetime. Only measured counters
    // appear in the borrowed output. Call with an empty scan to release handles.
    [[nodiscard]] std::span<const NetworkTotal> read(std::span<const ProcessObservation> processes, Milliseconds now);
    // Separately ordered post-exit observations from previously retained
    // handles. Borrowed until the next read. Never use as a live baseline.
    [[nodiscard]] std::span<const NetworkTotal> exits() const;
    [[nodiscard]] NetworkCoverage coverage() const;

  private:
    struct State;
    std::unique_ptr<State> state_;
};
} // namespace procglass::windows
