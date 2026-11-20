/* spu_policyrec.inc -- PS3_POLICYREC: record and replay the WWS policy module's OWN windows. Included at the end of
 * spu_jobrec.c: it shares that file's recorder (hooks, per-thread buffers, state capture), file format and replay driver.
 *
 * WHAT A WINDOW IS
 *   The job recorder (PS3_JOBREC) covers a job module's call: from the policy module's bisl at LS 0x3214 into the job to
 *   its return to LS 0x3218. The policy module's own work -- the store stage, the dependency decrement, the batch claim,
 *   reading and executing the next job's command list, the tag waits, loading the next module -- happens BETWEEN two
 *   job calls and was not covered. A policy-module window is exactly that:
 *
 *       begins   when a job call returns to the job manager (spu_jobrec_job_call, after jr_call_job: pc == 0x3218), before
 *                the lifted caller (WWS PM function 0x3148) executes its own next statements
 *                (spu_drain_call, host_depth--, spu_img_restore);
 *       ends     at the NEXT job call of the same SPU thread (the RunJob dispatch: pc in the job code buffer, r0 = 0x3218,
 *                a job overlay resident), before that job runs.
 *
 *   Interrupts taken in the window (the list-stall handler at LS 0xA2C and its generated register-save stub) belong to it
 *   (stream 1), exactly as in a job window.
 *
 * WHAT IS CAPTURED   (file: <dir>/ovl<prev job ovl>_pmw03218_<seq>_spu<id>.jrec, the PS3JREC1 format of a job window)
 *   start: the whole local store, the 128 registers, the runtime context (pc, channels, MFC engine incl. the queue,
 *          list-stall state, tags, reservation, resident code table, event/interrupt state, decrementer ...);
 *   inside: every channel read / count / write, every DMA (GET with the bytes it delivered, PUT with the bytes it wrote,
 *          list element transfers), every atomic (line before / after, outcome), every stop, every interrupt taken;
 *   end:   the same context, the registers, and the 16-byte lines of the local store that changed;
 *   main memory: a table of the guest ranges the window touched (u32 ea, size, flags 1=GET 2=PUT 4=GETLLAR 8=PUTLLC/LUC,
 *          number of operations), merged, sorted by ea -- the data itself is in the event payloads.
 *   header.reserved: [0] kind (1 = policy-module window), [1] the image id the caller restores after the job (`_si`),
 *          [2] previous job overlay, [3] next job overlay, [4] host depth at the start, [5] number of ranges,
 *          [6] shape of the command list in LS 0xC00 at the start (0..3 = R3U3XJ R3U3XDJ R4U4XJ R4U4XDJ, 4 consumed, 5 other).
 *   header.entry_pc = 0x3218, header.ret_pc = the next job's entry pc.
 *
 * SAMPLING / COST   Off unless PS3_POLICYREC=<dir> is set (then g_spu_jobrec_mode has SPU_JOBREC_POLICY: every job call is
 *   wrapped and the per-operation hooks run, 2-3% of the CPU, like PS3_JOBREC). A window is recorded only if it passes the
 *   sampling of its PREVIOUS job's overlay: PS3_POLICYREC_MAX (8 per overlay), _EVERY (1), _AFTER (seconds, 0).
 *   Not recorded / dropped, and counted in the [policyrec] line: windows over PS3_POLICYREC_MAXMS (50 ms: the thread idled),
 *   over PS3_POLICYREC_MAXEV (200000 operations), cut short by a halt / restart (unwound), a job that did not come back to
 *   0x3218, an interrupt register save still armed at the start, a context that changed under the window.
 *
 * REPLAY   PS3_JOBREPLAY=<dir> replays a window with the lifted code: the context is restored, the caller's epilogue
 *   (host_depth--, spu_img_restore) is applied, and the dispatch continues at entry_pc (0x3218). The lift has no entry
 *   there (0x3218 is inside function 0x3148, after an indirect call); the host registers the continuation of that
 *   function (host/pm_cont_3218.c, generated from the lift) so that the dispatch finds it. The window ends at the next
 *   job call: the operations of both streams must all have been replayed and the end context, registers and local
 *   store must equal the recording, exactly as for a job window. */

/* ---- recording ---------------------------------------------------------- */
/* test seam: a host test that wants to stop a live run once a window is written defines this before including this file's parent */
#ifndef JR_PM_AFTER_CLOSE
#define JR_PM_AFTER_CLOSE(ctx) ((void)(ctx))
#endif
static volatile long s_pm_seen[JR_MAX_OVL], s_pm_rec[JR_MAX_OVL];
static volatile long s_pm_begun, s_pm_written, s_pm_idle, s_pm_ovf, s_pm_abort, s_pm_skip, s_pm_stale, s_pm_wfail;
static volatile long long s_pm_last_stat_ms;

static void jr_pm_stat_print(uint64_t now_ms);
static void jr_pm_final(void)
{
    fprintf(stderr, "[policyrec] FINAL ");
    jr_pm_stat_print(jr_ms_now());
}

static void jr_pm_init(int* mode)
{
    const char* e = getenv("PS3_POLICYREC");
    if (!e || !*e || (e[0] == '0' && !e[1])) return;
    snprintf(s_pm_dir, sizeof s_pm_dir, "%s", e);
    CreateDirectoryA(s_pm_dir, NULL);
    if ((e = getenv("PS3_POLICYREC_MAX")))   s_pm_max = strtol(e, 0, 0);
    if ((e = getenv("PS3_POLICYREC_EVERY"))) { const long v = strtol(e, 0, 0); s_pm_every = v > 0 ? v : 1; }
    if ((e = getenv("PS3_POLICYREC_AFTER"))) s_pm_after_ms = (uint64_t)(atof(e) * 1000.0);
    if ((e = getenv("PS3_POLICYREC_MAXMS"))) s_pm_maxms = strtoull(e, 0, 0);
    if ((e = getenv("PS3_POLICYREC_MAXEV"))) { const unsigned long v = strtoul(e, 0, 0); if (v) s_pm_maxev = (uint32_t)v; }
    *mode |= SPU_JOBREC_POLICY;
    atexit(jr_pm_final);
    fprintf(stderr, "[policyrec] RECORD policy-module windows (job return 0x%X -> next job call) to %s: max %ld per previous job "
            "overlay, every %ld, after %.1f s, drop windows over %llu ms or %u operations. Every job call is wrapped and the "
            "per-operation hooks run while this is set (about 2-3%% CPU); unset PS3_POLICYREC for none of it.\n",
            s_ret_pc, s_pm_dir, s_pm_max, s_pm_every, s_pm_after_ms / 1000.0, (unsigned long long)s_pm_maxms, s_pm_maxev);
}

static void jr_pm_stat_print(uint64_t now_ms)
{
    long long rec = 0;
    for (int i = 0; i < JR_MAX_OVL; i++) rec += s_pm_rec[i];
    fprintf(stderr, "[policyrec] t=%.1fs windows begun %ld, written %lld (write failures %ld) | dropped: idle %ld, over-cap %ld, "
            "unwound %ld, stale %ld | not started (job did not return to 0x%X / irq save armed) %ld | per previous job ovl:",
            now_ms / 1000.0, s_pm_begun, rec, s_pm_wfail, s_pm_idle, s_pm_ovf, s_pm_abort, s_pm_stale, s_ret_pc, s_pm_skip);
    for (int i = 0; i < JR_MAX_OVL; i++)
        if (s_pm_rec[i]) fprintf(stderr, " %d:%ld", i, s_pm_rec[i]);
    fprintf(stderr, "\n");
}

/* A job call has just returned to the job manager: the policy module runs on, until its next job call. */
static void jr_pm_begin(jr_tls* t, spu_context* ctx, int ovl, int32_t img_call, uint64_t now_ms)
{
    t->pm = 0;
    if ((ctx->pc & SPU_LS_MASK) != s_ret_pc || ctx->irq_saved || ctx->ls != ctx->ls_store || ctx->tramp_fn) {
        __atomic_add_fetch(&s_pm_skip, 1, __ATOMIC_RELAXED);
        return;
    }
    if (now_ms < s_pm_after_ms || (s_pm_max > 0 && __atomic_load_n(&s_pm_rec[ovl], __ATOMIC_RELAXED) >= s_pm_max)) return;
    const long n = __atomic_fetch_add(&s_pm_seen[ovl], 1, __ATOMIC_RELAXED);
    if (n % s_pm_every) return;
    __atomic_add_fetch(&s_pm_begun, 1, __ATOMIC_RELAXED);
    jr_rec_begin(t, ctx);   /* st0, gpr0, ls0, counters: the state the window starts from */
    t->active = 1; t->ctx = ctx; t->recording = 1; t->replaying = 0; t->skip = 0;
    t->pm = 1; t->pm_ovl = ovl; t->pm_si = img_call; t->pm_q0 = jr_qpc(); t->pm_t0_ms = now_ms; t->depth0 = ctx->host_depth;
}

/* The window was cut short: a halt or restart unwound the host frames (spu_jobrec_unwound). */
static void jr_pm_unwound(jr_tls* t)
{
    __atomic_add_fetch(&s_pm_abort, 1, __ATOMIC_RELAXED);
    t->pm = 0; t->active = 0; t->recording = 0;
}

typedef struct { uint32_t ea, size, flags, nops; } jr_pm_range;
static int jr_pm_cmp_range(const void* a, const void* b)
{
    const jr_pm_range *x = (const jr_pm_range*)a, *y = (const jr_pm_range*)b;
    return x->ea < y->ea ? -1 : x->ea > y->ea ? 1 : 0;
}

/* The guest ranges the window's DMAs and atomics touched, merged: 1 GET, 2 PUT, 4 GETLLAR, 8 PUTLLC/PUTLLUC/PUTQLLUC. */
static uint32_t jr_pm_ranges(const jr_tls* t, jr_pm_range** out)
{
    *out = NULL;
    if (!t->n_ev) return 0;
    jr_pm_range* r = (jr_pm_range*)malloc((size_t)t->n_ev * sizeof *r);
    if (!r) return 0;
    uint32_t n = 0;
    for (uint32_t i = 0; i < t->n_ev; i++) {
        const jr_ev* e = &t->ev[i];
        if (e->type == EV_DMA && e->c) {
            r[n].ea = e->b; r[n].size = e->c; r[n].flags = mfc_is_put(e->ch) ? 2u : 1u; r[n].nops = 1; n++;
        } else if (e->type == EV_ATOM) {
            r[n].ea = e->b; r[n].size = MFC_ATOMIC_LINE; r[n].flags = e->ch == MFC_GETLLAR_CMD ? 4u : 8u; r[n].nops = 1; n++;
        }
    }
    qsort(r, n, sizeof *r, jr_pm_cmp_range);
    uint32_t m = 0;
    for (uint32_t i = 0; i < n; i++) {
        if (m && (uint64_t)r[i].ea <= (uint64_t)r[m - 1].ea + r[m - 1].size) {   /* overlapping or touching: one range */
            const uint64_t end = (uint64_t)r[i].ea + r[i].size, cur = (uint64_t)r[m - 1].ea + r[m - 1].size;
            if (end > cur) r[m - 1].size = (uint32_t)(end - r[m - 1].ea);
            r[m - 1].flags |= r[i].flags; r[m - 1].nops += r[i].nops;
        } else r[m++] = r[i];
    }
    *out = r;
    return m;
}

static void jr_pm_write(jr_tls* t, spu_context* ctx, uint64_t dur_ns)
{
    jr_capture(ctx, &t->st1);
    uint32_t n_lines = 0;
    for (uint32_t a = 0; a < SPU_LS_SIZE; a += 16)
        if (memcmp(ctx->ls + a, t->ls0 + a, 16)) n_lines++;
    jr_pm_range* rg; const uint32_t n_rg = jr_pm_ranges(t, &rg);
    const int ovl = t->pm_ovl;
    /* the command list the window starts with: the policy module fetched the NEXT job's into LS 0xC00 during the job
     * (libs/spurs/spurs_native.c's classifier: 0..3 = R3U3XJ R3U3XDJ R4U4XJ R4U4XDJ, 4 = already consumed, 5 = another shape) */
    wws_shape_t sh; spurs_wws_shape(t->ls0 + WWS_LS_CMDBUF, WWS_CMD_LIST_HDR, &sh);
    static const char* const k_shape[4] = { "R3U3XJ", "R3U3XDJ", "R4U4XJ", "R4U4XDJ" };
    uint32_t shape_code = 5;
    if (sh.shape_simple) { for (uint32_t k = 0; k < 4; k++) if (!strcmp(sh.shape, k_shape[k])) shape_code = k; }
    else if (sh.n[WWS_CMD_NOP] >= 8) shape_code = 4;
    const long seq = __atomic_fetch_add(&s_pm_rec[ovl], 1, __ATOMIC_RELAXED);
    char path[1200];
    snprintf(path, sizeof path, "%s" JR_SEP_S "ovl%03d_pmw%05X_%04ld_spu%X.jrec", s_pm_dir, ovl, s_ret_pc, seq, ctx->spu_id);
    FILE* f = fopen(path, "wb");
    if (!f) { __atomic_add_fetch(&s_pm_wfail, 1, __ATOMIC_RELAXED); free(rg); static int _n; if (_n++ < 4) fprintf(stderr, "[policyrec] cannot write %s\n", path); return; }
    setvbuf(f, NULL, _IOFBF, 1 << 20);
    jr_hdr h; memset(&h, 0, sizeof h);
    memcpy(h.magic, JR_MAGIC, 8);
    h.version = JR_VERSION; h.hdr_size = sizeof h; h.state_size = sizeof(jr_state); h.ev_size = sizeof(jr_ev);
    h.ovl = ovl; h.entry_pc = s_ret_pc; h.ret_pc = ctx->pc & SPU_LS_MASK; h.seq = (uint32_t)seq; h.spu_id = ctx->spu_id;
    h.n_ev = t->n_ev; h.data_len = t->n_data; h.n_end_lines = n_lines;
    h.t_ms = t->pm_t0_ms; h.dur_ns = dur_ns;
    h.n_irq = t->n_irq; h.n_irq_lr = t->n_irq_lr; h.n_get = t->n_get; h.n_put = t->n_put;
    h.n_atom = t->n_atom; h.n_stop = t->n_stop; h.get_bytes = t->get_bytes; h.put_bytes = t->put_bytes;
    h.reserved[0] = 1u; h.reserved[1] = (uint32_t)t->pm_si; h.reserved[2] = (uint32_t)ovl;
    h.reserved[3] = (uint32_t)ctx->resident_ovl; h.reserved[4] = t->depth0; h.reserved[5] = n_rg; h.reserved[6] = shape_code;
    int ok = jr_write_all(f, &h, sizeof h) && jr_write_all(f, &t->st0, sizeof t->st0) &&
             jr_write_all(f, t->gpr0, sizeof t->gpr0) && jr_write_all(f, t->ls0, SPU_LS_SIZE) &&
             jr_write_all(f, t->ev, (size_t)t->n_ev * sizeof(jr_ev)) &&
             (!t->n_data || jr_write_all(f, t->data, t->n_data)) &&
             jr_write_all(f, &t->st1, sizeof t->st1) && jr_write_all(f, ctx->gpr, sizeof t->gpr0);
    for (uint32_t a = 0; ok && a < SPU_LS_SIZE; a += 16)
        if (memcmp(ctx->ls + a, t->ls0 + a, 16))
            ok = jr_write_all(f, &a, 4) && jr_write_all(f, ctx->ls + a, 16);
    ok = ok && (!n_rg || jr_write_all(f, rg, (size_t)n_rg * sizeof *rg)) && jr_write_all(f, "JEND", 4);
    free(rg);
    if (fclose(f) != 0) ok = 0;
    if (!ok) { remove(path); __atomic_add_fetch(&s_pm_wfail, 1, __ATOMIC_RELAXED); fprintf(stderr, "[policyrec] write failed: %s\n", path); return; }
    __atomic_add_fetch(&s_pm_written, 1, __ATOMIC_RELAXED);
    if (seq < 3)   /* loud: the first windows of each overlay say what they hold */
        fprintf(stderr, "[policyrec] WINDOW ovl %d -> %d spu 0x%X: %.1f us, %u ops (get %u put %u atomic %u irq %u stop %u), %u main-memory ranges, "
                "%u local-store lines changed, command list at window start: %s -> %s\n", ovl, ctx->resident_ovl, ctx->spu_id, dur_ns / 1e3, t->n_ev,
                t->n_get, t->n_put, t->n_atom, t->n_irq, t->n_stop, n_rg, n_lines, sh.shape, path);
}

/* The next job call: the window ends here (before the job runs). */
static void jr_pm_close(jr_tls* t, spu_context* ctx)
{
    const int mine = t->active && t->recording && t->ctx == ctx;
    t->pm = 0; t->active = 0; t->recording = 0;
    if (!mine) { __atomic_add_fetch(&s_pm_stale, 1, __ATOMIC_RELAXED); return; }   /* the window of a context that is gone */
    const uint64_t ns = jr_ns(jr_qpc() - t->pm_q0), now_ms = jr_ms_now();
    if (t->overflow) { __atomic_add_fetch(&s_pm_ovf, 1, __ATOMIC_RELAXED); }
    else if (ns > s_pm_maxms * 1000000ull) { __atomic_add_fetch(&s_pm_idle, 1, __ATOMIC_RELAXED); }
    else {
        const uint64_t w0 = jr_qpc();
        jr_pm_write(t, ctx, ns);
        __atomic_add_fetch(&s_rec_ns, (long long)jr_ns(jr_qpc() - w0), __ATOMIC_RELAXED);
    }
    const long long last = s_pm_last_stat_ms;
    if (now_ms - (uint64_t)last >= (uint64_t)s_stat_sec * 1000u &&
        __atomic_compare_exchange_n(&s_pm_last_stat_ms, (long long*)&last, (long long)now_ms, 0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED))
        jr_pm_stat_print(now_ms);
    JR_PM_AFTER_CLOSE(ctx);
}

/* ---- replay -------------------------------------------------------------- */
/* The window starts: what the lifted caller (WWS PM function 0x3148) does after its job call returned -- host_depth--,
 * spu_img_restore -- and then its continuation at 0x3218, which the host registered (see the header comment). */
static void jr_pm_replay_entry(spu_context* ctx)
{
    jr_tls* t = t_jr;
    ctx->host_depth--;
    ctx->image_id = ctx->module_img_a00 ? ctx->module_img_a00 : (int32_t)t->f->h->reserved[1];
    ctx->pc = t->f->h->entry_pc;
    spu_indirect_branch(ctx);
}

/* A job call during a replay: the end of a policy-module window. Returns only if this is not that. */
static void jr_pm_replay_job(spu_context* ctx)
{
    jr_tls* t = t_jr;
    if (!t || !t->pm_replay || !t->active || !t->replaying || t->ctx != ctx || t->pm_done) return;
    const uint32_t pc = ctx->pc & SPU_LS_MASK;
    if ((ctx->gpr[0]._u32[0] & SPU_LS_MASK) != s_ret_pc || ctx->resident_ovl < 200 ||
        ctx->resident_ovl >= JR_MAX_OVL || pc < 0x4000u)
        return;
    if (ctx->irq_saved || ctx->ls != ctx->ls_store || ctx->tramp_fn) return;
    const jr_file* f = t->f;
    t->pm_done = 1;
    if (t->cur[0] != f->ns[0] || t->cur[1] != f->ns[1]) {
        const int s = t->cur[0] != f->ns[0] ? 0 : 1;
        const jr_ev* e = &f->ev[f->sidx[s][t->cur[s]]];
        t->pm_pass = 0;
        snprintf(t->pm_why, sizeof t->pm_why, "next job call (pc 0x%05X) reached with operations missing: stream %d replayed %u of %u; next recorded %s 0x%X a=0x%X b=0x%X",
                 pc, s, t->cur[s], f->ns[s], s_ev_name[e->type < 8 ? e->type : 0], e->ch, e->a, e->b);
    } else {
        if (!t->pm_rec_ls) t->pm_rec_ls = (uint8_t*)malloc(SPU_LS_SIZE);
        memcpy(t->pm_rec_ls, f->ls0, SPU_LS_SIZE);
        for (uint32_t i = 0; i < f->h->n_end_lines; i++) {
            uint32_t a; memcpy(&a, f->end_lines + 20 * i, 4);
            memcpy(t->pm_rec_ls + (a & SPU_LS_MASK & ~15u), f->end_lines + 20 * i + 4, 16);
        }
        t->pm_pass = jr_compare_end(f, ctx, t->pm_rec_ls, t->pm_why, sizeof t->pm_why);
    }
    spu_halt(ctx);   /* unwind out of the dispatch without running the job: spu_run_with_halt returns */
}
