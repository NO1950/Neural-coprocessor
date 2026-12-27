// MGPU Bridge - declared-source compatibility and the optional R315 barrier/tail
// delivery, shared by the current native and Feeder routes.
//
//  - set_mvec_override()/mvec_source(): the contract/declared vector handle
//    from R103, FFX, FSR2 or the native table. There is no ranking or candidate
//    lookup.
//  - R315 barrier/tail delivery matches ONLY that published/declared handle,
//    and only when the config sets MVecBarrierSource=1/2 and a transport hook
//    was installed.
//  - depth_source(): the ReShade depth texture exposed by the current
//    depth-tap shader where a preset still uses it; Feeder supplies depth
//    directly.
//  - config readers consumed by current providers (JitterComp, MvecFromEval,
//    SFPath, MVecBarrierSource).
//
// The only registered event is on_barrier, gated by MVecBarrierSource=1/2.

#include <windows.h>
#include <d3d12.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include <reshade.hpp>

#include "diag.hpp"
#include "mgpu_ini_parser.hpp"
#include "probe.hpp"
#include "t119_keys.hpp"

namespace mgpu
{
namespace probe
{
namespace
{

using mvec_hook_fn = void (*)(void *, unsigned long long);

std::atomic<int> g_jitter{0};
std::atomic<int> g_evalcopy{0};
std::atomic<int> g_sfpath{-2};
std::atomic<int> g_r315{0};

std::atomic<bool> g_r315_transition{true};
std::atomic<unsigned long long> g_g_mvec_src{0};
std::atomic<unsigned long long> g_r315_fires{0};
std::atomic<unsigned long long> g_r315_tail_copies{0};
std::atomic<unsigned long long> g_frames{0};
std::atomic<unsigned long long> g_mvec_last_frame{~0ull};
std::atomic<unsigned long long> g_tap_res{0};

mvec_hook_fn g_mvec_hook = nullptr;
bool g_bar_registered = false;

const wchar_t *ini_path()
{
    static wchar_t path[1024];
    static bool done = false;
    if (done) return path;
    done = true;
    path[0] = L'\0';

    HMODULE h = nullptr;
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                           GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(&ini_path), &h) != FALSE && h != nullptr)
    {
        wchar_t mod[1024];
        const DWORD got = GetModuleFileNameW(h, mod, 1024);
        if (got > 0 && got < 1024)
        {
            size_t cut = 0;
            for (size_t i = 0; mod[i] != L'\0'; ++i)
                if (mod[i] == L'\\' || mod[i] == L'/') cut = i + 1;
            if (cut > 0 && cut + 10 < 1024)
            {
                for (size_t i = 0; i < cut; ++i) path[i] = mod[i];
                const wchar_t *nm = L"mgpu.ini";
                size_t j = cut;
                for (size_t i = 0; nm[i] != L'\0'; ++i) path[j++] = nm[i];
                path[j] = L'\0';
            }
        }
    }
    return path;
}

bool slurp(char *buf, size_t cap)
{
    const wchar_t *p = ini_path();
    FILE *fp = nullptr;
    if (p[0] != L'\0') fp = _wfopen(p, L"rb");
    if (fp == nullptr) fp = fopen("mgpu.ini", "rb");
    if (fp == nullptr) return false;

    const size_t got = fread(buf, 1, cap - 1, fp);
    fclose(fp);
    buf[got] = '\0';
    return mgpu::config::validate(buf, got) == mgpu::config::validation::ok;
}

void fire_mvec_hook(reshade::api::command_list *cl, unsigned long long res,
                    reshade::api::resource_usage state)
{
    const unsigned long long want = g_g_mvec_src.load(std::memory_order_relaxed);
    if (g_mvec_hook == nullptr || want == 0 || res != want || cl == nullptr) return;

    const unsigned long long fr = g_frames.load(std::memory_order_relaxed);
    if (g_mvec_last_frame.exchange(fr, std::memory_order_relaxed) == fr) return;

    const reshade::api::resource r = { want };
    cl->barrier(r, state, reshade::api::resource_usage::copy_source);
    g_mvec_hook(reinterpret_cast<void *>(cl->get_native()), want);
    cl->barrier(r, reshade::api::resource_usage::copy_source, state);
}

// R315 only: the old generic candidate-matching half of this handler is gone.
// This matches the published/declared source (g_g_mvec_src) exclusively, for
// native titles that set MVecBarrierSource=1/2.
void on_barrier(reshade::api::command_list *cl, uint32_t count,
                const reshade::api::resource *res,
                const reshade::api::resource_usage *old_states,
                const reshade::api::resource_usage *new_states)
{
    if (cl == nullptr || res == nullptr || old_states == nullptr || new_states == nullptr ||
        count == 0 || g_r315.load(std::memory_order_relaxed) == 0 ||
        !g_r315_transition.load(std::memory_order_relaxed))
        return;

    const unsigned long long want = g_g_mvec_src.load(std::memory_order_relaxed);
    if (want == 0ull) return;

    using ru = reshade::api::resource_usage;
    const unsigned sr = static_cast<unsigned>(ru::shader_resource);
    for (uint32_t k = 0; k < count; ++k)
    {
        if (res[k].handle != want) continue;
        const bool from_write = (old_states[k] == ru::unordered_access) ||
                                (old_states[k] == ru::render_target);
        if (!from_write || (static_cast<unsigned>(new_states[k]) & sr) == 0u) continue;
        g_r315_fires.fetch_add(1, std::memory_order_relaxed);
        fire_mvec_hook(cl, res[k].handle, new_states[k]);
        break;
    }
}

void set_barrier_hook(bool on)
{
    if (on == g_bar_registered) return;
    if (on) reshade::register_event<reshade::addon_event::barrier>(on_barrier);
    else    reshade::unregister_event<reshade::addon_event::barrier>(on_barrier);
    g_bar_registered = on;
}

} // namespace

void note_frame()
{
    g_frames.fetch_add(1ull, std::memory_order_relaxed);
}

void note_effects(void *effect_runtime_ptr, void *)
{
    reshade::api::effect_runtime *rt =
        static_cast<reshade::api::effect_runtime *>(effect_runtime_ptr);
    if (rt == nullptr) return;

    static reshade::api::effect_texture_variable tap_var{};
    if (tap_var.handle == 0)
        tap_var = rt->find_texture_variable(nullptr, "MGPU_DepthOutTex");

    unsigned long long h = 0ull;
    if (tap_var.handle != 0)
    {
        reshade::api::resource_view srv = {}, srgb = {};
        rt->get_texture_binding(tap_var, &srv, &srgb);
        if (srv.handle != 0)
        {
            if (reshade::api::device *dv = rt->get_device())
                h = dv->get_resource_from_view(srv).handle;
        }
    }
    if (h == 0ull) tap_var = reshade::api::effect_texture_variable{};
    g_tap_res.store(h, std::memory_order_relaxed);
}

unsigned long long depth_source() { return g_tap_res.load(std::memory_order_relaxed); }

void set_mvec_override(unsigned long long handle)
{
    if (handle != 0ull) g_g_mvec_src.store(handle, std::memory_order_relaxed);
}
void clear_mvec_override() { g_g_mvec_src.store(0ull, std::memory_order_relaxed); }
unsigned long long mvec_source() { return g_g_mvec_src.load(std::memory_order_relaxed); }

int mvec_barrier_source() { return g_r315.load(std::memory_order_relaxed); }
unsigned long long mvec_barrier_source_fires() { return g_r315_fires.load(std::memory_order_relaxed); }
void r315_set_transition(bool on) { g_r315_transition.store(on, std::memory_order_relaxed); }
unsigned long long r315_tail_copies() { return g_r315_tail_copies.load(std::memory_order_relaxed); }

void r315_tail_copy(void *command_list_ptr)
{
    reshade::api::command_list *cl = static_cast<reshade::api::command_list *>(command_list_ptr);
    const unsigned long long want = g_g_mvec_src.load(std::memory_order_relaxed);
    if (cl == nullptr || want == 0ull || g_mvec_hook == nullptr) return;
    const reshade::api::resource r = { want };
    cl->barrier(r, reshade::api::resource_usage::shader_resource,
                   reshade::api::resource_usage::copy_source);
    g_mvec_hook(reinterpret_cast<void *>(cl->get_native()), want);
    cl->barrier(r, reshade::api::resource_usage::copy_source,
                   reshade::api::resource_usage::shader_resource);
    g_r315_tail_copies.fetch_add(1, std::memory_order_relaxed);
}

void set_mvec_hook(void (*fn)(void *, unsigned long long)) { g_mvec_hook = fn; }

int jitter_mode() { return g_jitter.load(std::memory_order_relaxed); }
int eval_copy_mode() { return g_evalcopy.load(std::memory_order_relaxed); }
int sf_path_mode() { return g_sfpath.load(std::memory_order_relaxed); }

void init()
{
    static char buf[mgpu::config::MAX_BYTES + 1];
    if (!slurp(buf, sizeof buf))
    {
        static bool said = false;
        if (!said)
        {
            said = true;
            mgpu::diag::info("[MGPU][PROBE] mgpu.ini read FAILED; keeping native-provider defaults.");
        }
        return;
    }

    mgpu::t119::load(buf, strlen(buf));   // MVecContract/SLTags/... shared key block

    {
        const char *fk = mgpu::config::find(buf, strlen(buf), "SFPath");
        g_sfpath.store((fk == nullptr) ? -2 : ((atoi(fk) == 1) ? 1 : 0), std::memory_order_relaxed);
    }
    {
        const char *jk = mgpu::config::find(buf, strlen(buf), "JitterComp");
        const char *ik = mgpu::config::find(buf, strlen(buf), "InvertJitter");
        int jv = (jk != nullptr && atoi(jk) != 0) ? 1 : 0;
        if (jv != 0 && ik != nullptr && atoi(ik) != 0) jv = -1;
        g_jitter.store(jv, std::memory_order_relaxed);
    }
    {
        const char *ek = mgpu::config::find(buf, strlen(buf), "MvecFromEval");
        const int ev = (ek != nullptr) ? atoi(ek) : 0;
        g_evalcopy.store((ev < 0 || ev > 2) ? 0 : ev, std::memory_order_relaxed);
    }
    {
        const char *bk = mgpu::config::find(buf, strlen(buf), "MVecBarrierSource");
        const int bv = (bk != nullptr) ? atoi(bk) : 0;
        g_r315.store((bv == 1 || bv == 2) ? bv : 0, std::memory_order_relaxed);
    }
    // Native titles still use the declared-source R315 transition route.  Feeder
    // has MVecBarrierSource=0 and never registers this handler.
    set_barrier_hook(g_r315.load(std::memory_order_relaxed) != 0 && g_mvec_hook != nullptr);
}

void shutdown()
{
    set_barrier_hook(false);
}

} // namespace probe
} // namespace mgpu
