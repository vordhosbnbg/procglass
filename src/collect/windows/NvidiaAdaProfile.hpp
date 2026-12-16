#pragma once
#include "collect/windows/NvidiaDirectAssembler.hpp"
#include <type_traits>

namespace procglass::windows::detail::direct::ada {
constexpr Word maxGroups = topology::adaGroups, maxSettings = 6598, maxBatches = 81;
using Layout = topology::PhysicalLayout<maxGroups>;

// Separate storage prevents the comparison from reaching the live GA102 API.
template <Word Settings, Word Batches> struct Candidate {
    static constexpr Word capacity = Settings;
    std::array<Setting, Settings> operations{};
    struct Plan {
        std::array<Batch, Batches> requests{};
        std::array<Word, maxGroups> graphics{};
        std::array<Word, topology::maxFbps> memory{};
        Word count{}, used{}, start{}, install{};
        bool operator==(const Plan&) const = default;
    } plan{};
};

template <Word Settings = maxSettings, Word Batches = maxBatches> struct Ada {
    using Output = Candidate<Settings, Batches>;
    static constexpr Word groups = maxGroups;
    // The pinned GA102 seed shares the two routes, memory source and unit
    // controls with the Ada hypothesis. Replace the system lanes and SM tag.
    static constexpr auto fixed = [] {
        std::array<Word, 12> lanes{0, 1, 2, 3, 14, 15, 18, 19, 21, 20, 16, 17};
        for (auto& lane : lanes)
            lane += assembly::seed::fixed[0];
        return lanes;
    }();
    static constexpr auto sm = [] {
        auto rows = std::to_array(assembly::seed::sm);
        static_assert(assembly::seed::sm[26].value == 0x500);
        rows[26].value = 0x400;
        return rows;
    }();

    static bool accepts(const Layout&, const Output& output) {
        return validSchedule(output.plan, Settings);
    }
};

using Output = Ada<>::Output;
using Builder = assembly::Assembler<Ada<>>;
static_assert(!std::is_convertible_v<Output*, Profile*>);

// Keys describe simulated boards. Keep them independent of live device
// identifiers, the DPAPI cache and the driver's accepted Profile type.
struct Key {
    Word architecture{}, implementation{}, board{}, driver{};
    Layout layout{};
    bool operator==(const Key&) const = default;

    bool valid() const {
        return topology::adaChip(architecture, implementation) && board && driver && topology::valid(layout) &&
               std::ranges::all_of(std::span(layout.mapping).subspan(layout.smCount),
                                   [](auto pair) { return pair == std::array<Word, 2>{}; });
    }
};

// One fixed-size image. There are no offsets, counts or executable commands
// taken on trust from a cache hit. The caller owns both image and scratch.
struct Image {
    static constexpr Word magic = 0x41444150, version = 1;
    Word format{magic}, revision{version};
    Key key{};
    Output program{};
};
static_assert(std::has_unique_object_representations_v<Image> && std::is_trivially_copyable_v<Image>);
static_assert(sizeof(Image) <= 80 * 1024 && std::endian::native == std::endian::little);

inline bool generate(const Key& key, Image& image) {
    if (!key.valid() || !Builder(key.layout).generate(image.program))
        return false;
    image.format = Image::magic;
    image.revision = Image::version;
    image.key = key;
    return true;
}

inline bool restore(const Key& expected, std::span<const std::byte> bytes, Image& scratch) {
    if (bytes.size() != sizeof(Image) || !expected.valid())
        return false;
    std::memcpy(&scratch, bytes.data(), sizeof(Image));
    const auto& program = scratch.program;
    if (scratch.format != Image::magic || scratch.revision != Image::version || scratch.key != expected ||
        !Builder(expected.layout).verify(program))
        return false;
    return std::ranges::all_of(std::span(program.operations).subspan(program.plan.used),
                               [](const Setting& row) { return row == Setting{}; });
}
} // namespace procglass::windows::detail::direct::ada
