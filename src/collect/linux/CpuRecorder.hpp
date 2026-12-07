#pragma once

#include "collect/linux/SystemCpu.hpp"
#include "core/CpuHistory.hpp"

#include <memory>
#include <mutex>
#include <thread>

namespace procglass {

struct CpuSnapshot {
    static constexpr Milliseconds retention = std::chrono::minutes(5);
    CpuHistory history{300};
    Milliseconds end{};
};

// All times are elapsed since capture start. Linux boot time includes suspend.
class CpuCapture {
  public:
    void observe(Milliseconds bootTime, Milliseconds awakeTime, std::optional<CpuCounters> counters);
    [[nodiscard]] const CpuSnapshot& snapshot() const {
        return snapshot_;
    }

  private:
    CpuSnapshot snapshot_;
    Milliseconds lastAwake_{};
    std::optional<CpuCounters> previous_;
};

// The pollable notification coalesces updates. Each reader receives an independent history.
class CpuRecorder {
  public:
    static std::expected<std::unique_ptr<CpuRecorder>, std::string> start();
    ~CpuRecorder();
    CpuRecorder(const CpuRecorder&) = delete;
    CpuRecorder& operator=(const CpuRecorder&) = delete;
    [[nodiscard]] int notificationFd() const {
        return ready_;
    }
    [[nodiscard]] bool readLatest(CpuSnapshot& destination);

  private:
    CpuRecorder() = default;
    void collect();
    int timer_{-1};
    int stop_{-1};
    int ready_{-1};
    std::mutex mutex_;
    CpuCapture capture_;
    bool failed_{};
    std::thread worker_;
};

} // namespace procglass
