#pragma once

#include <array>
#include <cstdint>

namespace snowling {

// 2 DIP per column; 4096 columns supports up to 8192 DIP wide ledges (up to 8K @ 100% DPI).
constexpr float    kHeightmapColWidthDip = 2.0f;
constexpr uint32_t kHeightmapMaxCols     = 4096;

struct LedgeHeightmap {
    std::array<float, kHeightmapMaxCols> cols{};
    uint32_t activeCols = 0;
    float    widthDip = 0.0f;
    float    maxHeightDip = 18.0f;
    float    cornerTaperDip = 8.0f; // Win11 rounded corner taper at ends

    int      dirtyMin = 0;
    int      dirtyMax = -1;
    bool     gpuDirty = false;

    void Init(float widthDip_, float maxHeightDip_, float cornerTaperDip_ = 8.0f);
    void Clear();

    // Adds snow around localXDip and marks local range dirty for relaxation.
    void Deposit(float localXDip, float amountDip);

    // Relaxes only the dirty range toward ~45-degree angle of repose with slight randomness.
    void RelaxDirty(uint32_t& rngState);

    // Resizes ledge width; returns snow mass lost from overhang when shrinking.
    float Resize(float newWidthDip);

    // Lowers columns in [x0Dip, x1Dip] (e.g., gust erosion or snowman draining); returns removed mass.
    float DrainRange(float x0Dip, float x1Dip, float amountDip);

    // Slow optional melt across active columns.
    void Melt(float deltaDip);

    float TotalSnowMass() const;
    float MeanHeight(float x0Dip, float x1Dip) const;

    // Finds a contiguous span where height >= minHeightDip (or smoothed window mean >= minMeanDip)
    // of at least minWidthDip. Returns true if found.
    bool FindSnowmanSpot(float minWidthDip, float minMeanDip, float anchorPref01, float& outCenterDip) const;

    float SampleHeightDip(float localXDip) const;
};

} // namespace snowling
