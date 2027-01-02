#pragma once
#include "app/Appearance.hpp"
#include "app/ChartLayer.hpp"
#include "app/ChartPainter.hpp"
#include "app/ChartReadouts.hpp"
#include "app/ContributorView.hpp"
#include "app/GraphEditor.hpp"
#include "app/HardwarePlot.hpp"
#include "app/IntervalInspector.hpp"
#include "app/PeakLabels.hpp"
#include "app/ScrollDamage.hpp"
#include "app/TitleBar.hpp"
#include "app/WorkloadInspector.hpp"

namespace procglass {
class HardwareTimeline {
  public:
    WindowAction draw(const HardwareHistory& history, Milliseconds end, const DeviceNames& devices,
                      const WorkloadHistory* workloads = nullptr, double now = ImGui::GetTime(),
                      const CpuStackHistory* stacks = nullptr, WindowState window = {}, ChartPainter* painter = nullptr,
                      ChartLayer* layer = nullptr, WorkloadCaptureStatus capture = {});
    [[nodiscard]] const TitleBar& titleBar() const {
        return titleBar_;
    }
    // samePublication permits reuse only when the caller still owns the preceding paint's unchanged snapshot.
    bool drawMotion(const HardwareHistory& history, Milliseconds captured, double now, ChartPainter& painter,
                    ChartLayer& layer, const WorkloadHistory* workloads = nullptr,
                    const CpuStackHistory* stacks = nullptr, std::optional<ImVec2> pointer = {},
                    const DeviceNames* publishedDevices = nullptr, bool samePublication = false,
                    ScrollDamage* damage = nullptr);
    bool pinUnchanged(const HardwareHistory& history, Milliseconds captured, const DeviceNames& devices,
                      const WorkloadHistory* workloads, const CpuStackHistory* stacks);
    Appearance& appearance() {
        return appearance_;
    }
    [[nodiscard]] const Appearance& appearance() const {
        return appearance_;
    }
    [[nodiscard]] bool editing() const {
        return editing_;
    }
    bool takePreferencesChanged() {
        const auto dialog = settings_.takePreferencesChanged();
        return std::exchange(graphsEdited_, false) || dialog;
    }
    [[nodiscard]] unsigned gpuSlot() const {
        return gpuSlot_;
    }
    [[nodiscard]] bool plotFocused() const {
        return plotFocused_;
    }
#ifdef PROCGLASS_WINDOWS_PM_ADA_REPLAY
    void enableAdaReplay(unsigned slot) {
        gpuSlot_ = slot;
        settings_.adaReplay = true;
    }
#endif
    void setPreferences(const DesktopPreferences& preferences) {
        motion_.count = pinnedRows_ = 0;
        settings_.preferences = preferences;
    }
    [[nodiscard]] const SettingsDialog& settings() const {
        return settings_;
    }
#ifdef PROCGLASS_WINDOWS_SAMPLER
    bool takeNvidiaElevationRequest() {
        return settings_.takeNvidiaElevationRequest();
    }
    windows::NvidiaTaskAction takeNvidiaTaskAction() {
        return settings_.takeNvidiaTaskAction();
    }
#endif
    [[nodiscard]] bool animating() const {
        return titleBar_.moving() || view_.zooming() || appearance_.moving() || settings_.moving() ||
               inspectorOpacity_.moving() || reservedLines_.moving() || stackMix_.moving() || editor_.moving() ||
               (view_.following() && liveEdge_.moving());
    }
    [[nodiscard]] TimeRange displayedRange() const {
        return displayedRange_;
    }
    void releaseHardwarePlots() {
        motion_.count = pinnedRows_ = 0;
        layoutDevices_ = {};
        tickLabels_ = {};
        for (auto& plot : plots_)
            plot = {};
        stackPlot_ = {};
        peakLabels_ = std::vector<PeakLabelCache>{};
        contributors_.tracks().releasePeakLabels();
    }
    void resetLiveEdge() {
        liveEdge_ = {};
    }
    [[nodiscard]] bool layoutChanged() const {
        return layoutChanged_;
    }
    [[nodiscard]] float scrollY() const {
        return scrollY_;
    }
    [[nodiscard]] bool panning() const {
        return grab_.has_value();
    }
    void cancelDrag() {
        editor_.cancelDrag();
        grab_.reset();
        dragging_ = false;
    }
    void finishDrag() {
        restorePlotFocus_ = plotFocused_ && ImGui::GetIO().NavVisible;
        cancelDrag();
        workloadInspector_.restoreSelection();
    }
    [[nodiscard]] const TimelineView& view() const {
        return view_;
    }
    [[nodiscard]] SubjectRef selectedLane() const {
        return contributors_.selectedLane();
    }
    [[nodiscard]] SubjectRef selectedMember() const {
        return contributors_.selectedMember();
    }
    [[nodiscard]] Resource focus() const {
        return focus_;
    }

  private:
    [[nodiscard]] TextMotion labelMotion() const {
        return view_.following() || view_.zooming() || panning() ? TextMotion::scrolling : TextMotion::fixed;
    }
    struct TickLabel {
        Milliseconds time{};
        ImFont* face{};
        float em{}, density{}, width{};
        std::array<char, 32> text{};
    };
    std::array<TickLabel, 8> tickLabels_{};
    void drawRuler(ImDrawList& draw, TimeRange range, std::optional<Milliseconds> hover, bool observed,
                   ChartOverlay* overlay = nullptr);
    struct PlotRow {
        GraphRow graph{};
        ImVec2 min{}, max{};
        float band{};
        double axis{};
        std::array<double, 5> readings{};
        ValueField summary, maximum;
        std::array<ValueField, 5> legends{};
        ImVec4 sourceHint{};
        float swapHeight{};
        void setMemoryScope(ContributorScope& scope, float y) const {
            scope.includeSwap = swapHeight > 0;
            scope.memory = overSwap(y) ? MemoryMetric::swap : MemoryMetric::resident;
        }
        [[nodiscard]] bool overSwap(float y) const {
            return swapHeight > 0 && y >= max.y - band - swapHeight && y < max.y - band;
        }
    };
    struct TooltipInput {
        const WorkloadHistory* workloads{};
        std::uint64_t scan{}, publication{};
        std::uint64_t stackSource{}, coreSample{};
        Milliseconds coreTime{};
        Milliseconds activityEnd{};
        ContributorScope scope{};
        std::optional<unsigned> core;
        bool reading{};

        bool operator==(const TooltipInput&) const = default;
    };
    bool updateTooltip(ChartLayer& layer, TimeRange range, const HardwareHistory& history, const DeviceNames& devices,
                       const WorkloadHistory* workloads, const CpuStackHistory* stacks, Milliseconds time,
                       bool fullFrame);
    struct PlotLayout {
        std::array<PlotRow, GraphLayout::limit> rows{};
        unsigned count{};
        int pixels{};
        float tickY{}, rulerRight{}, line{};
        bool stacked{};
        ImFont *face{}, *body{};
        ImU32 muted{};
        struct Hover {
            float fraction{};
            int row{-1};
            ImVec2 hitMin{}, hitMax{};
            ImVec2 pointer{}, size{}, placedAt{};
            float coreY{};
            bool nativeTooltip{};
            ImGuiDir direction{ImGuiDir_None};
            std::optional<TooltipInput> tooltip{};
            std::optional<TimeRange> contributorRange{};
        };
        std::optional<Hover> hover;
    } motion_;
    struct LiveObservations {
        TimeRange range{};
        Milliseconds captured{}, travel{};
        bool contains(TimeRange next, Milliseconds latest) const {
            const auto delta = next.begin - range.begin;
            return latest == captured && delta.count() >= 0 && delta < travel && next.end - range.end == delta;
        }
    };
    std::optional<LiveObservations> liveObservations_;
    Milliseconds timeToObservationEdge(const HardwareHistory& history, TimeRange range) const;
    struct Slice {
        const void* ring{};
        std::uint64_t identity{}, first{}, last{};
        Milliseconds begin{};
        bool operator==(const Slice&) const = default;
    };
    struct PinInputs {
        Slice hardware, stacks;
        std::array<Slice, GpuPercentages::capacity> busy{};
        std::array<Slice, GraphLayout::limit> devices{}, temperatures{};
        const WorkloadHistory* workloads{};
        std::uint64_t workFrame{};
        bool selectionExpired{};
        bool operator==(const PinInputs&) const = default;
    };
    PinInputs pinInputs(const HardwareHistory& history, Milliseconds captured, const CpuStackHistory* stacks,
                        const WorkloadHistory* workloads) const;
    PinInputs pinnedInputs_;
    DeviceNames layoutDevices_;
    unsigned pinnedRows_{};
    bool pinShowsWorkloads_{};
    void paintPlot(ImDrawList& draw, unsigned i, const PlotRow& pane, TimeRange range, ChartPainter* painter,
                   std::optional<TimeRange> selection = {}, std::optional<Milliseconds> hover = {},
                   const CpuStackHistory* stacks = nullptr, float stackOpacity = 0, bool retained = false,
                   std::optional<TimeRange> contributorRange = {});
    void drawNumbers(ChartLayer& layer);
    void drawLayer(TimeRange range, ChartPainter& painter, ChartLayer& layer, std::optional<Milliseconds> hover,
                   bool observed, const CpuStackHistory* stacks);
    Appearance appearance_;
    TitleBar titleBar_;
    SettingsDialog settings_;
    std::size_t counterSlot_{GpuPercentages::capacity};
    GraphEditor editor_;
    bool editing_{}, graphsEdited_{};
    bool plotFocused_{}, restorePlotFocus_{};
    TimelineView view_;
    LiveEdge liveEdge_;
    TimeRange displayedRange_{};
    std::array<HardwarePlot, GraphLayout::limit> plots_;
    std::vector<PeakLabelCache> peakLabels_;
    int focusIndex_{};
    CpuStackPlot stackPlot_;
    EasedValue stackMix_;
    IntervalInspector inspector_;
    WorkloadInspector workloadInspector_;
    Resource focus_{Resource::cpu};
    std::size_t gpuSlot_{GpuPercentages::capacity};
    ContributorView contributors_;
    HoverContributors hoverRanking_, cycleRanking_;
    enum class Inspection { interval, contributors, observed };
    Inspection inspection_{Inspection::contributors};
    struct InspectorState {
        Inspection inspection;
        Resource focus;
        bool selected, detail, expanded, groups, comparing;
        SubjectRef lane, member, siblings, observed;
        bool operator==(const InspectorState&) const = default;
    };
    [[nodiscard]] InspectorState inspectorState() const;
    std::optional<InspectorState> displayedInspector_;
    EasedValue inspectorOpacity_{1}, reservedLines_;
    bool layoutChanged_{};
    struct Grab {
        TimeRange range;
        float startX, lastX, width;
    };
    void panGrab(float x, Milliseconds latest, Milliseconds oldest);
    std::optional<Grab> grab_;
    bool dragging_{};
    float dragX_{}, scrollY_{};
    Milliseconds cursor_{};
};
} // namespace procglass
