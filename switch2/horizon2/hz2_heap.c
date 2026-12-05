/* Switch 2 (kaiHEN) heap layout: see hz2_heap.h. */
#include "hz2_heap.h"
#include <switch.h>
#include <string.h>
#include <time.h>

#define HZ2_4G 0x100000000ull

__attribute__((weak)) const uint64_t hz2_guest_span_request = 0xE0000000ull;

uintptr_t hz2_heap_start, hz2_heap_end;
uintptr_t hz2_guest_base;
uint64_t  hz2_guest_span;
uintptr_t hz2_malloc_start, hz2_malloc_end;
uintptr_t hz2_spare_start, hz2_spare_end;
int       hz2_heap_from_loader;

extern size_t __nx_heap_size;

/* Replaces libounce's weak __libnx_initheap (nx/source/runtime/init.c). Runs before anything can
 * allocate and before _mallocInitialize, which hands [fake_heap_start, fake_heap_end) to mimalloc. */
void __libnx_initheap(void)
{
    void *addr = NULL;
    size_t size = 0;

    if (envHasHeapOverride()) {
        addr = envGetHeapOverrideAddr();
        size = envGetHeapOverrideSize();
        hz2_heap_from_loader = 1;
    } else {
        u64 available = 0, used = 0;
        if (__nx_heap_size == 0) {
            svcGetInfo(&available, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0);
            svcGetInfo(&used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0);
            if (available > used + 0x200000)
                size = (available - used - 0x200000) & ~(size_t)0x1FFFFF;
            if (size == 0)
                size = 0x2000000 * 16;
        } else {
            size = __nx_heap_size;
        }
        if (R_FAILED(svcSetHeapSize(&addr, size)))
            diagAbortWithResult(MAKERESULT(Module_Libnx, LibnxError_HeapAllocFailed));
    }

    extern char *fake_heap_start;
    extern char *fake_heap_end;
    const uintptr_t start = (uintptr_t)addr, end = (uintptr_t)addr + size;
    const uint64_t span = (hz2_guest_span_request + 0xFFFFull) & ~0xFFFFull;
    const uintptr_t window = (start + HZ2_4G - 1) & ~(uintptr_t)(HZ2_4G - 1);

    hz2_heap_start = start;
    hz2_heap_end = end;

    if (span == 0 || window < start || window + span > end) {
        /* Not enough heap for the window (applet mode, or a small heap override): everything goes
         * to malloc and the program reports it (hz2_guest_base == 0). */
        fake_heap_start = (char *)start;
        fake_heap_end = (char *)end;
        hz2_malloc_start = start;
        hz2_malloc_end = end;
        return;
    }

    hz2_guest_base = window;
    hz2_guest_span = span;
    const uint64_t low = window - start, high = end - (window + span);
    if (low >= high) {
        hz2_malloc_start = start;            hz2_malloc_end = window;
        hz2_spare_start = window + span;     hz2_spare_end = end;
    } else {
        hz2_malloc_start = window + span;    hz2_malloc_end = end;
        hz2_spare_start = start;             hz2_spare_end = window;
    }
    fake_heap_start = (char *)hz2_malloc_start;
    fake_heap_end = (char *)hz2_malloc_end;
}

uint32_t hz2_guest_zero(void)
{
    struct timespec a, b;
    if (!hz2_guest_base) return 0;
    clock_gettime(CLOCK_MONOTONIC, &a);
    memset((void *)hz2_guest_base, 0, hz2_guest_span);
    clock_gettime(CLOCK_MONOTONIC, &b);
    return (uint32_t)((b.tv_sec - a.tv_sec) * 1000 + (b.tv_nsec - a.tv_nsec) / 1000000);
}
