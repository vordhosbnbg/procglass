#pragma once
#include "collect/linux/CollectorProtocol.hpp"
#include "collect/linux/bpf/DrmRow.h"
#include <algorithm>

namespace procglass::collector {
// Only a complete iterator result can narrow the desktop scan. Match by PID
// here as a search hint only. The desktop still owns all lifetime checks.
inline void markDrmClients(std::span<DrmRow> rows, unsigned uid, std::span<ProcessCounters> tasks) {
    if (rows.empty() || rows.back().pid != 0 || !uid)
        return;
    rows = rows.first(rows.size() - 1);
    std::size_t count{};
    for (const auto& row : rows) {
        if (!row.pid || row.pid == UINT32_MAX)
            return;
        if (row.uid == uid)
            rows[count++] = row;
    }
    if (!count)
        return;
    rows = rows.first(count);
    std::ranges::sort(rows, {}, &DrmRow::pid);
    rows = rows.first(std::ranges::unique(rows, {}, &DrmRow::pid).begin() - rows.begin());
    std::size_t matched{};
    for (auto& task : tasks)
        if (std::ranges::binary_search(rows, task.pid, {}, &DrmRow::pid)) {
            task.available |= drmClient;
            ++matched;
        }
    // A client could have started since the process snapshot.
    if (matched != rows.size())
        for (auto& task : tasks)
            task.available &= ~drmClient;
}
} // namespace procglass::collector
