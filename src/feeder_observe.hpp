// MGPU Bridge - [FEEDER 2026-12-27] read-only observation helpers.
//
// The 1x1 RGBA16F shader outputs are read through a private staging texture and
// a non-blocking Map.  This header contains only the byte decoder and range
// checks so they can be exercised without a device (tests/feeder_observe_test).
#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace mgpu::feeder::observe
{
struct row4
{
    float v[4] = {};
};

inline float half_to_float(std::uint16_t h) noexcept
{
    const std::uint32_t sign = (static_cast<std::uint32_t>(h & 0x8000u) << 16);
    std::uint32_t exp = (h >> 10) & 0x1fu;
    std::uint32_t mant = h & 0x3ffu;
    std::uint32_t bits = 0;
    if (exp == 0u)
    {
        if (mant != 0u)
        {
            // Subnormal half -> normalized float.
            exp = 127u - 14u;
            while ((mant & 0x400u) == 0u)
            {
                mant <<= 1;
                --exp;
            }
            mant &= 0x3ffu;
            bits = sign | (exp << 23) | (mant << 13);
        }
        else
        {
            bits = sign;
        }
    }
    else if (exp == 31u)
    {
        bits = sign | 0x7f800000u | (mant << 13);
    }
    else
    {
        bits = sign | ((exp + 112u) << 23) | (mant << 13);
    }
    float out = 0.0f;
    std::memcpy(&out, &bits, sizeof(out));
    return out;
}

// pixel points at the first mapped texel of a 1x1 RGBA16F staging texture.
// Only the first row is needed; row_pitch is accepted to document the source.
inline bool decode_rgba16f_1x1(const void *pixel, std::size_t row_pitch, row4 &out) noexcept
{
    (void)row_pitch;
    if (pixel == nullptr) return false;
    std::uint16_t h[4] = {};
    std::memcpy(h, pixel, sizeof(h));
    for (unsigned i = 0; i < 4; ++i) out.v[i] = half_to_float(h[i]);
    return true;
}

struct verdict
{
    bool global_ok = false;
    bool depth_ok = false;
    bool depth_usable = false;   // the shader's own x >= 30 threshold; observational only
    const char *reason = "none";
};

inline bool all_finite(const row4 &r) noexcept
{
    return std::isfinite(r.v[0]) && std::isfinite(r.v[1]) && std::isfinite(r.v[2]) && std::isfinite(r.v[3]);
}

inline verdict check(const row4 &global, const row4 &depth_ok) noexcept
{
    verdict out{};
    if (!all_finite(global))
    {
        out.reason = "global_nonfinite";
        return out;
    }
    if (global.v[0] < -0.001f || global.v[0] > 1.001f ||
        global.v[1] < -0.001f || global.v[1] > 1000.001f ||
        global.v[2] < -0.001f || global.v[2] > 1.001f)
    {
        out.reason = "global_range";
        return out;
    }
    out.global_ok = true;
    if (!all_finite(depth_ok))
    {
        out.reason = "depthok_nonfinite";
        return out;
    }
    if (depth_ok.v[0] < -0.001f || depth_ok.v[0] > 120.001f ||
        depth_ok.v[1] < -0.001f || depth_ok.v[1] > 1.001f ||
        depth_ok.v[2] < -0.001f || depth_ok.v[2] > 2.001f ||
        depth_ok.v[3] < -0.001f || depth_ok.v[3] > 144.001f)
    {
        out.reason = "depthok_range";
        return out;
    }
    out.depth_ok = true;
    out.depth_usable = depth_ok.v[0] >= 30.0f;
    out.reason = "none";
    return out;
}

// Pure state machine for the observational DepthOK health alert.  The
// shader's good counter starts at 0 during loading: that first unusable run
// is warm-up, not a "drop".  Only usable->unusable after a usable sample is
// an episode; unusable->usable after such an episode is a recovery.
enum class depth_health_event { none, dropped, recovered };
struct depth_health_state
{
    bool seen = false;
    bool last_usable = false;
    bool ever_usable = false;
    unsigned long long bad_streak = 0;
    unsigned long long bad_total = 0;
    unsigned long long episodes = 0;
};

inline depth_health_event note_depth_usable(depth_health_state &s, bool usable) noexcept
{
    if (usable)
    {
        const bool recovered = s.seen && !s.last_usable && s.ever_usable;
        s.seen = true;
        s.last_usable = true;
        s.ever_usable = true;
        s.bad_streak = 0;
        return recovered ? depth_health_event::recovered : depth_health_event::none;
    }
    const bool dropped = s.seen && s.last_usable;
    s.seen = true;
    s.last_usable = false;
    if (dropped) ++s.episodes;
    ++s.bad_streak;
    ++s.bad_total;
    return dropped ? depth_health_event::dropped : depth_health_event::none;
}

// Runtime entry (feeder_observe.cpp): sample every 30th prepared frame when
// FeederObserve=1.  effect_runtime is a reshade::api::effect_runtime* kept as
// void* so this header stays light for the CPU-only tests.
void on_frame(void *effect_runtime, unsigned long long prepared_seq);
}   // namespace mgpu::feeder::observe
