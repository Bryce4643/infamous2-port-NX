// PS3_MAIN_SCAN_NATIVE, through the real path.
//
//   guest side : the four lifted job-scan functions of the live lift with their hook entries (hot.cpp, extracted verbatim:
//                func_0038ABF8, 00032F24, 00323D8C, 0029A8EC), called the way their callers call them
//   runtime    : ppu_loader.cpp as it is: the guest accessors (vm_read* out of line, the page map, the gate), the hook registry
//                (ppu_hook_register / ppu_hook_set / ppu_hook_exists), ppu_hook_call, ps3_indirect_call, spu_coh_pmap_init
//   hooks      : the header under test (ppu_scan_native.h, or a mutant of it) compiled into THIS TU in the namespace ppsn_t; its
//                ppu_scan_native_init (the same code ppu_run calls) installs them through the real registry
//
// Old versus new: every trial builds a guest world (objects, tokens, sync rows, job and entity objects, a list for the drain,
// a stack with live words around it), runs the lifted function with NO hook (the lifted code alone), restores the memory and runs it
// again with a random subset of the four hooks installed, and compares the whole context (gpr, fpr, vr, cr, lr, ctr, xer, ...), every
// byte of the world and the stack, and the log of the guest functions it called (their arguments and results).
//
// usage: test_scan_real <mode> [--trials N] [--seed S]
//   equiv    : the equivalence trials (default)                     [expects: all identical, hooks used]
//   nohook   : same, the hooks are never installed                  [negative control: must FAIL (hooks not used)]
//   swap     : hooks installed in the wrong slots                   [negative control: must FAIL (results differ)]
//   off      : PS3_MAIN_SCAN_NATIVE=0 from the environment           [no hook may run]
//   spin     : the drain waits for a writer thread (all pending)     [native idle scan; PS3_MAIN_SCAN_IDLE_SLEEP_US=n: with sleeps]
//   unit     : slot_to_object against the lifted rotate/mask formula, the vector row minimum against the scalar one
#include "ppu_recomp.h"
#include "ps3emu/ppu_hooks.h"
#include <algorithm>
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
#include <signal.h>
#include <unistd.h>

extern "C" {
uint8_t* vm_base;
extern int vm_inline_ok;
extern uint32_t ppu_vm_size;
extern uint32_t ppu_hle_inject_base;
void ppu_mm_gate_refresh(void);
void spu_coh_pmap_init(uint32_t lo, uint32_t hi, uint32_t wlo, uint32_t whi);
}
extern "C" void ppu_register_function(uint64_t addr, void (*fn)(ppu_context*));
extern "C" constinit PPU_THREAD_LOCAL void (*g_trampoline_fn)(void*);

// the header under test, in a private namespace with private entry points
#define ppsn ppsn_t
#define ppu_scan_native_init ppu_scan_native_init_t
#define ppu_scan_native_stats ppu_scan_native_stats_t
#define ppu_scan_native_report ppu_scan_native_report_t
#include SCAN_HEADER

void func_0038ABF8(ppu_context*);
void func_00032F24(ppu_context*);
void func_00323D8C(ppu_context*);
void func_0029A8EC(ppu_context*);
static void (*const kFn[4])(ppu_context*) = { func_0038ABF8, func_00032F24, func_00323D8C, func_0029A8EC };

static int g_pass, g_fail;
#define CHECK(cond, ...) do { if (cond) { g_pass++; } else { g_fail++; if (g_fail < 40) { printf("  FAIL %s:%d: %s -- ", __FILE__, __LINE__, #cond); printf(__VA_ARGS__); printf("\n"); } } } while (0)

// ------------------------------------------------------------------------------------------------ rng
struct Rng {
    uint64_t s;
    uint64_t next() { uint64_t z = (s += 0x9E3779B97F4A7C15ull); z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull; z = (z ^ (z >> 27)) * 0x94D049BB133111EBull; return z ^ (z >> 31); }
    uint32_t below(uint32_t n) { return (uint32_t)(next() % n); }
    bool chance(unsigned pct) { return below(100) < pct; }
};

// ------------------------------------------------------------------------------------------------ the guest world
static const uint32_t TB = 0x00508000u;                  // object table: slot s lives at TB + s * 0x180
static const uint32_t SYNCB = 0x00600000u, TOKB = 0x00700000u, JOBB = 0x00800000u, ENTB = 0x00B00000u, MGR = 0x00C00000u;
static const uint32_t TABP1 = 0x0099F698u, TABP2 = 0x009A8CB8u, CHAINP = 0x009A8C7Cu, CHAINH = 0x009A9000u;
static const uint32_t TOCV1 = 0x009D37B8u, TOCV2 = 0x009D3B44u;
static const uint32_t STK_LO = 0xD0F00000u, STK_SZ = 0x10000u;
static const uint32_t OBJV = ENTB + 0x2000, VT = ENTB + 0x2100, OPD = ENTB + 0x2200, CODE = 0x00ABC000u;
struct Reg { uint32_t base, size; };
static const Reg REG[] = { { TB - 0x3000, 0x6000 }, { SYNCB, 0x1000 }, { TOKB, 0x1000 }, { JOBB, 0x4000 }, { ENTB, 0x4000 },
                           { 0x0099F000, 0x1000 }, { 0x009A8000, 0x2000 }, { 0x009D3000, 0x1000 }, { MGR, 0x1000 },
                           { MGR + 0x40000u, 0x1000 }, { STK_LO, STK_SZ },
                           { 0x7000, 0x2000 } };      // the null-page stack of the out-of-range trials: the flat VM keeps what is stored there
static const int NREG = (int)(sizeof REG / sizeof REG[0]);

static void p8(uint32_t ea, uint8_t v) { vm_base[ea] = v; }
static void p16(uint32_t ea, uint16_t v) { vm_base[ea] = (uint8_t)(v >> 8); vm_base[ea + 1] = (uint8_t)v; }
static void p32(uint32_t ea, uint32_t v) { p16(ea, (uint16_t)(v >> 16)); p16(ea + 2, (uint16_t)v); }
static uint8_t g8(uint32_t ea) { return vm_base[ea]; }
static uint16_t g16(uint32_t ea) { return (uint16_t)((vm_base[ea] << 8) | vm_base[ea + 1]); }
static uint32_t g32(uint32_t ea) { return ((uint32_t)g16(ea) << 16) | g16(ea + 2); }

static void world_clear()
{
    for (const Reg& r : REG) memset(vm_base + r.base, 0, r.size);
    p32(TABP1, TB); p32(TABP2, TB); p32(CHAINP, CHAINH); p32(TOCV1, 0x009A75F8u); p32(TOCV2, 0x009B0C78u);
    p32(OBJV, VT); p32(VT + 0xA4, OPD); p32(VT + 0xB4, OPD); p32(OPD, CODE); p32(OPD + 4, 0x009DB730u);
}

struct Snap { std::vector<uint8_t> mem; };
static void snap_take(Snap& s) { s.mem.clear(); for (const Reg& r : REG) s.mem.insert(s.mem.end(), vm_base + r.base, vm_base + r.base + r.size); }
static void snap_put(const Snap& s) { size_t o = 0; for (const Reg& r : REG) { memcpy(vm_base + r.base, s.mem.data() + o, r.size); o += r.size; } }

// the rows of the SPU-written sync block, one object, one token
static int g_wait_bias = 0;                          // percent of rows built behind their ticket (the running case)
static void fill_row(Rng& g, uint32_t ea, uint32_t ticket)
{
    p16(ea, (uint16_t)g.next());
    uint16_t lane[7];
    uint32_t mode = g.below(8);
    if ((int)g.below(100) < g_wait_bias) mode = g.chance(50) ? 6 : 7;
    for (int i = 0; i < 7; i++) {
        switch (mode) {
        case 0: case 1: lane[i] = (uint16_t)std::min<uint32_t>(0xFFFF, ticket + g.below(3)); break;                  // done
        case 2: case 3: lane[i] = (uint16_t)std::min<uint32_t>(0xFFFF, ticket + 1 + g.below(5)); break;
        case 4: lane[i] = (uint16_t)g.next(); break;
        case 5: lane[i] = 0xFFFF; break;
        case 6: lane[i] = 0; break;
        default: lane[i] = (uint16_t)(ticket + g.below(3) - 1); break;                                               // around the ticket
        }
    }
    if (mode == 1 || mode == 3) { const int k = (int)g.below(7); lane[k] = (uint16_t)(ticket ? ticket - 1 - g.below(std::min<uint32_t>(ticket, 3)) : 0xFFFF); }   // one lane behind
    if (mode == 0 && g.chance(30)) lane[g.below(7)] = (uint16_t)ticket;
    for (int i = 0; i < 7; i++) p16(ea + 2 + 2 * (uint32_t)i, lane[i]);
}
static uint32_t pick_ticket(Rng& g)
{
    switch (g.below(6)) { case 0: return 0; case 1: return 1; case 2: return 0xFFFF; case 3: return 0x7FFF; default: return g.below(65536); }
}
struct Slot { uint32_t obj, sync, ticket; uint8_t gen; int idx; };
// slot idx: object at TB + idx * 0x180, its sync block k; the token's generation matches row 0, row 1, both or neither
static Slot make_slot(Rng& g, int idx, uint32_t ticket, int match /*0 none 1 row0 2 row1 3 both*/, int k = -1)
{
    Slot s; s.idx = idx; s.obj = (uint32_t)((int64_t)TB + (int64_t)idx * 0x180); s.ticket = ticket;
    s.gen = (uint8_t)(1 + g.below(250));
    if (k < 0) k = (int)g.below(4);
    s.sync = SYNCB + 0x100u * (uint32_t)k + (g.chance(8) ? 1u + g.below(7) : 0u);
    const uint8_t other = (uint8_t)(s.gen + 1 + g.below(200));
    p32(s.obj + 0x80, s.sync);
    p8(s.obj + 0xB8, (match & 1) ? s.gen : other);
    p8(s.obj + 0xD4, (match & 2) ? s.gen : (uint8_t)(other + 3));
    for (int r = 0; r < 2; r++) fill_row(g, s.sync + 0x40 + 16u * (uint32_t)r, ticket);
    return s;
}
static void make_token(uint32_t ea, int idx, uint8_t gen, uint32_t ticket) { p8(ea, (uint8_t)idx); p8(ea + 1, gen); p16(ea + 2, (uint16_t)ticket); }

// ------------------------------------------------------------------------------------------------ the guest functions the four call
static std::vector<uint64_t> g_log;
static std::vector<int> g_pending_nodes;           // drain trials: advance() completes these at the end of a pass
static uint32_t g_virt_ret;
static std::vector<std::pair<uint32_t, uint32_t>> g_pend_rows;   // (row ea, ticket) of the drain's pending nodes
static void advance_world();
extern "C" void scan_stub_effect(ppu_context* ctx, uint32_t addr)
{
    if (g_log.size() > 4000000) { fprintf(stderr, "RUNAWAY: a guest function called its callees more than 800000 times in one run\n"); fflush(stderr); _exit(3); }   // a mutant (or a bug) that makes the lifted loop endless
    g_log.push_back(addr); g_log.push_back(ctx->gpr[3]); g_log.push_back(ctx->gpr[4]); g_log.push_back(ctx->lr); g_log.push_back(ctx->gpr[1] & 0xFFFFFFFFull);
    ctx->gpr[3] = (ctx->gpr[3] + addr) * 0x2545F4914F6CDD1Dull >> 7;
    ctx->gpr[4] ^= addr; ctx->gpr[0] = addr;
    if (addr == 0x006976C0u) {
        static long passes = 0;
        if (++passes > 200000000 && getenv("SCAN_PROGRESS")) {
            fprintf(stderr, "[spin] drain pass %ld: list first=%08x last=%08x pend=%zu\n", passes, g32(MGR + 0x40144), g32(MGR + 0x40148), g_pend_rows.size());
            for (uint32_t N = g32(MGR + 0x40144), k = 0; N && k < 8; N = g32(N + 0x20), k++) fprintf(stderr, "  node %08x tok idx %d gen %02x tk %04x\n", N, (int8_t)g8(N + 0x18), g8(N + 0x19), g16(N + 0x1A));
            { const uint32_t N = g32(MGR + 0x40144); const int idx = (int8_t)g8(N + 0x18); const uint32_t obj = (uint32_t)((int64_t)TB + (int64_t)idx * 0x180);
              fprintf(stderr, "  obj %08x gen0 %02x gen1 %02x base %08x tab %08x\n", obj, g8(obj + 0xB8), g8(obj + 0xD4), g32(obj + 0x80), g32(TABP2));
              for (int r = 0; r < 2; r++) { const uint32_t ea = g32(obj + 0x80) + 0x40 + 16 * r; fprintf(stderr, "  row%d @%08x:", r, ea); for (int l = 0; l < 8; l++) fprintf(stderr, " %04x", g16(ea + 2 * l)); fprintf(stderr, "\n"); } }
            abort();
        }
        advance_world();
    }       // the end of a drain pass: the SPUs have made progress
}
static void test_virtual(ppu_context* ctx)
{
    g_log.push_back(0xABC000u); g_log.push_back(ctx->gpr[3]); g_log.push_back(ctx->gpr[4]); g_log.push_back(ctx->gpr[1] & 0xFFFFFFFFull);
    ctx->gpr[3] = g_virt_ret;
}

// ------------------------------------------------------------------------------------------------ bounded guest memory
// Only the regions above are mapped.  A guest pointer anywhere else (a garbage register, a table that is not there) takes a
// fault: the page is mapped zero-filled, at most DEMAND_MAX of them, and given back after every run, so that every run sees
// the same zeros and a runaway guest loop that stores through garbage fails fast instead of eating the machine's memory.
static const unsigned DEMAND_MAX = 4096;
static uint32_t g_dem[DEMAND_MAX]; static volatile unsigned g_ndem;
static void segv_demand(int, siginfo_t* si, void*)
{
    const uintptr_t a = (uintptr_t)si->si_addr, b = (uintptr_t)vm_base;
    if (a < b || a >= b + 0x100010000ull) { signal(SIGSEGV, SIG_DFL); return; }             // a real crash: the default action on return
    if (g_ndem >= DEMAND_MAX) { static const char m[] = "RUNAWAY: a guest loop touched more than 4096 pages outside the test's regions\n"; if (write(2, m, sizeof m - 1) < 0) {} _exit(3); }
    const uint32_t page = (uint32_t)((a - b) >> 12);
    mprotect(vm_base + ((uint64_t)page << 12), 4096, PROT_READ | PROT_WRITE);
    g_dem[g_ndem++] = page;
}
static void release_demand()
{
    for (unsigned i = 0; i < g_ndem; i++) { madvise(vm_base + ((uint64_t)g_dem[i] << 12), 4096, MADV_DONTNEED); mprotect(vm_base + ((uint64_t)g_dem[i] << 12), 4096, PROT_NONE); }
    g_ndem = 0;
}

// ------------------------------------------------------------------------------------------------ trials
struct Trial { int fn; ppu_context ctx; std::vector<std::pair<uint32_t, uint32_t>> nodes_sync; };

static void advance_world()
{
    for (auto& pr : g_pend_rows) for (int i = 0; i < 7; i++) p16(pr.first + 2 + 2 * (uint32_t)i, (uint16_t)std::min<uint32_t>(0xFFFF, pr.second + 1));
    g_pend_rows.clear();
}

static uint32_t pick_sp(Rng& g, uint32_t& pm_page_mode)
{
    uint32_t sp;
    pm_page_mode = 0;
    const uint32_t r = g.below(100);
    if (r < 2) sp = 0x00008000u + (g.below(0x100) & ~15u);                     // the null page: out of the gate range
    else if (r < 12) sp = STK_LO + 0x4000u + 0x1000u * g.below(4) - (g.below(0x1D0) & ~15u);   // a frame across a page boundary
    else sp = STK_LO + 0x2000u + (g.below(0xC000) & ~15u);
    if (g.chance(10)) pm_page_mode = 1 + g.below(2);                           // page map: not fast
    return sp;
}

static void rand_ctx(Rng& g, ppu_context& c)
{
    memset(&c, 0, sizeof c);
    for (int i = 0; i < 32; i++) { c.gpr[i] = g.next(); if (g.chance(50)) c.gpr[i] &= 0xFFFFFFFFull; }
    for (int i = 0; i < 32; i++) { const uint64_t a = g.next(); memcpy(&c.fpr[i], &a, 8); }
    for (int i = 0; i < 32; i++) { const uint64_t a = g.next(), b = g.next(); memcpy(&c.vr[i], &a, 8); memcpy((uint8_t*)&c.vr[i] + 8, &b, 8); }
    c.cr = (uint32_t)g.next(); c.lr = 0x10000u + (uint32_t)(g.next() & 0xFFFFC); c.ctr = g.next(); c.xer = 0; c.vscr = 0x00010000u;
    c.thread_id = 1;
    c.gpr[2] = g.chance(88) ? 0x009DB730ull : (uint64_t)(0x009DB730u + 16u * g.below(64));
}
static uint64_t hi_garbage(Rng& g, uint32_t v) { return g.chance(10) ? ((uint64_t)(uint32_t)g.next() << 32) | v : (uint64_t)v; }

static void build_trial(Rng& g, Trial& t, uint32_t& pm_mode, int forced_fn)
{
    world_clear();
    g_pend_rows.clear();
    t.fn = forced_fn >= 0 ? forced_fn : (int)g.below(4);
    g_wait_bias = t.fn == 1 ? 45 : t.fn == 2 ? 65 : 0;
    rand_ctx(g, t.ctx);
    uint32_t sp = pick_sp(g, pm_mode);
    if (t.fn == 3 && sp < 0x10000u) sp = STK_LO + 0x6000u;          // the drain keeps a cursor on the stack: with the stores dropped (null page) the lifted loop never ends
    t.ctx.gpr[1] = sp;
    if (t.fn == 3) t.ctx.gpr[2] = 0x009DB730ull;                      // the drain reads its tables through the TOC: with a wrong one the LIFTED loop walks garbage forever (it dirties pages until the cgroup kills it)
    g_virt_ret = g.below(3);
    const uint32_t tk = pick_ticket(g);
    const int idx = (int)g.below(64) - 32;
    const int match = (int)g.below(10) < 4 ? 1 : (int)g.below(10) < 6 ? 2 : (int)g.below(10) < 2 ? 3 : 0;
    if (g.chance(25)) t.ctx.gpr[27 + g.below(5)] = (uint64_t)STK_LO + g.below(STK_SZ);   // callee-saves that look like pointers
    switch (t.fn) {
    case 0: {                                                                       // func_0038ABF8(obj, token)
        Slot s = make_slot(g, idx, tk, match);
        const uint32_t tok = TOKB + 0x40u * g.below(32) + (g.chance(5) ? 1u : 0u);
        make_token(tok, idx, s.gen, tk);
        t.ctx.gpr[3] = hi_garbage(g, s.obj); t.ctx.gpr[4] = hi_garbage(g, tok);
        if (g.chance(5)) t.ctx.gpr[4] = (uint64_t)sp - 0x80 - 1 + g.below(3) * 8;       // a token whose generation byte is a frame word: aliasing
        if (g.chance(3)) t.ctx.gpr[3] = (uint64_t)sp - 0x80 - 0xB8 + 8 * g.below(2);   // an object whose generation byte is a frame word
        break; }
    case 1: case 2: {                                                               // func_00032F24(job) / func_00323D8C(entity)
        const uint32_t P = JOBB + 0x700u * g.below(8);
        Slot s = make_slot(g, idx, tk, match);
        const bool minus1 = g.chance(10);
        make_token(P + 0x610, minus1 ? -1 : idx, s.gen, tk);
        p8(P + 0x66C, g.chance(14) ? 0 : (uint8_t)(1 + g.below(9)));
        p32(P + 0x618, OBJV);                                                       // the count-0 path's virtual call
        if (g.chance(2)) p32(OBJV, 0);
        t.ctx.gpr[31] = g.next(); t.ctx.gpr[29] = g.next(); t.ctx.gpr[30] = g.next();
        if (t.fn == 1) {
            t.ctx.gpr[3] = hi_garbage(g, P);
            if (g.chance(4)) t.ctx.gpr[3] = (uint64_t)sp - 0x66C - 0x70 + 8 * g.below(3);        // the count byte inside the frame
            if (sp >= STK_LO && g.chance(5)) {      // the count byte IS a byte the saved LR lands on: the lifted order stores it, then loads it
                const uint32_t fb = sp - 0x90u, Pa = fb + 0xA0u - 0x66Cu;
                p8(fb + 0xA0u, 7);                  // what the word held before the call: a count that would send a naive native down the fast path
                make_token(fb + 0x44u, idx, s.gen, tk); p32(fb + 0x4Cu, OBJV);
                t.ctx.lr = 0x1234; t.ctx.gpr[3] = Pa;
            }
        }
        else {
            const uint32_t E = ENTB + 0x400u * g.below(4);
            p32(E, OBJV);
            p32(E + 0x190, g.chance(6) ? 0 : P);
            p32(E + 0x1D8, g.chance(12) ? 1 + g.below(3) : 0);
            p32(E + 0x1B4, g.chance(30) ? E : 0); p32(E + 0x1B8, g.chance(30) ? E : 0); p32(E + 0x1BC, g.chance(30) ? E : 0);
            t.ctx.gpr[3] = hi_garbage(g, E);
            if (g.chance(3)) t.ctx.gpr[3] = (uint64_t)sp - 0x1D8 - 0x40 + 8 * g.below(8);          // entity words inside the frames: aliasing
            if (sp >= STK_LO && g.chance(5)) {      // E+0x1D8 IS a word the lifted order has stored before it loads it (r1, r27, the saved LR: nonzero)
                const uint32_t fa = sp - 0xA0u, slots[3] = { fa, fa + 0x78u, fa + 0xB0u };
                const uint32_t sl = slots[g.below(3)] + 4u, Ea = sl - 0x1D8u;
                p32(Ea + 0x190u, P);                // zero before the call: a naive native reads "no virtual call" and goes on
                t.ctx.gpr[27] = 1 + g.below(1000); t.ctx.lr = 0x1234;
                t.ctx.gpr[3] = Ea;
            }
        }
        break; }
    default: {                                                                      // func_0029A8EC(manager)
        p32(MGR + 0x40000u + 0x144, 0);                                             // the list's first / last words at MGR+0x40144
        const int n = g.chance(8) ? 0 : 1 + (int)g.below(4);
        std::vector<uint32_t> nodes;
        for (int i = 0; i < n; i++) {                                               // distinct slots and sync blocks: no node shares a row
            const uint32_t N = TOKB + 0x80u * (uint32_t)i;
            const int ni = 4 * i - 6 + (int)g.below(3);
            const uint32_t ntk = pick_ticket(g);
            const uint32_t kind = g.below(10);                                      // 0 slot -1, 1-2 stale, 3-9 whatever the row says
            Slot s = make_slot(g, ni, ntk, kind < 3 ? 0 : 1 + (int)g.below(3), i);
            if (kind == 0) make_token(N + 0x18, -1, s.gen, ntk);
            else if (kind < 3) make_token(N + 0x18, ni, (uint8_t)(s.gen + 77), ntk);
            else make_token(N + 0x18, ni, s.gen, ntk);
            p32(N + 0x14, 0);
            nodes.push_back(N);
        }
        // what each node really is, from the memory just built: pending ones are finished by advance_world at the end of a pass
        bool any_ready = n == 0;
        for (uint32_t N : nodes) {
            const uint32_t tok = N + 0x18;
            const int idx = (int8_t)g8(tok);
            if (idx == -1) { any_ready = true; continue; }
            const uint32_t obj = (uint32_t)((int64_t)TB + (int64_t)idx * 0x180), gen = g8(tok + 1), tk = g16(tok + 2);
            int row = g8(obj + 0xB8) == gen ? 0 : g8(obj + 0xD4) == gen ? 1 : -1;
            if (row < 0) { any_ready = true; continue; }
            const uint32_t ea = g32(obj + 0x80) + 0x40 + 16u * (uint32_t)row;
            uint32_t mn = 0xFFFF; for (int l = 0; l < 7; l++) mn = std::min<uint32_t>(mn, g16(ea + 2 + 2 * (uint32_t)l));
            if (mn >= tk) any_ready = true; else g_pend_rows.push_back({ ea, tk });
        }
        if (getenv("SCAN_PROGRESS") && atol(getenv("SCAN_PROGRESS")) == 1) { fprintf(stderr, "  build: %zu nodes, ready %d, pend", nodes.size(), (int)any_ready); for (auto& pr : g_pend_rows) fprintf(stderr, " (%08x,%04x)", pr.first, pr.second); fprintf(stderr, "\n"); }
        if (!any_ready) make_token(nodes[0] + 0x18, -1, 1, 1);      // the idle scan needs one finished entry to hand over; the pending ones are finished by advance_world      // the drain needs one finished entry to end
        uint32_t prev = 0, first = 0;
        for (size_t i = 0; i < nodes.size(); i++) {
            const uint32_t N = nodes[i];
            p32(N + 0x20, i + 1 < nodes.size() ? nodes[i + 1] : 0);
            p32(N + 0x24, prev);
            if (!first) first = N;
            prev = N;
        }
        p32(MGR + 0x40000u + 0x144, first); p32(MGR + 0x40000u + 0x148, prev);
        t.ctx.gpr[3] = hi_garbage(g, MGR);
        break; }
    }
}

// registers, memory and the call log of one run
struct Result { ppu_context ctx; Snap mem; std::vector<uint64_t> log; };
static void set_pm(uint32_t sp, uint32_t mode)
{
    if (!mode) return;
    for (uint32_t a = (sp - 0x400) >> 12; a <= (sp + 0x100) >> 12; a++) if (a >= 0x10) g_ppu_st_pmap[a] = (unsigned char)(mode == 1 ? 0 : 2);
}
static void restore_pm(uint32_t sp, uint32_t mode)
{
    if (!mode) return;
    for (uint32_t a = (sp - 0x400) >> 12; a <= (sp + 0x100) >> 12; a++) if (a >= 0x10 && a < 0xE0000) g_ppu_st_pmap[a] = 1;
}
static void run_one(const Trial& t, const Snap& world, uint32_t pm_mode, Result& r)
{
    snap_put(world);
    r.ctx = t.ctx; g_log.clear();
    g_trampoline_fn = 0;
    set_pm((uint32_t)t.ctx.gpr[1], pm_mode);
    kFn[t.fn](&r.ctx);
    while (g_trampoline_fn) { void (*tf)(void*) = g_trampoline_fn; g_trampoline_fn = 0; tf(&r.ctx); }
    restore_pm((uint32_t)t.ctx.gpr[1], pm_mode);
    snap_take(r.mem); r.log = g_log;
    release_demand();
}

static std::string diff_results(const Result& a, const Result& b)
{
    char buf[512];
    for (int i = 0; i < 32; i++) if (a.ctx.gpr[i] != b.ctx.gpr[i]) { snprintf(buf, sizeof buf, "gpr[%d] %016llx vs %016llx", i, (unsigned long long)a.ctx.gpr[i], (unsigned long long)b.ctx.gpr[i]); return buf; }
    if (memcmp(&a.ctx, &b.ctx, sizeof a.ctx)) { snprintf(buf, sizeof buf, "ctx differs outside gpr (cr %08x/%08x lr %llx/%llx ctr %llx/%llx)", a.ctx.cr, b.ctx.cr, (unsigned long long)a.ctx.lr, (unsigned long long)b.ctx.lr, (unsigned long long)a.ctx.ctr, (unsigned long long)b.ctx.ctr); return buf; }
    size_t o = 0;
    for (const Reg& r : REG) {
        if (memcmp(a.mem.mem.data() + o, b.mem.mem.data() + o, r.size)) {
            size_t k = 0; while (a.mem.mem[o + k] == b.mem.mem[o + k]) k++;
            snprintf(buf, sizeof buf, "memory differs at 0x%08x: %02x vs %02x", r.base + (uint32_t)k, a.mem.mem[o + k], b.mem.mem[o + k]); return buf;
        }
        o += r.size;
    }
    if (a.log != b.log) { snprintf(buf, sizeof buf, "call log differs (%zu vs %zu words)", a.log.size(), b.log.size()); return buf; }
    return "";
}

static void set_hooks(unsigned mask, bool swap)
{
    for (int f = 0; f < 4; f++) {
        ppu_hook_fn fn = (mask >> f) & 1 ? ppsn_t::kHook[swap ? (f + 1) & 3 : f] : nullptr;
        ppu_hook_set(ppsn_t::kAddr[f], fn);
    }
}

static int equiv(uint64_t seed, long trials, bool nohook, bool swap)
{
    Rng g{seed};
    long diff = 0, ran[4] = {0, 0, 0, 0};
    uint64_t before[48], after[48];
    ppu_scan_native_stats_t(before);
    for (long n = 0; n < trials; n++) {
        Trial t; uint32_t pm_mode;
        if (getenv("SCAN_PROGRESS") && n % atol(getenv("SCAN_PROGRESS")) == 0) { fprintf(stderr, "[progress] trial %ld\n", n); }
        build_trial(g, t, pm_mode, (int)(n % 4));
        if (getenv("SCAN_ONLY") && n != atol(getenv("SCAN_ONLY"))) { g.below(15); continue; }
        if (getenv("SCAN_ONLY")) fprintf(stderr, "[only] trial %ld fn %d r1 %llx r3 %llx r4 %llx r2 %llx lr %llx pm %u virt %u\\n", n, t.fn, (unsigned long long)t.ctx.gpr[1], (unsigned long long)t.ctx.gpr[3], (unsigned long long)t.ctx.gpr[4], (unsigned long long)t.ctx.gpr[2], (unsigned long long)t.ctx.lr, pm_mode, g_virt_ret);
        Snap world; snap_take(world);
        std::vector<std::pair<uint32_t, uint32_t>> pend = g_pend_rows;
        Result a, b;
        if (getenv("SCAN_PROGRESS") && atol(getenv("SCAN_PROGRESS")) == 1) fprintf(stderr, "[progress] trial %ld fn %d run A\n", n, t.fn);
        set_hooks(0, false);
        run_one(t, world, pm_mode, a);
        g_pend_rows = pend;
        const unsigned mask = nohook ? 0u : 1u + g.below(15);
        if (getenv("SCAN_PROGRESS") && atol(getenv("SCAN_PROGRESS")) == 1) fprintf(stderr, "[progress] trial %ld run B mask %x\n", n, mask);
        set_hooks(mask, swap);
        run_one(t, world, pm_mode, b);
        set_hooks(0, false);
        ran[t.fn]++;
        const std::string d = diff_results(a, b);
        if (!d.empty()) {
            diff++;
            if (diff <= 8) printf("  trial %ld fn %d hooks %x: %s\n", n, t.fn, mask, d.c_str());
            if (getenv("SCAN_ONLY")) { fprintf(stderr, "log A:"); for (uint64_t w : a.log) fprintf(stderr, " %llx", (unsigned long long)w); fprintf(stderr, "\\nlog B:"); for (uint64_t w : b.log) fprintf(stderr, " %llx", (unsigned long long)w); fprintf(stderr, "\\n"); }
        }
    }
    ppu_scan_native_stats_t(after);
    CHECK(diff == 0, "%ld of %ld trials differ", diff, trials);
    // the hooks must have DONE the work (otherwise "identical" proves nothing)
    uint64_t d[48]; for (int i = 0; i < 48; i++) d[i] = after[i] - before[i];
    printf("  trials per function: %ld %ld %ld %ld; hook calls %llu %llu %llu %llu, native %llu %llu %llu %llu\n", ran[0], ran[1], ran[2], ran[3],
           (unsigned long long)d[0], (unsigned long long)d[1], (unsigned long long)d[2], (unsigned long long)d[3],
           (unsigned long long)d[4], (unsigned long long)d[5], (unsigned long long)d[6], (unsigned long long)d[7]);
    printf("  declines: abf8 %llu | 32f24: stack %llu alias %llu count0 %llu | 323d8c: stack %llu alias %llu count0 %llu virt %llu done %llu | abf8 early %llu done %llu wait %llu | drain nodes %llu\n",
           (unsigned long long)(d[8] + d[9] + d[10] + d[11] + d[12]), (unsigned long long)d[13], (unsigned long long)d[14], (unsigned long long)d[15],
           (unsigned long long)d[18], (unsigned long long)d[19], (unsigned long long)d[20], (unsigned long long)d[21], (unsigned long long)d[22],
           (unsigned long long)d[28], (unsigned long long)d[29], (unsigned long long)d[30], (unsigned long long)d[34]);
    const long q = trials / 4;
    CHECK(d[4] * 5 > (uint64_t)q, "func_0038ABF8 ran natively in %llu of ~%ld calls: the hook is not doing the work", (unsigned long long)d[4], q);
    CHECK(d[5] * 5 > (uint64_t)q, "func_00032F24 ran natively in %llu of ~%ld calls", (unsigned long long)d[5], q);
    CHECK(d[6] * 12 > (uint64_t)q, "func_00323D8C ran natively in %llu of ~%ld calls", (unsigned long long)d[6], q);
    CHECK(d[7] * 10 > (uint64_t)q, "func_0029A8EC ran through the idle scan in %llu of ~%ld calls", (unsigned long long)d[7], q);
    CHECK(d[28] > 0 && d[29] > 0 && d[30] > 0, "the row check saw early/done/wait outcomes %llu/%llu/%llu", (unsigned long long)d[28], (unsigned long long)d[29], (unsigned long long)d[30]);
    CHECK(d[13] > 0 || d[18] > 0, "no call took the stack-range decline");
    CHECK(d[15] > 0 && d[20] > 0 && d[21] > 0 && d[22] > 0, "the count0 / virtual / done declines were not all reached");
    return diff != 0;
}

// ------------------------------------------------------------------------------------------------ the drain waits for the SPUs
static int spin(uint64_t seed, int rounds)
{
    Rng g{seed};
    int bad = 0;
    for (int n = 0; n < rounds; n++) {
        Trial t; uint32_t pm;
        build_trial(g, t, pm, 3);
        // all pending: a list of 1-4 nodes, none finished; a writer thread finishes them one at a time
        world_clear();
        const int cnt = 1 + (int)g.below(4);
        std::vector<std::pair<uint32_t, uint32_t>> rows;
        uint32_t prev = 0, first = 0;
        std::vector<uint32_t> nodes;
        for (int i = 0; i < cnt; i++) {
            const uint32_t N = TOKB + 0x80u * (uint32_t)i, tk = 1 + g.below(60000);
            Slot s = make_slot(g, i + 1, tk, 1, i & 3);                    // slots 1..4: never -1, which would be a finished entry
            make_token(N + 0x18, i + 1, s.gen, tk);
            p8(s.obj + 0xB8, s.gen);
            const uint32_t ea = s.sync + 0x40;
            for (int l = 0; l < 7; l++) p16(ea + 2 + 2 * (uint32_t)l, (uint16_t)(tk - 1 - (uint32_t)l % 2));
            rows.push_back({ ea, tk });
            p32(N + 0x14, 0);
            nodes.push_back(N);
        }
        for (size_t i = 0; i < nodes.size(); i++) { p32(nodes[i] + 0x20, i + 1 < nodes.size() ? nodes[i + 1] : 0); p32(nodes[i] + 0x24, prev); if (!first) first = nodes[i]; prev = nodes[i]; }
        p32(MGR + 0x40000u + 0x144, first); p32(MGR + 0x40000u + 0x148, prev);
        t.ctx.gpr[3] = MGR; t.ctx.gpr[1] = STK_LO + 0x6000; t.ctx.gpr[2] = 0x009DB730ull;
        Snap world; snap_take(world);
        Result res[2];
        uint64_t st0[48], st1[48];
        for (int run = 0; run < 2; run++) {
            snap_put(world);
            g_pend_rows.clear();                                  // advance_world must not help: only the writer does
            set_hooks(run ? 15u : 0u, false);
            std::atomic<int> started{0};
            const uint32_t d0 = 200 + g.below(600), d1 = 100 + g.below(400);
            std::thread writer([&] {
                while (!started.load(std::memory_order_acquire)) std::this_thread::yield();
                std::this_thread::sleep_for(std::chrono::microseconds(d0));
                for (size_t i = 0; i < rows.size(); i++) {
                    std::atomic_thread_fence(std::memory_order_release);
                    for (int l = 0; l < 7; l++) p16(rows[i].first + 2 + 2 * (uint32_t)l, (uint16_t)(rows[i].second + (uint32_t)l % 2));
                    std::this_thread::sleep_for(std::chrono::microseconds(d1));
                }
            });
            if (getenv("SCAN_PROGRESS")) { const uint32_t N = nodes[0]; const int ix = (int8_t)g8(N + 0x18); const uint32_t ob = (uint32_t)((int64_t)TB + (int64_t)ix * 0x180); const uint32_t ea = g32(ob + 0x80) + 0x40;
                fprintf(stderr, "[spin] run %d start: node0 idx %d gen %02x tk %04x obj gens %02x %02x row0 @%08x lanes", run, ix, g8(N + 0x19), g16(N + 0x1A), g8(ob + 0xB8), g8(ob + 0xD4), ea); for (int l = 0; l < 7; l++) fprintf(stderr, " %04x", g16(ea + 2 + 2 * l)); fprintf(stderr, "\\n"); }
            ppu_scan_native_stats_t(st0);
            res[run].ctx = t.ctx; g_log.clear();
            started.store(1, std::memory_order_release);
            func_0029A8EC(&res[run].ctx);
            while (g_trampoline_fn) { void (*tf)(void*) = g_trampoline_fn; g_trampoline_fn = 0; tf(&res[run].ctx); }
            ppu_scan_native_stats_t(st1);
            writer.join();
            snap_take(res[run].mem);
            release_demand();
            // the log: completions only (the pass-end stub 006976C0 and the pop are pass-count dependent)
            for (size_t i = 0; i + 4 < g_log.size(); i += 5) if (g_log[i] == 0x00697720u) { res[run].log.push_back(g_log[i + 1]); res[run].log.push_back(g_log[i + 2]); }
            set_hooks(0, false);
        }
        const uint64_t passes = st1[32] - st0[32];
        if (getenv("SCAN_PROGRESS")) fprintf(stderr, "[spin] round %d: %d nodes, idle passes %llu, nodes scanned %llu, hook calls %llu\n", n, cnt, (unsigned long long)passes, (unsigned long long)(st1[34] - st0[34]), (unsigned long long)(st1[3] - st0[3]));
        // the stack scratch (the cursor of each lifted pass) and r0/r9.. temporaries depend on how many passes ran: compare the state the
        // function owns: callee-saves, r1, lr, and every byte of the world outside the stack
        std::string d;
        for (int i : { 1, 2, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31 }) if (res[0].ctx.gpr[i] != res[1].ctx.gpr[i]) { char b[80]; snprintf(b, sizeof b, "gpr[%d]", i); d = b; }
        if (res[0].ctx.lr != res[1].ctx.lr) d = "lr";
        size_t o = 0;
        for (const Reg& r : REG) {
            if (r.base != STK_LO && r.base != TOKB && r.base != MGR + 0x40000u && memcmp(res[0].mem.mem.data() + o, res[1].mem.mem.data() + o, r.size)) { char b[80]; snprintf(b, sizeof b, "memory in 0x%08x", r.base); d = b; }
            o += r.size;
        }
        { std::vector<uint64_t> l0 = res[0].log, l1 = res[1].log;     // pairs (r3, r4) of the completions, order-free
          auto key = [](const std::vector<uint64_t>& l) { std::vector<std::pair<uint64_t, uint64_t>> k; for (size_t i = 0; i + 1 < l.size(); i += 2) k.push_back({ l[i], l[i + 1] }); std::sort(k.begin(), k.end()); return k; };
          if (key(l0) != key(l1)) d = "completion set"; }
        if (!d.empty()) { bad++; if (bad < 6) printf("  round %d: %s differs (idle passes %llu)\n", n, d.c_str(), (unsigned long long)passes); }
        static uint64_t total_passes = 0; total_passes += passes;
        if (n == rounds - 1) {
            CHECK(total_passes > 0, "the native idle scan never ran a pass: nothing was waited for");
            printf("  idle passes in the hooked runs: %llu, sleeps %llu\n", (unsigned long long)total_passes, (unsigned long long)(st1[33]));
        }
    }
    CHECK(bad == 0, "%d of %d waits ended differently", bad, rounds);
    return bad != 0;
}

// ------------------------------------------------------------------------------------------------ unit checks
static uint64_t rlw64_ref(uint64_t rs, int sh, int mb, int me)       // ppc_rlw64 of the chunk preamble (insert = 0)
{
    uint32_t w = (uint32_t)rs; sh &= 31;
    uint32_t rw = sh ? ((w << sh) | (w >> (32 - sh))) : w;
    uint64_t r = ((uint64_t)rw << 32) | rw;
    int x = mb + 32, y = me + 32;
    uint64_t m = (x <= y) ? ((~0ull >> x) & (~0ull << (63 - y))) : ((~0ull >> x) | (~0ull << (63 - y)));
    return r & m;
}
static int unit()
{
    int bad = 0;
    Rng g{99};
    for (int idx = -128; idx < 128; idx++) {          // slot_to_object against the lifted rlwinm / subtract / add / rldicl
        const uint64_t r0 = (uint64_t)(int64_t)(int8_t)idx;
        for (int k = 0; k < 20; k++) {
            const uint32_t tab = (uint32_t)g.next();
            uint64_t r11 = rlw64_ref(r0, 9, 0, 22), r9 = rlw64_ref(r0, 7, 0, 24);
            r11 = r11 - r9;
            uint64_t r3 = r11 + tab; r3 = (uint32_t)r3;
            if (ppsn_t::slot_to_object(tab, idx) != (uint32_t)r3) { bad++; if (bad < 5) printf("  slot_to_object(%u, %d) = %08x, lifted %08x\n", tab, idx, ppsn_t::slot_to_object(tab, idx), (uint32_t)r3); }
        }
        if (ppsn_t::slot_to_object(0x508000u, idx) != (uint32_t)(0x508000 + idx * 0x180)) { bad++; printf("  slot_to_object is not idx*0x180 at %d\n", idx); }
    }
    CHECK(bad == 0, "%d slot_to_object differences", bad);
    return bad != 0;
}

// ------------------------------------------------------------------------------------------------ host timing (x86-64: not Horizon)
// A job that is still running (the case that repeats): func_0038ABF8 on its token, func_00032F24 on the job, func_00323D8C on the entity,
// lifted code alone against the native hooks, min of 7 rounds of 300000 calls.
static int bench()
{
    Rng g{7};
    world_clear();
    Slot s = make_slot(g, 5, 4000, 1, 0);
    for (int i = 0; i < 7; i++) p16(s.sync + 0x40 + 2 + 2 * (uint32_t)i, (uint16_t)(3990 + i));     // behind the ticket: running
    const uint32_t P = JOBB, E = ENTB;
    make_token(P + 0x610, 5, s.gen, 4000); p8(P + 0x66C, 1);
    make_token(TOKB, 5, s.gen, 4000);
    p32(E + 0x190, P); p32(E, OBJV); p32(OBJV, VT);
    ppu_context c; memset(&c, 0, sizeof c); c.thread_id = 1; c.gpr[2] = 0x009DB730ull;
    const uint32_t sp = STK_LO + 0x6000;
    const char* nm[3] = { "func_0038ABF8", "func_00032F24", "func_00323D8C" };
    for (int f = 0; f < 3; f++) {
        double best[2] = { 1e18, 1e18 };
        for (int mode = 0; mode < 2; mode++) {
            set_hooks(mode ? 15u : 0u, false);
            for (int round = 0; round < 7; round++) {
                const auto t0 = std::chrono::steady_clock::now();
                for (int n = 0; n < 300000; n++) {
                    c.gpr[1] = sp; c.lr = 0x1000;
                    c.gpr[3] = f == 0 ? s.obj : f == 1 ? P : E; c.gpr[4] = f == 0 ? TOKB : 0;
                    kFn[f](&c);
                }
                const double ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t0).count() / 300000.0;
                if (ns < best[mode]) best[mode] = ns;
            }
            CHECK(c.gpr[3] == (f == 0 ? 0u : 1u), "%s result %llu", nm[f], (unsigned long long)c.gpr[3]);
        }
        printf("  %-14s lifted %6.1f ns/call   native %6.1f ns/call   (%.2fx)\n", nm[f], best[0], best[1], best[0] / best[1]);
    }
    set_hooks(0, false);
    return 0;
}

int main(int argc, char** argv)
{
    std::string mode = argc > 1 ? argv[1] : "equiv";
    signal(SIGALRM, [](int) { static const char m[] = "WATCHDOG: the test ran too long (an endless guest loop)\n"; if (write(2, m, sizeof m - 1) < 0) {} _exit(4); });
    alarm(getenv("SCAN_WATCHDOG_S") ? (unsigned)atoi(getenv("SCAN_WATCHDOG_S")) : 150u);
    long trials = 20000; uint64_t seed = 1;
    for (int i = 2; i < argc; i++) {
        if (!strcmp(argv[i], "--trials") && i + 1 < argc) trials = atol(argv[++i]);
        else if (!strcmp(argv[i], "--seed") && i + 1 < argc) seed = strtoull(argv[++i], 0, 0);
    }
    vm_base = (uint8_t*)mmap(nullptr, 0x100010000ull, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (vm_base == MAP_FAILED) { perror("mmap"); return 2; }
    for (const Reg& r : REG) if (mprotect(vm_base + r.base, r.size, PROT_READ | PROT_WRITE)) { perror("mprotect"); return 2; }
    { struct sigaction sa; memset(&sa, 0, sizeof sa); sa.sa_sigaction = segv_demand; sa.sa_flags = SA_SIGINFO | SA_NODEFER; sigaction(SIGSEGV, &sa, 0); }
    vm_inline_ok = 1; ppu_vm_size = 0;
    ppu_mm_gate_refresh();
    spu_coh_pmap_init(0x10000u, 0xE0000000u, 0, 0);           // the page map ppu_run builds: 1 = the store fast path
    ppu_register_function(CODE, test_virtual);
    ppu_scan_native_init_t();                                  // the init ppu_run calls: reads the environment, installs through the registry
    printf("scan test, mode %s, %ld trials, seed %llu, header %s\n", mode.c_str(), trials, (unsigned long long)seed, SCAN_HEADER);
    for (int f = 0; f < 4; f++) CHECK(ppu_hook_exists(ppsn_t::kAddr[f]), "the lift has no hook slot at 0x%08X", ppsn_t::kAddr[f]);
    if (mode == "equiv") { unit(); equiv(seed, trials, false, false); }
    else if (mode == "nohook") equiv(seed, trials, true, false);
    else if (mode == "swap") equiv(seed, trials, false, true);
    else if (mode == "spin") spin(seed, (int)std::min<long>(trials, 400));
    else if (mode == "off") {
        set_hooks(0, false);                                   // init left them empty; make it certain nothing else installed one
        Rng g{seed}; uint64_t s0[48], s1[48]; ppu_scan_native_stats_t(s0);
        for (long n = 0; n < std::min<long>(trials, 2000); n++) { Trial t; uint32_t pm; build_trial(g, t, pm, (int)(n % 4)); Snap w; snap_take(w); Result r; run_one(t, w, pm, r); }
        ppu_scan_native_stats_t(s1);
        CHECK(s0[0] == s1[0] && s0[1] == s1[1] && s0[2] == s1[2] && s0[3] == s1[3], "a hook ran with PS3_MAIN_SCAN_NATIVE=0");
    } else if (mode == "unit") unit();
    else if (mode == "bench") bench();
    ppu_scan_native_report_t();
    printf("RESULT %s: %d checks passed, %d failed\n", g_fail ? "FAIL" : "PASS", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
