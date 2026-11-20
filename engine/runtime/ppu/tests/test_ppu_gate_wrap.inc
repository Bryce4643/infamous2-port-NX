/* test_ppu_gate: the lifted code's guest accessors of one ppu_recomp.h header, behind plain functions.
 * Included by test_ppu_gate_old.cpp and test_ppu_gate_new.cpp, each compiled with its own header on the
 * include path and its own PFX; see test_ppu_gate.py. */
#define PPU_NO_INLINE_LOADS   /* the out-of-line accessors are the harness's references */
#include "ppu_recomp.h"
#include <stdint.h>

#define CAT2(a, b) a##b
#define CAT(a, b) CAT2(a, b)
#define N(x) CAT(PFX, x)

extern "C" {
uint8_t  N(rd8)(uint64_t a)  { const ppu_mm m = ppu_mm_take(); return vm_read8_mm(&m, a); }
uint16_t N(rd16)(uint64_t a) { const ppu_mm m = ppu_mm_take(); return vm_read16_mm(&m, a); }
uint32_t N(rd32)(uint64_t a) { const ppu_mm m = ppu_mm_take(); return vm_read32_mm(&m, a); }
uint64_t N(rd64)(uint64_t a) { const ppu_mm m = ppu_mm_take(); return vm_read64_mm(&m, a); }
void N(wr8)(uint64_t a, uint8_t v)   { const ppu_mm m = ppu_mm_take(); vm_write8_mm(&m, a, v); }
void N(wr16)(uint64_t a, uint16_t v) { const ppu_mm m = ppu_mm_take(); vm_write16_mm(&m, a, v); }
void N(wr32)(uint64_t a, uint32_t v) { const ppu_mm m = ppu_mm_take(); vm_write32_mm(&m, a, v); }
void N(wr64)(uint64_t a, uint64_t v) { const ppu_mm m = ppu_mm_take(); vm_write64_mm(&m, a, v); }
/* the range predicate alone, for n = 1..64 */
int N(in)(uint32_t ea, uint32_t n) { const ppu_mm m = ppu_mm_take(); return vm_mm_in(&m, ea, n); }
/* the entry copy, as three words */
void N(take)(uint64_t* vb, int64_t* span, uint32_t* poll)
{
    const ppu_mm m = ppu_mm_take();
    *vb = (uint64_t)(uintptr_t)m.vb; *span = (int64_t)m.span; *poll = m.poll;
}
}
