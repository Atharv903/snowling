#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace snowling {

// Dimensions of each seamless dendritic hoarfrost strip texture.
// 4096x256 RGBA8 = 4 MB per strip (2 strips = 8 MB VRAM).
constexpr uint32_t kFrostStripWidth  = 4096;
constexpr uint32_t kFrostStripHeight = 256;
constexpr uint32_t kFrostGrainSize   = 256;
constexpr uint32_t kFrostCacheMagic   = 0x54535246u; // "FRST"
constexpr uint32_t kFrostCacheVersion = 4;

struct GeneratedFrostAssets {
    // Each strip is kFrostStripWidth * kFrostStripHeight RGBA8:
    //   R = facet normal X (128 = 0)
    //   G = facet normal Y (128 = 0)
    //   B = ice thickness (0..255)
    //   A = arrival time (0..255, 0=earliest freeze at edge, 255=latest tips)
    std::vector<uint8_t> strip0;
    std::vector<uint8_t> strip1;
    // Tileable 256x256 R8 micro-crystal grain texture
    std::vector<uint8_t> grain;

    uint32_t seed0 = 0x9E3779B9u;
    uint32_t seed1 = 0xC2B2AE35u;
    double   generationMs = 0.0;
    bool     loadedFromCache = false;
};

// Generates a single 4096x256 RGBA8 dendritic hoarfrost strip using:
// 1. Clustered edge nucleation + basal cold-bridge crust
// 2. Recursive 6-fold hex-symmetric fern dendrites (60-deg primary/secondary/tertiary needles)
// 3. Bucketed fast-marching front propagation over a hex-biased ridged cost field
// 4. Isolated frontier satellite crystals & frozen droplet beads
// 5. Faceted surface normal precomputation
void GenerateDendriticFrostStrip(
    uint32_t width,
    uint32_t height,
    uint32_t seed,
    std::vector<uint8_t>& outRgba8);

// Generates tileable 256x256 R8 micro-crystal grain texture.
void GenerateFrostGrainTexture(uint32_t size, uint32_t seed, std::vector<uint8_t>& outR8);

// Generates both strips (on 2 parallel threads) + grain, or loads from disk cache if valid.
bool LoadOrGenerateFrostAssets(
    GeneratedFrostAssets& outAssets,
    bool allowCache = true,
    const std::wstring& cachePathOverride = L"");

// Non-linear frost growth curve (fast initially, slowing toward 1.0 over ~15 min)
float ComputeNonLinearFrostGrowth(float linearProgress01);

// Computes effective growth after subtracting cursor wipe debt (regrows from wiped boundary inward)
float ComputeEffectiveFrostGrowth(float globalGrowth01, float wipeDebt01);

} // namespace snowling
