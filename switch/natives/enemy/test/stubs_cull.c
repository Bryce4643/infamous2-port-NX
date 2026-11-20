/* stubs_cull.c: the runtime symbols the lifted tree walks (jobmod_8fd02a060da4_ef430 0x103B8, jobmod_cbb4b5c85d75_e59f8 0x6C64) refer to, for
 * test_cull.c. The walks' callees are replaced by the test's own functions (test_cull.c); the game callback (spu_indirect_branch) is the
 * test's too. What is left here is never reached: a call aborts and names itself. */
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#define STUB_ABORT(n) do { fprintf(stderr, "stub %s called: the cull test reached a runtime function it does not model\n", n); abort(); } while (0)

volatile int g_spu_direct = 1;
volatile int g_spu_const_bi = 0;
volatile int g_spu_jobrec_mode = 0;
uint8_t g_spu_stack_reset_hint[1024];
uint32_t g_spu_depth_max_pub = 1000;
int g_spu_drain_inline = 0, g_spu_fastch = 0, g_spu_rdch_inline = 0, g_spu_wrch_inline = 0;
int g_h_stop;

void spu_drain_call(void* c, uint32_t pc) { (void)c; (void)pc; /* the callee returned: nothing to drain */ }
void spu_halt(void* c) { (void)c; STUB_ABORT("spu_halt"); }
void spu_stop(void* c) { (void)c; STUB_ABORT("spu_stop"); }
void* spu_rdch(void* c, uint32_t ch) { (void)c; (void)ch; STUB_ABORT("spu_rdch"); return 0; }
void spu_wrch(void* c, uint32_t ch, void* v) { (void)c; (void)ch; (void)v; STUB_ABORT("spu_wrch"); }
void spu_wrch_cmd_fast(void* c, uint32_t v) { (void)c; (void)v; STUB_ABORT("spu_wrch_cmd_fast"); }
void spu_wrch_tagupd_fast(void* c, uint32_t v) { (void)c; (void)v; STUB_ABORT("spu_wrch_tagupd_fast"); }
