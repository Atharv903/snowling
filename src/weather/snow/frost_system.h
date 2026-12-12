#pragma once

#include "weather/snow/frost_generator.h"

#include <d3d11.h>
#include <wrl/client.h>
#include <atomic>
#include <cstdint>
#include <thread>
#include <unordered_map>
#include <vector>

namespace snowling {

struct MonitorInfo;
struct TrackedWindow;

struct WindowFrostState {
    float    frostLevel   = 0.0f; // 0..1
    float    thawProgress = 0.0f; // 0..1 radial thaw from titlebar on focus
    bool     wasFocused   = false;
    bool     thawing      = false;
    uint64_t lastSeenGen  = 0;
};

struct FrostDroplet {
    float xDip = 0.0f;
    float yDip = 0.0f;
    float vyDip = 0.0f;
    float life = 0.0f;
    float maxLife = 0.8f;
};

// Manages async dendritic hoarfrost strip generation/cache, GPU strip & grain textures,
// per-monitor 1/8-res R8G8 wipe masks (wipeDebt + squeegeeRidge), non-linear 15-min
// screen-edge frost growth, and per-window focus/thaw frost.
class FrostSystem {
public:
    ~FrostSystem();

    bool Init(ID3D11Device* device);
    void Shutdown();

    // Blocks until async frost generation finishes and uploads textures (used by --frost-preview).
    bool WaitAndUploadBlocking(ID3D11Device* device);

    // Non-blocking check: uploads textures as soon as worker thread completes.
    void PollUploadIfReady(ID3D11Device* device);

    void OnMonitorsChanged(ID3D11Device* device, const std::vector<MonitorInfo>& monitors);

    void Update(
        float dt,
        bool frostEnabled,
        float growthOverride,
        const std::vector<MonitorInfo>& monitors,
        const std::vector<std::vector<TrackedWindow>>& windowsPerMon,
        POINT cursorPx,
        POINT prevCursorPx,
        uint32_t& rng);

    void UploadDirtyMasks(ID3D11DeviceContext* ctx);
    void ClearAll();

    // Stamps a cursor wipe at monitor DIP coords (exposed for preview/debug verification)
    void StampWipeAtDip(uint32_t monIdx, float cxDip, float cyDip, float radiusDip = 40.0f);

    bool   IsReady() const { return m_texturesUploaded; }
    float  ScreenFrostLevel() const { return m_screenFrost; }
    float  FadeInAlpha() const { return m_fadeIn; }
    double GenerationMs() const { return m_generationMs; }
    bool   LoadedFromCache() const { return m_loadedFromCache; }
    size_t TextureMemoryBytes() const;

    float GetWindowFrost(HWND hwnd, float& outThaw) const;

    ID3D11ShaderResourceView* Strip0SRV() const { return m_strip0Srv.Get(); }
    ID3D11ShaderResourceView* Strip1SRV() const { return m_strip1Srv.Get(); }
    ID3D11ShaderResourceView* GrainSRV() const  { return m_grainSrv.Get(); }
    ID3D11ShaderResourceView* WipeMaskSRV(uint32_t monIdx) const;
    const std::vector<FrostDroplet>& Droplets(uint32_t monIdx) const;

private:
    struct WipeMask {
        uint32_t width = 0;
        uint32_t height = 0;
        float    scaleToMask = 1.0f / 8.0f;
        // R8G8_UNORM packed as uint16_t: low byte = wipeDebt (0..255), high byte = squeegeeRidge (0..255)
        std::vector<uint16_t> data;
        bool     dirty = false;
        Microsoft::WRL::ComPtr<ID3D11Texture2D>          tex;
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> srv;
        std::vector<FrostDroplet> droplets;
    };

    bool UploadGeneratedAssets(ID3D11Device* device);
    void StampWipe(WipeMask& mask, float cxDip, float cyDip, float radiusDip);
    void RegrowMask(WipeMask& mask);

    std::thread          m_worker;
    std::atomic<bool>    m_workerDone{ false };
    GeneratedFrostAssets m_pendingAssets;
    bool                 m_texturesUploaded = false;
    double               m_generationMs = 0.0;
    bool                 m_loadedFromCache = false;

    Microsoft::WRL::ComPtr<ID3D11Texture2D>          m_strip0Tex;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_strip0Srv;
    Microsoft::WRL::ComPtr<ID3D11Texture2D>          m_strip1Tex;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_strip1Srv;
    Microsoft::WRL::ComPtr<ID3D11Texture2D>          m_grainTex;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_grainSrv;

    std::vector<WipeMask> m_masks;
    std::unordered_map<HWND, WindowFrostState> m_windowStates;

    float    m_linearProgress = 0.0f;
    float    m_screenFrost = 0.0f;
    float    m_fadeIn = 0.0f;
    float    m_regrowAccum = 0.0f;
    uint64_t m_gen = 0;
};

} // namespace snowling
