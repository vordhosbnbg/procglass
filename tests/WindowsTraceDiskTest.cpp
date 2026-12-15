#include "collect/windows/DiskEventDecoder.hpp"

#include <array>
#include <cstdio>

namespace {
using namespace procglass::windows;
bool decoding() {
    for (bool wide : {false, true}) {
        for (UCHAR opcode = 10; opcode <= 13; ++opcode) {
            EVENT_RECORD record{};
            auto& header = record.EventHeader;
            header.ProviderId = diskProvider;
            header.EventDescriptor.Opcode = opcode;
            header.EventDescriptor.Version = 3;
            header.Flags =
                static_cast<USHORT>(EVENT_HEADER_FLAG_CLASSIC_HEADER |
                                    (wide ? EVENT_HEADER_FLAG_64_BIT_HEADER : EVENT_HEADER_FLAG_32_BIT_HEADER));
            header.ThreadId = 99;
            header.TimeStamp.QuadPart = 123;
            std::array<DWORD, 13> payload{4, 0, 4096, 0, 1, 2, 0xabcd, 0x1234, 0x5678, 0x4321, 10, 0, 17};
            const bool start = opcode >= 12;
            if (start)
                payload = wide ? std::array<DWORD, 13>{0x5678, 0x4321, 17} : std::array<DWORD, 13>{0x5678, 17};
            else if (!wide) {
                payload[7] = 0x5678;
                payload[10] = 17;
            }
            record.UserData = payload.data();
            record.UserDataLength = static_cast<USHORT>(start ? (wide ? 12 : 8) : (wide ? 52 : 44));
            DiskEvent event;
            if (decodeDisk(record, event) != DiskDecode::decoded || event.tid != 17 || event.start != start ||
                event.stamp != 123 || event.write != bool(opcode % 2) ||
                event.request != (wide ? 0x432100005678ULL : 0x5678ULL) || event.disk != (start ? 0u : 4u) ||
                event.offset != (start ? 0ULL : 0x200000001ULL) || event.bytes != (start ? 0u : 4096u))
                return false;
            --record.UserDataLength;
            if (decodeDisk(record, event) != DiskDecode::unsupported)
                return false;
            ++record.UserDataLength;
            header.EventDescriptor.Version = 2;
            if (decodeDisk(record, event) != DiskDecode::unsupported)
                return false;
            header.EventDescriptor.Version = 3;
            header.Flags |= EVENT_HEADER_FLAG_32_BIT_HEADER | EVENT_HEADER_FLAG_64_BIT_HEADER;
            if (decodeDisk(record, event) != DiskDecode::unsupported)
                return false;
            header.EventDescriptor.Opcode = 15;
            if (decodeDisk(record, event) != DiskDecode::other)
                return false;
        }
    }
    return true;
}
bool generations(TraceDiskIo& trace) {
    trace.reset(10, 110);
    trace.record({10, 5, 0, true});
    trace.record({12, 5, 8, true});
    trace.record({30, 5, 8, false});
    trace.record({31, 5, 0, false});
    trace.record({32, 6, 0, true});
    trace.record({33, 6, 8, true});
    trace.record({90, 6, 8, false});
    trace.record({91, 6, 0, false});
    trace.disk({70, 42, 100, 8, 2, 8192, true, false});
    trace.disk({15, 42, 0, 8, 0, 0, false, true});
    trace.disk({45, 42, 200, 8, 1, 4096, false, false}); // completed after TID reuse
    trace.disk({55, 42, 0, 8, 0, 0, true, true});        // IRP reused
    trace.disk({9, 50, 0, 8, 0, 0, true, true});
    trace.disk({80, 50, 0, 8, 1, 512, true, false});
    trace.disk({110, 0, 0, 9, 1, 512, true, false});
    if (!trace.transfers().empty() || trace.finish() != TraceFailure::none || trace.transfers().size() != 3)
        return false;
    const auto all = trace.transfers();
    if (all[0].join != DiskJoin::attributed || all[0].pid != 5 || all[0].processStart != 10 || all[0].issued != 15 ||
        all[0].completed != 45 || all[0].write || all[0].disk != 1 || all[0].bytes != 4096 ||
        all[1].join != DiskJoin::attributed || all[1].pid != 6 || all[1].processStart != 32 || !all[1].write ||
        all[1].disk != 2 || all[1].bytes != 8192 || all[2].join != DiskJoin::missingStart || all[2].pid)
        return false;
    trace.invalidate(TraceFailure::unlocatedLoss);
    return trace.finish() == TraceFailure::unlocatedLoss && trace.transfers().empty() &&
           trace.lifetimes().lifetimes().empty();
}
bool uncertainty(TraceDiskIo& trace) {
    trace.reset(0, 100);
    trace.disk({1, 1, 0, 11, 0, 0, false, true});
    trace.disk({2, 1, 0, 11, 0, 1, true, false});
    trace.disk({3, 2, 0, 11, 0, 0, true, true});
    trace.disk({4, 2, 0, 12, 0, 1, true, false});
    trace.disk({5, 3, 0, 11, 0, 0, true, true});
    trace.disk({6, 3, 0, 11, 0, 0, true, true});
    trace.disk({7, 3, 0, 11, 0, 1, true, false});
    trace.disk({8, 4, 0, 11, 0, 0, true, true});
    trace.disk({8, 4, 0, 11, 0, 1, true, false});
    trace.disk({9, 5, 0, 11, 0, 0, true, true});
    trace.disk({10, 5, 0, 11, 0, 1, true, false});
    trace.disk({11, 6, 0, 0, 0, 0, true, true});
    trace.disk({12, 6, 0, 0, 0, 1, true, false});
    trace.disk({13, 0, 0, 11, 0, 0, true, true});
    trace.disk({14, 0, 0, 11, 0, 1, true, false});
    constexpr std::array expected{DiskJoin::conflict,    DiskJoin::conflict,     DiskJoin::conflict,
                                  DiskJoin::conflict,    DiskJoin::unknownOwner, DiskJoin::unknownThread,
                                  DiskJoin::missingStart};
    if (trace.finish() != TraceFailure::none || trace.transfers().size() != expected.size())
        return false;
    for (std::size_t i = 0; i < expected.size(); ++i)
        if (trace.transfers()[i].join != expected[i] || trace.transfers()[i].pid)
            return false;
    return true;
}
bool rundown(TraceDiskIo& trace) {
    for (bool existing : {false, true}) {
        for (bool surviving : {false, true}) {
            trace.reset(100, 200, 220);
            // The thread enumeration precedes its process at startup and
            // follows it at shutdown. Real edges must still nest.
            trace.record({existing ? 110 : 105, 5, 0, true, existing});
            trace.record({existing ? 105 : 110, 5, 7, true, existing});
            trace.record({surviving ? 210 : 190, 5, 0, false, surviving});
            trace.record({surviving ? 215 : 185, 5, 7, false, surviving});
            trace.disk({107, 1, 0, 7, 0, 0, false, true});
            trace.disk({112, 1, 0, 7, 1, 512, false, false});
            trace.disk({115, 2, 0, 7, 0, 0, true, true});
            trace.disk({120, 2, 0, 7, 1, 512, true, false});
            trace.disk({190, 3, 0, 7, 0, 0, true, true});
            trace.disk({200, 3, 0, 7, 1, 512, true, false});
            if (trace.finish() != TraceFailure::none || trace.transfers().size() != 2 ||
                trace.transfers()[0].join != DiskJoin::unknownOwner || trace.lifetimes().ownerAt(7, 211))
                return false;
            const auto& transfer = trace.transfers()[1];
            if (transfer.pid != 5 || transfer.join != DiskJoin::attributed ||
                transfer.processStartRundown != existing || transfer.usedRundown != (existing || surviving))
                return false;
        }
    }
    // A real process exit and reuse must never be bridged by thread rundown.
    trace.reset(100, 200, 220);
    trace.record({104, 5, 7, true, true});
    trace.record({105, 5, 0, true, true});
    trace.record({140, 5, 0, false});
    trace.record({142, 5, 0, true});
    trace.record({203, 5, 0, false, true});
    trace.record({206, 5, 7, false, true});
    if (trace.finish() != TraceFailure::none || trace.lifetimes().ownerAt(7, 120) || trace.lifetimes().ownerAt(7, 180))
        return false;
    trace.reset(100, 200, 210);
    trace.record({103, 5, 0, true, true});
    trace.record({104, 5, 7, true, true});
    trace.record({210, 5, 0, false, true});
    trace.record({207, 5, 7, false, true});
    if (trace.finish() != TraceFailure::none || trace.lifetimes().ownerAt(7, 124))
        return false;
    trace.reset(100, 200, 190);
    return trace.finish() == TraceFailure::invalidWindow;
}
bool bounds(TraceDiskIo& trace) {
    trace.reset(0, 10);
    trace.disk({1, 2, UINT64_MAX, 1, 0, 1, true, false});
    if (trace.finish() != TraceFailure::invalidRecord)
        return false;
    trace.reset(0, 10);
    for (std::size_t i = 0; i <= TraceDiskIo::maxEvents; ++i)
        trace.disk({1, 2, 0, 1, 0, 1, true, false});
    if (trace.finish() != TraceFailure::eventOverflow || !trace.transfers().empty())
        return false;
    trace.reset(0, 10);
    return trace.finish() == TraceFailure::none && trace.transfers().empty();
}
} // namespace
int main() {
    TraceDiskIo trace;
    if (!decoding() || !generations(trace) || !uncertainty(trace) || !rundown(trace) || !bounds(trace)) {
        std::fputs("Disk ETW decoding or correlation failed\n", stderr);
        return 1;
    }
    return 0;
}
