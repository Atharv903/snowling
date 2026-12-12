#pragma once

#include <cstdint>
#include <vector>

namespace snowling {

struct MonitorInfo;
struct TrackedWindow;
struct LedgeHeightmap;

// Struct-of-Arrays (SOA) pool for CPU-simulated landing-capable MID flakes.
// Zero per-frame heap allocations; capacity is reserved once per monitor.
struct LandingFlakeSOA {
    std::vector<float>    xDip;
    std::vector<float>    yDip;
    std::vector<float>    speedDip;
    std::vector<float>    sizeDip;
    std::vector<float>    swayAmp;
    std::vector<float>    swayFreq;
    std::vector<float>    phase;
    std::vector<uint32_t> sprite; // 0=dot, 1=crystal
    std::vector<uint8_t>  alphaByte;

    void Reserve(size_t n);
    void ResizeAndSeed(size_t n, float widthDip, float heightDip, uint32_t& rng);
};

// Pooled transient snow/puff/ice/water particles (gust powder, window shed, close poof,
// snowman drain, icicle shards, frost thaw droplets).
struct ParticlePool {
    static constexpr size_t kMaxParticles = 512;

    std::vector<float>    xDip;
    std::vector<float>    yDip;
    std::vector<float>    vxDip;
    std::vector<float>    vyDip;
    std::vector<float>    sizeDip;
    std::vector<float>    life;
    std::vector<float>    maxLife;
    std::vector<uint32_t> colorRgb; // packed 0x00RRGGBB (or 0xFFFFFF for snow)
    size_t                activeCount = 0;

    void Init();
    void Clear() { activeCount = 0; }
    void Spawn(float x, float y, float vx, float vy, float size, float lifeSec, uint32_t rgb = 0xFFFFFFu);
    void Update(float dt, float gravityDip, float windDip);
};

// Smooth low-frequency wind + periodic gusts (every 45-120s: 1.5s ramp, 2s hold, 3s decay).
struct WindSystem {
    float  baseTime = 0.0f;
    float  currentWindDipPerSec = 0.0f;
    double windOffsetDip = 0.0;

    enum class GustPhase : uint8_t { Idle, Ramp, Hold, Decay };
    GustPhase gustPhase = GustPhase::Idle;
    float     gustTimer = 0.0f;
    float     nextGustDelay = 55.0f;
    float     gustDirection = 1.0f;
    float     gustPeakWind = 140.0f;
    float     gustFactor = 0.0f; // 0..1

    void Update(float dt, bool gustsEnabled, uint32_t& rng);
    void Reset(uint32_t& rng);
};

// Stretch quirk: tiny bird hopping along the taskbar snow, leaving fading footprints.
struct TaskbarBird {
    bool  active = false;
    float xDip = 0.0f;
    float yDip = 0.0f;
    float vxDip = 0.0f;
    float hopHeight = 0.0f;
    float hopTimer = 0.0f;
    float pauseTimer = 1.5f;
    float facing = 1.0f;

    struct Footprint {
        float xDip = 0.0f;
        float yDip = 0.0f;
        float life = 0.0f;
    };
    std::vector<Footprint> prints;

    void Reset();
    void Update(float dt, bool enabled, float tbWidthDip, float tbTopDip, const LedgeHeightmap* tbHm, uint32_t& rng);
};

} // namespace snowling
