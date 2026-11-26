#pragma once
// ============================================================================
// [R812 2026-11-26] THE VECTOR LANE'S [R811b]: DOES THE FIELD REPROJECT THE PICTURE?
//
// [R811b] answers "what is in the depth the consumer got" with min/p50/p90/zero% of ONE channel,
// and that is enough there because a depth buffer is identified by its TYPE. A velocity field has
// no such type: r16g16_float is also normals, roughness, blur directions and packed masks, and on
// this title THIRTEEN candidates share "two channels, scene-sized, written every frame" (measured
// 03:54). The only property that separates a velocity field from those is that it PREDICTS MOTION,
// and that cannot be read off one frame's distribution - it takes two frames of colour and a warp.
//
// So: take colour at F-1 and F, take the candidate's field window at F, and ask which shift makes
// the two frames agree best. A velocity field makes them agree at its own v; a normal map does not.
//
// THREE HYPOTHESES ARE MEASURED, NOT ONE, AND THE NULL IS ALWAYS AMONG THEM:
//   0 no shift at all      - the null. A flat or constant field produces exactly this, so a field
//                            that cannot beat zero cannot be calling itself motion;
//   +-raw                  - the field taken as UV, both signs (engines disagree on the sign);
//   +-raw / extent         - the field taken as pixels at ITS OWN extent (the unit the FSR lane's
//                            DF-17 verdict had to learn), both signs.
// The reported `gain` is zncc(best) - zncc(null). It is a measurement, not a verdict: no threshold
// is baked in here, because a threshold picked before the first number exists is exactly the class
// of constant this project keeps paying for.
//
// PURE: no Windows, no D3D12, no ReShade. Plain data in, plain numbers out.
// ============================================================================

#include <cmath>
#include <cstdint>
#include <cstring>

namespace mgpu::mvreproj
{
    // One 256x256 window of bytes, where it sits inside the resource it came from.
    struct window
    {
        const unsigned char *data = nullptr;
        unsigned pitch = 0;              // bytes per row of the buffer handed in
        unsigned w = 0, h = 0;           // window size in pixels (both 256 in practice)
        unsigned origin_x = 0, origin_y = 0;   // the window's top-left INSIDE the resource
        unsigned row_bytes = 0;          // bytes actually copied per row (<= pitch)
    };

    struct result
    {
        double zncc_null = 0.0;              // hypothesis 0
        // Three unit conventions x two signs. A field's unit is not a property of the bytes: it is
        // "what does the consumer multiply this by". Three are plausible and all three are cheap:
        //   uv   - the raw value IS a screen-fraction delta (the FSR/DF-17 shape);
        //   pxF  - the raw value is pixels OF THE FIELD's own extent (UE scene velocity at render res);
        //   pxC  - the raw value is pixels OF THE FRAME being reprojected here (the transported colour).
        double zncc[3][2] = { {0, 0}, {0, 0}, {0, 0} };
        int best = 0;                        // 0 null, 1 uv+, 2 uv-, 3 pxF+, 4 pxF-, 5 pxC+, 6 pxC-
        double gain = 0.0;                   // zncc(best) - zncc(null)
        unsigned used = 0;                   // sample pairs that landed inside both windows
        unsigned nonzero_pct = 0;            // share of sampled field pixels with |v| above 1e-4
        unsigned samples = 0;                // field pixels examined (decimated)
    };
    static const int HYPOTHESES = 7;
    inline const char *hypothesis_name(int h)
    {
        switch (h)
        {
        case 1: return "uv+";  case 2: return "uv-";
        case 3: return "pxF+"; case 4: return "pxF-";
        case 5: return "pxC+"; case 6: return "pxC-";
        default: return "null";
        }
    }

    // 10-bit UNORM triple in a 32-bit word (DXGI_FORMAT_R10G10B10A2_UNORM = 24). Luma is only used
    // FOR RANKING two warps of the same picture, so a monotone encoding is all this needs.
    inline double luma_r10g10b10a2(unsigned w)
    {
        const double r = (double)(w & 0x3FFu) / 1023.0;
        const double g = (double)((w >> 10) & 0x3FFu) / 1023.0;
        const double b = (double)((w >> 20) & 0x3FFu) / 1023.0;
        return 0.2126 * r + 0.7152 * g + 0.0722 * b;
    }

    inline float half_to_float(unsigned short h)
    {
        const unsigned s = (h >> 15) & 1u, e = (h >> 10) & 0x1Fu, m = h & 0x3FFu;
        float v;
        if (e == 0) v = (float)m * (1.0f / 16777216.0f);
        else if (e == 31) v = 65504.0f;
        else v = (1.0f + (float)m / 1024.0f) * (float)(1u << e) / 32768.0f;
        return s ? -v : v;
    }

    // The field's two channels at one pixel, in the field's OWN raw units.
    inline bool field_xy(const unsigned char *px, unsigned fmt, float &x, float &y)
    {
        switch (fmt)
        {
        case 34: case 33:   // R16G16_FLOAT / TYPELESS
            x = half_to_float(((const unsigned short *)px)[0]);
            y = half_to_float(((const unsigned short *)px)[1]);
            return true;
        case 35:            // R16G16_UNORM
            x = (float)((const unsigned short *)px)[0] / 65535.0f;
            y = (float)((const unsigned short *)px)[1] / 65535.0f;
            return true;
        case 37:            // R16G16_SNORM
            x = (float)((const short *)px)[0] / 32767.0f;
            y = (float)((const short *)px)[1] / 32767.0f;
            return true;
        case 16: case 15:   // R32G32_FLOAT / TYPELESS
            x = ((const float *)px)[0];
            y = ((const float *)px)[1];
            return true;
        default:
            return false;   // uint/sint are not motion in any unit this test can reason about
        }
    }

    // Bilinear luma of one colour window at (cx, cy) in window pixels. False when outside.
    inline bool sample_colour(const window &c, double cx, double cy, double &out)
    {
        if (cx < 0.0 || cy < 0.0 || cx > (double)(c.w - 1) || cy > (double)(c.h - 1)) return false;
        const unsigned x0 = (unsigned)cx, y0 = (unsigned)cy;
        const unsigned x1 = (x0 + 1 < c.w) ? x0 + 1 : x0;
        const unsigned y1 = (y0 + 1 < c.h) ? y0 + 1 : y0;
        const double fx = cx - (double)x0, fy = cy - (double)y0;
        const double v00 = luma_r10g10b10a2(*(const unsigned *)(c.data + (size_t)y0 * c.pitch + (size_t)x0 * 4u));
        const double v10 = luma_r10g10b10a2(*(const unsigned *)(c.data + (size_t)y0 * c.pitch + (size_t)x1 * 4u));
        const double v01 = luma_r10g10b10a2(*(const unsigned *)(c.data + (size_t)y1 * c.pitch + (size_t)x0 * 4u));
        const double v11 = luma_r10g10b10a2(*(const unsigned *)(c.data + (size_t)y1 * c.pitch + (size_t)x1 * 4u));
        out = (v00 * (1 - fx) + v10 * fx) * (1 - fy) + (v01 * (1 - fx) + v11 * fx) * fy;
        return true;
    }

    // Absolute difference between two luminances, saturating nothing: ZNCC is gain/offset invariant,
    // which is what keeps exposure/bloom drift between F-1 and F from masquerading as motion.
    struct acc { double sp = 0, spp = 0, spq = 0; };

    inline double zncc(const acc &a, double sq, double sqq, unsigned n)
    {
        if (n < 16u) return 0.0;
        const double np = (double)n;
        const double denom_p = np * a.spp - a.sp * a.sp;
        const double denom_q = np * sqq - sq * sq;
        if (denom_p <= 1e-12 || denom_q <= 1e-12) return 0.0;
        return (np * a.spq - a.sp * sq) / std::sqrt(denom_p * denom_q);
    }

    // col_prev/col_cur: the same 256x256 window one frame apart, both R10G10B10A2.
    // vec: the candidate's window, fmt is its DXGI format. field_* and col_* are the FULL resource
    // extents, needed to turn window pixels into UV and back.
    result evaluate(const window &col_prev, const window &col_cur, const window &vec,
                    unsigned field_fmt, unsigned field_w, unsigned field_h,
                    unsigned col_extent_w, unsigned col_extent_h, unsigned stride = 4u)
    {
        result r{};
        if (col_prev.data == nullptr || col_cur.data == nullptr || vec.data == nullptr) return r;
        if (field_w == 0u || field_h == 0u || col_extent_w == 0u || col_extent_h == 0u) return r;
        if (stride == 0u) stride = 4u;
        // The field's texel size comes from its format, not from a constant: r32g32 is 8 bytes and
        // r16g16 is 4. Assuming 8 here is the same mistake the window copy made for years.
        const size_t tb = (field_fmt >= 15u && field_fmt <= 18u) ? 8u : 4u;

        acc A[HYPOTHESES];
        double sq = 0.0, sqq = 0.0;
        unsigned n = 0u, nonzero = 0u, seen = 0u;

        for (unsigned j = 0; j + stride < vec.h; j += stride)
        {
            const unsigned char *vrow = vec.data + (size_t)j * vec.pitch;
            for (unsigned i = 0; i + stride < vec.w; i += stride)
            {
                float vx = 0.0f, vy = 0.0f;
                if (!field_xy(vrow + (size_t)i * tb, field_fmt, vx, vy)) continue;
                ++seen;
                if (std::fabs(vx) > 1e-4f || std::fabs(vy) > 1e-4f) ++nonzero;

                // The sample's position in UV, from the VECTOR window's place in its own resource.
                const double u = ((double)vec.origin_x + (double)i + 0.5) / (double)field_w;
                const double v = ((double)vec.origin_y + (double)j + 0.5) / (double)field_h;

                // [R812] THE CURRENT COLOUR IS PLACED BY UV TOO. Reading it at the window's own (i,j)
                // silently assumed the two windows cover the same UV span - true only when the field and
                // the frame have the same extent. They do not (2880x1620 vectors against a 3840x2160
                // frame), so the current pixel is taken at the same UV the previous one is warped from.
                double q = 0.0;
                if (!sample_colour(col_cur, u * (double)col_extent_w - (double)col_cur.origin_x,
                                   v * (double)col_extent_h - (double)col_cur.origin_y, q))
                    continue;
                sq += q; sqq += q * q;

                // raw -> UV under the three conventions, then +- each (engines disagree on the sign).
                const double uvx = (double)vx, uvy = (double)vy;
                const double fx = uvx / (double)field_w,   fy = uvy / (double)field_h;
                const double gx = uvx / (double)col_extent_w, gy = uvy / (double)col_extent_h;
                const double dx[HYPOTHESES] = { 0.0, uvx, -uvx, fx, -fx, gx, -gx };
                const double dy[HYPOTHESES] = { 0.0, uvy, -uvy, fy, -fy, gy, -gy };
                double pp[HYPOTHESES];
                bool ok[HYPOTHESES];
                for (int h = 0; h < HYPOTHESES; ++h)
                {
                    const double pu = u + dx[h], pv = v + dy[h];
                    const double cx = pu * (double)col_extent_w - (double)col_prev.origin_x;
                    const double cy = pv * (double)col_extent_h - (double)col_prev.origin_y;
                    ok[h] = sample_colour(col_prev, cx, cy, pp[h]);
                }
                if (!ok[0]) continue;          // the null defines the sample set: every hypothesis is
                                               // scored on exactly the pixels the null could reach
                for (int h = 0; h < HYPOTHESES; ++h)
                {
                    // A hypothesis the window cannot reach scores as "no shift" rather than dropping
                    // the pixel: dropping would let a field win by having smaller support.
                    const double p = ok[h] ? pp[h] : pp[0];
                    A[h].sp += p; A[h].spp += p * p; A[h].spq += p * q;
                }
                ++n;
            }
        }

        r.samples = seen;
        r.used = n;
        r.nonzero_pct = seen ? (unsigned)(100.0 * (double)nonzero / (double)seen) : 0u;
        if (n < 64u) return r;   // too few pairs to say anything

        r.zncc_null = zncc(A[0], sq, sqq, n);
        for (int h = 1; h < HYPOTHESES; ++h) r.zncc[(h - 1) / 2][(h - 1) % 2] = zncc(A[h], sq, sqq, n);

        double cand[HYPOTHESES];
        cand[0] = r.zncc_null;
        for (int h = 1; h < HYPOTHESES; ++h) cand[h] = r.zncc[(h - 1) / 2][(h - 1) % 2];
        r.best = 0;
        for (int h = 1; h < HYPOTHESES; ++h) if (cand[h] > cand[r.best]) r.best = h;
        r.gain = cand[r.best] - r.zncc_null;
        return r;
    }

}   // namespace mgpu::mvreproj
