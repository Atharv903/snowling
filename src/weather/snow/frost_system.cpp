#include "weather/snow/frost_system.h"
#include "core/logger.h"
#include "core/monitor_mgr.h"
#include "core/window_tracker.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace snowling {

namespace {

float Rand01(uint32_t& state) {
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return static_cast<float>(state & 0x00FFFFFFu) / 16777216.0f;
}

} // namespace

FrostSystem::~FrostSystem() {
    Shutdown();
}

bool FrostSystem::Init(ID3D11Device*) {
    m_workerDone.store(false, std::memory_order_release);
    m_texturesUploaded = false;
    m_fadeIn = 0.0f;

    // Generate or load frost_v2.bin asynchronously so frame 1 never blocks
    m_worker = std::thread([this]() {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
        LoadOrGenerateFrostAssets(m_pendingAssets, true);
        m_workerDone.store(true, std::memory_order_release);
    });
    return true;
}

void FrostSystem::Shutdown() {
    if (m_worker.joinable()) {
        m_worker.join();
    }
    m_masks.clear();
    m_windowStates.clear();
    m_grainSrv.Reset();
    m_grainTex.Reset();
    m_strip1Srv.Reset();
    m_strip1Tex.Reset();
    m_strip0Srv.Reset();
    m_strip0Tex.Reset();
    m_texturesUploaded = false;
}

bool FrostSystem::WaitAndUploadBlocking(ID3D11Device* device) {
    if (m_worker.joinable()) {
        m_worker.join();
    }
    if (!m_texturesUploaded) {
        return UploadGeneratedAssets(device);
    }
    return true;
}

void FrostSystem::PollUploadIfReady(ID3D11Device* device) {
    if (m_texturesUploaded || !device) return;
    if (m_workerDone.load(std::memory_order_acquire)) {
        if (m_worker.joinable()) {
            m_worker.join();
        }
        UploadGeneratedAssets(device);
    }
}

bool FrostSystem::UploadGeneratedAssets(ID3D11Device* device) {
    auto createStrip = [&](const std::vector<uint8_t>& rgba,
                           Microsoft::WRL::ComPtr<ID3D11Texture2D>& tex,
                           Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>& srv) {
        if (rgba.empty()) return false;

        // Generate 4 mip levels on CPU so 1080p/4K minification stays cache-coherent in L1
        constexpr uint32_t kMips = 4;
        std::vector<std::vector<uint8_t>> mips(kMips);
        mips[0] = rgba;
        uint32_t mw = kFrostStripWidth;
        uint32_t mh = kFrostStripHeight;
        for (uint32_t m = 1; m < kMips; ++m) {
            uint32_t nw = std::max(1u, mw >> 1);
            uint32_t nh = std::max(1u, mh >> 1);
            mips[m].resize(static_cast<size_t>(nw) * nh * 4);
            const auto& prev = mips[m - 1];
            auto& cur = mips[m];
            for (uint32_t y = 0; y < nh; ++y) {
                for (uint32_t x = 0; x < nw; ++x) {
                    size_t i00 = (static_cast<size_t>(y * 2) * mw + (x * 2)) * 4;
                    size_t i10 = (static_cast<size_t>(y * 2) * mw + (x * 2 + 1)) * 4;
                    size_t i01 = (static_cast<size_t>(y * 2 + 1) * mw + (x * 2)) * 4;
                    size_t i11 = (static_cast<size_t>(y * 2 + 1) * mw + (x * 2 + 1)) * 4;
                    size_t dst = (static_cast<size_t>(y) * nw + x) * 4;
                    for (int ch = 0; ch < 4; ++ch) {
                        cur[dst + ch] = static_cast<uint8_t>((prev[i00 + ch] + prev[i10 + ch] + prev[i01 + ch] + prev[i11 + ch] + 2) >> 2);
                    }
                }
            }
            mw = nw;
            mh = nh;
        }

        D3D11_SUBRESOURCE_DATA initData[kMips]{};
        mw = kFrostStripWidth;
        for (uint32_t m = 0; m < kMips; ++m) {
            initData[m].pSysMem = mips[m].data();
            initData[m].SysMemPitch = mw * 4;
            mw = std::max(1u, mw >> 1);
        }

        D3D11_TEXTURE2D_DESC td{};
        td.Width      = kFrostStripWidth;
        td.Height     = kFrostStripHeight;
        td.MipLevels  = kMips;
        td.ArraySize  = 1;
        td.Format     = DXGI_FORMAT_R8G8B8A8_UNORM;
        td.SampleDesc = { 1, 0 };
        td.Usage      = D3D11_USAGE_IMMUTABLE;
        td.BindFlags  = D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(device->CreateTexture2D(&td, initData, &tex))) return false;
        return SUCCEEDED(device->CreateShaderResourceView(tex.Get(), nullptr, &srv));
    };

    if (!createStrip(m_pendingAssets.strip0, m_strip0Tex, m_strip0Srv) ||
        !createStrip(m_pendingAssets.strip1, m_strip1Tex, m_strip1Srv)) {
        Logger::Error(L"Failed uploading dendritic frost strip textures.");
        return false;
    }

    D3D11_TEXTURE2D_DESC gd{};
    gd.Width      = kFrostGrainSize;
    gd.Height     = kFrostGrainSize;
    gd.MipLevels  = 1;
    gd.ArraySize  = 1;
    gd.Format     = DXGI_FORMAT_R8_UNORM;
    gd.SampleDesc = { 1, 0 };
    gd.Usage      = D3D11_USAGE_IMMUTABLE;
    gd.BindFlags  = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA gsd{ m_pendingAssets.grain.data(), kFrostGrainSize, 0 };
    if (FAILED(device->CreateTexture2D(&gd, &gsd, &m_grainTex)) ||
        FAILED(device->CreateShaderResourceView(m_grainTex.Get(), nullptr, &m_grainSrv))) {
        Logger::Error(L"Failed uploading frost grain texture.");
        return false;
    }

    m_generationMs = m_pendingAssets.generationMs;
    m_loadedFromCache = m_pendingAssets.loadedFromCache;

    // Release CPU staging buffers once uploaded to GPU
    std::vector<uint8_t>().swap(m_pendingAssets.strip0);
    std::vector<uint8_t>().swap(m_pendingAssets.strip1);
    std::vector<uint8_t>().swap(m_pendingAssets.grain);

    m_texturesUploaded = true;
    Logger::Info(L"Frost v2 ready (%.1f ms, cache=%d, vram=%.2f MB)",
                 m_generationMs, m_loadedFromCache ? 1 : 0,
                 static_cast<double>(TextureMemoryBytes()) / (1024.0 * 1024.0));
    return true;
}

size_t FrostSystem::TextureMemoryBytes() const {
    size_t bytes = 0;
    if (m_strip0Tex) bytes += static_cast<size_t>(kFrostStripWidth) * kFrostStripHeight * 4;
    if (m_strip1Tex) bytes += static_cast<size_t>(kFrostStripWidth) * kFrostStripHeight * 4;
    if (m_grainTex)  bytes += static_cast<size_t>(kFrostGrainSize) * kFrostGrainSize;
    for (const auto& m : m_masks) {
        if (m.tex) bytes += static_cast<size_t>(m.width) * m.height * 2;
    }
    return bytes;
}

void FrostSystem::OnMonitorsChanged(ID3D11Device* device, const std::vector<MonitorInfo>& monitors) {
    m_masks.resize(monitors.size());
    for (size_t i = 0; i < monitors.size(); ++i) {
        auto& mask = m_masks[i];
        uint32_t mw = std::max<uint32_t>(16, static_cast<uint32_t>(std::ceil(monitors[i].widthDip / 8.0f)));
        uint32_t mh = std::max<uint32_t>(16, static_cast<uint32_t>(std::ceil(monitors[i].heightDip / 8.0f)));
        if (mask.width == mw && mask.height == mh && mask.tex) {
            continue;
        }
        mask.width = mw;
        mask.height = mh;
        mask.scaleToMask = 1.0f / 8.0f;
        mask.data.assign(static_cast<size_t>(mw) * mh, 0); // 0 wipeDebt, 0 squeegeeRidge
        mask.dirty = true;
        mask.droplets.reserve(64);

        D3D11_TEXTURE2D_DESC td{};
        td.Width     = mw;
        td.Height    = mh;
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format    = DXGI_FORMAT_R8G8_UNORM;
        td.SampleDesc = { 1, 0 };
        td.Usage     = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE;

        D3D11_SUBRESOURCE_DATA sd{ mask.data.data(), mw * sizeof(uint16_t), 0 };
        mask.srv.Reset();
        mask.tex.Reset();
        if (device && SUCCEEDED(device->CreateTexture2D(&td, &sd, &mask.tex))) {
            device->CreateShaderResourceView(mask.tex.Get(), nullptr, &mask.srv);
        }
    }
}

void FrostSystem::StampWipeAtDip(uint32_t monIdx, float cxDip, float cyDip, float radiusDip) {
    if (monIdx < m_masks.size()) {
        StampWipe(m_masks[monIdx], cxDip, cyDip, radiusDip);
    }
}

void FrostSystem::StampWipe(WipeMask& mask, float cxDip, float cyDip, float radiusDip) {
    if (mask.data.empty()) return;
    const float rMask = radiusDip * mask.scaleToMask;
    const float outerMask = rMask + 2.2f; // Space for squeegee ridge halo
    const float mx = cxDip * mask.scaleToMask;
    const float my = cyDip * mask.scaleToMask;

    int x0 = std::max(0, static_cast<int>(std::floor(mx - outerMask)));
    int x1 = std::min(static_cast<int>(mask.width) - 1, static_cast<int>(std::ceil(mx + outerMask)));
    int y0 = std::max(0, static_cast<int>(std::floor(my - outerMask)));
    int y1 = std::min(static_cast<int>(mask.height) - 1, static_cast<int>(std::ceil(my + outerMask)));

    for (int y = y0; y <= y1; ++y) {
        for (int x = x0; x <= x1; ++x) {
            float dx = (static_cast<float>(x) + 0.5f) - mx;
            float dy = (static_cast<float>(y) + 0.5f) - my;
            float d = std::sqrt(dx * dx + dy * dy);
            float ang = std::atan2(dy, dx);
            // Irregular organic boundary perturbation
            float wobble = 1.0f + 0.14f * std::sin(ang * 5.0f + mx * 0.4f) + 0.08f * std::cos(ang * 9.0f - my * 0.3f);
            float effR = rMask * wobble;

            uint16_t packed = mask.data[static_cast<size_t>(y) * mask.width + static_cast<size_t>(x)];
            int curDebt  = static_cast<int>(packed & 0xFFu);
            int curRidge = static_cast<int>((packed >> 8) & 0xFFu);

            if (d < effR) {
                // Full clean wipe across the brush core (t <= 0.78 -> 1.0 debt),
                // tapering at the irregular outer rim so regrowth marches inward.
                float t = d / std::max(0.5f, effR);
                float debtNorm = (t <= 0.78f) ? 1.0f : (1.0f - ((t - 0.78f) / 0.22f) * 0.45f);
                int targetDebt = static_cast<int>(std::lround(debtNorm * 255.0f));
                if (targetDebt > curDebt) {
                    curDebt = targetDebt;
                    mask.dirty = true;
                }
                if (curRidge > 0) {
                    curRidge = 0;
                    mask.dirty = true;
                }
            } else if (d < effR + 1.6f) {
                // Squeegee ridge pushed just outside the wiped boundary
                float ridgeT = std::max(0.0f, 1.0f - std::abs(d - (effR + 0.7f)) / 0.9f);
                int targetRidge = std::clamp(static_cast<int>(std::lround(ridgeT * 140.0f)), 0, 255);
                if (targetRidge > curRidge) {
                    curRidge = targetRidge;
                    mask.dirty = true;
                }
            }

            mask.data[static_cast<size_t>(y) * mask.width + static_cast<size_t>(x)] =
                static_cast<uint16_t>((curDebt & 0xFF) | ((curRidge & 0xFF) << 8));
        }
    }
}

void FrostSystem::RegrowMask(WipeMask& mask) {
    bool anyChanged = false;
    for (uint16_t& packed : mask.data) {
        int debt  = static_cast<int>(packed & 0xFFu);
        int ridge = static_cast<int>((packed >> 8) & 0xFFu);
        if (debt > 0 || ridge > 0) {
            debt  = std::max(0, debt - 2);  // Full recovery over ~32s
            ridge = std::max(0, ridge - 1);
            packed = static_cast<uint16_t>(debt | (ridge << 8));
            anyChanged = true;
        }
    }
    if (anyChanged) {
        mask.dirty = true;
    }
}

void FrostSystem::Update(
    float dt,
    bool frostEnabled,
    float growthOverride,
    const std::vector<MonitorInfo>& monitors,
    const std::vector<std::vector<TrackedWindow>>& windowsPerMon,
    POINT cursorPx,
    POINT prevCursorPx,
    uint32_t& rng)
{
    if (!frostEnabled) {
        ClearAll();
        return;
    }

    if (m_texturesUploaded) {
        m_fadeIn = std::min(1.0f, m_fadeIn + dt); // Smooth 1s fade-in when async generation completes
    }

    // Non-linear screen-edge frost growth over ~15 minutes (900s)
    m_linearProgress = std::min(1.0f, m_linearProgress + dt / 900.0f);
    m_screenFrost = (growthOverride >= 0.0f)
        ? std::clamp(growthOverride, 0.0f, 1.0f)
        : ComputeNonLinearFrostGrowth(m_linearProgress);

    const bool cursorMoved = (cursorPx.x != prevCursorPx.x || cursorPx.y != prevCursorPx.y);
    m_regrowAccum += dt;
    const bool doRegrow = (m_regrowAccum >= 0.25f);
    if (doRegrow) {
        m_regrowAccum = 0.0f;
    }

    for (size_t i = 0; i < monitors.size() && i < m_masks.size(); ++i) {
        const auto& mon = monitors[i];
        auto& mask = m_masks[i];
        if (cursorMoved && PtInRect(&mon.boundsPx, cursorPx)) {
            float cx = 0.0f, cy = 0.0f;
            MonitorManager::PhysicalPointToMonitorDip(mon, cursorPx, cx, cy);
            float px = cx, py = cy;
            if (PtInRect(&mon.boundsPx, prevCursorPx)) {
                MonitorManager::PhysicalPointToMonitorDip(mon, prevCursorPx, px, py);
            }
            const float dx = cx - px;
            const float dy = cy - py;
            const float dist = std::sqrt(dx * dx + dy * dy);
            const int steps = std::clamp(static_cast<int>(std::ceil(dist / 14.0f)), 1, 16);
            for (int s = 1; s <= steps; ++s) {
                float t = static_cast<float>(s) / static_cast<float>(steps);
                StampWipe(mask, px + dx * t, py + dy * t, 40.0f);
            }
        }
        if (doRegrow) {
            RegrowMask(mask);
        }

        for (size_t d = 0; d < mask.droplets.size();) {
            auto& drop = mask.droplets[d];
            drop.life += dt;
            if (drop.life >= drop.maxLife) {
                mask.droplets[d] = mask.droplets.back();
                mask.droplets.pop_back();
                continue;
            }
            drop.vyDip += 160.0f * dt;
            drop.yDip  += drop.vyDip * dt;
            ++d;
        }
    }

    // Per-window frost (unchanged behavior: rises 0->1 in ~3 min unfocused, thaws 0.8s on focus)
    ++m_gen;
    for (size_t mIdx = 0; mIdx < windowsPerMon.size(); ++mIdx) {
        for (const auto& w : windowsPerMon[mIdx]) {
            if (w.kind != TrackedWindowKind::Normal) continue;
            auto& st = m_windowStates[w.hwnd];
            st.lastSeenGen = m_gen;

            if (w.focused) {
                if (!st.wasFocused && st.frostLevel > 0.08f) {
                    st.thawing = true;
                    st.thawProgress = 0.0f;
                    if (mIdx < m_masks.size()) {
                        auto& drops = m_masks[mIdx].droplets;
                        int count = 6 + static_cast<int>(Rand01(rng) * 4.5f);
                        for (int k = 0; k < count && drops.size() < 64; ++k) {
                            FrostDroplet dr;
                            dr.xDip = w.leftDip + 12.0f + Rand01(rng) * std::max(1.0f, (w.rightDip - w.leftDip - 24.0f));
                            dr.yDip = w.topDip + 4.0f + Rand01(rng) * 28.0f;
                            dr.vyDip = 22.0f + Rand01(rng) * 35.0f;
                            dr.maxLife = 0.6f + Rand01(rng) * 0.4f;
                            drops.push_back(dr);
                        }
                    }
                }
                if (st.thawing) {
                    st.thawProgress = std::min(1.0f, st.thawProgress + dt / 0.8f);
                    st.frostLevel = std::max(0.0f, st.frostLevel - dt / 0.8f);
                    if (st.thawProgress >= 1.0f || st.frostLevel <= 0.0f) {
                        st.thawing = false;
                        st.frostLevel = 0.0f;
                    }
                } else {
                    st.frostLevel = std::max(0.0f, st.frostLevel - dt * 1.5f);
                }
            } else {
                st.thawing = false;
                st.thawProgress = 0.0f;
                st.frostLevel = std::min(1.0f, st.frostLevel + dt / 180.0f);
            }
            st.wasFocused = w.focused;
        }
    }

    if ((m_gen & 63ull) == 0) {
        for (auto it = m_windowStates.begin(); it != m_windowStates.end();) {
            if (it->second.lastSeenGen + 60 < m_gen) {
                it = m_windowStates.erase(it);
            } else {
                ++it;
            }
        }
    }
}

void FrostSystem::UploadDirtyMasks(ID3D11DeviceContext* ctx) {
    for (auto& mask : m_masks) {
        if (mask.dirty && mask.tex && !mask.data.empty()) {
            ctx->UpdateSubresource(mask.tex.Get(), 0, nullptr, mask.data.data(), mask.width * sizeof(uint16_t), 0);
            mask.dirty = false;
        }
    }
}

void FrostSystem::ClearAll() {
    m_linearProgress = 0.0f;
    m_screenFrost = 0.0f;
    m_windowStates.clear();
    for (auto& mask : m_masks) {
        std::fill(mask.data.begin(), mask.data.end(), static_cast<uint16_t>(0));
        mask.droplets.clear();
        mask.dirty = true;
    }
}

float FrostSystem::GetWindowFrost(HWND hwnd, float& outThaw) const {
    auto it = m_windowStates.find(hwnd);
    if (it == m_windowStates.end()) {
        outThaw = 0.0f;
        return 0.0f;
    }
    outThaw = it->second.thawing ? it->second.thawProgress : 0.0f;
    return it->second.frostLevel;
}

ID3D11ShaderResourceView* FrostSystem::WipeMaskSRV(uint32_t monIdx) const {
    return (monIdx < m_masks.size()) ? m_masks[monIdx].srv.Get() : nullptr;
}

const std::vector<FrostDroplet>& FrostSystem::Droplets(uint32_t monIdx) const {
    static const std::vector<FrostDroplet> kEmpty;
    return (monIdx < m_masks.size()) ? m_masks[monIdx].droplets : kEmpty;
}

} // namespace snowling
