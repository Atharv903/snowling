#include "core/debug_hud.h"
#include "core/logger.h"
#include "core/window_tracker.h"

#include "shaders/debug_overlay_vs.h"
#include "shaders/debug_overlay_ps.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace snowling {

bool DebugHud::Init(ID3D11Device* device) {
    m_verts.reserve(kMaxQuads * 4);

    HRESULT hr = device->CreateVertexShader(g_vs_debug_overlay, sizeof(g_vs_debug_overlay), nullptr, &m_vs);
    if (FAILED(hr)) {
        Logger::Error(L"CreateVertexShader(debug_overlay) failed: 0x%08X", hr);
        return false;
    }

    hr = device->CreatePixelShader(g_ps_debug_overlay, sizeof(g_ps_debug_overlay), nullptr, &m_ps);
    if (FAILED(hr)) {
        Logger::Error(L"CreatePixelShader(debug_overlay) failed: 0x%08X", hr);
        return false;
    }

    static constexpr D3D11_INPUT_ELEMENT_DESC kLayout[] = {
        { "POSITION", 0, DXGI_FORMAT_R32G32_FLOAT,       0, 0,  D3D11_INPUT_PER_VERTEX_DATA, 0 },
        { "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT,       0, 8,  D3D11_INPUT_PER_VERTEX_DATA, 0 },
        { "COLOR",    0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 16, D3D11_INPUT_PER_VERTEX_DATA, 0 },
    };
    hr = device->CreateInputLayout(kLayout, ARRAYSIZE(kLayout), g_vs_debug_overlay, sizeof(g_vs_debug_overlay), &m_layout);
    if (FAILED(hr)) {
        return false;
    }

    // Bake ASCII 32..127 into a 128x128 R8_UNORM font texture at startup via GDI
    constexpr uint32_t texW = kCellW * kCols; // 128
    constexpr uint32_t texH = kCellH * kRows; // 128

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth       = static_cast<LONG>(texW);
    bmi.bmiHeader.biHeight      = -static_cast<LONG>(texH);
    bmi.bmiHeader.biPlanes      = 1;
    bmi.bmiHeader.biBitCount    = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void* dibBits = nullptr;
    HDC memDc = CreateCompatibleDC(nullptr);
    HBITMAP dib = memDc ? CreateDIBSection(memDc, &bmi, DIB_RGB_COLORS, &dibBits, nullptr, 0) : nullptr;
    HFONT font = CreateFontW(
        14, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
        ANSI_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        ANTIALIASED_QUALITY, FIXED_PITCH | FF_MODERN, L"Consolas");
    if (!memDc || !dib || !dibBits || !font) {
        if (font) DeleteObject(font);
        if (dib) DeleteObject(dib);
        if (memDc) DeleteDC(memDc);
        return false;
    }

    HGDIOBJ oldBmp = SelectObject(memDc, dib);
    HGDIOBJ oldFont = SelectObject(memDc, font);

    SetBkMode(memDc, OPAQUE);
    SetBkColor(memDc, RGB(0, 0, 0));
    SetTextColor(memDc, RGB(255, 255, 255));
    std::memset(dibBits, 0, texW * texH * 4);

    for (int ch = 32; ch < 127; ++ch) {
        int idx = ch - 32;
        int col = idx % static_cast<int>(kCols);
        int row = idx / static_cast<int>(kCols);
        wchar_t wc = static_cast<wchar_t>(ch);
        TextOutW(memDc, col * static_cast<int>(kCellW), row * static_cast<int>(kCellH), &wc, 1);
    }

    std::vector<uint8_t> r8(texW * texH, 0);
    const auto* bgra = static_cast<const uint8_t*>(dibBits);
    for (uint32_t i = 0; i < texW * texH; ++i) {
        r8[i] = bgra[i * 4 + 1]; // G channel luminance
    }

    SelectObject(memDc, oldFont);
    SelectObject(memDc, oldBmp);
    DeleteObject(font);
    DeleteObject(dib);
    DeleteDC(memDc);

    D3D11_TEXTURE2D_DESC td{};
    td.Width     = texW;
    td.Height    = texH;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format    = DXGI_FORMAT_R8_UNORM;
    td.SampleDesc = { 1, 0 };
    td.Usage     = D3D11_USAGE_IMMUTABLE;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;

    D3D11_SUBRESOURCE_DATA sd{ r8.data(), texW, 0 };
    if (FAILED(device->CreateTexture2D(&td, &sd, &m_fontTex))) {
        return false;
    }
    if (FAILED(device->CreateShaderResourceView(m_fontTex.Get(), nullptr, &m_fontSrv))) {
        return false;
    }

    D3D11_SAMPLER_DESC samp{};
    samp.Filter   = D3D11_FILTER_MIN_MAG_MIP_POINT;
    samp.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
    samp.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
    samp.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    if (FAILED(device->CreateSamplerState(&samp, &m_sampler))) {
        return false;
    }

    D3D11_BUFFER_DESC vbd{};
    vbd.ByteWidth      = kMaxQuads * 4 * sizeof(Vertex);
    vbd.Usage          = D3D11_USAGE_DYNAMIC;
    vbd.BindFlags      = D3D11_BIND_VERTEX_BUFFER;
    vbd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (FAILED(device->CreateBuffer(&vbd, nullptr, &m_vb))) {
        return false;
    }

    std::vector<uint16_t> indices(kMaxQuads * 6);
    for (uint32_t i = 0; i < kMaxQuads; ++i) {
        uint16_t base = static_cast<uint16_t>(i * 4);
        indices[i * 6 + 0] = base + 0;
        indices[i * 6 + 1] = base + 1;
        indices[i * 6 + 2] = base + 2;
        indices[i * 6 + 3] = base + 2;
        indices[i * 6 + 4] = base + 1;
        indices[i * 6 + 5] = base + 3;
    }
    D3D11_BUFFER_DESC ibd{};
    ibd.ByteWidth = static_cast<UINT>(indices.size() * sizeof(uint16_t));
    ibd.Usage     = D3D11_USAGE_IMMUTABLE;
    ibd.BindFlags = D3D11_BIND_INDEX_BUFFER;
    D3D11_SUBRESOURCE_DATA ibSd{ indices.data(), 0, 0 };
    if (FAILED(device->CreateBuffer(&ibd, &ibSd, &m_ib))) {
        return false;
    }

    return true;
}

void DebugHud::Shutdown() {
    m_ib.Reset();
    m_vb.Reset();
    m_sampler.Reset();
    m_fontSrv.Reset();
    m_fontTex.Reset();
    m_layout.Reset();
    m_ps.Reset();
    m_vs.Reset();
}

void DebugHud::PushQuad(float x0, float y0, float x1, float y1,
                        float u0, float v0, float u1, float v1,
                        float r, float g, float b, float a) {
    if (m_verts.size() + 4 > kMaxQuads * 4) {
        return;
    }
    m_verts.push_back({ x0, y0, u0, v0, r, g, b, a });
    m_verts.push_back({ x1, y0, u1, v0, r, g, b, a });
    m_verts.push_back({ x0, y1, u0, v1, r, g, b, a });
    m_verts.push_back({ x1, y1, u1, v1, r, g, b, a });
}

void DebugHud::PushSolidRect(float x0, float y0, float x1, float y1,
                             float r, float g, float b, float a) {
    PushQuad(x0, y0, x1, y1, -1.0f, 0.0f, -1.0f, 0.0f, r, g, b, a);
}

void DebugHud::PushOutlineRect(float x0, float y0, float x1, float y1, float t,
                               float r, float g, float b, float a) {
    PushSolidRect(x0, y0, x1, y0 + t, r, g, b, a);
    PushSolidRect(x0, y1 - t, x1, y1, r, g, b, a);
    PushSolidRect(x0, y0 + t, x0 + t, y1 - t, r, g, b, a);
    PushSolidRect(x1 - t, y0 + t, x1, y1 - t, r, g, b, a);
}

void DebugHud::PushText(float x, float y, const char* text,
                        float r, float g, float b, float a) {
    float cx = x;
    const float invW = 1.0f / static_cast<float>(kCellW * kCols);
    const float invH = 1.0f / static_cast<float>(kCellH * kRows);

    for (const char* p = text; *p; ++p) {
        unsigned char c = static_cast<unsigned char>(*p);
        if (c == '\n') {
            cx = x;
            y += static_cast<float>(kCellH);
            continue;
        }
        if (c < 32 || c >= 127) {
            cx += static_cast<float>(kCellW);
            continue;
        }
        int idx = c - 32;
        int col = idx % static_cast<int>(kCols);
        int row = idx / static_cast<int>(kCols);

        float u0 = static_cast<float>(col * kCellW) * invW;
        float v0 = static_cast<float>(row * kCellH) * invH;
        float u1 = u0 + static_cast<float>(kCellW) * invW;
        float v1 = v0 + static_cast<float>(kCellH) * invH;

        PushQuad(cx, y, cx + static_cast<float>(kCellW), y + static_cast<float>(kCellH),
                 u0, v0, u1, v1, r, g, b, a);
        cx += static_cast<float>(kCellW);
    }
}

void DebugHud::Render(
    ID3D11DeviceContext* ctx,
    ID3D11Buffer* frameCB,
    bool showHud,
    bool showOutlines,
    const DebugHudMetrics& metrics,
    const MonitorWindowsSnapshot* winSnap,
    uint32_t& ioDrawCalls)
{
    if (!showHud && !showOutlines) {
        return;
    }

    m_verts.clear();

    if (showOutlines && winSnap) {
        for (const auto& w : winSnap->windowsBottomToTop) {
            if (w.kind == TrackedWindowKind::Taskbar) {
                PushOutlineRect(w.leftDip, w.topDip, w.rightDip, w.bottomDip, 2.0f, 1.0f, 0.25f, 0.9f, 0.9f);
            } else if (w.kind == TrackedWindowKind::FlyoutOccluder) {
                PushOutlineRect(w.leftDip, w.topDip, w.rightDip, w.bottomDip, 1.5f, 1.0f, 0.6f, 0.2f, 0.85f);
            } else {
                PushOutlineRect(w.leftDip, w.topDip, w.rightDip, w.bottomDip, 1.5f, 0.2f, 0.85f, 1.0f, 0.8f);
            }

            if (w.hasLedge) {
                // Full ledge span in green
                PushSolidRect(w.leftDip, w.topDip - 2.0f, w.rightDip, w.topDip + 1.0f, 0.2f, 0.95f, 0.4f, 0.7f);
                // Uncovered visible spans in bright yellow
                for (const auto& sp : w.visibleLedgeSpans) {
                    PushSolidRect(w.leftDip + sp.x0, w.topDip - 3.0f, w.leftDip + sp.x1, w.topDip + 1.0f,
                                  1.0f, 0.95f, 0.2f, 0.95f);
                }
            }
        }
    }

    if (showHud) {
        const char* qualStr = metrics.qualityLevel == 0 ? "Low" : (metrics.qualityLevel == 1 ? "Med" : "High");
        static constexpr const char* kFrostModes[] = { "Off", "Height", "Normals", "Arrival", "Wipe" };
        const char* fDbg = kFrostModes[std::min<uint8_t>(metrics.frostDebugMode, 4)];
        char buf[512]{};
        std::snprintf(
            buf, sizeof(buf),
            "Snowling HUD | %.1f fps | Q:%s\n"
            "CPU: %.2f ms  GPU: %.2f ms\n"
            "Flakes: %u analytic + %u sim\n"
            "Ledges: %u  Draws: %u\n"
            "RAM: %.1f MB  Gust: %.2f\n"
            "Snowman: %s\n"
            "Frost: %.2f%s  View:%s (^G/^D)",
            metrics.fps, qualStr,
            metrics.cpuFrameMs, metrics.gpuFrameMs,
            metrics.analyticFlakes, metrics.cpuFlakes,
            metrics.ledgeCount, metrics.drawCalls + 1,
            metrics.workingSetMB, metrics.gustFactor,
            metrics.snowmanState,
            metrics.frostGrowth, metrics.frostGrowthForced ? "*" : "", fDbg);

        PushSolidRect(12.0f, 12.0f, 336.0f, 136.0f, 0.06f, 0.09f, 0.14f, 0.78f);
        PushOutlineRect(12.0f, 12.0f, 336.0f, 136.0f, 1.0f, 0.62f, 0.72f, 0.84f, 0.8f);
        PushText(20.0f, 18.0f, buf, 0.96f, 0.98f, 1.0f, 1.0f);
    }

    if (m_verts.empty()) {
        return;
    }

    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (SUCCEEDED(ctx->Map(m_vb.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
        std::memcpy(mapped.pData, m_verts.data(), m_verts.size() * sizeof(Vertex));
        ctx->Unmap(m_vb.Get(), 0);
    }

    const uint32_t quadCount = static_cast<uint32_t>(m_verts.size() / 4);
    UINT stride = sizeof(Vertex);
    UINT offset = 0;
    ID3D11Buffer* vbPtr = m_vb.Get();
    ctx->IASetInputLayout(m_layout.Get());
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->IASetVertexBuffers(0, 1, &vbPtr, &stride, &offset);
    ctx->IASetIndexBuffer(m_ib.Get(), DXGI_FORMAT_R16_UINT, 0);

    ctx->VSSetShader(m_vs.Get(), nullptr, 0);
    ctx->VSSetConstantBuffers(0, 1, &frameCB);

    ctx->PSSetShader(m_ps.Get(), nullptr, 0);
    ID3D11ShaderResourceView* srvs[] = { m_fontSrv.Get() };
    ctx->PSSetShaderResources(0, 1, srvs);
    ID3D11SamplerState* samps[] = { m_sampler.Get() };
    ctx->PSSetSamplers(0, 1, samps);

    ctx->DrawIndexed(quadCount * 6, 0, 0);
    ioDrawCalls += 1;
}

} // namespace snowling
