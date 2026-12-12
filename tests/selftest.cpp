#include "selftest.h"
#include "core/auto_pause.h"
#include "core/config.h"
#include "core/interval_ops.h"
#include "core/monitor_mgr.h"
#include "weather/snow/frost_generator.h"
#include "weather/snow/ledge_heightmap.h"
#include "weather/snow/snowman.h"

#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>
#include <vector>

namespace snowling {

namespace {

int g_passed = 0;
int g_failed = 0;

#define EXPECT_TRUE(cond) \
    do { \
        if (cond) { ++g_passed; } \
        else { ++g_failed; std::printf("[FAIL] %s:%d: %s\n", __FILE__, __LINE__, #cond); } \
    } while (0)

#define EXPECT_NEAR(a, b, eps) \
    do { \
        if (std::abs((a) - (b)) <= (eps)) { ++g_passed; } \
        else { ++g_failed; std::printf("[FAIL] %s:%d: |%.4f - %.4f| > %.4f\n", __FILE__, __LINE__, (double)(a), (double)(b), (double)(eps)); } \
    } while (0)

void TestIntervalOps() {
    std::vector<Span> spans = { { 100.0f, 500.0f } };

    // Split in the middle
    SubtractInterval(spans, 200.0f, 300.0f);
    EXPECT_TRUE(spans.size() == 2);
    EXPECT_NEAR(spans[0].x0, 100.0f, 1e-4f);
    EXPECT_NEAR(spans[0].x1, 200.0f, 1e-4f);
    EXPECT_NEAR(spans[1].x0, 300.0f, 1e-4f);
    EXPECT_NEAR(spans[1].x1, 500.0f, 1e-4f);
    EXPECT_NEAR(TotalSpanWidth(spans), 300.0f, 1e-4f);

    // Trim overlapping across both spans
    SubtractInterval(spans, 150.0f, 350.0f);
    EXPECT_TRUE(spans.size() == 2);
    EXPECT_NEAR(spans[0].x1, 150.0f, 1e-4f);
    EXPECT_NEAR(spans[1].x0, 350.0f, 1e-4f);
    EXPECT_NEAR(TotalSpanWidth(spans), 200.0f, 1e-4f);

    // Sample only hits visible regions
    float x = 0.0f;
    EXPECT_TRUE(SampleVisibleSpanX(spans, 0.20f, x));
    EXPECT_TRUE(x >= 100.0f && x <= 150.0f);
    EXPECT_TRUE(SampleVisibleSpanX(spans, 0.80f, x));
    EXPECT_TRUE(x >= 350.0f && x <= 500.0f);

    // Full cover removes spans
    SubtractInterval(spans, 0.0f, 600.0f);
    EXPECT_TRUE(spans.empty());
    EXPECT_TRUE(!SampleVisibleSpanX(spans, 0.5f, x));
}

void TestHeightmap() {
    auto hmPtr = std::make_unique<LedgeHeightmap>();
    auto& hm = *hmPtr;
    hm.Init(200.0f, 18.0f, 8.0f);
    EXPECT_TRUE(hm.activeCols == 100);

    // Repeated deposit caps at maxHeightDip and relaxes smoothly
    uint32_t rng = 12345u;
    for (int i = 0; i < 80; ++i) {
        hm.Deposit(100.0f, 2.0f);
        hm.RelaxDirty(rng);
    }
    EXPECT_TRUE(hm.cols[50] <= 18.001f);
    EXPECT_TRUE(hm.cols[48] > 0.5f && hm.cols[52] > 0.5f);

    // Shrinking drops overhang mass
    hm.Deposit(190.0f, 5.0f);
    float dropped = hm.Resize(160.0f);
    EXPECT_TRUE(hm.activeCols == 80);
    EXPECT_TRUE(dropped > 0.0f);

    // Growing preserves existing snow and initializes new columns to zero
    float prevMass = hm.TotalSnowMass();
    hm.Resize(240.0f);
    EXPECT_TRUE(hm.activeCols == 120);
    EXPECT_NEAR(hm.TotalSnowMass(), prevMass, 1e-3f);
    EXPECT_NEAR(hm.cols[115], 0.0f, 1e-4f);

    // Taskbar snowman trigger detection (>= 120 DIP contiguous, mean >= 10 DIP)
    auto tbPtr = std::make_unique<LedgeHeightmap>();
    auto& tb = *tbPtr;
    tb.Init(600.0f, 26.0f, 0.0f);
    for (float x = 80.0f; x <= 230.0f; x += 2.0f) {
        tb.cols[static_cast<size_t>(x / 2.0f)] = 14.0f;
    }
    float spot = 0.0f;
    EXPECT_TRUE(tb.FindSnowmanSpot(120.0f, 10.0f, 0.25f, spot));
    EXPECT_TRUE(spot >= 120.0f && spot <= 190.0f);
}

void TestSnowmanFSM() {
    SnowmanEntity sm;
    auto tbPtr = std::make_unique<LedgeHeightmap>();
    auto& tb = *tbPtr;
    tb.Init(500.0f, 26.0f, 0.0f);
    for (size_t i = 0; i < tb.activeCols; ++i) {
        tb.cols[i] = 15.0f;
    }
    float initialMass = tb.TotalSnowMass();
    uint32_t rng = 999u;

    sm.StartBuild(150.0f, 1000.0f, L"\\\\.\\DISPLAY1");
    EXPECT_TRUE(sm.state == SnowmanBuildState::Draining);

    // Step 13 seconds at 60Hz -> completes ~12s build sequence and enters Idle
    for (int i = 0; i < 13 * 60; ++i) {
        sm.Update(1.0f / 60.0f, &tb, 300.0f, 500.0f, 10.0f, 0.0f, 0.0f, true, rng);
    }
    EXPECT_TRUE(sm.state == SnowmanBuildState::Idle);
    EXPECT_TRUE(tb.TotalSnowMass() < initialMass);
    EXPECT_NEAR(sm.bottomScale, 1.0f, 1e-4f);
    EXPECT_NEAR(sm.headScale, 1.0f, 1e-4f);

    // Sleeps after 5 min idle, wakes on input
    sm.Update(0.05f, &tb, 300.0f, 500.0f, 5.0f, 0.0f, 305.0f, true, rng);
    EXPECT_TRUE(sm.state == SnowmanBuildState::Sleeping);
    sm.Update(0.05f, &tb, 300.0f, 500.0f, 5.0f, 0.0f, 0.1f, true, rng);
    EXPECT_TRUE(sm.state == SnowmanBuildState::Idle);
    EXPECT_TRUE(sm.hopVelocity > 0.0f);

    // Melt transitions back to Hidden
    sm.TriggerMelt();
    for (int i = 0; i < 3 * 60; ++i) {
        sm.Update(1.0f / 60.0f, &tb, 300.0f, 500.0f, 0.0f, 0.0f, 0.0f, false, rng);
    }
    EXPECT_TRUE(sm.state == SnowmanBuildState::Hidden);

    // Seasonal accessories
    EXPECT_TRUE(PickSeasonalAccessory(12, 24) == SeasonalAccessory::SantaHat);
    EXPECT_TRUE(PickSeasonalAccessory(12, 26) == SeasonalAccessory::SantaHat);
    EXPECT_TRUE(PickSeasonalAccessory(1, 1) == SeasonalAccessory::PartyHat);
    EXPECT_TRUE(PickSeasonalAccessory(2, 14) == SeasonalAccessory::Beanie);
}

void TestConfigJson() {
    SnowlingConfig cfg;
    cfg.intensity = Intensity::Blizzard;
    cfg.quality = QualityMode::Med;
    cfg.fpsCap = FpsCapMode::Fps30;
    cfg.frost = false;
    cfg.disabledMonitors.push_back(L"\\\\.\\DISPLAY2");

    std::string serialized = SerializeConfigJson(cfg);
    SnowlingConfig parsed;
    EXPECT_TRUE(ParseConfigJson(serialized, parsed));
    EXPECT_TRUE(parsed.intensity == Intensity::Blizzard);
    EXPECT_TRUE(parsed.quality == QualityMode::Med);
    EXPECT_TRUE(parsed.fpsCap == FpsCapMode::Fps30);
    EXPECT_TRUE(parsed.frost == false);
    EXPECT_TRUE(!parsed.IsMonitorEnabled(L"\\\\.\\DISPLAY2"));
    EXPECT_TRUE(parsed.IsMonitorEnabled(L"\\\\.\\DISPLAY1"));

    // Corrupted JSON falls back cleanly to defaults
    SnowlingConfig corrupt;
    EXPECT_TRUE(!ParseConfigJson("{ broken json !!!", corrupt));
    EXPECT_TRUE(corrupt.intensity == Intensity::Snowfall);
    EXPECT_TRUE(corrupt.frost == true);
}

void TestDpiAndAutoPause() {
    // Mixed DPI coordinate mapping (Primary 1080p @ 125%, Secondary 4K @ 150% to the right)
    MonitorInfo mon1{};
    mon1.boundsPx = { 0, 0, 1920, 1080 };
    mon1.dpiX = 120;
    mon1.dpiScale = 1.25f;

    MonitorInfo mon2{};
    mon2.boundsPx = { 1920, 0, 1920 + 3840, 2160 };
    mon2.dpiX = 144;
    mon2.dpiScale = 1.50f;

    float x = 0.0f, y = 0.0f;
    MonitorManager::PhysicalPointToMonitorDip(mon1, { 1250, 625 }, x, y);
    EXPECT_NEAR(x, 1000.0f, 1e-3f);
    EXPECT_NEAR(y, 500.0f, 1e-3f);

    MonitorManager::PhysicalPointToMonitorDip(mon2, { 1920 + 1500, 900 }, x, y);
    EXPECT_NEAR(x, 1000.0f, 1e-3f);
    EXPECT_NEAR(y, 600.0f, 1e-3f);

    // AutoPause state matrix
    PowerAndSessionState ps{};
    EXPECT_TRUE(!ps.ShouldAutoPause());
    ps.fullscreenAppActive = true;  EXPECT_TRUE(ps.ShouldAutoPause()); ps.fullscreenAppActive = false;
    ps.sessionLocked = true;        EXPECT_TRUE(ps.ShouldAutoPause()); ps.sessionLocked = false;
    ps.displayOff = true;           EXPECT_TRUE(ps.ShouldAutoPause()); ps.displayOff = false;
    ps.batterySaverOn = true;       EXPECT_TRUE(ps.ShouldAutoPause()); ps.batterySaverOn = false;
    ps.remoteSession = true;        EXPECT_TRUE(ps.ShouldAutoPause()); ps.remoteSession = false;
    ps.userPaused = true;           EXPECT_TRUE(ps.ShouldAutoPause()); ps.userPaused = false;
    EXPECT_TRUE(!ps.ShouldAutoPause());
}

void TestFrostGenerationAndGrowth() {
    // Non-linear growth curve: fast early, monotonically increasing in [0, 1]
    float g0 = ComputeNonLinearFrostGrowth(0.0f);
    float g1 = ComputeNonLinearFrostGrowth(0.25f);
    float g2 = ComputeNonLinearFrostGrowth(0.50f);
    float g3 = ComputeNonLinearFrostGrowth(1.0f);
    EXPECT_NEAR(g0, 0.0f, 1e-4f);
    EXPECT_TRUE(g1 > 0.25f && g1 < g2);
    EXPECT_TRUE(g2 < g3);
    EXPECT_NEAR(g3, 1.0f, 1e-4f);

    // Wipe debt regrowth: effective growth regrows from wiped boundary inward
    EXPECT_NEAR(ComputeEffectiveFrostGrowth(0.8f, 0.0f), 0.8f, 1e-4f);
    EXPECT_NEAR(ComputeEffectiveFrostGrowth(0.8f, 0.5f), 0.3f, 1e-4f);
    EXPECT_NEAR(ComputeEffectiveFrostGrowth(0.4f, 0.9f), 0.0f, 1e-4f);

    // Dendritic strip generation checks (512x128 fast test)
    std::vector<uint8_t> rgba;
    GenerateDendriticFrostStrip(512, 128, 0x12345678u, rgba);
    EXPECT_TRUE(rgba.size() == 512u * 128u * 4u);

    uint32_t edgeThickSum = 0;
    uint32_t nonFlatNormals = 0;
    uint32_t earlyEdgeCount = 0;
    uint32_t lateInnerCount = 0;
    for (uint32_t x = 0; x < 512; ++x) {
        size_t iEdge = x * 4;
        edgeThickSum += rgba[iEdge + 2];
        if (rgba[iEdge + 3] < 80) ++earlyEdgeCount;

        size_t iInner = (100u * 512u + x) * 4u;
        if (rgba[iInner + 3] > 140) ++lateInnerCount;
    }
    for (size_t i = 0; i < 512u * 128u; ++i) {
        if (std::abs(static_cast<int>(rgba[i * 4 + 0]) - 128) > 10 ||
            std::abs(static_cast<int>(rgba[i * 4 + 1]) - 128) > 10) {
            ++nonFlatNormals;
        }
    }
    EXPECT_TRUE(edgeThickSum > 512u * 40u);
    EXPECT_TRUE(earlyEdgeCount > 300);
    EXPECT_TRUE(lateInnerCount > 300);
    EXPECT_TRUE(nonFlatNormals > 3000);
}

void TestSecurityRegressionsAndFuzz() {
    SnowlingConfig cfg;
    SnowmanPersistState st;

    // 1. Deeply nested JSON must fail cleanly (depth limit <= 32)
    std::string deepJson(128, '[');
    deepJson.append(128, ']');
    EXPECT_TRUE(!ParseConfigJson(deepJson, cfg));
    EXPECT_TRUE(!ParseStateJson(deepJson, st));

    // 2. Non-finite overflow number (1e9999 -> Inf) must be rejected
    EXPECT_TRUE(!ParseConfigJson(R"({"version":1,"accumulationMinutesTo60Pct":1e9999})", cfg));
    EXPECT_TRUE(!ParseStateJson(R"({"version":1,"xDip":1e9999})", st));

    // 3. Unescaped control characters & oversized strings (> 4096) rejected
    std::string ctrlJson = "{\"version\":1,\"intensity\":\"Flurry\x01\"}";
    EXPECT_TRUE(!ParseConfigJson(ctrlJson, cfg));
    std::string bigStr(5000, 'A');
    EXPECT_TRUE(!ParseConfigJson("{\"intensity\":\"" + bigStr + "\"}", cfg));

    // 4. Clamping of state.json fields
    EXPECT_TRUE(ParseStateJson(R"({"version":1,"exists":true,"xDip":999999.0,"monitorDevice":"DISP1"})", st));
    EXPECT_TRUE(st.xDip <= 32768.0f && st.xDip >= 0.0f);

    // 5. Corrupt frost cache file is rejected and overwritten cleanly
    wchar_t tmpDir[MAX_PATH]{};
    if (GetTempPathW(MAX_PATH, tmpDir) > 0) {
        std::wstring badCache = std::wstring(tmpDir) + L"snowling_selftest_bad_cache.bin";
        FILE* f = nullptr;
        if (_wfopen_s(&f, badCache.c_str(), L"wb") == 0 && f) {
            const char junk[] = "FRST\x04\x00\x00\x00CORRUPT_HEADER_ONLY";
            fwrite(junk, 1, sizeof(junk), f);
            fclose(f);
        }
        GeneratedFrostAssets assets;
        EXPECT_TRUE(LoadOrGenerateFrostAssets(assets, true, badCache));
        EXPECT_TRUE(!assets.loadedFromCache);
        EXPECT_TRUE(assets.strip0.size() == static_cast<size_t>(kFrostStripWidth) * kFrostStripHeight * 4u);
        DeleteFileW(badCache.c_str());
    }

    // 6. Deterministic randomized mutation fuzzing (>= 100,000 iterations)
    const std::string seedCfg = SerializeConfigJson(SnowlingConfig{});
    const std::string seedSt  = SerializeStateJson(SnowmanPersistState{});
    uint32_t rng = 0xC0DEC0DEu;
    auto nextU32 = [&]() -> uint32_t {
        rng ^= rng << 13;
        rng ^= rng >> 17;
        rng ^= rng << 5;
        return rng;
    };

    for (uint32_t iter = 0; iter < 100000; ++iter) {
        std::string mut = (iter & 1u) ? seedCfg : seedSt;
        uint32_t op = nextU32() % 5u;
        if (op == 0 && !mut.empty()) {
            mut[nextU32() % mut.size()] = static_cast<char>(nextU32() & 0xFFu);
        } else if (op == 1 && !mut.empty()) {
            size_t pos = nextU32() % mut.size();
            mut.erase(pos, 1 + (nextU32() % std::min<size_t>(8, mut.size() - pos)));
        } else if (op == 2 && mut.size() < 2048) {
            size_t pos = nextU32() % (mut.size() + 1);
            static constexpr const char* kTokens[] = { "{", "}", "[", "]", "\"", ":", ",", "1e9999", "\\uZZZZ", "null", "true" };
            mut.insert(pos, kTokens[nextU32() % (sizeof(kTokens) / sizeof(kTokens[0]))]);
        } else if (op == 3) {
            size_t len = 1 + (nextU32() % 64);
            mut.resize(len);
            for (size_t k = 0; k < len; ++k) {
                mut[k] = static_cast<char>(nextU32() & 0xFFu);
            }
        } else if (!mut.empty()) {
            mut[nextU32() % mut.size()] = '"';
        }
        SnowlingConfig tmpCfg;
        SnowmanPersistState tmpSt;
        (void)ParseConfigJson(mut, tmpCfg);
        (void)ParseStateJson(mut, tmpSt);
    }
    EXPECT_TRUE(true);
}

} // namespace

int RunSelfTests() {
    g_passed = 0;
    g_failed = 0;

    TestIntervalOps();
    TestHeightmap();
    TestSnowmanFSM();
    TestConfigJson();
    TestDpiAndAutoPause();
    TestFrostGenerationAndGrowth();
    TestSecurityRegressionsAndFuzz();

    std::printf("[selftest] %d passed, %d failed\n", g_passed, g_failed);
    return g_failed == 0 ? 0 : 1;
}

} // namespace snowling
