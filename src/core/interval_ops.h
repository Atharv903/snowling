#pragma once

#include <vector>

namespace snowling {

struct Span {
    float x0 = 0.0f;
    float x1 = 0.0f;

    float Width() const { return x1 > x0 ? (x1 - x0) : 0.0f; }
};

// Pure 1D interval operations for ledge visible-span subtraction.
// Assumes `spans` is sorted ascending and disjoint.
void SubtractInterval(std::vector<Span>& spans, float cut0, float cut1, float minKeepWidth = 0.5f);

// Sorts and merges overlapping or adjacent intervals.
void NormalizeSpans(std::vector<Span>& spans);

// Returns total width across all spans.
float TotalSpanWidth(const std::vector<Span>& spans);

// Maps u in [0, 1) uniformly across the visible spans to pick a landing x coordinate.
bool SampleVisibleSpanX(const std::vector<Span>& spans, float u01, float& outX);

} // namespace snowling
