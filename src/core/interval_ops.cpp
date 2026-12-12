#include "core/interval_ops.h"
#include <algorithm>

namespace snowling {

void SubtractInterval(std::vector<Span>& spans, float cut0, float cut1, float minKeepWidth) {
    if (cut1 <= cut0 || spans.empty()) {
        return;
    }

    // Iterate backwards or maintain an index cleanly without heap allocations
    for (size_t i = 0; i < spans.size();) {
        Span& s = spans[i];
        // No overlap
        if (cut1 <= s.x0 || cut0 >= s.x1) {
            ++i;
            continue;
        }

        const bool keepLeft  = (cut0 - s.x0) >= minKeepWidth;
        const bool keepRight = (s.x1 - cut1) >= minKeepWidth;

        if (keepLeft && keepRight) {
            // Split into [s.x0, cut0] and [cut1, s.x1]
            Span right{ cut1, s.x1 };
            s.x1 = cut0;
            spans.insert(spans.begin() + static_cast<ptrdiff_t>(i + 1), right);
            i += 2;
        } else if (keepLeft) {
            s.x1 = cut0;
            ++i;
        } else if (keepRight) {
            s.x0 = cut1;
            ++i;
        } else {
            spans.erase(spans.begin() + static_cast<ptrdiff_t>(i));
        }
    }
}

void NormalizeSpans(std::vector<Span>& spans) {
    spans.erase(std::remove_if(spans.begin(), spans.end(), [](const Span& s) {
        return s.x1 <= s.x0;
    }), spans.end());

    if (spans.size() <= 1) {
        return;
    }

    std::sort(spans.begin(), spans.end(), [](const Span& a, const Span& b) {
        return a.x0 < b.x0;
    });

    size_t write = 0;
    for (size_t i = 1; i < spans.size(); ++i) {
        if (spans[i].x0 <= spans[write].x1) {
            spans[write].x1 = std::max(spans[write].x1, spans[i].x1);
        } else {
            spans[++write] = spans[i];
        }
    }
    spans.resize(write + 1);
}

float TotalSpanWidth(const std::vector<Span>& spans) {
    float sum = 0.0f;
    for (const auto& s : spans) {
        sum += s.Width();
    }
    return sum;
}

bool SampleVisibleSpanX(const std::vector<Span>& spans, float u01, float& outX) {
    const float total = TotalSpanWidth(spans);
    if (total <= 0.0f) {
        return false;
    }
    const float clampedU = std::clamp(u01, 0.0f, 0.999999f);
    float target = clampedU * total;
    for (const auto& s : spans) {
        const float w = s.Width();
        if (target <= w || &s == &spans.back()) {
            outX = std::clamp(s.x0 + target, s.x0, s.x1);
            return true;
        }
        target -= w;
    }
    return false;
}

} // namespace snowling
