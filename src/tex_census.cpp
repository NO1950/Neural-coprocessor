// tex_census.cpp - R279. See tex_census.hpp. An instrument, off by default.
//
// Observe-only: every handler reads what ReShade hands it and writes to this
// file's own table. One mutex, held for table updates only; the report takes
// a copy under the lock and logs outside it.

#include "tex_census.hpp"
#include "diag.hpp"
#include "gpu1_context.hpp"   // ui_ini_read

#include <reshade.hpp>
#include <windows.h>          // R303: GetAsyncKeyState, GetForegroundWindow

#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>

namespace mgpu::tex_census
{
    // [SIEVE-L2 2026-11-26] the sampler's arm step; defined at namespace scope below and used by on_present.
    void sieve_arm_next(unsigned long long f);

namespace
{
    struct entry
    {
        unsigned long long handle = 0;   // 0 = free slot
        unsigned w = 0, h = 0, fmt = 0, usage = 0;
        unsigned long long born = 0, died = 0;      // game frame (died 0 = alive)
        unsigned long long barriers = 0;            // appearances in a barrier
        unsigned long long to_uav = 0;              // transitioned INTO unordered_access
        unsigned long long uav_to_srv = 0;          // unordered_access -> shader_resource
        unsigned long long to_rt = 0;               // transitioned INTO render_target
        unsigned long long rt_to_srv = 0;           // render_target -> shader_resource
        unsigned long long last_frame = 0;          // last frame seen in a barrier
        unsigned last_state = 0;                    // R279b: the state the engine LAST put it in (barrier new_state)
    };

    // R304: 1024, was 256. Far Cry 6's gameplay load had more than 256
    // textures in the band alive at once: 59 were never recorded, and the
    // report could not say whether the velocity buffer was among them.
    // R304b: still a fixed table with the original linear scan - no allocation
    // and no growth on the game's threads (the rule probe.cpp states for its
    // tables). The scan is up to 4x longer than at 256; nothing measures that
    // cost yet, and the hash index R304 first used to avoid it allocated on the
    // game's threads, so it is gone.
    const unsigned MAX = 1024;
    entry g_t[MAX];
    std::mutex g_cs;
    std::atomic<bool> g_on{false};
    void *g_dev = nullptr;               // the game's native device
    unsigned g_w = 0, g_h = 0;           // scene size (the game's back buffer)
    std::atomic<unsigned long long> g_frame{0};
    unsigned g_reported = 0;             // reports made (3 at most)
    // R279c: the peek state the barrier handler needs, defined before it.
    reshade::api::resource g_rb = { 0 };
    // [PROBE-AUDIT 2026-11-26, P0-1] The barrier handler WRITES these two and the present thread reads
    // them: plain globals were a data race on the return path of the very handoff being fixed. Relaxed
    // atomics are enough - a late store costs one more frame of deferral, never a torn value.
    std::atomic<unsigned long long> g_peek_due{0};   // frame to map at (0 = none pending)
    unsigned g_pk_w = 0, g_pk_h = 0, g_pk_fmt = 0, g_pk_pitch = 0;
    unsigned long long g_pk_handle = 0;
    std::atomic<unsigned long long> g_pk_at{0};
    std::atomic<unsigned long long> g_arm{0};
    // ---- [SIEVE-L2 2026-11-26] THE SIEVE'S CONTENT SAMPLE ----
    // One candidate at a time (the sieve's pick), a 256x256 window, the same known-state/sentinel/map-later
    // rules as the peek. g_win switches the shared copy call to the window box so the peek's own full-texture
    // path stays byte-identical.
    std::atomic<bool> g_sieve{false};     // SieveGrade=1: the module's events are on for focus()/grade()
    std::atomic<bool> g_census{false};    // TexCensus=1: the table and the reports are wanted
    bool g_win = false;                   // the PENDING copy is the 256x256 window (present thread only)
    // ---- [PROBE-AUDIT 2026-11-26, P0-1] THE JOB IS A VALUE, NOT THREE GLOBALS ----
    //
    // The arm used to publish ONLY the handle (g_arm) and leave the rectangle, the format and the pitch in
    // plain globals (g_box / g_win / g_pk_*). The barrier handler claimed the handle with a
    // compare_exchange and THEN read those globals - and it runs on the thread that RECORDS COMMAND LISTS,
    // which is not the present thread that wrote them. Between the claim and the read the present thread
    // can arm the next candidate (the claim already zeroed g_arm, and the 30-frame rate limit has usually
    // passed), so the handler could copy candidate A through candidate B's window. A 256x256 box derived
    // from a 3840-wide candidate applied to a 1920-wide resource is outside that resource, and an
    // out-of-range CopyTextureRegion is a device removal - on this rig a silent instant death with no
    // dump and no TDR, which is exactly the shape of the 00:55:38 run.
    //
    // A job is now a value in a two-slot buffer: the writer fills a spare slot and publishes the INDEX
    // BEFORE the handle (release), the handler loads the handle, snapshots the slot into a local, verifies
    // the handle inside the snapshot, and only then claims it. A slot is overwritten only when no job is
    // pending and no claim is in flight, and the handler owns its copy from the moment it is made.
    //
    // The ordering lives in g_job_ix's release/acquire pair and in g_arm's: the payload array itself is
    // plain memory, exactly like the candidate tables this project already publishes this way. The
    // protocol, not the compiler, is what keeps a write and a read of the same slot apart - and it does,
    // because the writer runs only while g_arm == 0 and the reader zeroes g_arm only after snapshotting.
    struct sieve_job
    {
        unsigned long long h = 0ull;
        unsigned long long frame = 0ull;
        reshade::api::subresource_box box{};
        unsigned w = 0u, hh = 0u;      // the SAMPLED resource's own extent: the box was derived from it
        unsigned fmt = 0u, pitch = 0u;
        bool win = false;              // true = the 256x256 window copy, false = the peek's full texture
    };
    const unsigned JOB_SLOTS = 2u;
    sieve_job g_jobs[JOB_SLOTS];
    std::atomic<unsigned> g_job_ix{0u};        // the slot the handler must read (published before g_arm)
    // P0-3: the sieve path never set g_sent_ok (only peek_copy did), so every SAMPLE line claimed the
    // sentinel had not been planted. This one belongs to the sieve and is set where the memset happens.
    std::atomic<bool> g_sieve_sent{false};
    // Gauges that must be able to speak: a refused arm, a job refused at use time. Both are zero on a
    // healthy run; a non-zero either one is the finding, printed on the SAMPLE line.
    std::atomic<unsigned> g_arm_refused{0u};
    std::atomic<unsigned> g_job_bad{0u};
    // [PROBE-AUDIT 2026-11-26] FAULT INJECTION, off unless SieveFaultTest=1. With it set, every arm's box
    // is deliberately made invalid (right beyond the resource's own width), so the use-time check must
    // refuse the job and "jobs refused at use" must climb while no sample lands. A gauge that has never
    // been seen to fail cannot be trusted; this is how this one is made to fail on purpose. Read once, at
    // chain init, so the arm path never touches the ini.
    bool g_fault_test = false;
    // The two halves of the handoff. make_job() is a plain value builder so both armed paths (peek and
    // sieve) fill the SAME shape; job_publish() is the only writer of g_jobs/g_job_ix/g_arm and must be
    // called only when no job is pending (g_arm == 0), which is what keeps the spare slot spare.
    sieve_job make_job(unsigned long long h, unsigned long long f, unsigned w, unsigned hh, unsigned fmt,
                       unsigned pitch, bool win, const reshade::api::subresource_box &box)
    {
        sieve_job j;
        j.h = h; j.frame = f; j.w = w; j.hh = hh; j.fmt = fmt; j.pitch = pitch; j.win = win; j.box = box;
        return j;
    }
    void job_publish(const sieve_job &j)
    {
        const unsigned next = (g_job_ix.load(std::memory_order_relaxed) + 1u) % JOB_SLOTS;
        g_jobs[next] = j;
        g_job_ix.store(next, std::memory_order_release);     // the payload is live BEFORE the handle
        g_arm.store(j.h, std::memory_order_release);
    }
    struct sieve_grade_t { unsigned long long h = 0ull; unsigned zero = 0u, milli = 0u, pos = 0u; bool has = false; };
    sieve_grade_t g_sg[16];                 // one entry per watched handle
    watch_item g_wl[16];                    // the watch list: the sieve's L1 keep set
    std::atomic<unsigned> g_wl_n{ 0u };
    unsigned g_wl_cur = 0u;
    unsigned long long g_next_arm_frame = 0ull;   // rate limit: one arm per SIEVE_ARM_EVERY frames
    const unsigned long long SIEVE_ARM_EVERY = 30ull;
    const unsigned long long SIEVE_ARM_TIMEOUT = 120ull;   // no barrier in this many frames = not in use
    unsigned char g_wl_miss[16] = {};             // consecutive timeouts per entry
    unsigned char g_wl_dead[16] = {};             // parked after two timeouts, until the list changes
    unsigned g_samp_w = 0u, g_samp_h = 0u;        // the SAMPLED RESOURCE's extent (the window is 256x256)
    // Two-channel DXGI formats and their bytes per pixel; 0 = not two-channel.
    unsigned two_ch_bpp(unsigned f)
    {
        if (f >= 48 && f <= 52) return 2;    // R8G8_TYPELESS/UNORM/UINT/SNORM/SINT
        if (f >= 33 && f <= 38) return 4;    // R16G16_*
        if (f >= 15 && f <= 18) return 8;    // R32G32_*  (15 TYPELESS, 16 FLOAT, 17 UINT, 18 SINT)
        return 0;
    }
    // R279d: bytes per pixel and channels for the formats the peek can read
    // (the two-channel set, plus RGBA16 FLOAT/UNORM/SNORM: 10, 11, 13).
    unsigned peek_bpp(unsigned f)  { return (f == 10 || f == 11 || f == 13) ? 8u : two_ch_bpp(f); }
    unsigned peek_chans(unsigned f){ return (f == 10 || f == 11 || f == 13) ? 4u : (two_ch_bpp(f) ? 2u : 0u); }
    std::atomic<int> g_peek_fmt{0};      // R279d: TexPeekFormat (0 = the velocity usage signature)

    // R303: WHEN THE REPORTS ARE MADE. Far Cry 6 ran at ~250 fps in its menus,
    // so frames 1200/3000/6000 all fell in the first 24 s and the census never
    // saw gameplay. Three report modes, each behind its own key, and the init
    // line names which are on:
    //   fixed     TexCensus=1 alone - 1200, 3000, 6000, as before R303. Right
    //             for titles that reach gameplay fast (RE4).
    //   periodic  TexCensusEvery=N (N >= 600) - also a report every N game
    //             frames after 6000, at most EVERY_MAX of them.
    //   hotkey    TexCensusHotkey=1 - CTRL+ALT+END reports now, at most
    //             (R308: was CTRL+ALT+F5, which opens Far Cry 6's photo mode -
    //             the press then changed the very frame the peek copies)
    //             HOTKEY_MAX presses. Right for titles with a long menu or
    //             cutscene intro (Far Cry 6, RDR2). With TexPeek=1 the press
    //             also arms the peek, and the fixed-frame peeks are not taken.
    // The fixed reports run in every mode: they cost nothing and give the
    // menu-time baseline the later reports are compared against.
    unsigned g_every = 0;                // TexCensusEvery (0 = off)
    unsigned g_every_done = 0;
    const unsigned EVERY_MAX = 12;
    bool g_hotkey = false;               // TexCensusHotkey=1
    bool g_hk_down = false;              // the key's last state, for the press edge
    unsigned g_hk_reports = 0;
    bool g_hk_cap_logged = false;
    const unsigned HOTKEY_MAX = 40;
    // R303: textures in the band that could not be recorded because all MAX
    // slots held live textures. Before R303 this was silent, and a full table
    // read as a complete census.
    std::atomic<unsigned long long> g_dropped{0};

    bool is_game(reshade::api::device *d)
    {
        return d != nullptr && reinterpret_cast<void *>(static_cast<uintptr_t>(d->get_native())) == g_dev;
    }

    // Between half and full scene size, on both axes - the band a per-pixel
    // or half-res screen buffer lives in. No uniformity test: a packed buffer
    // may be oddly shaped, and this is a census, not a pick.
    bool in_band(unsigned w, unsigned h)
    {
        if (g_w == 0 || g_h == 0 || w == 0 || h == 0) return false;
        const double fx = (double)w / (double)g_w, fy = (double)h / (double)g_h;
        return fx >= 0.49 && fx <= 1.02 && fy >= 0.49 && fy <= 1.02;
    }

    entry *find(unsigned long long h)
    {
        for (unsigned i = 0; i < MAX; ++i) if (g_t[i].handle == h && g_t[i].died == 0) return &g_t[i];
        return nullptr;
    }

    void on_init_resource(reshade::api::device *device, const reshade::api::resource_desc &desc,
                          const reshade::api::subresource_data *, reshade::api::resource_usage,
                          reshade::api::resource res)
    {
        if (!is_game(device) || desc.type != reshade::api::resource_type::texture_2d) return;
        if (!in_band(desc.texture.width, desc.texture.height)) return;
        std::lock_guard<std::mutex> lk(g_cs);
        entry *slot = nullptr;
        for (unsigned i = 0; i < MAX && slot == nullptr; ++i) if (g_t[i].handle == 0) slot = &g_t[i];
        if (slot == nullptr)   // full: reuse the oldest dead one
            for (unsigned i = 0; i < MAX && slot == nullptr; ++i) if (g_t[i].died != 0) slot = &g_t[i];
        if (slot == nullptr) { g_dropped.fetch_add(1, std::memory_order_relaxed); return; }   // R303
        *slot = entry{};
        slot->handle = res.handle;
        slot->w = desc.texture.width; slot->h = desc.texture.height;
        slot->fmt = static_cast<unsigned>(desc.texture.format);
        slot->usage = static_cast<unsigned>(desc.usage);
        slot->born = g_frame.load(std::memory_order_relaxed);
    }

    void on_destroy_resource(reshade::api::device *device, reshade::api::resource res)
    {
        if (!is_game(device)) return;
        std::lock_guard<std::mutex> lk(g_cs);
        if (entry *e = find(res.handle)) e->died = g_frame.load(std::memory_order_relaxed) + 1;
    }

    void on_barrier(reshade::api::command_list *cl, uint32_t count, const reshade::api::resource *res,
                    const reshade::api::resource_usage *olds, const reshade::api::resource_usage *news)
    {
        if (cl == nullptr || res == nullptr || !is_game(cl->get_device())) return;
        using ru = reshade::api::resource_usage;
        const unsigned uav = static_cast<unsigned>(ru::unordered_access);
        const unsigned srv = static_cast<unsigned>(ru::shader_resource);
        const unsigned rt  = static_cast<unsigned>(ru::render_target);
        const unsigned long long f = g_frame.load(std::memory_order_relaxed);
        // R279c: the armed peek - at the engine's RT -> SRV of the armed texture.
        // Taken with an exchange (one thread wins), recorded before our lock so our
        // own barriers re-entering this handler cannot deadlock or re-trigger.
        //
        // [PROBE-AUDIT 2026-11-26, P0-1] SNAPSHOT THE JOB, THEN CLAIM IT - in that order.
        // The payload is a value in g_jobs[] now (see the note at its declaration), so this thread reads
        // it into a LOCAL before the compare_exchange. Claiming first and reading globals afterwards was
        // the bug: between the two the present thread could arm the next candidate and overwrite the
        // window, which puts a box out of range for the resource being copied. The handle inside the
        // snapshot is verified, so a rewrite that raced the snapshot is rejected rather than used.
        {
            const unsigned long long armed = g_arm.load(std::memory_order_acquire);
            if (armed != 0 && olds != nullptr && news != nullptr)
                for (uint32_t k = 0; k < count; ++k)
                {
                    if (res[k].handle != armed) continue;
                    const unsigned o = static_cast<unsigned>(olds[k]), n = static_cast<unsigned>(news[k]);
                    (void)o;
                    // [SIEVE-L2 2026-11-26] ANY BARRIER OF THE WATCHED RESOURCE. The earlier rule waited for
                    // RT/UAV -> SRV and never fired on this title (the candidates carry barriers but not that
                    // transition). A barrier is a synchronisation point and `news[k]` is the state the ENGINE
                    // declared; copying from it and restoring it is correct whatever transition it was, which
                    // makes the rule independent of how a title names its passes.
                    if (n == 0u || (n & (unsigned)reshade::api::resource_usage::copy_source) != 0u) continue;
                    const sieve_job job = g_jobs[g_job_ix.load(std::memory_order_acquire) % JOB_SLOTS];
                    if (job.h != armed || job.fmt == 0u)
                    {
                        // Two different things look alike here. If g_arm still names this handle, the payload
                        // disagrees with the handle it was published with - that is the defect this gauge
                        // exists to see. If g_arm has moved on, the present thread timed this job out and
                        // armed the next one inside our window, which is the designed outcome: drop it.
                        unsigned long long want = armed;
                        if (g_arm.compare_exchange_strong(want, 0ull)) ++g_job_bad;
                        continue;
                    }
                    // Belt and braces on the dimensions the copy is about to use. The window was derived
                    // from this same job's extent, so a violation here means the handoff itself is broken
                    // and the copy must not be recorded at all.
                    if (job.box.right > job.w || job.box.bottom > job.hh ||
                        job.pitch == 0u || (job.win && (job.w < 256u || job.hh < 256u)))
                    {
                        // Drop the job as well as the copy: leaving it armed would park the whole rotation
                        // on a job that can never be used until the 200-frame timeout, and the SAMPLE line
                        // it eventually printed ("saw no barrier") would describe the wrong failure.
                        unsigned long long want = armed;
                        (void)g_arm.compare_exchange_strong(want, 0ull);
                        g_sieve_sent.store(false, std::memory_order_release);
                        ++g_job_bad;
                        continue;
                    }
                    unsigned long long want = armed;
                    if (!g_arm.compare_exchange_strong(want, 0ull)) break;   // someone else claimed / timed out
                    const reshade::api::resource src = { armed };
                    cl->barrier(src, news[k], reshade::api::resource_usage::copy_source);
                    // [SIEVE-L2] window when the sieve armed this copy, the full texture on the peek path.
                    cl->copy_texture_to_buffer(src, 0, job.win ? &job.box : nullptr, g_rb, 0,
                                               job.win ? 256u : (job.pitch / peek_bpp(job.fmt)),
                                               job.win ? 256u : job.hh);
                    cl->barrier(src, reshade::api::resource_usage::copy_source, news[k]);
                    g_pk_at.store(f, std::memory_order_relaxed);
                    g_peek_due.store(f + 8ull, std::memory_order_release);
                    break;
                }
        }
        // [SIEVE-L2] in SieveGrade-only mode the census table is not wanted: the focus path is the copy
        // above, and the table's per-barrier mutex would be cost with no reader.
        if (!g_census.load(std::memory_order_relaxed)) return;
        std::lock_guard<std::mutex> lk(g_cs);
        for (uint32_t k = 0; k < count; ++k)
        {
            entry *e = find(res[k].handle);
            if (e == nullptr) continue;
            ++e->barriers; e->last_frame = f;
            if (news) e->last_state = static_cast<unsigned>(news[k]);   // R279b
            const unsigned o = olds ? static_cast<unsigned>(olds[k]) : 0u, n = news ? static_cast<unsigned>(news[k]) : 0u;
            if ((n & uav) != 0 && (o & uav) == 0) ++e->to_uav;
            if ((o & uav) != 0 && (n & srv) != 0) ++e->uav_to_srv;
            if ((n & rt) != 0 && (o & rt) == 0) ++e->to_rt;
            if ((o & rt) != 0 && (n & srv) != 0) ++e->rt_to_srv;
        }
    }

    void report(unsigned long long f, const char *why)   // R303: why = which mode made this report
    {
        // R304b: static, not on the stack. At MAX=1024 the copy is ~96 KB (24 KB at
        // 256). report() runs on whatever thread the game presents from, and some
        // engines present from threads or fibers with small stacks; a stack
        // overflow there ends the process with nothing logged. A static buffer is
        // fixed at load (never allocated, untouched pages cost no memory while the
        // census is off), and its worst case is a garbled report, not a crash.
        // report() is reached only from on_present on the game's device.
        static entry copy[MAX]; unsigned n = 0, dead = 0;
        {
            std::lock_guard<std::mutex> lk(g_cs);
            for (unsigned i = 0; i < MAX; ++i)
            {
                if (g_t[i].handle == 0) continue;
                if (g_t[i].died != 0) { ++dead; continue; }
                copy[n++] = g_t[i];
            }
        }
        // Most active first (barrier appearances): the buffers a frame works on.
        for (unsigned a = 0; a < n; ++a)
            for (unsigned b = a + 1; b < n; ++b)
                if (copy[b].barriers > copy[a].barriers) { const entry t = copy[a]; copy[a] = copy[b]; copy[b] = t; }
        char l[560];
        snprintf(l, sizeof l,
                 "[MGPU][R279] TEX CENSUS at game frame %llu (%s): %u live texture(s) between half and full scene size "
                 "(%ux%u), %u destroyed since start, %llu not recorded because the table (%u) was full. Format "
                 "numbers are DXGI_FORMAT values. Most active first; usage is ReShade's resource_usage mask "
                 "(0x8 UAV, 0xC0 SRV, 0x4 RT, 0x30 depth).",
                 f, why, n, g_w, g_h, dead, g_dropped.load(std::memory_order_relaxed), MAX);
        mgpu::diag::info(l);
        for (unsigned a = 0; a < n && a < 24u; ++a)
        {
            const entry &e = copy[a];
            snprintf(l, sizeof l,
                     "[MGPU][R279]   0x%llx %ux%u fmt=%u usage=0x%x | born f=%llu, last barrier f=%llu | barriers=%llu "
                     "toUAV=%llu UAV->SRV=%llu toRT=%llu RT->SRV=%llu",
                     e.handle, e.w, e.h, e.fmt, e.usage, e.born, e.last_frame, e.barriers,
                     e.to_uav, e.uav_to_srv, e.to_rt, e.rt_to_srv);
            mgpu::diag::info(l);
        }
        // R304: the formats that are alive, by count - one line, every live entry,
        // so the 24-line cut above cannot hide which formats this title uses.
        {
            unsigned fmts[64] = {}, cnts[64] = {}, nf = 0, other = 0;
            for (unsigned a = 0; a < n; ++a)
            {
                unsigned k = 0;
                while (k < nf && fmts[k] != copy[a].fmt) ++k;
                if (k == nf) { if (nf < 64u) { fmts[nf] = copy[a].fmt; ++nf; } else { ++other; continue; } }
                ++cnts[k];
            }
            int at = snprintf(l, sizeof l, "[MGPU][R304] live by format (fmt x count):");
            for (unsigned k = 0; k < nf && at > 0 && at < (int)sizeof l - 16; ++k)
                at += snprintf(l + at, sizeof l - (size_t)at, " %u x%u", fmts[k], cnts[k]);
            if (other != 0 && at > 0 && at < (int)sizeof l - 24) snprintf(l + at, sizeof l - (size_t)at, " | +%u in more formats", other);
            mgpu::diag::info(l);
        }
        // R304: every live TWO-CHANNEL texture in the band (R32G32 15-18, R16G16
        // 33-38, R8G8 48-52, integer formats included), whatever its activity
        // rank. A velocity buffer is one of these, and on Far Cry 6 the R258
        // candidates were not among the 24 most active. Up to 48 lines.
        {
            unsigned shown = 0, total2 = 0;
            for (unsigned a = 0; a < n; ++a) if (two_ch_bpp(copy[a].fmt) != 0) ++total2;
            snprintf(l, sizeof l, "[MGPU][R304] TWO-CHANNEL textures alive: %u (listed below, most active first, %u at most; "
                                  "'top24' marks one already listed above).", total2, 48u);
            mgpu::diag::info(l);
            for (unsigned a = 0; a < n && shown < 48u; ++a)
            {
                const entry &e = copy[a];
                if (two_ch_bpp(e.fmt) == 0) continue;
                ++shown;
                snprintf(l, sizeof l,
                         "[MGPU][R304]   0x%llx %ux%u fmt=%u usage=0x%x%s | born f=%llu, last barrier f=%llu | barriers=%llu "
                         "toUAV=%llu UAV->SRV=%llu toRT=%llu RT->SRV=%llu",
                         e.handle, e.w, e.h, e.fmt, e.usage, (a < 24u) ? " top24" : "", e.born, e.last_frame, e.barriers,
                         e.to_uav, e.uav_to_srv, e.to_rt, e.rt_to_srv);
                mgpu::diag::info(l);
            }
        }
    }

    // ---- R279b: THE PEEK (TexPeek=1, needs TexCensus=1) ----
    //
    // Picks the texture by HOW THE ENGINE USES IT, not by its format: two
    // channels, exactly the scene size, transitioned into RENDER_TARGET and
    // RENDER_TARGET -> SRV about once per frame since it was born - the usage
    // signature of a velocity target. Copies it three times (frames 1500,
    // 3300, 6600) from the state the engine's own last barrier left it in
    // (known, not assumed), maps the copy eight frames later and logs the
    // per-channel distribution. An encoded velocity sits at its centre when
    // the camera is still (0.5 for UNORM, 0 for SNORM/FLOAT) and spreads when
    // it moves. One readback buffer on the game device, three copies in all.
    std::atomic<bool> g_peek{false};
    reshade::api::device *g_api_dev = nullptr;
    unsigned long long g_rb_size = 0;
    unsigned g_peeks = 0;
    // R279c: the copy is ARMED at a peek frame and recorded by on_barrier at the
    // engine's own RT -> SRV transition of that texture, on the engine's command
    // list, inside the frame. Atomic: command lists are recorded on many threads.
    unsigned long long g_arm_frame = 0;
    const unsigned char SENT = 0xA5;   // sentinel byte written into the readback before each copy
    bool g_sent_ok = false;


    float half_f(unsigned short h)
    {
        const unsigned s = (h >> 15) & 1u, e = (h >> 10) & 0x1Fu, m = h & 0x3FFu;
        float v;
        if (e == 0) v = (float)m * (1.0f / 16777216.0f);
        else if (e == 31) v = 65504.0f;
        else v = (1.0f + (float)m / 1024.0f) * (float)(1u << e) / 32768.0f;
        return s ? -v : v;
    }

    // Decoded value of channel c at a pixel, and the format's "no motion" centre.
    float chan(const unsigned char *px, unsigned fmt, unsigned c)
    {
        switch (fmt)
        {
        case 49: case 48: case 50: return (float)px[c] / 255.0f;                         // RG8 UNORM (typeless/uint read as unorm)
        case 51: case 52: return (float)(signed char)px[c] / 127.0f;                     // RG8 SNORM
        case 34: case 33: return half_f(((const unsigned short *)px)[c]);                // RG16 FLOAT
        case 35: case 36: return (float)((const unsigned short *)px)[c] / 65535.0f;      // RG16 UNORM
        case 37: case 38: return (float)((const short *)px)[c] / 32767.0f;               // RG16 SNORM
        case 10: return half_f(((const unsigned short *)px)[c]);                         // R279d: RGBA16 FLOAT
        case 11: return (float)((const unsigned short *)px)[c] / 65535.0f;               // R279d: RGBA16 UNORM
        case 13: return (float)((const short *)px)[c] / 32767.0f;                        // R279d: RGBA16 SNORM
        default: return ((const float *)px)[c];                                          // RG32
        }
    }
    float centre_of(unsigned fmt) { return (fmt == 49 || fmt == 48 || fmt == 50 || fmt == 35 || fmt == 36 || fmt == 11) ? 0.5f : 0.0f; }

    // The census's choice: the usage signature, strongest first.
    bool pick_signature(unsigned long long f, unsigned long long &h, unsigned &w, unsigned &hh, unsigned &fmt, unsigned &state,
                        unsigned long long &to_rt, unsigned long long &rt_srv)
    {
        std::lock_guard<std::mutex> lk(g_cs);
        const entry *best = nullptr;
        for (unsigned i = 0; i < MAX; ++i)
        {
            const entry &e = g_t[i];
            if (e.handle == 0 || e.died != 0) continue;
            const unsigned long long life = (f > e.born) ? (f - e.born) : 0ull;
            // R279d: TexPeekFormat=N - the most active live texture of that format at
            // scene size, written (RT or UAV) at least once per 2 frames lived.
            const int pf = g_peek_fmt.load(std::memory_order_relaxed);
            if (pf != 0)
            {
                if ((int)e.fmt != pf || peek_bpp(e.fmt) == 0 || e.w != g_w || e.h != g_h) continue;
                if (life < 300ull || e.last_state == 0u) continue;
                if ((e.to_rt + e.to_uav) * 2ull < life) continue;
                if (best == nullptr || e.barriers > best->barriers) best = &e;
                continue;
            }
            if (two_ch_bpp(e.fmt) == 0 || e.w != g_w || e.h != g_h) continue;
            if (life < 300ull || e.last_state == 0u) continue;
            // about once per frame, both ways (0.8 .. 1.25 per frame lived)
            if (e.to_rt * 5ull < life * 4ull || e.to_rt * 4ull > life * 5ull) continue;
            if (e.rt_to_srv * 5ull < e.to_rt * 4ull) continue;
            if (best == nullptr || e.to_rt > best->to_rt) best = &e;
        }
        if (best == nullptr) return false;
        h = best->handle; w = best->w; hh = best->h; fmt = best->fmt; state = best->last_state;
        to_rt = best->to_rt; rt_srv = best->rt_to_srv;
        return true;
    }

    void peek_copy(reshade::api::command_queue *q, unsigned long long f)
    {
        unsigned long long h = 0, to_rt = 0, rt_srv = 0; unsigned w = 0, hh = 0, fmt = 0, st = 0;
        char l[400];
        if (!pick_signature(f, h, w, hh, fmt, st, to_rt, rt_srv))
        {
            snprintf(l, sizeof l, "[MGPU][R279b] PEEK at f=%llu: no live texture has the velocity usage signature (two channels, %ux%u, "
                                  "into RT and RT->SRV about once per frame). Nothing copied.", f, g_w, g_h);
            mgpu::diag::info(l);
            return;
        }
        const unsigned bpp = peek_bpp(fmt);
        const unsigned pitch = ((w * bpp) + 255u) & ~255u;          // D3D12 row pitch alignment
        const unsigned long long need = (unsigned long long)pitch * hh;
        if (g_rb.handle != 0 && g_rb_size < need) { g_api_dev->destroy_resource(g_rb); g_rb = { 0 }; g_rb_size = 0; }
        if (g_rb.handle == 0)
        {
            if (!g_api_dev->create_resource(reshade::api::resource_desc(need, reshade::api::memory_heap::gpu_to_cpu,
                                                                          reshade::api::resource_usage::copy_dest),
                                            nullptr, reshade::api::resource_usage::copy_dest, &g_rb))
            {
                mgpu::diag::warn("[MGPU][R279b] PEEK: the readback buffer could not be created - peek off for this run.");
                g_peek.store(false);
                return;
            }
            g_rb_size = need;
        }
        (void)q;
        // R279c: the sentinel. Every byte of the readback set to 0xA5 before the
        // copy; bytes still 0xA5 after it were never written (R85's lesson).
        {
            void *wp = nullptr;
            g_sent_ok = g_api_dev->map_buffer_region(g_rb, 0, UINT64_MAX, reshade::api::map_access::write_only, &wp) && wp != nullptr;
            if (g_sent_ok) { memset(wp, SENT, (size_t)need); g_api_dev->unmap_buffer_region(g_rb); }
        }
        g_pk_w = w; g_pk_h = hh; g_pk_fmt = fmt; g_pk_pitch = pitch; g_pk_handle = h;
        g_win = false;   // [PROBE-AUDIT] the peek copies the whole texture; peek_read must not take the sieve branch
        g_arm_frame = f;
        // [PROBE-AUDIT 2026-11-26, P0-1] the peek publishes a job too: same handoff, whole texture, no box.
        job_publish(make_job(h, f, w, hh, fmt, pitch, false, reshade::api::subresource_box{}));
        snprintf(l, sizeof l, "[MGPU][R279c] PEEK %u/3 ARMED at f=%llu: 0x%llx %ux%u fmt=%u (into RT %llu, RT->SRV %llu since birth). "
                              "Copied at the engine's next RT->SRV of it, inside the frame. Sentinel %s.",
                 g_peeks + 1, f, h, w, hh, fmt, to_rt, rt_srv, g_sent_ok ? "written (0xA5)" : "NOT written (map for write failed)");
        mgpu::diag::info(l);
        (void)st;
    }

    void peek_read()
    {
        void *data = nullptr;
        if (!g_api_dev->map_buffer_region(g_rb, 0, UINT64_MAX, reshade::api::map_access::read_only, &data) || data == nullptr)
        {
            mgpu::diag::warn("[MGPU][R279b] PEEK: map failed - this peek is lost.");
            return;
        }
        const unsigned bpp = peek_bpp(g_pk_fmt);
        const unsigned nch = peek_chans(g_pk_fmt);
        const float c0 = centre_of(g_pk_fmt);
        const float near_ = (bpp == 2) ? (1.5f / 255.0f) : 0.002f;
        double mn[4] = { 1e30, 1e30, 1e30, 1e30 }, mx[4] = { -1e30, -1e30, -1e30, -1e30 }, sum[4] = { 0, 0, 0, 0 }, sq[4] = { 0, 0, 0, 0 };
        double sumabs[2] = { 0.0, 0.0 };
        unsigned long long both_zero = 0ull;
        unsigned long long n = 0, at_c[4] = { 0, 0, 0, 0 }, pos[4] = { 0, 0, 0, 0 }, sent_px = 0;   // R279c: pixels still all-sentinel
        const unsigned char *base = (const unsigned char *)data;
        for (unsigned y = 0; y < g_pk_h; y += 2)
        {
            const unsigned char *row = base + (size_t)y * g_pk_pitch;
            for (unsigned x = 0; x < g_pk_w; x += 4)
            {
                const unsigned char *px = row + (size_t)x * bpp;
                {   // R279c
                    bool all = true;
                    for (unsigned b = 0; b < bpp; ++b) if (px[b] != SENT) { all = false; break; }
                    if (all) ++sent_px;
                }
                for (unsigned c = 0; c < nch; ++c)
                {
                    const float v = chan(px, g_pk_fmt, c);
                    if (v < mn[c]) mn[c] = v;
                    if (v > mx[c]) mx[c] = v;
                    sum[c] += v; sq[c] += (double)v * v;
                    const float d = v - c0;
                    if (d < near_ && d > -near_) ++at_c[c];
                    if (d > 0.0f) ++pos[c];
                    if (c < 2u) sumabs[c] += (double)(v < 0.0f ? -v : v);
                }
                // [SIEVE-L2] the funnel's "dead field" test needs both channels near zero, not one.
                {
                    const float vx = chan(px, g_pk_fmt, 0);
                    const float vy = (nch > 1u) ? chan(px, g_pk_fmt, 1) : 0.0f;
                    const float ax = (vx < 0.0f) ? -vx : vx, ay = (vy < 0.0f) ? -vy : vy;
                    if (ax < 1e-5f && ay < 1e-5f) ++both_zero;
                }
                ++n;
            }
        }
        g_api_dev->unmap_buffer_region(g_rb);
        if (n == 0) return;
        // [SIEVE-L2] the sieve's numbers, taken before the peek's own log lines are built.
        if (g_win)
        {
            unsigned slot = 16u;
            for (unsigned i = 0; i < 16u; ++i) if (g_sg[i].has && g_sg[i].h == g_pk_handle) { slot = i; break; }
            if (slot == 16u) for (unsigned i = 0; i < 16u; ++i) if (!g_sg[i].has) { slot = i; break; }
            if (slot == 16u) slot = 0u;
            g_sg[slot].h = g_pk_handle;
            g_sg[slot].zero = (unsigned)(100.0 * (double)both_zero / (double)n);
            g_sg[slot].milli = (unsigned)(1000.0 * sumabs[0] / (double)n);
            g_sg[slot].pos = (unsigned)(100.0 * (double)pos[0] / (double)n);
            g_sg[slot].has = true;
            // [SIEVE-L2 2026-11-26] SAY THE NUMBERS WHEN THEY ARRIVE. The pick and the sampled candidate are
            // different handles while the rotation walks the list, so waiting for the sieve's pick line to
            // show a grade would report "pending" for most of the run.
            char gl[240];
            snprintf(gl, sizeof gl, "[MGPU][R279e] SIEVE GRADE 0x%llx %ux%u f=%u: zero=%u%% mean=%um pos=%u%% (%llu samples)",
                     (unsigned long long)g_sg[slot].h, g_samp_w, g_samp_h, g_pk_fmt,
                     g_sg[slot].zero, g_sg[slot].milli, g_sg[slot].pos, n);
            mgpu::diag::info(gl);
        }
        char l[560];
        // [PROBE-AUDIT 2026-11-26, P0-3] WHICH SENTINEL, FOR WHICH CONSUMER. The two armed paths plant the
        // 0xA5 fill in different places, so the flag that proves it has to come from the same path: the
        // sieve's from g_sieve_sent (set where its memset is), the peek's from g_sent_ok. Reading the
        // peek's flag on a sieve sample reported "the map failed" on every sample of every SieveGrade-only
        // run, and the landed test - the only thing that can prove the copy happened - never ran.
        const bool sent = g_win ? g_sieve_sent.load(std::memory_order_acquire) : g_sent_ok;
        const unsigned long long at = g_pk_at.load(std::memory_order_relaxed);
        if (!sent)
        {
            // No sentinel was planted for THIS sample, so the percentage would be a lie. Say which link
            // failed - the arm's write map - and keep the two gauges on the same line.
            snprintf(l, sizeof l, "[MGPU][R279c] SAMPLE %u (copied f=%llu, armed f=%llu): the 0xA5 sentinel was "
                                  "NOT planted at the arm (its readback could not be mapped for WRITE then), so the "
                                  "landed test is skipped for this sample. The copy itself was issued at the "
                                  "resource's barrier in this frame. [PROBE-AUDIT] arms refused %u, jobs refused at use %u.",
                     g_peeks + 1, at, g_arm_frame,
                     g_arm_refused.load(std::memory_order_relaxed), g_job_bad.load(std::memory_order_relaxed));
        }
        else
        {
            snprintf(l, sizeof l, "[MGPU][R279c] SAMPLE %u (copied f=%llu, armed f=%llu): %.1f%% of sampled pixels "
                                  "still 0xA5 (100%% = the copy never landed; 0%% = every sampled pixel was written). "
                                  "[PROBE-AUDIT] arms refused %u, jobs refused at use %u.",
                     g_peeks + 1, at, g_arm_frame, 100.0 * (double)sent_px / (double)n,
                     g_arm_refused.load(std::memory_order_relaxed), g_job_bad.load(std::memory_order_relaxed));
        }
        mgpu::diag::info(l);
        for (unsigned c = 0; c < nch; ++c)
        {
            const double mean = sum[c] / (double)n, var = sq[c] / (double)n - mean * mean;
            snprintf(l, sizeof l, "[MGPU][R279b] PEEK %u/3 (copied f=%llu) channel %c: min=%.4f max=%.4f mean=%.4f sd=%.4f | "
                                  "at the no-motion centre (%.2f +- %.4f) %.1f%% | above it %.1f%% | %llu samples (every 2nd row, 4th column)",
                     g_peeks + 1, at, "xyzw"[c], mn[c], mx[c], mean, var > 0 ? std::sqrt(var) : 0.0,
                     c0, near_, 100.0 * (double)at_c[c] / (double)n, 100.0 * (double)pos[c] / (double)n, n);
            mgpu::diag::info(l);
        }
    }


    void on_present(reshade::api::command_queue *q, reshade::api::swapchain *sc,
                    const reshade::api::rect *, const reshade::api::rect *, uint32_t, const reshade::api::rect *)
    {
        if (sc == nullptr || !is_game(sc->get_device())) return;
        const unsigned long long f = g_frame.fetch_add(1, std::memory_order_relaxed) + 1;
        // R279b: the peek, three times; the read eight frames after each copy.
        // [SIEVE-L2] the map is common to both consumers: whichever armed the copy, it is read here.
        if (q != nullptr)
        {
            if (g_api_dev == nullptr) g_api_dev = sc->get_device();
            const unsigned long long due = g_peek_due.load(std::memory_order_acquire);
            if (due != 0 && f >= due) { g_peek_due.store(0, std::memory_order_relaxed); peek_read(); ++g_peeks; }
            // [SIEVE-L2 2026-11-26] the sieve's sampler: arm the next watched candidate when nothing is in
            // flight, at most once every SIEVE_ARM_EVERY frames.
            else if (g_sieve.load(std::memory_order_relaxed) && g_arm.load(std::memory_order_acquire) == 0 && f >= g_next_arm_frame) sieve_arm_next(f);
            else if (g_peek.load(std::memory_order_relaxed) && !g_hotkey && due == 0 && g_arm.load(std::memory_order_acquire) == 0 && g_peeks < 3u && (f == 1500ull || f == 3300ull || f == 6600ull)) peek_copy(q, f);   // R303: not in hotkey mode
            else if (g_arm.load(std::memory_order_acquire) != 0 && f > g_arm_frame + SIEVE_ARM_TIMEOUT)
            {
                // [SIEVE-L2 2026-11-26] a watched resource that saw NO barrier within SIEVE_ARM_TIMEOUT frames
                // is not in use; waiting 600 frames on it cost 10 s per dead candidate and stalled the whole
                // rotation. Two misses and the entry is parked for this watch list (a new census resets it).
                // [SIEVE-L2b 2026-11-26] ONE MISS NOW, not two, and the timeout is 120 frames not 200.
                // Measured 03:40: 13 watched, 13 of 20 samples were 200-frame timeouts on handles whose
                // census barrier count was already 0 - 3.3 s each, and the whole rotation never reached the
                // candidates that do barrier. A resource that shows no barrier in 1.3 s of frames is not in
                // the frame's stream; the list is rebuilt whenever the census set changes, so parking it is
                // cheap and re-entering it costs nothing.
                const unsigned long long hh = g_arm.exchange(0ull);
                g_sieve_sent.store(false, std::memory_order_release);   // that job never landed; nothing to certify
                ++g_peeks;
                bool parked = false;
                for (unsigned i = 0; i < 16u; ++i)
                    if (g_wl[i].h == hh)
                    {
                        if (++g_wl_miss[i] >= 1u) { g_wl_dead[i] = 1u; parked = true; }
                        break;
                    }
                char l[340];
                snprintf(l, sizeof l, "[MGPU][R279c] SAMPLE %u: 0x%llx saw no barrier in %llu frames - skipped%s. "
                                      "[PROBE-AUDIT] arms refused so far %u, jobs refused at use %u.",
                         g_peeks, hh, SIEVE_ARM_TIMEOUT, parked ? " for this watch list (parked)" : "",
                         g_arm_refused.load(std::memory_order_relaxed), g_job_bad.load(std::memory_order_relaxed));
                mgpu::diag::info(l);
            }
        }
        if (g_census.load(std::memory_order_relaxed) &&
            ((f == 1200ull && g_reported == 0) || (f == 3000ull && g_reported == 1) || (f == 6000ull && g_reported == 2)))
        {
            ++g_reported;
            report(f, "fixed");
        }
        // R303: periodic. Only after the three fixed reports, so the two
        // schedules never land on the same frame.
        if (g_every != 0 && g_reported >= 3u && g_every_done < EVERY_MAX && f > 6000ull &&
            ((f - 6000ull) % g_every) == 0ull)
        {
            ++g_every_done;
            char why[64];
            snprintf(why, sizeof why, "periodic %u/%u", g_every_done, EVERY_MAX);
            report(f, why);
        }
        // R303: hotkey. Polled here, on the press edge, only while a window of
        // this process is in front - the same shape as R218's CropKey. Polling
        // rather than RegisterHotKey keeps the instrument inside its own two
        // files, as the removal note in tex_census.hpp requires.
        if (g_hotkey)
        {
            const HWND fg = GetForegroundWindow();
            DWORD fpid = 0;
            if (fg != nullptr) (void)GetWindowThreadProcessId(fg, &fpid);
            const bool front = (fg != nullptr && fpid == GetCurrentProcessId());
            const bool down = front &&
                              (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0 &&
                              (GetAsyncKeyState(VK_MENU) & 0x8000) != 0 &&
                              (GetAsyncKeyState(VK_END) & 0x8000) != 0;   // R308: END, not F5 (FC6 photo mode)
            if (down && !g_hk_down)
            {
                if (g_hk_reports < HOTKEY_MAX)
                {
                    ++g_hk_reports;
                    char why[64];
                    snprintf(why, sizeof why, "hotkey %u/%u", g_hk_reports, HOTKEY_MAX);
                    report(f, why);
                    if (g_peek.load(std::memory_order_relaxed) && q != nullptr)
                    {
                        if (g_api_dev == nullptr) g_api_dev = sc->get_device();
                        if (g_peek_due.load(std::memory_order_acquire) == 0 && g_arm.load(std::memory_order_acquire) == 0 && g_peeks < 3u) peek_copy(q, f);
                        else
                        {
                            char l[220];
                            snprintf(l, sizeof l, "[MGPU][R303] hotkey: no peek on this press - %s.",
                                     g_peeks >= 3u ? "all 3 peeks are used" : "the previous peek has not finished");
                            mgpu::diag::info(l);
                        }
                    }
                }
                else if (!g_hk_cap_logged)
                {
                    g_hk_cap_logged = true;
                    char l[160];
                    snprintf(l, sizeof l, "[MGPU][R303] hotkey: %u reports made, the cap - further presses are ignored.", HOTKEY_MAX);
                    mgpu::diag::info(l);
                }
            }
            g_hk_down = down;
        }
    }
}   // namespace

void watch_set(const watch_item *items, unsigned n)
{
    // [SIEVE-L2 2026-11-26] THE WATCH LIST, NOT A PICK. gpu1 hands its L1 keep set; the module samples them
    // round-robin, one 256x256 window at a time, one sample in flight. Every candidate therefore accumulates
    // measured evidence, and the funnel's content layer chooses from facts for all of them instead of from
    // whichever handle happened to be picked first.
    if (items == nullptr || n == 0u) { g_wl_n.store(0u, std::memory_order_release); return; }
    if (n > 16u) n = 16u;
    watch_item tmp[16];
    unsigned k = 0u;
    for (unsigned i = 0; i < n; ++i)
    {
        if (items[i].h == 0ull || items[i].w < 256u || items[i].hh < 256u || peek_bpp(items[i].fmt) == 0u) continue;
        tmp[k++] = items[i];
    }
    // [SIEVE-L2 2026-11-26] THE PARK STATE SURVIVES AN UNCHANGED LIST. gpu1 calls this on every sieve tick
    // (10 s); resetting the misses each time put the parked, never-barriered candidates straight back into
    // the rotation and burned another 200 frames on each of them - measured 00:46:19..00:46:41, the same
    // three handles were skipped twice. Only a change of set is a reason to forget what we measured.
    bool same = (k == g_wl_n.load(std::memory_order_acquire));
    for (unsigned i = 0; same && i < k; ++i)
        if (tmp[i].h != g_wl[i].h || tmp[i].w != g_wl[i].w || tmp[i].hh != g_wl[i].hh || tmp[i].fmt != g_wl[i].fmt)
            same = false;
    for (unsigned i = 0; i < k; ++i) g_wl[i] = tmp[i];
    if (!same)
    {
        for (unsigned i = 0; i < 16u; ++i) { g_wl_miss[i] = 0u; g_wl_dead[i] = 0u; }
        g_wl_cur = 0u;
    }
    else if (k != 0u)
    {
        // [SIEVE-L2b 2026-11-26] AN ALL-PARKED LIST MUST NOT BE A SILENT SAMPLER. Parking after one miss is
        // only safe if something puts the entries back: an unchanged census set would otherwise leave every
        // entry parked and the rotation stopped for the rest of the session, with no line saying so. One full
        // re-sweep per watch_set call (the sieve tick, 10 s) is the bound - the same cost as a list change,
        // and it cannot silence the instrument.
        bool all_parked = true;
        for (unsigned i = 0; i < k; ++i) if (g_wl_dead[i] == 0u) { all_parked = false; break; }
        if (all_parked)
        {
            for (unsigned i = 0; i < 16u; ++i) { g_wl_miss[i] = 0u; g_wl_dead[i] = 0u; }
            g_wl_cur = 0u;
            mgpu::diag::info("[MGPU][R279c] SAMPLE rotation: every watched candidate was parked as never-barriered - "
                             "re-arming the whole list for another pass (the set is unchanged).");
        }
    }
    g_wl_n.store(k, std::memory_order_release);
}

void sieve_arm_next(unsigned long long f)
{
    // Arm the next watched candidate; the copy is recorded by on_barrier at the NEXT barrier of that resource,
    // whatever transition it is, and mapped 8 frames later - the peek's rules, unchanged.
    const unsigned n = g_wl_n.load(std::memory_order_acquire);
    if (n == 0u || g_api_dev == nullptr) return;
    if (g_arm.load(std::memory_order_acquire) != 0ull || g_peek_due.load(std::memory_order_acquire) != 0ull) return;
    // [SIEVE-L2] skip entries parked as not-in-use; if every entry is parked there is nothing to sample.
    unsigned tries = 0u;
    while (tries < n && g_wl_dead[g_wl_cur % n] != 0u) { g_wl_cur = (g_wl_cur + 1u) % n; ++tries; }
    if (tries >= n) return;
    const watch_item it = g_wl[g_wl_cur % n];
    g_wl_cur = (g_wl_cur + 1u) % n;
    const unsigned bpp = peek_bpp(it.fmt);
    if (bpp == 0u) return;
    // [PROBE-AUDIT 2026-11-26] A REFUSED ARM MUST NOT RETRY EVERY PRESENT. The frame budget used to be
    // armed only at the END of a successful arm, so any early return above re-entered here on the very
    // next present - hundreds of failing map_buffer_region calls a second on the present thread instead
    // of one every 30 frames. Every refusal below now sets the budget too, and counts itself.
    if (it.w < 256u || it.hh < 256u)
    { g_next_arm_frame = f + SIEVE_ARM_EVERY; ++g_arm_refused; return; }
    const unsigned pitch = ((256u * bpp) + 255u) & ~255u;
    const unsigned long long need = (unsigned long long)pitch * 256ull;
    if (g_rb.handle != 0 && g_rb_size < need) { g_api_dev->destroy_resource(g_rb); g_rb = { 0 }; g_rb_size = 0; }
    if (g_rb.handle == 0)
    {
        if (!g_api_dev->create_resource(reshade::api::resource_desc(need, reshade::api::memory_heap::gpu_to_cpu,
                                                                     reshade::api::resource_usage::copy_dest),
                                        nullptr, reshade::api::resource_usage::copy_dest, &g_rb))
        { g_next_arm_frame = f + SIEVE_ARM_EVERY; ++g_arm_refused; return; }
        g_rb_size = need;
    }
    {   // 0xA5 sentinel: bytes still 0xA5 after the copy were never written (R85/R279c).
        // [PROBE-AUDIT 2026-11-26, P0-3] THE SENTINEL'S OWN FLAG. This path never set g_sent_ok (only
        // peek_copy did), so peek_read believed the sentinel had never been planted and skipped the one
        // test that proves the copy landed - on every SieveGrade-only run, while printing that the map had
        // failed. g_sieve_sent is the sieve's own answer, set exactly where the memset happens.
        void *wp = nullptr;
        const bool mapped = g_api_dev->map_buffer_region(g_rb, 0, UINT64_MAX, reshade::api::map_access::write_only, &wp) && wp != nullptr;
        if (!mapped)
        {
            g_sieve_sent.store(false, std::memory_order_release);
            g_next_arm_frame = f + SIEVE_ARM_EVERY; ++g_arm_refused;
            return;
        }
        memset(wp, SENT, (size_t)need);
        g_api_dev->unmap_buffer_region(g_rb);
        g_sieve_sent.store(true, std::memory_order_release);
    }
    const unsigned x0 = (it.w - 256u) / 2u, y0 = (it.hh - 256u) / 2u;
    reshade::api::subresource_box box{};
    box.left = x0; box.top = y0; box.front = 0u;
    box.right = x0 + 256u; box.bottom = y0 + 256u; box.back = 1u;
    if (g_fault_test) box.right = it.w + 1u;   // [PROBE-AUDIT] injected: one texel outside the resource
    g_win = true;
    g_pk_w = 256u; g_pk_h = 256u; g_pk_fmt = it.fmt; g_pk_pitch = pitch;
    g_samp_w = it.w; g_samp_h = it.hh; g_pk_handle = it.h;
    g_arm_frame = f;
    g_next_arm_frame = f + SIEVE_ARM_EVERY;
    job_publish(make_job(it.h, f, it.w, it.hh, it.fmt, pitch, true, box));
}

bool grade(unsigned long long handle, unsigned &zero_pct, unsigned &mean_milli, unsigned &pos_pct)
{
    for (unsigned i = 0; i < 16u; ++i)
        if (g_sg[i].has && g_sg[i].h == handle)
        {
            zero_pct = g_sg[i].zero;
            mean_milli = g_sg[i].milli;
            pos_pct = g_sg[i].pos;
            return true;
        }
    return false;
}

void init(void *game_device, unsigned screen_w, unsigned screen_h)
{
    // R303: a second D3D12 chain must not change the scene size. On Far Cry 6
    // the bridge's own 1280x720 chain came through here 90 ms after the game's
    // and every report then said 1280x720 and missed every 2560x1440 target.
    // dllmain now calls this for the game's chain only; this check stays so a
    // future caller cannot reintroduce it. Same device = the game's own resize.
    if (g_on.load()) { if (game_device == g_dev) { g_w = screen_w; g_h = screen_h; } return; }
    // [SIEVE-L2 2026-11-26] two independent consumers of this file's events: the census (TexCensus=1, its
    // table and reports) and the sieve's content sampler (SieveGrade=1, focus()/grade() only). The sampler
    // path registers the two events it needs and stops - no table, no hotkey, no reports.
    const bool census_on = (mgpu::gpu1::ui_ini_read("TexCensus", 0) == 1);
    const bool sieve_on = (mgpu::gpu1::ui_ini_read("SieveGrade", 0) == 1);
    if (!census_on && !sieve_on) return;
    g_sieve.store(sieve_on);
    g_census.store(census_on);
    // [PROBE-AUDIT] read ONCE here, never on the arm path: the fault injection is a build-scoped decision.
    g_fault_test = (mgpu::gpu1::ui_ini_read("SieveFaultTest", 0) == 1);
    if (g_fault_test)
        mgpu::diag::warn("[MGPU][R279] SieveFaultTest=1: FAULT INJECTION ON - every armed box is deliberately "
                         "made one texel too wide, so the use-time check must refuse every job and "
                         "'jobs refused at use' must climb while no sample lands. THIS RUN MEASURES NOTHING.");
    if (!census_on)
    {
        g_dev = game_device; g_w = screen_w; g_h = screen_h;
        reshade::register_event<reshade::addon_event::barrier>(on_barrier);
        reshade::register_event<reshade::addon_event::present>(on_present);
        g_on.store(true);
        mgpu::diag::info("[MGPU][R279] SIEVE GRADE ON (SieveGrade=1): the sieve's content sampler only - a "
                         "256x256 window of the focused candidate at its known-state write->SRV edge, mapped 8 "
                         "frames later. No census table, no reports, nothing delivered.");
        return;
    }
    g_dev = game_device; g_w = screen_w; g_h = screen_h;
    g_peek.store(mgpu::gpu1::ui_ini_read("TexPeek", 0) == 1);   // R279b
    g_peek_fmt.store(mgpu::gpu1::ui_ini_read("TexPeekFormat", 0)); // R279d: 0 = the velocity usage signature
    // R303: the report modes.
    const int ev = mgpu::gpu1::ui_ini_read("TexCensusEvery", 0);
    g_every = (ev >= 600) ? (unsigned)ev : 0u;
    g_hotkey = (mgpu::gpu1::ui_ini_read("TexCensusHotkey", 0) == 1);
    g_every_done = 0; g_hk_reports = 0; g_hk_down = false; g_hk_cap_logged = false;
    g_dropped.store(0);
    char l[300];
    snprintf(l, sizeof l, "[MGPU][R279] TEX CENSUS ON (TexCensus=1): observe-only. Every 2D texture between half and full "
                          "scene size (%ux%u) on the game's D3D12 device, any format, with its barrier transitions. "
                          "Reports at game frames 1200, 3000, 6000. An instrument: TexCensus=0 or absent turns it off.",
             screen_w, screen_h);
    mgpu::diag::info(l);
    {   // R303: which report modes are on, by key
        char m[600];
        char every[96];
        if (g_every != 0) snprintf(every, sizeof every, "ON, every %u game frames after 6000, at most %u (TexCensusEvery=%u)", g_every, EVERY_MAX, g_every);
        else if (ev != 0) snprintf(every, sizeof every, "off - TexCensusEvery=%d ignored, the minimum is 600", ev);
        else snprintf(every, sizeof every, "off (TexCensusEvery absent or 0)");
        snprintf(m, sizeof m,
                 "[MGPU][R303] TEX CENSUS MODES: fixed reports at frames 1200/3000/6000 = ON (TexCensus=1) | periodic = %s | "
                 "hotkey CTRL+ALT+END = %s | peek = %s.",
                 every,
                 g_hotkey ? "ON, a report per press, at most 40, while the game is in front (TexCensusHotkey=1)"
                          : "off (TexCensusHotkey absent or 0)",
                 !g_peek.load() ? "off (TexPeek absent or 0)"
                                : (g_hotkey ? "ON, armed by the hotkey press, 3 at most (fixed peek frames not used)"
                                            : "ON, at frames 1500/3300/6600"));
        mgpu::diag::info(m);
    }
    reshade::register_event<reshade::addon_event::init_resource>(on_init_resource);
    reshade::register_event<reshade::addon_event::destroy_resource>(on_destroy_resource);
    reshade::register_event<reshade::addon_event::barrier>(on_barrier);
    reshade::register_event<reshade::addon_event::present>(on_present);
    g_on.store(true);
}

void shutdown()
{
    if (!g_on.load()) return;
    reshade::unregister_event<reshade::addon_event::init_resource>(on_init_resource);
    reshade::unregister_event<reshade::addon_event::destroy_resource>(on_destroy_resource);
    reshade::unregister_event<reshade::addon_event::barrier>(on_barrier);
    reshade::unregister_event<reshade::addon_event::present>(on_present);
    if (g_rb.handle != 0 && g_api_dev != nullptr) { g_api_dev->destroy_resource(g_rb); g_rb = { 0 }; }   // R279b
    g_on.store(false);
}
}   // namespace mgpu::tex_census
