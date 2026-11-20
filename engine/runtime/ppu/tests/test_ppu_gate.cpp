/*
 * test_ppu_gate: the PPU_MM_GATE header (one published gate object, one-compare range test) against
 * the PPU_MM header it replaces, and both against a plain model of the out-of-line accessors.
 *
 * Built and run by test_ppu_gate.py, which lifts the two headers with the real generator code
 * (PPU_MM_GATE unset / set), compiles test_ppu_gate_old.cpp / test_ppu_gate_new.cpp against them
 * and links this file, under ASan+UBSan.
 *
 * For random gate states (diagnostic armed or not, mapping size 0 / small / large, other gcm
 * window base, reserved lines, page map as spu_coh_pmap_init fills it) and random and edge
 * addresses of every width, with garbage above bit 31 of the address:
 *   loads    both give the value the out-of-line accessor (the reference) gives;
 *   stores   both leave the memory and the notification log the reference leaves, and both log the
 *            same TOC watch hits;
 *   range    the new test is inside the old one, and equal to it from 8 bytes up (an access run).
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <vector>
#include <random>

#include "ppu_mm_gate.h"

/* ---- what the lifted header reads at run time ---------------------------------------------- */
extern "C" {
uint8_t* vm_base;
int vm_inline_ok;
uint32_t ppu_vm_size;
uint32_t ppu_hle_inject_base;
static int s_armed_flag;
extern int* const g_spu_coh_armed;            /* const objects have internal linkage in C++ unless declared extern first */
int* const g_spu_coh_armed = &s_armed_flag;
static unsigned char s_bitmap[1u << 22];
extern unsigned char* const g_spu_coh_bitmap;
unsigned char* const g_spu_coh_bitmap = s_bitmap;
__attribute__((aligned(64))) unsigned char g_ppu_st_pmap[1u << 20];
ppu_mm_gate g_ppu_mm_gate;
unsigned char g_ppu_toc_ok[16384];
int ppu_toc_fold_register(uint32_t, uint32_t, const unsigned char*, uint64_t) { return 0; }

uint8_t  old_rd8(uint64_t); uint16_t old_rd16(uint64_t); uint32_t old_rd32(uint64_t); uint64_t old_rd64(uint64_t);
void old_wr8(uint64_t, uint8_t); void old_wr16(uint64_t, uint16_t); void old_wr32(uint64_t, uint32_t); void old_wr64(uint64_t, uint64_t);
int old_in(uint32_t, uint32_t); void old_take(uint64_t*, int64_t*, uint32_t*);
uint8_t  new_rd8(uint64_t); uint16_t new_rd16(uint64_t); uint32_t new_rd32(uint64_t); uint64_t new_rd64(uint64_t);
void new_wr8(uint64_t, uint8_t); void new_wr16(uint64_t, uint16_t); void new_wr32(uint64_t, uint32_t); void new_wr64(uint64_t, uint64_t);
int new_in(uint32_t, uint32_t); void new_take(uint64_t*, int64_t*, uint32_t*);
}

/* the TOC window of the lift (PPU_TOC_LO / PPU_TOC_HI of the generated header) */
static const uint32_t TOC_LO = 0x009D3730u, TOC_HI = 0x009D68D0u;

/* ---- effects log --------------------------------------------------------------------------- */
struct Eff {
    int kind;      /* 1 special store, 2 notify, 3 toc hit */
    uint32_t ea, n;
    uint64_t v;
    bool operator==(const Eff& o) const { return kind == o.kind && ea == o.ea && n == o.n && v == o.v; }
};
static std::vector<Eff> g_log;
static long g_slow;

static bool bit_set(uint32_t ea) { const uint32_t line = ea >> 7; return (s_bitmap[line >> 3] >> (line & 7)) & 1u; }

extern "C" void ppu_store_coh_notify(uint32_t ea, uint32_t n) { g_log.push_back({2, ea, n, 0}); }
extern "C" void ppu_store_pm_recheck(uint32_t ea, uint32_t n) { if (bit_set(ea)) g_log.push_back({2, ea, n, 0}); }
extern "C" void ppu_toc_write_hit(uint32_t ea, uint32_t n) { g_log.push_back({3, ea, n, 0}); }

/* ---- the reference accessors (what the runtime's out-of-line ones do, minus diagnostics) ------ */
static bool special_ea(uint32_t ea, uint32_t n, bool load32)
{
    if (ea < 0x10000u || ea >= 0xE0000000u) return true;                    /* null page, raw SPU windows */
    if (load32 && ea == ppu_hle_inject_base + 0x2008u) return true;         /* the gcm ref-poll word */
    if (ppu_vm_size && (uint64_t)ea + n > ppu_vm_size) return true;         /* out of the mapping */
    return false;
}
static uint64_t magic(uint32_t ea, uint32_t n) { return (0x9E3779B97F4A7C15ull * ((uint64_t)ea * 16u + n + 1u)) >> 3; }
static uint64_t mem_read_be(uint32_t ea, uint32_t n)
{
    uint64_t v = 0;
    for (uint32_t i = 0; i < n; i++) v = (v << 8) | vm_base[(uint64_t)ea + i];
    return v;
}
static uint64_t ref_read(uint32_t ea, uint32_t n)
{
    const uint64_t mask = n == 8 ? ~0ull : ((1ull << (8 * n)) - 1);
    return special_ea(ea, n, n == 4) ? (magic(ea, n) & mask) : mem_read_be(ea, n);
}
static void mem_write_be(uint32_t ea, uint32_t n, uint64_t v)
{
    for (uint32_t i = 0; i < n; i++) vm_base[(uint64_t)ea + i] = (uint8_t)(v >> (8 * (n - 1 - i)));
}
static void ref_write(uint32_t ea, uint32_t n, uint64_t v)
{
    if (special_ea(ea, n, false)) { g_log.push_back({1, ea, n, v}); return; }
    mem_write_be(ea, n, v);
    if (bit_set(ea)) g_log.push_back({2, ea, n, 0});
}
extern "C" {
uint8_t  vm_read8(uint64_t a)  { g_slow++; return (uint8_t)ref_read((uint32_t)a, 1); }
uint16_t vm_read16(uint64_t a) { g_slow++; return (uint16_t)ref_read((uint32_t)a, 2); }
uint32_t vm_read32(uint64_t a) { g_slow++; return (uint32_t)ref_read((uint32_t)a, 4); }
uint64_t vm_read64(uint64_t a) { g_slow++; return ref_read((uint32_t)a, 8); }
void vm_write8(uint64_t a, uint8_t v)   { g_slow++; ref_write((uint32_t)a, 1, v); }
void vm_write16(uint64_t a, uint16_t v) { g_slow++; ref_write((uint32_t)a, 2, v); }
void vm_write32(uint64_t a, uint32_t v) { g_slow++; ref_write((uint32_t)a, 4, v); }
void vm_write64(uint64_t a, uint64_t v) { g_slow++; ref_write((uint32_t)a, 8, v); }
}

/* ---- the page map as spu_coh_pmap_init fills it ----------------------------------------------- */
static void fill_pmap(uint32_t hi, uint32_t wlo, uint32_t whi)
{
    memset(g_ppu_st_pmap, 0, sizeof g_ppu_st_pmap);
    /* pages with a reserved line carry bit 1 (value 2) before the fill, as coh_mark_line sets it */
    for (uint32_t p = 0; p < (1u << 20); p++) {
        const uint32_t w0 = p << 12;
        bool any = false;
        for (uint32_t l = 0; l < 32 && !any; l++) any = bit_set(w0 + (l << 7));
        if (any) g_ppu_st_pmap[p] = 2;
    }
    if (!vm_inline_ok) { memset(g_ppu_st_pmap, 0, sizeof g_ppu_st_pmap); return; }   /* runtime: no fill */
    const uint32_t lo = 0x10000u;
    const uint32_t p0 = (uint32_t)(((uint64_t)lo + 4095u) >> 12);
    const uint32_t p1 = hi > 4096u + 7u ? (hi - 7u) >> 12 : 0u;
    for (uint32_t p = p0; p < p1; p++) {
        const uint64_t a = (uint64_t)p << 12;
        const int watched = whi > wlo && a < whi && a + 4096u > wlo;
        if (g_ppu_st_pmap[p] == 0) g_ppu_st_pmap[p] = watched ? 4u : 1u;
    }
}

/* ---- a test ------------------------------------------------------------------------------------ */
static std::mt19937_64 rng(0x5eed1234abcdull);
static uint32_t rnd32() { return (uint32_t)rng(); }
static long g_checks, g_fail, g_fast_old[2], g_fast_new[2];
static bool g_skip_old;   /* a mapping under 0x10008 bytes: the old header's span wraps (a latent flaw, never reached) */

#define FAILF(...) do { g_fail++; if (g_fail < 40) { fprintf(stderr, "FAIL: " __VA_ARGS__); fprintf(stderr, "\n"); } } while (0)

typedef uint64_t (*rd_fn)(uint64_t);
static uint64_t old_r(int n, uint64_t a) { switch (n) { case 1: return old_rd8(a); case 2: return old_rd16(a); case 4: return old_rd32(a); default: return old_rd64(a); } }
static uint64_t new_r(int n, uint64_t a) { switch (n) { case 1: return new_rd8(a); case 2: return new_rd16(a); case 4: return new_rd32(a); default: return new_rd64(a); } }
static void old_w(int n, uint64_t a, uint64_t v) { switch (n) { case 1: old_wr8(a, (uint8_t)v); break; case 2: old_wr16(a, (uint16_t)v); break; case 4: old_wr32(a, (uint32_t)v); break; default: old_wr64(a, v); } }
static void new_w(int n, uint64_t a, uint64_t v) { switch (n) { case 1: new_wr8(a, (uint8_t)v); break; case 2: new_wr16(a, (uint16_t)v); break; case 4: new_wr32(a, (uint32_t)v); break; default: new_wr64(a, v); } }

static void fill_window(uint32_t ea, uint32_t seed)
{
    /* 48 bytes around ea (ea may be near either end of the 32-bit space: clamp) */
    const uint64_t lo = ea >= 16 ? ea - 16 : 0;
    std::mt19937_64 r(seed ^ ((uint64_t)ea << 17));
    for (uint64_t i = 0; i < 48 && lo + i < 0x100000000ull + 16; i++) vm_base[lo + i] = (uint8_t)r();
}
static void snap_window(uint32_t ea, uint8_t* out)
{
    const uint64_t lo = ea >= 16 ? ea - 16 : 0;
    for (uint64_t i = 0; i < 48; i++) out[i] = vm_base[lo + i];
}

static void one_config(int cfg)
{
    /* random gate state */
    static const uint32_t sizes[] = {0, 0, 0, 0x20010000u, 0x10000u, 0x10007u, 0x10008u, 0x10010u, 0x30000u, 0x4000000u,
                                     0xDFFFF000u, 0xE0000000u, 0xF0000000u, 0x8000u, 0xFFFFFFFFu};
    vm_inline_ok = (rnd32() % 8) != 0;
    ppu_vm_size = (rnd32() % 4 == 0) ? (rnd32() | 0x10000u) : sizes[rnd32() % (sizeof sizes / sizeof sizes[0])];
    static const uint32_t bases[] = {0x20000000u, 0x03000000u, 0x10000u, 0xDFF00000u, 0x00C00000u};
    ppu_hle_inject_base = (rnd32() % 3 == 0) ? ((rnd32() % 0xDFF0u) << 16) : bases[rnd32() % 5];
    /* reserved lines: a few anywhere, some beside the addresses tested below */
    memset(s_bitmap, 0, sizeof s_bitmap);
    s_armed_flag = 1;
    std::vector<uint32_t> hot = {0, 0xFFF8, 0x10000, 0x10008, 0x1FFF8, ppu_hle_inject_base + 0x2008u, ppu_hle_inject_base,
                                 TOC_LO, TOC_LO - 4, TOC_HI - 4, TOC_HI, 0xDFFFF000u, 0xDFFFFFF8u, 0xDFFFFFF0u, 0xE0000000u, 0xE0000008u,
                                 0xFFFFFFF8u, 0x00C00000u, 0x20000000u, 0x7FFFFFF8u};
    const uint32_t hi = (ppu_vm_size != 0 && ppu_vm_size < 0xE0000000u) ? ppu_vm_size : 0xE0000000u;
    for (int d = -12; d <= 12; d++) { hot.push_back(hi + d); hot.push_back(hi - 8 + d); hot.push_back(hi - 0x1000 + d); }
    for (int i = 0; i < 40; i++) hot.push_back(rnd32());
    for (uint32_t h : hot)
        if ((rnd32() & 3) == 0) { const uint32_t line = h >> 7; s_bitmap[line >> 3] |= (unsigned char)(1u << (line & 7)); }
    g_skip_old = ppu_vm_size != 0 && ppu_vm_size < 0x10008u;
    fill_pmap(hi, TOC_LO, TOC_HI);
    g_ppu_mm_gate = ppu_mm_gate_compute(vm_base, vm_inline_ok, ppu_vm_size, ppu_hle_inject_base);

    /* the entry copies */
    { uint64_t ov, nv; int64_t os, ns; uint32_t op, np;
      old_take(&ov, &os, &op); new_take(&nv, &ns, &np);
      if (ov != (uint64_t)(uintptr_t)vm_base || nv != ov) FAILF("cfg %d: vb old %llx new %llx", cfg, (unsigned long long)ov, (unsigned long long)nv);
      if (op != ppu_hle_inject_base + 0x2008u || np != op) FAILF("cfg %d: poll old %x new %x", cfg, op, np);
      const bool sane_size = ppu_vm_size == 0 || ppu_vm_size >= 0x10008u;
      if (!vm_inline_ok && (os != 0 || ns != 0)) FAILF("cfg %d: armed gate but span old %lld new %lld", cfg, (long long)os, (long long)ns);
      if (vm_inline_ok && sane_size && ns + 7 != os) FAILF("cfg %d: span new %lld old %lld", cfg, (long long)ns, (long long)os);
      if (vm_inline_ok && !sane_size && ns != 0) FAILF("cfg %d: tiny mapping %x gives span %lld", cfg, ppu_vm_size, (long long)ns);
      g_checks += 3; }

    /* the range predicate */
    for (uint32_t h : hot) for (uint32_t n = 1; n <= 64; n = n < 8 ? n * 2 : n + 7) {
        const int o = old_in(h, n), w = new_in(h, n);
        g_checks++;
        if (w && !o && !(ppu_vm_size && ppu_vm_size < 0x10008u)) FAILF("cfg %d: in(%08x,%u) new accepts what old rejects", cfg, h, n);
        if (n >= 8 && o != w && (ppu_vm_size == 0 || ppu_vm_size >= 0x10008u)) FAILF("cfg %d: in(%08x,%u) old %d new %d (equal from 8 bytes)", cfg, h, n, o, w);
        const bool sane = ppu_vm_size == 0 || ppu_vm_size >= 0x10008u;   /* a mapping under 0x10008 bytes: the new gate keeps everything out of line */
        if (!sane && w) FAILF("cfg %d: in(%08x,%u) accepted with a %x-byte mapping", cfg, h, n, ppu_vm_size);
        if (sane && n < 8 && o && !w) {
            const uint32_t x = h - 0x10000u;
            const uint32_t spanold = vm_inline_ok ? (hi - 0x10000u) : 0;
            if (!(x + 8 > spanold)) FAILF("cfg %d: in(%08x,%u) narrowed away from the end (x %x span %x)", cfg, h, n, x, spanold);
        }
    }

    /* loads and stores */
    for (uint32_t h : hot) for (int n = 1; n <= 8; n *= 2) {
        const uint32_t seed = rnd32();
        const uint64_t hiA = (rnd32() & 1) ? ((uint64_t)rnd32() << 32) : 0;   /* garbage above bit 31 */
        /* ---- load */
        for (int al = 0; al < 2; al++) {
            uint32_t ea = al ? (h & ~(uint32_t)(n - 1)) : h;   /* aligned and as drawn */
            if (ea > 0xFFFFFFFFu - 8u && ea + 8u != 0 && (uint64_t)ea + 16 > 0x100000000ull) { /* mapping ends 16 past 4 GiB */ }
            fill_window(ea, seed);
            const uint64_t a = ea | hiA;
            const uint64_t want = ref_read(ea, n);
            g_log.clear(); long s0 = g_slow;
            const uint64_t ro = old_r(n, a); const long so = g_slow - s0; auto lo = g_log; g_log.clear();
            s0 = g_slow;
            const uint64_t rn = new_r(n, a); const long sn = g_slow - s0; auto ln = g_log; g_log.clear();
            g_checks += 2;
            if (!g_skip_old && ro != want) FAILF("cfg %d: old load%d %08x got %llx want %llx", cfg, n * 8, ea, (unsigned long long)ro, (unsigned long long)want);
            if (rn != want) FAILF("cfg %d: new load%d %08x got %llx want %llx", cfg, n * 8, ea, (unsigned long long)rn, (unsigned long long)want);
            if ((!g_skip_old && !lo.empty()) || !ln.empty()) FAILF("cfg %d: load%d %08x logged effects", cfg, n * 8, ea);
            if (!vm_inline_ok && ((!g_skip_old && !so) || !sn)) FAILF("cfg %d: load%d %08x: diagnostic armed but fast path taken (old slow %ld new slow %ld)", cfg, n * 8, ea, so, sn);
            if (!g_skip_old && sn == 0 && so != 0) FAILF("cfg %d: load%d %08x new fast where old slow", cfg, n * 8, ea);
            g_fast_old[0] += so == 0; g_fast_old[1]++; g_fast_new[0] += sn == 0; g_fast_new[1]++;
        }
        /* ---- store */
        for (int al = 0; al < 2; al++) {
            uint32_t ea = al ? (h & ~(uint32_t)(n - 1)) : h;
            const uint64_t v = rng();
            const uint64_t vmask = n == 8 ? ~0ull : ((1ull << (8 * n)) - 1);
            const uint64_t a = ea | hiA;
            /* model */
            uint8_t pre[48], model[48], wo[48], wn[48];
            fill_window(ea, seed ^ 0x77);
            snap_window(ea, pre);
            std::vector<Eff> mlog;
            memcpy(model, pre, 48);
            {
                const uint64_t lo = ea >= 16 ? ea - 16 : 0;
                const bool pm_fast = g_ppu_st_pmap[ea >> 12] == 1;
                if (!pm_fast && (uint32_t)(ea - (TOC_LO - (uint32_t)n + 1u)) < (TOC_HI - TOC_LO + (uint32_t)n - 1u)) mlog.push_back({3, ea, (uint32_t)n, 0});
                if (special_ea(ea, n, false)) mlog.push_back({1, ea, (uint32_t)n, v & vmask});
                else {
                    for (int i = 0; i < n; i++) model[ea - lo + i] = (uint8_t)((v & vmask) >> (8 * (n - 1 - i)));
                    if (bit_set(ea)) mlog.push_back({2, ea, (uint32_t)n, 0});
                }
            }
            memcpy(vm_base + (ea >= 16 ? ea - 16 : 0), pre, 48);
            g_log.clear(); long s0 = g_slow; old_w(n, a, v); const long so = g_slow - s0; snap_window(ea, wo); auto lo = g_log; g_log.clear();
            memcpy(vm_base + (ea >= 16 ? ea - 16 : 0), pre, 48);
            s0 = g_slow; new_w(n, a, v); const long sn = g_slow - s0; snap_window(ea, wn); auto ln = g_log; g_log.clear();
            g_checks += 4;
            if (!g_skip_old && memcmp(wo, model, 48)) FAILF("cfg %d: old store%d %08x memory differs from the model", cfg, n * 8, ea);
            if (memcmp(wn, model, 48)) FAILF("cfg %d: new store%d %08x memory differs from the model", cfg, n * 8, ea);
            if (!g_skip_old && lo != mlog) FAILF("cfg %d: old store%d %08x effects (%zu) differ from the model (%zu)", cfg, n * 8, ea, lo.size(), mlog.size());
            if (ln != mlog) FAILF("cfg %d: new store%d %08x effects (%zu) differ from the model (%zu)", cfg, n * 8, ea, ln.size(), mlog.size());
            if (!vm_inline_ok && ((!g_skip_old && !so) || !sn)) FAILF("cfg %d: store%d %08x: diagnostic armed but fast path taken", cfg, n * 8, ea);
        }
    }
}

int main(int argc, char** argv)
{
    const int configs = argc > 1 ? atoi(argv[1]) : 600;
    if (argc > 2) rng.seed(strtoull(argv[2], 0, 0));
    /* 4 GiB + a little: every 32-bit guest address, and 16 bytes past it */
    vm_base = (uint8_t*)mmap(NULL, 0x100000000ull + 4096, PROT_READ | PROT_WRITE,
                             MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (vm_base == MAP_FAILED) { perror("mmap"); return 2; }

    for (int c = 0; c < configs; c++) {
        one_config(c);
        /* give the pages back: windows are scattered over 4 GiB */
        if ((c & 31) == 31) madvise(vm_base, 0x100000000ull, MADV_DONTNEED);
    }
    /* the gate for a mapping that is not there yet */
    { ppu_mm_gate g = ppu_mm_gate_compute(NULL, 1, 0, 0x20000000u);
      if (g.span != 0 || g.vb != NULL) FAILF("gate without a guest memory base has span %u", g.span); g_checks++; }
    { ppu_mm_gate g = ppu_mm_gate_compute(vm_base, 0, 0, 0x20000000u);
      if (g.span != 0) FAILF("gate with a diagnostic armed has span %u", g.span); g_checks++; }
    { ppu_mm_gate g = ppu_mm_gate_compute(vm_base, 1, 0, 0x20000000u);
      if (g.span != 0xE0000000u - 0x10007u || g.poll != 0x20002008u) FAILF("default gate span %x poll %x", g.span, g.poll); g_checks++; }

    printf("test_ppu_gate: %ld checks, %ld failures; loads on the fast path: old %ld/%ld new %ld/%ld\n", g_checks, g_fail,
           g_fast_old[0], g_fast_old[1], g_fast_new[0], g_fast_new[1]);
    return g_fail ? 1 : 0;
}
