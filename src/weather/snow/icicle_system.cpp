#include "weather/snow/icicle_system.h"
#include "core/window_tracker.h"

#include <algorithm>
#include <cmath>

namespace snowling {

namespace {
float Rand01(uint32_t& state) {
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return static_cast<float>(state & 0x00FFFFFFu) / 16777216.0f;
}
float RandRange(uint32_t& state, float lo, float hi) {
    return lo + (hi - lo) * Rand01(state);
}
} // namespace

void IcicleSystem::Update(
    float dt,
    bool iciclesEnabled,
    const std::vector<std::vector<TrackedWindow>>& windowsPerMon,
    const std::vector<float>& taskbarTopPerMon,
    uint32_t& rng)
{
    if (!iciclesEnabled) {
        ClearAll();
        return;
    }

    if (m_shardsPerMon.size() != windowsPerMon.size()) {
        m_shardsPerMon.resize(windowsPerMon.size());
    }

    ++m_gen;

    for (size_t mIdx = 0; mIdx < windowsPerMon.size(); ++mIdx) {
        auto& shards = m_shardsPerMon[mIdx];
        const float floorY = (mIdx < taskbarTopPerMon.size()) ? taskbarTopPerMon[mIdx] : 1080.0f;

        // Update falling drops/shards
        for (size_t i = 0; i < shards.size();) {
            auto& s = shards[i];
            s.life += dt;
            if (s.life >= s.maxLife || s.yDip > floorY + 10.0f) {
                shards[i] = shards.back();
                shards.pop_back();
                continue;
            }
            s.vyDip += 420.0f * dt;
            s.xDip  += s.vxDip * dt;
            s.yDip  += s.vyDip * dt;
            ++i;
        }

        for (const auto& w : windowsPerMon[mIdx]) {
            if (w.kind != TrackedWindowKind::Normal || !w.isFloatingAboveTaskbar) {
                continue;
            }
            const float winW = w.rightDip - w.leftDip;
            if (winW < 120.0f) continue;

            auto [it, inserted] = m_windows.try_emplace(w.hwnd);
            auto& wi = it->second;
            wi.lastSeenGen = m_gen;

            if (inserted) {
                wi.prevBottomDip = w.bottomDip;
                wi.prevLeftDip   = w.leftDip;
                // Deterministic pseudo-random layout along bottom edge (max 6, inset from corners)
                int count = 3 + static_cast<int>(Rand01(rng) * 3.9f);
                count = std::min(count, WindowIcicles::kMaxPerWindow);
                float usableW = std::max(20.0f, winW - 36.0f);
                for (int k = 0; k < count; ++k) {
                    auto& slot = wi.slots[k];
                    float frac = (static_cast<float>(k) + 0.15f + 0.7f * Rand01(rng)) / static_cast<float>(count);
                    slot.xOffsetDip   = 18.0f + frac * usableW;
                    slot.maxLengthDip = RandRange(rng, 6.0f, 20.0f);
                    slot.widthDip     = RandRange(rng, 2.8f, 4.6f);
                    slot.lengthDip    = RandRange(rng, 0.5f, 2.5f);
                    slot.tipDropProgress = Rand01(rng) * 0.5f;
                    slot.active       = true;
                    slot.falling      = false;
                }
            }

            const float moveSpeed = std::abs(w.leftDip - wi.prevLeftDip) + std::abs(w.bottomDip - wi.prevBottomDip);
            wi.prevLeftDip   = w.leftDip;
            wi.prevBottomDip = w.bottomDip;

            for (auto& slot : wi.slots) {
                if (!slot.active) continue;
                if (slot.xOffsetDip > winW - 14.0f) continue;

                if (slot.falling) {
                    slot.fallVy += 520.0f * dt;
                    slot.fallYDip += slot.fallVy * dt;
                    if (slot.fallYDip >= floorY) {
                        // Shatter into ~8 ice shards!
                        const float hitX = w.leftDip + slot.xOffsetDip;
                        for (int sh = 0; sh < 8 && shards.size() < 96; ++sh) {
                            IcicleShard shd;
                            shd.xDip = hitX + RandRange(rng, -3.0f, 3.0f);
                            shd.yDip = floorY - 1.0f;
                            shd.vxDip = RandRange(rng, -75.0f, 75.0f);
                            shd.vyDip = RandRange(rng, -135.0f, -45.0f);
                            shd.sizeDip = RandRange(rng, 1.5f, 3.0f);
                            shd.maxLife = RandRange(rng, 0.45f, 0.75f);
                            shd.isWaterDrop = false;
                            shards.push_back(shd);
                        }
                        slot.falling = false;
                        slot.lengthDip = 1.0f; // Regrow slowly
                        slot.tipDropProgress = 0.0f;
                    }
                    continue;
                }

                // Slow growth over minutes (~12 DIP per 3 minutes = 0.067 DIP/s)
                if (slot.lengthDip < slot.maxLengthDip) {
                    slot.lengthDip = std::min(slot.maxLengthDip, slot.lengthDip + dt * 0.075f);
                }

                // Tip drop forms and occasionally drips
                if (slot.lengthDip >= 4.0f) {
                    slot.tipDropProgress += dt * RandRange(rng, 0.04f, 0.09f);
                    if (slot.tipDropProgress >= 1.0f) {
                        slot.tipDropProgress = 0.0f;
                        if (shards.size() < 96) {
                            IcicleShard drop;
                            drop.xDip = w.leftDip + slot.xOffsetDip;
                            drop.yDip = w.bottomDip + slot.lengthDip;
                            drop.vxDip = 0.0f;
                            drop.vyDip = 20.0f;
                            drop.sizeDip = 2.0f;
                            drop.maxLife = 1.5f;
                            drop.isWaterDrop = true;
                            shards.push_back(drop);
                        }
                    }

                    // Rarely fall (or if window jolted hard)
                    const bool jolted = (moveSpeed > 45.0f && slot.lengthDip > 12.0f && Rand01(rng) < 0.05f);
                    const bool rareFall = (slot.lengthDip >= 13.0f && Rand01(rng) < dt * 0.0025f);
                    if (jolted || rareFall) {
                        slot.falling = true;
                        slot.fallYDip = w.bottomDip;
                        slot.fallVy = 25.0f;
                    }
                }
            }
        }
    }

    if ((m_gen & 63ull) == 0) {
        for (auto it = m_windows.begin(); it != m_windows.end();) {
            if (it->second.lastSeenGen + 60 < m_gen) {
                it = m_windows.erase(it);
            } else {
                ++it;
            }
        }
    }
}

const WindowIcicles* IcicleSystem::GetForWindow(HWND hwnd) const {
    auto it = m_windows.find(hwnd);
    return (it != m_windows.end()) ? &it->second : nullptr;
}

const std::vector<IcicleShard>& IcicleSystem::Shards(uint32_t monIdx) const {
    static const std::vector<IcicleShard> kEmpty;
    return (monIdx < m_shardsPerMon.size()) ? m_shardsPerMon[monIdx] : kEmpty;
}

void IcicleSystem::ClearAll() {
    m_windows.clear();
    for (auto& s : m_shardsPerMon) {
        s.clear();
    }
}

} // namespace snowling
