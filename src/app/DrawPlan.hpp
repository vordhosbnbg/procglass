#pragma once
#include "core/GraphLayout.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <imgui.h>
#include <span>
#include <vector>
#include <volk.h>

namespace procglass {
// The recorded commands consume one fenced parameters entry per draw. Bindings and clip rectangles
// determine command compatibility. Index counts, ring offsets and the time transform can change in place.
class DrawPlan {
  public:
    enum class Pipeline { mesh, scalar };
    struct Bindings {
        Pipeline pipeline{};
        VkBuffer vertex{}, index{};
        VkDeviceSize vertices{}, indices{};
        VkIndexType indexType{};
        std::array<int, 4> clip{};
        VkDescriptorSet texture{};
        bool wraps{}; // Only a split ring needs a second indirect draw.
        bool operator==(const Bindings&) const = default;
    };
    struct alignas(16) Params {
        std::array<std::uint32_t, 32> view{};
        std::array<VkDrawIndexedIndirectCommand, 2> draws{};
    };
    struct TexturedLine {
        ImVec2 from, to;
    };
    struct GridClear {
        int left, top, right, bottom;
        ImU32 color;
        std::size_t binding;
        bool operator==(const GridClear&) const = default;
        VkClearRect rect() const {
            return {{{left, top}, {unsigned(right - left), unsigned(bottom - top)}}, 0, 1};
        }
    };
    static constexpr auto gridLimit = GraphLayout::limit + 3;
    using CanvasRects = std::array<VkClearRect, 3 * gridLimit + 1>;
    static_assert(sizeof(Params) == 176 && offsetof(Params, draws) == 128);
    void begin(const ImDrawData& data);
    enum class Clip { chart, imgui };
    bool clip(const ImVec4& bounds, Clip source = Clip::chart);
    [[nodiscard]] bool clearGrid(ImVec4 bounds, ImU32 color);
    [[nodiscard]] unsigned canvasRects(VkExtent2D extent, CanvasRects& output) const;
    std::array<unsigned, 2> viewport{};
    void mesh(VkBuffer vertex, VkDeviceSize vertices, VkBuffer index, VkDeviceSize indices, VkDescriptorSet texture,
              ImVec2 translation, unsigned count, unsigned first, int base, const TexturedLine* line = nullptr);
    void scalar(VkBuffer instances, VkBuffer indices, std::span<const std::byte, 128> view, unsigned first,
                unsigned count, unsigned capacity, unsigned skip, unsigned indexCount);
    [[nodiscard]] ImVec2 translation(ImVec2 shift = {}) const {
        return {-1 + (shift.x - pos_.x) * scale_.x, -1 + (shift.y - pos_.y) * scale_.y};
    }
    [[nodiscard]] bool valid() const {
        return valid_ && !bindings.empty();
    }
    std::vector<Bindings> bindings;
    std::vector<Params> params;
    std::vector<GridClear> grids;

  private:
    Params* add(Bindings value);
    std::array<int, 4> clip_{};
    ImVec2 pos_{}, size_{}, framebufferScale_{}, scale_{};
    bool valid_{};
};
} // namespace procglass
