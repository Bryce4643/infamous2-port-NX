/* Switch 2: the CPU clock (hz2_clocks.c). HZ2_CPU_MHZ, default 1702; 0 = leave it alone. */
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

void hz2_clocks_start(void);              /* after env.txt is read: log the rates, set the CPU */
void hz2_clocks_tick(unsigned seconds);   /* every 10 s: HZ2_CPU_MHZ changes, drift, measured speed */

#ifdef __cplusplus
}
#endif
