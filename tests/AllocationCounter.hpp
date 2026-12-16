#pragma once
#include <cstdlib>
#include <new>

// Include once per test executable. Ignore background work on library threads.
namespace {
thread_local unsigned allocations{};
thread_local bool counting{};
} // namespace
void* operator new(std::size_t n) {
    allocations += counting;
    if (auto* p = std::malloc(n ? n : 1))
        return p;
    throw std::bad_alloc();
}
void* operator new[](std::size_t n) {
    return ::operator new(n);
}
void operator delete(void* p) noexcept {
    std::free(p);
}
void operator delete[](void* p) noexcept {
    ::operator delete(p);
}
void operator delete(void* p, std::size_t) noexcept {
    ::operator delete(p);
}
void operator delete[](void* p, std::size_t) noexcept {
    ::operator delete(p);
}
