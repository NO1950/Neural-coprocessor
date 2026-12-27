// CPU-only checks for the read-only Feeder observation decoder/alarms.
#include "feeder_observe.hpp"
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <string>

using namespace mgpu::feeder::observe;

static int g_checks = 0;
#define CHECK(c) do { ++g_checks; if (!(c)) { \
    std::printf("FAIL line %d: %s\n", __LINE__, #c); return 1; } } while (0)

int main()
{
    // IEEE binary16 bit patterns, including subnormal, signed zero, infinity.
    CHECK(half_to_float(0x0000u) == 0.0f);
    CHECK(std::signbit(half_to_float(0x8000u)));
    CHECK(half_to_float(0x3c00u) == 1.0f);
    CHECK(half_to_float(0xbc00u) == -1.0f);
    CHECK(half_to_float(0x3800u) == 0.5f);
    CHECK(half_to_float(0x7bffu) == 65504.0f);
    CHECK(std::fabs(half_to_float(0x0001u) - 5.960464477539063e-8f) < 1e-12f);
    CHECK(std::isinf(half_to_float(0x7c00u)));
    CHECK(std::isnan(half_to_float(0x7e00u)));

    const std::uint16_t px[4] = { 0x3800u, 0x4000u, 0x3400u, 0x0000u };   // 0.5, 2, 0.25, 0
    row4 r{};
    CHECK(decode_rgba16f_1x1(px, 8, r));
    CHECK(r.v[0] == 0.5f && r.v[1] == 2.0f && r.v[2] == 0.25f && r.v[3] == 0.0f);
    CHECK(!decode_rgba16f_1x1(nullptr, 8, r));

    row4 g{ { 0.25f, 3.0f, 0.125f, 0.0f } };
    row4 d{ { 30.0f, 0.95f, 0.5f, 144.0f } };
    verdict v = check(g, d);
    CHECK(v.global_ok && v.depth_ok && v.depth_usable);
    CHECK(v.reason[0] == 'n');   // "none"
    d.v[0] = 29.5f;
    v = check(g, d);
    CHECK(v.global_ok && v.depth_ok && !v.depth_usable);

    // Positive fault controls: each malformed field must be named, never clamped/accepted.
    g.v[0] = 1.2f;
    v = check(g, d);
    CHECK(!v.global_ok && !v.depth_ok);
    CHECK(std::string(v.reason) == "global_range");
    g = { { 0.25f, 3.0f, 0.125f, 0.0f } };
    g.v[1] = std::numeric_limits<float>::quiet_NaN();
    v = check(g, d);
    CHECK(!v.global_ok && std::string(v.reason) == "global_nonfinite");
    g.v[1] = -1.0f;
    v = check(g, d);
    CHECK(!v.global_ok && std::string(v.reason) == "global_range");
    g.v[1] = 3.0f;
    d.v[0] = 999.0f;
    v = check(g, d);
    CHECK(v.global_ok && !v.depth_ok && !v.depth_usable);
    CHECK(std::string(v.reason) == "depthok_range");
    d.v[0] = 30.0f;
    d.v[1] = 1.02f;
    v = check(g, d);
    CHECK(v.global_ok && !v.depth_ok && std::string(v.reason) == "depthok_range");
    d.v[1] = 0.9f;
    d.v[2] = std::numeric_limits<float>::infinity();
    v = check(g, d);
    CHECK(v.global_ok && !v.depth_ok && std::string(v.reason) == "depthok_nonfinite");
    d.v[2] = 0.5f;
    d.v[3] = 144.5f;
    v = check(g, d);
    CHECK(v.global_ok && !v.depth_ok && std::string(v.reason) == "depthok_range");

    // Observational DepthOK health alerts: initial warm-up is not a "drop";
    // only usable->unusable after a usable sample is an episode, and only an
    // unusable->usable transition after that is a "recovered".
    depth_health_state hs;
    CHECK(note_depth_usable(hs, false) == depth_health_event::none);
    CHECK(hs.seen && !hs.ever_usable && hs.bad_streak == 1 && hs.bad_total == 1 && hs.episodes == 0);
    CHECK(note_depth_usable(hs, true) == depth_health_event::none);
    CHECK(hs.ever_usable && hs.last_usable && hs.bad_streak == 0 && hs.bad_total == 1);
    CHECK(note_depth_usable(hs, true) == depth_health_event::none);
    CHECK(note_depth_usable(hs, false) == depth_health_event::dropped);
    CHECK(hs.episodes == 1 && hs.bad_streak == 1 && hs.bad_total == 2);
    CHECK(note_depth_usable(hs, false) == depth_health_event::none);
    CHECK(hs.episodes == 1 && hs.bad_streak == 2 && hs.bad_total == 3);
    CHECK(note_depth_usable(hs, true) == depth_health_event::recovered);
    CHECK(hs.episodes == 1 && hs.bad_streak == 0 && hs.bad_total == 3);
    CHECK(note_depth_usable(hs, false) == depth_health_event::dropped);
    CHECK(hs.episodes == 2 && hs.bad_streak == 1 && hs.bad_total == 4);

    std::printf("feeder_observe_test: %d checks PASS\n", g_checks);
    return 0;
}
