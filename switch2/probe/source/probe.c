/* inf2 probe: the Switch 2 (kaiHEN) facts the port depends on, checked on the console before any
 * game code runs. No game content. Logs live to sdmc:/switch/inf2probe/logs/ (probe.log,
 * status.txt; commands through cmd.txt), so it can be followed over FTP while it runs.
 *
 * Checks:
 *   memory   process memory (full-memory mode?), address-space regions, the heap the loader gave
 *   guest    the 4 GiB-aligned guest window carved from the heap (hz2_heap.c): placement, zeroing
 *            time, reads/writes at every range inFAMOUS 2 uses, the GUEST_EA truncation identity
 *   malloc   how much host memory is left for the engine (64 MiB blocks until malloc fails)
 *   mapmem   svcMapMemory of a heap block into the stack and ASLR regions (a later sparse design)
 *   fpcr     round-toward-zero + flush-to-zero (the SPU's float mode) on this CPU
 *   clock    cntpct_el0 and clock_gettime
 *   cores    one pinned thread per allowed core, relative speed
 *   vulkan   OunceVK device, memory heaps, and whether device memory comes out of the malloc heap
 *   fault    (off) resumable write faults on read-only guest pages (hz2_fault.c): never delivered under
 *            kaiHEN, the process just ends
 * Then it clears the screen each frame (green: all checks passed, red: something failed) until +
 * is pressed or "exit" is written to cmd.txt.
 */
#include <inttypes.h>
#include <malloc.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <switch.h>
#include <switch2/memory/heap.h>

#define VK_USE_PLATFORM_VI_NN 1
#include <vulkan/vulkan.h>

#include "hz2_fault.h"
#include "hz2_heap.h"
#include "hz2_live.h"

#define APP_DIR "sdmc:/switch/inf2probe"
#define MiB(x) ((unsigned long long)((x) >> 20))

static int s_ok, s_failed;
static volatile int s_exit_requested;
static volatile uint64_t s_frames;
static double s_fps;
static char s_phase[64] = "start";
static char s_device[256] = "?";

static void check(int ok, const char *what, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
static void check(int ok, const char *what, const char *fmt, ...)
{
    char detail[512];
    va_list args;
    va_start(args, fmt);
    vsnprintf(detail, sizeof detail, fmt, args);
    va_end(args);
    if (ok) ++s_ok; else ++s_failed;
    hz2_log("%s %-8s %s", ok ? "[ ok ]" : "[FAIL]", what, detail);
}

static void phase(const char *name)
{
    snprintf(s_phase, sizeof s_phase, "%s", name);
    hz2_log("== %s", name);
    hz2_live_flush_now();      /* if the next step kills the process, this line is on the card */
}

/* ---- live status and commands -------------------------------------------------------------- */
static size_t status(char *buf, size_t cap)
{
    return (size_t)snprintf(buf, cap,
        "phase=%s\nchecks_ok=%d\nchecks_failed=%d\nframes=%" PRIu64 "\nfps=%.1f\n"
        "heap_free_mib=%llu\nheap_total_mib=%llu\nguest_base=0x%" PRIxPTR "\ndevice=%s\n",
        s_phase, s_ok, s_failed, s_frames, s_fps, MiB(heapGetFreeSize()), MiB(heapGetTotalSize()),
        hz2_guest_base, s_device);
}

static int command(const char *key, const char *value)
{
    if (!strcmp(key, "ping")) { hz2_log("pong"); return 0; }
    if (!strcmp(key, "exit")) { s_exit_requested = 1; return 0; }
    if (!strcmp(key, "alloc") && value) {
        size_t mb = strtoull(value, NULL, 0);
        void *p = malloc(mb << 20);
        if (p) memset(p, 1, mb << 20);
        hz2_log("alloc %zu MiB -> %p (heap free now %llu MiB)", mb, p, MiB(heapGetFreeSize()));
        return 0;     /* deliberately kept: a memory-pressure test */
    }
    return -1;
}

/* ---- memory ---------------------------------------------------------------------------------- */
static u64 info(u32 type)
{
    u64 v = 0;
    Result rc = svcGetInfo(&v, type, CUR_PROCESS_HANDLE, 0);
    return R_SUCCEEDED(rc) ? v : 0;
}

static void probe_memory(void)
{
    phase("memory");
    const u64 total = info(InfoType_TotalMemorySize), used = info(InfoType_UsedMemorySize);
    check(total >= (6ull << 30), "memory", "process total %llu MiB, used %llu MiB%s", MiB(total), MiB(used),
          total >= (6ull << 30) ? "" : "  <-- NOT full-memory mode: start a game holding R, then open the probe");
    hz2_log("  regions: aslr 0x%010llx+%llu MiB, heap 0x%010llx+%llu MiB, alias 0x%010llx+%llu MiB, stack 0x%010llx+%llu MiB",
            (unsigned long long)info(InfoType_AslrRegionAddress), MiB(info(InfoType_AslrRegionSize)),
            (unsigned long long)info(InfoType_HeapRegionAddress), MiB(info(InfoType_HeapRegionSize)),
            (unsigned long long)info(InfoType_AliasRegionAddress), MiB(info(InfoType_AliasRegionSize)),
            (unsigned long long)info(InfoType_StackRegionAddress), MiB(info(InfoType_StackRegionSize)));
    hz2_log("  system resource %llu KiB total, %llu KiB used",
            (unsigned long long)(info(InfoType_SystemResourceSizeTotal) >> 10),
            (unsigned long long)(info(InfoType_SystemResourceSizeUsed) >> 10));
    hz2_log("  heap 0x%010" PRIxPTR "..0x%010" PRIxPTR " (%llu MiB, from %s)", hz2_heap_start, hz2_heap_end,
            MiB(hz2_heap_end - hz2_heap_start), hz2_heap_from_loader ? "the loader's override" : "svcSetHeapSize");
}

/* The ranges the Switch 1 fork found inFAMOUS 2 using (its hz_mman_precommit table), plus the
 * sys_memory heap at 0x40000000 and the top of the stack region. */
static const struct { uint32_t guest, length; const char *name; } k_ranges[] = {
    {0x00000000u, 0x11000000u, "ELF, main memory, firmware"},
    {0x20000000u, 0x00200000u, "HLE GCM window"},
    {0x30000000u, 0x00400000u, "raw SPU windows"},
    {0x40000000u, 0x10000000u, "sys_memory heap"},
    {0xC0000000u, 0x10000000u, "RSX local memory"},
    {0xD0000000u, 0x10000000u, "PPU stacks"},
};

static void probe_guest(void)
{
    phase("guest window");
    if (!hz2_guest_base) {
        check(0, "guest", "no window: heap 0x%" PRIxPTR "+%llu MiB has no 4 GiB-aligned %llu MiB span",
              hz2_heap_start, MiB(hz2_heap_end - hz2_heap_start), MiB(hz2_guest_span_request));
        return;
    }
    check((hz2_guest_base & 0xFFFFFFFFull) == 0, "guest", "base 0x%010" PRIxPTR ", %llu MiB backed", hz2_guest_base,
          MiB(hz2_guest_span));
    hz2_log("  malloc gets 0x%010" PRIxPTR "..0x%010" PRIxPTR " (%llu MiB); spare 0x%010" PRIxPTR "..0x%010" PRIxPTR " (%llu MiB)",
            hz2_malloc_start, hz2_malloc_end, MiB(hz2_malloc_end - hz2_malloc_start),
            hz2_spare_start, hz2_spare_end, MiB(hz2_spare_end - hz2_spare_start));
    check(hz2_spare_end == hz2_spare_start || hz2_spare_arena_bytes > 0, "malloc",
          "spare piece as a second malloc arena: %llu MiB", MiB(hz2_spare_arena_bytes));
    hz2_live_flush_now();
    const uint32_t ms = hz2_guest_zero();
    check(1, "guest", "zeroed %llu MiB in %u ms", MiB(hz2_guest_span), ms);

    int bad = 0;
    for (unsigned i = 0; i < sizeof k_ranges / sizeof k_ranges[0]; ++i) {
        volatile uint32_t *first = (volatile uint32_t *)(hz2_guest_base + k_ranges[i].guest + 0x10000);
        volatile uint32_t *last = (volatile uint32_t *)(hz2_guest_base + k_ranges[i].guest + k_ranges[i].length - 4);
        *first = 0xC0DE0000u | i;
        *last = 0xBEEF0000u | i;
        const int ok = *first == (0xC0DE0000u | i) && *last == (0xBEEF0000u | i);
        if (!ok) ++bad;
        hz2_log("  0x%08x+0x%08x %-28s %s", k_ranges[i].guest, k_ranges[i].length, k_ranges[i].name, ok ? "rw ok" : "MISMATCH");
        *first = 0; *last = 0;
    }
    check(bad == 0, "guest", "%d of %u guest ranges failed read/write", bad, (unsigned)(sizeof k_ranges / sizeof k_ranges[0]));

    const uint32_t ea = 0xD0001234u;
    const uint8_t *host = (const uint8_t *)hz2_guest_base + ea;
    check((uint32_t)(uintptr_t)host == ea, "guest", "GUEST_EA identity: (u32)(base + 0x%08x) = 0x%08x", ea,
          (uint32_t)(uintptr_t)host);
}

static void probe_malloc(void)
{
    phase("malloc capacity");
    enum { BLOCK = 64u << 20, MAX_BLOCKS = 256 };
    static void *blocks[MAX_BLOCKS];
    int n = 0;
    hz2_log("  heapGetTotalSize %llu MiB, heapGetFreeSize %llu MiB", MiB(heapGetTotalSize()), MiB(heapGetFreeSize()));
    while (n < MAX_BLOCKS && (blocks[n] = malloc(BLOCK)) != NULL) {
        ((volatile char *)blocks[n])[0] = 1;
        ((volatile char *)blocks[n])[BLOCK - 1] = 1;
        ++n;
    }
    const unsigned long long got = (unsigned long long)n * (BLOCK >> 20);
    for (int i = 0; i < n; ++i) free(blocks[i]);
    check(got >= 2048, "malloc", "%llu MiB in 64 MiB blocks for the engine (want >= 2048)", got);
}

static void probe_mapmem(void)
{
    phase("svcMapMemory");
    const size_t size = 0x200000;
    uint8_t *src = memalign(0x200000, size);
    if (!src) { hz2_log("  no 2 MiB block"); return; }
    memset(src, 0x5A, size);
    for (int region = 0; region < 2; ++region) {
        virtmemLock();
        void *dst = region == 0 ? virtmemFindStack(size, 0) : virtmemFindAslr(size, 0);
        Result rc = dst ? svcMapMemory(dst, src, size) : MAKERESULT(Module_Libnx, LibnxError_OutOfMemory);
        virtmemUnlock();
        int readable = 0;
        if (R_SUCCEEDED(rc)) {
            readable = ((volatile uint8_t *)dst)[size - 1] == 0x5A;
            svcUnmapMemory(dst, src, size);
        }
        hz2_log("  %s region: dst %p result 0x%x%s", region == 0 ? "stack" : "aslr ", dst, rc,
                R_SUCCEEDED(rc) ? (readable ? " (mapped, contents seen)" : " (mapped, contents WRONG)") : "");
    }
    check(src[0] == 0x5A, "mapmem", "source block intact after the map tests");
    free(src);
}

/* ---- CPU ------------------------------------------------------------------------------------- */
static inline uint64_t fpcr_get(void) { uint64_t v; __asm__ volatile("mrs %0, fpcr" : "=r"(v)); return v; }
static inline void fpcr_set(uint64_t v) { __asm__ volatile("msr fpcr, %0\n\tisb" : : "r"(v) : "memory"); }
/* The arithmetic in asm, so the compiler can neither fold it nor move it across the fpcr write. */
static inline float fdiv_now(float a, float b) { float r; __asm__ volatile("fdiv %s0, %s1, %s2" : "=w"(r) : "w"(a), "w"(b) : "memory"); return r; }
static inline float fmul_now(float a, float b) { float r; __asm__ volatile("fmul %s0, %s1, %s2" : "=w"(r) : "w"(a), "w"(b) : "memory"); return r; }
static inline uint32_t fbits(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }

static void probe_fpcr(void)
{
    phase("fpcr");
    volatile float one = 1.0f, three = 3.0f, tiny = 1e-38f, scale = 1e-3f;
    const uint64_t saved = fpcr_get();
    const float rn = fdiv_now(one, three);
    fpcr_set((saved & ~(3ull << 22)) | (3ull << 22) | (1ull << 24));   /* RMode = RZ, FZ = 1 */
    const float rz = fdiv_now(one, three);
    const float flushed = fmul_now(tiny, scale);
    const uint64_t during = fpcr_get();
    fpcr_set(saved);
    check(fbits(rn) == 0x3EAAAAABu && fbits(rz) == 0x3EAAAAAAu && flushed == 0.0f, "fpcr",
          "1/3 nearest 0x%08x, toward zero 0x%08x, denormal flushed %s (fpcr 0x%llx -> 0x%llx)",
          fbits(rn), fbits(rz), flushed == 0.0f ? "yes" : "NO", (unsigned long long)saved, (unsigned long long)during);
}

static void probe_clock(void)
{
    phase("clock");
    struct timespec a, b;
    const uint64_t t0 = armGetSystemTick();
    clock_gettime(CLOCK_MONOTONIC, &a);
    svcSleepThread(100000000ull);
    const uint64_t t1 = armGetSystemTick();
    clock_gettime(CLOCK_MONOTONIC, &b);
    const double tick_ms = (double)(t1 - t0) * 1000.0 / (double)armGetSystemTickFreq();
    const double clock_ms = (double)(b.tv_sec - a.tv_sec) * 1e3 + (double)(b.tv_nsec - a.tv_nsec) / 1e6;
    check(fabs(tick_ms - 100.0) < 5.0 && fabs(clock_ms - 100.0) < 5.0, "clock",
          "100 ms sleep: cntpct %.2f ms (freq %llu Hz), clock_gettime %.2f ms", tick_ms,
          (unsigned long long)armGetSystemTickFreq(), clock_ms);
}

typedef struct { int core; uint64_t loops; } bench_arg;
static void bench_thread(void *p)
{
    bench_arg *a = p;
    const uint64_t end = armGetSystemTick() + armGetSystemTickFreq() / 4;   /* 250 ms */
    uint64_t x = 0x9E3779B97F4A7C15ull, loops = 0;
    while (armGetSystemTick() < end) {
        for (int i = 0; i < 1000; ++i) x = x * 6364136223846793005ull + 1442695040888963407ull;
        ++loops;
    }
    a->loops = loops + (x == 0);
}

static void probe_cores(void)
{
    phase("cores");
    const u64 mask = info(InfoType_CoreMask);
    Thread threads[8];
    bench_arg args[8];
    int started[8] = {0}, count = 0;
    for (int core = 0; core < 8; ++core) {
        if (!(mask & (1ull << core))) continue;
        args[core] = (bench_arg){core, 0};
        if (R_SUCCEEDED(threadCreate(&threads[core], bench_thread, &args[core], NULL, 0x10000, 0x2C, core)) &&
            R_SUCCEEDED(threadStart(&threads[core])))
            started[core] = 1, ++count;
    }
    char line[256] = "";
    for (int core = 0; core < 8; ++core) {
        if (!started[core]) continue;
        threadWaitForExit(&threads[core]);
        threadClose(&threads[core]);
        char part[48];
        snprintf(part, sizeof part, " core%d=%" PRIu64 "k", core, args[core].loops);
        strncat(line, part, sizeof line - strlen(line) - 1);
    }
    check(count >= 6, "cores", "mask 0x%llx, %d pinned threads ran:%s", (unsigned long long)mask, count, line);
}

/* ---- Vulkan ---------------------------------------------------------------------------------- */
#define MAX_IMAGES 8
typedef struct {
    VkInstance instance;
    VkSurfaceKHR surface;
    VkPhysicalDevice gpu;
    VkDevice device;
    VkQueue queue;
    VkSwapchainKHR swapchain;
    uint32_t image_count;
    VkImage images[MAX_IMAGES];
    VkExtent2D extent;
    VkCommandPool pool;
    VkCommandBuffer cmd;
    VkSemaphore acquired, rendered;
    VkFence done;
} Gfx;

/* ---- fault: resumable write faults on read-only guest pages (hz2_fault.c) ---- */
static void probe_fault(void);
/* A fault the fast path did not take: say what it was, in the log, then wait for HOME. */
alignas(16) u8 __nx_exception_stack[0x8000];
u64 __nx_exception_stack_size = sizeof __nx_exception_stack;
void __libnx_exception_handler(ThreadExceptionDump *ctx)
{
    hz2_log("*** FAULT type 0x%x pc %016lx lr %016lx far %016lx esr %08x | fast path entered %llu times, last esr %08llx far %016llx, taken %llu",
            ctx->error_desc, (unsigned long)ctx->pc.x, (unsigned long)ctx->lr.x, (unsigned long)ctx->far.x, (unsigned)ctx->esr,
            (unsigned long long)hz2_fault_seen, (unsigned long long)hz2_fault_last_esr, (unsigned long long)hz2_fault_last_far,
            (unsigned long long)hz2_fault_taken);
    hz2_log("    code base ref %016lx (probe_fault %016lx)", (unsigned long)(uintptr_t)&__libnx_exception_handler, (unsigned long)(uintptr_t)&probe_fault);
    hz2_live_flush_now();
    for (;;) svcSleepThread(1000000000ull);
}

enum { FT_PAGES = 64, FT_THREADS = 4, FT_PER_THREAD = 500 };
static uintptr_t s_ft_lo, s_ft_hi;
static volatile uint64_t s_ft_faults, s_ft_bad;
static int ft_handler(uint64_t address)
{
    if (address < s_ft_lo || address >= s_ft_hi) return 0;
    if (R_FAILED(svcSetMemoryPermission((void *)(uintptr_t)(address & ~0xFFFull), 0x1000, Perm_Rw))) {
        __atomic_fetch_add(&s_ft_bad, 1, __ATOMIC_RELAXED);
        return 0;
    }
    __atomic_fetch_add(&s_ft_faults, 1, __ATOMIC_RELAXED);
    return 1;
}
static void ft_thread(void *arg)
{
    const int k = (int)(intptr_t)arg;
    volatile uint32_t *page = (volatile uint32_t *)(s_ft_lo + (size_t)(8 + k) * 0x1000);
    for (int i = 0; i < FT_PER_THREAD; ++i) {
        if (R_FAILED(svcSetMemoryPermission((void *)page, 0x1000, Perm_R))) { __atomic_fetch_add(&s_ft_bad, 1, __ATOMIC_RELAXED); return; }
        page[i & 1023] = (uint32_t)(i * 3 + k);
        if (page[i & 1023] != (uint32_t)(i * 3 + k)) __atomic_fetch_add(&s_ft_bad, 1, __ATOMIC_RELAXED);
    }
}
static void ft_trace(int stage, uint64_t a, uint64_t b, uint64_t c)
{
    if (stage == 0) hz2_log("fault trace: exception entry with NO context pointer: type %llx kernel sp %016llx",
                            (unsigned long long)a, (unsigned long long)b);
    else if (stage == 1) hz2_log("fault trace: fast path entered: esr %08llx far %016llx kernel sp %016llx",
                            (unsigned long long)a, (unsigned long long)b, (unsigned long long)c);
    else hz2_log("fault trace: page made writable, resuming at pc %016llx sp %016llx (context at %016llx)",
                 (unsigned long long)a, (unsigned long long)b, (unsigned long long)c);
    hz2_live_flush_now();
}
static void probe_fault(void)
{
    hz2_fault_trace = ft_trace;
    phase("fault");
    if (!hz2_guest_base || hz2_guest_span < 0x10000000ull + FT_PAGES * 0x1000ull) { check(0, "fault", "no guest window"); return; }
    uint8_t *const region = (uint8_t *)(hz2_guest_base + 0x0F000000u);
    s_ft_lo = (uintptr_t)region; s_ft_hi = s_ft_lo + FT_PAGES * 0x1000ull;
    memset(region, 0, FT_PAGES * 0x1000);
    hz2_fault_set_handler(ft_handler);

    Result r = svcSetMemoryPermission(region, 0x1000, Perm_R);
    check(R_SUCCEEDED(r), "fault", "svcSetMemoryPermission(guest page, read-only): result 0x%x", r);
    hz2_live_flush_now();
    if (R_FAILED(r)) { hz2_fault_set_handler(NULL); return; }
    hz2_log("fault: writing to the read-only page now (no PROBE RESULT line after this = no resumable faults)");
    hz2_live_flush_now();   /* the log line reaches the card first */
    ((volatile uint8_t *)region)[5] = 0x5A;
    hz2_fault_trace = NULL;
    check(region[5] == 0x5A && s_ft_faults == 1, "fault", "write to a read-only guest page faulted once and resumed (value %#x, faults %llu)",
          region[5], (unsigned long long)s_ft_faults);

    /* cost: protect + unprotect alone, then protect + faulting write */
    const int n = 2000;
    uint64_t t0 = armGetSystemTick();
    for (int i = 0; i < n; ++i) {
        void *page = region + (size_t)(1 + (i & 3)) * 0x1000;
        svcSetMemoryPermission(page, 0x1000, Perm_R);
        svcSetMemoryPermission(page, 0x1000, Perm_Rw);
    }
    const double perm_us = (double)armTicksToNs(armGetSystemTick() - t0) / 1000.0 / (2.0 * n);
    const uint64_t f0 = s_ft_faults;
    t0 = armGetSystemTick();
    for (int i = 0; i < n; ++i) {
        volatile uint32_t *page = (volatile uint32_t *)(region + (size_t)(1 + (i & 3)) * 0x1000);
        svcSetMemoryPermission((void *)page, 0x1000, Perm_R);
        page[i & 1023] = (uint32_t)i;
    }
    const double fault_us = (double)armTicksToNs(armGetSystemTick() - t0) / 1000.0 / n - perm_us;
    check(s_ft_faults - f0 == (uint64_t)n && s_ft_bad == 0, "fault", "%d faults: %.2f us per permission call, %.2f us per fault (handler included)",
          (int)(s_ft_faults - f0), perm_us, fault_us);

    /* an atomic read-modify-write (LSE or exclusive pair) on a read-only page */
    volatile uint32_t *word = (volatile uint32_t *)(region + 5 * 0x1000);
    *word = 7;
    svcSetMemoryPermission((void *)word, 0x1000, Perm_R);
    const uint32_t before = __atomic_fetch_add(word, 5u, __ATOMIC_SEQ_CST);
    check(before == 7 && *word == 12, "fault", "atomic add on a read-only page: %u -> %u", before, *word);

    /* several threads faulting at once (the kernel takes one user exception at a time) */
    Thread threads[FT_THREADS];
    int started = 0;
    const uint64_t f1 = s_ft_faults;
    t0 = armGetSystemTick();
    for (int k = 0; k < FT_THREADS; ++k)
        if (R_SUCCEEDED(threadCreate(&threads[started], ft_thread, (void *)(intptr_t)k, NULL, 0x10000, 0x2C, k % 4)) &&
            R_SUCCEEDED(threadStart(&threads[started]))) ++started;
    for (int k = 0; k < started; ++k) { threadWaitForExit(&threads[k]); threadClose(&threads[k]); }
    const unsigned ms = (unsigned)(armTicksToNs(armGetSystemTick() - t0) / 1000000ull);
    check(started == FT_THREADS && s_ft_faults - f1 == (uint64_t)FT_THREADS * FT_PER_THREAD && s_ft_bad == 0, "fault",
          "%d threads x %d faults at once: %llu taken, %llu errors, %u ms", started, FT_PER_THREAD,
          (unsigned long long)(s_ft_faults - f1), (unsigned long long)s_ft_bad, ms);

    for (int i = 0; i < FT_PAGES; ++i) svcSetMemoryPermission(region + (size_t)i * 0x1000, 0x1000, Perm_Rw);
    hz2_fault_set_handler(NULL);
}

static int vk_ok(VkResult r, const char *what)
{
    if (r == VK_SUCCESS) return 1;
    check(0, "vulkan", "%s failed: %d", what, r);
    return 0;
}

static int probe_vulkan(Gfx *g)
{
    phase("vulkan");
    const char *inst_ext[] = {VK_KHR_SURFACE_EXTENSION_NAME, VK_NN_VI_SURFACE_EXTENSION_NAME};
    const VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "inf2probe",
                                   .apiVersion = VK_API_VERSION_1_3};
    const VkInstanceCreateInfo ici = {.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app,
                                      .enabledExtensionCount = 2, .ppEnabledExtensionNames = inst_ext};
    if (!vk_ok(vkCreateInstance(&ici, NULL, &g->instance), "vkCreateInstance")) return 0;
    const VkViSurfaceCreateInfoNN sci = {.sType = VK_STRUCTURE_TYPE_VI_SURFACE_CREATE_INFO_NN, .window = nwindowGetDefault()};
    if (!vk_ok(vkCreateViSurfaceNN(g->instance, &sci, NULL, &g->surface), "vkCreateViSurfaceNN")) return 0;
    uint32_t count = 1;
    vkEnumeratePhysicalDevices(g->instance, &count, &g->gpu);
    if (!count) { check(0, "vulkan", "no GPU"); return 0; }

    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(g->gpu, &props);
    snprintf(s_device, sizeof s_device, "%s", props.deviceName);
    VkPhysicalDeviceMemoryProperties mem;
    vkGetPhysicalDeviceMemoryProperties(g->gpu, &mem);
    check(1, "vulkan", "%s, API %u.%u.%u, %u memory heap(s), %u type(s)", props.deviceName,
          VK_API_VERSION_MAJOR(props.apiVersion), VK_API_VERSION_MINOR(props.apiVersion),
          VK_API_VERSION_PATCH(props.apiVersion), mem.memoryHeapCount, mem.memoryTypeCount);
    for (uint32_t i = 0; i < mem.memoryHeapCount; ++i)
        hz2_log("  heap %u: %llu MiB flags 0x%x", i, MiB(mem.memoryHeaps[i].size), mem.memoryHeaps[i].flags);
    for (uint32_t i = 0; i < mem.memoryTypeCount; ++i)
        hz2_log("  type %u: heap %u flags 0x%x", i, mem.memoryTypes[i].heapIndex, mem.memoryTypes[i].propertyFlags);

    const float prio = 1.0f;
    const VkDeviceQueueCreateInfo qci = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex = 0,
                                         .queueCount = 1, .pQueuePriorities = &prio};
    const char *dev_ext[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
    const VkDeviceCreateInfo dci = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1,
                                    .pQueueCreateInfos = &qci, .enabledExtensionCount = 1, .ppEnabledExtensionNames = dev_ext};
    if (!vk_ok(vkCreateDevice(g->gpu, &dci, NULL, &g->device), "vkCreateDevice")) return 0;
    vkGetDeviceQueue(g->device, 0, 0, &g->queue);

    /* Where does device memory come from? 512 MiB of the first device-local type. */
    for (uint32_t i = 0; i < mem.memoryTypeCount; ++i) {
        if (!(mem.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)) continue;
        const u64 before = heapGetFreeSize(), used_before = info(InfoType_UsedMemorySize);
        VkDeviceMemory block = VK_NULL_HANDLE;
        const VkMemoryAllocateInfo mai = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = 512ull << 20,
                                          .memoryTypeIndex = i};
        VkResult r = vkAllocateMemory(g->device, &mai, NULL, &block);
        const u64 after = heapGetFreeSize(), used_after = info(InfoType_UsedMemorySize);
        check(r == VK_SUCCESS, "vulkan",
              "512 MiB device memory (type %u): result %d; malloc heap free %llu -> %llu MiB; process used %llu -> %llu MiB",
              i, r, MiB(before), MiB(after), MiB(used_before), MiB(used_after));
        if (r == VK_SUCCESS) vkFreeMemory(g->device, block, NULL);
        break;
    }

    VkSurfaceCapabilitiesKHR caps;
    vkGetPhysicalDeviceSurfaceCapabilitiesKHR(g->gpu, g->surface, &caps);
    uint32_t fcount = 1;
    VkSurfaceFormatKHR format;
    vkGetPhysicalDeviceSurfaceFormatsKHR(g->gpu, g->surface, &fcount, &format);
    g->extent = caps.currentExtent;
    const VkSwapchainCreateInfoKHR swci = {
        .sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR, .surface = g->surface, .minImageCount = caps.minImageCount,
        .imageFormat = format.format, .imageColorSpace = format.colorSpace, .imageExtent = caps.currentExtent,
        .imageArrayLayers = 1, .imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT, .imageSharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .preTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR, .compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR,
        .presentMode = VK_PRESENT_MODE_FIFO_KHR, .clipped = VK_TRUE};
    if (!vk_ok(vkCreateSwapchainKHR(g->device, &swci, NULL, &g->swapchain), "vkCreateSwapchainKHR")) return 0;
    g->image_count = MAX_IMAGES;
    vkGetSwapchainImagesKHR(g->device, g->swapchain, &g->image_count, g->images);
    check(1, "vulkan", "swapchain %ux%u, %u images", g->extent.width, g->extent.height, g->image_count);

    const VkCommandPoolCreateInfo pci = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
                                         .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, .queueFamilyIndex = 0};
    vkCreateCommandPool(g->device, &pci, NULL, &g->pool);
    const VkCommandBufferAllocateInfo cbai = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = g->pool,
                                              .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
    vkAllocateCommandBuffers(g->device, &cbai, &g->cmd);
    const VkSemaphoreCreateInfo semi = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    vkCreateSemaphore(g->device, &semi, NULL, &g->acquired);
    vkCreateSemaphore(g->device, &semi, NULL, &g->rendered);
    const VkFenceCreateInfo fci = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, .flags = VK_FENCE_CREATE_SIGNALED_BIT};
    vkCreateFence(g->device, &fci, NULL, &g->done);
    return 1;
}

static void barrier(VkCommandBuffer cmd, VkImage image, VkImageLayout from, VkImageLayout to, VkAccessFlags src, VkAccessFlags dst)
{
    const VkImageMemoryBarrier b = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcAccessMask = src, .dstAccessMask = dst,
                                    .oldLayout = from, .newLayout = to, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                    .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = image,
                                    .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &b);
}

static void draw(Gfx *g, uint64_t frame)
{
    vkWaitForFences(g->device, 1, &g->done, VK_TRUE, UINT64_MAX);
    vkResetFences(g->device, 1, &g->done);
    uint32_t index;
    VkResult r = vkAcquireNextImageKHR(g->device, g->swapchain, UINT64_MAX, g->acquired, VK_NULL_HANDLE, &index);
    if (r != VK_SUCCESS && r != VK_SUBOPTIMAL_KHR) return;
    /* Green when every check passed, red otherwise; the brightness pulses so a freeze is visible. */
    const float pulse = 0.55f + 0.45f * sinf((float)frame / 20.0f);
    const VkClearColorValue color = {{s_failed ? pulse : 0.0f, s_failed ? 0.0f : pulse, 0.1f, 1.0f}};
    const VkImageSubresourceRange range = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    const VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
                                            .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    vkResetCommandBuffer(g->cmd, 0);
    vkBeginCommandBuffer(g->cmd, &begin);
    barrier(g->cmd, g->images[index], VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT);
    vkCmdClearColorImage(g->cmd, g->images[index], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &color, 1, &range);
    barrier(g->cmd, g->images[index], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_ACCESS_TRANSFER_WRITE_BIT, 0);
    vkEndCommandBuffer(g->cmd);
    const VkPipelineStageFlags stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
    const VkSubmitInfo submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .waitSemaphoreCount = 1, .pWaitSemaphores = &g->acquired,
                                 .pWaitDstStageMask = &stage, .commandBufferCount = 1, .pCommandBuffers = &g->cmd,
                                 .signalSemaphoreCount = 1, .pSignalSemaphores = &g->rendered};
    vkQueueSubmit(g->queue, 1, &submit, g->done);
    const VkPresentInfoKHR present = {.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR, .waitSemaphoreCount = 1,
                                      .pWaitSemaphores = &g->rendered, .swapchainCount = 1, .pSwapchains = &g->swapchain,
                                      .pImageIndices = &index};
    vkQueuePresentKHR(g->queue, &present);
}

static void gfx_destroy(Gfx *g)
{
    if (!g->device) { if (g->instance) vkDestroyInstance(g->instance, NULL); return; }
    vkDeviceWaitIdle(g->device);
    vkDestroyFence(g->device, g->done, NULL);
    vkDestroySemaphore(g->device, g->rendered, NULL);
    vkDestroySemaphore(g->device, g->acquired, NULL);
    vkDestroyCommandPool(g->device, g->pool, NULL);
    if (g->swapchain) vkDestroySwapchainKHR(g->device, g->swapchain, NULL);
    vkDestroyDevice(g->device, NULL);
    vkDestroySurfaceKHR(g->instance, g->surface, NULL);
    vkDestroyInstance(g->instance, NULL);
}

int main(int argc, char **argv)
{
    (void)argc; (void)argv;
    hz2_live_start(APP_DIR "/logs", "probe", status, command);   /* creates the folder */
    freopen(APP_DIR "/logs/stdout.txt", "w", stdout);   /* OunceVK and libounce messages */
    freopen(APP_DIR "/logs/stderr.txt", "w", stderr);
    hz2_log("inf2 probe (Switch 2 / kaiHEN): built " __DATE__ " " __TIME__);

    probe_memory();
    probe_guest();
    probe_malloc();
    probe_mapmem();
    probe_fpcr();
    probe_clock();
    probe_cores();
    /* probe_fault(); -- off: a write to a read-only page ends the process before any handler runs (user
     * exceptions are not delivered to an NRO under kaiHEN on Switch 2; four runs, 2026-12-05) */
    (void)probe_fault;

    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    PadState pad;
    padInitializeDefault(&pad);
    Gfx g = {0};
    const int gfx = probe_vulkan(&g);

    hz2_log("PROBE RESULT: %d ok, %d failed. %s", s_ok, s_failed,
            gfx ? "Screen: green = all passed, red = a check failed. Press + (or write exit to cmd.txt) to quit."
                : "No graphics; quitting in 10 s.");
    phase("running");

    uint64_t window_start = armGetSystemTick(), window_frames = 0;
    if (!gfx) svcSleepThread(10000000000ull);
    while (gfx && appletMainLoop() && !s_exit_requested) {
        padUpdate(&pad);
        if (padGetButtonsDown(&pad) & HidNpadButton_Plus) break;
        draw(&g, s_frames);
        ++s_frames; ++window_frames;
        const uint64_t now = armGetSystemTick();
        if (now - window_start >= armGetSystemTickFreq()) {
            s_fps = (double)window_frames * (double)armGetSystemTickFreq() / (double)(now - window_start);
            window_start = now; window_frames = 0;
        }
    }
    phase("exit");
    gfx_destroy(&g);
    hz2_log("bye after %" PRIu64 " frames", s_frames);
    hz2_live_stop();
    return 0;
}
