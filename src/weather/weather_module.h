#pragma once

#include <d3d11.h>
#include <cstdint>
#include <vector>

namespace snowling {

struct MonitorInfo;
struct MonitorWindowsSnapshot;
struct SnowlingConfig;

// Shared frame constants matching shaders/common.hlsli FrameCB (b0)
struct alignas(16) FrameCBData {
    float viewportDip[2];
    float dpiScale;
    float time;

    float windOffsetDip[2];
    float cursorDip[2];

    float cursorVelDip[2];
    float windStrength;
    float swirlEnabled;

    float gustFactor;
    float intensityScale;
    float screenFrost;
    float pad0;

    float qualityLevel;
    float frostDebugMode;
    float frostFade;
    float pad1;
};

struct WorldSnapshot {
    double      wrappedTimeSec = 0.0;
    POINT       cursorPx{};
    POINT       prevCursorPx{};
    float       dt = 1.0f / 60.0f;
    float       idleInputSec = 0.0f;
    uint32_t    qualityLevel = 2;      // 0=Low, 1=Med, 2=High
    float       intensityScale = 1.0f; // 0.4=Flurry, 1.0=Snowfall, 2.2=Blizzard
    bool        windowSnowEnabled = true;
    bool        snowmanEnabled = true;
    bool        frostEnabled = true;
    bool        iciclesEnabled = true;
    bool        gustsEnabled = true;
    bool        swirlEnabled = true;
    bool        poofEnabled = true;
    bool        sparklesEnabled = true;
    bool        slowMeltEnabled = false;
    bool        birdEnabled = false;
    uint8_t     snowmanAnchor = 0;     // 0=Left, 1=NearTray, 2=Random
    float       accumulationMinutesTo60Pct = 10.0f;
    float       frostGrowthOverride = -1.0f; // <0 = auto 15-min curve, 0..1 = forced preview growth
    uint8_t     frostDebugMode = 0;          // 0=Normal, 1=Height, 2=Normals, 3=Arrival, 4=WipeMask
};

struct MonitorRenderContext {
    uint32_t                      monitorIndex = 0;
    const MonitorInfo*            monitor = nullptr;
    const MonitorWindowsSnapshot* windows = nullptr;
    ID3D11DeviceContext*          ctx = nullptr;
    ID3D11RenderTargetView*       rtv = nullptr;
    ID3D11Buffer*                 frameCB = nullptr;
    uint32_t                      drawCallCount = 0;
};

struct WeatherMetrics {
    uint32_t    analyticFlakes = 0;
    uint32_t    cpuFlakes = 0;
    uint32_t    ledgeCount = 0;
    float       gustFactor = 0.0f;
    float       windStrength = 0.0f;
    const char* snowmanState = "Hidden";
};

// Abstract weather module interface so Snow v1 (and future Rain/Leaves modules)
// plug cleanly into the core overlay engine without modifying core/.
class IWeatherModule {
public:
    virtual ~IWeatherModule() = default;

    virtual const wchar_t* Name() const = 0;

    // Create GPU resources (immutable buffers, startup procedural textures, shaders)
    virtual bool Init(ID3D11Device* device, ID3D11DeviceContext* ctx) = 0;
    virtual void Shutdown() = 0;

    // Called at startup and whenever display topology/DPI changes
    virtual void OnMonitorsChanged(const std::vector<MonitorInfo>& monitors) = 0;

    // Fixed-timestep simulation update (60 Hz)
    virtual void Update(
        const WorldSnapshot& world,
        const std::vector<MonitorInfo>& monitors,
        const std::vector<MonitorWindowsSnapshot>& windowsPerMon) = 0;

    // Populates per-frame shader constants (wind, frost level, etc.)
    virtual void FillFrameCB(uint32_t monitorIndex, FrameCBData& cb) const = 0;

    // Layer 1: Background weather elements behind all tracked windows
    virtual void RenderFar(MonitorRenderContext& rc, const WorldSnapshot& world) = 0;

    // Layer 2: Per-window punch-out + decorations (bottom-to-top z-order)
    virtual void RenderWindowStack(MonitorRenderContext& rc, const WorldSnapshot& world) = 0;

    // Layer 3: Foreground weather elements in front of all windows
    virtual void RenderNear(MonitorRenderContext& rc, const WorldSnapshot& world) = 0;

    // Clears accumulated state (e.g. "Clear snow")
    virtual void ClearAccumulation() = 0;

    virtual WeatherMetrics GetMetrics(uint32_t monitorIndex) const = 0;
};

} // namespace snowling
