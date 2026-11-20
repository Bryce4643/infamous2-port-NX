/* stubs.c -- what the rest of the title provides to the runtime files linked into the replay / recorder test exes.
 *
 * The earlier harness linked with --unresolved-symbols=ignore-all, so any of these would have been a NULL
 * reference had it ever been reached. They are defined here instead, and the link is strict (an unlisted
 * undefined symbol is a link error): the exe cannot silently depend on a part of the runtime that is not in it.
 * Each stub is a state the full exe is in for a replay: no SPU patch alternatives switched on (alternative 0 =
 * the original code), no PM-hle kernel selector, nothing from the GPU / PPU diagnostics. */
#include <stdint.h>
#include <stddef.h>

typedef struct spu_context spu_context;

/* spu_patch.h: SPU_PATCH_MAX 16 switches, all 0 = the original code (the recordings predate SPU patches) */
volatile uint8_t g_spu_patch[16];
int spu_patch_register(int slot, const char* name, const char* setting, const char* def, ...)
{
    (void)name; (void)setting; (void)def;
    return slot;
}

/* spu_workload.c: the taskset park / wake services of the HLE SPURS path (cellSpurs taskset waits); the lifted
 * WWS policy module and the libsre kernel never reach them in a job replay. Loud, not silent, if one is reached. */
#include <stdio.h>
#include <stdlib.h>
static void stub_reached(const char* what) { fprintf(stderr, "[replay stubs] %s reached: the replay exe has no taskset services\n", what); abort(); }
uint16_t spu_ef_bits_take(uint32_t obj) { (void)obj; stub_reached("spu_ef_bits_take"); return 0; }
int spu_taskset_wait_signal(uint32_t ts, uint32_t id) { (void)ts; (void)id; stub_reached("spu_taskset_wait_signal"); return 0; }
void spu_taskset_parked_add(uint32_t ts, uint32_t id, uint32_t w) { (void)ts; (void)id; (void)w; stub_reached("spu_taskset_parked_add"); }
void spu_taskset_parked_del(uint32_t ts, uint32_t id) { (void)ts; (void)id; stub_reached("spu_taskset_parked_del"); }
int spu_taskset_consume_wake(uint32_t ts) { (void)ts; stub_reached("spu_taskset_consume_wake"); return 0; }

/* spu_workload.c / spu_dma.h */
int g_cri_video_dma;

/* host_place.c: 0 = enough physical cores (the SPU spin-wait default) */
int ps3_host_core_scarce(void) { return 0; }

/* ps3_limits.c's stall watchdog */
unsigned cellGcm_flip_request_count(void) { return 0; }
int ppu_stall_snapshot(char* b, int n) { (void)b; (void)n; return 0; }
int gcm_stall_snapshot(char* b, int n) { (void)b; (void)n; return 0; }
int ppu_stall_host_where(char* b, int n) { (void)b; (void)n; return 0; }
int rsx_stall_snapshot(char* b, int n) { (void)b; (void)n; return 0; }

/* the Edge job module (ovl 223): the lifted file expects its three stage entries from the title's
 * zz_edge_native wrapper (memoisation / native skinning). Natives are OFF in the replay oracle: call the lift. */
#ifdef HAVE_EDGE_MODULE
void jobmod_d0d15ec83992_ea2a0_spu_func_00004448__lifted(spu_context*);
void jobmod_d0d15ec83992_ea2a0_spu_func_0000D0A8__lifted(spu_context*);
void jobmod_d0d15ec83992_ea2a0_spu_func_0000D030__lifted(spu_context*);
void jobmod_d0d15ec83992_ea2a0_spu_func_00004448(spu_context* c) { jobmod_d0d15ec83992_ea2a0_spu_func_00004448__lifted(c); }
void jobmod_d0d15ec83992_ea2a0_spu_func_0000D0A8(spu_context* c) { jobmod_d0d15ec83992_ea2a0_spu_func_0000D0A8__lifted(c); }
void jobmod_d0d15ec83992_ea2a0_spu_func_0000D030(spu_context* c) { jobmod_d0d15ec83992_ea2a0_spu_func_0000D030__lifted(c); }
#endif
