#pragma once

#include <array>
#include <cstdint>
#include <string>

namespace snowling {

struct LedgeHeightmap;

enum class SnowmanBuildState : uint8_t {
    Hidden = 0,
    Draining,
    PopBottom,
    PopMiddle,
    PopHead,
    FaceButtons,
    ArmsScarf,
    TaDa,
    Idle,
    Sleeping,
    Melting
};

enum class SeasonalAccessory : uint8_t {
    Beanie = 0,
    SantaHat = 1,
    PartyHat = 2
};

struct SeasonalRule {
    uint16_t month;
    uint16_t dayStart;
    uint16_t dayEnd;
    SeasonalAccessory accessory;
};

SeasonalAccessory PickSeasonalAccessory(uint16_t month, uint16_t day);

// Explicit state machine + personality + 6-segment Verlet scarf for the taskbar snowman.
struct SnowmanEntity {
    SnowmanBuildState state = SnowmanBuildState::Hidden;
    float             stateTimer = 0.0f;
    float             xDip = 0.0f;          // Center X in monitor DIPs along taskbar top
    float             baseYDip = 0.0f;      // Taskbar top Y in monitor DIPs
    std::wstring      monitorDevice;

    // Build / melt factors [0..1]
    float bottomScale = 0.0f;
    float middleScale = 0.0f;
    float headScale   = 0.0f;
    float faceProgress = 0.0f;   // 0..1 reveals eyes/nose/smile/buttons
    float armsScarfProgress = 0.0f;
    float meltProgress = 0.0f;   // 0..1 puddle melt

    // Hop / startle / shake / wave / blink / sleep
    float hopOffsetDip = 0.0f;
    float hopVelocity = 0.0f;
    float blinkTimer = 4.0f;
    float blinkDuration = 0.0f;
    float lookOffsetX = 0.0f;    // -1..1
    float lookOffsetY = 0.0f;    // -1..1
    float cursorLingerSec = 0.0f;
    float wavePhase = 0.0f;
    bool  isWaving = false;
    float shiverAmount = 0.0f;
    float snowCapDip = 0.0f;     // Builds on head/shoulders (0..5 DIP)
    float shakeOffTimer = 180.0f;
    float shakeAnimTimer = 0.0f;
    float sleepZPhase = 0.0f;
    bool  tadaSparklePending = false;
    bool  stateDirtyForDisk = false;

    // 6-segment Verlet chain for wind-driven scarf
    static constexpr int kScarfNodes = 6;
    std::array<float, kScarfNodes> scarfX{};
    std::array<float, kScarfNodes> scarfY{};
    std::array<float, kScarfNodes> scarfPrevX{};
    std::array<float, kScarfNodes> scarfPrevY{};

    void ResetToHidden();
    void RestoreBuilt(float x, const std::wstring& deviceName);
    void StartBuild(float x, float y, const std::wstring& deviceName);
    void TriggerMelt();

    void Update(
        float dt,
        LedgeHeightmap* taskbarHeightmap,
        float cursorDipX,
        float cursorDipY,
        float windDipPerSec,
        float gustFactor,
        float idleInputSec,
        bool snowFalling,
        uint32_t& rng);

    const char* StateName() const;
};

} // namespace snowling
