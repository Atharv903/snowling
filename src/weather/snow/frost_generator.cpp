#include "weather/snow/frost_generator.h"

#include <windows.h>
#include <shlobj.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <io.h>
#include <thread>

namespace snowling {

namespace {

constexpr float kPi = 3.14159265358979f;

uint32_t XorShift32(uint32_t& state) {
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return state;
}

float Rand01(uint32_t& state) {
    return static_cast<float>(XorShift32(state) & 0x00FFFFFFu) / 16777216.0f;
}

float RandRange(uint32_t& state, float lo, float hi) {
    return lo + (hi - lo) * Rand01(state);
}

uint32_t Hash2DPeriodic(int x, int y, int periodX, int periodY) {
    int px = ((x % periodX) + periodX) % periodX;
    int py = ((y % periodY) + periodY) % periodY;
    uint32_t h = static_cast<uint32_t>(px) * 374761393u + static_cast<uint32_t>(py) * 668265263u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return h ^ (h >> 16);
}

float HashFloatPeriodic(int x, int y, int px, int py) {
    return static_cast<float>(Hash2DPeriodic(x, y, px, py) & 0x00FFFFFFu) / 16777216.0f;
}

float ValueNoisePeriodic(float x, float y, int px, int py, uint32_t seedOffset) {
    int ix = static_cast<int>(std::floor(x));
    int iy = static_cast<int>(std::floor(y));
    float fx = x - static_cast<float>(ix);
    float fy = y - static_cast<float>(iy);
    float ux = fx * fx * (3.0f - 2.0f * fx);
    float uy = fy * fy * (3.0f - 2.0f * fy);

    int ox = static_cast<int>(seedOffset & 1023u);
    int oy = static_cast<int>((seedOffset >> 10) & 1023u);
    float a = HashFloatPeriodic(ix + ox,     iy + oy,     px, py);
    float b = HashFloatPeriodic(ix + 1 + ox, iy + oy,     px, py);
    float c = HashFloatPeriodic(ix + ox,     iy + 1 + oy, px, py);
    float d = HashFloatPeriodic(ix + 1 + ox, iy + 1 + oy, px, py);
    return (a * (1.0f - ux) + b * ux) * (1.0f - uy) + (c * (1.0f - ux) + d * ux) * uy;
}

// Ridged multi-octave noise periodic in X
float RidgedNoiseXPeriodic(float u, float v, int baseFreqX, int baseFreqY, uint32_t seed) {
    float sum = 0.0f;
    float amp = 0.55f;
    float fx = static_cast<float>(baseFreqX);
    float fy = static_cast<float>(baseFreqY);
    for (int oct = 0; oct < 3; ++oct) {
        float n = ValueNoisePeriodic(u * fx, v * fy, static_cast<int>(fx), static_cast<int>(fy) + 128, seed + oct * 37u);
        float ridge = 1.0f - std::abs(n * 2.0f - 1.0f);
        sum += ridge * ridge * amp;
        fx *= 2.0f;
        fy *= 2.0f;
        amp *= 0.5f;
    }
    return std::clamp(sum, 0.0f, 1.0f);
}

// Splat a sharp peaked crystal needle capsule wrapping periodically in X
void SplatCrystalBranch(
    std::vector<float>& skelHeight,
    std::vector<float>& skelArrival,
    int W, int H,
    float x0, float y0, float x1, float y1,
    float radius0, float radius1,
    float height0, float height1,
    float arr0, float arr1)
{
    float maxR = std::max(radius0, radius1) + 1.0f;
    int minY = std::max(0, static_cast<int>(std::floor(std::min(y0, y1) - maxR)));
    int maxY = std::min(H - 1, static_cast<int>(std::ceil(std::max(y0, y1) + maxR)));
    int minX = static_cast<int>(std::floor(std::min(x0, x1) - maxR));
    int maxX = static_cast<int>(std::ceil(std::max(x0, x1) + maxR));

    float bax = x1 - x0;
    float bay = y1 - y0;
    float baLenSq = std::max(1e-5f, bax * bax + bay * bay);
    float invBaLenSq = 1.0f / baLenSq;

    for (int y = minY; y <= maxY; ++y) {
        float py = static_cast<float>(y) + 0.5f;
        for (int xi = minX; xi <= maxX; ++xi) {
            float px = static_cast<float>(xi) + 0.5f;
            float t = std::clamp(((px - x0) * bax + (py - y0) * bay) * invBaLenSq, 0.0f, 1.0f);
            float cx = x0 + bax * t;
            float cy = y0 + bay * t;
            float dx = px - cx;
            float dy = py - cy;
            float rad = radius0 + (radius1 - radius0) * t;
            float distSq = dx * dx + dy * dy;
            if (distSq < rad * rad) {
                float dNorm = std::sqrt(distSq) / rad;
                // Fast faceted crystalline cross-section (matches pow(1-d, 0.72) without pow())
                float r1 = 1.0f - dNorm;
                float profile = r1 * (1.28f - 0.28f * r1);
                float h = (height0 + (height1 - height0) * t) * profile;
                float a = arr0 + (arr1 - arr0) * t + dNorm * 0.015f;

                int wx = ((xi % W) + W) % W;
                size_t idx = static_cast<size_t>(y) * W + static_cast<size_t>(wx);
                if (h > skelHeight[idx]) {
                    skelHeight[idx] = h;
                }
                if (a < skelArrival[idx]) {
                    skelArrival[idx] = a;
                }
            }
        }
    }
}

void SplatDropletBead(
    std::vector<float>& heightField,
    std::vector<float>& arrivalField,
    int W, int H,
    float cx, float cy, float radius, float arr)
{
    int minY = std::max(0, static_cast<int>(std::floor(cy - radius)));
    int maxY = std::min(H - 1, static_cast<int>(std::ceil(cy + radius)));
    int minX = static_cast<int>(std::floor(cx - radius));
    int maxX = static_cast<int>(std::ceil(cx + radius));

    for (int y = minY; y <= maxY; ++y) {
        for (int xi = minX; xi <= maxX; ++xi) {
            float dx = (static_cast<float>(xi) + 0.5f) - cx;
            float dy = (static_cast<float>(y) + 0.5f) - cy;
            float r2 = (dx * dx + dy * dy) / (radius * radius);
            if (r2 < 1.0f) {
                float dome = std::sqrt(1.0f - r2) * 0.72f;
                int wx = ((xi % W) + W) % W;
                size_t idx = static_cast<size_t>(y) * W + static_cast<size_t>(wx);
                if (dome > heightField[idx]) {
                    heightField[idx] = dome;
                }
                if (arr < arrivalField[idx]) {
                    arrivalField[idx] = arr;
                }
            }
        }
    }
}

void GrowFernDendrite(
    std::vector<float>& skelHeight,
    std::vector<float>& skelArrival,
    int W, int H,
    float startX, float startY,
    float angleRad,
    float length,
    float baseRadius,
    float baseHeight,
    float arrStart,
    float arrSpan,
    int depth,
    uint32_t& rng)
{
    if (length < 3.0f || depth > 2) return;

    const int segs = std::max(3, static_cast<int>(std::ceil(length / 7.5f)));
    const float segLen = length / static_cast<float>(segs);

    float x = startX;
    float y = startY;
    float curAngle = angleRad;
    const float curveBias = RandRange(rng, -0.022f, 0.022f);

    for (int s = 0; s < segs; ++s) {
        float t0 = static_cast<float>(s) / static_cast<float>(segs);
        float t1 = static_cast<float>(s + 1) / static_cast<float>(segs);

        curAngle += curveBias + RandRange(rng, -0.018f, 0.018f);
        float nx = x + std::cos(curAngle) * segLen;
        float ny = y + std::sin(curAngle) * segLen;
        if (ny < 0.0f || ny >= static_cast<float>(H - 2)) break;

        float r0 = baseRadius * (1.0f - 0.60f * t0);
        float r1 = baseRadius * (1.0f - 0.60f * t1);
        float h0 = baseHeight * (1.0f - 0.28f * t0);
        float h1 = baseHeight * (1.0f - 0.28f * t1);
        float a0 = arrStart + arrSpan * t0;
        float a1 = arrStart + arrSpan * t1;

        SplatCrystalBranch(skelHeight, skelArrival, W, H, x, y, nx, ny, r0, r1, h0, h1, a0, a1);

        // Spawn ~60-degree side branches tapering shorter toward the tip
        if (depth < 2) {
            float taper = 1.0f - t0 * 0.76f;
            float subLenBase = length * (depth == 0 ? 0.42f : 0.46f) * taper;
            if (subLenBase >= 4.0f) {
                for (int side = -1; side <= 1; side += 2) {
                    if (Rand01(rng) < (depth == 0 ? 0.94f : 0.82f)) {
                        float hexOff = static_cast<float>(side) * (kPi / 3.0f) + RandRange(rng, -0.06f, 0.06f);
                        float subLen = subLenBase * RandRange(rng, 0.78f, 1.18f);
                        GrowFernDendrite(
                            skelHeight, skelArrival, W, H,
                            (x + nx) * 0.5f, (y + ny) * 0.5f,
                            curAngle + hexOff,
                            subLen,
                            std::max(1.25f, r0 * 0.66f),
                            h0 * 0.88f,
                            a0, arrSpan * 0.40f * taper,
                            depth + 1, rng);
                    }
                }
            }
        }

        x = nx;
        y = ny;
    }
}

uint32_t ComputeCrc32(const uint8_t* data, size_t len) {
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < len; ++i) {
        h ^= data[i];
        h *= 16777619u;
    }
    return h;
}

std::wstring GetDefaultFrostCachePath() {
    PWSTR localAppData = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &localAppData)) && localAppData) {
        std::wstring dir = std::wstring(localAppData) + L"\\Snowling";
        CoTaskMemFree(localAppData);
        CreateDirectoryW(dir.c_str(), nullptr);
        dir += L"\\cache";
        CreateDirectoryW(dir.c_str(), nullptr);
        return dir + L"\\frost_v2.bin";
    }
    return {};
}

struct FrostCacheHeader {
    uint32_t magic;
    uint32_t version;
    uint32_t width;
    uint32_t height;
    uint32_t grainSize;
    uint32_t seed0;
    uint32_t seed1;
    uint32_t checksum;
};

} // namespace

void GenerateDendriticFrostStrip(
    uint32_t width,
    uint32_t height,
    uint32_t seed,
    std::vector<uint8_t>& outRgba8)
{
    const int W = static_cast<int>(width);
    const int H = static_cast<int>(height);
    const size_t total = static_cast<size_t>(W) * H;
    uint32_t rng = seed ? seed : 0x9E3779B9u;

    std::vector<float> skelHeight(total, 0.0f);
    std::vector<float> skelArrival(total, 2.0f);

    // 1. Clustered nucleation sites along the cold edge (periodic in X) with organic bare bays
    const int clusterCount = std::max(10, W / 110);
    std::vector<float> clusterCenters(clusterCount);
    std::vector<float> clusterStrength(clusterCount);
    for (int c = 0; c < clusterCount; ++c) {
        clusterCenters[c] = (static_cast<float>(c) + RandRange(rng, 0.12f, 0.88f)) * (static_cast<float>(W) / clusterCount);
        // ~28% weak bare-patch bays vs strong dense crystal plume clusters
        clusterStrength[c] = (Rand01(rng) < 0.28f) ? RandRange(rng, 0.18f, 0.38f) : RandRange(rng, 0.78f, 1.24f);
    }

    // 2. Grow primary 6-fold hex fern trunks from nucleation clusters (scaled proportionally to H)
    const float hScale = std::clamp(static_cast<float>(H) / 256.0f, 0.35f, 2.0f);
    const int numTrunks = std::max(18, (W * 155) / 4096);
    for (int i = 0; i < numTrunks; ++i) {
        int c = static_cast<int>(XorShift32(rng) % static_cast<uint32_t>(clusterCount));
        float jitter = RandRange(rng, -52.0f * hScale, 52.0f * hScale);
        float sx = std::fmod(clusterCenters[c] + jitter + static_cast<float>(W), static_cast<float>(W));
        float sy = RandRange(rng, 0.0f, 14.0f * hScale);

        // Hex-quantized primary direction inward (60-deg & 30-deg crystal axes + slight jitter)
        static constexpr float kAngles[] = {
            kPi * 0.5f,
            kPi * 0.5f - kPi / 6.0f,
            kPi * 0.5f + kPi / 6.0f,
            kPi * 0.5f - kPi / 3.0f,
            kPi * 0.5f + kPi / 3.0f,
        };
        float baseAng = kAngles[XorShift32(rng) % 5u] + RandRange(rng, -0.09f, 0.09f);
        float reach = RandRange(rng, static_cast<float>(H) * 0.28f, static_cast<float>(H) * 0.94f) * clusterStrength[c];
        reach = std::min(reach, static_cast<float>(H) * 0.95f);
        float arrStart = RandRange(rng, 0.01f, 0.14f);
        float arrSpan = std::clamp(reach / static_cast<float>(H) * 0.80f, 0.20f, 0.78f);

        GrowFernDendrite(
            skelHeight, skelArrival, W, H,
            sx, sy, baseAng, reach,
            RandRange(rng, 3.8f, 5.8f) * hScale,
            RandRange(rng, 0.85f, 1.0f),
            arrStart, arrSpan,
            0, rng);
    }

    // 3. Build hex-anisotropic cost field (1/4-res noise upsampled 16x faster) and run bucketed Dijkstra
    std::vector<float> arrival(total, 1.5f);
    std::vector<float> plateNoise(total, 0.0f);

    constexpr int kBuckets = 1024;
    std::vector<std::vector<uint32_t>> buckets(kBuckets);
    for (auto& b : buckets) b.reserve(512);

    auto pushBucket = [&](uint32_t idx, float arr) {
        int b = std::clamp(static_cast<int>(arr * (kBuckets - 1)), 0, kBuckets - 1);
        buckets[b].push_back(idx);
    };

    const int cw = std::max(16, W / 4);
    const int ch = std::max(8, H / 4);
    std::vector<float> coarsePlate(static_cast<size_t>(cw) * ch);
    std::vector<float> coarseBare(static_cast<size_t>(cw) * ch);
    for (int cy = 0; cy < ch; ++cy) {
        float v = static_cast<float>(cy) / static_cast<float>(ch);
        for (int cx = 0; cx < cw; ++cx) {
            float u = static_cast<float>(cx) / static_cast<float>(cw);
            float warpU = u + (ValueNoisePeriodic(u * 24.0f, v * 3.0f, 24, 16, seed + 11u) - 0.5f) * 0.015f;
            float warpV = v + (ValueNoisePeriodic(u * 24.0f, v * 3.0f, 24, 16, seed + 79u) - 0.5f) * 0.09f;
            float r0 = RidgedNoiseXPeriodic(warpU, warpV, 48, 8, seed + 101u);
            float r1 = RidgedNoiseXPeriodic(warpU + warpV * 0.14f, warpV * 0.866f, 64, 10, seed + 211u);
            size_t cIdx = static_cast<size_t>(cy) * cw + static_cast<size_t>(cx);
            coarsePlate[cIdx] = r0 * 0.55f + r1 * 0.45f;
            coarseBare[cIdx] = ValueNoisePeriodic(u * 16.0f, v * 2.2f, 16, 16, seed + 313u);
        }
    }

    const float invW = 1.0f / static_cast<float>(W);
    const float invH = 1.0f / static_cast<float>(H);

    // Precompute cost & seed basal cold-bridge crust along y=0
    std::vector<float> cost(total, 1.0f);
    for (int y = 0; y < H; ++y) {
        float fy = (static_cast<float>(y) * invH) * static_cast<float>(ch - 1);
        int y0 = std::min(ch - 1, static_cast<int>(fy));
        int y1 = std::min(ch - 1, y0 + 1);
        float ty = fy - static_cast<float>(y0);
        for (int x = 0; x < W; ++x) {
            float fx = (static_cast<float>(x) * invW) * static_cast<float>(cw);
            int x0 = static_cast<int>(fx) % cw;
            int x1 = (x0 + 1) % cw;
            float tx = fx - std::floor(fx);

            size_t i00 = static_cast<size_t>(y0) * cw + x0;
            size_t i10 = static_cast<size_t>(y0) * cw + x1;
            size_t i01 = static_cast<size_t>(y1) * cw + x0;
            size_t i11 = static_cast<size_t>(y1) * cw + x1;
            float plate = (coarsePlate[i00] * (1.0f - tx) + coarsePlate[i10] * tx) * (1.0f - ty)
                        + (coarsePlate[i01] * (1.0f - tx) + coarsePlate[i11] * tx) * ty;
            float bare  = (coarseBare[i00]  * (1.0f - tx) + coarseBare[i10]  * tx) * (1.0f - ty)
                        + (coarseBare[i01]  * (1.0f - tx) + coarseBare[i11]  * tx) * ty;

            size_t idx = static_cast<size_t>(y) * W + static_cast<size_t>(x);
            plateNoise[idx] = plate;

            float c = 0.0060f + (1.0f - plate) * 0.0135f + (bare > 0.60f ? 0.024f : 0.0f);
            if (skelHeight[idx] > 0.05f) {
                c *= 0.24f;
            }
            cost[idx] = c;

            float edgeJagged = (4.0f + plate * 20.0f + std::max(0.0f, 0.65f - bare) * 28.0f) * hScale;
            if (static_cast<float>(y) <= edgeJagged) {
                float seedArr = std::clamp(static_cast<float>(y) / (42.0f * hScale), 0.0f, 0.15f);
                arrival[idx] = seedArr;
                pushBucket(static_cast<uint32_t>(idx), seedArr);
            }
            if (skelArrival[idx] < arrival[idx] && skelArrival[idx] < 0.85f) {
                arrival[idx] = skelArrival[idx];
                pushBucket(static_cast<uint32_t>(idx), skelArrival[idx]);
            }
        }
    }

    // Propagate via bucketed Dijkstra (8-neighbor with anisotropic hex edge preference)
    static constexpr int kDx[8] = { -1, 1, 0, 0, -1, 1, -1, 1 };
    static constexpr int kDy[8] = {  0, 0,-1, 1, -1,-1,  1, 1 };
    static constexpr float kDist[8] = { 1.0f, 1.0f, 1.0f, 1.0f, 1.4142f, 1.4142f, 1.4142f, 1.4142f };

    for (int b = 0; b < kBuckets; ++b) {
        auto& q = buckets[b];
        for (size_t qi = 0; qi < q.size(); ++qi) {
            uint32_t idx = q[qi];
            float curArr = arrival[idx];
            if (curArr > (static_cast<float>(b + 1) / static_cast<float>(kBuckets))) {
                continue;
            }

            int x = static_cast<int>(idx % static_cast<uint32_t>(W));
            int y = static_cast<int>(idx / static_cast<uint32_t>(W));

            for (int n = 0; n < 8; ++n) {
                int ny = y + kDy[n];
                if (ny < 0 || ny >= H) continue;
                int nx = x + kDx[n];
                if (nx < 0) nx += W;
                else if (nx >= W) nx -= W;

                size_t nIdx = static_cast<size_t>(ny) * W + static_cast<size_t>(nx);
                float nextArr = curArr + cost[nIdx] * kDist[n];
                if (nextArr < arrival[nIdx] && nextArr < 1.0f) {
                    arrival[nIdx] = nextArr;
                    pushBucket(static_cast<uint32_t>(nIdx), nextArr);
                }
            }
        }
        std::vector<uint32_t>().swap(q); // Free bucket memory progressively
    }

    // 4. Synthesize faceted ice thickness (B) and normalize arrival (A)
    std::vector<float> thickness(total, 0.0f);
    for (int y = 0; y < H; ++y) {
        float v = static_cast<float>(y) * invH;
        for (int x = 0; x < W; ++x) {
            size_t idx = static_cast<size_t>(y) * W + static_cast<size_t>(x);
            float arr = std::min(arrival[idx], skelArrival[idx]);
            arrival[idx] = std::clamp(arr, 0.0f, 1.0f);

            if (arr >= 0.995f && skelHeight[idx] <= 0.02f) {
                thickness[idx] = 0.0f;
                continue;
            }

            // Irregular cold-bridge basal crust + crisp crystal plates + prominent fern dendrites
            float edgeDepth = 0.09f + plateNoise[idx] * 0.18f;
            float basal = std::clamp(1.0f - v / edgeDepth, 0.0f, 1.0f);
            float pVal = plateNoise[idx];
            float plateThick = pVal * (0.45f + 0.55f * pVal) * std::max(0.0f, 1.0f - v * 0.88f) * 0.72f;
            float frondThick = skelHeight[idx];
            float frontierFade = std::clamp((1.0f - arr) * 2.4f, 0.0f, 1.0f);

            float h = std::max({ basal * 0.96f, plateThick * frontierFade, frondThick });
            thickness[idx] = std::clamp(h, 0.0f, 1.0f);
        }
    }

    // 5. Add sparse isolated satellite micro-crystals & frozen droplet beads near the frontier
    const int numSatellites = std::max(60, (W * 340) / 4096);
    for (int s = 0; s < numSatellites; ++s) {
        float sx = RandRange(rng, 0.0f, static_cast<float>(W));
        float sy = RandRange(rng, static_cast<float>(H) * 0.30f, static_cast<float>(H) * 0.94f);
        float arr = std::clamp(sy / static_cast<float>(H) + RandRange(rng, -0.05f, 0.08f), 0.52f, 0.97f);
        if ((s % 3) == 0) {
            // Tiny frozen droplet bead
            SplatDropletBead(thickness, arrival, W, H, sx, sy, RandRange(rng, 2.2f, 4.2f), arr);
        } else {
            // Tiny 6-arm star crystal
            float rArm = RandRange(rng, 5.5f, 12.5f);
            float baseAng = RandRange(rng, 0.0f, kPi / 3.0f);
            for (int arm = 0; arm < 6; ++arm) {
                float ang = baseAng + static_cast<float>(arm) * (kPi / 3.0f);
                SplatCrystalBranch(
                    thickness, arrival, W, H,
                    sx, sy, sx + std::cos(ang) * rArm, sy + std::sin(ang) * rArm,
                    1.65f, 0.65f, 0.76f, 0.32f, arr, std::min(0.99f, arr + 0.03f));
            }
        }
    }

    // 6. Precompute crisp facet normals (RG) from thickness field and pack RGBA8
    outRgba8.resize(total * 4);
    for (int y = 0; y < H; ++y) {
        int ym = std::max(0, y - 1);
        int yp = std::min(H - 1, y + 1);
        for (int x = 0; x < W; ++x) {
            int xm = (x - 1 + W) % W;
            int xp = (x + 1) % W;

            float hl = thickness[static_cast<size_t>(y)  * W + xm];
            float hr = thickness[static_cast<size_t>(y)  * W + xp];
            float hu = thickness[static_cast<size_t>(ym) * W + x];
            float hd = thickness[static_cast<size_t>(yp) * W + x];

            float dx = (hl - hr) * 4.2f;
            float dy = (hu - hd) * 4.2f;
            float invLen = 1.0f / std::sqrt(dx * dx + dy * dy + 1.0f);
            float nx = dx * invLen;
            float ny = dy * invLen;

            size_t idx = static_cast<size_t>(y) * W + static_cast<size_t>(x);
            size_t outOff = idx * 4;
            outRgba8[outOff + 0] = static_cast<uint8_t>(std::lround(std::clamp(nx * 0.5f + 0.5f, 0.0f, 1.0f) * 255.0f));
            outRgba8[outOff + 1] = static_cast<uint8_t>(std::lround(std::clamp(ny * 0.5f + 0.5f, 0.0f, 1.0f) * 255.0f));
            outRgba8[outOff + 2] = static_cast<uint8_t>(std::lround(thickness[idx] * 255.0f));
            outRgba8[outOff + 3] = static_cast<uint8_t>(std::lround(std::clamp(arrival[idx], 0.0f, 1.0f) * 255.0f));
        }
    }
}

void GenerateFrostGrainTexture(uint32_t size, uint32_t seed, std::vector<uint8_t>& outR8) {
    const int S = static_cast<int>(size);
    outR8.resize(static_cast<size_t>(S) * S);
    for (int y = 0; y < S; ++y) {
        for (int x = 0; x < S; ++x) {
            float u = static_cast<float>(x) / static_cast<float>(S);
            float v = static_cast<float>(y) / static_cast<float>(S);
            float fine = HashFloatPeriodic(x, y, S, S);
            float cell = RidgedNoiseXPeriodic(u, v, 24, 24, seed + 55u);
            // Sparkly micro-crystal speckles + fine crystalline facet grain
            float g = (fine > 0.92f) ? 1.0f : (fine * 0.45f + cell * 0.55f);
            outR8[static_cast<size_t>(y) * S + x] = static_cast<uint8_t>(std::lround(std::clamp(g, 0.0f, 1.0f) * 255.0f));
        }
    }
}

bool LoadOrGenerateFrostAssets(
    GeneratedFrostAssets& outAssets,
    bool allowCache,
    const std::wstring& cachePathOverride)
{
    const auto t0 = std::chrono::steady_clock::now();
    std::wstring cachePath = cachePathOverride.empty() ? GetDefaultFrostCachePath() : cachePathOverride;

    const size_t stripBytes = static_cast<size_t>(kFrostStripWidth) * kFrostStripHeight * 4;
    const size_t grainBytes = static_cast<size_t>(kFrostGrainSize) * kFrostGrainSize;

    if (allowCache && !cachePath.empty()) {
        bool cacheValid = false;
        FILE* f = nullptr;
        if (_wfopen_s(&f, cachePath.c_str(), L"rb") == 0 && f) {
            const __int64 fileLen = _filelengthi64(_fileno(f));
            const size_t expectedTotal = sizeof(FrostCacheHeader) + stripBytes * 2u + grainBytes;
            FrostCacheHeader hdr{};
            if (fileLen == static_cast<__int64>(expectedTotal) &&
                fread(&hdr, sizeof(hdr), 1, f) == 1 &&
                hdr.magic == kFrostCacheMagic &&
                hdr.version == kFrostCacheVersion &&
                hdr.width == kFrostStripWidth &&
                hdr.height == kFrostStripHeight &&
                hdr.grainSize == kFrostGrainSize &&
                hdr.seed0 == outAssets.seed0 &&
                hdr.seed1 == outAssets.seed1)
            {
                outAssets.strip0.resize(stripBytes);
                outAssets.strip1.resize(stripBytes);
                outAssets.grain.resize(grainBytes);
                size_t r0 = fread(outAssets.strip0.data(), 1, stripBytes, f);
                size_t r1 = fread(outAssets.strip1.data(), 1, stripBytes, f);
                size_t rg = fread(outAssets.grain.data(), 1, grainBytes, f);
                if (r0 == stripBytes && r1 == stripBytes && rg == grainBytes) {
                    uint32_t crc = ComputeCrc32(outAssets.strip0.data(), stripBytes)
                                 ^ ComputeCrc32(outAssets.strip1.data(), stripBytes)
                                 ^ ComputeCrc32(outAssets.grain.data(), grainBytes);
                    if (crc == hdr.checksum) {
                        cacheValid = true;
                    }
                }
            }
            fclose(f);
            if (cacheValid) {
                outAssets.loadedFromCache = true;
                outAssets.generationMs = std::chrono::duration<double, std::milli>(
                    std::chrono::steady_clock::now() - t0).count();
                return true;
            }
            // Corrupt, truncated, or stale cache: purge and regenerate cleanly
            outAssets.strip0.clear();
            outAssets.strip1.clear();
            outAssets.grain.clear();
            DeleteFileW(cachePath.c_str());
        }
    }

    // Cache miss -> generate both 4096x256 strips in parallel on 2 worker threads + grain
    std::thread tStrip0([&]() {
        GenerateDendriticFrostStrip(kFrostStripWidth, kFrostStripHeight, outAssets.seed0, outAssets.strip0);
    });
    std::thread tStrip1([&]() {
        GenerateDendriticFrostStrip(kFrostStripWidth, kFrostStripHeight, outAssets.seed1, outAssets.strip1);
    });
    GenerateFrostGrainTexture(kFrostGrainSize, outAssets.seed0 ^ 0xA5A55A5Au, outAssets.grain);
    tStrip0.join();
    tStrip1.join();

    outAssets.loadedFromCache = false;
    outAssets.generationMs = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - t0).count();

    if (allowCache && !cachePath.empty()) {
        FrostCacheHeader hdr{};
        hdr.magic     = kFrostCacheMagic;
        hdr.version   = kFrostCacheVersion;
        hdr.width     = kFrostStripWidth;
        hdr.height    = kFrostStripHeight;
        hdr.grainSize = kFrostGrainSize;
        hdr.seed0     = outAssets.seed0;
        hdr.seed1     = outAssets.seed1;
        hdr.checksum  = ComputeCrc32(outAssets.strip0.data(), stripBytes)
                      ^ ComputeCrc32(outAssets.strip1.data(), stripBytes)
                      ^ ComputeCrc32(outAssets.grain.data(), grainBytes);

        std::wstring tmp = cachePath + L".tmp";
        FILE* f = nullptr;
        if (_wfopen_s(&f, tmp.c_str(), L"wb") == 0 && f) {
            fwrite(&hdr, sizeof(hdr), 1, f);
            fwrite(outAssets.strip0.data(), 1, stripBytes, f);
            fwrite(outAssets.strip1.data(), 1, stripBytes, f);
            fwrite(outAssets.grain.data(), 1, grainBytes, f);
            fclose(f);
            MoveFileExW(tmp.c_str(), cachePath.c_str(), MOVEFILE_REPLACE_EXISTING);
        }
    }
    return true;
}

float ComputeNonLinearFrostGrowth(float linearProgress01) {
    float t = std::clamp(linearProgress01, 0.0f, 1.0f);
    // Fast initial nucleation/branching, slowing gracefully toward full growth
    return 1.0f - std::pow(1.0f - t, 2.2f);
}

float ComputeEffectiveFrostGrowth(float globalGrowth01, float wipeDebt01) {
    return std::clamp(globalGrowth01 - std::clamp(wipeDebt01, 0.0f, 1.0f), 0.0f, 1.0f);
}

} // namespace snowling
