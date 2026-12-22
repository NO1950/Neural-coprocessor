// mvec_census.cpp - R253. See mvec_census.hpp and DX11_CONTRACT_LEDGER.md
// section 13.
//
// Observe-only. Every handler here reads what ReShade hands it and writes to
// this file's own tables; nothing is created, bound or copied on the game's
// device, and the handlers return without changing the call they observe
// (update_buffer_region returns false: ReShade then forwards the call as
// it was).
//
// Thread notes. The bind event fires on the game's render thread; Map/Unmap
// and UpdateSubresource can fire on any thread the game uses for uploads.
// One mutex, held for table updates only, never across a log write of more
// than one line - the periodic report takes a copy under the lock and logs
// outside it.

#include "mvec_census.hpp"
#include "diag.hpp"
#include "gpu1_context.hpp"   // ui_ini_read
#include "calibrator.hpp"     // [CAM-PUB 2026-12-11] publish_camera_external: the camera channel the FG feed reads

#include <reshade.hpp>

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <unordered_map>
#include <vector>
#include <algorithm>

namespace mgpu::mvec_census
{
namespace
{
    std::atomic<bool> g_on{false};
    std::atomic<bool> g_report{false};   // MVecCensus=1: the periodic reports
    std::atomic<bool> g_tap{false};      // MVecTap=1 (R254)
    std::atomic<bool> g_cam{false};      // P1a: the camera-candidate analysis (MvecCamProbe=1, or the census)
    std::atomic<bool> g_cam_test{false}; // CamCbTest=1: fault injection for the camera gauge
    int g_cam_pin = -1;                  // MvecCamCb=<index>: analyse only that printed candidate (-1 = all)
    bool g_cam_injected = false;         // one-shot fault injection (the gauge must be seen to alarm)
    // [CAM-PUB 2026-12-11] WHAT A PREVIOUS ANALYSIS NAMED, KEPT SO THE CAMERA CAN BE PUBLISHED EVERY
    // FRAME. The analysis runs every 300 frames ([R253]'s cadence); the camera has to reach the
    // consumer on the frame it belongs to, so the verdict is remembered as three scalars and the
    // matrix is read out of the same shadow copy the analysis used. Nothing else is cached: the
    // bytes always come from the block as it stands this frame, never from a saved matrix.
    std::atomic<unsigned long long> g_cam_win_handle{0ull};
    std::atomic<unsigned>           g_cam_win_off{0u};
    std::atomic<unsigned>           g_cam_win_row{0u};
    std::mutex g_cs;
    unsigned g_w = 0, g_h = 0;
    unsigned long long g_frame = 0;        // game frames (note_frame)
    unsigned g_bind_seq = 0;               // bind events so far in this frame

    // ---- RT census ----
    struct rt_entry
    {
        unsigned long long handle = 0;
        unsigned w = 0, h = 0;
        unsigned fmt = 0;
        unsigned long long created_frame = 0;
        unsigned long long binds = 0;               // bind events, total
        unsigned long long frames_bound = 0;        // distinct frames with >= 1 bind
        unsigned long long last_frame = ~0ull;      // last frame a bind was counted in
        unsigned first_seq_min = 0xFFFFFFFFu;       // earliest bind position seen in a frame
        unsigned first_seq_max = 0;                 // latest first-bind position seen
        bool alive = true;
    };
    std::vector<rt_entry> g_rt;
    const size_t RT_CAP = 256;

    bool two_channel(reshade::api::format f)
    {
        using reshade::api::format;
        switch (f)
        {
        case format::r16g16_typeless: case format::r16g16_float: case format::r16g16_unorm:
        case format::r16g16_snorm:    case format::r16g16_uint:
        case format::r32g32_typeless: case format::r32g32_float:
            return true;
        default: return false;
        }
    }

    const char *fmt_name(unsigned f)
    {
        using reshade::api::format;
        switch ((format)f)
        {
        case format::r16g16_typeless: return "R16G16_TYPELESS";
        case format::r16g16_float:    return "R16G16_FLOAT";
        case format::r16g16_unorm:    return "R16G16_UNORM";
        case format::r16g16_snorm:    return "R16G16_SNORM";
        case format::r16g16_uint:     return "R16G16_UINT";
        case format::r32g32_typeless: return "R32G32_TYPELESS";
        case format::r32g32_float:    return "R32G32_FLOAT";
        default: return "?";
        }
    }

    bool screen_sized(unsigned w, unsigned h)
    {
        // At least half the chain in each dimension: a velocity target is
        // either full size or the TAA's internal resolution.
        return g_w != 0 && g_h != 0 && w * 2 >= g_w && h * 2 >= g_h && w <= g_w * 2 && h <= g_h * 2;
    }

    // ---- RT full table (MVecCensus=1): every writable texture, no format filter ----
    //
    // [RT-TABLE 2026-12-11] THE QUESTION THIS ANSWERS. On Black Ops III the census below reported
    // "two-channel screen-sized render targets seen: 0" in ten reports over three thousand frames
    // while the same log watched the CPU-written buffer count go from 61 to 512. So the field is
    // not missing - it is outside the one shape this census accepts (two channels, screen-sized,
    // render-target-capable). Luma's catalog classifies BO3 as `game_encoded` and carries a shader
    // patch `motionvectors_0xB8A51615` plus `Luma_CoDBO3_LinearizeVelocity.hlsl`: the field exists
    // and has to be decoded. Writing that decoder before seeing the table would be a guess, so
    // this prints the whole table first; three questions are answered from one run:
    //   1. four channels or half resolution?
    //   2. written through a UAV (render-target binds = 0)?
    //   3. which texture is it?
    //
    // WHAT IT COSTS: one hash lookup per created view and per bound target, one extra event
    // subscription, and at most ALL_PRINT_CAP lines over the whole session. It never binds,
    // copies, creates or reads a resource.
    //
    // WHAT IT CANNOT SEE - written down so that absence is not read as "there is none":
    //   * a texture created before this instrument registered its events (ReShade has no
    //     enumerate-every-resource call). Such a texture still appears if it is later bound as a
    //     render target: it is then listed `created=unseen`, and the frame recorded for it is the
    //     first frame it was seen bound, NOT its creation frame.
    //   * a debug name: ReShade API 20 exposes none, so the parenthesised field carries the
    //     format and layout - never the title's own name.
    //   * UAV WRITES: this ReShade version has no event for unordered-access-view binds. The table
    //     can say "a UAV view exists and no RTV was ever bound" (the signature asked for) and
    //     cannot say how many times that UAV was written.
    struct rt_all_entry
    {
        unsigned long long handle = 0;
        unsigned w = 0, h = 0;
        unsigned fmt = 0;
        unsigned levels = 0, layers = 0, samples = 0;
        unsigned heap = 0;
        unsigned usage = 0;
        unsigned long long created_frame = 0;
        unsigned long long rtv_binds = 0, dsv_binds = 0;
        unsigned long long frames_bound = 0, last_frame = ~0ull;
        unsigned long long window_binds = 0;     // distinct frames bound since the last report
        bool has_rtv = false, has_srv = false, has_uav = false, has_dsv = false;
        bool seen_on_bind = false;          // created before the census started
        bool alive = true, printed = false;
        bool printed_bound = false;         // the printed line already carried binding evidence
    };
    std::vector<rt_all_entry> g_all;
    std::unordered_map<unsigned long long, unsigned> g_all_ix;
    const size_t ALL_CAP = 2048;            // tracked identities, not lines
    const unsigned ALL_PRINT_CAP = 200;     // lines over the whole session

    const char *fmt_name_wide(unsigned f)
    {
        using reshade::api::format;
        switch ((format)f)
        {
        case format::r32g32b32a32_typeless: return "R32G32B32A32_TYPELESS";
        case format::r32g32b32a32_float: return "R32G32B32A32_FLOAT";
        case format::r32g32b32a32_uint: return "R32G32B32A32_UINT";
        case format::r32g32b32a32_sint: return "R32G32B32A32_SINT";
        case format::r32g32b32_typeless: return "R32G32B32_TYPELESS";
        case format::r32g32b32_float: return "R32G32B32_FLOAT";
        case format::r32g32_typeless: return "R32G32_TYPELESS";
        case format::r32g32_float: return "R32G32_FLOAT";
        case format::r32g32_uint: return "R32G32_UINT";
        case format::r32g32_sint: return "R32G32_SINT";
        case format::r32_typeless: return "R32_TYPELESS";
        case format::r32_float: return "R32_FLOAT";
        case format::r32_uint: return "R32_UINT";
        case format::r32_sint: return "R32_SINT";
        case format::r16g16b16a16_typeless: return "R16G16B16A16_TYPELESS";
        case format::r16g16b16a16_float: return "R16G16B16A16_FLOAT";
        case format::r16g16b16a16_unorm: return "R16G16B16A16_UNORM";
        case format::r16g16b16a16_snorm: return "R16G16B16A16_SNORM";
        case format::r16g16b16a16_uint: return "R16G16B16A16_UINT";
        case format::r16g16b16a16_sint: return "R16G16B16A16_SINT";
        case format::r16g16b16_typeless: return "R16G16B16_TYPELESS";
        case format::r16g16b16_float: return "R16G16B16_FLOAT";
        case format::r16g16_typeless: return "R16G16_TYPELESS";
        case format::r16g16_float: return "R16G16_FLOAT";
        case format::r16g16_unorm: return "R16G16_UNORM";
        case format::r16g16_snorm: return "R16G16_SNORM";
        case format::r16g16_uint: return "R16G16_UINT";
        case format::r16g16_sint: return "R16G16_SINT";
        case format::r16_typeless: return "R16_TYPELESS";
        case format::r16_float: return "R16_FLOAT";
        case format::r16_unorm: return "R16_UNORM";
        case format::r16_snorm: return "R16_SNORM";
        case format::r16_uint: return "R16_UINT";
        case format::r8g8b8a8_typeless: return "R8G8B8A8_TYPELESS";
        case format::r8g8b8a8_unorm: return "R8G8B8A8_UNORM";
        case format::r8g8b8a8_unorm_srgb: return "R8G8B8A8_UNORM_SRGB";
        case format::r8g8b8a8_snorm: return "R8G8B8A8_SNORM";
        case format::r8g8b8a8_uint: return "R8G8B8A8_UINT";
        case format::r8g8b8a8_sint: return "R8G8B8A8_SINT";
        case format::b8g8r8a8_typeless: return "B8G8R8A8_TYPELESS";
        case format::b8g8r8a8_unorm: return "B8G8R8A8_UNORM";
        case format::b8g8r8a8_unorm_srgb: return "B8G8R8A8_UNORM_SRGB";
        case format::r8g8b8x8_unorm: return "R8G8B8X8_UNORM";
        case format::r8g8b8x8_unorm_srgb: return "R8G8B8X8_UNORM_SRGB";
        case format::b8g8r8x8_typeless: return "B8G8R8X8_TYPELESS";
        case format::b8g8r8x8_unorm: return "B8G8R8X8_UNORM";
        case format::b8g8r8x8_unorm_srgb: return "B8G8R8X8_UNORM_SRGB";
        case format::r10g10b10a2_typeless: return "R10G10B10A2_TYPELESS";
        case format::r10g10b10a2_unorm: return "R10G10B10A2_UNORM";
        case format::r10g10b10a2_uint: return "R10G10B10A2_UINT";
        case format::r11g11b10_float: return "R11G11B10_FLOAT";
        case format::r9g9b9e5: return "R9G9B9E5_SHAREDEXP";
        case format::r8g8b8_typeless: return "R8G8B8_TYPELESS";
        case format::r8g8b8_unorm: return "R8G8B8_UNORM";
        case format::r8g8_typeless: return "R8G8_TYPELESS";
        case format::r8g8_unorm: return "R8G8_UNORM";
        case format::r8g8_snorm: return "R8G8_SNORM";
        case format::r8g8_uint: return "R8G8_UINT";
        case format::r8g8_sint: return "R8G8_SINT";
        case format::r8_typeless: return "R8_TYPELESS";
        case format::r8_unorm: return "R8_UNORM";
        case format::r8_snorm: return "R8_SNORM";
        case format::r8_uint: return "R8_UINT";
        case format::r8_sint: return "R8_SINT";
        case format::a8_unorm: return "A8_UNORM";
        case format::b5g6r5_unorm: return "B5G6R5_UNORM";
        case format::b5g5r5a1_unorm: return "B5G5R5A1_UNORM";
        case format::b4g4r4a4_unorm: return "B4G4R4A4_UNORM";
        case format::d16_unorm: return "D16_UNORM";
        case format::d24_unorm_s8_uint: return "D24_UNORM_S8_UINT";
        case format::d24_unorm_x8_uint: return "D24_UNORM_X8_UINT";
        case format::d32_float: return "D32_FLOAT";
        case format::d32_float_s8_uint: return "D32_FLOAT_S8_UINT";
        case format::r24_g8_typeless: return "R24G8_TYPELESS";
        case format::r24_unorm_x8_uint: return "R24_UNORM_X8_TYPELESS";
        case format::r32_g8_typeless: return "R32G8X24_TYPELESS";
        case format::r32_float_x8_uint: return "R32_FLOAT_X8X24_TYPELESS";
        case format::bc1_unorm: return "BC1_UNORM";
        case format::bc1_unorm_srgb: return "BC1_UNORM_SRGB";
        case format::bc2_unorm: return "BC2_UNORM";
        case format::bc3_unorm: return "BC3_UNORM";
        case format::bc3_unorm_srgb: return "BC3_UNORM_SRGB";
        case format::bc4_unorm: return "BC4_UNORM";
        case format::bc5_unorm: return "BC5_UNORM";
        case format::bc5_snorm: return "BC5_SNORM";
        case format::bc6h_ufloat: return "BC6H_UFLOAT";
        case format::bc7_unorm: return "BC7_UNORM";
        case format::bc7_unorm_srgb: return "BC7_UNORM_SRGB";
        case format::intz: return "INTZ";
        default: return nullptr;
        }
    }

    unsigned fmt_channels(unsigned f)
    {
        using reshade::api::format;
        switch ((format)f)
        {
        case format::r32g32b32a32_typeless: case format::r32g32b32a32_float:
        case format::r32g32b32a32_uint:     case format::r32g32b32a32_sint:
        case format::r16g16b16a16_typeless: case format::r16g16b16a16_float:
        case format::r16g16b16a16_unorm:    case format::r16g16b16a16_snorm:
        case format::r16g16b16a16_uint:     case format::r16g16b16a16_sint:
        case format::r8g8b8a8_typeless:     case format::r8g8b8a8_unorm:
        case format::r8g8b8a8_unorm_srgb:   case format::r8g8b8a8_snorm:
        case format::r8g8b8a8_uint:         case format::r8g8b8a8_sint:
        case format::b8g8r8a8_typeless:     case format::b8g8r8a8_unorm:
        case format::b8g8r8a8_unorm_srgb:   case format::r8g8b8x8_unorm:
        case format::r8g8b8x8_unorm_srgb:   case format::b8g8r8x8_typeless:
        case format::b8g8r8x8_unorm:        case format::b8g8r8x8_unorm_srgb:
        case format::r10g10b10a2_typeless:  case format::r10g10b10a2_unorm:
        case format::r10g10b10a2_uint:      case format::b10g10r10a2_unorm:
        case format::b10g10r10a2_uint:      case format::r9g9b9e5:
            return 4u;
        case format::r32g32b32_typeless:    case format::r32g32b32_float:
        case format::r16g16b16_typeless:    case format::r16g16b16_float:
        case format::r11g11b10_float:       case format::r8g8b8_typeless:
        case format::r8g8b8_unorm:
        case format::r8g8b8_unorm_srgb:
            return 3u;
        case format::r32g32_typeless:       case format::r32g32_float:
        case format::r32g32_uint:           case format::r32g32_sint:
        case format::r16g16_typeless:       case format::r16g16_float:
        case format::r16g16_unorm:          case format::r16g16_snorm:
        case format::r16g16_uint:           case format::r16g16_sint:
        case format::r8g8_typeless:         case format::r8g8_unorm:
        case format::r8g8_snorm:            case format::r8g8_uint:
        case format::r8g8_sint:             case format::r24_g8_typeless:
        case format::r32_g8_typeless:
            return 2u;
        case format::r32_typeless:          case format::r32_float:
        case format::r32_uint:              case format::r32_sint:
        case format::r16_typeless:          case format::r16_float:
        case format::r16_unorm:             case format::r16_snorm:
        case format::r16_uint:              case format::r8_typeless:
        case format::r8_unorm:              case format::r8_snorm:
        case format::r8_uint:               case format::r8_sint:
        case format::a8_unorm:              case format::d16_unorm:
        case format::d24_unorm_s8_uint:     case format::d24_unorm_x8_uint:
        case format::d32_float:             case format::d32_float_s8_uint:
        case format::r24_unorm_x8_uint:     case format::r32_float_x8_uint:
            return 1u;
        default: return 0u;
        }
    }

    const char *heap_name(unsigned h)
    {
        using reshade::api::memory_heap;
        switch ((memory_heap)h)
        {
        case memory_heap::default_: return "default";
        case memory_heap::upload: return "upload";
        case memory_heap::readback: return "readback";
        case memory_heap::scratch: return "scratch";
        case memory_heap::custom: return "custom";
        case memory_heap::gpu_upload: return "gpu_upload";
        default: return "unknown";
        }
    }

    // 0 = full (>= 3/4 of the chain in each axis), 1 = half, 2 = quarter, 3 = other. The class is
    // only a sort key and a label; nothing is excluded by it.
    int rt_class(unsigned w, unsigned h)
    {
        if (g_w == 0 || g_h == 0) return 3;
        const unsigned long long W = g_w, H = g_h;
        if ((unsigned long long)w * 4ull >= W * 3ull && (unsigned long long)h * 4ull >= H * 3ull) return 0;
        if ((unsigned long long)w * 2ull >= W && (unsigned long long)h * 2ull >= H) return 1;
        if ((unsigned long long)w * 4ull >= W && (unsigned long long)h * 4ull >= H) return 2;
        return 3;
    }
    const char *rt_class_name(int k) { return k == 0 ? "full" : k == 1 ? "half" : k == 2 ? "quarter" : "other"; }

    void all_note_create(const reshade::api::resource_desc &d, reshade::api::resource res)
    {
        if (res.handle == 0) return;
        const unsigned rw = (unsigned)reshade::api::resource_usage::render_target |
                            (unsigned)reshade::api::resource_usage::unordered_access |
                            (unsigned)reshade::api::resource_usage::depth_stencil;
        if (((unsigned)d.usage & rw) == 0) return;    // not something a shader can write
        std::lock_guard<std::mutex> lk(g_cs);
        auto it = g_all_ix.find(res.handle);
        unsigned idx;
        if (it != g_all_ix.end()) idx = it->second;   // handle reused after a destroy
        else
        {
            if (g_all.size() >= ALL_CAP) return;
            idx = (unsigned)g_all.size();
            g_all.push_back(rt_all_entry{});
            g_all_ix.emplace(res.handle, idx);
        }
        rt_all_entry &e = g_all[idx];
        e = rt_all_entry{};                           // the identity is new even when the handle is not
        e.handle = res.handle;
        e.w = d.texture.width; e.h = d.texture.height;
        e.fmt = (unsigned)d.texture.format;
        e.levels = d.texture.levels; e.layers = d.texture.depth_or_layers; e.samples = d.texture.samples;
        e.heap = (unsigned)d.heap; e.usage = (unsigned)d.usage;
        e.created_frame = g_frame;
    }

    void all_note_view(reshade::api::resource res, reshade::api::resource_usage t)
    {
        if (res.handle == 0) return;
        const unsigned ut = (unsigned)t;
        std::lock_guard<std::mutex> lk(g_cs);
        auto it = g_all_ix.find(res.handle);
        if (it == g_all_ix.end()) return;
        rt_all_entry &e = g_all[it->second];
        if (!e.alive) return;
        if (ut & (unsigned)reshade::api::resource_usage::render_target) e.has_rtv = true;
        if (ut & (unsigned)reshade::api::resource_usage::shader_resource) e.has_srv = true;
        if (ut & (unsigned)reshade::api::resource_usage::unordered_access) e.has_uav = true;
        if (ut & (unsigned)reshade::api::resource_usage::depth_stencil) e.has_dsv = true;
    }

    // Called with g_cs held. A bound target we never saw created is still listed: it is exactly
    // the case "the resource predates the instrument", and dropping it would make the table read
    // as if the game never bound such a target.
    void all_note_bound_locked(reshade::api::device *dev, unsigned long long handle, bool dsv)
    {
        if (handle == 0) return;
        auto it = g_all_ix.find(handle);
        if (it == g_all_ix.end())
        {
            if (dev == nullptr || g_all.size() >= ALL_CAP) return;
            const reshade::api::resource_desc d = dev->get_resource_desc(reshade::api::resource{ handle });
            if (d.type != reshade::api::resource_type::texture_2d) return;
            rt_all_entry e;
            e.handle = handle;
            e.w = d.texture.width; e.h = d.texture.height;
            e.fmt = (unsigned)d.texture.format;
            e.levels = d.texture.levels; e.layers = d.texture.depth_or_layers; e.samples = d.texture.samples;
            e.heap = (unsigned)d.heap; e.usage = (unsigned)d.usage;
            e.created_frame = g_frame;
            e.seen_on_bind = true;
            g_all.push_back(e);
            g_all_ix.emplace(handle, (unsigned)g_all.size() - 1u);
            it = g_all_ix.find(handle);
        }
        rt_all_entry &e = g_all[it->second];
        if (!e.alive)                                // handle reuse we did not see created
        {
            e.alive = true; e.seen_on_bind = true; e.created_frame = g_frame;
            if (dev != nullptr)
            {
                const reshade::api::resource_desc d = dev->get_resource_desc(reshade::api::resource{ handle });
                if (d.type == reshade::api::resource_type::texture_2d)
                {
                    e.w = d.texture.width; e.h = d.texture.height;
                    e.fmt = (unsigned)d.texture.format;
                    e.levels = d.texture.levels; e.layers = d.texture.depth_or_layers; e.samples = d.texture.samples;
                    e.heap = (unsigned)d.heap; e.usage = (unsigned)d.usage;
                }
            }
        }
        if (dsv) { ++e.dsv_binds; e.has_dsv = true; }
        else { ++e.rtv_binds; e.has_rtv = true; }
        if (e.last_frame != g_frame)
        {
            e.last_frame = g_frame; ++e.frames_bound; ++e.window_binds;
        }
    }

    // [RT-TABLE 2026-12-11] WHEN A LINE IS PRINTED. The first version printed every tracked
    // resource at the first report; on BO3 (2026-12-11 21:30) that spent all 109 lines on resources
    // created during the loading screen that had NEVER been bound yet, so every per-resource count
    // read 0 while the summary line in the same report already said 47 were render-target-bound.
    // The table then answered its own question only in aggregate. A line is printed when the
    // resource has EVIDENCE OF USE:
    //   * bound in >= 30 frames (sustained): printed as soon as that holds, with its real counts;
    //   * never bound for 1500 frames since creation: printed as NEVER-BOUND (absence is data, but
    //     it must not be claimed before the title had a chance to use it);
    //   * a resource printed as NEVER-BOUND that is used later: exactly one update line.
    // One line per resource, at most ALL_PRINT_CAP lines per session, screen classes first.
    void all_print(unsigned long long f)
    {
        std::vector<rt_all_entry> v;
        {
            std::lock_guard<std::mutex> lk(g_cs);
            v = g_all;
        }
        char l[600];
        if (v.empty())
        {
            snprintf(l, sizeof l, "[MGPU][R253][RT] table at frame %llu: EMPTY. No texture_2d with render-target, "
                     "unordered-access or depth-stencil usage was created since the census started - that is a finding "
                     "about this instrument (its events registered too late), not about the title.", f);
            mgpu::diag::info(l);
            return;
        }
        // rank 0 = sustained (bound in >= 30 frames), 1 = a printed NEVER-BOUND row that is now in
        // use (one update line), 2 = briefly bound, 3 = never bound. Screen classes break ties.
        auto rank_of = [](const rt_all_entry &e) -> int {
            if (e.frames_bound >= 30ull) return 0;
            if (e.printed && !e.printed_bound) return 1;
            if (e.frames_bound != 0ull) return 2;
            return 3;
        };
        std::sort(v.begin(), v.end(), [&](const rt_all_entry &a, const rt_all_entry &b) {
            const int ra = rank_of(a), rb = rank_of(b);
            if (ra != rb) return ra < rb;
            if (ra <= 1)
            {
                if (a.window_binds != b.window_binds) return a.window_binds > b.window_binds;
                if (a.rtv_binds != b.rtv_binds) return a.rtv_binds > b.rtv_binds;
            }
            const int ka = rt_class(a.w, a.h), kb = rt_class(b.w, b.h);
            if (ka != kb) return ka < kb;
            return (unsigned long long)a.w * a.h > (unsigned long long)b.w * b.h;
        });
        unsigned already = 0;
        for (const auto &e : v) if (e.printed) ++already;
        const unsigned room = (already >= ALL_PRINT_CAP) ? 0u : (ALL_PRINT_CAP - already);
        unsigned emitted = 0, updates = 0;
        std::vector<unsigned long long> just_printed;
        std::vector<bool> just_bound;    // parallel: did this line carry binding evidence
        for (const auto &e : v)
        {
            if (emitted >= room) break;
            const bool sustained = (e.frames_bound >= 30ull);
            const bool aged = (f >= e.created_frame + 1500ull);
            const bool update = (e.printed && !e.printed_bound && sustained);
            if (!update)
            {
                if (e.printed) continue;
                if (!sustained && !aged) continue;
            }
            char use[32] = {}; size_t un = 0;
            auto addf = [&](unsigned bit, const char *t) {
                if (((unsigned)e.usage & bit) == 0) return;
                const int k = snprintf(use + un, sizeof use - un, "%s%s", un ? "|" : "", t);
                if (k > 0) un += (size_t)k;
            };
            addf((unsigned)reshade::api::resource_usage::render_target, "rt");
            addf((unsigned)reshade::api::resource_usage::unordered_access, "uav");
            addf((unsigned)reshade::api::resource_usage::shader_resource, "srv");
            addf((unsigned)reshade::api::resource_usage::depth_stencil, "ds");
            char vw[24] = {}; size_t vn = 0;
            auto addv = [&](bool cond, const char *t) {
                if (!cond) return;
                const int k = snprintf(vw + vn, sizeof vw - vn, "%s%s", vn ? "|" : "", t);
                if (k > 0) vn += (size_t)k;
            };
            addv(e.has_rtv, "rtv"); addv(e.has_srv, "srv"); addv(e.has_uav, "uav"); addv(e.has_dsv, "dsv");
            if (vn == 0) { vw[0] = '-'; vw[1] = 0; }
            const char *nm = fmt_name_wide(e.fmt);
            snprintf(l, sizeof l,
                     "[MGPU][R253][RT] %s: 0x%016llX %ux%u fmt=%u(%s) ch=%u levels=%u layers=%u samples=%u heap=%s | "
                     "usage=%s views=%s rtv_binds=%llu dsv_binds=%llu frames_bound=%llu/%llu window=%llu age=%llu | %s | class=%s%s",
                     update ? "table (update: in use after it was printed as never-bound)" : "table",
                     e.handle, e.w, e.h, e.fmt, nm ? nm : "?", fmt_channels(e.fmt),
                     e.levels, e.layers, e.samples, heap_name(e.heap),
                     use[0] ? use : "-", vw,
                     e.rtv_binds, e.dsv_binds, e.frames_bound,
                     (f > e.created_frame) ? (f - e.created_frame) : 0ull,
                     e.window_binds,
                     (e.last_frame == ~0ull || f < e.last_frame) ? 0ull : (f - e.last_frame),
                     e.seen_on_bind ? "created=unseen (its frame numbers count from the first seen bind)"
                                    : (e.alive ? "created, alive" : "created, DESTROYED"),
                     rt_class_name(rt_class(e.w, e.h)),
                     e.frames_bound ? "" : " NEVER-BOUND");
            mgpu::diag::info(l);
            ++emitted;
            if (update) ++updates;
            just_printed.push_back(e.handle);
            just_bound.push_back(sustained);
        }
        if (!just_printed.empty())
        {
            std::lock_guard<std::mutex> lk(g_cs);
            for (size_t i = 0; i < just_printed.size(); ++i)
            {
                auto it = g_all_ix.find(just_printed[i]);
                if (it != g_all_ix.end() && it->second < g_all.size() && g_all[it->second].handle == just_printed[i])
                {
                    g_all[it->second].printed = true;
                    if (just_bound[i]) g_all[it->second].printed_bound = true;
                }
            }
        }
        {   // the window is one report interval: this is what "bound in the last 300 frames" means
            std::lock_guard<std::mutex> lk(g_cs);
            for (auto &e : g_all) e.window_binds = 0;
        }
        unsigned full = 0, half = 0, quarter = 0, other = 0;
        unsigned rtv_bound = 0, uav_no_rtv = 0, srv_only = 0, dsv = 0;
        struct { unsigned fmt; unsigned count; } hist[16] = {};
        unsigned fmt_n = 0;
        for (const auto &e : v)
        {
            switch (rt_class(e.w, e.h))
            {
            case 0: ++full; break;
            case 1: ++half; break;
            case 2: ++quarter; break;
            default: ++other; break;
            }
            if (e.rtv_binds != 0) ++rtv_bound;
            // The class the format gate is blind to: something a compute pass can write and that
            // no render target ever wrote. This is the signature, not a count of writes.
            if (e.has_uav && e.rtv_binds == 0) ++uav_no_rtv;
            if (!e.has_rtv && !e.has_uav && e.has_srv) ++srv_only;
            if (e.has_dsv) ++dsv;
            bool found = false;
            for (unsigned i = 0; i < fmt_n; ++i) if (hist[i].fmt == e.fmt) { ++hist[i].count; found = true; break; }
            if (!found && fmt_n < 16u) { hist[fmt_n].fmt = e.fmt; hist[fmt_n].count = 1u; ++fmt_n; }
        }
        std::sort(hist, hist + fmt_n, [](const auto &a, const auto &b) { return a.count > b.count; });
        char fh[260] = {}; size_t o = 0;
        for (unsigned i = 0; i < fmt_n && o + 44 < sizeof fh; ++i)
        {
            const char *nm = fmt_name_wide(hist[i].fmt);
            const int k = snprintf(fh + o, sizeof fh - o, "%s%s x%u", i ? ", " : "", nm ? nm : "?", hist[i].count);
            if (k > 0) o += (size_t)k;
        }
        snprintf(l, sizeof l,
                 "[MGPU][R253][RT] table summary at frame %llu: tracked=%zu printed=%u of %u (this report: %u line(s), "
                 "%u update(s)) withheld=%zu | screen classes: full=%u half=%u quarter=%u other=%u | rtv-bound=%u "
                 "uav-view-and-rtv0=%u srv-only=%u dsv=%u | formats: %s",
                 f, v.size(), already + emitted, ALL_PRINT_CAP, emitted, updates, v.size() - already - emitted,
                 full, half, quarter, other, rtv_bound, uav_no_rtv, srv_only, dsv, fh);
        mgpu::diag::info(l);
    }

    // ---- CB census ----
    struct cb_entry
    {
        unsigned long long handle = 0;
        unsigned long long size = 0;                // buffer size from its desc
        unsigned long long updates = 0;             // Unmap / UpdateSubresource, total
        unsigned long long frames_updated = 0;      // distinct frames
        unsigned long long last_frame = ~0ull;
        unsigned long long first_frame = ~0ull;     // R259b: frame of the first write seen
        unsigned updates_this_frame = 0;
        unsigned max_per_frame = 0;
        unsigned long long changes = 0;             // content hash differed from the previous write
        unsigned long long last_hash = 0;
        // P1a: 2048 bytes, because a camera block carries its view/projection past the
        // first 512 (SK-28 found the moving part past float 32 of a 304-byte block, and
        // Luma's P1a target range is "<= 2 KB"). Reading more of a buffer we already
        // copy is free; reading the buffer at all is not new.
        unsigned char tail[2048] = {};              // R259: first 2048 bytes of the last write (was 512)
        unsigned tail_n = 0;
        void *mapped = nullptr;                     // between map and unmap
        unsigned long long mapped_size = 0;
    };
    std::vector<cb_entry> g_cb;
    const size_t CB_CAP = 512;

    unsigned long long fnv(const void *p, size_t n)
    {
        const unsigned char *b = (const unsigned char *)p;
        unsigned long long h = 1469598103934665603ull;
        for (size_t i = 0; i < n; ++i) { h ^= b[i]; h *= 1099511628211ull; }
        return h;
    }

    cb_entry *cb_find(unsigned long long handle, reshade::api::device *dev, bool create)
    {
        for (auto &e : g_cb) if (e.handle == handle) return &e;
        if (!create || g_cb.size() >= CB_CAP) return nullptr;
        cb_entry e; e.handle = handle; e.first_frame = g_frame;   // R259b
        if (dev != nullptr)
        {
            const reshade::api::resource_desc d = dev->get_resource_desc(reshade::api::resource{ handle });
            if (d.type == reshade::api::resource_type::buffer) e.size = d.buffer.size;
        }
        g_cb.push_back(e);
        return &g_cb.back();
    }

    void cb_note_write(cb_entry &e, const void *data, unsigned long long size)
    {
        ++e.updates;
        if (e.last_frame != g_frame) { e.last_frame = g_frame; ++e.frames_updated; e.updates_this_frame = 0; }
        ++e.updates_this_frame;
        if (e.updates_this_frame > e.max_per_frame) e.max_per_frame = e.updates_this_frame;
        if (data == nullptr || size == 0) return;
        // R253b: ReShade reports a whole-resource Map as size UINT64_MAX, and a
        // D3D11 Map always maps the whole buffer. Never read past the buffer's
        // own size, and never read a buffer whose size is unknown.
        unsigned long long bound = size;
        if (bound == ~0ull || (e.size != 0 && bound > e.size)) bound = e.size;
        if (bound == 0) return;
        const size_t n = (size_t)std::min<unsigned long long>(bound, 4096ull);
        const unsigned long long h = fnv(data, n);
        if (e.updates > 1 && h != e.last_hash) ++e.changes;
        e.last_hash = h;
        e.tail_n = (unsigned)std::min<size_t>(n, sizeof e.tail);
        memcpy(e.tail, data, e.tail_n);
    }

    // ---- handlers ----
    void on_init_resource(reshade::api::device *, const reshade::api::resource_desc &desc,
                          const reshade::api::subresource_data *, reshade::api::resource_usage,
                          reshade::api::resource res)
    {
        if (desc.type != reshade::api::resource_type::texture_2d) return;
        // [RT-TABLE 2026-12-11] the unfiltered table first: the format/size gate below is exactly
        // what hid BO3's field, so it must not stand in front of this recording.
        if (g_report.load()) all_note_create(desc, res);
        if (!two_channel(desc.texture.format)) return;
        if ((desc.usage & reshade::api::resource_usage::render_target) == 0) return;
        if (!screen_sized(desc.texture.width, desc.texture.height)) return;
        std::lock_guard<std::mutex> lk(g_cs);
        if (g_rt.size() >= RT_CAP) return;
        rt_entry e; e.handle = res.handle; e.w = desc.texture.width; e.h = desc.texture.height;
        e.fmt = (unsigned)desc.texture.format; e.created_frame = g_frame;
        g_rt.push_back(e);
        char l[300];
        snprintf(l, sizeof l, "[MGPU][R253][RT] created: 0x%016llX %ux%u %s (render target, two-channel, screen-sized) at game frame %llu",
                 e.handle, e.w, e.h, fmt_name(e.fmt), g_frame);
        mgpu::diag::info(l);
    }

    // [RT-TABLE 2026-12-11] Which kinds of view were ever created for a tracked texture. This is
    // how the table can say "a UAV view exists": this ReShade version has no UAV bind event, but
    // it does report view creation with the usage the view is made for.
    void on_init_view(reshade::api::device *, reshade::api::resource res, reshade::api::resource_usage usage_type,
                      const reshade::api::resource_view_desc &, reshade::api::resource_view)
    {
        if (!g_report.load()) return;
        all_note_view(res, usage_type);
    }

    void on_destroy_resource(reshade::api::device *, reshade::api::resource res)
    {
        std::lock_guard<std::mutex> lk(g_cs);
        for (auto &e : g_rt) if (e.handle == res.handle && e.alive) { e.alive = false; }
        {
            auto it = g_all_ix.find(res.handle);
            if (it != g_all_ix.end() && it->second < g_all.size() && g_all[it->second].handle == res.handle)
                g_all[it->second].alive = false;
        }
        for (size_t i = 0; i < g_cb.size(); ++i)
            if (g_cb[i].handle == res.handle) { g_cb.erase(g_cb.begin() + (ptrdiff_t)i); break; }
    }

    void on_bind_rts(reshade::api::command_list *cmd, uint32_t count, const reshade::api::resource_view *rtvs,
                     reshade::api::resource_view dsv)
    {
        if (cmd == nullptr) return;
        reshade::api::device *dev = cmd->get_device();
        if (dev == nullptr) return;
        std::lock_guard<std::mutex> lk(g_cs);
        // seq keeps its original meaning (a position among render-target binds in this frame):
        // only a bind with at least one RTV advances it, exactly as before this table existed.
        const bool have_rtv = (count != 0 && rtvs != nullptr);
        const unsigned seq = have_rtv ? g_bind_seq++ : g_bind_seq;
        // [RT-TABLE 2026-12-11] every bound target, two-channel or not, resolved ONCE per view and
        // fed to both tables: the full table counts real binds, and a render target that is written
        // through a UAV never appears here - that absence is the answer to question 2.
        if (have_rtv && (!g_all.empty() || !g_rt.empty()))
            for (uint32_t i = 0; i < count; ++i)
            {
                if (rtvs[i].handle == 0) continue;
                const unsigned long long rh = dev->get_resource_from_view(rtvs[i]).handle;
                if (!g_all.empty()) all_note_bound_locked(dev, rh, false);
                if (!g_rt.empty())
                    for (auto &e : g_rt)
                    {
                        if (e.handle != rh || !e.alive) continue;
                        ++e.binds;
                        if (e.last_frame != g_frame)
                        {
                            e.last_frame = g_frame; ++e.frames_bound;
                            if (seq < e.first_seq_min) e.first_seq_min = seq;
                            if (seq > e.first_seq_max) e.first_seq_max = seq;
                        }
                    }
            }
        if (!g_all.empty() && dsv.handle != 0)
            all_note_bound_locked(dev, dev->get_resource_from_view(dsv).handle, true);
    }

    void on_map_buffer(reshade::api::device *dev, reshade::api::resource res, uint64_t, uint64_t size,
                       reshade::api::map_access access, void **data)
    {
        if (access == reshade::api::map_access::read_only || data == nullptr) return;
        std::lock_guard<std::mutex> lk(g_cs);
        cb_entry *e = cb_find(res.handle, dev, true);
        if (e == nullptr) return;
        e->mapped = *data;
        e->mapped_size = (size != 0 && size != ~0ull) ? size : e->size;   // R253b
    }

    void on_unmap_buffer(reshade::api::device *dev, reshade::api::resource res)
    {
        std::lock_guard<std::mutex> lk(g_cs);
        cb_entry *e = cb_find(res.handle, dev, false);
        if (e == nullptr) return;
        // The event fires before the Unmap call: the mapping is still live.
        cb_note_write(*e, e->mapped, e->mapped_size);
        e->mapped = nullptr; e->mapped_size = 0;
    }

    bool on_update_buffer(reshade::api::device *dev, const void *data, reshade::api::resource dest,
                          uint64_t, uint64_t size)
    {
        std::lock_guard<std::mutex> lk(g_cs);
        cb_entry *e = cb_find(dest.handle, dev, true);
        if (e != nullptr) cb_note_write(*e, data, size);
        return false;   // observe only: ReShade forwards the call unchanged
    }

    void report(unsigned long long f)
    {
        std::vector<rt_entry> rt; std::vector<cb_entry> cb;
        {
            std::lock_guard<std::mutex> lk(g_cs);
            rt = g_rt; cb = g_cb;
        }
        char l[420];
        snprintf(l, sizeof l, "[MGPU][R253] CENSUS at game frame %llu | screen %ux%u | two-channel screen-sized render targets seen: %zu | CPU-written buffers seen: %zu",
                 f, g_w, g_h, rt.size(), cb.size());
        mgpu::diag::info(l);
        for (const auto &e : rt)
        {
            snprintf(l, sizeof l,
                     "[MGPU][R253][RT] 0x%016llX %ux%u %s %s | binds=%llu frames_bound=%llu of %llu since creation | "
                     "first bind position in frame: min=%u max=%u",
                     e.handle, e.w, e.h, fmt_name(e.fmt), e.alive ? "alive" : "DESTROYED",
                     e.binds, e.frames_bound, (f > e.created_frame) ? (f - e.created_frame) : 0ull,
                     e.first_seq_min == 0xFFFFFFFFu ? 0u : e.first_seq_min, e.first_seq_max);
            mgpu::diag::info(l);
        }
        // Buffers written in most frames, most active first, capped.
        std::sort(cb.begin(), cb.end(), [](const cb_entry &a, const cb_entry &b) { return a.frames_updated > b.frames_updated; });
        unsigned shown = 0;
        for (const auto &e : cb)
        {
            if (e.frames_updated < 30ull) break;
            if (shown++ >= 24u) break;
            snprintf(l, sizeof l,
                     "[MGPU][R253][CB] 0x%016llX size=%llu | updates=%llu frames_updated=%llu max_per_frame=%u | content changed on %llu writes",
                     e.handle, e.size, e.updates, e.frames_updated, e.max_per_frame, e.changes);
            mgpu::diag::info(l);
        }
        // R259: the camera dump. SK-28 showed the R253 dump printing the
        // first 32 floats of a 304-byte buffer whose content changed on
        // 1463 of 1464 writes - and those 32 floats were identical at 900
        // and 1800: the part that moves is past float 32. So: the whole
        // buffer (up to 128 floats), buffers written once or twice per
        // frame in nearly every frame whose content changes on nearly every
        // write (a camera does; a per-material block does not), and three
        // CONSECUTIVE frames so the per-frame delta is visible in one place.
        //
        // [RT-TABLE 2026-12-11] and then the whole render-target table, unfiltered by format. It
        // goes last because it is the longest block and the reader already has the summary above.
        all_print(f);
    }

    // R259b: the camera dump on its own frames. SK-32: the dump ran inside
    // report(), which runs every 300 frames, so 901/902/1801 never printed;
    // and "written in >= 90% of frames" counted from frame 0, which on a
    // run that opens with 170 frames of loading screen filtered the one
    // camera-shaped buffer (732 of 900). Now: counted from the buffer's own
    // first write, and the dump frames are checked directly in note_frame.
    void camera_dump(unsigned long long f)
    {
        std::vector<cb_entry> cb;
        {
            std::lock_guard<std::mutex> lk(g_cs);
            cb = g_cb;
        }
        char l[420];
        {
            unsigned dumped = 0;
            for (const auto &e : cb)
            {
                // R259d: widened from <=2 to <=8 writes per frame (SK-34: nothing
                // at <=2 moves with the camera; the 368-byte buffer at 8/frame is
                // the next by shape). The tail is the LAST write of the frame.
                if (dumped >= 6u) break;
                if (e.size < 64ull || e.size > 2048ull || e.max_per_frame > 8u || e.tail_n < 64u) continue;
                const unsigned long long since = (e.first_frame != ~0ull && f > e.first_frame) ? (f - e.first_frame) : f;
                if (e.frames_updated * 10ull < since * 9ull) continue;        // in >= 90% of frames since its first write (R259b)
                if (e.updates == 0 || e.changes * 10ull < e.updates * 9ull) continue;  // changed on >= 90% of writes
                ++dumped;
                const unsigned nf = std::min(e.tail_n / 4u, 128u);
                const float *fp = (const float *)e.tail;
                char d[700];
                snprintf(d, sizeof d, "[MGPU][R259][CB-DUMP] f=%llu 0x%016llX size=%llu updates=%llu changes=%llu max_per_frame=%u | %u floats in rows of 16 (last write of the frame):",
                         f, e.handle, e.size, e.updates, e.changes, e.max_per_frame, nf);
                mgpu::diag::info(d);
                for (unsigned r0 = 0; r0 < nf; r0 += 16u)
                {
                    size_t n = (size_t)snprintf(d, sizeof d, "[MGPU][R259][CB-DUMP]   %3u:", r0);
                    for (unsigned i = r0; i < std::min(r0 + 16u, nf) && n + 16 < sizeof d; ++i)
                        n += (size_t)snprintf(d + n, sizeof d - n, " %.6g", fp[i]);
                    mgpu::diag::info(d);
                }
            }
            if (dumped == 0)
            {
                snprintf(l, sizeof l, "[MGPU][R259][CB-DUMP] f=%llu: no buffer met the camera shape (64..2048 bytes, <=8 writes/frame, in >=90%% of frames since its first write, changed on >=90%% of writes).", f);
                mgpu::diag::info(l);
            }
        }
    }

    // ---- P1a: THE CAMERA CANDIDATE AND ITS THREE SELF-CHECKS (2026-12-08) ----
    //
    // WHY. The census can already say "this buffer is written every frame and its content
    // changes on every write" - which is true of a camera AND of every per-material block.
    // R259's answer was a hex dump for a human to read. P1a replaces the reading with the
    // three checks Luma's UE module runs before it believes a buffer is the camera
    // (shader_detect.hpp:497-610, Unreal Engine/main.cpp:70-96):
    //
    //   1. SCREEN QUAD  a 4-float group (w, h, 1/w, 1/h) that is self-consistent and whose
    //                   aspect matches the chain - that pins the extent without trusting a
    //                   header or a profile.
    //   2. PROJECTION   a 4x4 whose x depends only on x and y only on y (camera_provider.cpp
    //                   :51-57 uses the same predicate), with no x/y translation in the
    //                   translation row - and it tells us whether the layout is row-vector.
    //   3. JITTER       the projection's x/y offset terms sit in the sub-pixel band
    //                   (|m| <= 2/render). Luma's ProjectionHasJitter is the same idea at a
    //                   tighter bound; this one is looser because an off-centre projection
    //                   carries a real offset there.
    //
    // WHAT IT DOES NOT DO: it writes no ini and touches no buffer. A render-thread file
    // write is a new failure mode for a probe whose entire job is to be read-only; the
    // handle it names is stable within the session and MvecCamCb pins the candidate by its
    // printed index for the next one.
    struct cam_hit
    {
        bool quad = false, proj = false, jitter = false, row = false;
        unsigned quad_off = 0, proj_off = 0;
        float w = 0.f, h = 0.f, jx = 0.f, jy = 0.f, lim_x = 0.f, lim_y = 0.f;
    };

    bool cam_screen_quad(const float *p, size_t n, cam_hit &r)
    {
        if (g_w == 0 || g_h == 0) return false;
        const float aspect = (float)g_w / (float)g_h;
        for (size_t i = 0; i + 3 < n; ++i)
        {
            const float a = p[i], b = p[i + 1], c = p[i + 2], d = p[i + 3];
            if (!(a > 32.f && b > 32.f)) continue;
            if (fabsf(c * a - 1.f) > 1e-3f || fabsf(d * b - 1.f) > 1e-3f) continue;
            if (fabsf(a / b - aspect) > 2e-2f) continue;
            r.quad = true; r.quad_off = (unsigned)i; r.w = a; r.h = b;
            return true;
        }
        return false;
    }

    bool cam_proj_at(const float *m, bool &row)
    {
        const float s = std::max(fabsf(m[0]), fabsf(m[5]));
        if (!(s > 0.05f)) return false;
        const float eps = s * 1e-3f;
        if (fabsf(m[1]) > eps || fabsf(m[2]) > eps || fabsf(m[4]) > eps || fabsf(m[6]) > eps) return false;
        // [CAM-FIX 2026-12-11] THE ASPECT INVARIANT. A perspective's x and y scale differ by exactly the
        // screen aspect, so m[0]/m[5] is either the aspect or its reciprocal and nothing else about the
        // camera enters. Without this test any sixteen floats with four zeros and a unit bottom-right
        // passed - which is how Sekiro's chosen offset moved 12 -> 7 -> none between analyses, and why
        // the published matrix never changed: the windows that matched were other matrices (a view, an
        // identity) that sit still while the camera moves. An identity projectile has m[0]/m[5] = 1, so
        // it is rejected on a 16:9 screen.
        if (g_w != 0u && g_h != 0u && fabsf(m[5]) > 1e-6f)
        {
            const float want = (float)g_w / (float)g_h;
            const float got = fabsf(m[0] / m[5]);
            const float tol = want * 0.03f;
            if (fabsf(got - want) > tol && fabsf(got - 1.f / want) > tol) return false;
        }
        if (fabsf(m[15] - 1.f) >= 1e-2f) return false;
        const bool row_ok = fabsf(m[12]) < 1e-2f && fabsf(m[13]) < 1e-2f;
        const bool col_ok = fabsf(m[3]) < 1e-2f && fabsf(m[7]) < 1e-2f;
        if (row_ok) { row = true; return true; }
        if (col_ok) { row = false; return true; }
        return false;
    }

    bool cam_proj_find(const float *p, size_t n, cam_hit &r)
    {
        for (size_t i = 0; i + 15 < n; ++i)
            if (cam_proj_at(p + i, r.row)) { r.proj = true; r.proj_off = (unsigned)i; return true; }
        return false;
    }

    // The jitter terms live where the projection's x/y offset lives: row 2 cols 0/1 in the
    // row-vector reading, col 2 rows 0/1 in the column-vector one.
    void cam_jitter(const float *m, bool row, cam_hit &r)
    {
        r.jx = row ? m[8] : m[2];
        r.jy = row ? m[9] : m[6];
        r.lim_x = (g_w != 0) ? 2.f / (float)g_w : 0.f;
        r.lim_y = (g_h != 0) ? 2.f / (float)g_h : 0.f;
        r.jitter = r.lim_x > 0.f && r.lim_y > 0.f && fabsf(r.jx) <= r.lim_x && fabsf(r.jy) <= r.lim_y;
    }

    void cam_analyze(unsigned long long f)
    {
        std::vector<cb_entry> cb;
        {
            std::lock_guard<std::mutex> lk(g_cs);
            cb = g_cb;
        }
        std::sort(cb.begin(), cb.end(), [](const cb_entry &a, const cb_entry &b) { return a.frames_updated > b.frames_updated; });
        char l[560];
        unsigned shown = 0, hits = 0, idx = 0;
        // [CAM-PUB 2026-12-11] the best candidate of this pass, chosen AFTER the loop: with the quad
        // demoted from a gate to evidence, more than one block can carry a projection.
        unsigned best_score = 0u, best_off = 0u, best_row = 0u;
        unsigned long long best_h = 0ull;
        // [CAM-FIX 2026-12-11] STABILITY. The winner used to be free to move between analyses (observed:
        // 320B@12 -> 320B@none -> 496B@0), and every move restarts the consumer's stale counter. The
        // previous winner therefore gets a bonus, so a candidate that still passes keeps the slot and
        // only a candidate that stopped passing loses it.
        const unsigned long long prev_h = g_cam_win_handle.load(std::memory_order_relaxed);
        const unsigned prev_off = g_cam_win_off.load(std::memory_order_relaxed);
        // [CAM-FIX 2026-12-11] SAY WHAT WE ARE ABOUT TO PUBLISH. One line per (block, offset), ever: the
        // sixteen floats we hand the frame generator. Without it "cam=stale" could only be argued about;
        // with it the matrix is on the page and a wrong pick is visible in one reading.
        static unsigned long long dumped[8] = {};
        static unsigned dumped_n = 0;
        for (const auto &e : cb)
        {
            if (shown >= 8u) break;
            if (e.size < 64ull || e.size > 2048ull || e.tail_n < 64u) continue;
            if (e.frames_updated < 30ull) continue;
            if (e.last_frame != ~0ull && e.last_frame + 2ull < f) continue;   // stale: not written this frame
            const unsigned slot = idx++;
            if (g_cam_pin >= 0 && (int)slot != g_cam_pin) continue;
            const unsigned nf = (unsigned)std::min<size_t>(e.tail_n / 4u, 512u);
            const float *fp = (const float *)e.tail;
            cam_hit h;
            // [CAM-DUMP 2026-12-11] THE RAW BYTES, ONCE PER BLOCK. The naming invariants kept picking the
            // wrong matrix; this prints what is actually in the block so the projection can be identified
            // by eye instead of by another guess. First 64 floats, four lines of sixteen.
            {
                static unsigned long long dumped_h[8] = {};
                static unsigned dumped_n = 0;
                bool seen = false;
                for (unsigned i = 0; i < dumped_n; ++i) if (dumped_h[i] == e.handle) { seen = true; break; }
                if (!seen && dumped_n < 8u)
                {
                    dumped_h[dumped_n++] = e.handle;
                    const unsigned dn = (unsigned)std::min<size_t>(nf, 64u);
                    for (unsigned base = 0; base < dn; base += 16u)
                    {
                        char dl[460]; size_t o = 0;
                        const int p0 = snprintf(dl, sizeof dl, "[MGPU][R253][CAM] DUMP 0x%016llX sz=%llu [%u]",
                                                e.handle, e.size, base);
                        o = (p0 > 0) ? (size_t)p0 : 0u;
                        for (unsigned k = base; k < base + 16u && k < dn && o + 24u < sizeof dl; ++k)
                        {
                            const int pk = snprintf(dl + o, sizeof dl - o, " %.6g", (double)fp[k]);
                            if (pk > 0) o += (size_t)pk;
                        }
                        mgpu::diag::info(dl);
                    }
                }
            }
            cam_screen_quad(fp, nf, h);   // BONUS evidence: the title's own (w, h, 1/w, 1/h)
            // [CAM-PUB 2026-12-11] THE PROJECTION SEARCH RUNS ON EVERY CANDIDATE. Until today it ran
            // only when the screen-quad fingerprint was found first, which made that fingerprint a GATE:
            // on Sekiro (20:44) the block that carries a changing 4x4 (`size=320, updf=148, chg=147`)
            // printed `quad=FAIL@0 proj=skip` and was never looked at, while the block the old rule
            // named (`size=240, updf=149, chg=1`) is written every frame with identical content.
            cam_proj_find(fp, nf, h);
            if (h.proj) cam_jitter(fp + h.proj_off, h.row, h);
            // [CAM-PUB 2026-12-11] THE CHURN GATE. A camera block changes when the camera does. The
            // block named on Sekiro changed ONCE in 149 writes, and the consumer's own stale detector
            // (eight identical matrices) rejected what we published - correctly. Requiring the content
            // to move on at least half the frames it is written removes that class before it is named.
            const bool churn = (e.frames_updated >= 30ull) && (e.changes * 2ull >= e.frames_updated);

            // Fault injection (METHOD rule 1: a gauge that has never alarmed is a gauge that
            // cannot be told from one that silently returns true). One line, one session, and
            // no verdict on it - so a run with the key set can never be read as clean.
            // [CAM-PUB 2026-12-11] it now defeats the VERDICT directly (`!injected`), because the
            // screen quad stopped being the thing that decides: forcing quad=false alone would no
            // longer turn a candidate down, and an injection that cannot fail is not an injection.
            bool injected = false;
            if (g_cam_test.load() && !g_cam_injected)
            {
                g_cam_injected = true; injected = true; h.quad = false;
            }

            const bool verdict = !injected && churn && h.proj && h.jitter;
            ++shown;
            // [CAM-PUB 2026-12-11] THE BEST CANDIDATE WINS, NOT THE FIRST. A verdict that still shows
            // the screen-quad fingerprint beats one that only has a plausible 4x4; a passing jitter term
            // is worth a little more than nothing. Nothing is stored here - see the store after the loop,
            // so a better candidate later in the same pass can replace this one.
            const unsigned score = verdict
                                       ? (100u + (h.quad ? 10u : 0u) + (h.jitter ? 2u : 0u) +
                                          ((e.handle == prev_h && h.proj_off == prev_off) ? 20u : 0u))
                                       : 0u;
            if (score > best_score)
            {
                best_score = score;
                best_h = e.handle;
                best_off = h.proj_off;
                best_row = h.row ? 1u : 0u;
            }
            const char *why = injected
                                  ? "NO VERDICT (CamCbTest=1 forced this line to fail; this run is not clean)"
                                  : (!churn ? "VERDICT=no (static block: its bytes did not move with the frames)"
                                            : (!h.proj ? "VERDICT=no (no projection anywhere in the block)"
                                                       : (!h.jitter ? "VERDICT=no (jitter terms out of range for this screen)"
                                                                    : "VERDICT=camera")));
            // [CAM-FIX 2026-12-11] the sixteen floats this candidate would hand over, once per offset:
            // without it "cam=stale" could only be argued about; with it a wrong pick is visible at once.
            if (h.proj && dumped_n < 8u)
            {
                const unsigned long long key = e.handle ^ ((unsigned long long)h.proj_off << 48);
                bool seen = false;
                for (unsigned i = 0; i < dumped_n; ++i) if (dumped[i] == key) { seen = true; break; }
                if (!seen)
                {
                    dumped[dumped_n++] = key;
                    const float *mm = fp + h.proj_off;
                    char ml[420];
                    snprintf(ml, sizeof ml,
                             "[MGPU][R253][CAM] MATRIX #%u 0x%016llX @%u %s: %.6g %.6g %.6g %.6g | %.6g %.6g %.6g %.6g | "
                             "%.6g %.6g %.6g %.6g | %.6g %.6g %.6g %.6g",
                             slot, e.handle, h.proj_off, h.row ? "row" : "col",
                             (double)mm[0], (double)mm[1], (double)mm[2], (double)mm[3],
                             (double)mm[4], (double)mm[5], (double)mm[6], (double)mm[7],
                             (double)mm[8], (double)mm[9], (double)mm[10], (double)mm[11],
                             (double)mm[12], (double)mm[13], (double)mm[14], (double)mm[15]);
                    mgpu::diag::info(ml);
                }
            }
            snprintf(l, sizeof l,
                     "[MGPU][R253][CAM] f=%llu #%u 0x%016llX size=%llu updf=%llu chg=%llu | quad=%s@%u proj=%s@%u/%s "
                     "jit=%s(%.6g,%.6g lim %.3g) churn=%s | %s",
                     f, slot, e.handle, e.size, e.frames_updated, e.changes,
                     h.quad ? "OK" : (injected ? "INJECTED" : "FAIL"), h.quad_off,
                     h.proj ? "OK" : "FAIL", h.proj_off, h.proj ? (h.row ? "row" : "col") : "-",
                     h.proj ? (h.jitter ? "OK" : "FAIL") : "skip", (double)h.jx, (double)h.jy, (double)h.lim_x,
                     churn ? "OK" : "FAIL", why);
            mgpu::diag::info(l);
        }
        if (best_h != 0ull)
        {
            g_cam_win_handle.store(best_h, std::memory_order_relaxed);
            g_cam_win_off.store(best_off, std::memory_order_relaxed);
            g_cam_win_row.store(best_row, std::memory_order_relaxed);
            hits = 1u;
        }
        if (shown == 0)
        {
            snprintf(l, sizeof l, "[MGPU][R253][CAM] f=%llu: nothing analysed (a candidate needs size 64..2048, "
                     ">=30 frames written, and a write within the last 2 frames).%s",
                     f, g_cam_pin >= 0 ? " MvecCamCb pinned an index that did not qualify." : "");
            mgpu::diag::info(l);
        }
        else
        {
            snprintf(l, sizeof l, "[MGPU][R253][CAM] f=%llu: %u candidate(s) analysed, %u named camera.",
                     f, shown, hits);
            mgpu::diag::info(l);
        }
    }
}

// [CAM-PUB 2026-12-11] THE CAMERA, EVERY FRAME, OUT OF THE BLOCK THE ANALYSIS NAMED.
//
// WHY IT EXISTS. [R253][CAM] names the camera once per 300 frames and publishes NOTHING: on Sekiro
// the bridge has been handing the frame generator `view=identity(no-camera) proj=identity(no-camera)`
// while a camera block sat identified in the same process ([R253][CAM] #0 size=240 quad=OK@0
// proj=OK@7/row VERDICT=camera). The feed says what that costs: gpu1_context's own note is that
// the provider LINEARISES DEPTH with this matrix.
//
// WHAT IT PUBLISHES: the title's own view->clip, exactly the 16 floats at the offset the analysis
// found, in the layout the guide requires (row-major; transposed here if the block holds columns).
// lens_ok / basis_ok stay FALSE: this provider states a matrix, not a near/far/fov lens and not a
// view basis - claiming otherwise would make the consumer's derived path run on numbers we did not
// read. Nothing is smoothed, saved or held over: a frame whose block was not written in the last
// two frames publishes nothing (the same freshness rule the analysis uses).
//
// THE CONSUMER ALREADY HAS THE READER: calibrator::read_camera_external() is what gpu1_context's
// XeFG feed falls back to after the DLSS-G channel. No consumer change, no new key.
void publish_camera()
{
    if (!g_cam.load(std::memory_order_relaxed)) return;   // the key that asks for the analysis also gates the publish
    const unsigned long long h = g_cam_win_handle.load(std::memory_order_relaxed);
    if (h == 0ull) return;                                // nothing analysed yet (or no candidate passed)
    const unsigned off = g_cam_win_off.load(std::memory_order_relaxed);
    const bool row = g_cam_win_row.load(std::memory_order_relaxed) != 0u;
    float m[16];
    {
        std::lock_guard<std::mutex> lk(g_cs);
        cb_entry *e = cb_find(h, nullptr, false);
        if (e == nullptr) return;
        if (e->last_frame + 2ull < g_frame) return;       // stale block: not this frame's camera
        if (off + 16u > e->tail_n / 4u) return;           // the block shrank under us
        memcpy(m, (const float *)e->tail + off, sizeof m);
    }
    for (unsigned i = 0; i < 16u; ++i)                    // a NaN/inf matrix is worse than no camera
        if (!(m[i] == m[i]) || m[i] > 1.0e30f || m[i] < -1.0e30f) return;
    mgpu::calibrator::cam c{};
    if (row) memcpy(c.view_to_clip, m, sizeof c.view_to_clip);
    else for (unsigned r = 0; r < 4u; ++r) for (unsigned k = 0; k < 4u; ++k) c.view_to_clip[r * 4u + k] = m[k * 4u + r];
    c.lens_ok = false; c.basis_ok = false; c.w2v_ok = false;
    c.v2c_ok = true;
    c.src = 2u;                                           // 2 = a pass's constant buffer (this provider)
    if (!mgpu::calibrator::publish_camera_external(c)) return;
    static bool said = false;
    if (!said)
    {
        said = true;
        char l[520];
        snprintf(l, sizeof l,
                 "[MGPU][R139r] CAMERA PUBLISHED: cb 0x%016llX, projection at float %u (%s) - view->clip handed to the "
                 "FG feed as the title states it (row-major), lens/basis left false. Published every frame the block "
                 "was written in the last two. Consumer: calibrator::read_camera_external -> [XFG][HO] feed "
                 "view/proj. If that line still reads identity(no-camera), read_camera() is winning the channel "
                 "or the update is being rejected - check the [XFG][HO] feed line, not this one.",
                 h, off, row ? "row-major" : "column-major, transposed here");
        mgpu::diag::info(l);
    }
}

void init(unsigned screen_w, unsigned screen_h)
{
    if (g_on.load()) { g_w = screen_w; g_h = screen_h; return; }
    const bool census = (mgpu::gpu1::ui_ini_read("MVecCensus", 0) == 1);
    const bool tap    = (mgpu::gpu1::ui_ini_read("MVecTap", 0) == 1);   // R254
    // P1a: the camera analysis needs the buffer census (map/unmap/update_buffer), so the
    // key that asks for it also turns those events on. MVecCensus=1 already implies it -
    // an instrument that reports the camera only when another key is also set is a trap.
    const bool cam    = (mgpu::gpu1::ui_ini_read("MvecCamProbe", 0) == 1) || census;
    const bool cam_test = (mgpu::gpu1::ui_ini_read("CamCbTest", 0) == 1);
    const int  cam_pin  = mgpu::gpu1::ui_ini_read("MvecCamCb", -1);
    g_cam.store(cam);
    g_cam_test.store(cam_test);
    g_cam_pin = cam_pin;
    // R278d: the lean tracking (resource create/destroy, render-target binds)
    // is on for EVERY D3D11 chain, so the first-launch learning can switch the
    // tap on live at arm (tap_enable_live) without registering an event from
    // a render thread (the D2.0 rule). Cost when nothing is on: one handler per
    // RT bind with an atomic, and nothing else - SK-30 measured the tap path
    // at the baseline. The reports and camera dumps stay behind MVecCensus=1.
    g_report.store(census);
    g_tap.store(tap);
    g_w = screen_w; g_h = screen_h;
    if (tap)
        mgpu::diag::info("[MGPU][R254] MVEC TAP ON (MVecTap=1): the game's own two-channel velocity target, found by the "
                         "census, is handed to the producer every frame it is bound. Rung 1 of the no-contract vector "
                         "ladder (DX11_CONTRACT_LEDGER.md section 13). MVec=3 in mgpu.ini is what makes the stream use it.");
    if (!census && !cam) { g_on.store(true); goto reg; }
    {
        char l[300];
        snprintf(l, sizeof l, "[MGPU][R253] MVEC CENSUS ON (MVecCensus=%d, MvecCamProbe=%d): observe-only. Watching two-channel "
                              "screen-sized render targets (tap candidates) and CPU-written buffers (camera candidates) on the "
                              "%ux%u D3D11 chain. Report every 300 game frames; R259c camera dumps: three consecutive frames "
                              "every 300 from 900; P1a camera self-checks ([R253][CAM]) every 300 from 300.",
                 census ? 1 : 0, cam ? 1 : 0, screen_w, screen_h);
        mgpu::diag::info(l);
    }
    // [RT-TABLE 2026-12-11] Say that the unfiltered table is armed, and say what it cannot see, at
    // the point where it is armed - not only in the source. A gate whose absence looks like "the
    // title has no such resource" has to announce itself.
    if (g_report.load())
    {
        char l[460];
        snprintf(l, sizeof l, "[MGPU][R253][RT] FULL TABLE ON (MVecCensus=1): every texture_2d with render-target, "
                              "unordered-access or depth-stencil usage, formats unfiltered, up to %u lines per session. "
                              "A resource is listed once it has been BOUND in >=30 frames (with its real counts, "
                              "window= is the last 300 frames), or after 1500 frames unbound as NEVER-BOUND; one update "
                              "line if such a row is used later. Read-only. A texture created before this instrument "
                              "started is listed only if it is later bound (`created=unseen`). UAV writes are not countable "
                              "here (no bind event in this ReShade version): the table shows `views=uav` + `rtv_binds=0`, "
                              "which is the signature, not a write count.",
                 ALL_PRINT_CAP);
        mgpu::diag::info(l);
    }
reg:
    reshade::register_event<reshade::addon_event::init_resource>(on_init_resource);
    reshade::register_event<reshade::addon_event::destroy_resource>(on_destroy_resource);
    reshade::register_event<reshade::addon_event::bind_render_targets_and_depth_stencil>(on_bind_rts);
    if (g_report.load())   // the full table's view survey: only with the census, and it no-ops without it
        reshade::register_event<reshade::addon_event::init_resource_view>(on_init_view);
    if (g_report.load() || g_cam.load())
    {
        // The buffer census feeds the camera rung only; the tap does not need it. P1a's
        // self-checks are the other consumer, so MvecCamProbe=1 alone registers these too.
        reshade::register_event<reshade::addon_event::map_buffer_region>(on_map_buffer);
        reshade::register_event<reshade::addon_event::unmap_buffer_region>(on_unmap_buffer);
        reshade::register_event<reshade::addon_event::update_buffer_region>(on_update_buffer);
    }
    g_on.store(true);
}

bool tap_on() { return g_tap.load(); }

// R278d: the first-launch learning turns the tap on for this session.
void tap_enable_live()
{
    if (!g_on.load() || g_tap.load()) return;
    g_tap.store(true);
    mgpu::diag::info("[MGPU][R278d] MVEC TAP ON (first-launch learning, no key): the game's two-channel velocity target, "
                     "found by the lean tracking, is handed to the producer every frame it is bound. The warp test judges it.");
}

unsigned long long tap_candidate(unsigned *w, unsigned *h, unsigned *fmt,
                                 unsigned long long *frames_bound, unsigned long long *frames_total)
{
    if (!g_tap.load()) return 0;
    std::lock_guard<std::mutex> lk(g_cs);
    const rt_entry *best = nullptr;
    for (const auto &e : g_rt)
    {
        // R254b: dllmain advances the frame (note_frame) before asking, so the
        // binds of the frame being finished carry g_frame - 1. Accept that
        // frame; anything older is a target the game stopped writing.
        if (!e.alive || e.last_frame == ~0ull || e.last_frame + 1ull < g_frame) continue;
        if (best == nullptr || e.frames_bound > best->frames_bound) best = &e;
    }
    if (best == nullptr) return 0;
    if (w) *w = best->w; if (h) *h = best->h; if (fmt) *fmt = best->fmt;
    if (frames_bound) *frames_bound = best->frames_bound;
    if (frames_total) *frames_total = (g_frame > best->created_frame) ? (g_frame - best->created_frame) : 0ull;
    return best->handle;
}

bool on() { return g_on.load(); }

// P3: the earliest frame at which ANY two-channel screen-sized target had been created.
// 0 = none yet. The table is append-only while the game runs and entries are never removed
// on destroy (they are marked !alive), so the minimum created_frame is stable once set.
unsigned long long first_candidate_frame()
{
    std::lock_guard<std::mutex> lk(g_cs);
    unsigned long long best = 0ull;
    for (const auto &e : g_rt)
    {
        if (e.created_frame == 0ull) continue;
        if (best == 0ull || e.created_frame < best) best = e.created_frame;
    }
    return best;
}

void note_frame()
{
    if (!g_on.load()) return;
    unsigned long long f;
    {
        std::lock_guard<std::mutex> lk(g_cs);
        f = ++g_frame;
        g_bind_seq = 0;
    }
    if (g_report.load() && (f % 300ull) == 0ull) report(f);
    // P1a: the camera self-checks, on the same cadence but after the report so the two
    // blocks read in order. Cheap: one pass over at most 512 entries that already exist.
    if (g_cam.load() && (f % 300ull) == 0ull) cam_analyze(f);
    // R259c: a triple (f, f+1, f+2) every 300 frames from 900 on, so that
    // whichever 300-frame window holds the camera pan, one triple has it.
    // SK-33: the 900-902 triple fell on a still camera and the run ended
    // before 1800.
    if (g_report.load() && f >= 900ull && (f % 300ull) <= 2ull) camera_dump(f);
}

void shutdown()
{
    if (!g_on.load()) return;
    reshade::unregister_event<reshade::addon_event::init_resource>(on_init_resource);
    reshade::unregister_event<reshade::addon_event::destroy_resource>(on_destroy_resource);
    reshade::unregister_event<reshade::addon_event::bind_render_targets_and_depth_stencil>(on_bind_rts);
    if (g_report.load())
        reshade::unregister_event<reshade::addon_event::init_resource_view>(on_init_view);
    if (g_report.load() || g_cam.load())
    {
        reshade::unregister_event<reshade::addon_event::map_buffer_region>(on_map_buffer);
        reshade::unregister_event<reshade::addon_event::unmap_buffer_region>(on_unmap_buffer);
        reshade::unregister_event<reshade::addon_event::update_buffer_region>(on_update_buffer);
    }
    g_on.store(false);
}
}
