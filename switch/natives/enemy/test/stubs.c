/* stubs.c: copied from switch/natives/audio/test/stubs.c; spu_drain_call does nothing (the audio test aborts there). */
/* The runtime symbols the lifted relocmod_0090ce80 refers to, for the replay test (none of them is reached by the loops under test:
 * a call aborts and names itself). The registry (spu_register_function ...) is the engine's own, see real_dispatch.h. No engine header here: the lifted module's own declarations (macros over inline helpers) differ. */
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#define STUB_ABORT(n) do { fprintf(stderr, "stub %s called: the replay test reached a runtime function it does not model\n", n); abort(); } while (0)

volatile int g_spu_direct = 1;
volatile int g_spu_const_bi = 0;
volatile int g_spu_jobrec_mode = 0;
uint8_t g_spu_stack_reset_hint[1024];
uint32_t g_spu_depth_max_pub = 1000;
int g_spu_drain_inline = 0, g_spu_fastch = 0, g_spu_rdch_inline = 0, g_spu_wrch_inline = 0;
int g_h_stop;

void spu_drain_call(void* c, uint32_t pc) { (void)c; (void)pc; /* the check run calls it after the lifted function returned: nothing to drain here */ }
void spu_halt(void* c) { (void)c; STUB_ABORT("spu_halt"); }
void spu_stop(void* c) { (void)c; STUB_ABORT("spu_stop"); }
void spu_indirect_branch(void* c) { (void)c; STUB_ABORT("spu_indirect_branch"); }
void* spu_rdch(void* c, uint32_t ch) { (void)c; (void)ch; STUB_ABORT("spu_rdch"); return 0; }
void spu_wrch(void* c, uint32_t ch, void* v) { (void)c; (void)ch; (void)v; STUB_ABORT("spu_wrch"); }
void spu_wrch_cmd_fast(void* c, uint32_t v) { (void)c; (void)v; STUB_ABORT("spu_wrch_cmd_fast"); }
void spu_wrch_tagupd_fast(void* c, uint32_t v) { (void)c; (void)v; STUB_ABORT("spu_wrch_tagupd_fast"); }
