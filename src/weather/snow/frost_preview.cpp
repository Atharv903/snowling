#include "weather/snow/frost_preview.h"
#include "core/logger.h"
#include "core/monitor_mgr.h"
#include "core/window_tracker.h"
#include "weather/snow/frost_generator.h"
#include "weather/snow/snow_module.h"

#include <d3d11.h>
#include <dxgi1_6.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <vector>

namespace snowling {

namespace {

bool SaveBgraPngWic(
    IWICImagingFactory* wic,
    const std::wstring& path,
    uint32_t width,
    uint32_t height,
    const std::vector<uint8_t>& bgraPremul,
    uint8_t bgR, uint8_t bgG, uint8_t bgB)
{
    if (!wic) return false;

    // Composite premultiplied BGRA over solid background (bgR, bgG, bgB) -> opaque BGRA
    std::vector<uint8_t> comp(static_cast<size_t>(width) * height * 4);
    for (size_t i = 0; i < static_cast<size_t>(width) * height; ++i) {
        float b = bgraPremul[i * 4 + 0] / 255.0f;
        float g = bgraPremul[i * 4 + 1] / 255.0f;
        float r = bgraPremul[i * 4 + 2] / 255.0f;
        float a = bgraPremul[i * 4 + 3] / 255.0f;
        float invA = 1.0f - a;
        comp[i * 4 + 0] = static_cast<uint8_t>(std::clamp((b + (bgB / 255.0f) * invA) * 255.0f, 0.0f, 255.0f));
        comp[i * 4 + 1] = static_cast<uint8_t>(std::clamp((g + (bgG / 255.0f) * invA) * 255.0f, 0.0f, 255.0f));
        comp[i * 4 + 2] = static_cast<uint8_t>(std::clamp((r + (bgR / 255.0f) * invA) * 255.0f, 0.0f, 255.0f));
        comp[i * 4 + 3] = 255;
    }

    Microsoft::WRL::ComPtr<IWICStream> stream;
    if (FAILED(wic->CreateStream(&stream))) return false;
    if (FAILED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE))) return false;

    Microsoft::WRL::ComPtr<IWICBitmapEncoder> encoder;
    if (FAILED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder))) return false;
    if (FAILED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache))) return false;

    Microsoft::WRL::ComPtr<IWICBitmapFrameEncode> frame;
    if (FAILED(encoder->CreateNewFrame(&frame, nullptr))) return false;
    if (FAILED(frame->Initialize(nullptr))) return false;
    if (FAILED(frame->SetSize(width, height))) return false;

    WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppBGRA;
    if (FAILED(frame->SetPixelFormat(&fmt))) return false;
    if (FAILED(frame->WritePixels(height, width * 4, static_cast<UINT>(comp.size()), comp.data()))) return false;
    if (FAILED(frame->Commit())) return false;
    return SUCCEEDED(encoder->Commit());
}

bool ReadbackRenderTarget(
    ID3D11Device* dev,
    ID3D11DeviceContext* ctx,
    ID3D11Texture2D* rtTex,
    uint32_t w,
    uint32_t h,
    std::vector<uint8_t>& outBgra)
{
    D3D11_TEXTURE2D_DESC sd{};
    sd.Width = w;
    sd.Height = h;
    sd.MipLevels = 1;
    sd.ArraySize = 1;
    sd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    sd.SampleDesc = { 1, 0 };
    sd.Usage = D3D11_USAGE_STAGING;
    sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;

    Microsoft::WRL::ComPtr<ID3D11Texture2D> staging;
    if (FAILED(dev->CreateTexture2D(&sd, nullptr, &staging))) return false;
    ctx->CopyResource(staging.Get(), rtTex);

    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(ctx->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped))) return false;

    outBgra.resize(static_cast<size_t>(w) * h * 4);
    const UINT rowBytes = w * 4;
    for (uint32_t y = 0; y < h; ++y) {
        std::memcpy(outBgra.data() + static_cast<size_t>(y) * rowBytes,
                    static_cast<const uint8_t*>(mapped.pData) + y * mapped.RowPitch,
                    rowBytes);
    }
    ctx->Unmap(staging.Get(), 0);
    return true;
}

double MeasureGpuPassMs(
    ID3D11Device* dev,
    ID3D11DeviceContext* ctx,
    ID3D11RenderTargetView* rtv,
    ID3D11Buffer* frameCB,
    SnowWeatherModule& snow,
    const MonitorInfo& mon,
    const WorldSnapshot& world,
    bool withFrost)
{
    D3D11_QUERY_DESC qDis{ D3D11_QUERY_TIMESTAMP_DISJOINT, 0 };
    D3D11_QUERY_DESC qTs{ D3D11_QUERY_TIMESTAMP, 0 };
    Microsoft::WRL::ComPtr<ID3D11Query> dis, t0, t1;
    dev->CreateQuery(&qDis, &dis);
    dev->CreateQuery(&qTs, &t0);
    dev->CreateQuery(&qTs, &t1);

    WorldSnapshot w = world;
    w.frostEnabled = withFrost;

    static constexpr float kClear[4] = { 0, 0, 0, 0 };
    double sumMs = 0.0;
    int valid = 0;
    for (int iter = 0; iter < 40; ++iter) {
        ctx->ClearRenderTargetView(rtv, kClear);
        D3D11_MAPPED_SUBRESOURCE m{};
        if (SUCCEEDED(ctx->Map(frameCB, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
            auto* cb = static_cast<FrameCBData*>(m.pData);
            std::memset(cb, 0, sizeof(*cb));
            cb->viewportDip[0] = mon.widthDip;
            cb->viewportDip[1] = mon.heightDip;
            cb->dpiScale = mon.dpiScale;
            cb->time = 1.0f + iter * 0.016f;
            snow.FillFrameCB(0, *cb);
            cb->screenFrost = w.frostGrowthOverride;
            cb->frostFade = 1.0f;
            cb->qualityLevel = static_cast<float>(w.qualityLevel);
            ctx->Unmap(frameCB, 0);
        }

        MonitorRenderContext rc{};
        rc.monitorIndex = 0;
        rc.monitor = &mon;
        rc.ctx = ctx;
        rc.rtv = rtv;
        rc.frameCB = frameCB;

        ctx->Begin(dis.Get());
        ctx->End(t0.Get());
        snow.RenderFar(rc, w);
        if (withFrost) {
            snow.RenderScreenEdgeFrostOnly(rc, w);
        }
        snow.RenderNear(rc, w);
        ctx->End(t1.Get());
        ctx->End(dis.Get());

        D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dd{};
        UINT64 a = 0, b = 0;
        while (ctx->GetData(dis.Get(), &dd, sizeof(dd), 0) == S_FALSE) {}
        while (ctx->GetData(t0.Get(), &a, sizeof(a), 0) == S_FALSE) {}
        while (ctx->GetData(t1.Get(), &b, sizeof(b), 0) == S_FALSE) {}
        if (!dd.Disjoint && dd.Frequency > 0 && b >= a && iter >= 5) {
            sumMs += (static_cast<double>(b - a) * 1000.0) / static_cast<double>(dd.Frequency);
            ++valid;
        }
    }
    return valid > 0 ? (sumMs / valid) : 0.0;
}

} // namespace

int RunFrostPreview(const std::wstring& outputDir) {
    HRESULT comHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    int exitCode = 0;
    {
        CreateDirectoryW(outputDir.c_str(), nullptr);

        // 1. Measure cold dendritic generation (cache bypassed)
        GeneratedFrostAssets coldAssets;
        LoadOrGenerateFrostAssets(coldAssets, false);
        const double coldGenMs = coldAssets.generationMs;
        coldAssets.strip0.clear();
        coldAssets.strip1.clear();
        coldAssets.grain.clear();

        Microsoft::WRL::ComPtr<IDXGIFactory6> factory;
        if (FAILED(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory)))) {
            exitCode = 1;
            goto done;
        }

        Microsoft::WRL::ComPtr<IDXGIAdapter1> adapter;
        Microsoft::WRL::ComPtr<ID3D11Device> device;
        Microsoft::WRL::ComPtr<ID3D11DeviceContext> ctx;
        std::wstring adapterName;
        for (UINT i = 0; factory->EnumAdapterByGpuPreference(i, DXGI_GPU_PREFERENCE_MINIMUM_POWER, IID_PPV_ARGS(&adapter)) != DXGI_ERROR_NOT_FOUND; ++i) {
            DXGI_ADAPTER_DESC1 desc{};
            adapter->GetDesc1(&desc);
            if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) { adapter.Reset(); continue; }
            D3D_FEATURE_LEVEL fl{};
            if (SUCCEEDED(D3D11CreateDevice(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                                            nullptr, 0, D3D11_SDK_VERSION, &device, &fl, &ctx))) {
                adapterName = desc.Description;
                break;
            }
            adapter.Reset();
        }
        if (!device) {
            exitCode = 1;
            goto done;
        }

        Microsoft::WRL::ComPtr<IWICImagingFactory> wic;
        if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic)))) {
            exitCode = 1;
            goto done;
        }

        D3D11_BUFFER_DESC cbd{ sizeof(FrameCBData), D3D11_USAGE_DYNAMIC, D3D11_BIND_CONSTANT_BUFFER, D3D11_CPU_ACCESS_WRITE, 0, 0 };
        Microsoft::WRL::ComPtr<ID3D11Buffer> frameCB;
        device->CreateBuffer(&cbd, nullptr, &frameCB);

        D3D11_BLEND_DESC bd{};
        bd.RenderTarget[0].BlendEnable = TRUE;
        bd.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;
        bd.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
        bd.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
        bd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
        bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
        bd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
        bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        Microsoft::WRL::ComPtr<ID3D11BlendState> premulBlend;
        device->CreateBlendState(&bd, &premulBlend);

        SnowWeatherModule snow;
        if (!snow.Init(device.Get(), ctx.Get())) {
            exitCode = 1;
            goto done;
        }
        if (!snow.Frost().WaitAndUploadBlocking(device.Get())) {
            exitCode = 1;
            goto done;
        }

        struct ResSpec { const wchar_t* tag; uint32_t w; uint32_t h; float dpiScale; };
        static constexpr ResSpec kRes[] = {
            { L"1080p", 1920, 1080, 1.0f },
            { L"4k",    3840, 2160, 1.5f },
        };
        static constexpr float kGrowths[] = { 0.10f, 0.25f, 0.50f, 0.75f, 1.00f };
        struct BgSpec { const wchar_t* name; uint8_t r, g, b; };
        static constexpr BgSpec kBgs[] = {
            { L"dark",  0x1B, 0x25, 0x38 },
            { L"grey",  0x80, 0x80, 0x80 },
            { L"white", 0xFF, 0xFF, 0xFF },
        };

        std::printf("[frost-preview] Adapter: %ls\n", adapterName.c_str());
        std::printf("[frost-preview] Cold generation (2x 4096x256 RGBA8 + 256x256 R8): %.2f ms\n", coldGenMs);
        std::printf("[frost-preview] Startup (cache/gen) time: %.2f ms (fromCache=%d)\n",
                    snow.Frost().GenerationMs(), snow.Frost().LoadedFromCache() ? 1 : 0);

        for (const auto& res : kRes) {
            MonitorInfo mon{};
            mon.boundsPx  = { 0, 0, static_cast<LONG>(res.w), static_cast<LONG>(res.h) };
            mon.dpiScale  = res.dpiScale;
            mon.dpiX      = static_cast<UINT>(res.dpiScale * 96.0f);
            mon.widthDip  = static_cast<float>(res.w) / res.dpiScale;
            mon.heightDip = static_cast<float>(res.h) / res.dpiScale;
            mon.deviceName = L"\\\\.\\PREVIEW1";
            std::vector<MonitorInfo> mons = { mon };
            std::vector<MonitorWindowsSnapshot> emptyWins(1);
            snow.OnMonitorsChanged(mons);

            D3D11_TEXTURE2D_DESC rtd{};
            rtd.Width = res.w; rtd.Height = res.h; rtd.MipLevels = 1; rtd.ArraySize = 1;
            rtd.Format = DXGI_FORMAT_B8G8R8A8_UNORM; rtd.SampleDesc = { 1, 0 };
            rtd.Usage = D3D11_USAGE_DEFAULT; rtd.BindFlags = D3D11_BIND_RENDER_TARGET;
            Microsoft::WRL::ComPtr<ID3D11Texture2D> rtTex;
            Microsoft::WRL::ComPtr<ID3D11RenderTargetView> rtv;
            device->CreateTexture2D(&rtd, nullptr, &rtTex);
            device->CreateRenderTargetView(rtTex.Get(), nullptr, &rtv);

            D3D11_VIEWPORT vp{ 0, 0, static_cast<float>(res.w), static_cast<float>(res.h), 0, 1 };
            static constexpr float kBlendFactor[4] = { 1, 1, 1, 1 };
            static constexpr float kClear[4] = { 0, 0, 0, 0 };

            WorldSnapshot world{};
            world.dt = 1.0f / 60.0f;
            world.wrappedTimeSec = 4.2;
            world.qualityLevel = 2;
            world.frostEnabled = true;

            // Stamp a realistic cursor wipe across the active top-left edge/tendrils
            snow.Frost().StampWipeAtDip(0, 145.0f, 34.0f, 36.0f);

            for (float g : kGrowths) {
                world.frostGrowthOverride = g;
                world.frostDebugMode = 0;
                snow.Update(world, mons, emptyWins);

                ctx->RSSetViewports(1, &vp);
                ctx->OMSetRenderTargets(1, rtv.GetAddressOf(), nullptr);
                ctx->OMSetBlendState(premulBlend.Get(), kBlendFactor, 0xFFFFFFFF);
                ctx->ClearRenderTargetView(rtv.Get(), kClear);

                D3D11_MAPPED_SUBRESOURCE m{};
                if (SUCCEEDED(ctx->Map(frameCB.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
                    auto* cb = static_cast<FrameCBData*>(m.pData);
                    std::memset(cb, 0, sizeof(*cb));
                    cb->viewportDip[0] = mon.widthDip;
                    cb->viewportDip[1] = mon.heightDip;
                    cb->dpiScale = mon.dpiScale;
                    cb->time = 4.2f;
                    snow.FillFrameCB(0, *cb);
                    cb->screenFrost = g;
                    cb->frostFade = 1.0f;
                    cb->qualityLevel = 2.0f;
                    ctx->Unmap(frameCB.Get(), 0);
                }

                MonitorRenderContext rc{ 0, &mon, &emptyWins[0], ctx.Get(), rtv.Get(), frameCB.Get(), 0 };
                snow.RenderScreenEdgeFrostOnly(rc, world);

                std::vector<uint8_t> raw;
                if (ReadbackRenderTarget(device.Get(), ctx.Get(), rtTex.Get(), res.w, res.h, raw)) {
                    for (const auto& bg : kBgs) {
                        wchar_t fn[512]{};
                        swprintf_s(fn, L"%s\\frost_%s_g%03d_%s.png",
                                   outputDir.c_str(), res.tag, static_cast<int>(g * 100.0f + 0.5f), bg.name);
                        SaveBgraPngWic(wic.Get(), fn, res.w, res.h, raw, bg.r, bg.g, bg.b);
                    }
                }
            }

            // Export 4 debug views at 1080p (growth = 0.75)
            if (res.w == 1920) {
                static constexpr const wchar_t* kDbgNames[] = { L"height", L"normals", L"arrival", L"wipe" };
                for (uint8_t mode = 1; mode <= 4; ++mode) {
                    world.frostGrowthOverride = 0.75f;
                    world.frostDebugMode = mode;
                    snow.Update(world, mons, emptyWins);
                    ctx->ClearRenderTargetView(rtv.Get(), kClear);
                    D3D11_MAPPED_SUBRESOURCE m{};
                    if (SUCCEEDED(ctx->Map(frameCB.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
                        auto* cb = static_cast<FrameCBData*>(m.pData);
                        std::memset(cb, 0, sizeof(*cb));
                        cb->viewportDip[0] = mon.widthDip;
                        cb->viewportDip[1] = mon.heightDip;
                        cb->dpiScale = mon.dpiScale;
                        snow.FillFrameCB(0, *cb);
                        cb->screenFrost = 0.75f;
                        cb->frostFade = 1.0f;
                        cb->frostDebugMode = static_cast<float>(mode);
                        ctx->Unmap(frameCB.Get(), 0);
                    }
                    MonitorRenderContext rc{ 0, &mon, &emptyWins[0], ctx.Get(), rtv.Get(), frameCB.Get(), 0 };
                    snow.RenderScreenEdgeFrostOnly(rc, world);
                    std::vector<uint8_t> raw;
                    if (ReadbackRenderTarget(device.Get(), ctx.Get(), rtTex.Get(), res.w, res.h, raw)) {
                        wchar_t fn[512]{};
                        swprintf_s(fn, L"%s\\frost_debug_%s.png", outputDir.c_str(), kDbgNames[mode - 1]);
                        SaveBgraPngWic(wic.Get(), fn, res.w, res.h, raw, 0x10, 0x14, 0x1C);
                    }
                }
            }

            // GPU frame-time delta: frost OFF vs ON
            world.frostGrowthOverride = 1.0f;
            world.frostDebugMode = 0;
            double gpuOff = MeasureGpuPassMs(device.Get(), ctx.Get(), rtv.Get(), frameCB.Get(), snow, mon, world, false);
            double gpuOn  = MeasureGpuPassMs(device.Get(), ctx.Get(), rtv.Get(), frameCB.Get(), snow, mon, world, true);
            double vramMB = static_cast<double>(snow.Frost().TextureMemoryBytes()) / (1024.0 * 1024.0);
            std::printf("[frost-preview] %ls (%ux%u): VRAM=%.2f MB | gpuOff=%.3f ms | gpuOn=%.3f ms | delta=+%.3f ms (%.2f%% of 16.67ms)\n",
                        res.tag, res.w, res.h, vramMB, gpuOff, gpuOn, gpuOn - gpuOff, ((gpuOn - gpuOff) / 16.667) * 100.0);
        }

        std::fflush(stdout);
        snow.Shutdown();
    }
done:
    if (SUCCEEDED(comHr)) {
        CoUninitialize();
    }
    return exitCode;
}

} // namespace snowling
