#include "collect/linux/ProcessScan.hpp"
#include "collect/linux/ProcFiles.hpp"
#include <array>
#include <dirent.h>
#include <limits>
#include <sys/stat.h>

namespace procglass {
std::optional<ProcessStat> parseProcessStat(std::string_view row) {
    const auto pid = proc::number<std::uint32_t>(proc::field(row));
    const auto first = row.find_first_not_of(" \t");
    const auto last = row.rfind(')');
    if (!pid || !*pid || first == row.npos || row[first] != '(' || last == row.npos || last <= first)
        return {};
    ProcessStat result;
    result.key.pid = *pid;
    result.command = row.substr(first + 1, last - first - 1);
    row.remove_prefix(last + 1);
    if (proc::field(row).size() != 1)
        return {};
    const auto parent = proc::number<std::uint32_t>(proc::field(row));
    const auto group = proc::number<std::uint32_t>(proc::field(row));
    const auto session = proc::number<std::uint32_t>(proc::field(row));
    const auto tty = proc::number<std::int64_t>(proc::field(row));
    if (!parent || !group || !session || !tty)
        return {};
    result.parent = *parent;
    result.group = *group;
    result.session = *session;
    result.terminal = *tty;
    for (int i = 8; i < 14; ++i)
        proc::field(row);
    const auto user = proc::number<std::uint64_t>(proc::field(row));
    const auto system = proc::number<std::uint64_t>(proc::field(row));
    for (int i = 16; i < 22; ++i)
        proc::field(row);
    const auto started = proc::number<std::uint64_t>(proc::field(row));
    proc::field(row);
    const auto resident = proc::number<std::int64_t>(proc::field(row));
    if (!user || !system || !started || !resident || *system > std::numeric_limits<std::uint64_t>::max() - *user)
        return {};
    result.cpuTicks = *user + *system;
    result.key.started = *started;
    result.residentPages = *resident;
    return result;
}
std::optional<ProcessIo> parseProcessIo(std::string_view rows) {
    std::optional<std::uint64_t> reads, writes;
    while (!rows.empty()) {
        const auto name = proc::field(rows);
        const auto value = proc::field(rows);
        if (name == "read_bytes:")
            reads = proc::number<std::uint64_t>(value);
        else if (name == "write_bytes:")
            writes = proc::number<std::uint64_t>(value);
    }
    if (!reads || !writes)
        return {};
    return ProcessIo{*reads, *writes};
}
static std::optional<std::uint64_t> processSwap(std::string_view status) {
    while (!status.empty()) {
        const auto end = status.find('\n');
        auto line = status.substr(0, end);
        if (line.starts_with("VmSwap:")) {
            line.remove_prefix(7);
            const auto kib = proc::number<std::uint64_t>(proc::field(line));
            if (kib && *kib <= std::numeric_limits<std::uint64_t>::max() / 1024 && proc::field(line) == "kB")
                return *kib * 1024;
            return {};
        }
        status.remove_prefix(end == status.npos ? status.size() : end + 1);
    }
    return {};
}
std::string_view unifiedCgroup(std::string_view rows) {
    while (!rows.empty()) {
        const auto n = rows.find('\n');
        const auto line = rows.substr(0, n);
        if (line.starts_with("0::/"))
            return line.substr(3);
        rows.remove_prefix(n == rows.npos ? rows.size() : n + 1);
    }
    return {};
}

namespace {
std::optional<ProcessStat> readTaskStat(int task, std::span<char> scratch) {
    const auto text = proc::readFile(task, "stat", scratch);
    return text && !text->clipped ? parseProcessStat(text->text) : std::nullopt;
}
void readInvocation(int task, const ProcessStat& stat, std::span<char> scratch, ProcessObservation& out,
                    bool readMembership) {
    out.parent = stat.parent;
    out.group = stat.group;
    out.session = stat.session;
    out.terminal = stat.terminal;
    out.command.assign(stat.command.substr(0, 63));
    out.cgroup.clear();
    if (readMembership) {
        const auto group = proc::readFile(task, "cgroup", scratch.first(1025));
        if (group && !group->clipped)
            out.cgroup = unifiedCgroup(group->text);
    }
    constexpr size_t exeLimit = 512;
    const auto len = readlinkat(task, "exe", scratch.data(), exeLimit + 1);
    out.executableClipped = len > static_cast<ssize_t>(exeLimit);
    out.executable.assign(scratch.data(), len < 0 ? 0 : std::min(static_cast<size_t>(len), exeLimit));
    const auto cmd = proc::readFile(task, "cmdline", scratch.first(385));
    out.arguments = cmd ? cmd->text : std::string_view{};
    out.argumentsClipped = cmd && cmd->clipped;
}
} // namespace

bool readProcessInvocation(ProcessKey key, bool readMembership, ProcessObservation& target, const char* procRoot) {
    target.key = key;
    target.invocationObserved.reset();
    target.io.reset();
    std::array<char, 11> pid{};
    std::to_chars(pid.data(), pid.data() + pid.size() - 1, key.pid);
    const int root = open(procRoot, O_PATH | O_DIRECTORY | O_CLOEXEC);
    if (root < 0)
        return false;
    const int task = openat(root, pid.data(), O_PATH | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    close(root);
    if (task < 0)
        return false;
    std::array<char, 4097> scratch;
    const auto first = readTaskStat(task, scratch);
    if (!first || first->key != key) {
        close(task);
        return false;
    }
    struct stat before{}, after{};
    const bool executableBefore = fstatat(task, "exe", &before, 0) == 0;
    readInvocation(task, *first, scratch, target, readMembership);
    const bool executableAfter = fstatat(task, "exe", &after, 0) == 0;
    const auto last = readTaskStat(task, scratch);
    close(task);
    return last && last->key == key && last->command.substr(0, 63) == target.command &&
           executableBefore == executableAfter &&
           (!executableAfter || (before.st_dev == after.st_dev && before.st_ino == after.st_ino));
}

ProcessScan::ProcessScan(const char* root) : root_(root), pageSize_(sysconf(_SC_PAGESIZE)) {
    slots_.reserve(limit);
}
bool ProcessScan::sample(ProcessRead read) {
    used_ = 0;
    coverage_ = {};
    DIR* dir = opendir(root_.c_str());
    if (!dir)
        return false;
    std::array<char, 4097> scratch;
    bool complete = true;
    for (;;) {
        errno = 0;
        const auto* entry = readdir(dir);
        if (!entry) {
            complete = errno == 0;
            break;
        }
        auto pid = proc::number<std::uint32_t>(entry->d_name);
        if (!pid || !*pid)
            continue;
        ++coverage_.discovered;
        if (used_ == limit) {
            ++coverage_.overflow;
            continue;
        }
        // Holding this directory fd prevents a later file lookup from referring to a reused PID.
        const int task = openat(dirfd(dir), entry->d_name, O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
        if (task < 0) {
            ++coverage_.missed;
            continue;
        }
        const auto stat = readTaskStat(task, scratch);
        if (!stat || stat->key.pid != *pid) {
            ++coverage_.missed;
            close(task);
            continue;
        }
        if (used_ == slots_.size())
            slots_.emplace_back();
        auto& dst = slots_[used_++];
        if (read == ProcessRead::cpuOnly)
            dst = {};
        dst.key = stat->key;
        dst.cpuTicks = stat->cpuTicks;
        if (read == ProcessRead::cpuOnly) {
            close(task);
            continue;
        }
        readInvocation(task, *stat, scratch, dst, true);
        if (dst.cgroup.empty())
            ++coverage_.missingGroup;
        dst.residentBytes.reset();
        if (stat->residentPages >= 0 && pageSize_ > 0 &&
            static_cast<std::uint64_t>(stat->residentPages) <= std::numeric_limits<std::uint64_t>::max() / pageSize_)
            dst.residentBytes = static_cast<std::uint64_t>(stat->residentPages) * pageSize_;
        const auto status = proc::readFile(task, "status", scratch);
        dst.swapBytes = status ? processSwap(status->text) : std::nullopt;
        const auto io = proc::readFile(task, "io", std::span(scratch).first(513));
        dst.io = io && !io->clipped ? parseProcessIo(io->text) : std::nullopt;
        if (!dst.io)
            ++coverage_.missingIo;
        close(task);
    }
    closedir(dir);
    return complete;
}
} // namespace procglass
