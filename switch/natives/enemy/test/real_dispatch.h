/* real_dispatch.h -- the engine's own dispatch code for the audio natives' tests (REAL_DISPATCH builds).
 *
 * The code between the anchors of extract_real_dispatch.py (the function registry, the native table and its matcher
 * spu_native_entry / spu_native_reloc_running, spu_lookup, spu_lifted_lookup) is cut out of engine/runtime/spu/spu_channels.c
 * and included here as it is. A test drives a lifted relocatable module the way the SPU runtime does:
 *
 *   rd_register_module(id, register_fn)   spu_begin_image(id); <module>_spu_recomp_register(); the reloc mark
 *                                         (relocmods_register.c: spu_begin_image / ..._register / spu_overlay_register_region_reloc)
 *   rd_make_resident(ctx, slot, ...)      what a GET that lands a relocatable module does to the context (ovl_try_source)
 *   rd_dispatch(ctx, pc)                  spu_lifted_lookup: finds the resident slot, spu_lookup(pc - lsa, image), sets
 *                                         ctx->code_base = the slot's load address; returns the lifted function to call
 *   the lifted function runs, reaches its hook, which calls the real spu_native_entry (matcher included).
 *
 * What is not the engine's: spu_slot_word_stale (the staleness compare of the slot's bytes against the module image: 0, the
 * test has no guest memory), spu_jobrec_no_lifted (job replay: 0). Neither has anything to do with the matcher. */
#ifndef REAL_DISPATCH_H
#define REAL_DISPATCH_H
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "spu_context.h"
#include "spu_helpers.h"

typedef void (*spu_lifted_fn)(spu_context*);
extern volatile int g_spu_jobrec_mode;
static inline int spu_jobrec_no_lifted(const spu_context* c) { (void)c; return 0; }
#define spu_slot_word_stale(c, s, l) 0

#include "real_dispatch.inc"

/* spu_overlay_register_region_reloc: the part that matters to the lookup (spu_channels.c: s_reloc_img[image_id] = 1) */
static void rd_mark_reloc(int image_id) { s_reloc_img[image_id] = 1; __atomic_add_fetch(&g_spu_reg_gen, 1, __ATOMIC_RELEASE); }

static void rd_register_module(int image_id, void (*register_fn)(void))
{
    spu_begin_image(image_id);
    register_fn();
    spu_begin_image(0);
    rd_mark_reloc(image_id);
}

/* a slot index for a test case: slot 0 mostly, any of the first eight now and then (the matcher scans them all) */
static unsigned rd_pick_slot(uint32_t r) { return (r & 3u) ? 0u : (r >> 2) % 8u; }

/* ovl_try_source, the `if (o->span)` branch: the five stores that make a relocatable module resident in `slot` */
static void rd_make_resident(spu_context* ctx, unsigned slot, int image_id, uint32_t lsa, uint32_t span, uint32_t ea)
{
    ctx->resident_code[slot].lsa = lsa;
    ctx->resident_code[slot].size = span;
    ctx->resident_code[slot].source_ea = ea;
    ctx->resident_code[slot].image_id = image_id;
    ctx->resident_code[slot].reloc = 1u;
    ctx->ib_gen++;
}

/* the ids a context of the audio SPURS group carries while a relocmod runs: image_id = the kernel's, resident_ovl = none
 * (neither is the relocmod's id, which only the resident_code slot carries) */
static void rd_kernel_ids(spu_context* ctx, int kernel_image, int policy_overlay)
{
    ctx->image_id = kernel_image;
    ctx->resident_ovl = policy_overlay;
}

/* spu_lifted_lookup, with the stale code_base a previous module left in the context */
static spu_lifted_fn rd_dispatch(spu_context* ctx, uint32_t pc)
{
    ctx->code_base = 0xDEAD0000u;
    return spu_lifted_lookup(ctx, pc);
}

/* the image match broken after a correct dispatch (negative controls): 0 = a code_base that is not the slot's load address,
 * 1 = the slot holds another image, 2 = the slot's load address is 0x10 above the code_base. In each the lifted function still runs
 * (its own branches do not read these), the native must not. */
static const char* const rd_break_name[3] = { "wrong code_base", "slot of another image", "slot 0x10 above the code_base" };
static void rd_break(spu_context* ctx, int variant, int image_id)
{
    if (variant == 0) { ctx->code_base += 0x400u; return; }
    for (unsigned s = 0; s < SPU_RESIDENT_CODE_SLOTS; s++)
        if (ctx->resident_code[s].image_id == image_id) {
            if (variant == 1) ctx->resident_code[s].image_id = image_id == 321 ? 320 : 321;
            else ctx->resident_code[s].lsa += 0x10u;
        }
}

static void rd_native_enable(int on) { s_native_on = on; }
static unsigned rd_native_ran(void) { return g_spu_native_ran; }
static unsigned rd_native_misses(uint32_t addr)
{
    unsigned m = 0;
    for (int i = 0; i < s_native_n; i++) if (s_native[i].addr == addr) m += s_native[i].misses;
    return m;
}
static unsigned rd_native_calls(uint32_t addr)
{
    unsigned m = 0;
    for (int i = 0; i < s_native_n; i++) if (s_native[i].addr == addr) m += s_native[i].calls;
    return m;
}
#endif
