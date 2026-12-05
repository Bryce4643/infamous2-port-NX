/* Switch 2 (kaiHEN) replacement for switch/horizon/src/hz_mman.c: mmap / mprotect / munmap / madvise and the
 * hz_mman_* interface of hz_layer.h, on the guest window that hz2_heap.c carves out of the heap.
 *
 * The Switch 1 file put memory behind a reserved window in 2 MiB slabs with svcMapProcessCodeMemory +
 * svcMapProcessMemory; kaiHEN's syscall mask refuses both. Here the window is heap memory, committed from the
 * start: guest addresses [0, hz2_guest_span) are always readable and writable, so "commit" has nothing to do and
 * the Switch 1 build's unfinished commit-on-first-touch problem does not exist.
 *
 * What the engine asks for, and what it gets:
 *   - one huge anonymous mapping (the 4 GiB guest window plus slack to trim to a 4 GiB boundary: vm.h vm_init,
 *     main.cpp guest_vm_map_flat): hz2_guest_base, which is already on the boundary, so the engine's trim
 *     arithmetic keeps it and munmaps only the slack after it (a no-op here);
 *   - mprotect(PROT_READ|PROT_WRITE) as commit: 0 inside the backed span; past it ENOMEM, logged, because there
 *     is no memory there (the address range above the span belongs to malloc or the spare piece);
 *   - PROT_NONE guard pages: not applied (no faults reach homebrew under kaiHEN anyway);
 *   - a few small anonymous mappings: aligned heap blocks, as on Switch 1.
 */
#include <sys/mman.h>
#include <hz_layer.h>
#include <switch.h>
#include <errno.h>
#include <malloc.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "hz2_heap.h"

#define HZ2_4G 0x100000000ull
#define HZ_WINDOW_MIN_BYTES 0x40000000ull   /* an anonymous mapping this large is the guest window */
enum { HZ_SMALL_MAX = 64 };

static Mutex s_lock;
static bool s_window_given;
static struct { void *p; size_t len; } s_small[HZ_SMALL_MAX];
static uint64_t s_beyond_span;   /* commit requests past the backed span */

/* hz_layer.h: kept for hz_entry.c and its log lines. */
struct hz_precommit_range hz_mman_precommit[HZ_PRECOMMIT_MAX];
uint64_t hz_mman_precommit_failed;
uint64_t hz_mman_commit_cap = 0;     /* unused on Switch 2: the whole span is committed */
uint64_t hz_mman_stats[3];           /* committed bytes (the span), failed commits, 0 */

/* The window as the engine sees it: 4 GiB from the base, plus the slack it trims after the base. */
static bool in_window(uintptr_t a)       { return hz2_guest_base && a >= hz2_guest_base && a - hz2_guest_base < HZ2_4G; }
static bool in_window_slack(uintptr_t a) { return hz2_guest_base && a >= hz2_guest_base && a - hz2_guest_base < 2 * HZ2_4G; }
static bool backed(uintptr_t a, size_t len)
{
    return hz2_guest_base && a >= hz2_guest_base && a - hz2_guest_base + len <= hz2_guest_span;
}

int hz_mman_commit(void *address, size_t length)
{
    const uintptr_t a = (uintptr_t)address;
    if (!length || backed(a, length)) return 0;
    if (in_window(a)) {
        ++hz_mman_stats[1];
        if (s_beyond_span++ < 16)
            fprintf(stderr, "[hz2-memory] commit of guest 0x%08llx+0x%zx is past the backed span 0x%llx: "
                    "raise hz2_guest_span_request\n", (unsigned long long)(a - hz2_guest_base), length,
                    (unsigned long long)hz2_guest_span);
        errno = ENOMEM;
        return -1;
    }
    errno = EINVAL;
    return -1;
}

int hz_mman_query(const void *address, int *committed)
{
    const uintptr_t a = (uintptr_t)address;
    if (!in_window(a)) return 0;
    if (committed) *committed = backed(a, 1);
    return 1;
}

static void *give_window(size_t len)
{
    if (!hz2_guest_base) {
        fprintf(stderr, "[hz2-memory] no guest window: the heap had no 4 GiB-aligned span (applet mode? start a "
                "game holding R)\n");
        errno = ENOMEM;
        return MAP_FAILED;
    }
    mutexLock(&s_lock);
    const bool again = s_window_given;
    s_window_given = true;
    mutexUnlock(&s_lock);
    if (again) {
        fprintf(stderr, "[hz2-memory] a second %zu MiB window was asked for: only one exists\n", len >> 20);
        errno = ENOMEM;
        return MAP_FAILED;
    }
    const uint32_t ms = hz2_guest_zero();   /* the loader's heap may hold an earlier program's bytes */
    hz_mman_stats[0] = hz2_guest_span;
    for (int i = 0; i < HZ_PRECOMMIT_MAX; ++i) {
        const struct hz_precommit_range r = hz_mman_precommit[i];
        if (r.length && (uint64_t)r.guest + r.length > hz2_guest_span) ++hz_mman_precommit_failed;
    }
    fprintf(stderr, "[hz2-memory] guest window 0x%010llx, %llu MiB backed (zeroed in %u ms); asked for %zu MiB; "
            "malloc %llu MiB, spare %llu MiB (%llu MiB of it a malloc arena)\n", (unsigned long long)hz2_guest_base,
            (unsigned long long)(hz2_guest_span >> 20), ms, len >> 20,
            (unsigned long long)((hz2_malloc_end - hz2_malloc_start) >> 20),
            (unsigned long long)((hz2_spare_end - hz2_spare_start) >> 20),
            (unsigned long long)(hz2_spare_arena_bytes >> 20));
    return (void *)hz2_guest_base;
}

void *mmap(void *addr, size_t len, int prot, int flags, int fd, off_t off)
{
    (void)off;
    if (!len || fd != -1 || !(flags & MAP_ANONYMOUS)) { errno = EINVAL; return MAP_FAILED; }
    if (addr && in_window((uintptr_t)addr)) {
        /* a mapping placed inside the window (MAP_FIXED): fresh, zeroed memory there */
        if (prot != PROT_NONE) {
            if (hz_mman_commit(addr, len) != 0) return MAP_FAILED;
            memset(addr, 0, len);
        }
        return addr;
    }
    if (flags & MAP_FIXED) { errno = ENOMEM; return MAP_FAILED; }
    if (len >= HZ_WINDOW_MIN_BYTES) return give_window(len);
    const size_t size = (len + 0xFFF) & ~(size_t)0xFFF;
    void *p = memalign(0x1000, size);
    bool recorded = false;
    if (!p) { errno = ENOMEM; return MAP_FAILED; }
    memset(p, 0, size);
    mutexLock(&s_lock);
    for (int i = 0; i < HZ_SMALL_MAX && !recorded; ++i)
        if (!s_small[i].p) { s_small[i].p = p; s_small[i].len = size; recorded = true; }
    mutexUnlock(&s_lock);
    if (!recorded) { free(p); errno = ENOMEM; return MAP_FAILED; }
    return p;
}

int munmap(void *addr, size_t len)
{
    (void)len;
    /* The window, or the slack after it that the engine trims: nothing to give back. */
    if (in_window_slack((uintptr_t)addr)) return 0;
    mutexLock(&s_lock);
    for (int i = 0; i < HZ_SMALL_MAX; ++i)
        if (s_small[i].p == addr) {
            s_small[i].p = NULL;
            s_small[i].len = 0;
            mutexUnlock(&s_lock);
            free(addr);
            return 0;
        }
    mutexUnlock(&s_lock);
    errno = EINVAL;
    return -1;
}

int mprotect(void *addr, size_t len, int prot)
{
    if (prot != PROT_NONE && in_window((uintptr_t)addr)) return hz_mman_commit(addr, len);
    return 0;   /* guards and protections elsewhere are not applied */
}

int madvise(void *addr, size_t len, int advice)
{
    (void)addr; (void)len; (void)advice;
    return 0;
}
