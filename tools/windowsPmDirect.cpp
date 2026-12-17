#include "collect/windows/NvidiaDirectDriver.hpp"
#ifdef PROCGLASS_WINDOWS_GENERATED
#include "collect/windows/NvidiaDirectLayout.hpp"
#endif

#include <charconv>
#include <memory>

using namespace procglass::windows::detail::direct;
using procglass::windows::NvidiaIssue;
namespace {
#ifdef PROCGLASS_DIRECT_PROFILE
constexpr Word sampleBytes = 60 * triggerBytes;

bool collect(Stream& stream, std::span<unsigned char> output, LONGLONG deadline) {
    size_t copied = 0;
    LARGE_INTEGER now{};
    while (copied < output.size()) {
        Sleep(10);
        const auto previous = copied;
        if (!stream.drain(output, copied) || !QueryPerformanceCounter(&now) || now.QuadPart > deadline)
            return false;
        if (previous != copied)
            std::printf("received=%zu qpc=%lld\n", copied, now.QuadPart);
    }
    return true;
}

bool record(Stream& stream, std::span<unsigned char> output, Word seconds, bool overflow) {
    LARGE_INTEGER hz{}, before{}, after{}, end{};
    if (!QueryPerformanceFrequency(&hz))
        return false;
    Program program(stream);
    bool ok = program.prepare();
    if (ok) {
        QueryPerformanceCounter(&before);
        ok = program.start();
        QueryPerformanceCounter(&after);
        if (ok) {
            std::printf("started=%lld qpc_end=%lld qpc_hz=%lld\n", before.QuadPart, after.QuadPart, hz.QuadPart);
            std::fflush(stdout);
            if (overflow) {
                // At 29,760 bytes/s the 4 MiB ring fills after 141 seconds.
                Sleep(145000);
                Word bytes{};
                ok = !stream.available(bytes) && stream.overflowed();
                std::printf("overflow=%d available=%u\n", stream.overflowed(), bytes);
            } else if (seconds)
                ok = collect(stream, output, after.QuadPart + (seconds + 2) * hz.QuadPart);
            else
                Sleep(6020);
        }
        ok &= program.stop();
        QueryPerformanceCounter(&end);
        std::printf("stopped=%lld\n", end.QuadPart);
        if (ok && !seconds && !overflow) {
            size_t copied = 0;
            ok = stream.drain(output, copied) && copied == output.size();
            std::printf("available=%zu expected=%u\n", copied, sampleBytes);
        }
    }
    ok &= program.reset();
    return ok;
}
#endif

struct TestDevice {
    Word fail;
    Word driverStatus{1}, rmStatus{1};
    bool submitted{true};
    std::array<Word, 9> calls{};
    size_t count{};
    bool submit(Request& r) {
        const Word op = r.operation == control ? r.fields[2] : r.operation;
        if (count == calls.size())
            return false;
        calls[count++] = op;
        r.received = 1;
        r.status = 1;
        if (r.operation == control) {
            if (r.fields[1] != 42 || r.bytes != 68 + r.fields[3])
                return false;
            if (op == fail) {
                r.status = driverStatus;
                r.fields[4] = rmStatus;
            }
            if (op == getCredits)
                r.payload[0] = 256;
        } else {
            if (r.fields[1] != profilerClass || r.bytes != 68)
                return false;
            if (op == create)
                r.fields[4] = 42;
            if (op == destroy && r.fields[3] != 42)
                return false;
            if (op == fail)
                r.status = 0xffffffcb;
            r.bytes = headerBytes;
        }
        return op != fail || submitted;
    }
};

bool selfTest() {
    const std::array<unsigned char, 5> ring{1, 2, 3, 4, 5};
    std::array<unsigned char, 5> result{};
    std::array<unsigned char, 6> oversize{};
    if (!copyRing(ring, 0, result) || result != ring || !copyRing(ring, 3, result) ||
        result != std::array<unsigned char, 5>{4, 5, 1, 2, 3} || copyRing(ring, 0, oversize) ||
        copyRing(ring, 5, result) || copyRing({}, 0, result))
        return false;
    constexpr std::array sequence{create,   reserveSm, reserveHw, bindPm, getCredits,
                                  unbindPm, releaseHw, releaseSm, destroy};
    for (size_t fail = 0; fail <= sequence.size(); ++fail) {
        TestDevice fake{fail < sequence.size() ? sequence[fail] : 0};
        Lease lease(fake);
        if (lease.acquire() != (fail > 4) ||
            (fail <= 4 && lease.failure() != (fail == 0 ? NvidiaIssue::accessDenied : NvidiaIssue::startupFailed)) ||
            lease.close() != (fail < 5 || fail == sequence.size()) || !lease.close())
            return false;
        size_t pos = 0;
        for (size_t i = 0; i < sequence.size(); ++i) {
            if (fail < 4 && i > fail && i < sequence.size() - fail)
                continue;
            if (fake.calls[pos++] != sequence[i])
                return false;
        }
        if (pos != fake.count)
            return false;
    }
    const auto rejected = [](TestDevice device, NvidiaIssue expected) {
        Lease lease(device);
        return !lease.acquire() && lease.failure() == expected && lease.close();
    };
    if (!rejected({reserveSm, 0xffffffed, 0x63}, NvidiaIssue::inUse) ||
        !rejected({reserveSm, 0xffffffed, 0x62}, NvidiaIssue::startupFailed) ||
        !rejected({reserveHw, 0xffffffed, 0x63}, NvidiaIssue::startupFailed) ||
        !rejected({.fail = create, .submitted = false}, NvidiaIssue::startupFailed))
        return false;
    TestDevice fake{0};
    {
        Lease partial(fake);
        if (!partial.acquire(true))
            return false;
    }
    return fake.calls == std::array<Word, 9>{create, reserveSm, releaseSm, destroy};
}
} // namespace

int main(int argc, char** argv) {
    const std::string_view mode = argc >= 2 ? argv[1] : "";
    if (argc == 2 && mode == "--self-test")
        return selfTest() ? 0 : 1;
    Word seconds{};
    if (argc == 4 && mode == "--stream") {
        const std::string_view value(argv[3]);
        const auto* end = value.data() + value.size();
        const auto parsed = std::from_chars(value.data(), end, seconds);
        if (parsed.ec != std::errc{} || parsed.ptr != end || seconds < 6 || seconds > 300)
            return 2;
    }
    const bool overflow = argc == 2 && mode == "--overflow";
    const bool capture = overflow || (argc == 3 && mode == "--capture") || seconds != 0;
    if (!capture &&
        (argc != 2 || (mode != "--lease" && mode != "--hold" && mode != "--partial" && mode != "--buffers"))) {
        std::fputs("Use --lease, --hold (5 s), --partial, --buffers, --overflow (145 s), --capture FILE, --stream FILE "
                   "SECONDS or --self-test.\n",
                   stderr);
        return 2;
    }
#ifndef PROCGLASS_DIRECT_PROFILE
    if (capture) {
        std::fputs("This build has no matching local NVIDIA profile.\n", stderr);
        return 2;
    }
#else
    if (capture && !matchesCard()) {
        std::fputs("This profile requires the original board, PCI address and video BIOS.\n", stderr);
        return 2;
    }
    // Streaming includes the initial boundary in addition to the scored intervals.
    const size_t bytes = seconds ? (seconds * 10 + 1) * triggerBytes : sampleBytes;
    std::unique_ptr<unsigned char[]> owner;
    if (capture && !overflow) {
        owner.reset(new (std::nothrow) unsigned char[bytes]);
        if (!owner)
            return 2;
    }
#endif
    Device device(true);
    if (!device.open()) {
        std::fputs("An exact match for the single tested adapter and driver is required.\n", stderr);
        return 2;
    }
#ifdef PROCGLASS_WINDOWS_GENERATED
    if (capture && !topology::matches(device, topology::expectedLayout)) {
        std::fputs("The live GPU layout must match the generated profile.\n", stderr);
        return 2;
    }
#endif
    Stream stream(device);
    Lease lease(device);
    const bool buffers = capture || mode == "--buffers";
    const bool acquired = lease.acquire(mode == "--partial", buffers ? &stream : nullptr);
    std::printf("acquired=%d partial=%d credits=%u\n", acquired, mode == "--partial", lease.credits());
    std::fflush(stdout);
    bool ok = acquired;
    if (ok && mode == "--hold")
        Sleep(5000);
    if (ok && mode == "--buffers") {
        Word available{};
        ok = stream.available(available) && !available;
        std::printf("available=%u expected=0\n", available);
    }
#ifdef PROCGLASS_DIRECT_PROFILE
    if (ok && capture)
        ok = record(stream, {owner.get(), overflow ? 0u : bytes}, seconds, overflow);
#endif
    const bool released = lease.close();
    const bool closed = device.close();
    std::printf("released=%d closed=%d\n", released, closed);
    if (!released || !closed)
        return 3;
#ifdef PROCGLASS_DIRECT_PROFILE
    if (ok && capture && !overflow) {
        std::FILE* file{};
        if (fopen_s(&file, argv[2], "wbx"))
            return 4;
        const auto written = std::fwrite(owner.get(), 1, bytes, file);
        if (std::fclose(file) || written != bytes)
            return 4;
    }
#endif
    return ok ? 0 : 1;
}
