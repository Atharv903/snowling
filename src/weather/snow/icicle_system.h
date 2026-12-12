#pragma once

#include <windows.h>
#include <array>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace snowling {

struct TrackedWindow;

struct IcicleSlot {
    float xOffsetDip = 0.0f;    // From window left edge
    float lengthDip = 0.0f;     // Current length (0..maxLengthDip)
    float maxLengthDip = 12.0f; // 4..20 DIP
    float widthDip = 3.5f;
    float tipDropProgress = 0.0f; // 0..1 drop forming at tip
    bool  active = false;
    bool  falling = false;
    float fallYDip = 0.0f;
    float fallVy = 0.0f;
};

struct IcicleShard {
    float xDip = 0.0f;
    float yDip = 0.0f;
    float vxDip = 0.0f;
    float vyDip = 0.0f;
    float sizeDip = 2.0f;
    float life = 0.0f;
    float maxLife = 0.7f;
    bool  isWaterDrop = false;
};

struct WindowIcicles {
    static constexpr int kMaxPerWindow = 6;
    std::array<IcicleSlot, kMaxPerWindow> slots{};
    float    prevBottomDip = 0.0f;
    float    prevLeftDip = 0.0f;
    uint64_t lastSeenGen = 0;
};

// Manages icicles hanging from floating windows, slow growth, tip drips, and rare fall+shatter.
class IcicleSystem {
public:
    void Update(
        float dt,
        bool iciclesEnabled,
        const std::vector<std::vector<TrackedWindow>>& windowsPerMon,
        const std::vector<float>& taskbarTopPerMon,
        uint32_t& rng);

    const WindowIcicles* GetForWindow(HWND hwnd) const;
    const std::vector<IcicleShard>& Shards(uint32_t monIdx) const;
    void ClearAll();

private:
    std::unordered_map<HWND, WindowIcicles> m_windows;
    std::vector<std::vector<IcicleShard>> m_shardsPerMon;
    uint64_t m_gen = 0;
};

} // namespace snowling
