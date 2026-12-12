#include "weather/snow/flake_sim.h"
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
float RandRange(uint32_t& state, float lo, float hi) {
    return lo + (hi - lo) * Rand01(state);
}
} // namespace

void LandingFlakeSOA::Reserve(size_t n) {
    xDip.reserve(n);
    yDip.reserve(n);
    speedDip.reserve(n);
    sizeDip.reserve(n);
    swayAmp.reserve(n);
    swayFreq.reserve(n);
    phase.reserve(n);
    sprite.reserve(n);
    alphaByte.reserve(n);
}

void LandingFlakeSOA::ResizeAndSeed(size_t n, float widthDip, float heightDip, uint32_t& rng) {
    Reserve(n);
    xDip.resize(n);
    yDip.resize(n);
    speedDip.resize(n);
    sizeDip.resize(n);
    swayAmp.resize(n);
    swayFreq.resize(n);
    phase.resize(n);
    sprite.resize(n);
    alphaByte.resize(n);

    for (size_t i = 0; i < n; ++i) {
        xDip[i]      = RandRange(rng, 0.0f, std::max(1.0f, widthDip));
        yDip[i]      = RandRange(rng, -heightDip, heightDip);
        speedDip[i]  = RandRange(rng, 45.0f, 75.0f);
        sizeDip[i]   = RandRange(rng, 3.5f, 6.2f);
        swayAmp[i]   = RandRange(rng, 6.0f, 22.0f);
        swayFreq[i]  = RandRange(rng, 0.5f, 1.5f);
        phase[i]     = RandRange(rng, 0.0f, 6.2831853f);
        sprite[i]    = (Rand01(rng) < 0.22f) ? 1u : 0u;
        alphaByte[i] = static_cast<uint8_t>(std::lround(RandRange(rng, 0.70f, 0.95f) * 255.0f));
    }
}

void ParticlePool::Init() {
    xDip.resize(kMaxParticles);
    yDip.resize(kMaxParticles);
    vxDip.resize(kMaxParticles);
    vyDip.resize(kMaxParticles);
    sizeDip.resize(kMaxParticles);
    life.resize(kMaxParticles);
    maxLife.resize(kMaxParticles);
    colorRgb.resize(kMaxParticles);
    activeCount = 0;
}

void ParticlePool::Spawn(float x, float y, float vx, float vy, float size, float lifeSec, uint32_t rgb) {
    if (activeCount >= kMaxParticles) {
        return;
    }
    const size_t i = activeCount++;
    xDip[i]     = x;
    yDip[i]     = y;
    vxDip[i]    = vx;
    vyDip[i]    = vy;
    sizeDip[i]  = size;
    life[i]     = 0.0f;
    maxLife[i]  = std::max(0.05f, lifeSec);
    colorRgb[i] = rgb;
}

void ParticlePool::Update(float dt, float gravityDip, float windDip) {
    for (size_t i = 0; i < activeCount;) {
        life[i] += dt;
        if (life[i] >= maxLife[i]) {
            --activeCount;
            if (i < activeCount) {
                xDip[i]     = xDip[activeCount];
                yDip[i]     = yDip[activeCount];
                vxDip[i]    = vxDip[activeCount];
                vyDip[i]    = vyDip[activeCount];
                sizeDip[i]  = sizeDip[activeCount];
                life[i]     = life[activeCount];
                maxLife[i]  = maxLife[activeCount];
                colorRgb[i] = colorRgb[activeCount];
            }
            continue;
        }
        vxDip[i] += (windDip * 0.45f - vxDip[i] * 1.4f) * dt;
        vyDip[i] += gravityDip * dt;
        xDip[i]  += vxDip[i] * dt;
        yDip[i]  += vyDip[i] * dt;
        ++i;
    }
}

void WindSystem::Reset(uint32_t& rng) {
    baseTime = 0.0f;
    currentWindDipPerSec = 0.0f;
    windOffsetDip = 0.0;
    gustPhase = GustPhase::Idle;
    gustTimer = 0.0f;
    gustFactor = 0.0f;
    nextGustDelay = RandRange(rng, 45.0f, 120.0f);
    gustDirection = (Rand01(rng) < 0.5f) ? -1.0f : 1.0f;
}

void WindSystem::Update(float dt, bool gustsEnabled, uint32_t& rng) {
    baseTime += dt;

    // Smooth low-frequency ambient breeze
    float ambient = std::sin(baseTime * 0.13f) * 14.0f
                  + std::sin(baseTime * 0.047f + 1.3f) * 10.0f;

    if (!gustsEnabled) {
        gustPhase = GustPhase::Idle;
        gustFactor = 0.0f;
    } else {
        gustTimer += dt;
        switch (gustPhase) {
        case GustPhase::Idle:
            gustFactor = 0.0f;
            if (gustTimer >= nextGustDelay) {
                gustPhase = GustPhase::Ramp;
                gustTimer = 0.0f;
                gustDirection = (Rand01(rng) < 0.35f) ? -1.0f : 1.0f;
                gustPeakWind = RandRange(rng, 105.0f, 165.0f);
            }
            break;
        case GustPhase::Ramp: // 1.5s ramp
            gustFactor = std::min(1.0f, gustTimer / 1.5f);
            gustFactor = gustFactor * gustFactor * (3.0f - 2.0f * gustFactor);
            if (gustTimer >= 1.5f) {
                gustPhase = GustPhase::Hold;
                gustTimer = 0.0f;
                gustFactor = 1.0f;
            }
            break;
        case GustPhase::Hold: // 2.0s hold
            gustFactor = 1.0f;
            if (gustTimer >= 2.0f) {
                gustPhase = GustPhase::Decay;
                gustTimer = 0.0f;
            }
            break;
        case GustPhase::Decay: // 3.0s decay
            gustFactor = 1.0f - std::min(1.0f, gustTimer / 3.0f);
            gustFactor = gustFactor * gustFactor;
            if (gustTimer >= 3.0f) {
                gustPhase = GustPhase::Idle;
                gustTimer = 0.0f;
                gustFactor = 0.0f;
                nextGustDelay = RandRange(rng, 45.0f, 120.0f);
            }
            break;
        }
    }

    currentWindDipPerSec = ambient + gustDirection * gustPeakWind * gustFactor;
    windOffsetDip = std::fmod(windOffsetDip + static_cast<double>(currentWindDipPerSec) * dt, 16384.0);
}

void TaskbarBird::Reset() {
    active = false;
    prints.clear();
    prints.reserve(32);
}

void TaskbarBird::Update(
    float dt,
    bool enabled,
    float tbWidthDip,
    float tbTopDip,
    const LedgeHeightmap* tbHm,
    uint32_t& rng)
{
    // Fade existing footprints regardless
    for (size_t i = 0; i < prints.size();) {
        prints[i].life += dt;
        if (prints[i].life >= 6.0f) {
            prints[i] = prints.back();
            prints.pop_back();
        } else {
            ++i;
        }
    }

    if (!enabled || !tbHm || tbWidthDip < 200.0f) {
        active = false;
        return;
    }

    if (!active) {
        if (tbHm->TotalSnowMass() > 150.0f) {
            active = true;
            xDip = RandRange(rng, 60.0f, tbWidthDip - 60.0f);
            facing = (Rand01(rng) < 0.5f) ? 1.0f : -1.0f;
            pauseTimer = 1.0f;
            hopTimer = 0.0f;
            hopHeight = 0.0f;
        } else {
            return;
        }
    }

    float snowH = tbHm->SampleHeightDip(xDip);
    yDip = tbTopDip - snowH;

    if (pauseTimer > 0.0f) {
        pauseTimer -= dt;
        hopHeight = 0.0f;
        if (pauseTimer <= 0.0f) {
            // Start a little hop!
            hopTimer = 0.28f;
            if (xDip < 50.0f) facing = 1.0f;
            else if (xDip > tbWidthDip - 50.0f) facing = -1.0f;
            else if (Rand01(rng) < 0.25f) facing = -facing;
            vxDip = facing * RandRange(rng, 32.0f, 50.0f);
        }
    } else if (hopTimer > 0.0f) {
        hopTimer -= dt;
        float t = 1.0f - std::max(0.0f, hopTimer / 0.28f);
        hopHeight = std::sin(t * 3.14159265f) * 6.5f;
        xDip = std::clamp(xDip + vxDip * dt, 30.0f, tbWidthDip - 30.0f);
        if (hopTimer <= 0.0f) {
            hopHeight = 0.0f;
            pauseTimer = RandRange(rng, 0.25f, 1.8f);
            if (snowH > 1.5f && prints.size() < 32) {
                prints.push_back({ xDip, tbTopDip - snowH, 0.0f });
            }
        }
    }
}

} // namespace snowling
