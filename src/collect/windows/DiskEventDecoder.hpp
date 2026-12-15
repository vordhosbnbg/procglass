#pragma once
#include "collect/windows/TraceDiskIo.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <evntrace.h>

#include <cstring>
#include <evntcons.h>

namespace procglass::windows {
inline constexpr GUID diskProvider{0x3d6fa8d4, 0xfe05, 0x11d0, {0x9d, 0xda, 0x00, 0xc0, 0x4f, 0xd7, 0xba, 0x7c}};

// DiskIo_TypeGroup1 and DiskIo_TypeGroup2 version 3. Ignore flushes,
// driver events and non-physical opcodes. Do not retain FileObject.
enum class DiskDecode { other, decoded, unsupported };
inline DiskDecode decodeDisk(const EVENT_RECORD& record, DiskEvent& event) {
    const auto& header = record.EventHeader;
    const auto opcode = header.EventDescriptor.Opcode;
    if (header.ProviderId != diskProvider || opcode < 10 || opcode > 13)
        return DiskDecode::other;
    const auto width = header.Flags & (EVENT_HEADER_FLAG_32_BIT_HEADER | EVENT_HEADER_FLAG_64_BIT_HEADER);
    if (!record.UserData || header.EventDescriptor.Version != 3 || !(header.Flags & EVENT_HEADER_FLAG_CLASSIC_HEADER) ||
        (width != EVENT_HEADER_FLAG_32_BIT_HEADER && width != EVENT_HEADER_FLAG_64_BIT_HEADER))
        return DiskDecode::unsupported;
    const unsigned pointerBytes = width == EVENT_HEADER_FLAG_64_BIT_HEADER ? 8 : 4;
    const bool start = opcode >= 12;
    const unsigned irpOffset = start ? 0 : 24 + pointerBytes;
    const unsigned tidOffset = irpOffset + pointerBytes + (start ? 0 : 8);
    if (record.UserDataLength < tidOffset + 4)
        return DiskDecode::unsupported;
    event = {};
    event.stamp = header.TimeStamp.QuadPart;
    event.start = start;
    event.write = opcode == 11 || opcode == 13;
    const auto* payload = static_cast<const unsigned char*>(record.UserData);
    std::memcpy(&event.request, payload + irpOffset, pointerBytes);
    std::memcpy(&event.tid, payload + tidOffset, 4);
    if (!start) {
        std::memcpy(&event.disk, payload, 4);
        std::memcpy(&event.bytes, payload + 8, 4);
        std::memcpy(&event.offset, payload + 16, 8);
    }
    return DiskDecode::decoded;
}
} // namespace procglass::windows
