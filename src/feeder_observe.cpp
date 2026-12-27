// MGPU Bridge - [FEEDER 2026-12-27] read-only 1x1 observation for the Feeder guide.
//
// DLSS5_Global and DLSS5_DepthOK are RGBA16F 1x1 textures that the unmodified
// upstream effect already renders.  FeederObserve=1 copies those two texels to
// private staging textures and polls them with Map(DO_NOT_WAIT).  This module
// never writes the guide table, a shader input, reset, owner/epoch, or the
// transport.  Default OFF; the ordinary Feeder path is byte-for-byte unchanged.
#include <windows.h>
#include <d3d11.h>
#include <atomic>
#include <cstdio>
#include <cstdlib>

#include <reshade.hpp>

#include "diag.hpp"
#include "feeder_observe.hpp"
#include "gpu1_context.hpp"

namespace mgpu::feeder::observe
{
namespace
{
constexpr unsigned long long kEvery = 30ull;

std::atomic<int> g_enabled{ -1 };
std::atomic<int> g_fault{ -1 };

bool cfg_on(std::atomic<int> &slot, const char *name)
{
    int v = slot.load(std::memory_order_relaxed);
    if (v < 0)
    {
        // Read the file, not ui_ini_read: its 12-slot arm mirror is for the
        // panel's keys.  New observability switches must not evict one of them.
        // The answer is cached here for the life of the process.
        char word[16] = {};
        mgpu::gpu1::ui_ini_read_word(name, word, sizeof word);
        v = (atoi(word) == 1) ? 1 : 0;
        slot.store(v, std::memory_order_relaxed);
    }
    return v == 1;
}

struct state_t
{
    ID3D11Device *dev = nullptr;
    ID3D11DeviceContext *ctx = nullptr;
    ID3D11Texture2D *stg_global = nullptr;
    ID3D11Texture2D *stg_depth = nullptr;
    bool pending = false;
    unsigned long long sampled = 0ull;
    unsigned long long issued = 0ull;
    unsigned long long read = 0ull;
    unsigned long long read_ok = 0ull;
    unsigned long long busy = 0ull;
    unsigned last_gate = 0u;
    bool header_said = false;
    bool init_failed = false;
    bool map_err_said = false;
    bool invalid_said = false;
    depth_health_state depth_health;
};
state_t s;

void release_staging()
{
    if (s.stg_global != nullptr) { s.stg_global->Release(); s.stg_global = nullptr; }
    if (s.stg_depth != nullptr) { s.stg_depth->Release(); s.stg_depth = nullptr; }
    s.pending = false;
}

bool desc_ok(ID3D11Texture2D *t)
{
    if (t == nullptr) return false;
    D3D11_TEXTURE2D_DESC d{};
    t->GetDesc(&d);
    return d.Width == 1u && d.Height == 1u && d.MipLevels == 1u && d.ArraySize == 1u &&
           d.Format == DXGI_FORMAT_R16G16B16A16_FLOAT && d.SampleDesc.Count == 1u;
}

bool ensure_staging(ID3D11Device *dev, ID3D11DeviceContext *ctx)
{
    if (dev == nullptr || ctx == nullptr) return false;
    if (s.dev == dev && s.ctx == ctx && s.stg_global != nullptr && s.stg_depth != nullptr) return true;
    if (s.init_failed && s.dev == dev && s.ctx == ctx) return false;
    release_staging();
    s.dev = dev;
    s.ctx = ctx;
    s.init_failed = false;
    D3D11_TEXTURE2D_DESC sd{};
    sd.Width = 1u; sd.Height = 1u; sd.MipLevels = 1u; sd.ArraySize = 1u;
    sd.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
    sd.SampleDesc.Count = 1u;
    sd.Usage = D3D11_USAGE_STAGING;
    sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    HRESULT hr = dev->CreateTexture2D(&sd, nullptr, &s.stg_global);
    if (FAILED(hr))
    {
        mgpu::diag::warn("[MGPU][FEEDER][OBS] staging CreateTexture2D(Global) failed; observation disabled for this session. Guide path unchanged.");
        s.init_failed = true;
        return false;
    }
    hr = dev->CreateTexture2D(&sd, nullptr, &s.stg_depth);
    if (FAILED(hr))
    {
        s.stg_global->Release(); s.stg_global = nullptr;
        s.init_failed = true;
        mgpu::diag::warn("[MGPU][FEEDER][OBS] staging CreateTexture2D(DepthOK) failed; observation disabled for this session. Guide path unchanged.");
        return false;
    }
    if (!s.header_said)
    {
        s.header_said = true;
        char l[520];
        snprintf(l, sizeof l,
                 "[MGPU][FEEDER][OBS] read-only ON: DLSS5_Global + DLSS5_DepthOK RGBA16F 1x1, every %llu prepared frames, "
                 "two private staging textures, Map(DO_NOT_WAIT), no CPU wait. No table/reset/guide value is changed. fault=%d.",
                 kEvery, cfg_on(g_fault, "FeederObserveFault") ? 1 : 0);
        mgpu::diag::info(l);
    }
    return true;
}

void gate_note(unsigned why)
{
    if (why == 0u) { s.last_gate = 0u; return; }
    if (why == s.last_gate) return;
    s.last_gate = why;
    char l[420];
    snprintf(l, sizeof l,
             "[MGPU][FEEDER][OBS] sample withheld:%s%s%s%s%s%s - observation only; guide path unchanged.",
             (why & 1u) ? " Global var missing;" : "",
             (why & 2u) ? " Global binding missing;" : "",
             (why & 4u) ? " Global not 1x1 RGBA16F;" : "",
             (why & 8u) ? " DepthOK var missing;" : "",
             (why & 16u) ? " DepthOK binding missing;" : "",
             (why & 32u) ? " DepthOK not 1x1 RGBA16F;" : "");
    mgpu::diag::warn(l);
}

ID3D11Texture2D *resolve_tex(reshade::api::effect_runtime *rt, const char *name, unsigned &why,
                             unsigned miss_var, unsigned miss_bind, unsigned bad_desc)
{
    const reshade::api::effect_texture_variable var = rt->find_texture_variable(nullptr, name);
    if (var.handle == 0) { why |= miss_var; return nullptr; }
    reshade::api::resource_view srv{}, srv_srgb{};
    rt->get_texture_binding(var, &srv, &srv_srgb);
    if (srv.handle == 0 && srv_srgb.handle == 0) { why |= miss_bind; return nullptr; }
    reshade::api::device *dev = rt->get_device();
    const reshade::api::resource res = dev->get_resource_from_view(srv.handle != 0 ? srv : srv_srgb);
    ID3D11Texture2D *tex = reinterpret_cast<ID3D11Texture2D *>(static_cast<uintptr_t>(res.handle));
    if (!desc_ok(tex)) { why |= bad_desc; return nullptr; }
    return tex;
}

void poll_pending(unsigned long long prepared_seq)
{
    if (!s.pending) return;
    D3D11_MAPPED_SUBRESOURCE mg{}, md{};
    HRESULT hg = s.ctx->Map(s.stg_global, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &mg);
    if (hg == DXGI_ERROR_WAS_STILL_DRAWING) { ++s.busy; return; }
    if (FAILED(hg))
    {
        if (!s.map_err_said)
        {
            s.map_err_said = true;
            char l[260];
            snprintf(l, sizeof l, "[MGPU][FEEDER][OBS] Map(Global) failed hr=0x%08lX; sample dropped, observation only.", (unsigned long)hg);
            mgpu::diag::warn(l);
        }
        s.pending = false;
        return;
    }
    HRESULT hd = s.ctx->Map(s.stg_depth, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &md);
    if (hd == DXGI_ERROR_WAS_STILL_DRAWING)
    {
        s.ctx->Unmap(s.stg_global, 0);
        ++s.busy;
        return;
    }
    if (FAILED(hd))
    {
        s.ctx->Unmap(s.stg_global, 0);
        if (!s.map_err_said)
        {
            s.map_err_said = true;
            char l[260];
            snprintf(l, sizeof l, "[MGPU][FEEDER][OBS] Map(DepthOK) failed hr=0x%08lX; sample dropped, observation only.", (unsigned long)hd);
            mgpu::diag::warn(l);
        }
        s.pending = false;
        return;
    }
    row4 g{}, d{};
    const bool decoded = decode_rgba16f_1x1(mg.pData, mg.RowPitch, g) &&
                         decode_rgba16f_1x1(md.pData, md.RowPitch, d);
    s.ctx->Unmap(s.stg_depth, 0);
    s.ctx->Unmap(s.stg_global, 0);
    s.pending = false;
    ++s.read;
    if (!decoded)
    {
        mgpu::diag::warn("[MGPU][FEEDER][OBS] decoded=false reason=null_map; observation only.");
        return;
    }
    const bool fault = cfg_on(g_fault, "FeederObserveFault");
    if (fault) d.v[0] = 999.0f;   // deliberate invalid DepthOK.x; never reaches a guide or consumer
    const verdict v = check(g, d);
    const unsigned long long age = (prepared_seq >= s.sampled) ? (prepared_seq - s.sampled) : 0ull;
    if (v.global_ok && v.depth_ok) ++s.read_ok;
    char l[720];
    snprintf(l, sizeof l,
             "[MGPU][FEEDER][OBS] sampled=%llu age=%llu | Global x=%.5f y=%.2f z=%.5f w=%.4f | "
             "DepthOK good=%.2f consistency=%.5f range=%.6f samples=%.2f | global_ok=%d depth_ok=%d usable=%d reason=%s | "
             "issued=%llu read=%llu ok=%llu busy=%llu fault=%d. Read-only.",
             s.sampled, age, g.v[0], g.v[1], g.v[2], g.v[3],
             d.v[0], d.v[1], d.v[2], d.v[3],
             v.global_ok ? 1 : 0, v.depth_ok ? 1 : 0, v.depth_usable ? 1 : 0, v.reason,
             s.issued, s.read, s.read_ok, s.busy, fault ? 1 : 0);
    if (v.global_ok && v.depth_ok)
    {
        // Keep the raw per-sample line unchanged; make a health *transition*
        // visible on its own line.  Startup warming (all unusable before the
        // first good sample) is not a "drop".  Observation only: no reset,
        // no gate, no change to what NR/XeFG receive.
        const unsigned long long prev_bad_streak = s.depth_health.bad_streak;
        const depth_health_event he = note_depth_usable(s.depth_health, v.depth_usable);
        if (he == depth_health_event::recovered)
        {
            char hl[300];
            snprintf(hl, sizeof hl,
                     "[MGPU][FEEDER][OBS] DepthOK health recovered: usable=1 at sampled=%llu after %llu unusable samples; bad_total=%llu episodes=%llu. Observation only.",
                     s.sampled, prev_bad_streak, s.depth_health.bad_total, s.depth_health.episodes);
            mgpu::diag::info(hl);
        }
        else if (he == depth_health_event::dropped)
        {
            char hl[350];
            snprintf(hl, sizeof hl,
                     "[MGPU][FEEDER][OBS] DepthOK health dropped: usable=0 at sampled=%llu good=%.2f consistency=%.5f range=%.6f; bad_episode=%llu. Observation only; no reset/gate applied.",
                     s.sampled, d.v[0], d.v[1], d.v[2], s.depth_health.episodes);
            mgpu::diag::warn(hl);
        }
        s.invalid_said = false;
        mgpu::diag::info(l);
    }
    else
    {
        // A new kind of bad sample is visible at WARN, not only buried in INFO.
        if (!s.invalid_said) { s.invalid_said = true; mgpu::diag::warn(l); }
        else mgpu::diag::info(l);
    }
}
}   // namespace

void on_frame(void *effect_runtime, unsigned long long prepared_seq)
{
    if (!cfg_on(g_enabled, "FeederObserve")) return;
    if (effect_runtime == nullptr) return;
    auto *rt = static_cast<reshade::api::effect_runtime *>(effect_runtime);
    reshade::api::device *rdev = rt->get_device();
    reshade::api::command_queue *q = rt->get_command_queue();
    if (rdev == nullptr || rdev->get_api() != reshade::api::device_api::d3d11 || q == nullptr) return;
    ID3D11Device *dev = reinterpret_cast<ID3D11Device *>(static_cast<uintptr_t>(rdev->get_native()));
    ID3D11DeviceContext *ctx = reinterpret_cast<ID3D11DeviceContext *>(static_cast<uintptr_t>(q->get_native()));
    if (!ensure_staging(dev, ctx)) return;

    poll_pending(prepared_seq);
    if (s.pending || (prepared_seq % kEvery) != 0ull) return;

    unsigned why = 0u;
    ID3D11Texture2D *gtex = resolve_tex(rt, "DLSS5_Global", why, 1u, 2u, 4u);
    ID3D11Texture2D *dtex = resolve_tex(rt, "DLSS5_DepthOK", why, 8u, 16u, 32u);
    if (why != 0u || gtex == nullptr || dtex == nullptr) { gate_note(why); return; }
    gate_note(0u);

    ctx->CopySubresourceRegion(s.stg_global, 0, 0, 0, 0, gtex, 0, nullptr);
    ctx->CopySubresourceRegion(s.stg_depth, 0, 0, 0, 0, dtex, 0, nullptr);
    s.sampled = prepared_seq;
    s.pending = true;
    ++s.issued;
}
}   // namespace mgpu::feeder::observe
