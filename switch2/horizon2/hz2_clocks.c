/* Switch 2: the CPU clock, set from inside the program (clkrst).
 *
 * The port is CPU bound, and handheld Switch 2 runs homebrew at 1100 MHz. fastcars (docs/HANDOFF_SWITCH2_NEXT.md,
 * section F) measured on this hardware: the CPU alone to 1702 MHz (the firmware snaps it to 1689) holds, measured
 * ~1686 MHz; raising the GPU or the memory clock in handheld makes the firmware run the CPU at exactly half its set
 * rate, which clkrst does not report. So only the CPU is touched here, and the real speed is measured (dependent
 * adds timed by the thread's own run time) and logged, so a throttle shows.
 *
 *   HZ2_CPU_MHZ=<MHz>   the CPU clock to ask for (default 1702; 0 = leave it alone). Read again every 10 s, so
 *                       cmd.txt can change it while the game runs (HZ2_CPU_MHZ=1100 = back to stock).
 *
 * clkrst rates outlive the process. The rate found at start is put back at a normal exit (atexit); HOME > Close
 * ends the process without that, so the CPU then stays at the set rate until the next reboot or launch. */
#include "hz2_clocks.h"
#include <switch.h>
#include <stdio.h>
#include <stdlib.h>

static ClkrstSession s_cpu;
static int s_open;
static u32 s_original_hz;   /* the rate at start, put back at exit */
static u32 s_want_mhz;      /* the HZ2_CPU_MHZ in force (0 = leave it alone) */
static u32 s_achieved_hz;   /* what the firmware snapped the request to */

static u32 wanted_mhz(void)
{
    const char *e = getenv("HZ2_CPU_MHZ");
    if (!e || !*e) return 1702;
    return (u32)strtoul(e, NULL, 10);
}

/* Effective CPU speed: 16 dependent adds per iteration (one per cycle), timed by this thread's own run time
 * (svcGetInfo ThreadTickCount), so time off the core does not count. About 4 ms at 1.1 GHz. */
static unsigned measure_mhz(void)
{
    enum { ITERS = 300000 };
    u64 run0 = 0, run1 = 0, x = 0;
    if (R_FAILED(svcGetInfo(&run0, InfoType_ThreadTickCount, CUR_THREAD_HANDLE, TickCountInfo_Total))) return 0;
    for (u64 i = 0; i < ITERS; ++i)
        __asm__ volatile(
            "add %0, %0, #1\n add %0, %0, #1\n add %0, %0, #1\n add %0, %0, #1\n"
            "add %0, %0, #1\n add %0, %0, #1\n add %0, %0, #1\n add %0, %0, #1\n"
            "add %0, %0, #1\n add %0, %0, #1\n add %0, %0, #1\n add %0, %0, #1\n"
            "add %0, %0, #1\n add %0, %0, #1\n add %0, %0, #1\n add %0, %0, #1\n" : "+r"(x));
    if (R_FAILED(svcGetInfo(&run1, InfoType_ThreadTickCount, CUR_THREAD_HANDLE, TickCountInfo_Total))) return 0;
    const double secs = (double)(run1 - run0) / (double)armGetSystemTickFreq();
    return secs > 0 ? (unsigned)(ITERS * 16.0 / secs / 1e6) : 0;
}

static void apply(u32 mhz)
{
    const u32 hz = mhz ? mhz * 1000000u : s_original_hz;
    s_want_mhz = mhz;
    s_achieved_hz = 0;
    if (!hz) return;
    const Result rc = clkrstSetClockRate(&s_cpu, hz);
    u32 now = 0;
    clkrstGetClockRate(&s_cpu, &now);
    if (mhz) s_achieved_hz = now;
    fprintf(stderr, "[hz2-clocks] CPU %s %u MHz: rc 0x%X, now %u MHz, measured %u MHz\n", mhz ? "set" : "back to",
            (unsigned)(hz / 1000000u), (unsigned)rc, (unsigned)(now / 1000000u), measure_mhz());
}

static void restore_at_exit(void)
{
    if (!s_open || !s_want_mhz || !s_original_hz) return;
    clkrstSetClockRate(&s_cpu, s_original_hz);
    s_want_mhz = 0;
}

void hz2_clocks_start(void)
{
    if (R_FAILED(clkrstInitialize())) { fprintf(stderr, "[hz2-clocks] clkrst unavailable: clocks left alone\n"); return; }
    const Result rc = clkrstOpenSession(&s_cpu, PcvModuleId_CpuBus, 3);
    if (R_FAILED(rc)) { fprintf(stderr, "[hz2-clocks] CPU session failed 0x%X: clocks left alone\n", (unsigned)rc); return; }
    s_open = 1;   /* kept open: a closed session might give its rate up */
    clkrstGetClockRate(&s_cpu, &s_original_hz);
    u32 rates[64] = {0};
    s32 count = 0;
    PcvClockRatesListType type = PcvClockRatesListType_Invalid;
    char list[256] = "query failed";
    if (R_SUCCEEDED(clkrstGetPossibleClockRates(&s_cpu, rates, 64, &type, &count))) {
        int at = snprintf(list, sizeof list, "%s", type == PcvClockRatesListType_Range ? "range" : "list");
        for (s32 k = 0; k < count && at > 0 && at < (int)sizeof list - 8; ++k)
            at += snprintf(list + at, sizeof list - at, " %u", (unsigned)(rates[k] / 1000000u));
    }
    fprintf(stderr, "[hz2-clocks] CPU at %u MHz (measured %u); possible: %s\n", (unsigned)(s_original_hz / 1000000u),
            measure_mhz(), list);
    atexit(restore_at_exit);
    const u32 want = wanted_mhz();
    if (want && want * 1000000u != s_original_hz) apply(want);
    else s_want_mhz = want;
}

void hz2_clocks_tick(unsigned seconds)
{
    if (!s_open) return;
    const u32 want = wanted_mhz();
    if (want != s_want_mhz) { apply(want); return; }
    u32 now = 0;
    clkrstGetClockRate(&s_cpu, &now);
    const u32 target = s_achieved_hz ? s_achieved_hz : s_want_mhz * 1000000u;
    if (s_want_mhz && (now + 2000000u < target || now > target + 2000000u)) {
        fprintf(stderr, "[hz2-clocks] t=%us CPU read %u MHz, set %u again\n", seconds, (unsigned)(now / 1000000u),
                (unsigned)s_want_mhz);
        clkrstSetClockRate(&s_cpu, s_want_mhz * 1000000u);
    }
    static unsigned ticks;
    if (ticks++ % 3 == 0)
        fprintf(stderr, "[hz2-clocks] t=%us CPU %u MHz, measured %u MHz\n", seconds, (unsigned)(now / 1000000u), measure_mhz());
}
