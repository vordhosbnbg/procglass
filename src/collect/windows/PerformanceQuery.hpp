#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <pdh.h>
#include <pdhmsg.h>

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <vector>

namespace procglass::windows::detail {
inline bool validCounter(DWORD status) {
    return status == PDH_CSTATUS_VALID_DATA || status == PDH_CSTATUS_NEW_DATA;
}

class PerformanceQuery {
  public:
    PerformanceQuery() {
        if (PdhOpenQueryW(nullptr, 0, &query_) != ERROR_SUCCESS)
            query_ = nullptr;
    }
    ~PerformanceQuery() {
        close();
    }
    PerformanceQuery(const PerformanceQuery&) = delete;
    PerformanceQuery& operator=(const PerformanceQuery&) = delete;
    explicit operator bool() const {
        return query_ != nullptr;
    }
    bool add(const wchar_t* path, PDH_HCOUNTER& counter) {
        return query_ && PdhAddEnglishCounterW(query_, path, 0, &counter) == ERROR_SUCCESS;
    }
    bool collect() const {
        return query_ && PdhCollectQueryData(query_) == ERROR_SUCCESS;
    }
    void close() {
        if (query_)
            PdhCloseQuery(query_);
        query_ = nullptr;
    }

  private:
    PDH_HQUERY query_{};
};

struct CounterArray {
    static constexpr DWORD byteLimit = 1024 * 1024;
    PDH_HCOUNTER counter{};
    std::vector<std::max_align_t> storage;
    // The span and its names borrow storage until the next read. Consume synchronously.
    std::expected<std::span<const PDH_RAW_COUNTER_ITEM_W>, std::uint32_t> read() {
        DWORD count{}, bytes = static_cast<DWORD>(storage.size() * sizeof(std::max_align_t));
        auto status = PdhGetRawCounterArrayW(counter, &bytes, &count, data());
        if (status == static_cast<PDH_STATUS>(PDH_MORE_DATA) && bytes && bytes <= byteLimit) {
            const auto capacity = std::min<DWORD>(std::bit_ceil(bytes), byteLimit);
            storage.resize((capacity + sizeof(std::max_align_t) - 1) / sizeof(std::max_align_t));
            bytes = static_cast<DWORD>(storage.size() * sizeof(std::max_align_t));
            status = PdhGetRawCounterArrayW(counter, &bytes, &count, data());
        }
        if (status != ERROR_SUCCESS)
            return std::unexpected(static_cast<std::uint32_t>(status));
        if (count > storage.size() * sizeof(std::max_align_t) / sizeof(PDH_RAW_COUNTER_ITEM_W))
            return std::unexpected(static_cast<std::uint32_t>(PDH_INVALID_DATA));
        return std::span<const PDH_RAW_COUNTER_ITEM_W>(data(), count);
    }

  private:
    PDH_RAW_COUNTER_ITEM_W* data() {
        return storage.empty() ? nullptr : reinterpret_cast<PDH_RAW_COUNTER_ITEM_W*>(storage.data());
    }
};
} // namespace procglass::windows::detail
