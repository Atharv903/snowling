#pragma once

#include <windows.h>
#include <d3d11.h>
#include <wrl/client.h>
#include <cstdint>
#include <vector>

namespace snowling {

struct MonitorWindowsSnapshot;

struct DebugHudMetrics {
    float    fps = 0.0f;
    double   cpuFrameMs = 0.0;
    double   gpuFrameMs = 0.0;
    uint32_t analyticFlakes = 0;
    uint32_t cpuFlakes = 0;
    uint32_t ledgeCount = 0;
    uint32_t drawCalls = 0;
    double   workingSetMB = 0.0;
    uint32_t qualityLevel = 2; // 0=Low,1=Med,2=High
    float    gustFactor = 0.0f;
    float    frostGrowth = 0.0f;
    bool     frostGrowthForced = false;
    uint8_t  frostDebugMode = 0; // 0=Off, 1=Height, 2=Normals, 3=Arrival, 4=Wipe
    const char* snowmanState = "Hidden";
};

// Renders the optional performance HUD and window/ledge/span debug outlines
// in a single batched draw call with zero per-frame allocations.
class DebugHud {
public:
    bool Init(ID3D11Device* device);
    void Shutdown();

    void Render(
        ID3D11DeviceContext* ctx,
        ID3D11Buffer* frameCB,
        bool showHud,
        bool showOutlines,
        const DebugHudMetrics& metrics,
        const MonitorWindowsSnapshot* winSnap,
        uint32_t& ioDrawCalls);

private:
    struct Vertex {
        float x, y;
        float u, v;
        float r, g, b, a;
    };

    void PushQuad(float x0, float y0, float x1, float y1,
                  float u0, float v0, float u1, float v1,
                  float r, float g, float b, float a);
    void PushSolidRect(float x0, float y0, float x1, float y1,
                       float r, float g, float b, float a);
    void PushOutlineRect(float x0, float y0, float x1, float y1, float thickness,
                         float r, float g, float b, float a);
    void PushText(float x, float y, const char* text,
                  float r, float g, float b, float a);

    static constexpr uint32_t kMaxQuads = 2048;
    static constexpr uint32_t kCellW = 8;
    static constexpr uint32_t kCellH = 16;
    static constexpr uint32_t kCols  = 16;
    static constexpr uint32_t kRows  = 8;

    Microsoft::WRL::ComPtr<ID3D11VertexShader>       m_vs;
    Microsoft::WRL::ComPtr<ID3D11PixelShader>        m_ps;
    Microsoft::WRL::ComPtr<ID3D11InputLayout>        m_layout;
    Microsoft::WRL::ComPtr<ID3D11Texture2D>          m_fontTex;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_fontSrv;
    Microsoft::WRL::ComPtr<ID3D11SamplerState>       m_sampler;
    Microsoft::WRL::ComPtr<ID3D11Buffer>             m_vb;
    Microsoft::WRL::ComPtr<ID3D11Buffer>             m_ib;

    std::vector<Vertex> m_verts; // Preallocated scratch (kMaxQuads * 4)
};

} // namespace snowling
