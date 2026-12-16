#pragma once
#include <algorithm>
#include <array>
#include <condition_variable>
#include <mutex>
#include <span>
#include <thread>
#include <utility>

namespace procglass {
// A producer may submit one batch while the worker is idle. Input and output belong to the mailbox.
template <class Request, class Result, unsigned Limit> class BackgroundReads {
  public:
    static constexpr unsigned batchLimit = Limit;
    explicit BackgroundReads(void (*read)(Request, Result&)) : read_(read), worker_(&BackgroundReads::run, this) {}
    ~BackgroundReads() {
        {
            std::lock_guard lock(mutex_);
            stopping_ = true;
        }
        wake_.notify_one();
        worker_.join();
    }

    [[nodiscard]] bool submit(std::span<const Request> requests) {
        if (requests.empty() || requests.size() > batchLimit)
            return false;
        {
            std::unique_lock lock(mutex_, std::try_to_lock);
            if (!lock || requested_ || completed_)
                return false;
            std::ranges::copy(requests, requests_.begin());
            requested_ = static_cast<unsigned>(requests.size());
        }
        wake_.notify_one();
        return true;
    }

    unsigned receive(std::array<Result, batchLimit>& results) {
        std::unique_lock lock(mutex_, std::try_to_lock);
        if (!lock || !completed_)
            return 0;
        const auto count = completed_;
        for (unsigned i = 0; i < count; ++i)
            std::swap(results_[i], results[i]);
        completed_ = 0;
        return count;
    }

  private:
    void run() {
        std::unique_lock lock(mutex_);
        for (;;) {
            wake_.wait(lock, [&] { return stopping_ || requested_; });
            if (stopping_)
                return;
            const auto count = requested_;
            lock.unlock();
            for (unsigned i = 0; i < count; ++i)
                read_(requests_[i], results_[i]);
            lock.lock();
            completed_ = count;
            requested_ = 0;
        }
    }

    void (*read_)(Request, Result&);
    std::mutex mutex_;
    std::condition_variable wake_;
    std::array<Request, batchLimit> requests_;
    std::array<Result, batchLimit> results_;
    unsigned requested_{}, completed_{};
    bool stopping_{};
    std::thread worker_;
};
} // namespace procglass
