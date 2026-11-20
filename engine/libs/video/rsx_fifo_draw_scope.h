/* Deferred command recording must finish before the FIFO lock changes owners. */
#pragma once

typedef struct rsx_fifo_draw_scope {
    void (*finish)(void);
} rsx_fifo_draw_scope;

extern _Thread_local rsx_fifo_draw_scope *rsx_current_draw_scope;

static inline int rsx_finish_in_current_drain(void (*finish)(void))
{
    rsx_fifo_draw_scope *scope=rsx_current_draw_scope;
    if (!scope || (scope->finish && scope->finish!=finish)) return 0;
    scope->finish=finish;
    return 1;
}
