#pragma once
#include "collect/nvidia/Program.hpp"

namespace procglass::nvidia::assembly {
namespace seed {
#include "WindowsCounterSeed.inc"
}

struct Ampere {
    static constexpr Word groups = topology::maxGpcs;
    using Output = Profile;
    static constexpr auto& fixed = seed::fixed;
    static constexpr auto& sm = seed::sm;

    static bool accepts(const topology::Layout&, const Profile& profile) {
        return profile.wellFormed();
    }
};

enum class StreamMode { acknowledged, circular };

// Keep the operation order independent of the order of the logical SM routes.
// Each enabled physical TPC supplies two SMs and one auxiliary setup block.
template <class Model, StreamMode mode = StreamMode::acknowledged> class Assembler {
    using Layout = topology::PhysicalLayout<Model::groups>;
    using Output = typename Model::Output;
    using Plan = decltype(Output::plan);
    static_assert(std::size(Model::fixed) >= 3);
    static_assert(std::tuple_size_v<decltype(Output::operations)> == Output::capacity);
    static_assert(std::tuple_size_v<decltype(Plan::graphics)> == Model::groups);

  public:
    explicit Assembler(const Layout& layout) : layout_(layout) {}

    bool generate(Output& output) && {
        output_ = &output;
        if (!build())
            return false;
        std::fill(output.operations.begin() + plan_.used, output.operations.end(), Setting{});
        output.plan = plan_;
        return Model::accepts(layout_, output);
    }

    // Stream each trusted setting past the cached array. Never follow a
    // file-supplied offset, batch size or credit marker while validating it.
    bool verify(const Output& cached) && {
        cached_ = &cached;
        return Model::accepts(layout_, cached) && build() && plan_ == cached.plan;
    }

  private:
    bool build() {
        if (!topology::valid(layout_))
            return false;
        distributeCredits();
        sweep(0);
        credit();
        auto setup = std::span<const Setting>(seed::setup);
        for (auto length : {1u, 1u, 1u, 1u, 4u, 33u, 3u, 1u, 1u, 3u}) {
            if (length > setup.size())
                return false;
            phase(setup.first(length));
            setup = setup.subspan(length);
        }
        sweep(1);
        // Linux consumes a circular mapping. WDDM explicitly acknowledges bytes.
        auto beforeUnits = std::to_array(seed::beforeUnits);
        static_assert(seed::beforeUnits[0] == Setting{0x24a640, 0x40, 0xffffffff});
        if constexpr (mode == StreamMode::circular)
            beforeUnits[0].value |= 4;
        phase(beforeUnits);
        common(std::span(seed::common).first<5>());
        sweep(2);
        credit();
        phase(seed::beforeCredits);
        sweep(3);
        plan_.install = count_;
        credit();

        phase(seed::beforeMetrics);
        for (Word half : {0u, 6u})
            graphics(half, [&](Word unit) { metric(seed::smBase, unit, Model::sm); });
        memory([&](Word unit) { metric(seed::dramBase, unit, seed::dram); });
        plan_.start = count_;
        for (auto row : seed::startStop)
            phase({&row, 1});
        common(std::span(seed::common).subspan<5>());
        phase(seed::cleanup);
        plan_.used = used_;
        plan_.count = count_;
        // Independent population check on the completed program. Each active
        // TPC contributes two metrics and a single auxiliary block.
        const Word gpcs = std::popcount(layout_.gpcs), fbps = std::popcount(layout_.fbps);
        Word units = layout_.smCount;
        for (auto mask : layout_.subpartitions)
            units += std::popcount(mask);
        const Word blocks =
            static_cast<Word>(std::size(Model::fixed)) + 4 * gpcs + 10 * fbps + units + layout_.smCount / 2;
        const Word expected = 66 + 4 * (1 + gpcs + fbps) + 6 * blocks + 28 * units;
        return ok_ && setup.empty() && used_ == expected;
    }

    // A credit allocation is a capacity budget. Reserve the proportional
    // whole share of each memory group, then distribute the balance across
    // active GPCs by SM count using largest remainders (physical ID breaks ties).
    void distributeCredits() {
        constexpr Word budget = requiredCredits;
        Word units = layout_.smCount;
        for (auto mask : layout_.subpartitions)
            units += std::popcount(mask);
        Word remaining = budget;
        for (Word i = 0; i < plan_.memory.size(); ++i) {
            plan_.memory[i] = budget * std::popcount(layout_.subpartitions[i]) / units;
            remaining -= plan_.memory[i];
        }
        const auto graphicsBudget = remaining;
        std::array<Word, Model::groups> remainder{};
        for (Word i = 0; i < plan_.graphics.size(); ++i) {
            const Word share = graphicsBudget * topology::smsPerTpc * std::popcount(layout_.tpcs[i]);
            plan_.graphics[i] = share / layout_.smCount;
            remainder[i] = share % layout_.smCount;
            remaining -= plan_.graphics[i];
        }
        for (; remaining; --remaining) {
            auto winner = std::ranges::max_element(remainder);
            ++plan_.graphics[winner - remainder.begin()];
            *winner = 0;
        }
    }

    void credit() {
        if (count_ == plan_.requests.size()) {
            ok_ = false;
            return;
        }
        plan_.requests[count_++] = {};
    }

    // Start a fresh request at every phase, every 1,024-operation page
    // within that phase and after 124 entries in a single request.
    void append(Setting row, Word block = 0) {
        if (!ok_ || used_ == Output::capacity) {
            ok_ = false;
            return;
        }
        if (position_ % 1024 == 0 || plan_.requests[count_ - 1].count == 124) {
            if (count_ == plan_.requests.size()) {
                ok_ = false;
                return;
            }
            plan_.requests[count_++] = {used_, 0};
        }
        row.offset += block * 512;
        if (cached_)
            ok_ = cached_->operations[used_] == row;
        else
            output_->operations[used_] = row;
        ++used_;
        ++plan_.requests[count_ - 1].count;
        ++position_;
    }
    void phase(std::span<const Setting> rows) {
        position_ = 0;
        for (auto row : rows)
            append(row);
    }
    void sweep(Word index) {
        position_ = 0;
        const auto row = seed::group[index];
        append(row, seed::groupBases[0]);
        for (Word i = 0; i < topology::maxFbps; ++i)
            if (layout_.fbps & (1u << i))
                append(row, seed::groupBases[1] + i);
        for (Word i = 0; i < Model::groups; ++i)
            if (layout_.gpcs & (1u << i))
                append(row, seed::groupBases[2] + i);
    }
    void graphics(Word shift, auto visit) const {
        for (Word g = 0; g < layout_.tpcs.size(); ++g)
            for (Word t = 0; t < topology::maxTpcs; ++t)
                if (layout_.tpcs[g] & (1u << t))
                    visit(g * 32 + 2 + t + shift);
    }
    void memory(auto visit) const {
        for (Word g = 0; g < layout_.subpartitions.size(); ++g)
            for (Word bit = 0; bit < 2; ++bit)
                if (layout_.subpartitions[g] & (1u << bit))
                    visit(g * 32 + 2 + bit);
    }
    void common(std::span<const Setting> rows) {
        position_ = 0;
        const auto block = [&](Word id) {
            for (auto row : rows)
                append(row, id);
        };
        const auto sm = [&](Word unit) {
            if (layout_.gpcs & (1u << (unit / 32)))
                block(seed::smBase + unit);
        };
        const auto dram = [&](Word unit) {
            if (layout_.fbps & (1u << (unit / 32)))
                block(seed::dramBase + unit);
        };
        for (Word lane : {0u, 1u})
            for (Word g = 0; g < Model::groups; ++g)
                sm(g * 32 + lane);
        graphics(0, sm);
        for (Word g = 0; g < topology::maxFbps; ++g)
            dram(g * 32);
        for (Word g = 0; g < Model::groups; ++g)
            for (Word lane : {20u, 21u})
                sm(g * 32 + lane);
        // The last three fixed blocks belong to domains 28, 31 and 32.
        // Earlier domain widths vary by chip.
        constexpr auto late = std::size(Model::fixed) - 3;
        for (size_t i = 0; i < late; ++i)
            block(Model::fixed[i]);
        graphics(6, sm);
        graphics(12, sm);
        for (Word g = 0; g < topology::maxFbps; ++g)
            for (Word lane = 4; lane < 12; ++lane)
                dram(g * 32 + lane);
        block(Model::fixed[late]);
        for (Word g = 0; g < topology::maxFbps; ++g)
            dram(g * 32 + 1);
        memory(dram);
        block(Model::fixed[late + 1]);
        block(Model::fixed[late + 2]);
    }
    void metric(Word base, Word unit, std::span<const Setting> rows) {
        for (size_t i = 0; i < rows.size(); ++i) {
            auto row = rows[i];
            if (i == 26)
                row.value |= unit;
            append(row, base + unit);
        }
    }

    const Layout& layout_;
    Output* output_{};
    const Output* cached_{};
    Plan plan_{};
    Word used_{}, count_{}, position_{};
    bool ok_{true};
};
} // namespace procglass::nvidia::assembly
