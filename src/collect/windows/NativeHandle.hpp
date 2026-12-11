#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <memory>
#include <windows.h>

namespace procglass::windows::detail {
struct CloseNativeHandle {
    void operator()(void* value) const noexcept {
        if (value && value != INVALID_HANDLE_VALUE)
            CloseHandle(value);
    }
};
using NativeHandle = std::unique_ptr<void, CloseNativeHandle>;
inline NativeHandle ownHandle(HANDLE value) {
    return NativeHandle(value == INVALID_HANDLE_VALUE ? nullptr : value);
}
} // namespace procglass::windows::detail
