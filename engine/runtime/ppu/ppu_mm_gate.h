/*
 * ps3recomp - the PPU_MM gate snapshot, published once for every lifted function
 *
 * A PPU_MM lift (tools/ppu_lifter.py PPU_MM=1) opens every lifted function with a copy of the
 * gates its guest loads test: the host base of guest memory, the inline range, and the gcm
 * ref-poll word.  The copy used to be read from six globals (vm_base, vm_inline_ok, ppu_vm_size,
 * ppu_hle_inject_base and the two coherence pointers), each through the GOT on the Switch's PIE
 * build: ~25 instructions at every function entry, plus the callee-saved registers that kept the
 * results alive.  A PPU_MM_GATE=1 lift reads one 16-byte object instead.  The runtime computes it
 * once, before any guest code runs (ppu_run), from exactly the values the old copy read.
 *
 * What the lifted loads test is the same:
 *   fast path  iff  (uint32_t)(ea - 0x10000) < span
 * where span is the old range minus 7 bytes: the old test was ea + n <= hi (hi = the end of the
 * inline range) for n = 1, 2, 4, 8; dropping n from the test makes it one compare, and it only
 * turns away the last 7 bytes below hi, which then take the out-of-line accessor (the reference
 * semantics; the fast path is only ever a shortcut to its result).  span is 0 -- every access
 * out of line -- while a memory diagnostic is armed (vm_inline_ok == 0), without a guest memory
 * base, or before the gate was first computed (the zero-initialised object).
 *
 * The inputs do not change while guest code runs (vm_inline_ok is decided by vm_diag() before
 * ppu_run starts guest code, ppu_vm_size by the host before it, vm_base by vm_init once,
 * ppu_hle_inject_base is a constant of the title), the same contract the per-function copy
 * relied on.  ppu_mm_gate_refresh() must be called again if any of them is changed afterwards.
 */
#ifndef PPU_MM_GATE_H
#define PPU_MM_GATE_H

#include <stdint.h>

/* The same text is emitted into ppu_recomp.h by a PPU_MM_GATE lift (tools/ppu_fastpath.py); whichever
 * comes first defines the type. */
#ifndef PPU_MM_GATE_DEFINED
#define PPU_MM_GATE_DEFINED
typedef struct __attribute__((aligned(16))) ppu_mm_gate {
    uint8_t* vb;      /* host base of guest memory (vm_base) */
    uint32_t span;    /* fast path iff (uint32_t)(ea - 0x10000) < span; 0 = never */
    uint32_t poll;    /* the gcm ref-poll word: 32-bit loads of it take the out-of-line accessor */
} ppu_mm_gate;
#endif

/* The gate the six-global copy of a PPU_MM lift stood for.  Pure: takes the values, reads nothing. */
static inline ppu_mm_gate ppu_mm_gate_compute(uint8_t* vm_base_, int inline_ok, uint32_t vm_size,
                                              uint32_t hle_inject_base)
{
    ppu_mm_gate g;
    /* the end of the inline range: the mapping's end when the host published one, capped before the
     * raw SPU windows at 0xE0000000 */
    const uint32_t hi = (vm_size != 0 && vm_size < 0xE0000000u) ? vm_size : 0xE0000000u;
    g.vb = vm_base_;
    /* hi - 0x10000 - 7: see above; a mapping too small to hold even one access stays out of line */
    g.span = (inline_ok && vm_base_ && hi > 0x10007u) ? hi - 0x10007u : 0u;
    g.poll = hle_inject_base + 0x2008u;
    return g;
}

#endif /* PPU_MM_GATE_H */
