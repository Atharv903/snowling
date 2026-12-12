#include "weather/snow/snowman.h"
#include "weather/snow/ledge_heightmap.h"

#include <algorithm>
#include <cmath>

namespace snowling {

namespace {

constexpr SeasonalRule kSeasonalRules[] = {
    { 12, 24, 26, SeasonalAccessory::SantaHat },
    {  1,  1,  1, SeasonalAccessory::PartyHat },
};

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

SeasonalAccessory PickSeasonalAccessory(uint16_t month, uint16_t day) {
    for (const auto& r : kSeasonalRules) {
        if (month == r.month && day >= r.dayStart && day <= r.dayEnd) {
            return r.accessory;
        }
    }
    return SeasonalAccessory::Beanie;
}

void SnowmanEntity::ResetToHidden() {
    state = SnowmanBuildState::Hidden;
    stateTimer = 0.0f;
    bottomScale = middleScale = headScale = 0.0f;
    faceProgress = armsScarfProgress = meltProgress = 0.0f;
    hopOffsetDip = hopVelocity = 0.0f;
    snowCapDip = 0.0f;
    cursorLingerSec = 0.0f;
    isWaving = false;
    tadaSparklePending = false;
    stateDirtyForDisk = true;
}

void SnowmanEntity::RestoreBuilt(float x, const std::wstring& deviceName) {
    state = SnowmanBuildState::Idle;
    stateTimer = 0.0f;
    xDip = x;
    monitorDevice = deviceName;
    bottomScale = middleScale = headScale = 1.0f;
    faceProgress = armsScarfProgress = 1.0f;
    meltProgress = 0.0f;
    for (int i = 0; i < kScarfNodes; ++i) {
        scarfX[i] = scarfPrevX[i] = xDip + static_cast<float>(i) * 5.0f;
        scarfY[i] = scarfPrevY[i] = baseYDip - 58.0f + static_cast<float>(i) * 1.5f;
    }
}

void SnowmanEntity::StartBuild(float x, float y, const std::wstring& deviceName) {
    ResetToHidden();
    state = SnowmanBuildState::Draining;
    xDip = x;
    baseYDip = y;
    monitorDevice = deviceName;
    for (int i = 0; i < kScarfNodes; ++i) {
        scarfX[i] = scarfPrevX[i] = xDip + static_cast<float>(i) * 5.0f;
        scarfY[i] = scarfPrevY[i] = baseYDip - 58.0f;
    }
}

void SnowmanEntity::TriggerMelt() {
    if (state == SnowmanBuildState::Hidden || state == SnowmanBuildState::Melting) {
        return;
    }
    state = SnowmanBuildState::Melting;
    stateTimer = 0.0f;
    meltProgress = 0.0f;
    stateDirtyForDisk = true;
}

void SnowmanEntity::Update(
    float dt,
    LedgeHeightmap* taskbarHeightmap,
    float cursorDipX,
    float cursorDipY,
    float windDipPerSec,
    float gustFactor,
    float idleInputSec,
    bool snowFalling,
    uint32_t& rng)
{
    if (state == SnowmanBuildState::Hidden) {
        return;
    }

    stateTimer += dt;

    // 12s explicit build sequence
    switch (state) {
    case SnowmanBuildState::Draining:
        if (taskbarHeightmap) {
            taskbarHeightmap->DrainRange(xDip - 75.0f, xDip + 75.0f, 3.8f * dt);
        }
        if (stateTimer >= 2.0f) {
            state = SnowmanBuildState::PopBottom;
            stateTimer = 0.0f;
        }
        break;

    case SnowmanBuildState::PopBottom:
        bottomScale = std::min(1.0f, stateTimer / 0.85f);
        if (stateTimer >= 1.6f) {
            bottomScale = 1.0f;
            state = SnowmanBuildState::PopMiddle;
            stateTimer = 0.0f;
        }
        break;

    case SnowmanBuildState::PopMiddle:
        middleScale = std::min(1.0f, stateTimer / 0.85f);
        if (stateTimer >= 1.6f) {
            middleScale = 1.0f;
            state = SnowmanBuildState::PopHead;
            stateTimer = 0.0f;
        }
        break;

    case SnowmanBuildState::PopHead:
        headScale = std::min(1.0f, stateTimer / 0.85f);
        if (stateTimer >= 1.6f) {
            headScale = 1.0f;
            state = SnowmanBuildState::FaceButtons;
            stateTimer = 0.0f;
        }
        break;

    case SnowmanBuildState::FaceButtons:
        faceProgress = std::min(1.0f, stateTimer / 1.5f);
        if (stateTimer >= 1.8f) {
            faceProgress = 1.0f;
            state = SnowmanBuildState::ArmsScarf;
            stateTimer = 0.0f;
        }
        break;

    case SnowmanBuildState::ArmsScarf:
        armsScarfProgress = std::min(1.0f, stateTimer / 1.5f);
        if (stateTimer >= 2.0f) {
            armsScarfProgress = 1.0f;
            state = SnowmanBuildState::TaDa;
            stateTimer = 0.0f;
            hopVelocity = 115.0f;
            tadaSparklePending = true;
        }
        break;

    case SnowmanBuildState::TaDa:
        if (stateTimer >= 1.4f) {
            state = SnowmanBuildState::Idle;
            stateTimer = 0.0f;
            stateDirtyForDisk = true;
        }
        break;

    case SnowmanBuildState::Idle:
        if (idleInputSec >= 300.0f) {
            state = SnowmanBuildState::Sleeping;
            stateTimer = 0.0f;
            isWaving = false;
            cursorLingerSec = 0.0f;
        }
        break;

    case SnowmanBuildState::Sleeping:
        sleepZPhase += dt;
        if (idleInputSec < 1.0f) {
            // Wake with a startle hop!
            state = SnowmanBuildState::Idle;
            stateTimer = 0.0f;
            hopVelocity = 125.0f;
        }
        break;

    case SnowmanBuildState::Melting:
        meltProgress = std::min(1.0f, stateTimer / 2.5f);
        if (meltProgress >= 1.0f) {
            ResetToHidden();
            return;
        }
        break;

    case SnowmanBuildState::Hidden:
        return;
    }

    // Vertical hop physics (TaDa / startle wake)
    if (hopOffsetDip > 0.0f || hopVelocity > 0.0f) {
        hopOffsetDip += hopVelocity * dt;
        hopVelocity -= 460.0f * dt;
        if (hopOffsetDip <= 0.0f) {
            hopOffsetDip = 0.0f;
            hopVelocity = 0.0f;
        }
    }

    // Personality behaviors when built
    if (state == SnowmanBuildState::Idle || state == SnowmanBuildState::TaDa) {
        // Blink every 3-7s
        if (blinkDuration > 0.0f) {
            blinkDuration = std::max(0.0f, blinkDuration - dt);
        } else {
            blinkTimer -= dt;
            if (blinkTimer <= 0.0f) {
                blinkDuration = 0.14f;
                blinkTimer = RandRange(rng, 3.0f, 7.0f);
            }
        }

        // Track cursor within ~400 DIP of head center
        const float headX = xDip;
        const float headY = baseYDip - 76.0f - hopOffsetDip;
        const float dx = cursorDipX - headX;
        const float dy = cursorDipY - headY;
        const float dist = std::sqrt(dx * dx + dy * dy);
        if (dist < 400.0f && dist > 1e-3f) {
            float targetX = std::clamp(dx / 180.0f, -1.0f, 1.0f);
            float targetY = std::clamp(dy / 180.0f, -1.0f, 1.0f);
            lookOffsetX += (targetX - lookOffsetX) * std::min(1.0f, dt * 8.0f);
            lookOffsetY += (targetY - lookOffsetY) * std::min(1.0f, dt * 8.0f);
        } else {
            lookOffsetX += (0.0f - lookOffsetX) * std::min(1.0f, dt * 4.0f);
            lookOffsetY += (0.0f - lookOffsetY) * std::min(1.0f, dt * 4.0f);
        }

        // Wave if cursor lingers within ~60 DIP of body for > 0.5 s
        const float bodyDx = cursorDipX - xDip;
        const float bodyDy = cursorDipY - (baseYDip - 48.0f);
        const float bodyDist = std::sqrt(bodyDx * bodyDx + bodyDy * bodyDy);
        if (bodyDist <= 60.0f) {
            cursorLingerSec += dt;
            if (cursorLingerSec > 0.5f) {
                isWaving = true;
            }
        } else {
            cursorLingerSec = 0.0f;
            isWaving = false;
        }
        if (isWaving) {
            wavePhase += dt * 7.5f;
        }

        // Shiver during gusts
        float targetShiver = (gustFactor > 0.2f) ? gustFactor : 0.0f;
        shiverAmount += (targetShiver - shiverAmount) * std::min(1.0f, dt * 10.0f);

        // Snow cap builds slowly on head/shoulders; shakes off every 2-5 min
        if (snowFalling) {
            snowCapDip = std::min(5.0f, snowCapDip + dt * 0.03f);
        }
        shakeOffTimer -= dt;
        if (shakeOffTimer <= 0.0f) {
            shakeOffTimer = RandRange(rng, 120.0f, 300.0f);
            if (snowCapDip > 0.8f) {
                shakeAnimTimer = 0.65f;
                snowCapDip = 0.0f;
            }
        }
        if (shakeAnimTimer > 0.0f) {
            shakeAnimTimer = std::max(0.0f, shakeAnimTimer - dt);
        }
    }

    // Verlet scarf simulation (6 segments anchored at neck)
    const float neckX = xDip;
    const float neckY = baseYDip - 64.0f - hopOffsetDip + meltProgress * 56.0f;
    scarfX[0] = scarfPrevX[0] = neckX;
    scarfY[0] = scarfPrevY[0] = neckY;

    const float windForce = windDipPerSec * (1.2f + gustFactor * 2.2f);
    const float flutter = std::sin(stateTimer * (7.0f + gustFactor * 12.0f)) * (12.0f + gustFactor * 55.0f);

    for (int i = 1; i < kScarfNodes; ++i) {
        float vx = (scarfX[i] - scarfPrevX[i]) * 0.90f;
        float vy = (scarfY[i] - scarfPrevY[i]) * 0.90f;
        scarfPrevX[i] = scarfX[i];
        scarfPrevY[i] = scarfY[i];

        float accelX = windForce * 18.0f + (shakeAnimTimer > 0.0f ? std::sin(stateTimer * 40.0f) * 200.0f : 0.0f);
        float accelY = 260.0f + flutter * (static_cast<float>(i) / kScarfNodes);

        scarfX[i] += vx + accelX * dt * dt;
        scarfY[i] += vy + accelY * dt * dt;
    }

    // Distance constraints (4 relaxation iterations)
    constexpr float kSegLen = 5.5f;
    for (int iter = 0; iter < 4; ++iter) {
        scarfX[0] = neckX;
        scarfY[0] = neckY;
        for (int i = 0; i < kScarfNodes - 1; ++i) {
            float dx = scarfX[i + 1] - scarfX[i];
            float dy = scarfY[i + 1] - scarfY[i];
            float dist = std::sqrt(dx * dx + dy * dy);
            if (dist > 1e-4f) {
                float diff = (dist - kSegLen) / dist;
                if (i == 0) {
                    scarfX[i + 1] -= dx * diff;
                    scarfY[i + 1] -= dy * diff;
                } else {
                    scarfX[i]     += dx * diff * 0.5f;
                    scarfY[i]     += dy * diff * 0.5f;
                    scarfX[i + 1] -= dx * diff * 0.5f;
                    scarfY[i + 1] -= dy * diff * 0.5f;
                }
            }
            // Don't penetrate taskbar top
            if (scarfY[i + 1] > baseYDip - 2.0f) {
                scarfY[i + 1] = baseYDip - 2.0f;
            }
        }
    }
}

const char* SnowmanEntity::StateName() const {
    switch (state) {
    case SnowmanBuildState::Hidden:      return "Hidden";
    case SnowmanBuildState::Draining:    return "Draining";
    case SnowmanBuildState::PopBottom:   return "PopBottom";
    case SnowmanBuildState::PopMiddle:   return "PopMiddle";
    case SnowmanBuildState::PopHead:     return "PopHead";
    case SnowmanBuildState::FaceButtons: return "FaceButtons";
    case SnowmanBuildState::ArmsScarf:   return "ArmsScarf";
    case SnowmanBuildState::TaDa:        return "TaDa";
    case SnowmanBuildState::Idle:        return "Idle";
    case SnowmanBuildState::Sleeping:    return "Sleeping";
    case SnowmanBuildState::Melting:     return "Melting";
    default:                             return "Unknown";
    }
}

} // namespace snowling
