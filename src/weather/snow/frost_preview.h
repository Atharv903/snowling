#pragma once

#include <string>

namespace snowling {

// Runs --frost-preview: generates frost strips, renders offscreen at 1080p and 4K
// for growth 0.1 / 0.25 / 0.5 / 0.75 / 1.0 over white, mid-grey, and dark backdrops,
// exports debug views (height, normals, arrival, wipe) via WIC PNGs, and reports
// generation time, texture memory, and GPU frame-time delta (frost on vs off).
int RunFrostPreview(const std::wstring& outputDir);

} // namespace snowling
