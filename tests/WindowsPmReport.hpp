#pragma once
#include "collect/windows/NvidiaDirectDriver.hpp"
#include <bcrypt.h>
#include <bit>
#include <cstdio>

namespace procglass::windows::detail::direct {
template <class Output> bool report(const Output& output) {
    // Match Python's little-endian triples followed by batch pairs. Include
    // only used entries, never padding, credit arrays or scratch capacity.
    static_assert(std::endian::native == std::endian::little && sizeof(Setting) == 12 && sizeof(Batch) == 8);
    const auto& plan = output.plan;
    const auto settingBytes = plan.used * sizeof(Setting), requests = plan.count * sizeof(Batch);
    std::array<BYTE, sizeof(output.operations) + sizeof(plan.requests)> bytes;
    std::memcpy(bytes.data(), output.operations.data(), settingBytes);
    std::memcpy(bytes.data() + settingBytes, plan.requests.data(), requests);
    std::array<BYTE, 32> digest{};
    if (BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0, bytes.data(), static_cast<ULONG>(settingBytes + requests),
                   digest.data(), static_cast<ULONG>(digest.size())) < 0)
        return false;
    for (auto byte : digest)
        std::printf("%02x", static_cast<unsigned>(byte));
    std::printf(" %u %u %u %u", plan.used, plan.count, plan.install, plan.start);
    for (Word n : plan.graphics)
        std::printf(" %u", n);
    for (Word n : plan.memory)
        std::printf(" %u", n);
    std::puts("");
    return true;
}
} // namespace procglass::windows::detail::direct
