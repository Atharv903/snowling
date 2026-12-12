#pragma once

#include "weather/weather_module.h"
#include "weather/snow/flake_sim.h"
#include "weather/snow/frost_system.h"
#include "weather/snow/icicle_system.h"
#include "weather/snow/ledge_heightmap.h"
#include "weather/snow/snowman.h"

#include <wrl/client.h>
#include <array>
#include <cstdint>
#include <vector>

namespace snowling {

struct TrackedWindow;

struct alignas(16) FlakeInstanceGPU {
    float    basePosNorm[2];
    float    speedDip;
    float    sizeDip;
    float    swayAmpDip;
    float    swayFreq;
    float    phase;
    uint32_t packedMeta;
};

struct alignas(16) DynFlakeInstanceGPU {
    float    posDip[2];
    float    sizeDip;
    float    rotRad;
    float    colorRgba[4];
    uint32_t spriteIdx;
    float    pad[3];
};

struct alignas(16) DecoInstanceGPU {
    float    rectDip[4];
    float    params0[4];
    uint32_t decoType; // 0=Mound, 1=WindowFrost, 2=Icicle, 3=ScreenFrost
    uint32_t flags;
    float    params1[2];
};

struct alignas(16) SdfPrimGPU {
    float    p0[4];
    float    p1[4];
    float    color[4];
    uint32_t kind;  // 0=ShadedSnowCircle, 1=FlatCircle, 2=Capsule, 3=ConeHat, 4=PuddleEllipse
    uint32_t flags;
    float    pad[2];
};

struct alignas(16) PunchoutCBData {
    float rectDip[4];
    float cornerRadius;
    float pad[3];
};

struct alignas(16) FrostEdgeInstanceGPU {
    float    rectDip[4];
    float    randOffsets[4]; // uOff0, uOff1, maxDepthDip, shorterSideDip
    float    edgeMeta[4];    // bottomAnchorDip, hasBottomTaskbar, pad, pad
    uint32_t edgeMask;       // bit0=L, bit1=R, bit2=T, bit3=B
    uint32_t pad[3];
};

class SnowWeatherModule final : public IWeatherModule {
public:
    const wchar_t* Name() const override { return L"Snow"; }

    bool Init(ID3D11Device* device, ID3D11DeviceContext* ctx) override;
    void Shutdown() override;

    void OnMonitorsChanged(const std::vector<MonitorInfo>& monitors) override;

    void Update(
        const WorldSnapshot& world,
        const std::vector<MonitorInfo>& monitors,
        const std::vector<MonitorWindowsSnapshot>& windowsPerMon) override;

    void FillFrameCB(uint32_t monitorIndex, FrameCBData& cb) const override;

    void RenderFar(MonitorRenderContext& rc, const WorldSnapshot& world) override;
    void RenderWindowStack(MonitorRenderContext& rc, const WorldSnapshot& world) override;
    void RenderNear(MonitorRenderContext& rc, const WorldSnapshot& world) override;

    void ClearAccumulation() override;
    WeatherMetrics GetMetrics(uint32_t monitorIndex) const override;

    // Accessors for persistence of snowman state & frost preview/metrics
    const SnowmanEntity& Snowman() const { return m_snowman; }
    void RestoreSnowman(bool exists, float xDip, const std::wstring& monitorDevice);
    bool ConsumeSnowmanStateDirty();
    FrostSystem& Frost() { return m_frost; }
    const FrostSystem& Frost() const { return m_frost; }
    void RenderScreenEdgeFrostOnly(MonitorRenderContext& rc, const WorldSnapshot& world);

private:
    struct MonitorSnowState;
    void PunchoutWindow(MonitorRenderContext& rc, const TrackedWindow& w);
    void RenderWindowDecorations(MonitorRenderContext& rc, MonitorSnowState& mon, const TrackedWindow& w, const WorldSnapshot& world);
    static constexpr uint32_t kMaxLedgesPerMon   = 32;
    static constexpr uint32_t kMaxDynFlakes      = 1024;
    static constexpr uint32_t kMaxDecoInstances  = 64;
    static constexpr uint32_t kMaxSdfPrims       = 128;
    static constexpr uint32_t kMaxFrostEdges     = 8;

    struct LedgeSlot {
        bool           active = false;
        bool           seenThisTick = false;
        HWND           hwnd = nullptr;
        bool           isTaskbar = false;
        float          prevLeftDip = 0.0f;
        float          prevTopDip = 0.0f;
        float          prevWidthDip = 0.0f;
        float          cornerRadiusDip = 8.0f;
        LedgeHeightmap heightmap;
    };

    struct MonitorSnowState {
        float                          widthDip = 1920.0f;
        float                          heightDip = 1080.0f;
        std::wstring                   deviceName;
        LandingFlakeSOA                landingFlakes;
        ParticlePool                   particles;
        std::array<LedgeSlot, kMaxLedgesPerMon> ledges{};
        TaskbarBird                    bird;
        Microsoft::WRL::ComPtr<ID3D11Texture2D>          heightmapTex;
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> heightmapSrv;
        uint32_t                       activeLedgeCount = 0;
        uint32_t                       lastFarCount = 0;
        uint32_t                       lastMidNearCount = 0;
        uint32_t                       lastCpuFlakeCount = 0;
    };

    bool CreateShaders(ID3D11Device* device);
    bool CreateFlakeAtlas(ID3D11Device* device);
    bool CreateAnalyticBuffers(ID3D11Device* device);
    bool CreateDynamicBuffers(ID3D11Device* device);
    bool CreateHeightmapTexture(ID3D11Device* device, MonitorSnowState& mon);

    void UpdateLedgesForMonitor(
        uint32_t monIdx,
        MonitorSnowState& mon,
        const MonitorWindowsSnapshot* winSnap,
        const WorldSnapshot& world);
    void UpdateLandingFlakesForMonitor(
        MonitorSnowState& mon,
        const MonitorWindowsSnapshot* winSnap,
        const WorldSnapshot& world);
    void UploadDirtyHeightmaps(MonitorSnowState& mon);
    int  FindOrAllocLedge(MonitorSnowState& mon, HWND hwnd, bool isTaskbar);
    void BuildSnowmanAndBirdSdf(
        uint32_t monIdx,
        const MonitorSnowState& mon,
        const WorldSnapshot& world);

    ID3D11Device*        m_device = nullptr;
    ID3D11DeviceContext* m_ctx = nullptr;

    // Shaders & States
    Microsoft::WRL::ComPtr<ID3D11VertexShader> m_vsFlakes;
    Microsoft::WRL::ComPtr<ID3D11PixelShader>  m_psFlakes;
    Microsoft::WRL::ComPtr<ID3D11VertexShader> m_vsDynFlakes;
    Microsoft::WRL::ComPtr<ID3D11PixelShader>  m_psDynFlakes;
    Microsoft::WRL::ComPtr<ID3D11VertexShader> m_vsPunchout;
    Microsoft::WRL::ComPtr<ID3D11PixelShader>  m_psPunchout;
    Microsoft::WRL::ComPtr<ID3D11VertexShader> m_vsDeco;
    Microsoft::WRL::ComPtr<ID3D11PixelShader>  m_psDeco;
    Microsoft::WRL::ComPtr<ID3D11VertexShader> m_vsFrost;
    Microsoft::WRL::ComPtr<ID3D11PixelShader>  m_psFrost;
    Microsoft::WRL::ComPtr<ID3D11VertexShader> m_vsSnowman;
    Microsoft::WRL::ComPtr<ID3D11PixelShader>  m_psSnowman;

    Microsoft::WRL::ComPtr<ID3D11BlendState>   m_punchBlend;
    Microsoft::WRL::ComPtr<ID3D11BlendState>   m_premulBlend;
    Microsoft::WRL::ComPtr<ID3D11SamplerState> m_linearClamp;
    Microsoft::WRL::ComPtr<ID3D11SamplerState> m_linearWrap;
    Microsoft::WRL::ComPtr<ID3D11SamplerState> m_wrapClamp;

    // Textures & Buffers
    Microsoft::WRL::ComPtr<ID3D11Texture2D>          m_atlasTex;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_atlasSrv;
    Microsoft::WRL::ComPtr<ID3D11Buffer>             m_farBuf;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_farSrv;
    Microsoft::WRL::ComPtr<ID3D11Buffer>             m_midNearBuf;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_midNearSrv;
    uint32_t m_maxFarFlakes = 0;
    uint32_t m_maxMidNearFlakes = 0;

    Microsoft::WRL::ComPtr<ID3D11Buffer>             m_dynBuf;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_dynSrv;
    Microsoft::WRL::ComPtr<ID3D11Buffer>             m_decoBuf;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_decoSrv;
    Microsoft::WRL::ComPtr<ID3D11Buffer>             m_sdfBuf;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_sdfSrv;
    Microsoft::WRL::ComPtr<ID3D11Buffer>             m_frostEdgeBuf;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_frostEdgeSrv;
    Microsoft::WRL::ComPtr<ID3D11Buffer>             m_punchCB;

    // Preallocated scratch vectors (zero per-frame allocations)
    std::vector<DynFlakeInstanceGPU> m_dynScratch;
    std::vector<DecoInstanceGPU>     m_decoScratch;
    std::vector<SdfPrimGPU>          m_sdfScratch;
    std::vector<FrostEdgeInstanceGPU> m_frostEdgeScratch;
    std::array<uint16_t, kHeightmapMaxCols> m_fp16RowScratch{};
    std::vector<std::vector<TrackedWindow>> m_windowsCopyScratch;
    std::vector<float>               m_taskbarTopScratch;

    std::vector<MonitorSnowState>    m_monitors;
    WindSystem                       m_wind;
    FrostSystem                      m_frost;
    IcicleSystem                     m_icicles;
    SnowmanEntity                    m_snowman;
    SeasonalAccessory                m_seasonalAccessory = SeasonalAccessory::Beanie;

    uint32_t m_rng = 0x51A0F1A3u;
    float    m_gustPowderTimer = 0.0f;
    uint32_t m_lastQualityLevel = 2;
    uint8_t  m_lastFrostDebugMode = 0;
};

} // namespace snowling
