/* Switch 2 (kaiHEN) heap layout for the port: the PS3 guest window carved out of the process heap.
 *
 * kaiHEN's syscall mask has no shared, transfer, process or code memory, and the process has no
 * system resource for svcMapPhysicalMemory (fastcars probe, 2026-11-14). All memory a homebrew
 * process gets is its heap, committed up front. The engine needs the guest window on a 4 GiB
 * boundary (GUEST_EA truncates host pointers to 32 bits), so __libnx_initheap is replaced: the
 * lowest 4 GiB-aligned span of HZ2 guest bytes inside the heap becomes the guest window, the
 * larger of the two pieces around it goes to malloc (libounce's mimalloc), and the smaller one
 * (hz2_spare_*) joins it as a second mimalloc arena once malloc is set up (hz2_spare_arena_bytes).
 */
#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Bytes of guest address space backed from guest address 0. Default 0xE0000000 (3.5 GiB): the
 * highest range inFAMOUS 2 touches is the PPU thread stacks at 0xD0000000. A program may define
 * this symbol to change it (it is read before main, in __libnx_initheap). */
extern const uint64_t hz2_guest_span_request;

extern uintptr_t hz2_heap_start, hz2_heap_end;     /* the whole heap the process received */
extern uintptr_t hz2_guest_base;                   /* guest address 0 (4 GiB aligned); 0 = no window */
extern uint64_t  hz2_guest_span;                   /* bytes backed from hz2_guest_base */
extern uintptr_t hz2_malloc_start, hz2_malloc_end; /* the piece given to malloc */
extern uintptr_t hz2_spare_start, hz2_spare_end;   /* the other piece (may be empty) */
extern int       hz2_heap_from_loader;             /* 1: the loader's heap override, 0: svcSetHeapSize */
extern uint64_t  hz2_spare_arena_bytes;            /* bytes of the spare piece mimalloc took as an arena */

/* Zero the guest window once (the loader's heap may hold an earlier program's data). Returns the
 * milliseconds it took. */
uint32_t hz2_guest_zero(void);

#ifdef __cplusplus
}
#endif
