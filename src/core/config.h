#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace snowling {

enum class Intensity : uint8_t {
    Flurry = 0,
    Snowfall = 1,
    Blizzard = 2
};

enum class QualityMode : uint8_t {
    Auto = 0,
    Low  = 1,
    Med  = 2,
    High = 3
};

enum class FpsCapMode : uint8_t {
    Auto  = 0, // 60 fps on AC, 30 fps on battery
    Fps30 = 1,
    Fps60 = 2
};

enum class SnowmanAnchor : uint8_t {
    Left     = 0,
    NearTray = 1,
    Random   = 2
};

struct SnowlingConfig {
    int           version          = 1;
    Intensity     intensity        = Intensity::Snowfall;
    QualityMode   quality          = QualityMode::Auto;
    FpsCapMode    fpsCap           = FpsCapMode::Auto;
    SnowmanAnchor snowmanAnchor    = SnowmanAnchor::Left;

    bool          windowSnow       = true;
    bool          snowman          = true;
    bool          frost            = true;
    bool          icicles          = true;
    bool          gusts            = true;
    bool          cursorSwirl      = true;
    bool          poof             = true;
    bool          sparkles         = true;
    bool          slowMelt         = false;
    bool          bird             = false;
    bool          startWithWindows = false;
    bool          debugHud         = false;
    bool          debugOutlines    = false;

    float         accumulationMinutesTo60Pct = 10.0f;

    std::vector<std::wstring> disabledMonitors;

    bool IsMonitorEnabled(const std::wstring& deviceName) const;
    void SetMonitorEnabled(const std::wstring& deviceName, bool enabled);
};

struct SnowmanPersistState {
    int          version    = 1;
    bool         exists     = false;
    float        xDip       = 0.0f;
    std::wstring monitorDevice;
};

float IntensityToScale(Intensity i);

// Parses JSON string into SnowlingConfig; returns false on syntax error (leaves defaults on invalid fields).
bool ParseConfigJson(const std::string& json, SnowlingConfig& outCfg);
std::string SerializeConfigJson(const SnowlingConfig& cfg);

bool ParseStateJson(const std::string& json, SnowmanPersistState& outState);
std::string SerializeStateJson(const SnowmanPersistState& state);

// Disk I/O in %APPDATA%\Snowling\config.json and state.json
bool LoadConfigFromDisk(SnowlingConfig& outCfg);
bool SaveConfigToDisk(const SnowlingConfig& cfg);
bool LoadStateFromDisk(SnowmanPersistState& outState);
bool SaveStateToDisk(const SnowmanPersistState& state);

} // namespace snowling
