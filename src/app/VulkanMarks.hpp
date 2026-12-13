#pragma once
#include "app/ChartOverlay.hpp"
#include "app/DeviceBuffer.hpp"
#include "app/DrawPlan.hpp"
#include <array>
#include <cstdint>
#include <deque>
#include <memory>
#include <optional>
#include <vector>

namespace procglass {
// A frame references the active prefix of the mesh arena. Shapes retain their offsets across translations.
class VulkanMarks final : public ChartOverlay {
  public:
    static bool describe(DrawPlan& plan, const ImDrawCmd& cmd);
    void initialize(VkDevice device, const VkPhysicalDeviceMemoryProperties& memory);
    void destroy();
    void beginFrame();
    bool queue(ImDrawList& list, const OverlayMark& mark) override;
    bool prepareFallback();
    [[nodiscard]] bool atlasCurrent() const;
    [[nodiscard]] bool needsUpload() const {
        return dirty_;
    }
    void upload(VkCommandBuffer command);

  private:
    static constexpr unsigned maxMarks = 640, maxBytes = 512 * 1024, maxText = 128;
    struct Shape {
        OverlayMark::Kind kind{};
        float width{}, height{}, radius{}, fringe{}, density{};
        ImU32 color{};
        ImDrawListFlags flags{};
        ImFont* font{};
        const ImTextureData* texture{};
        int textureId{};
        bool operator==(const Shape&) const = default;
    };
    struct Slot {
        Shape shape;
        std::array<char, maxText> text{};
        ImVec2 base{}, shift{};
        std::optional<DrawPlan::TexturedLine> line;
        unsigned offset{}, bytes{}, firstIndex{}, count{};
        bool dirty{};
    };
    struct Batch {
        VulkanMarks* owner{};
        unsigned begin{}, end{};
    };
    static void draw(const ImDrawList*, const ImDrawCmd* cmd);
    bool build(Slot& slot, const OverlayMark& mark, const Shape& shape, unsigned offset);
    void append(ImDrawList& list);
    VkDevice device_{};
    VkPhysicalDeviceMemoryProperties memory_{};
    DeviceBuffer storage_;
    std::vector<std::uint32_t> words_;
    std::vector<Slot> slots_;
    std::deque<Batch> batches_;
    std::unique_ptr<ImDrawList> scratch_;
    unsigned count_{}, reusable_{}, used_{}, batchCount_{};
    ImDrawList* lastList_{};
    int lastCommand_{};
    ImTextureData* atlas_{};
    int atlasId_{};
    bool dirty_{};
};
} // namespace procglass
