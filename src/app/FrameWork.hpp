#pragma once
#include <cstddef>
#include <cstdint>

namespace procglass {
// Counts work performed during one paint attempt, including discarded layout passes.
struct FrameWork {
    std::int64_t startedUs{};
    unsigned plotScans{}, tessellations{}, chartVertices{}, layouts{}, submissions{}, presents{}, plotBufferMaps{};
    unsigned peakRankings{}, peakFormats{}, peakMeasures{}, peakPlacements{}, glyphRuns{}, gridMeshes{},
        overlayMeshes{}, lineUpdates{}, transferRecords{}, commandReuses{}, commandRecords{}, rowReuses{},
        damageRects{};
    std::size_t geometryBytes{}, windowBytes{}, numberBytes{}, historyBytes{}, scalarReadings{}, peakReadings{},
        workloadReadings{}, peakCacheBytes{}, gridBytes{}, overlayBytes{}, parameterBytes{};

    static inline thread_local FrameWork* current{};

    static void scan() {
        if (current)
            ++current->plotScans;
    }
};

// A series can produce no triangles (missing readings or an empty viewport).
class TraceChartVertices {
  public:
    explicit TraceChartVertices(const int& vertexCount) : size_(vertexCount), start_(vertexCount) {}
    ~TraceChartVertices() {
        if (auto* work = FrameWork::current; work && size_ > start_) {
            ++work->tessellations;
            work->chartVertices += size_ - start_;
        }
    }

  private:
    const int& size_;
    int start_;
};
} // namespace procglass
