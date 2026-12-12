#include "weather/snow/ledge_heightmap.h"
#include <algorithm>
#include <cmath>

namespace snowling {

namespace {
float Rand01(uint32_t& state) {
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return static_cast<float>(state & 0x00FFFFFFu) / 16777216.0f;
}
} // namespace

void LedgeHeightmap::Init(float widthDip_, float maxHeightDip_, float cornerTaperDip_) {
    Clear();
    widthDip = std::max(0.0f, widthDip_);
    maxHeightDip = std::max(1.0f, maxHeightDip_);
    cornerTaperDip = std::max(0.0f, cornerTaperDip_);
    activeCols = std::min(kHeightmapMaxCols,
                          static_cast<uint32_t>(std::ceil(widthDip / kHeightmapColWidthDip)));
}

void LedgeHeightmap::Clear() {
    cols.fill(0.0f);
    dirtyMin = 0;
    dirtyMax = -1;
    gpuDirty = true;
}

void LedgeHeightmap::Deposit(float localXDip, float amountDip) {
    if (activeCols == 0 || amountDip <= 0.0f) {
        return;
    }
    int center = static_cast<int>(std::floor(localXDip / kHeightmapColWidthDip));
    center = std::clamp(center, 0, static_cast<int>(activeCols) - 1);

    // Taper cap near rounded ends
    auto colCap = [&](int c) -> float {
        if (cornerTaperDip <= 0.0f) return maxHeightDip;
        float x = (static_cast<float>(c) + 0.5f) * kHeightmapColWidthDip;
        float distEdge = std::min(x, widthDip - x);
        if (distEdge < cornerTaperDip) {
            float t = std::clamp(distEdge / cornerTaperDip, 0.0f, 1.0f);
            return maxHeightDip * (0.25f + 0.75f * t);
        }
        return maxHeightDip;
    };

    const int offsets[7] = { -3, -2, -1, 0, 1, 2, 3 };
    const float weights[7] = { 0.05f, 0.11f, 0.18f, 0.32f, 0.18f, 0.11f, 0.05f };

    for (int i = 0; i < 7; ++i) {
        int c = center + offsets[i];
        if (c >= 0 && c < static_cast<int>(activeCols)) {
            cols[c] = std::min(colCap(c), cols[c] + amountDip * weights[i]);
        }
    }

    int lo = std::max(0, center - 4);
    int hi = std::min(static_cast<int>(activeCols) - 1, center + 4);
    if (dirtyMax < dirtyMin) {
        dirtyMin = lo;
        dirtyMax = hi;
    } else {
        dirtyMin = std::min(dirtyMin, lo);
        dirtyMax = std::max(dirtyMax, hi);
    }
    gpuDirty = true;
}

void LedgeHeightmap::RelaxDirty(uint32_t& rngState) {
    if (activeCols < 2 || dirtyMax < dirtyMin) {
        return;
    }

    const int lo = std::max(0, dirtyMin);
    const int hi = std::min(static_cast<int>(activeCols) - 2, dirtyMax);
    bool anyMoved = false;
    int nextMin = static_cast<int>(activeCols);
    int nextMax = -1;

    // Gentle repose + subtle curvature smoothing so snow forms soft pillowy mounds
    for (int pass = 0; pass < 3; ++pass) {
        for (int i = lo; i <= hi; ++i) {
            float diff = cols[i] - cols[i + 1];
            float maxSlope = kHeightmapColWidthDip * (0.52f + 0.18f * Rand01(rngState));
            if (std::abs(diff) > maxSlope) {
                float excess = (std::abs(diff) - maxSlope) * 0.45f;
                if (diff > 0.0f) {
                    cols[i]     -= excess;
                    cols[i + 1] += excess;
                } else {
                    cols[i]     += excess;
                    cols[i + 1] -= excess;
                }
                anyMoved = true;
                nextMin = std::min(nextMin, std::max(0, i - 1));
                nextMax = std::max(nextMax, std::min(static_cast<int>(activeCols) - 1, i + 2));
                gpuDirty = true;
            }
        }
    }

    // Clamp ends gently so rounded corners never hold tall spikes
    if (cornerTaperDip > 0.0f && activeCols > 0) {
        int taperCols = std::min<int>(static_cast<int>(activeCols),
                                      static_cast<int>(std::ceil(cornerTaperDip / kHeightmapColWidthDip)));
        for (int i = 0; i < taperCols; ++i) {
            float t = (static_cast<float>(i) + 0.5f) / static_cast<float>(taperCols);
            float cap = maxHeightDip * (0.25f + 0.75f * t);
            cols[i] = std::min(cols[i], cap);
            int mirror = static_cast<int>(activeCols) - 1 - i;
            cols[mirror] = std::min(cols[mirror], cap);
        }
    }

    if (anyMoved) {
        dirtyMin = nextMin;
        dirtyMax = nextMax;
    } else {
        dirtyMin = 0;
        dirtyMax = -1;
    }
}

float LedgeHeightmap::Resize(float newWidthDip) {
    newWidthDip = std::max(0.0f, newWidthDip);
    uint32_t newCols = std::min(kHeightmapMaxCols,
                                static_cast<uint32_t>(std::ceil(newWidthDip / kHeightmapColWidthDip)));

    float droppedMass = 0.0f;
    if (newCols < activeCols) {
        for (uint32_t i = newCols; i < activeCols; ++i) {
            droppedMass += cols[i];
            cols[i] = 0.0f;
        }
    } else if (newCols > activeCols) {
        for (uint32_t i = activeCols; i < newCols; ++i) {
            cols[i] = 0.0f;
        }
    }

    widthDip = newWidthDip;
    activeCols = newCols;
    if (activeCols > 0) {
        dirtyMin = std::max(0, static_cast<int>(activeCols) - 4);
        dirtyMax = static_cast<int>(activeCols) - 1;
    } else {
        dirtyMin = 0;
        dirtyMax = -1;
    }
    gpuDirty = true;
    return droppedMass;
}

float LedgeHeightmap::DrainRange(float x0Dip, float x1Dip, float amountDip) {
    if (activeCols == 0 || x1Dip <= x0Dip || amountDip <= 0.0f) {
        return 0.0f;
    }
    int c0 = std::clamp(static_cast<int>(std::floor(x0Dip / kHeightmapColWidthDip)), 0, static_cast<int>(activeCols) - 1);
    int c1 = std::clamp(static_cast<int>(std::ceil(x1Dip / kHeightmapColWidthDip)), 0, static_cast<int>(activeCols) - 1);
    float drained = 0.0f;
    for (int i = c0; i <= c1; ++i) {
        float take = std::min(cols[i], amountDip);
        cols[i] -= take;
        drained += take;
    }
    if (drained > 0.0f) {
        dirtyMin = std::max(0, c0 - 2);
        dirtyMax = std::min(static_cast<int>(activeCols) - 1, c1 + 2);
        gpuDirty = true;
    }
    return drained;
}

void LedgeHeightmap::Melt(float deltaDip) {
    if (activeCols == 0 || deltaDip <= 0.0f) {
        return;
    }
    bool changed = false;
    for (uint32_t i = 0; i < activeCols; ++i) {
        if (cols[i] > 0.0f) {
            cols[i] = std::max(0.0f, cols[i] - deltaDip);
            changed = true;
        }
    }
    if (changed) {
        gpuDirty = true;
    }
}

float LedgeHeightmap::TotalSnowMass() const {
    float sum = 0.0f;
    for (uint32_t i = 0; i < activeCols; ++i) {
        sum += cols[i];
    }
    return sum;
}

float LedgeHeightmap::MeanHeight(float x0Dip, float x1Dip) const {
    if (activeCols == 0 || x1Dip <= x0Dip) {
        return 0.0f;
    }
    int c0 = std::clamp(static_cast<int>(std::floor(x0Dip / kHeightmapColWidthDip)), 0, static_cast<int>(activeCols) - 1);
    int c1 = std::clamp(static_cast<int>(std::floor(x1Dip / kHeightmapColWidthDip)), 0, static_cast<int>(activeCols) - 1);
    if (c1 < c0) return 0.0f;
    float sum = 0.0f;
    for (int i = c0; i <= c1; ++i) {
        sum += cols[i];
    }
    return sum / static_cast<float>(c1 - c0 + 1);
}

bool LedgeHeightmap::FindSnowmanSpot(float minWidthDip, float minMeanDip, float anchorPref01, float& outCenterDip) const {
    uint32_t spanCols = static_cast<uint32_t>(std::ceil(minWidthDip / kHeightmapColWidthDip));
    if (activeCols < spanCols || spanCols == 0) {
        return false;
    }

    // Sliding window sum over spanCols
    float windowSum = 0.0f;
    for (uint32_t i = 0; i < spanCols; ++i) {
        windowSum += cols[i];
    }

    float bestScore = -1.0f;
    int bestStart = -1;
    const float targetCenterCol = std::clamp(anchorPref01, 0.05f, 0.95f) * static_cast<float>(activeCols);

    for (uint32_t start = 0; start + spanCols <= activeCols; ++start) {
        if (start > 0) {
            windowSum += cols[start + spanCols - 1] - cols[start - 1];
        }
        float mean = windowSum / static_cast<float>(spanCols);
        if (mean >= minMeanDip) {
            float centerCol = static_cast<float>(start) + static_cast<float>(spanCols) * 0.5f;
            float distNorm = std::abs(centerCol - targetCenterCol) / static_cast<float>(activeCols);
            float score = mean - distNorm * 12.0f;
            if (score > bestScore) {
                bestScore = score;
                bestStart = static_cast<int>(start);
            }
        }
    }

    if (bestStart < 0) {
        return false;
    }
    outCenterDip = (static_cast<float>(bestStart) + static_cast<float>(spanCols) * 0.5f) * kHeightmapColWidthDip;
    return true;
}

float LedgeHeightmap::SampleHeightDip(float localXDip) const {
    if (activeCols == 0 || localXDip < 0.0f || localXDip > widthDip) {
        return 0.0f;
    }
    float fCol = (localXDip / kHeightmapColWidthDip) - 0.5f;
    int c0 = std::clamp(static_cast<int>(std::floor(fCol)), 0, static_cast<int>(activeCols) - 1);
    int c1 = std::clamp(c0 + 1, 0, static_cast<int>(activeCols) - 1);
    float t = std::clamp(fCol - static_cast<float>(c0), 0.0f, 1.0f);
    return cols[c0] * (1.0f - t) + cols[c1] * t;
}

} // namespace snowling
