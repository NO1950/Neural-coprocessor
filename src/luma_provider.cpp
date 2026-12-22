// luma_provider.cpp - [LUMA-PUB 2026-12-12] STEP 1: IDENTIFICATION, READ-ONLY.
//
// WHY THIS FILE EXISTS, IN THE PROJECT'S OWN TERMS. The task is to make the LUMA framework's
// approach a PUBLISHER for DX11 titles: identify the game's own depth and velocity resources
// by the shader that writes them, then state them in the one calibrator::table through
// publish_external() - exactly as NGX(1), FFX(2), FSR2 pass-hash(3), legacy FSR2(4) and the
// RE Scene layer(5) do. The transport and the consumers are not touched.
//
// The census tap (src=6) never did that half: it GUESSES a two-channel, screen-sized target
// by how often it is bound, then copies it every frame. That is why it needed a per-title
// constant (-20), a decode pass and a frames-bound heuristic - all symptoms of an identifier
// that is not identifying. This file is the identifier: Luma reads the shader.
//
// WHAT THIS COMMIT DOES: registers ReShade's read events, hashes every pixel/compute shader's
// bytecode the moment ReShade reports it, remembers which shader is bound at each draw or
// dispatch, and prints - once per (shader, target) pair, plus a top list - what that shader
// writes: the render target and the depth target with handle, size and format. It reads; it
// returns false from every draw event so no frame is changed; it creates and binds nothing.
//
// KEY: LumaId=1. Absent or 0: one ini read, no events registered (byte-identical to a build
// without this file).
//
// HOW TO READ IT:
//   [MGPU][LUMA] new stage=ps crc=0x........ size=N hdr=0x........ | rt=0x... WxH fmt=F |
//                dsv=0x... WxH fmt=F
//       First sighting of a (shader, target) pair. On a Luma title the motion-vectors pass is
//       the PS that writes an R16G16 target; the depth-writing pass is the one whose DSV is
//       there while the colour target does not change.
//   [MGPU][LUMA] top: the pairs by draw count, every 4096 draws. If the R16G16 target's pair
//       is here with a big count, that IS the pass to publish, by hash rather than by shape.
//
// NEXT COMMIT (not here): when that pair is named, take the DSV/RTV handles observed at THAT
// draw and publish table{depth,mvec,...} with publish_external(t, 7u), evidence=2 (a per-title
// profile fact, not a runtime fallback). The tap then yields: one writer per fact.

#include "luma_provider.hpp"
#include "diag.hpp"
#include "gpu1_context.hpp"   // ui_ini_read

#include <reshade.hpp>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace mgpu::luma
{
namespace
{
    std::atomic<bool> g_on{false};
    bool g_inited = false;
    std::mutex g_cs;

    // ---- crc32 over the shader bytecode (the identity Luma names shaders by) ----
    unsigned g_crc[256];
    bool g_crc_ready = false;
    void crc_init()
    {
        for (unsigned i = 0; i < 256u; ++i)
        {
            unsigned c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            g_crc[i] = c;
        }
        g_crc_ready = true;
    }
    unsigned crc32(const void *p, size_t n)
    {
        if (!g_crc_ready) crc_init();
        const unsigned char *b = static_cast<const unsigned char *>(p);
        unsigned c = 0xFFFFFFFFu;
        for (size_t i = 0; i < n; ++i) c = g_crc[(c ^ b[i]) & 0xFFu] ^ (c >> 8);
        return c ^ 0xFFFFFFFFu;
    }

    // ---- what ReShade told us about a shader object ----
    struct pipe_info
    {
        unsigned crc = 0;
        unsigned size = 0;
        unsigned stage = 0;     // 1 pixel, 2 compute
        unsigned hdr = 0;       // first 4 bytes of the bytecode (shader model token)
    };
    std::unordered_map<unsigned long long, pipe_info> g_pipes;

    // ---- what is bound on a command list right now ----
    struct cl_state
    {
        unsigned long long ps = 0, cs = 0;
        unsigned long long rt = 0;  unsigned rt_fmt = 0, rt_w = 0, rt_h = 0;
        unsigned long long dsv = 0; unsigned dsv_fmt = 0, dsv_w = 0, dsv_h = 0;
        bool rt_seen = false, dsv_seen = false;
    };
    std::unordered_map<unsigned long long, cl_state> g_cls;

    // ---- (shader, target) pairs: what a shader writes ----
    // [PER-HANDLE] keyed by the TARGET handle as well, so a double-buffered pair (two textures
    // with the same format/size written on alternate frames) shows up as TWO rows. Without the
    // handle in the key the first sighting hides the second buffer and the tap's alternation
    // looks like one target - which is exactly the question this step has to answer.
    const size_t COMBO_CAP = 512;
    struct combo
    {
        unsigned crc = 0, size = 0, stage = 0, hdr = 0;
        unsigned long long rt_handle = 0;
        unsigned rt_fmt = 0, rt_w = 0, rt_h = 0;
        unsigned dsv_fmt = 0, dsv_w = 0, dsv_h = 0;
        unsigned long long count = 0;
        bool logged = false;
    };
    std::vector<combo> g_combos;
    unsigned long long g_draws = 0;          // draws/dispatches with a known shader
    unsigned long long g_unknown = 0;        // draws whose shader bytecode we never saw
    unsigned g_new_logged = 0;
    const unsigned NEW_LOG_CAP = 200;

    combo *combo_find(unsigned crc, unsigned stage, unsigned long long rt_handle,
                      unsigned rt_fmt, unsigned rt_w, unsigned rt_h)
    {
        for (auto &c : g_combos)
            if (c.crc == crc && c.stage == stage && c.rt_handle == rt_handle &&
                c.rt_fmt == rt_fmt && c.rt_w == rt_w && c.rt_h == rt_h)
                return &c;
        return nullptr;
    }

    void note_pipeline(reshade::api::pipeline pipe, unsigned crc, unsigned size, unsigned stage, unsigned hdr)
    {
        std::lock_guard<std::mutex> lk(g_cs);
        pipe_info &p = g_pipes[pipe.handle];
        p.crc = crc; p.size = size; p.stage = stage; p.hdr = hdr;
    }

    void on_init_pipeline(reshade::api::device *, reshade::api::pipeline_layout, uint32_t count,
                          const reshade::api::pipeline_subobject *subs, reshade::api::pipeline pipe)
    {
        if (!g_on.load() || subs == nullptr || pipe.handle == 0) return;
        for (uint32_t i = 0; i < count; ++i)
        {
            const auto type = subs[i].type;
            const bool ps = (type == reshade::api::pipeline_subobject_type::pixel_shader);
            const bool cs = (type == reshade::api::pipeline_subobject_type::compute_shader);
            if (!ps && !cs) continue;
            const auto *sd = static_cast<const reshade::api::shader_desc *>(subs[i].data);
            if (sd == nullptr || sd->code == nullptr || sd->code_size == 0) continue;
            unsigned hdr = 0;
            std::memcpy(&hdr, sd->code, (sd->code_size >= 4u) ? 4u : sd->code_size);
            note_pipeline(pipe, crc32(sd->code, sd->code_size), (unsigned)sd->code_size,
                          ps ? 1u : 2u, hdr);
        }
    }

    void on_bind_pipeline(reshade::api::command_list *cmd, reshade::api::pipeline_stage stages, reshade::api::pipeline pipe)
    {
        if (!g_on.load() || cmd == nullptr) return;
        const unsigned st = (unsigned)stages;
        const bool ps = (st & (unsigned)reshade::api::pipeline_stage::pixel_shader) != 0u;
        const bool cs = (st & (unsigned)reshade::api::pipeline_stage::compute_shader) != 0u;
        if (!ps && !cs) return;
        std::lock_guard<std::mutex> lk(g_cs);
        cl_state &s = g_cls[cmd->get_native()];
        if (ps) s.ps = pipe.handle;
        if (cs) s.cs = pipe.handle;
    }

    void on_bind_rts(reshade::api::command_list *cmd, uint32_t count, const reshade::api::resource_view *rtvs,
                     reshade::api::resource_view dsv)
    {
        if (!g_on.load() || cmd == nullptr) return;
        reshade::api::device *dev = cmd->get_device();
        if (dev == nullptr) return;
        std::lock_guard<std::mutex> lk(g_cs);
        cl_state &s = g_cls[cmd->get_native()];
        s.rt = 0; s.rt_fmt = s.rt_w = s.rt_h = 0; s.rt_seen = false;
        if (count != 0 && rtvs != nullptr && rtvs[0].handle != 0)
        {
            const reshade::api::resource r = dev->get_resource_from_view(rtvs[0]);
            if (r.handle != 0)
            {
                const reshade::api::resource_desc d = dev->get_resource_desc(r);
                if (d.type == reshade::api::resource_type::texture_2d)
                {
                    s.rt = r.handle; s.rt_fmt = (unsigned)d.texture.format;
                    s.rt_w = d.texture.width; s.rt_h = d.texture.height; s.rt_seen = true;
                }
            }
        }
        s.dsv = 0; s.dsv_fmt = s.dsv_w = s.dsv_h = 0; s.dsv_seen = false;
        if (dsv.handle != 0)
        {
            const reshade::api::resource r = dev->get_resource_from_view(dsv);
            if (r.handle != 0)
            {
                const reshade::api::resource_desc d = dev->get_resource_desc(r);
                if (d.type == reshade::api::resource_type::texture_2d)
                {
                    s.dsv = r.handle; s.dsv_fmt = (unsigned)d.texture.format;
                    s.dsv_w = d.texture.width; s.dsv_h = d.texture.height; s.dsv_seen = true;
                }
            }
        }
    }

    // One draw or dispatch. Builds the log line under the lock, writes it outside.
    void note_draw(reshade::api::command_list *cmd, bool compute)
    {
        if (!g_on.load() || cmd == nullptr) return;
        char line[460] = {};
        char top[900] = {};
        {
            std::lock_guard<std::mutex> lk(g_cs);
            auto cit = g_cls.find(cmd->get_native());
            if (cit == g_cls.end()) return;
            const cl_state &s = cit->second;
            const unsigned long long pipe = compute ? s.cs : s.ps;
            if (pipe == 0) { ++g_unknown; return; }
            auto pit = g_pipes.find(pipe);
            if (pit == g_pipes.end()) { ++g_unknown; return; }
            const pipe_info p = pit->second;

            ++g_draws;
            combo *c = combo_find(p.crc, p.stage, s.rt, s.rt_fmt, s.rt_w, s.rt_h);
            if (c == nullptr)
            {
                if (g_combos.size() >= COMBO_CAP) { ++g_unknown; return; }
                combo n{};
                n.crc = p.crc; n.size = p.size; n.stage = p.stage; n.hdr = p.hdr;
                n.rt_handle = s.rt;
                n.rt_fmt = s.rt_fmt; n.rt_w = s.rt_w; n.rt_h = s.rt_h;
                n.dsv_fmt = s.dsv_fmt; n.dsv_w = s.dsv_w; n.dsv_h = s.dsv_h;
                g_combos.push_back(n);
                c = &g_combos.back();
            }
            ++c->count;
            if (!c->logged && g_new_logged < NEW_LOG_CAP)
            {
                c->logged = true;
                ++g_new_logged;
                if (s.rt_seen)
                    snprintf(line, sizeof line,
                             "[MGPU][LUMA] new stage=%s crc=0x%08X size=%u hdr=0x%08X | rt=0x%016llX %ux%u fmt=%u | dsv=%s",
                             compute ? "cs" : "ps", p.crc, p.size, p.hdr, s.rt, s.rt_w, s.rt_h, s.rt_fmt,
                             s.dsv_seen ? "present" : "none");
                else
                    snprintf(line, sizeof line,
                             "[MGPU][LUMA] new stage=%s crc=0x%08X size=%u hdr=0x%08X | rt=none | dsv=%s",
                             compute ? "cs" : "ps", p.crc, p.size, p.hdr, s.dsv_seen ? "present" : "none");
                if (s.dsv_seen)
                {
                    const size_t used = strlen(line);
                    snprintf(line + used, sizeof line - used, " 0x%016llX %ux%u fmt=%u",
                             s.dsv, s.dsv_w, s.dsv_h, s.dsv_fmt);
                }
            }
            if ((g_draws % 4096ull) == 0ull)
            {
                // top by count: sorted insert over a local copy, so the map is not touched while sorting
                struct row { unsigned crc; unsigned long long n; } top4[4] = {};
                for (const auto &x : g_combos)
                {
                    for (int k = 0; k < 4; ++k)
                    {
                        if (x.count > top4[k].n)
                        {
                            for (int j = 3; j > k; --j) top4[j] = top4[j - 1];
                            top4[k] = { x.crc, x.count };
                            break;
                        }
                    }
                }
                snprintf(top, sizeof top,
                         "[MGPU][LUMA] top at %llu draw(s): %zu pair(s), unknown-shader draws=%llu | crc0=0x%08X x%llu | "
                         "crc1=0x%08X x%llu | crc2=0x%08X x%llu | crc3=0x%08X x%llu",
                         g_draws, g_combos.size(), g_unknown, top4[0].crc, top4[0].n, top4[1].crc, top4[1].n,
                         top4[2].crc, top4[2].n, top4[3].crc, top4[3].n);
            }
        }
        if (line[0] != 0) mgpu::diag::info(line);
        if (top[0] != 0) mgpu::diag::info(top);
    }

    bool on_draw(reshade::api::command_list *cmd, uint32_t, uint32_t, uint32_t, uint32_t)
    {
        note_draw(cmd, false);
        return false;   // never override the draw
    }
    bool on_draw_indexed(reshade::api::command_list *cmd, uint32_t, uint32_t, uint32_t, int32_t, uint32_t)
    {
        note_draw(cmd, false);
        return false;
    }
    bool on_dispatch(reshade::api::command_list *cmd, uint32_t, uint32_t, uint32_t)
    {
        note_draw(cmd, true);
        return false;
    }
}   // namespace

void init()
{
    if (g_inited) return;
    g_inited = true;
    if (mgpu::gpu1::ui_ini_read("LumaId", 0) != 1) return;
    g_on.store(true);
    mgpu::diag::info("[MGPU][LUMA] LumaId=1: IDENTIFICATION ONLY (read-only). Every pixel/compute shader's bytecode "
                     "is hashed (crc32) and every draw/dispatch prints the first sighting of (shader -> render target / "
                     "depth target handles, sizes, formats), plus a top list every 4096 draws. Nothing is published, "
                     "created or bound in this build; a frame cannot be changed by it. This is the identify half of the "
                     "publisher that replaces the shape-guessing tap (src=6).");
    reshade::register_event<reshade::addon_event::init_pipeline>(on_init_pipeline);
    reshade::register_event<reshade::addon_event::bind_pipeline>(on_bind_pipeline);
    reshade::register_event<reshade::addon_event::bind_render_targets_and_depth_stencil>(on_bind_rts);
    reshade::register_event<reshade::addon_event::draw>(on_draw);
    reshade::register_event<reshade::addon_event::draw_indexed>(on_draw_indexed);
    reshade::register_event<reshade::addon_event::dispatch>(on_dispatch);
}

void shutdown()
{
    if (!g_on.load()) return;
    reshade::unregister_event<reshade::addon_event::init_pipeline>(on_init_pipeline);
    reshade::unregister_event<reshade::addon_event::bind_pipeline>(on_bind_pipeline);
    reshade::unregister_event<reshade::addon_event::bind_render_targets_and_depth_stencil>(on_bind_rts);
    reshade::unregister_event<reshade::addon_event::draw>(on_draw);
    reshade::unregister_event<reshade::addon_event::draw_indexed>(on_draw_indexed);
    reshade::unregister_event<reshade::addon_event::dispatch>(on_dispatch);
    g_on.store(false);
}

bool on() { return g_on.load(); }
}
