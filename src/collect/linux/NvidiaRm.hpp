#pragma once
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <span>
#include <string_view>

// Linux x86-64 RM wire format. Only the fields ProcGlass uses are named.
// Sizes and offsets follow the 620.85.02 open kernel module headers
// (nv-ioctl.h, nvos.h, cl0080.h, ctrl0000gpu.h and ctrlb0ccprofiler.h).
// Keep unused input bytes zero and reject any error from ioctl or RM.
namespace procglass::nvidia::rm {
using U8 = std::uint8_t;
using U16 = std::uint16_t;
using U32 = std::uint32_t;
using U64 = std::uint64_t;
constexpr U32 magic = 0x46, cardInfo = 0xc8, registerFd = 0xc9, allocate = 0x2b, release = 0x29, control = 0x2a,
              mapMemory = 0x4e, unmapMemory = 0x4f;
constexpr U32 rootClient = 0x41, device = 0x80, subdevice = 0x2080, systemMemory = 0x3e, profilerEvent = 0xb0cd,
              profiler = 0xb2cc;
constexpr U32 getId = 0x205, getTime = 0x20800403, permissionQuery = 0xb0cc011d, allocateStream = 0xb0cc0105,
              freeStream = 0xb0cc0106, reserveSm = 0xb0cc0103, reserveHw = 0xb0cc0101, bind = 0xb0cc0107,
              getCredits = 0xb0cc010d, setCredits = 0xb0cc010e, execute = 0xb0cc010a;

struct alignas(8) Card {
    U8 valid{}, reserved[3]{};
    U32 domain{};
    U8 bus{}, slot{}, function{}, pad{};
    U16 vendor{}, device{};
    U32 gpu{}, unused[9]{}, minor{};
    U8 name[12]{};
};
static_assert(sizeof(Card) == 72 && offsetof(Card, gpu) == 16 && offsetof(Card, minor) == 56);

// Match the full PCI address, including domain and function. Enumeration
// order, Linux minor and RM device instance are independent.
inline const Card* selectCard(std::span<const Card> cards, std::string_view address) {
    const Card* found{};
    for (const auto& card : cards) {
        if (!card.valid || card.vendor != 0x10de || card.domain > 0xffff || card.slot >= 32 || card.function >= 8)
            continue;
        char bus[16]{};
        std::snprintf(bus, sizeof(bus), "%04x:%02x:%02x.%x", card.domain, card.bus, card.slot, card.function);
        if (address != bus)
            continue;
        if (found)
            return nullptr;
        found = &card;
    }
    return found;
}

// The driver reports VBIOS hex digits in lower case in procfs and
// upper case in NVML. Compare entire values, never partial identifiers.
inline bool matchesField(std::string_view line, std::string_view key, std::string_view expected) {
    if (!line.starts_with(key) || expected.empty())
        return false;
    const auto value = line.find_first_not_of(" \t", key.size());
    const auto lower = [](char ch) { return ch >= 'A' && ch <= 'Z' ? ch + ('a' - 'A') : int(ch); };
    return value != line.npos && std::ranges::equal(line.substr(value), expected, {}, lower, lower);
}

struct Allocation {
    U32 client{}, parent{}, object{}, type{};
    void* args{};
    U64 unused[2]{};
    U32 status{}, pad{};
};
struct Control {
    U32 client{}, object{}, command{}, flags{};
    void* params{};
    U32 size{}, status{};
};
struct Release {
    U32 client{}, parent{}, object{}, status{};
};
struct GpuId {
    U32 gpu{}, flags{}, deviceInstance{}, subDeviceInstance{}, unused[4]{};
};
struct alignas(8) Device {
    U32 instance{}, share{}, unused[12]{};
};
struct Permission {
    U8 allowed{}, unused[2]{};
};
static_assert(sizeof(Allocation) == 48 && offsetof(Allocation, status) == 40 && sizeof(Control) == 32 &&
              sizeof(Release) == 16 && sizeof(GpuId) == 32 && sizeof(Device) == 56 && sizeof(Permission) == 3);

struct Memory {
    U32 owner{}, type{}, flags{}, unused[3]{}, attr{}, attr2{};
    U64 reserved[4]{}, size{}, tail[7]{};
};
struct Map {
    U32 client{}, device{}, memory{}, pad{};
    U64 offset{}, length{}, token{};
    U32 status{}, flags{};
    int fd{};
    U32 unused{};
};
struct Unmap {
    U32 client{}, device{}, memory{}, pad{};
    U64 token{};
    U32 status{}, flags{};
};
struct Stream {
    U32 buffer{}, pad{};
    U64 offset{}, size{};
    U32 available{}, unused[4]{}, channel{};
    U64 address{};
};
static_assert(sizeof(Memory) == 128 && offsetof(Memory, size) == 64 && sizeof(Map) == 56 && offsetof(Map, fd) == 48 &&
              sizeof(Unmap) == 32 && sizeof(Stream) == 56 && offsetof(Stream, channel) == 44);

struct Register {
    U8 operation{}, type{}, status{}, pad{};
    U32 unused[2]{}, offset{}, high{}, value{}, maskHigh{}, mask{};
};
struct Operations {
    U32 count{}, mode{}, unused{};
    std::array<Register, 124> rows;
};
struct Credits {
    struct Entry {
        U8 type, index;
        U16 amount;
    };
    U8 channel{}, count{}, status{}, unused{};
    std::array<Entry, 63> entries;
};
static_assert(sizeof(Register) == 32 && offsetof(Register, offset) == 12 && offsetof(Register, mask) == 28 &&
              sizeof(Operations) == 3980 && sizeof(Credits) == 256);
} // namespace procglass::nvidia::rm
