#include "weather/snow/snow_module.h"
#include "core/interval_ops.h"
#include "core/logger.h"
#include "core/monitor_mgr.h"
#include "core/window_tracker.h"

#include "shaders/flakes_vs.h"
#include "shaders/flakes_ps.h"
#include "shaders/dyn_flakes_vs.h"
#include "shaders/dyn_flakes_ps.h"
#include "shaders/punchout_vs.h"
#include "shaders/punchout_ps.h"
#include "shaders/window_deco_vs.h"
#include "shaders/window_deco_ps.h"
#include "shaders/frost_vs.h"
#include "shaders/frost_ps.h"
#include "shaders/snowman_vs.h"
#include "shaders/snowman_ps.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace snowling {

namespace {

constexpr uint32_t kAtlasSize = 128;
constexpr uint32_t kCellSize  = 64;

uint32_t XorShift32(uint32_t& state) {
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return state;
}

float Rand01(uint32_t& state) {
    return static_cast<float>(XorShift32(state) & 0x00FFFFFFu) / 16777216.0f;
}

float RandRange(uint32_t& state, float lo, float hi) {
    return lo + (hi - lo) * Rand01(state);
}

float Clamp01(float v) {
    return std::max(0.0f, std::min(1.0f, v));
}

float Smoothstep(float e0, float e1, float x) {
    float t = Clamp01((x - e0) / (e1 - e0));
    return t * t * (3.0f - 2.0f * t);
}

float SdSegment(float px, float py, float ax, float ay, float bx, float by) {
    float pax = px - ax, pay = py - ay;
    float bax = bx - ax, bay = by - ay;
    float denom = bax * bax + bay * bay;
    float h = denom > 1e-6f ? Clamp01((pax * bax + pay * bay) / denom) : 0.0f;
    float dx = pax - bax * h;
    float dy = pay - bay * h;
    return std::sqrt(dx * dx + dy * dy);
}

uint32_t PackFlakePixel(float alpha, float rimMix) {
    float r = (1.0f - rimMix) * 1.0f + rimMix * (159.0f / 255.0f);
    float g = (1.0f - rimMix) * 1.0f + rimMix * (184.0f / 255.0f);
    float b = (1.0f - rimMix) * 1.0f + rimMix * (214.0f / 255.0f);

    float a = Clamp01(alpha);
    uint32_t pb = static_cast<uint32_t>(std::lround(Clamp01(b * a) * 255.0f));
    uint32_t pg = static_cast<uint32_t>(std::lround(Clamp01(g * a) * 255.0f));
    uint32_t pr = static_cast<uint32_t>(std::lround(Clamp01(r * a) * 255.0f));
    uint32_t pa = static_cast<uint32_t>(std::lround(a * 255.0f));
    return (pa << 24) | (pr << 16) | (pg << 8) | pb;
}

// IEEE-754 float32 -> float16 (for R16_FLOAT heightmap uploads)
uint16_t FloatToHalf(float value) {
    uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    uint32_t sign = (bits >> 16) & 0x8000u;
    int32_t  exp  = static_cast<int32_t>((bits >> 23) & 0xFFu) - 127 + 15;
    uint32_t mant = bits & 0x007FFFFFu;
    if (exp <= 0) {
        return static_cast<uint16_t>(sign);
    }
    if (exp >= 31) {
        return static_cast<uint16_t>(sign | 0x7C00u);
    }
    return static_cast<uint16_t>(sign | (static_cast<uint32_t>(exp) << 10) | (mant >> 13));
}

} // namespace

bool SnowWeatherModule::Init(ID3D11Device* device, ID3D11DeviceContext* ctx) {
    m_device = device;
    m_ctx = ctx;

    m_dynScratch.reserve(kMaxDynFlakes);
    m_decoScratch.reserve(kMaxDecoInstances);
    m_sdfScratch.reserve(kMaxSdfPrims);
    m_frostEdgeScratch.reserve(kMaxFrostEdges);
    m_wind.Reset(m_rng);

    SYSTEMTIME st{};
    GetLocalTime(&st);
    m_seasonalAccessory = PickSeasonalAccessory(st.wMonth, st.wDay);

    if (!CreateShaders(device) ||
        !CreateFlakeAtlas(device) ||
        !CreateAnalyticBuffers(device) ||
        !CreateDynamicBuffers(device) ||
        !m_frost.Init(device)) {
        return false;
    }
    return true;
}

void SnowWeatherModule::Shutdown() {
    m_frost.Shutdown();
    m_icicles.ClearAll();
    m_monitors.clear();

    m_punchCB.Reset();
    m_frostEdgeSrv.Reset();
    m_frostEdgeBuf.Reset();
    m_sdfSrv.Reset();
    m_sdfBuf.Reset();
    m_decoSrv.Reset();
    m_decoBuf.Reset();
    m_dynSrv.Reset();
    m_dynBuf.Reset();
    m_midNearSrv.Reset();
    m_midNearBuf.Reset();
    m_farSrv.Reset();
    m_farBuf.Reset();
    m_atlasSrv.Reset();
    m_atlasTex.Reset();
    m_wrapClamp.Reset();
    m_linearWrap.Reset();
    m_linearClamp.Reset();
    m_premulBlend.Reset();
    m_punchBlend.Reset();
    m_psSnowman.Reset();
    m_vsSnowman.Reset();
    m_psFrost.Reset();
    m_vsFrost.Reset();
    m_psDeco.Reset();
    m_vsDeco.Reset();
    m_psPunchout.Reset();
    m_vsPunchout.Reset();
    m_psDynFlakes.Reset();
    m_vsDynFlakes.Reset();
    m_psFlakes.Reset();
    m_vsFlakes.Reset();
    m_ctx = nullptr;
    m_device = nullptr;
}

bool SnowWeatherModule::CreateShaders(ID3D11Device* device) {
    if (FAILED(device->CreateVertexShader(g_vs_flakes, sizeof(g_vs_flakes), nullptr, &m_vsFlakes)) ||
        FAILED(device->CreatePixelShader(g_ps_flakes, sizeof(g_ps_flakes), nullptr, &m_psFlakes)) ||
        FAILED(device->CreateVertexShader(g_vs_dyn_flakes, sizeof(g_vs_dyn_flakes), nullptr, &m_vsDynFlakes)) ||
        FAILED(device->CreatePixelShader(g_ps_dyn_flakes, sizeof(g_ps_dyn_flakes), nullptr, &m_psDynFlakes)) ||
        FAILED(device->CreateVertexShader(g_vs_punchout, sizeof(g_vs_punchout), nullptr, &m_vsPunchout)) ||
        FAILED(device->CreatePixelShader(g_ps_punchout, sizeof(g_ps_punchout), nullptr, &m_psPunchout)) ||
        FAILED(device->CreateVertexShader(g_vs_window_deco, sizeof(g_vs_window_deco), nullptr, &m_vsDeco)) ||
        FAILED(device->CreatePixelShader(g_ps_window_deco, sizeof(g_ps_window_deco), nullptr, &m_psDeco)) ||
        FAILED(device->CreateVertexShader(g_vs_frost, sizeof(g_vs_frost), nullptr, &m_vsFrost)) ||
        FAILED(device->CreatePixelShader(g_ps_frost, sizeof(g_ps_frost), nullptr, &m_psFrost)) ||
        FAILED(device->CreateVertexShader(g_vs_snowman, sizeof(g_vs_snowman), nullptr, &m_vsSnowman)) ||
        FAILED(device->CreatePixelShader(g_ps_snowman, sizeof(g_ps_snowman), nullptr, &m_psSnowman))) {
        Logger::Error(L"Failed creating one or more Snow shaders.");
        return false;
    }

    D3D11_SAMPLER_DESC samp{};
    samp.Filter   = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    samp.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
    samp.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
    samp.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    samp.MaxLOD   = D3D11_FLOAT32_MAX;
    if (FAILED(device->CreateSamplerState(&samp, &m_linearClamp))) return false;

    samp.AddressU = D3D11_TEXTURE_ADDRESS_WRAP;
    samp.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
    if (FAILED(device->CreateSamplerState(&samp, &m_wrapClamp))) return false;

    samp.AddressU = D3D11_TEXTURE_ADDRESS_WRAP;
    samp.AddressV = D3D11_TEXTURE_ADDRESS_WRAP;
    if (FAILED(device->CreateSamplerState(&samp, &m_linearWrap))) return false;

    // Punch-out blend: clears destination alpha & color inside rounded rect
    D3D11_BLEND_DESC punchDesc{};
    punchDesc.RenderTarget[0].BlendEnable           = TRUE;
    punchDesc.RenderTarget[0].SrcBlend              = D3D11_BLEND_ZERO;
    punchDesc.RenderTarget[0].DestBlend             = D3D11_BLEND_INV_SRC_ALPHA;
    punchDesc.RenderTarget[0].BlendOp               = D3D11_BLEND_OP_ADD;
    punchDesc.RenderTarget[0].SrcBlendAlpha         = D3D11_BLEND_ZERO;
    punchDesc.RenderTarget[0].DestBlendAlpha        = D3D11_BLEND_INV_SRC_ALPHA;
    punchDesc.RenderTarget[0].BlendOpAlpha          = D3D11_BLEND_OP_ADD;
    punchDesc.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    if (FAILED(device->CreateBlendState(&punchDesc, &m_punchBlend))) return false;

    D3D11_BLEND_DESC premulDesc{};
    premulDesc.RenderTarget[0].BlendEnable           = TRUE;
    premulDesc.RenderTarget[0].SrcBlend              = D3D11_BLEND_ONE;
    premulDesc.RenderTarget[0].DestBlend             = D3D11_BLEND_INV_SRC_ALPHA;
    premulDesc.RenderTarget[0].BlendOp               = D3D11_BLEND_OP_ADD;
    premulDesc.RenderTarget[0].SrcBlendAlpha         = D3D11_BLEND_ONE;
    premulDesc.RenderTarget[0].DestBlendAlpha        = D3D11_BLEND_INV_SRC_ALPHA;
    premulDesc.RenderTarget[0].BlendOpAlpha          = D3D11_BLEND_OP_ADD;
    premulDesc.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    if (FAILED(device->CreateBlendState(&premulDesc, &m_premulBlend))) return false;

    return true;
}

bool SnowWeatherModule::CreateFlakeAtlas(ID3D11Device* device) {
    std::vector<uint32_t> pixels(kAtlasSize * kAtlasSize, 0);

    for (uint32_t y = 0; y < kCellSize; ++y) {
        for (uint32_t x = 0; x < kCellSize; ++x) {
            const float nx = (static_cast<float>(x) + 0.5f) / static_cast<float>(kCellSize) * 2.0f - 1.0f;
            const float ny = (static_cast<float>(y) + 0.5f) / static_cast<float>(kCellSize) * 2.0f - 1.0f;
            const float r = std::sqrt(nx * nx + ny * ny);

            // (0,0) Soft dot
            {
                float alpha = std::pow(1.0f - Smoothstep(0.16f, 0.90f, r), 1.35f);
                float rimMix = Smoothstep(0.20f, 0.85f, r) * 0.35f;
                pixels[y * kAtlasSize + x] = PackFlakePixel(alpha, rimMix);
            }

            // (1,0) 6-arm crystal
            {
                float ang = std::atan2(ny, nx);
                constexpr float kSector = 3.14159265f / 3.0f;
                ang = std::fmod(std::abs(ang), kSector);
                if (ang > kSector * 0.5f) ang = kSector - ang;
                float wx = r * std::cos(ang);
                float wy = r * std::sin(ang);

                float dMain = SdSegment(wx, wy, 0.0f, 0.0f, 0.84f, 0.0f);
                float dBr1  = SdSegment(wx, wy, 0.34f, 0.0f, 0.56f, 0.22f);
                float dBr2  = SdSegment(wx, wy, 0.58f, 0.0f, 0.74f, 0.14f);
                float dCore = std::max(0.0f, r - 0.11f);
                float d = std::min({ dMain, dBr1, dBr2, dCore });

                float alpha = 1.0f - Smoothstep(0.025f, 0.095f, d);
                float glow  = (1.0f - Smoothstep(0.0f, 0.55f, r)) * 0.22f;
                float combined = Clamp01(std::max(alpha, glow));
                float rimMix = Smoothstep(0.03f, 0.12f, d) * 0.32f;
                pixels[y * kAtlasSize + (x + kCellSize)] = PackFlakePixel(combined, rimMix);
            }

            // (0,1) Bokeh disc
            {
                float disc = 1.0f - Smoothstep(0.68f, 0.94f, r);
                float ring = std::exp(-std::pow((r - 0.74f) / 0.12f, 2.0f)) * 0.35f;
                float alpha = Clamp01(disc * 0.65f + ring);
                float rimMix = Smoothstep(0.35f, 0.85f, r) * 0.35f;
                pixels[(y + kCellSize) * kAtlasSize + x] = PackFlakePixel(alpha, rimMix);
            }

            // (1,1) Sparkle / shard cross
            {
                float dX = SdSegment(nx, ny, -0.78f, 0.0f, 0.78f, 0.0f);
                float dY = SdSegment(nx, ny, 0.0f, -0.78f, 0.0f, 0.78f);
                float d  = std::min(dX, dY);
                float alpha = Clamp01((1.0f - Smoothstep(0.01f, 0.09f, d)) * (1.0f - Smoothstep(0.2f, 0.92f, r)));
                pixels[(y + kCellSize) * kAtlasSize + (x + kCellSize)] = PackFlakePixel(alpha, 0.2f);
            }
        }
    }

    D3D11_TEXTURE2D_DESC td{};
    td.Width = kAtlasSize;
    td.Height = kAtlasSize;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    td.SampleDesc = { 1, 0 };
    td.Usage = D3D11_USAGE_IMMUTABLE;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;

    D3D11_SUBRESOURCE_DATA sd{ pixels.data(), kAtlasSize * sizeof(uint32_t), 0 };
    if (FAILED(device->CreateTexture2D(&td, &sd, &m_atlasTex))) return false;
    if (FAILED(device->CreateShaderResourceView(m_atlasTex.Get(), nullptr, &m_atlasSrv))) return false;
    return true;
}

bool SnowWeatherModule::CreateAnalyticBuffers(ID3D11Device* device) {
    // Support up to 4K + Blizzard (2.2x) cleanly using immutable instance buffers
    m_maxFarFlakes = 1600;
    m_maxMidNearFlakes = 640; // ~75% MID analytic + ~25% NEAR bokeh interleaved

    auto makeFlake = [&](uint32_t layer, uint32_t sprite,
                         float minSpeed, float maxSpeed,
                         float minSize, float maxSize,
                         float minAlpha, float maxAlpha) {
        FlakeInstanceGPU f{};
        f.basePosNorm[0] = Rand01(m_rng);
        f.basePosNorm[1] = Rand01(m_rng);
        f.speedDip       = RandRange(m_rng, minSpeed, maxSpeed);
        f.sizeDip        = RandRange(m_rng, minSize, maxSize);
        f.swayAmpDip     = RandRange(m_rng, 6.0f, 28.0f);
        f.swayFreq       = RandRange(m_rng, 0.5f, 1.6f);
        f.phase          = RandRange(m_rng, 0.0f, 6.2831853f);
        uint32_t aByte   = static_cast<uint32_t>(std::lround(RandRange(m_rng, minAlpha, maxAlpha) * 255.0f));
        f.packedMeta     = (sprite & 0x3u) | ((layer & 0x3u) << 2) | ((aByte & 0xFFu) << 8);
        return f;
    };

    auto createStructured = [&](const std::vector<FlakeInstanceGPU>& vec,
                                Microsoft::WRL::ComPtr<ID3D11Buffer>& buf,
                                Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>& srv) {
        D3D11_BUFFER_DESC bd{};
        bd.ByteWidth           = static_cast<UINT>(vec.size() * sizeof(FlakeInstanceGPU));
        bd.Usage               = D3D11_USAGE_IMMUTABLE;
        bd.BindFlags           = D3D11_BIND_SHADER_RESOURCE;
        bd.MiscFlags           = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
        bd.StructureByteStride = sizeof(FlakeInstanceGPU);
        D3D11_SUBRESOURCE_DATA sd{ vec.data(), 0, 0 };
        if (FAILED(device->CreateBuffer(&bd, &sd, &buf))) return false;

        D3D11_SHADER_RESOURCE_VIEW_DESC srvd{};
        srvd.Format = DXGI_FORMAT_UNKNOWN;
        srvd.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
        srvd.Buffer.NumElements = static_cast<UINT>(vec.size());
        return SUCCEEDED(device->CreateShaderResourceView(buf.Get(), &srvd, &srv));
    };

    std::vector<FlakeInstanceGPU> farVec(m_maxFarFlakes);
    for (uint32_t i = 0; i < m_maxFarFlakes; ++i) {
        farVec[i] = makeFlake(0u, 0u, 25.0f, 45.0f, 1.8f, 3.4f, 0.35f, 0.60f);
    }
    if (!createStructured(farVec, m_farBuf, m_farSrv)) return false;

    std::vector<FlakeInstanceGPU> mnVec(m_maxMidNearFlakes);
    for (uint32_t i = 0; i < m_maxMidNearFlakes; ++i) {
        // Interleave ~74% MID (every 4th is NEAR bokeh) so scaling count keeps exact ratio
        if ((i % 4u) == 3u) {
            uint32_t sp = (Rand01(m_rng) < 0.70f) ? 2u : 1u;
            mnVec[i] = makeFlake(2u, sp, 90.0f, 140.0f, 10.0f, 16.0f, 0.20f, 0.35f);
        } else {
            uint32_t sp = (Rand01(m_rng) < 0.25f) ? 1u : 0u;
            mnVec[i] = makeFlake(1u, sp, 48.0f, 78.0f, 3.2f, 6.0f, 0.65f, 0.90f);
        }
    }
    return createStructured(mnVec, m_midNearBuf, m_midNearSrv);
}

bool SnowWeatherModule::CreateDynamicBuffers(ID3D11Device* device) {
    auto createDynStructured = [&](uint32_t maxCount, uint32_t stride,
                                   Microsoft::WRL::ComPtr<ID3D11Buffer>& buf,
                                   Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>& srv) {
        D3D11_BUFFER_DESC bd{};
        bd.ByteWidth           = maxCount * stride;
        bd.Usage               = D3D11_USAGE_DYNAMIC;
        bd.BindFlags           = D3D11_BIND_SHADER_RESOURCE;
        bd.CPUAccessFlags      = D3D11_CPU_ACCESS_WRITE;
        bd.MiscFlags           = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
        bd.StructureByteStride = stride;
        if (FAILED(device->CreateBuffer(&bd, nullptr, &buf))) return false;

        D3D11_SHADER_RESOURCE_VIEW_DESC srvd{};
        srvd.Format = DXGI_FORMAT_UNKNOWN;
        srvd.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
        srvd.Buffer.NumElements = maxCount;
        return SUCCEEDED(device->CreateShaderResourceView(buf.Get(), &srvd, &srv));
    };

    if (!createDynStructured(kMaxDynFlakes, sizeof(DynFlakeInstanceGPU), m_dynBuf, m_dynSrv)) return false;
    if (!createDynStructured(kMaxDecoInstances, sizeof(DecoInstanceGPU), m_decoBuf, m_decoSrv)) return false;
    if (!createDynStructured(kMaxSdfPrims, sizeof(SdfPrimGPU), m_sdfBuf, m_sdfSrv)) return false;
    if (!createDynStructured(kMaxFrostEdges, sizeof(FrostEdgeInstanceGPU), m_frostEdgeBuf, m_frostEdgeSrv)) return false;

    D3D11_BUFFER_DESC cbd{};
    cbd.ByteWidth      = sizeof(PunchoutCBData);
    cbd.Usage          = D3D11_USAGE_DYNAMIC;
    cbd.BindFlags      = D3D11_BIND_CONSTANT_BUFFER;
    cbd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    return SUCCEEDED(device->CreateBuffer(&cbd, nullptr, &m_punchCB));
}

bool SnowWeatherModule::CreateHeightmapTexture(ID3D11Device* device, MonitorSnowState& mon) {
    D3D11_TEXTURE2D_DESC td{};
    td.Width     = kHeightmapMaxCols; // 2048 cols (4096 DIP max width)
    td.Height    = kMaxLedgesPerMon;  // 32 rows
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format    = DXGI_FORMAT_R16_FLOAT;
    td.SampleDesc = { 1, 0 };
    td.Usage     = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;

    if (FAILED(device->CreateTexture2D(&td, nullptr, &mon.heightmapTex))) return false;
    return SUCCEEDED(device->CreateShaderResourceView(mon.heightmapTex.Get(), nullptr, &mon.heightmapSrv));
}

void SnowWeatherModule::OnMonitorsChanged(const std::vector<MonitorInfo>& monitors) {
    m_monitors.resize(monitors.size());
    for (size_t i = 0; i < monitors.size(); ++i) {
        auto& mon = m_monitors[i];
        mon.widthDip   = monitors[i].widthDip;
        mon.heightDip  = monitors[i].heightDip;
        mon.deviceName = monitors[i].deviceName;
        if (!mon.heightmapTex && m_device) {
            CreateHeightmapTexture(m_device, mon);
        }
        mon.particles.Init();
        mon.bird.Reset();

        // Scale landing flake capacity for up to Blizzard (2.2x)
        float areaScale = std::clamp((mon.widthDip * mon.heightDip) / (1920.0f * 1080.0f), 0.5f, 3.0f);
        size_t maxLanding = std::clamp(static_cast<size_t>(std::lround(55.0f * areaScale * 2.2f)), size_t(40), size_t(160));
        mon.landingFlakes.ResizeAndSeed(maxLanding, mon.widthDip, mon.heightDip, m_rng);
    }

    if (m_device) {
        m_frost.OnMonitorsChanged(m_device, monitors);
    }
}

int SnowWeatherModule::FindOrAllocLedge(MonitorSnowState& mon, HWND hwnd, bool isTaskbar) {
    for (int i = 0; i < static_cast<int>(kMaxLedgesPerMon); ++i) {
        if (mon.ledges[i].active && mon.ledges[i].hwnd == hwnd) {
            return i;
        }
    }
    // Taskbar reserves slot 0 if free or allocates any free slot
    int start = isTaskbar ? 0 : 1;
    for (int i = start; i < static_cast<int>(kMaxLedgesPerMon); ++i) {
        if (!mon.ledges[i].active) {
            return i;
        }
    }
    if (isTaskbar) {
        for (int i = 0; i < static_cast<int>(kMaxLedgesPerMon); ++i) {
            if (!mon.ledges[i].active) return i;
        }
    }
    return -1;
}

void SnowWeatherModule::UpdateLedgesForMonitor(
    uint32_t monIdx,
    MonitorSnowState& mon,
    const MonitorWindowsSnapshot* winSnap,
    const WorldSnapshot& world)
{
    for (auto& slot : mon.ledges) {
        slot.seenThisTick = false;
    }

    uint32_t activeCount = 0;
    if (winSnap && world.windowSnowEnabled) {
        for (const auto& w : winSnap->windowsBottomToTop) {
            if (!w.hasLedge) continue;
            const float wDip = w.rightDip - w.leftDip;
            if (wDip < 80.0f) continue;

            const bool isTb = (w.kind == TrackedWindowKind::Taskbar);
            int idx = FindOrAllocLedge(mon, w.hwnd, isTb);
            if (idx < 0) continue;

            auto& slot = mon.ledges[idx];
            if (!slot.active) {
                slot.active = true;
                slot.hwnd = w.hwnd;
                slot.isTaskbar = isTb;
                slot.prevLeftDip = w.leftDip;
                slot.prevTopDip = w.topDip;
                slot.prevWidthDip = wDip;
                slot.cornerRadiusDip = w.cornerRadiusDip;
                slot.heightmap.Init(wDip, isTb ? 26.0f : 18.0f, isTb ? 0.0f : w.cornerRadiusDip);
            } else {
                // Resize handling
                if (std::abs(wDip - slot.prevWidthDip) > 1.0f) {
                    float dropped = slot.heightmap.Resize(wDip);
                    if (dropped > 1.0f) {
                        int count = std::min(16, static_cast<int>(std::ceil(dropped * 0.4f)));
                        for (int k = 0; k < count; ++k) {
                            mon.particles.Spawn(
                                w.rightDip - RandRange(m_rng, 2.0f, 12.0f),
                                w.topDip - RandRange(m_rng, 1.0f, 6.0f),
                                RandRange(m_rng, -20.0f, 25.0f),
                                RandRange(m_rng, 15.0f, 45.0f),
                                RandRange(m_rng, 2.5f, 4.5f),
                                RandRange(m_rng, 0.7f, 1.3f));
                        }
                    }
                    slot.prevWidthDip = wDip;
                }

                // Motion shedding (fast-moved window sheds <= 20 particles opposite to motion)
                float dx = w.leftDip - slot.prevLeftDip;
                float dy = w.topDip - slot.prevTopDip;
                float moveDist = std::abs(dx) + std::abs(dy);
                if (moveDist > 16.0f && slot.heightmap.TotalSnowMass() > 8.0f) {
                    int shedCount = std::min(20, static_cast<int>(moveDist * 0.25f));
                    for (int k = 0; k < shedCount; ++k) {
                        float lx = RandRange(m_rng, 8.0f, std::max(10.0f, wDip - 8.0f));
                        float h = slot.heightmap.SampleHeightDip(lx);
                        if (h > 0.8f) {
                            slot.heightmap.DrainRange(lx - 3.0f, lx + 3.0f, 0.35f);
                            mon.particles.Spawn(
                                w.leftDip + lx,
                                w.topDip - h,
                                -dx * 2.2f + RandRange(m_rng, -25.0f, 25.0f),
                                -dy * 1.5f + RandRange(m_rng, -20.0f, 15.0f),
                                RandRange(m_rng, 2.5f, 4.5f),
                                RandRange(m_rng, 0.6f, 1.2f));
                        }
                    }
                }
                slot.prevLeftDip = w.leftDip;
                slot.prevTopDip = w.topDip;
            }

            slot.seenThisTick = true;
            slot.heightmap.RelaxDirty(m_rng);
            if (world.slowMeltEnabled) {
                slot.heightmap.Melt(world.dt * 0.04f);
            }
            ++activeCount;
        }
    }
    mon.activeLedgeCount = activeCount;

    // Handle closed / minimized / hidden taskbar windows -> poof!
    for (auto& slot : mon.ledges) {
        if (slot.active && !slot.seenThisTick) {
            if (world.poofEnabled && slot.heightmap.TotalSnowMass() > 4.0f) {
                int poofCount = std::min(24, static_cast<int>(slot.prevWidthDip / 28.0f));
                for (int k = 0; k < poofCount; ++k) {
                    float lx = RandRange(m_rng, 8.0f, std::max(10.0f, slot.prevWidthDip - 8.0f));
                    float h = slot.heightmap.SampleHeightDip(lx);
                    mon.particles.Spawn(
                        slot.prevLeftDip + lx,
                        slot.prevTopDip - h * 0.5f,
                        RandRange(m_rng, -45.0f, 45.0f),
                        RandRange(m_rng, -55.0f, -10.0f),
                        RandRange(m_rng, 3.5f, 7.0f),
                        RandRange(m_rng, 0.45f, 0.9f));
                }
            }
            slot.active = false;
            slot.hwnd = nullptr;
            slot.heightmap.Clear();
        }
    }

    // Gust powder blow-off (<= 30 particles per ledge when gust peaks)
    if (world.gustsEnabled && m_wind.gustFactor > 0.65f && m_gustPowderTimer <= 0.0f) {
        for (auto& slot : mon.ledges) {
            if (!slot.active || slot.heightmap.TotalSnowMass() < 12.0f) continue;
            int blown = 0;
            for (int k = 0; k < 24 && blown < 30; ++k) {
                float lx = RandRange(m_rng, 8.0f, std::max(10.0f, slot.prevWidthDip - 8.0f));
                float h = slot.heightmap.SampleHeightDip(lx);
                if (h > 1.5f) {
                    slot.heightmap.DrainRange(lx - 2.0f, lx + 2.0f, 0.25f);
                    mon.particles.Spawn(
                        slot.prevLeftDip + lx,
                        slot.prevTopDip - h,
                        m_wind.currentWindDipPerSec * 0.85f + RandRange(m_rng, -20.0f, 20.0f),
                        RandRange(m_rng, -35.0f, -5.0f),
                        RandRange(m_rng, 2.2f, 4.0f),
                        RandRange(m_rng, 0.6f, 1.3f));
                    ++blown;
                }
            }
        }
    }

    // Snowman build trigger & update on primary monitor (index 0)
    if (monIdx == 0 && winSnap && winSnap->taskbarVisible && winSnap->taskbarIndex >= 0 && world.snowmanEnabled) {
        const auto& tbWin = winSnap->windowsBottomToTop[winSnap->taskbarIndex];
        LedgeHeightmap* tbHm = nullptr;
        for (auto& slot : mon.ledges) {
            if (slot.active && slot.isTaskbar) {
                tbHm = &slot.heightmap;
                break;
            }
        }

        if (m_snowman.state == SnowmanBuildState::Hidden && tbHm) {
            float anchorPref = (world.snowmanAnchor == 1) ? 0.72f :
                               ((world.snowmanAnchor == 2) ? RandRange(m_rng, 0.15f, 0.80f) : 0.18f);
            float spotX = 0.0f;
            if (tbHm->FindSnowmanSpot(120.0f, 10.0f, anchorPref, spotX)) {
                m_snowman.StartBuild(tbWin.leftDip + spotX, tbWin.topDip, mon.deviceName);
            }
        } else if (m_snowman.state != SnowmanBuildState::Hidden) {
            m_snowman.baseYDip = tbWin.topDip;
            float cx = 0.0f, cy = 0.0f;
            MonitorInfo tmpMon{};
            tmpMon.boundsPx = { 0, 0, static_cast<LONG>(mon.widthDip), static_cast<LONG>(mon.heightDip) };
            tmpMon.dpiScale = 1.0f;
            // Cursor is already converted in Update() using real MonitorInfo; handle below
            (void)cx; (void)cy; (void)tmpMon;
        }
    } else if (monIdx == 0 && (!world.snowmanEnabled || (winSnap && !winSnap->taskbarVisible))) {
        if (m_snowman.state != SnowmanBuildState::Hidden && m_snowman.state != SnowmanBuildState::Melting) {
            if (!world.snowmanEnabled) m_snowman.ResetToHidden();
            else if (winSnap && !winSnap->taskbarVisible) m_snowman.TriggerMelt();
        }
    }
}

void SnowWeatherModule::UpdateLandingFlakesForMonitor(
    MonitorSnowState& mon,
    const MonitorWindowsSnapshot* winSnap,
    const WorldSnapshot& world)
{
    auto& soa = mon.landingFlakes;
    float areaScale = std::clamp((mon.widthDip * mon.heightDip) / (1920.0f * 1080.0f), 0.5f, 3.0f);
    size_t activeTarget = std::min(soa.xDip.size(),
                                   static_cast<size_t>(std::lround(50.0f * areaScale * world.intensityScale)));

    // Scale deposit so Snowfall (~1.0x) reaches ~60% of 18 DIP cap (~10.8 DIP) in ~10 min
    const float rateScale = 10.0f / std::max(1.0f, world.accumulationMinutesTo60Pct);
    const float depositAmount = 2.6f * rateScale;

    for (size_t i = 0; i < activeTarget; ++i) {
        float prevY = soa.yDip[i];
        float sway = std::sin(static_cast<float>(world.wrappedTimeSec) * soa.swayFreq[i] + soa.phase[i]) * soa.swayAmp[i] * 0.8f;
        soa.xDip[i] += (m_wind.currentWindDipPerSec * 0.75f + sway) * world.dt;
        soa.yDip[i] += soa.speedDip[i] * world.dt;

        if (soa.xDip[i] < -16.0f) soa.xDip[i] += mon.widthDip + 32.0f;
        if (soa.xDip[i] > mon.widthDip + 16.0f) soa.xDip[i] -= mon.widthDip + 32.0f;

        bool landed = false;
        if (winSnap && world.windowSnowEnabled && soa.yDip[i] >= 0.0f) {
            // Check visible ledges top-to-bottom (reverse of bottomToTop)
            const auto& wins = winSnap->windowsBottomToTop;
            for (size_t wi = wins.size(); wi > 0; --wi) {
                const auto& w = wins[wi - 1];
                if (!w.hasLedge || w.visibleLedgeSpans.empty()) continue;
                if (prevY <= w.topDip + 2.0f && soa.yDip[i] >= w.topDip - 2.0f) {
                    float localX = soa.xDip[i] - w.leftDip;
                    bool onVisibleSpan = false;
                    for (const auto& sp : w.visibleLedgeSpans) {
                        if (localX >= sp.x0 && localX <= sp.x1) {
                            onVisibleSpan = true;
                            break;
                        }
                    }
                    if (onVisibleSpan) {
                        for (auto& slot : mon.ledges) {
                            if (slot.active && slot.hwnd == w.hwnd) {
                                slot.heightmap.Deposit(localX, depositAmount);
                                landed = true;
                                break;
                            }
                        }
                    }
                    if (landed) break;
                }
            }
        }

        if (landed || soa.yDip[i] > mon.heightDip + 16.0f) {
            soa.yDip[i] = RandRange(m_rng, -40.0f, -4.0f);
            soa.xDip[i] = RandRange(m_rng, 0.0f, mon.widthDip);
        }
    }
}

void SnowWeatherModule::UploadDirtyHeightmaps(MonitorSnowState& mon) {
    if (!m_ctx || !mon.heightmapTex) return;
    for (uint32_t row = 0; row < kMaxLedgesPerMon; ++row) {
        auto& slot = mon.ledges[row];
        if (!slot.heightmap.gpuDirty) continue;

        for (uint32_t c = 0; c < kHeightmapMaxCols; ++c) {
            m_fp16RowScratch[c] = (c < slot.heightmap.activeCols) ? FloatToHalf(slot.heightmap.cols[c]) : 0u;
        }
        D3D11_BOX box{ 0, row, 0, kHeightmapMaxCols, row + 1, 1 };
        m_ctx->UpdateSubresource(mon.heightmapTex.Get(), 0, &box, m_fp16RowScratch.data(), kHeightmapMaxCols * 2, 0);
        slot.heightmap.gpuDirty = false;
    }
}

void SnowWeatherModule::Update(
    const WorldSnapshot& world,
    const std::vector<MonitorInfo>& monitors,
    const std::vector<MonitorWindowsSnapshot>& windowsPerMon)
{
    m_wind.Update(world.dt, world.gustsEnabled, m_rng);

    if (m_gustPowderTimer > 0.0f) {
        m_gustPowderTimer -= world.dt;
    } else if (m_wind.gustFactor > 0.65f) {
        m_gustPowderTimer = 0.25f;
    }

    m_windowsCopyScratch.resize(monitors.size());
    m_taskbarTopScratch.resize(monitors.size());

    for (size_t i = 0; i < monitors.size() && i < m_monitors.size(); ++i) {
        auto& mon = m_monitors[i];
        const MonitorWindowsSnapshot* winSnap = (i < windowsPerMon.size()) ? &windowsPerMon[i] : nullptr;

        UpdateLedgesForMonitor(static_cast<uint32_t>(i), mon, winSnap, world);
        UpdateLandingFlakesForMonitor(mon, winSnap, world);
        mon.particles.Update(world.dt, 55.0f, m_wind.currentWindDipPerSec);

        // Update snowman on primary monitor
        if (i == 0 && m_snowman.state != SnowmanBuildState::Hidden) {
            float cxDip = 0.0f, cyDip = 0.0f;
            MonitorManager::PhysicalPointToMonitorDip(monitors[0], world.cursorPx, cxDip, cyDip);
            LedgeHeightmap* tbHm = nullptr;
            for (auto& slot : mon.ledges) {
                if (slot.active && slot.isTaskbar) { tbHm = &slot.heightmap; break; }
            }
            m_snowman.Update(
                world.dt, tbHm, cxDip, cyDip,
                m_wind.currentWindDipPerSec, m_wind.gustFactor,
                world.idleInputSec, world.intensityScale > 0.0f, m_rng);

            if (m_snowman.state == SnowmanBuildState::Draining && Rand01(m_rng) < 0.45f) {
                float sx = m_snowman.xDip + RandRange(m_rng, -70.0f, 70.0f);
                mon.particles.Spawn(sx, m_snowman.baseYDip - 6.0f,
                                    (m_snowman.xDip - sx) * 2.4f, RandRange(m_rng, -35.0f, -10.0f),
                                    RandRange(m_rng, 2.5f, 4.0f), 0.45f);
            }
            if (m_snowman.tadaSparklePending) {
                m_snowman.tadaSparklePending = false;
                for (int sp = 0; sp < 14; ++sp) {
                    mon.particles.Spawn(
                        m_snowman.xDip + RandRange(m_rng, -24.0f, 24.0f),
                        m_snowman.baseYDip - RandRange(m_rng, 20.0f, 95.0f),
                        RandRange(m_rng, -55.0f, 55.0f),
                        RandRange(m_rng, -85.0f, -15.0f),
                        RandRange(m_rng, 4.0f, 7.0f),
                        0.75f, 0xFFF7C6u);
                }
            }
        }

        // Update stretch taskbar bird
        if (winSnap && winSnap->taskbarVisible && winSnap->taskbarIndex >= 0) {
            const auto& tbWin = winSnap->windowsBottomToTop[winSnap->taskbarIndex];
            LedgeHeightmap* tbHm = nullptr;
            for (auto& slot : mon.ledges) {
                if (slot.active && slot.isTaskbar) { tbHm = &slot.heightmap; break; }
            }
            mon.bird.Update(world.dt, world.birdEnabled, tbWin.rightDip - tbWin.leftDip, tbWin.topDip, tbHm, m_rng);
            m_taskbarTopScratch[i] = tbWin.topDip;
        } else {
            mon.bird.Reset();
            m_taskbarTopScratch[i] = mon.heightDip;
        }

        if (winSnap) {
            m_windowsCopyScratch[i] = winSnap->windowsBottomToTop;
        } else {
            m_windowsCopyScratch[i].clear();
        }
    }

    m_lastQualityLevel = world.qualityLevel;
    m_lastFrostDebugMode = world.frostDebugMode;
    m_frost.PollUploadIfReady(m_device);
    m_frost.Update(world.dt, world.frostEnabled, world.frostGrowthOverride,
                   monitors, m_windowsCopyScratch, world.cursorPx, world.prevCursorPx, m_rng);
    m_icicles.Update(world.dt, world.iciclesEnabled, m_windowsCopyScratch, m_taskbarTopScratch, m_rng);
}

void SnowWeatherModule::FillFrameCB(uint32_t, FrameCBData& cb) const {
    cb.windOffsetDip[0] = static_cast<float>(m_wind.windOffsetDip);
    cb.windOffsetDip[1] = 0.0f;
    cb.windStrength     = m_wind.currentWindDipPerSec;
    cb.gustFactor       = m_wind.gustFactor;
    cb.screenFrost      = m_frost.ScreenFrostLevel();
    cb.qualityLevel     = static_cast<float>(m_lastQualityLevel);
    cb.frostDebugMode   = static_cast<float>(m_lastFrostDebugMode);
    cb.frostFade        = m_frost.FadeInAlpha();
}

void SnowWeatherModule::RenderFar(MonitorRenderContext& rc, const WorldSnapshot& world) {
    if (rc.monitorIndex >= m_monitors.size()) return;
    auto& mon = m_monitors[rc.monitorIndex];

    UploadDirtyHeightmaps(mon);
    m_frost.UploadDirtyMasks(rc.ctx);

    float areaScale = std::clamp((mon.widthDip * mon.heightDip) / (1920.0f * 1080.0f), 0.5f, 3.0f);
    float qualScale = (world.qualityLevel == 0) ? 0.35f : ((world.qualityLevel == 1) ? 0.65f : 1.0f);
    uint32_t farCount = std::min(m_maxFarFlakes,
                                 static_cast<uint32_t>(std::lround(250.0f * areaScale * world.intensityScale * qualScale)));
    mon.lastFarCount = farCount;
    if (farCount == 0) return;

    auto* ctx = rc.ctx;
    ctx->IASetInputLayout(nullptr);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    ctx->VSSetShader(m_vsFlakes.Get(), nullptr, 0);
    ctx->VSSetConstantBuffers(0, 1, &rc.frameCB);
    ID3D11ShaderResourceView* vsSrvs[] = { m_farSrv.Get() };
    ctx->VSSetShaderResources(0, 1, vsSrvs);

    ctx->PSSetShader(m_psFlakes.Get(), nullptr, 0);
    ID3D11ShaderResourceView* psSrvs[] = { m_atlasSrv.Get() };
    ctx->PSSetShaderResources(1, 1, psSrvs);
    ID3D11SamplerState* samps[] = { m_linearClamp.Get() };
    ctx->PSSetSamplers(0, 1, samps);

    ctx->DrawInstanced(4, farCount, 0, 0);
    rc.drawCallCount += 1;
}

void SnowWeatherModule::BuildSnowmanAndBirdSdf(
    uint32_t monIdx,
    const MonitorSnowState& mon,
    const WorldSnapshot& world)
{
    m_sdfScratch.clear();

    auto pushCircle = [&](float cx, float cy, float r, float squashY,
                          float cr, float cg, float cb, float a, uint32_t kind) {
        if (m_sdfScratch.size() >= kMaxSdfPrims || r <= 0.1f || a <= 0.01f) return;
        SdfPrimGPU p{};
        p.p0[0] = cx; p.p0[1] = cy; p.p0[2] = r;
        p.p1[0] = squashY;
        p.color[0] = cr; p.color[1] = cg; p.color[2] = cb; p.color[3] = a;
        p.kind = kind;
        m_sdfScratch.push_back(p);
    };
    auto pushCapsule = [&](float ax, float ay, float bx, float by, float r,
                           float cr, float cg, float cb, float a) {
        if (m_sdfScratch.size() >= kMaxSdfPrims || a <= 0.01f) return;
        SdfPrimGPU p{};
        p.p0[0] = ax; p.p0[1] = ay; p.p0[2] = bx; p.p0[3] = by;
        p.p1[0] = r;
        p.color[0] = cr; p.color[1] = cg; p.color[2] = cb; p.color[3] = a;
        p.kind = 2u;
        m_sdfScratch.push_back(p);
    };
    auto pushCone = [&](float ax, float ay, float bx, float by, float halfBase,
                        float cr, float cg, float cb, float a) {
        if (m_sdfScratch.size() >= kMaxSdfPrims || a <= 0.01f) return;
        SdfPrimGPU p{};
        p.p0[0] = ax; p.p0[1] = ay; p.p0[2] = bx; p.p0[3] = by;
        p.p1[0] = halfBase;
        p.color[0] = cr; p.color[1] = cg; p.color[2] = cb; p.color[3] = a;
        p.kind = 3u;
        m_sdfScratch.push_back(p);
    };

    if (monIdx == 0 && world.snowmanEnabled && m_snowman.state != SnowmanBuildState::Hidden &&
        m_snowman.state != SnowmanBuildState::Draining)
    {
        const float shiverX = (m_snowman.shiverAmount > 0.01f)
            ? std::sin(static_cast<float>(world.wrappedTimeSec) * 42.0f) * m_snowman.shiverAmount * 1.4f
            : 0.0f;
        const float shakeX = (m_snowman.shakeAnimTimer > 0.0f)
            ? std::sin(m_snowman.shakeAnimTimer * 36.0f) * 3.0f
            : 0.0f;

        const float baseX = m_snowman.xDip + shiverX + shakeX;
        const float baseY = m_snowman.baseYDip - m_snowman.hopOffsetDip;
        const float melt = m_snowman.meltProgress;

        if (melt > 0.05f) {
            pushCircle(baseX, m_snowman.baseYDip - 2.0f, 18.0f + melt * 24.0f, 0.25f,
                       0.85f, 0.92f, 0.98f, 0.85f * (1.0f - melt * 0.4f), 4u);
        }

        const float bodyScaleY = 1.0f - melt * 0.78f;
        const float alpha = 1.0f - melt * 0.85f;

        // Bottom (~38 DIP dia -> r=19), Middle (~28 DIP -> r=14), Head (~20 DIP -> r=10)
        auto squashSpring = [](float s) -> float {
            if (s <= 0.0f) return 0.0f;
            if (s >= 1.0f) return 1.0f;
            return 1.0f + std::sin(s * 3.14159265f * 2.5f) * 0.16f * (1.0f - s);
        };

        const float rBot = 19.0f * m_snowman.bottomScale;
        const float rMid = 14.0f * m_snowman.middleScale;
        const float rHead = 10.0f * m_snowman.headScale;

        const float yBot  = baseY - rBot * 0.85f * bodyScaleY;
        const float yMid  = baseY - (30.0f + rMid * 0.85f) * bodyScaleY;
        const float yHead = baseY - (56.0f + rHead * 0.85f) * bodyScaleY;

        if (rBot > 0.5f) {
            pushCircle(baseX, yBot, rBot * squashSpring(m_snowman.bottomScale), bodyScaleY, 1, 1, 1, alpha, 0u);
        }
        if (rMid > 0.5f) {
            pushCircle(baseX, yMid, rMid * squashSpring(m_snowman.middleScale), bodyScaleY, 1, 1, 1, alpha, 0u);
        }
        if (rHead > 0.5f) {
            pushCircle(baseX, yHead, rHead * squashSpring(m_snowman.headScale), bodyScaleY, 1, 1, 1, alpha, 0u);
            if (m_snowman.snowCapDip > 0.4f && melt < 0.1f) {
                pushCircle(baseX, yHead - rHead * 0.78f, 7.0f, 0.35f, 0.97f, 0.99f, 1.0f, 0.9f, 4u);
            }
        }

        // Coal buttons (3 on middle/bottom)
        if (m_snowman.faceProgress > 0.25f && melt < 0.2f) {
            float btnAlpha = std::min(1.0f, (m_snowman.faceProgress - 0.25f) * 3.0f) * alpha;
            for (int b = 0; b < 3; ++b) {
                pushCircle(baseX, yMid - 4.0f + b * 6.5f, 1.8f, 1.0f, 0.118f, 0.118f, 0.141f, btnAlpha, 1u); // #1E1E24
            }
        }

        // Face: 2 coal eyes, carrot nose, 5-coal smile
        if (m_snowman.faceProgress > 0.05f && melt < 0.2f) {
            float fAlpha = std::min(1.0f, m_snowman.faceProgress * 2.5f) * alpha;
            const float lx = m_snowman.lookOffsetX * 2.2f;
            const float ly = m_snowman.lookOffsetY * 1.5f;
            const bool eyesClosed = (m_snowman.blinkDuration > 0.0f) || (m_snowman.state == SnowmanBuildState::Sleeping);

            if (eyesClosed) {
                pushCapsule(baseX - 4.5f + lx, yHead - 2.0f + ly, baseX - 2.0f + lx, yHead - 2.0f + ly, 0.8f, 0.118f, 0.118f, 0.141f, fAlpha);
                pushCapsule(baseX + 2.0f + lx, yHead - 2.0f + ly, baseX + 4.5f + lx, yHead - 2.0f + ly, 0.8f, 0.118f, 0.118f, 0.141f, fAlpha);
            } else {
                pushCircle(baseX - 3.4f + lx, yHead - 2.2f + ly, 1.5f, 1.0f, 0.118f, 0.118f, 0.141f, fAlpha, 1u);
                pushCircle(baseX + 3.4f + lx, yHead - 2.2f + ly, 1.5f, 1.0f, 0.118f, 0.118f, 0.141f, fAlpha, 1u);
            }

            // Carrot nose (#F28C28)
            if (m_snowman.faceProgress > 0.4f) {
                float tipX = baseX + 6.5f + lx * 1.6f;
                float tipY = yHead + 1.2f + ly * 1.2f;
                pushCone(tipX, tipY, baseX + lx * 0.8f, yHead + 0.5f + ly * 0.8f, 2.0f, 0.949f, 0.549f, 0.157f, fAlpha);
            }

            // 5-coal smile
            if (m_snowman.faceProgress > 0.6f) {
                for (int s = -2; s <= 2; ++s) {
                    float sx = baseX + s * 2.0f + lx * 0.5f;
                    float sy = yHead + 4.8f - std::abs(s) * 0.45f + ly * 0.4f;
                    pushCircle(sx, sy, 0.95f, 1.0f, 0.118f, 0.118f, 0.141f, fAlpha, 1u);
                }
            }
        }

        // Twig arms (#5B4636) & Verlet scarf (#C8372D)
        if (m_snowman.armsScarfProgress > 0.05f && melt < 0.25f) {
            float aAlpha = m_snowman.armsScarfProgress * alpha;
            // Left twig arm
            pushCapsule(baseX - 11.0f, yMid - 2.0f, baseX - 24.0f, yMid - 10.0f, 1.3f, 0.357f, 0.275f, 0.212f, aAlpha);
            pushCapsule(baseX - 20.0f, yMid - 7.5f, baseX - 23.0f, yMid - 14.0f, 0.9f, 0.357f, 0.275f, 0.212f, aAlpha);

            // Right twig arm (waves when cursor lingers!)
            float waveAngle = m_snowman.isWaving ? std::sin(m_snowman.wavePhase) * 8.0f : 0.0f;
            pushCapsule(baseX + 11.0f, yMid - 2.0f, baseX + 24.0f, yMid - 11.0f + waveAngle, 1.3f, 0.357f, 0.275f, 0.212f, aAlpha);
            pushCapsule(baseX + 20.0f, yMid - 8.5f + waveAngle * 0.7f, baseX + 25.0f, yMid - 16.0f + waveAngle, 0.9f, 0.357f, 0.275f, 0.212f, aAlpha);

            // Scarf neck wrap
            pushCapsule(baseX - 8.5f, yHead + 8.5f, baseX + 8.5f, yHead + 8.5f, 3.0f, 0.784f, 0.216f, 0.176f, aAlpha);
            // 6-segment Verlet scarf tail (#C8372D)
            for (int k = 0; k < SnowmanEntity::kScarfNodes - 1; ++k) {
                pushCapsule(m_snowman.scarfX[k], m_snowman.scarfY[k],
                            m_snowman.scarfX[k + 1], m_snowman.scarfY[k + 1],
                            2.4f - k * 0.15f, 0.784f, 0.216f, 0.176f, aAlpha);
            }
        }

        // Seasonal accessory on head
        if (m_snowman.headScale > 0.95f && melt < 0.2f) {
            float hatY = yHead - 8.5f;
            if (m_seasonalAccessory == SeasonalAccessory::SantaHat) {
                pushCone(baseX + 5.0f, hatY - 14.0f, baseX, hatY + 1.0f, 10.5f, 0.784f, 0.216f, 0.176f, alpha);
                pushCapsule(baseX - 9.5f, hatY + 1.0f, baseX + 9.5f, hatY + 1.0f, 2.8f, 0.98f, 0.99f, 1.0f, alpha);
                pushCircle(baseX + 5.0f, hatY - 14.0f, 3.0f, 1.0f, 0.98f, 0.99f, 1.0f, alpha, 1u);
            } else if (m_seasonalAccessory == SeasonalAccessory::PartyHat) {
                pushCone(baseX, hatY - 15.0f, baseX, hatY + 1.0f, 8.5f, 0.20f, 0.56f, 0.88f, alpha);
                pushCircle(baseX, hatY - 15.0f, 2.6f, 1.0f, 0.98f, 0.82f, 0.22f, alpha, 1u);
            } else {
                // Cozy winter beanie
                pushCone(baseX - 1.0f, hatY - 10.5f, baseX, hatY + 1.5f, 9.5f, 0.22f, 0.44f, 0.68f, alpha);
                pushCapsule(baseX - 9.0f, hatY + 1.2f, baseX + 9.0f, hatY + 1.2f, 2.6f, 0.784f, 0.216f, 0.176f, alpha);
                pushCircle(baseX - 1.0f, hatY - 10.5f, 2.8f, 1.0f, 0.96f, 0.98f, 1.0f, alpha, 1u);
            }
        }

        // Floating "Z"s when sleeping
        if (m_snowman.state == SnowmanBuildState::Sleeping) {
            for (int z = 0; z < 2; ++z) {
                float ph = std::fmod(m_snowman.sleepZPhase * 0.55f + z * 0.5f, 1.0f);
                float zx = baseX + 12.0f + ph * 10.0f;
                float zy = yHead - 14.0f - ph * 18.0f;
                float za = std::sin(ph * 3.14159265f) * 0.85f;
                float s = 2.5f + ph * 2.0f;
                pushCapsule(zx - s, zy - s, zx + s, zy - s, 0.7f, 0.86f, 0.93f, 1.0f, za);
                pushCapsule(zx + s, zy - s, zx - s, zy + s, 0.7f, 0.86f, 0.93f, 1.0f, za);
                pushCapsule(zx - s, zy + s, zx + s, zy + s, 0.7f, 0.86f, 0.93f, 1.0f, za);
            }
        }
    }

    // Stretch quirk: tiny hopping bird + fading footprints along taskbar snow
    if (world.birdEnabled) {
        for (const auto& fp : mon.bird.prints) {
            float a = std::max(0.0f, 1.0f - fp.life / 6.0f) * 0.45f;
            pushCircle(fp.xDip, fp.yDip, 1.6f, 0.45f, 0.663f, 0.741f, 0.839f, a, 4u);
        }
        if (mon.bird.active) {
            float bx = mon.bird.xDip;
            float by = mon.bird.yDip - 4.5f - mon.bird.hopHeight;
            float f = mon.bird.facing;
            // Body, head, tiny orange beak, dark legs
            pushCircle(bx, by, 4.2f, 0.85f, 0.32f, 0.38f, 0.46f, 0.95f, 1u);
            pushCircle(bx + f * 3.0f, by - 3.2f, 2.7f, 1.0f, 0.36f, 0.42f, 0.50f, 0.95f, 1u);
            pushCone(bx + f * 6.8f, by - 3.0f, bx + f * 4.5f, by - 3.0f, 1.1f, 0.949f, 0.549f, 0.157f, 0.95f);
            pushCapsule(bx - 1.0f, by + 3.0f, bx - 1.0f, by + 5.0f, 0.6f, 0.25f, 0.22f, 0.20f, 0.9f);
            pushCapsule(bx + 1.5f, by + 3.0f, bx + 1.5f, by + 5.0f, 0.6f, 0.25f, 0.22f, 0.20f, 0.9f);
        }
    }
}

void SnowWeatherModule::RenderScreenEdgeFrostOnly(MonitorRenderContext& rc, const WorldSnapshot& world) {
    if (rc.monitorIndex >= m_monitors.size()) return;
    if (!world.frostEnabled || !m_frost.IsReady()) return;
    if (m_frost.ScreenFrostLevel() <= 0.002f && world.frostDebugMode == 0) return;

    const auto& mon = m_monitors[rc.monitorIndex];
    auto* ctx = rc.ctx;
    m_frost.UploadDirtyMasks(ctx);

    const float W = mon.widthDip;
    const float H = mon.heightDip;
    const float shorterSide = std::min(W, H);
    const float D = shorterSide * 0.07f; // Max ~7% of shorter screen side

    // Keep bottom-edge frost above the taskbar's top edge so taskbar usability stays 100% clean
    float bottomAnchor = H;
    float hasBottomTaskbar = 0.0f;
    if (rc.windows && rc.windows->taskbarVisible && rc.windows->taskbarIndex >= 0) {
        const auto& tb = rc.windows->windowsBottomToTop[rc.windows->taskbarIndex];
        if (!tb.isTopDockedTaskbar && !tb.isSideTaskbar) {
            bottomAnchor = std::max(D * 2.0f + 4.0f, tb.topDip);
            hasBottomTaskbar = 1.0f;
        }
    }

    // Per-monitor random U offsets so multi-monitor setups never look identical
    uint32_t monHash = static_cast<uint32_t>(std::hash<std::wstring>{}(mon.deviceName)) ^ (rc.monitorIndex * 0x9E3779B9u);
    float uOff0 = static_cast<float>(monHash & 0xFFFFu) / 65536.0f;
    float uOff1 = static_cast<float>((monHash >> 16) & 0xFFFFu) / 65536.0f;

    m_frostEdgeScratch.clear();
    auto pushEdge = [&](float x0, float y0, float x1, float y1, uint32_t mask) {
        if (x1 <= x0 || y1 <= y0) return;
        FrostEdgeInstanceGPU e{};
        e.rectDip[0] = x0; e.rectDip[1] = y0; e.rectDip[2] = x1; e.rectDip[3] = y1;
        e.randOffsets[0] = uOff0; e.randOffsets[1] = uOff1;
        e.randOffsets[2] = D;     e.randOffsets[3] = shorterSide;
        e.edgeMeta[0] = bottomAnchor;
        e.edgeMeta[1] = hasBottomTaskbar;
        e.edgeMask = mask;
        m_frostEdgeScratch.push_back(e);
    };

    // 4 non-overlapping edge-interior quads + 4 corner quads = 8 quads in 1 instanced draw call
    pushEdge(D,     0.0f,            W - D, D,                4u);       // Top interior
    pushEdge(D,     bottomAnchor - D, W - D, bottomAnchor,    8u);       // Bottom interior
    pushEdge(0.0f,  D,               D,     bottomAnchor - D, 1u);       // Left interior
    pushEdge(W - D, D,               W,     bottomAnchor - D, 2u);       // Right interior
    pushEdge(0.0f,  0.0f,            D,     D,                1u | 4u);  // Top-Left corner
    pushEdge(W - D, 0.0f,            W,     D,                2u | 4u);  // Top-Right corner
    pushEdge(0.0f,  bottomAnchor - D, D,    bottomAnchor,     1u | 8u);  // Bottom-Left corner
    pushEdge(W - D, bottomAnchor - D, W,    bottomAnchor,     2u | 8u);  // Bottom-Right corner

    if (m_frostEdgeScratch.empty()) return;

    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (SUCCEEDED(ctx->Map(m_frostEdgeBuf.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
        std::memcpy(mapped.pData, m_frostEdgeScratch.data(), m_frostEdgeScratch.size() * sizeof(FrostEdgeInstanceGPU));
        ctx->Unmap(m_frostEdgeBuf.Get(), 0);
    }

    ctx->IASetInputLayout(nullptr);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    ctx->VSSetShader(m_vsFrost.Get(), nullptr, 0);
    ctx->VSSetConstantBuffers(0, 1, &rc.frameCB);
    ID3D11ShaderResourceView* vsSrvs[] = { m_frostEdgeSrv.Get() };
    ctx->VSSetShaderResources(0, 1, vsSrvs);

    ctx->PSSetShader(m_psFrost.Get(), nullptr, 0);
    ctx->PSSetConstantBuffers(0, 1, &rc.frameCB);
    ID3D11ShaderResourceView* psSrvs[] = {
        m_frostEdgeSrv.Get(),
        m_frost.Strip0SRV(),
        m_frost.Strip1SRV(),
        m_frost.GrainSRV(),
        m_frost.WipeMaskSRV(rc.monitorIndex)
    };
    ctx->PSSetShaderResources(0, 5, psSrvs);
    ID3D11SamplerState* samps[] = { m_wrapClamp.Get(), m_linearWrap.Get(), m_linearClamp.Get() };
    ctx->PSSetSamplers(0, 3, samps);

    ctx->DrawInstanced(4, static_cast<UINT>(m_frostEdgeScratch.size()), 0, 0);
    rc.drawCallCount += 1;
}

void SnowWeatherModule::PunchoutWindow(MonitorRenderContext& rc, const TrackedWindow& w) {
    auto* ctx = rc.ctx;
    static constexpr float kBlendFactor[4] = { 1.0f, 1.0f, 1.0f, 1.0f };

    D3D11_MAPPED_SUBRESOURCE mappedPunch{};
    if (SUCCEEDED(ctx->Map(m_punchCB.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mappedPunch))) {
        auto* pcb = static_cast<PunchoutCBData*>(mappedPunch.pData);
        pcb->rectDip[0] = w.leftDip;
        pcb->rectDip[1] = w.topDip;
        pcb->rectDip[2] = w.rightDip;
        pcb->rectDip[3] = w.bottomDip;
        pcb->cornerRadius = w.cornerRadiusDip;
        ctx->Unmap(m_punchCB.Get(), 0);
    }

    ctx->OMSetBlendState(m_punchBlend.Get(), kBlendFactor, 0xFFFFFFFF);
    ctx->IASetInputLayout(nullptr);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    ctx->VSSetShader(m_vsPunchout.Get(), nullptr, 0);
    ctx->VSSetConstantBuffers(0, 1, &rc.frameCB);
    ctx->VSSetConstantBuffers(1, 1, m_punchCB.GetAddressOf());
    ctx->PSSetShader(m_psPunchout.Get(), nullptr, 0);
    ctx->PSSetConstantBuffers(0, 1, &rc.frameCB);
    ctx->PSSetConstantBuffers(1, 1, m_punchCB.GetAddressOf());
    ctx->Draw(4, 0);
    rc.drawCallCount += 1;

    ctx->OMSetBlendState(m_premulBlend.Get(), kBlendFactor, 0xFFFFFFFF);
}

void SnowWeatherModule::RenderWindowDecorations(
    MonitorRenderContext& rc,
    MonitorSnowState& mon,
    const TrackedWindow& w,
    const WorldSnapshot& world)
{
    if (w.kind == TrackedWindowKind::FlyoutOccluder) {
        return; // Flyouts act as occluders only
    }

    auto* ctx = rc.ctx;
    m_decoScratch.clear();

    // Window frost (uses new dendritic strip once async generation finishes)
    if (w.kind == TrackedWindowKind::Normal && world.frostEnabled && m_frost.IsReady()) {
        float thaw = 0.0f;
        float fLvl = m_frost.GetWindowFrost(w.hwnd, thaw);
        if (fLvl > 0.005f && m_decoScratch.size() < kMaxDecoInstances) {
            DecoInstanceGPU d{};
            d.rectDip[0] = w.leftDip;
            d.rectDip[1] = w.topDip;
            d.rectDip[2] = w.rightDip;
            d.rectDip[3] = w.bottomDip;
            d.params0[0] = fLvl;
            d.params0[1] = thaw;
            d.params0[2] = w.cornerRadiusDip;
            d.decoType   = 1u;
            m_decoScratch.push_back(d);
        }
    }

    // Top-ledge snow mound
    if (w.hasLedge && world.windowSnowEnabled) {
        for (uint32_t row = 0; row < kMaxLedgesPerMon; ++row) {
            const auto& slot = mon.ledges[row];
            if (slot.active && slot.hwnd == w.hwnd && slot.heightmap.TotalSnowMass() > 0.1f) {
                const float maxH = slot.heightmap.maxHeightDip;
                DecoInstanceGPU d{};
                d.rectDip[0] = w.leftDip;
                d.rectDip[1] = w.topDip - maxH - 2.0f;
                d.rectDip[2] = w.rightDip;
                d.rectDip[3] = w.topDip + 4.0f;
                d.params0[0] = (static_cast<float>(row) + 0.5f) / static_cast<float>(kMaxLedgesPerMon);
                d.params0[2] = maxH;
                d.params0[3] = slot.cornerRadiusDip;
                d.decoType   = 0u;
                d.flags      = world.sparklesEnabled ? 1u : 0u;
                d.params1[0] = w.leftDip;
                d.params1[1] = w.rightDip - w.leftDip;
                m_decoScratch.push_back(d);
                break;
            }
        }
    }

    // Bottom-edge icicles (floating windows only)
    if (w.isFloatingAboveTaskbar && world.iciclesEnabled) {
        if (const WindowIcicles* wi = m_icicles.GetForWindow(w.hwnd)) {
            for (const auto& slot : wi->slots) {
                if (!slot.active || slot.lengthDip < 1.0f || m_decoScratch.size() >= kMaxDecoInstances) {
                    continue;
                }
                float cx = w.leftDip + slot.xOffsetDip;
                float topY = slot.falling ? slot.fallYDip : (w.bottomDip - 1.0f);
                DecoInstanceGPU d{};
                d.rectDip[0] = cx - slot.widthDip;
                d.rectDip[1] = topY;
                d.rectDip[2] = cx + slot.widthDip;
                d.rectDip[3] = topY + slot.lengthDip + 4.5f;
                d.params0[0] = slot.widthDip;
                d.params0[1] = slot.lengthDip;
                d.params0[2] = slot.tipDropProgress;
                d.decoType   = 2u;
                m_decoScratch.push_back(d);
            }
        }
    }

    if (!m_decoScratch.empty()) {
        D3D11_MAPPED_SUBRESOURCE mappedDeco{};
        if (SUCCEEDED(ctx->Map(m_decoBuf.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mappedDeco))) {
            std::memcpy(mappedDeco.pData, m_decoScratch.data(), m_decoScratch.size() * sizeof(DecoInstanceGPU));
            ctx->Unmap(m_decoBuf.Get(), 0);
        }

        ctx->IASetInputLayout(nullptr);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
        ctx->VSSetShader(m_vsDeco.Get(), nullptr, 0);
        ctx->VSSetConstantBuffers(0, 1, &rc.frameCB);
        ID3D11ShaderResourceView* vsSrvs[] = { m_decoSrv.Get() };
        ctx->VSSetShaderResources(0, 1, vsSrvs);

        ctx->PSSetShader(m_psDeco.Get(), nullptr, 0);
        ctx->PSSetConstantBuffers(0, 1, &rc.frameCB);
        ID3D11ShaderResourceView* psSrvs[] = {
            m_decoSrv.Get(),
            mon.heightmapSrv.Get(),
            m_frost.Strip0SRV(),
            m_frost.WipeMaskSRV(rc.monitorIndex)
        };
        ctx->PSSetShaderResources(0, 4, psSrvs);
        ID3D11SamplerState* samps[] = { m_linearClamp.Get(), m_linearWrap.Get() };
        ctx->PSSetSamplers(0, 2, samps);

        ctx->DrawInstanced(4, static_cast<UINT>(m_decoScratch.size()), 0, 0);
        rc.drawCallCount += 1;
    }
}

void SnowWeatherModule::RenderWindowStack(MonitorRenderContext& rc, const WorldSnapshot& world) {
    if (rc.monitorIndex >= m_monitors.size()) return;
    auto& mon = m_monitors[rc.monitorIndex];
    auto* ctx = rc.ctx;

    // Screen-edge frost (behind open windows so active apps stay clear)
    RenderScreenEdgeFrostOnly(rc, world);

    if (!rc.windows || rc.windows->windowsBottomToTop.empty()) {
        return;
    }

    // Bottom-to-top painter's order: punch out window's rounded rect, then draw its own decorations
    for (const auto& w : rc.windows->windowsBottomToTop) {
        PunchoutWindow(rc, w);
        RenderWindowDecorations(rc, mon, w, world);

        // 3. Taskbar Snowman & Stretch Bird (rendered on taskbar z-layer)
        if (w.kind == TrackedWindowKind::Taskbar && w.hasLedge) {
            BuildSnowmanAndBirdSdf(rc.monitorIndex, mon, world);
            if (!m_sdfScratch.empty()) {
                D3D11_MAPPED_SUBRESOURCE mappedSdf{};
                if (SUCCEEDED(ctx->Map(m_sdfBuf.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mappedSdf))) {
                    std::memcpy(mappedSdf.pData, m_sdfScratch.data(), m_sdfScratch.size() * sizeof(SdfPrimGPU));
                    ctx->Unmap(m_sdfBuf.Get(), 0);
                }

                ctx->IASetInputLayout(nullptr);
                ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
                ctx->VSSetShader(m_vsSnowman.Get(), nullptr, 0);
                ctx->VSSetConstantBuffers(0, 1, &rc.frameCB);
                ID3D11ShaderResourceView* vsSrvs[] = { m_sdfSrv.Get() };
                ctx->VSSetShaderResources(0, 1, vsSrvs);

                ctx->PSSetShader(m_psSnowman.Get(), nullptr, 0);
                ctx->PSSetConstantBuffers(0, 1, &rc.frameCB);
                ctx->PSSetShaderResources(0, 1, vsSrvs);

                ctx->DrawInstanced(4, static_cast<UINT>(m_sdfScratch.size()), 0, 0);
                rc.drawCallCount += 1;
            }
        }
    }
}

void SnowWeatherModule::RenderNear(MonitorRenderContext& rc, const WorldSnapshot& world) {
    if (rc.monitorIndex >= m_monitors.size()) return;
    auto& mon = m_monitors[rc.monitorIndex];
    auto* ctx = rc.ctx;

    float areaScale = std::clamp((mon.widthDip * mon.heightDip) / (1920.0f * 1080.0f), 0.5f, 3.0f);
    float qualScale = (world.qualityLevel == 0) ? 0.50f : ((world.qualityLevel == 1) ? 0.75f : 1.0f);

    // 1. Analytic MID + NEAR bokeh flakes in 1 instanced draw call
    uint32_t mnCount = std::min(m_maxMidNearFlakes,
                                static_cast<uint32_t>(std::lround(95.0f * areaScale * world.intensityScale * qualScale)));
    mon.lastMidNearCount = mnCount;
    if (mnCount > 0) {
        ctx->IASetInputLayout(nullptr);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
        ctx->VSSetShader(m_vsFlakes.Get(), nullptr, 0);
        ctx->VSSetConstantBuffers(0, 1, &rc.frameCB);
        ID3D11ShaderResourceView* vsSrvs[] = { m_midNearSrv.Get() };
        ctx->VSSetShaderResources(0, 1, vsSrvs);

        ctx->PSSetShader(m_psFlakes.Get(), nullptr, 0);
        ID3D11ShaderResourceView* psSrvs[] = { m_atlasSrv.Get() };
        ctx->PSSetShaderResources(1, 1, psSrvs);
        ID3D11SamplerState* samps[] = { m_linearClamp.Get() };
        ctx->PSSetSamplers(0, 1, samps);

        ctx->DrawInstanced(4, mnCount, 0, 0);
        rc.drawCallCount += 1;
    }

    // 2. CPU landing-capable MID flakes + transient particles + shards + droplets in 1 draw call
    m_dynScratch.clear();

    const auto& soa = mon.landingFlakes;
    size_t cpuCount = std::min(soa.xDip.size(),
                               static_cast<size_t>(std::lround(50.0f * areaScale * world.intensityScale)));
    mon.lastCpuFlakeCount = static_cast<uint32_t>(cpuCount + mon.particles.activeCount);
    for (size_t i = 0; i < cpuCount && m_dynScratch.size() < kMaxDynFlakes; ++i) {
        DynFlakeInstanceGPU f{};
        f.posDip[0] = soa.xDip[i];
        f.posDip[1] = soa.yDip[i];
        f.sizeDip   = soa.sizeDip[i];
        f.rotRad    = (soa.sprite[i] == 1u) ? (static_cast<float>(world.wrappedTimeSec) * 0.5f + soa.phase[i]) : 0.0f;
        f.colorRgba[0] = 1.0f;
        f.colorRgba[1] = 1.0f;
        f.colorRgba[2] = 1.0f;
        f.colorRgba[3] = static_cast<float>(soa.alphaByte[i]) / 255.0f;
        f.spriteIdx = soa.sprite[i];
        m_dynScratch.push_back(f);
    }

    const auto& pool = mon.particles;
    for (size_t i = 0; i < pool.activeCount && m_dynScratch.size() < kMaxDynFlakes; ++i) {
        float t = pool.life[i] / pool.maxLife[i];
        DynFlakeInstanceGPU f{};
        f.posDip[0] = pool.xDip[i];
        f.posDip[1] = pool.yDip[i];
        f.sizeDip   = pool.sizeDip[i];
        f.rotRad    = 0.0f;
        f.colorRgba[0] = static_cast<float>((pool.colorRgb[i] >> 16) & 0xFFu) / 255.0f;
        f.colorRgba[1] = static_cast<float>((pool.colorRgb[i] >> 8)  & 0xFFu) / 255.0f;
        f.colorRgba[2] = static_cast<float>(pool.colorRgb[i] & 0xFFu) / 255.0f;
        f.colorRgba[3] = (1.0f - t) * 0.85f;
        f.spriteIdx = 0u;
        m_dynScratch.push_back(f);
    }

    for (const auto& drop : m_frost.Droplets(rc.monitorIndex)) {
        if (m_dynScratch.size() >= kMaxDynFlakes) break;
        float t = drop.life / drop.maxLife;
        DynFlakeInstanceGPU f{};
        f.posDip[0] = drop.xDip;
        f.posDip[1] = drop.yDip;
        f.sizeDip   = 3.2f;
        f.colorRgba[0] = 0.812f; f.colorRgba[1] = 0.902f; f.colorRgba[2] = 0.969f;
        f.colorRgba[3] = (1.0f - t) * 0.75f;
        f.spriteIdx = 0u;
        m_dynScratch.push_back(f);
    }

    for (const auto& sh : m_icicles.Shards(rc.monitorIndex)) {
        if (m_dynScratch.size() >= kMaxDynFlakes) break;
        float t = sh.life / sh.maxLife;
        DynFlakeInstanceGPU f{};
        f.posDip[0] = sh.xDip;
        f.posDip[1] = sh.yDip;
        f.sizeDip   = sh.sizeDip * 1.6f;
        f.rotRad    = t * 6.0f;
        f.colorRgba[0] = 0.85f; f.colorRgba[1] = 0.94f; f.colorRgba[2] = 1.0f;
        f.colorRgba[3] = (1.0f - t) * 0.85f;
        f.spriteIdx = sh.isWaterDrop ? 0u : 3u;
        m_dynScratch.push_back(f);
    }

    if (!m_dynScratch.empty()) {
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (SUCCEEDED(ctx->Map(m_dynBuf.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
            std::memcpy(mapped.pData, m_dynScratch.data(), m_dynScratch.size() * sizeof(DynFlakeInstanceGPU));
            ctx->Unmap(m_dynBuf.Get(), 0);
        }

        ctx->IASetInputLayout(nullptr);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
        ctx->VSSetShader(m_vsDynFlakes.Get(), nullptr, 0);
        ctx->VSSetConstantBuffers(0, 1, &rc.frameCB);
        ID3D11ShaderResourceView* vsSrvs[] = { nullptr, nullptr, m_dynSrv.Get() };
        ctx->VSSetShaderResources(0, 3, vsSrvs);

        ctx->PSSetShader(m_psDynFlakes.Get(), nullptr, 0);
        ID3D11ShaderResourceView* psSrvs[] = { m_atlasSrv.Get() };
        ctx->PSSetShaderResources(1, 1, psSrvs);
        ID3D11SamplerState* samps[] = { m_linearClamp.Get() };
        ctx->PSSetSamplers(0, 1, samps);

        ctx->DrawInstanced(4, static_cast<UINT>(m_dynScratch.size()), 0, 0);
        rc.drawCallCount += 1;
    }

    // Keep active/focused windows free of falling snow so foreground apps stay distraction-free,
    // while preserving the active window's own top-ledge snow mound, icicles, and thaw frost.
    if (rc.windows) {
        for (const auto& w : rc.windows->windowsBottomToTop) {
            if (w.focused && w.kind == TrackedWindowKind::Normal) {
                PunchoutWindow(rc, w);
                RenderWindowDecorations(rc, mon, w, world);
            }
        }
    }
}

void SnowWeatherModule::ClearAccumulation() {
    for (auto& mon : m_monitors) {
        for (auto& slot : mon.ledges) {
            if (slot.active) {
                slot.heightmap.Clear();
            }
        }
        mon.particles.Clear();
        mon.bird.Reset();
    }
    m_frost.ClearAll();
    m_icicles.ClearAll();
    m_snowman.TriggerMelt();
}

WeatherMetrics SnowWeatherModule::GetMetrics(uint32_t monitorIndex) const {
    WeatherMetrics m{};
    if (monitorIndex < m_monitors.size()) {
        const auto& mon = m_monitors[monitorIndex];
        m.analyticFlakes = mon.lastFarCount + mon.lastMidNearCount;
        m.cpuFlakes      = mon.lastCpuFlakeCount;
        m.ledgeCount     = mon.activeLedgeCount;
    }
    m.gustFactor   = m_wind.gustFactor;
    m.windStrength = m_wind.currentWindDipPerSec;
    m.snowmanState = m_snowman.StateName();
    return m;
}

void SnowWeatherModule::RestoreSnowman(bool exists, float xDip, const std::wstring& monitorDevice) {
    if (exists && !monitorDevice.empty()) {
        m_snowman.RestoreBuilt(xDip, monitorDevice);
    }
}

bool SnowWeatherModule::ConsumeSnowmanStateDirty() {
    if (m_snowman.stateDirtyForDisk) {
        m_snowman.stateDirtyForDisk = false;
        return true;
    }
    return false;
}

} // namespace snowling
