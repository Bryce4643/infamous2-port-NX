#pragma once

#ifdef __cplusplus
extern "C" {
#endif
void hz_fifo_configure_wake(int enabled);
void hz_fifo_guest_put(void);
void hz_fifo_frame_wait(unsigned us, int check_ready, int route_timing);
void hz_fifo_idle_wait(unsigned us);
#ifdef __cplusplus
}
#endif
