#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <algorithm>
#include <array>
#include <string>
#include <string_view>

namespace procglass::windows::detail {
// Metadata grows only on discovery, never beyond Limit bytes or through a UTF-8 code point.
template <std::size_t Limit> bool assignUtf8(std::string& target, std::wstring_view source) {
    static_assert(Limit && Limit <= 512);
    auto units = std::min(source.size(), Limit + 1);
    if (units && source[units - 1] >= 0xD800 && source[units - 1] <= 0xDBFF)
        --units;
    std::array<char, 4 * (Limit + 1)> buffer;
    const auto count = units
                           ? WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, source.data(), static_cast<int>(units),
                                                 buffer.data(), static_cast<int>(buffer.size()), nullptr, nullptr)
                           : 0;
    if (count <= 0) {
        target.clear();
        return !source.empty();
    }
    auto bytes = std::min<std::size_t>(static_cast<std::size_t>(count), Limit);
    while (bytes < static_cast<std::size_t>(count) && (static_cast<unsigned char>(buffer[bytes]) & 0xC0) == 0x80)
        --bytes;
    target.assign(buffer.data(), bytes);
    return units != source.size() || bytes != static_cast<std::size_t>(count);
}
} // namespace procglass::windows::detail
