/* trace_native.c -- host-only call recorder for the job 218 functions under study (NOT part of the port): registers a native for
 * each address in TRACE_ADDRS that records the entry registers and the local store before and after the lifted function
 * ran. Files: $TRACE_DIR/c_<addr>_<n>.bin = [u32 magic, u32 addr, u32 n, regs 128*16 bytes before, regs after, LS before, LS after]. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include "spu_context.h"
#include "spu_helpers.h"

int spu_native_register(int image_id, uint32_t addr, int (*fn)(spu_context*));
void (*spu_lookup(uint32_t addr, int image_id))(spu_context*);

static const uint32_t k_addrs[] = { TRACE_ADDRS };
#define NA (sizeof k_addrs / sizeof k_addrs[0])
static unsigned s_n[NA];
static _Thread_local int t_bypass;

static int entry(spu_context* ctx, int idx)
{
    if (t_bypass) return 0;
    const char* dir = getenv("TRACE_DIR");
    { const char* sel = getenv("TRACE_SEL"); char want[16]; snprintf(want, sizeof want, "%X", k_addrs[idx]);
      if (sel && !strstr(sel, want)) return 0; }
    const unsigned mx = getenv("TRACE_MAX") ? (unsigned)atoi(getenv("TRACE_MAX")) : 40;
    const unsigned n = __atomic_fetch_add(&s_n[idx], 1, __ATOMIC_RELAXED);
    if (!dir || n >= mx) return 0;
    void (*lifted)(spu_context*) = spu_lookup(k_addrs[idx], ctx->resident_ovl);
    if (!lifted) return 0;
    uint8_t* before = (uint8_t*)malloc(SPU_LS_SIZE);
    u128 g0[128];
    memcpy(before, ctx->ls, SPU_LS_SIZE);
    memcpy(g0, ctx->gpr, sizeof g0);
    const uint32_t r0 = ctx->gpr[0]._u32[0];
    const int32_t si = (int32_t)ctx->image_id;
    t_bypass = 1;
    ctx->host_depth++; lifted(ctx); spu_drain_call(ctx, r0); ctx->host_depth--;
    spu_img_restore(ctx, si);
    t_bypass = 0;
    char p[512];
    snprintf(p, sizeof p, "%s/c_%05X_%04u.bin", dir, k_addrs[idx], n);
    FILE* f = fopen(p, "wb");
    if (f) {
        uint32_t h[3] = { 0x54524331u, k_addrs[idx], n };
        fwrite(h, 4, 3, f); fwrite(g0, sizeof g0, 1, f); fwrite(ctx->gpr, sizeof g0, 1, f);
        if (!getenv("TRACE_NOLS")) { fwrite(before, SPU_LS_SIZE, 1, f); fwrite(ctx->ls, SPU_LS_SIZE, 1, f); }
        fclose(f);
    }
    free(before);
    ctx->pc = ctx->gpr[0]._u32[0];
    return 1;
}
#define E(i) static int entry##i(spu_context* c) { return entry(c, i); }
E(0) E(1) E(2) E(3) E(4) E(5) E(6) E(7)
static int (*const k_fn[8])(spu_context*) = { entry0, entry1, entry2, entry3, entry4, entry5, entry6, entry7 };
__attribute__((constructor)) static void trace_register(void)
{
    for (unsigned i = 0; i < NA && i < 8; i++) spu_native_register(218, k_addrs[i], k_fn[i]);
}
