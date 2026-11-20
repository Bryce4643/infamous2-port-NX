// PS3_MAIN_JOBWAIT, through the real path.
//
//   guest side : the lifted poll functions of the live lift (func_0038B43C, func_0038AAB8, func_0038AA14 and the
//                func_0054CE30 they call), extracted verbatim, run on this thread as the game's MAIN thread would
//   syscall    : their `sc` goes through the repository's lv2_syscall -> lv2_try_syscall -> sys_timer_usleep ->
//                ps3_jobwait_usleep, unmodified
//   writers    : host threads that are SPUs: each owns a real spu_context and writes the sync row with channel
//                writes (spu_wrch MFC_Cmd): GETLLAR/PUTLLC and PUT go through spu_mfc_atomic / mfc_do_transfer, the
//                code the SPU lifts run, and the PS3_JOBWAIT_HOOK call sites inside them
//
// usage: test_jobwait_real <mode> [--expect-wake|--expect-nowake] [--trials N]
//   mode on   : feature on (20 ms wait timeout so that "woken" and "timed out" are unmistakable), all scenarios
//   mode off  : feature off (PS3_MAIN_JOBWAIT unset, no configure): the old sleep; nothing of ours may run
//   mode env  : PS3_MAIN_JOBWAIT=1 from the environment alone
// The binary built with -DPS3_JW_NO_CALLSITES (variant "nohook") has no writer-side call sites: --expect-wake must
// FAIL there (that is the negative control), --expect-nowake must pass.
#include "ppu_recomp.h"
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>
#include <sys/mman.h>
#include <time.h>

#include "ps3_jobwait.h"

extern "C" {
uint8_t* vm_base;
struct spu_context;
spu_context* jw_spu_new(int id);
uint8_t* jw_spu_ls(spu_context*);
void jw_spu_getllar(spu_context*, uint32_t lsa, uint32_t ea);
int jw_spu_putllc(spu_context*, uint32_t lsa, uint32_t ea);
void jw_spu_putlluc(spu_context*, uint32_t lsa, uint32_t ea);
void jw_spu_put(spu_context*, uint32_t lsa, uint32_t ea, uint32_t size);
}
extern "C" void lv2_init_syscalls(void);
void func_0038B43C(ppu_context*);
void func_0038AAB8(ppu_context*);
void func_0038AA14(ppu_context*);
void func_0038ABF8(ppu_context*);

// ------------------------------------------------------------------------------------------------ harness
static int g_pass, g_fail;
static bool g_expect_wake = false, g_expect_nowake = false;
#define CHECK(cond, ...) do { if (cond) { g_pass++; } else { g_fail++; printf("  FAIL %s:%d: %s -- ", __FILE__, __LINE__, #cond); printf(__VA_ARGS__); printf("\n"); } } while (0)
// the wake assertions: they hold in the real build and must break in the nohook build
#define CHECK_WAKE(cond, ...) do { if (g_expect_wake) CHECK(cond, __VA_ARGS__); } while (0)
#define CHECK_NOWAKE(cond, ...) do { if (g_expect_nowake) CHECK(cond, __VA_ARGS__); } while (0)

static uint64_t now_ns() { timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec; }
static double ms(uint64_t ns) { return (double)ns / 1e6; }

// ------------------------------------------------------------------------------------------------ guest memory
static const uint32_t Q = 0x00400000u, SYNC = 0x00410000u, TOK = 0x00420000u, TBL = 0x00430000u, STACK = 0x005F0000u;
static void p8(uint32_t ea, uint8_t v) { vm_base[ea] = v; }
static void p16(uint32_t ea, uint16_t v) { vm_base[ea] = (uint8_t)(v >> 8); vm_base[ea + 1] = (uint8_t)v; }
static void p32(uint32_t ea, uint32_t v) { p16(ea, (uint16_t)(v >> 16)); p16(ea + 2, (uint16_t)v); }
static uint16_t g16(uint32_t ea) { return (uint16_t)((vm_base[ea] << 8) | vm_base[ea + 1]); }
static uint32_t ROW(int idx) { return SYNC + 0x40u + 16u * (uint32_t)idx; }
static uint16_t row_min(int idx) { uint16_t m = 0xFFFF; for (int i = 0; i < 7; i++) { uint16_t v = g16(ROW(idx) + 2 + 2 * i); if (v < m) m = v; } return m; }

// queue object, token and sync block as the guest builds them: func_0038B43C(obj, tok) waits on row idx (the one whose
// generation byte matches the token's) until every lane has reached the token's ticket
static void setup(uint16_t ticket, int idx, uint16_t hdr, uint16_t lane_init)
{
    memset(vm_base + Q, 0, 0x180);
    memset(vm_base + SYNC, 0, 0x100);
    memset(vm_base + TOK, 0, 16);
    memset(vm_base + TBL, 0, 0x100);
    p32(Q + 0x80, SYNC);                       // obj + 0x80 -> the sync block
    p8(Q + 0xB8, idx == 0 ? 7 : 3);            // row 0's generation
    p8(Q + 0xD4, idx == 1 ? 7 : 3);            // row 1's generation
    p8(Q + 0x104, 7);                          // func_0038AAB8: the generation that makes it run phase 2
    p8(TOK + 1, 7);                            // the token's generation
    p16(TOK + 2, ticket);
    for (int r = 0; r < 2; r++) {
        p16(ROW(r), r == idx ? hdr : 0);
        for (int i = 0; i < 7; i++) p16(ROW(r) + 2 + 2 * i, r == idx ? lane_init : 0xFFFF);
        p32(SYNC + 0x30 + 4u * (uint32_t)r, TBL);   // func_0054CE30's table pointer: an empty table
    }
    p32(SYNC + 8, 0xFFFF);                      // func_0054CE30's final queue probe: "not this row"
}

static ppu_context* new_ctx()
{
    ppu_context* c = (ppu_context*)aligned_alloc(64, (sizeof(ppu_context) + 63) & ~63ull);
    memset(c, 0, sizeof *c);
    c->thread_id = 1;
    c->gpr[1] = STACK;
    c->gpr[2] = 0x009DB730ull;
    return c;
}

// ------------------------------------------------------------------------------------------------ SPU writers
struct Spu { spu_context* c; };
static Spu g_spu[8];
static const uint32_t LSA_LINE = 0x1000, LSA_ROW = 0x2000;

// one lane of one row, by GETLLAR / modify / PUTLLC with retry: what the policy module does
static void spu_set_lane(int s, int row, int lane, uint16_t v, int* retries = nullptr)
{
    const uint32_t line = ROW(row) & ~127u;
    uint8_t* ls = jw_spu_ls(g_spu[s].c);
    for (;;) {
        jw_spu_getllar(g_spu[s].c, LSA_LINE, line);
        const uint32_t off = LSA_LINE + (ROW(row) - line) + 2 + 2 * (uint32_t)lane;
        ls[off] = (uint8_t)(v >> 8); ls[off + 1] = (uint8_t)v;
        if (jw_spu_putllc(g_spu[s].c, LSA_LINE, line) == 0) return;
        if (retries) ++*retries;
    }
}
static void spu_set_lanes_atomic(int s, int row, uint16_t v)    // all seven in one commit
{
    const uint32_t line = ROW(row) & ~127u;
    uint8_t* ls = jw_spu_ls(g_spu[s].c);
    for (;;) {
        jw_spu_getllar(g_spu[s].c, LSA_LINE, line);
        for (int lane = 0; lane < 7; lane++) { const uint32_t off = LSA_LINE + (ROW(row) - line) + 2 + 2 * (uint32_t)lane; ls[off] = (uint8_t)(v >> 8); ls[off + 1] = (uint8_t)v; }
        if (jw_spu_putllc(g_spu[s].c, LSA_LINE, line) == 0) return;
    }
}
static void spu_put_row(int s, int row, uint16_t hdr, uint16_t v)    // the whole 16-byte row by one DMA PUT
{
    uint8_t* ls = jw_spu_ls(g_spu[s].c) + LSA_ROW;
    ls[0] = (uint8_t)(hdr >> 8); ls[1] = (uint8_t)hdr;
    for (int i = 0; i < 7; i++) { ls[2 + 2 * i] = (uint8_t)(v >> 8); ls[3 + 2 * i] = (uint8_t)v; }
    jw_spu_put(g_spu[s].c, LSA_ROW, ROW(row), 16);
}

static void spin_until(uint64_t t) { while (now_ns() < t) { } }

// ------------------------------------------------------------------------------------------------ one wait
enum Fn { B43C, AA14, AAB8 };
struct Run { uint64_t t_start, t_return; bool done; };

static Run run_guest(Fn fn, uint16_t ticket, int idx)
{
    ppu_context* c = new_ctx();
    c->gpr[3] = Q;
    c->gpr[4] = fn == AA14 ? (uint64_t)idx : (uint64_t)TOK;
    c->lr = 0x00100000u;
    Run r{}; r.t_start = now_ns();
    switch (fn) { case B43C: func_0038B43C(c); break; case AA14: func_0038AA14(c); break; case AAB8: func_0038AAB8(c); break; }
    r.t_return = now_ns();
    r.done = fn == AA14 ? (c->gpr[3] & 0xFF) != 0 : vm_base[TOK] == 0xFF;
    free(c);
    (void)ticket;
    return r;
}

// wake-versus-timeout assertions only make sense when the timeout is far above the scheduler's noise
static bool long_timeout() { return ps3_jobwait_timeout_us(0) >= 10000; }

static ps3_jobwait_stats stats() { ps3_jobwait_stats s; ps3_jobwait_get_stats(&s); return s; }
static ps3_jobwait_stats delta(const ps3_jobwait_stats& a, const ps3_jobwait_stats& b)
{
    ps3_jobwait_stats d{};
    d.waits = b.waits - a.waits; d.early = b.early - a.early; d.woke_write = b.woke_write - a.woke_write; d.timeouts = b.timeouts - a.timeouts;
    d.timeouts_missed = b.timeouts_missed - a.timeouts_missed; d.passthrough = b.passthrough - a.passthrough; d.decode_miss = b.decode_miss - a.decode_miss;
    d.notify_overlap = b.notify_overlap - a.notify_overlap; d.notify_signal = b.notify_signal - a.notify_signal; d.notify_filtered = b.notify_filtered - a.notify_filtered;
    d.wait_ns = b.wait_ns - a.wait_ns;
    for (int i = 0; i < 4; i++) d.site_waits[i] = b.site_waits[i] - a.site_waits[i];
    return d;
}
static void show(const char* what, const ps3_jobwait_stats& d, double lat_ms)
{
    printf("  %-34s latency %8.3f ms | waits %llu (token %llu aab8.1 %llu aab8.2 %llu aa14 %llu) woke %llu timeout %llu missed %llu early %llu | notify overlap %llu signal %llu filtered %llu | passthrough %llu\n",
           what, lat_ms, (unsigned long long)d.waits, (unsigned long long)d.site_waits[0], (unsigned long long)d.site_waits[1], (unsigned long long)d.site_waits[2],
           (unsigned long long)d.site_waits[3], (unsigned long long)d.woke_write, (unsigned long long)d.timeouts, (unsigned long long)d.timeouts_missed,
           (unsigned long long)d.early, (unsigned long long)d.notify_overlap, (unsigned long long)d.notify_signal, (unsigned long long)d.notify_filtered,
           (unsigned long long)d.passthrough);
}

// five SPUs finish their lane at staggered times; the guest waits in the real loop
static void scenario_staggered(Fn fn, bool atomic_writers, const char* name, bool first = false)
{
    const uint16_t ticket = 5;
    const int idx = 0;
    setup(ticket, idx, fn == B43C ? 0 : ticket, 0);           // func_0054CE30's ticket is the row header (+ table entries)
    if (fn == B43C) { for (int i = 5; i < 7; i++) p16(ROW(idx) + 2 + 2 * i, ticket); }   // only lanes 0..4 are outstanding
    if (fn != B43C) { for (int i = 5; i < 7; i++) p16(ROW(idx) + 2 + 2 * i, ticket); }
    if (fn == AAB8) { /* phase 2 polls the other row: header 3, lanes 0 until the last SPU */
        p16(ROW(1), 3); for (int i = 0; i < 7; i++) p16(ROW(1) + 2 + 2 * i, i < 5 ? 0 : 3);
    }
    const ps3_jobwait_stats s0 = stats();
    std::atomic<uint64_t> t_last_write{0}, t_first_write{0}, t_last_begin{0};
    std::vector<std::thread> w;
    const uint64_t t0 = now_ns() + 3000000;   // 3 ms in: the guest is certainly parked
    for (int s = 0; s < 5; s++) {
        w.emplace_back([&, s] {
            spin_until(t0 + (uint64_t)s * 700000);
            if (t_first_write == 0) t_first_write = now_ns();
            { uint64_t b = now_ns(), o = t_last_begin; while (b > o && !t_last_begin.compare_exchange_weak(o, b)) { } }
            if (atomic_writers) {
                spu_set_lane(s, idx, s, ticket);
                if (fn == AAB8) spu_set_lane(s, 1, s, 3);
            } else {
                // DMA writers write whole rows: lanes of the earlier SPUs are carried in the staged row
                uint16_t cur[7]; for (int i = 0; i < 7; i++) cur[i] = g16(ROW(idx) + 2 + 2 * i);
                uint8_t* ls = jw_spu_ls(g_spu[s].c) + LSA_ROW; ls[0] = (uint8_t)(g16(ROW(idx)) >> 8); ls[1] = (uint8_t)g16(ROW(idx));
                cur[s] = ticket;
                for (int i = 0; i < 7; i++) { ls[2 + 2 * i] = (uint8_t)(cur[i] >> 8); ls[3 + 2 * i] = (uint8_t)cur[i]; }
                jw_spu_put(g_spu[s].c, LSA_ROW, ROW(idx), 16);
                if (fn == AAB8) spu_set_lane(s, 1, s, 3);
            }
            t_last_write = std::max<uint64_t>(t_last_write, now_ns());
        });
    }
    const Run r = run_guest(fn, ticket, idx);
    for (auto& t : w) t.join();
    const ps3_jobwait_stats d = delta(s0, stats());
    const double lat = ms(r.t_return - t_last_begin);                // from the moment the LAST writer began its write
    show(name, d, lat);
    CHECK(r.done, "the guest loop did not complete");
    if (fn != AA14) CHECK(row_min(idx) >= ticket, "the loop returned before the lanes reached the ticket (min %u)", row_min(idx));
    CHECK(lat < 40.0, "never returned (%.1f ms)", lat);
    // the waits ended by a write, promptly; the 20 ms timeout never decided it
    if (long_timeout()) CHECK_WAKE(lat < 8.0, "the guest saw the completion %.2f ms after it (timeout is 20 ms): the wake did not arrive", lat);
    if (long_timeout()) CHECK_WAKE(d.woke_write >= 1, "no wait was ended by a write");
    CHECK_WAKE(d.timeouts_missed == 0, "a wait ended by timeout with the condition true: a writer went unnoticed (%llu)", (unsigned long long)d.timeouts_missed);
    // (after the first missed write the feature shortens its waits to 30 us for a while, so only the first scenario of
    // a no-call-site run still shows the full timeout; "no wake, no notify" holds throughout)
    if (first) CHECK_NOWAKE(lat > 8.0, "without call sites the wait should run to its 20 ms timeout, got %.2f ms", lat);
    if (first) CHECK_NOWAKE(d.timeouts_missed >= 1, "the missed write was not detected");
    CHECK_NOWAKE(d.woke_write == 0 && d.notify_overlap == 0, "a wake or a notify arrived although no call site exists");
    // blocked, not polling: a 20 ms timeout allows only a handful of waits in a run of a few ms
    CHECK(d.waits + d.early < 60, "polled %llu times in %.1f ms", (unsigned long long)(d.waits + d.early), ms(r.t_return - r.t_start));
}

// the lost-wake race: the final write lands at a random moment around the guest's arm -> park window
static void scenario_race(int trials)
{
    const uint16_t ticket = 5;
    const ps3_jobwait_stats s0 = stats();
    std::atomic<int> go{0}, quit{0}, delay_us{0};
    std::atomic<uint64_t> t_write_start{0}, t_write_end{0};
    std::thread writer([&] {
        int seen = 0;
        while (!quit) {
            if (go.load(std::memory_order_acquire) == seen) continue;
            seen = go.load(std::memory_order_acquire);
            spin_until(now_ns() + (uint64_t)delay_us.load() * 1000ull);
            t_write_start = now_ns();
            spu_set_lanes_atomic(0, 0, ticket);                          // the last lane(s): everything done in one commit
            t_write_end = now_ns();
            go.store(-seen, std::memory_order_release);                  // done (negative) so the next trial's value differs
            seen = -seen;
        }
    });
    uint64_t worst = 0, sum = 0; int late = 0, bad = 0; uint32_t rng = 12345;
    for (int t = 0; t < trials; t++) {
        setup(ticket, 0, 0, 0);
        rng = rng * 1664525u + 1013904223u;
        delay_us = (int)((rng >> 8) % 300);                              // 0..300 us: straddles the guest's arm time
        const int cur = go.load();
        go.store(std::abs(cur) + 1, std::memory_order_release);
        const Run r = run_guest(B43C, ticket, 0);
        while (go.load(std::memory_order_acquire) > 0) { }                // writer finished its commit
        const uint64_t lat = r.t_return > t_write_start ? r.t_return - t_write_start : 0;
        worst = std::max(worst, lat); sum += lat;
        if (lat > 8000000) { late++; if (late <= 6) printf("  late trial %d: latency %.3f ms, writer's own write took %.3f ms (start->end), delay %d us\n", t, ms(lat), ms(t_write_end - t_write_start), delay_us.load()); }
        if (!r.done || row_min(0) < ticket) bad++;
    }
    quit = 1; go.store(1 << 30); writer.join();
    const ps3_jobwait_stats d = delta(s0, stats());
    printf("  race x%d: mean latency %.3f ms, worst %.3f ms, late(>8ms) %d | waits %llu woke %llu timeout %llu missed %llu early %llu\n", trials,
           ms(sum / (uint64_t)trials), ms(worst), late, (unsigned long long)d.waits, (unsigned long long)d.woke_write, (unsigned long long)d.timeouts,
           (unsigned long long)d.timeouts_missed, (unsigned long long)d.early);
    CHECK(bad == 0, "%d trials returned before the lanes reached the ticket or did not complete", bad);
    CHECK_WAKE(late == 0, "%d of %d trials were decided by the 20 ms timeout: a wake was lost", late, trials);
    CHECK_WAKE(d.timeouts_missed == 0, "unnotified writes: %llu", (unsigned long long)d.timeouts_missed);
    CHECK_NOWAKE(d.woke_write == 0 && d.notify_overlap == 0, "a wake or a notify arrived although no call site exists");
}

// a decode that does not make sense is declined and counted, and the plain sleep runs
static void scenario_decode_miss()
{
    const ps3_jobwait_stats s0 = stats();
    ppu_context* c = new_ctx();
    c->thread_id = 1;
    const uint32_t site_lrs[] = { 0x0038B4F4u, 0x0038AA7Cu, 0x0038ABDCu, 0x0038AB6Cu };
    for (uint32_t lr : site_lrs) {
        for (int i = 0; i < 32; i++) c->gpr[i] = 0x12;       // garbage in every register: sync ptr 0x12 is below the guest image
        c->gpr[3] = 1; c->gpr[11] = 0x8D; c->lr = lr;
        const uint64_t t = now_ns();
        lv2_syscall(c);
        CHECK(now_ns() - t < 50000000ull, "the plain sleep took too long");
    }
    c->gpr[3] = 1; c->gpr[11] = 0x8D; c->lr = 0x00123456;     // not a poll site at all
    lv2_syscall(c);
    c->gpr[3] = 5000; c->gpr[11] = 0x8D; c->lr = 0x0038B4F4u; // a long sleep from a site address: not a poll, left alone
    const uint64_t t = now_ns(); lv2_syscall(c);
    CHECK(now_ns() - t >= 4000000ull, "a 5 ms usleep returned in %.2f ms", ms(now_ns() - t));
    const ps3_jobwait_stats d = delta(s0, stats());
    printf("  decode miss: passthrough %llu decode_miss %llu waits %llu\n", (unsigned long long)d.passthrough, (unsigned long long)d.decode_miss, (unsigned long long)d.waits);
    CHECK(d.decode_miss >= 4, "decode misses %llu", (unsigned long long)d.decode_miss);
    CHECK(d.waits == 0, "a wait was entered on garbage registers");
    free(c);
}

// sanity of the oracle itself: func_0038ABF8 (the non-blocking token check the scans call) agrees with the wake condition
static void scenario_oracle()
{
    int bad = 0;
    for (int t = 0; t < 200; t++) {
        const uint16_t ticket = (uint16_t)(1 + t % 9);
        setup(ticket, 0, 0, 0);
        for (int i = 0; i < 7; i++) p16(ROW(0) + 2 + 2 * i, (uint16_t)((t * 7 + i * 3) % 12));
        ppu_context* c = new_ctx();
        c->gpr[3] = Q; c->gpr[4] = TOK;
        func_0038ABF8(c);
        const bool guest_done = (c->gpr[3] & 0xFF) != 0;
        const bool mirror = row_min(0) >= ticket;
        if (guest_done != mirror) bad++;
        free(c);
    }
    CHECK(bad == 0, "the mirrored condition disagreed with func_0038ABF8 in %d of 200 rows", bad);
}

static uint64_t thread_cpu_ns() { timespec ts; clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts); return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec; }

// no writer for 60 ms: a few parks, not thousands of polls; the guest still gets control back every T.
// Reports the guest thread's CPU time over the wait (host-side figure: x86 Linux, not Horizon).
static double idle_wait(const char* tag, bool check, int wait_ms = 60)
{
    setup(5, 0, 0, 0);
    const ps3_jobwait_stats s0 = stats();
    std::thread w([wait_ms] { spin_until(now_ns() + (uint64_t)wait_ms * 1000000ull); spu_set_lanes_atomic(1, 0, 5); });
    const uint64_t c0 = thread_cpu_ns();
    const Run r = run_guest(B43C, 5, 0);
    const uint64_t c1 = thread_cpu_ns();
    w.join();
    const ps3_jobwait_stats d = delta(s0, stats());
    show(tag, d, ms(r.t_return - r.t_start));
    printf("  %s: guest thread CPU %.3f ms over a %.1f ms wait (%.2f%% of a core)\n", tag, ms(c1 - c0), ms(r.t_return - r.t_start),
           100.0 * (double)(c1 - c0) / (double)(r.t_return - r.t_start));
    if (check) {
        CHECK(r.done, "not completed");
        CHECK_WAKE(d.waits + d.early <= 8, "%llu parks in 60 ms with a 20 ms timeout", (unsigned long long)(d.waits + d.early));
        CHECK_WAKE(d.timeouts >= 2 && d.timeouts_missed == 0, "timeouts %llu missed %llu", (unsigned long long)d.timeouts, (unsigned long long)d.timeouts_missed);
    }
    return 100.0 * (double)(c1 - c0) / (double)(r.t_return - r.t_start);
}
static void scenario_idle_wait() { idle_wait("idle 60 ms (T = 20 ms)", true); }

// the toggle off: the old sleep, the feature never touches anything
static void scenario_off()
{
    setup(5, 0, 0, 0);
    std::thread w([] { spin_until(now_ns() + 5000000ull); spu_set_lanes_atomic(0, 0, 5); });
    const Run r = run_guest(B43C, 5, 0);
    w.join();
    const ps3_jobwait_stats d = stats();
    printf("  off: completed %d in %.2f ms, stats waits %llu early %llu passthrough %llu\n", r.done, ms(r.t_return - r.t_start),
           (unsigned long long)d.waits, (unsigned long long)d.early, (unsigned long long)d.passthrough);
    CHECK(r.done, "the plain loop did not complete");
    CHECK(d.waits == 0 && d.early == 0 && d.woke_write == 0, "the feature acted while off");
    CHECK(__atomic_load_n(&g_ps3_jw_armed, __ATOMIC_RELAXED) == 0, "armed while off");
    idle_wait("off: old usleep(1) polls over 60 ms", false);
}

// every SPU context does its first GETLLAR / PUTLLC / PUT now (slot claims, lazy configuration), so that no scenario's
// latency includes one-time initialisation
static void warm_up_spus()
{
    const uint32_t scratch = 0x00440000u;
    for (int s = 0; s < 8; s++) {
        uint8_t* ls = jw_spu_ls(g_spu[s].c);
        jw_spu_getllar(g_spu[s].c, LSA_LINE, scratch);
        ls[LSA_LINE] = (uint8_t)s;
        jw_spu_putllc(g_spu[s].c, LSA_LINE, scratch);
        jw_spu_put(g_spu[s].c, LSA_ROW, scratch + 0x80, 16);
    }
}

int main(int argc, char** argv)
{
    setvbuf(stdout, nullptr, _IOLBF, 0);
    std::string mode = argc > 1 ? argv[1] : "on";
    int trials = 3000;
    for (int i = 2; i < argc; i++) {
        if (!strcmp(argv[i], "--expect-wake")) g_expect_wake = true;
        else if (!strcmp(argv[i], "--expect-nowake")) g_expect_nowake = true;
        else if (!strcmp(argv[i], "--trials") && i + 1 < argc) trials = atoi(argv[++i]);
    }
    vm_base = (uint8_t*)mmap(nullptr, 0x100010000ull, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (vm_base == MAP_FAILED) { perror("mmap"); return 2; }
    lv2_init_syscalls();      // the real syscall table: sys_timer_usleep is reached through it
    for (int i = 0; i < 8; i++) g_spu[i].c = jw_spu_new(i);
    warm_up_spus();

    if (mode == "on") {
        ps3_jobwait_configure(1, 20000, 15, 0);
        printf("mode on: timeout 20 ms, writers: real SPU channel writes; guest: lifted loops\n");
        printf("[1] oracle\n");                 scenario_oracle();
        printf("[2] func_0038B43C, atomic (PUTLLC) writers\n");   scenario_staggered(B43C, true, "token wait, PUTLLC writers", true);
        printf("[3] func_0038B43C, DMA PUT writers\n");           scenario_staggered(B43C, false, "token wait, PUT writers");
        printf("[4] func_0038AA14 (func_0054CE30)\n");            scenario_staggered(AA14, true, "aa14, PUTLLC writers");
        printf("[5] func_0038AAB8, both phases\n");               scenario_staggered(AAB8, true, "aab8, PUTLLC writers");
        printf("[6] idle wait\n");              scenario_idle_wait();
        printf("[7] decode misses\n");          scenario_decode_miss();
        printf("[8] lost-wake race, %d trials\n", g_expect_wake || !g_expect_nowake ? trials : 12);
        scenario_race(g_expect_wake || !g_expect_nowake ? trials : 12);
    } else if (mode == "off") {
        printf("mode off: PS3_MAIN_JOBWAIT unset\n");
        scenario_off();
    } else if (mode == "miss") {
        // PS3_MAIN_JOBWAIT=1 but the guest only ever sleeps from an address that is not a poll site: the MISS line must
        // name it (the log line is checked by run_jobwait_tests.sh)
        printf("mode miss: usleep(1) from lr 0x00123456 for 2.5 s\n");
        ppu_context* c = new_ctx();
        const uint64_t end = now_ns() + 2500000000ull;
        uint64_t n = 0;
        while (now_ns() < end) { c->gpr[3] = 1; c->gpr[11] = 0x8D; c->lr = 0x00123456; lv2_syscall(c); n++; }
        const ps3_jobwait_stats d = stats();
        printf("  %llu usleeps, passthrough %llu waits %llu\n", (unsigned long long)n, (unsigned long long)d.passthrough, (unsigned long long)d.waits);
        CHECK(d.waits == 0 && d.passthrough >= n, "only passthrough expected");
        free(c);
    } else if (mode == "env") {
        printf("mode env: PS3_MAIN_JOBWAIT=%s\n", getenv("PS3_MAIN_JOBWAIT") ? getenv("PS3_MAIN_JOBWAIT") : "(unset)");
        scenario_staggered(B43C, true, "token wait, env-configured");
        if (getenv("JW_TEST_RACE")) {
            const uint32_t t0 = ps3_jobwait_timeout_us(0);
            uint32_t t1 = t0;
            for (int round = 0; round < 6 && t1 == t0; round++) {      // a busy host may finish most trials before the guest parks
                scenario_race(atoi(getenv("JW_TEST_RACE")));
                t1 = ps3_jobwait_timeout_us(0);
            }
            printf("  timeout of the token site: %u us before, %u us after (every wait ended by a write)\n", t0, t1);
            CHECK_WAKE(t1 > t0 && t1 <= 2000, "the timeout did not grow (%u -> %u)", t0, t1);
        }
        if (getenv("JW_TEST_LONG_MS")) idle_wait("long idle (counter lines)", false, atoi(getenv("JW_TEST_LONG_MS")));
    }
    printf("RESULT %s: %d checks passed, %d failed\n", g_fail ? "FAIL" : "PASS", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
