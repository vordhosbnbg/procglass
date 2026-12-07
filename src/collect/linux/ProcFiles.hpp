#pragma once
#include <algorithm>
#include <cerrno>
#include <charconv>
#include <fcntl.h>
#include <optional>
#include <span>
#include <string_view>
#include <unistd.h>

namespace procglass::proc {
inline std::string_view field(std::string_view& text) {
    constexpr std::string_view space = " \t\r\n";
    text.remove_prefix(std::min(text.find_first_not_of(space), text.size()));
    const auto n = std::min(text.find_first_of(space), text.size());
    const auto part = text.substr(0, n);
    text.remove_prefix(n);
    return part;
}
template <class T> std::optional<T> number(std::string_view part) {
    T value{};
    if (part.empty())
        return {};
    const auto [end, error] = std::from_chars(part.data(), part.data() + part.size(), value);
    if (error != std::errc{} || end != part.data() + part.size())
        return {};
    return value;
}
struct FileText {
    std::string_view text;
    bool clipped{};
};
// One spare byte distinguishes an exact fit from truncated metadata.
inline std::optional<FileText> readFile(int directory, const char* name, std::span<char> scratch) {
    if (scratch.empty())
        return {};
    const int fd = openat(directory, name, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return {};
    size_t used = 0;
    while (used < scratch.size()) {
        const auto n = read(fd, scratch.data() + used, scratch.size() - used);
        if (n < 0 && errno == EINTR)
            continue;
        if (n < 0) {
            close(fd);
            return {};
        }
        if (n == 0)
            break;
        used += static_cast<size_t>(n);
    }
    close(fd);
    return FileText{std::string_view(scratch.data(), std::min(used, scratch.size() - 1)), used == scratch.size()};
}
} // namespace procglass::proc
