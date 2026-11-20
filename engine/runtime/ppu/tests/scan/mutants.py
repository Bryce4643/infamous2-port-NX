"""Negative controls: one-line corruptions of ppu_scan_native.h.  build_test.py --mutant=N applies number N (1-based) to a
copy of the header; the test built from it MUST fail (run_scan_tests.sh checks).  MUTANTS = [(name, old text, new text)].
The old text occurs exactly once in the header.  The last entry is the one a host test cannot see (an arm64 barrier)."""
MUTANTS = [
    ("done is min > ticket, not >=", "o.result = fin >= ticket ? 1u : 0u;", "o.result = fin > ticket ? 1u : 0u;"),
    ("lane 6 left out of the minimum", "fin = r9 < l6 ? r9 : l6;", "fin = r9;"),
    ("r9 (min of lanes 0..5) is the middle lanes only", "r9 = lane0 < mid ? lane0 : mid;", "r9 = mid;"),
    ("lane 0 is not masked out of the middle minimum", "const u16x8 keep = { 0xFFFF, 0xFFFF, 0, 0, 0, 0, 0, 0xFFFF };", "const u16x8 keep = { 0xFFFF, 0, 0, 0, 0, 0, 0, 0xFFFF };"),
    ("the saved-LR store of func_0038ABF8 goes to the wrong slot", "const uint32_t ea[2] = { fc, fc + 0x90u };", "const uint32_t ea[2] = { fc, fc + 0x98u };"),
    ("a stale token reads as not done", "o.early = 1; o.result = 1; o.r4 = 1;", "o.early = 1; o.result = 0; o.r4 = 1;"),
    ("func_00032F24 does not clear the token count when done", "if (o.result) { wr8(m, r3 + 0x66C, 0); ctx->gpr[3] = 2; } else ctx->gpr[3] = 1;", "if (o.result) { ctx->gpr[3] = 2; } else ctx->gpr[3] = 1;"),
    ("func_00323D8C returns 2 for a running job", "ctx->gpr[3] = 1;                                                  /* r4: func_0038ABF8's, which func_00032F24 passes on */", "ctx->gpr[3] = 2;                                                  /* r4: func_0038ABF8's, which func_00032F24 passes on */"),
    ("func_00032F24 handles the count 0 path itself", "if (rd8(m, a_cnt) == 0) { decline(ctx, body, F_32F24, D_COUNT0); return; }", "if (rd8(m, a_cnt) == 0) { ctx->gpr[3] = 2; return; }"),
    ("the stack stores are not byte swapped", "VM_MM_ST(uint64_t, &m, ea[i], __builtin_bswap64(v[i]));", "VM_MM_ST(uint64_t, &m, ea[i], v[i]);"),
    ("the frame-alias test of func_00323D8C is gone", "if (PPSN_UNLIKELY(hit(a_1d8, 4, lo, size) || hit(a_190, 4, lo, size))) { decline(ctx, body, F_323D8C, D_ALIAS); return; }", "if (0) { decline(ctx, body, F_323D8C, D_ALIAS); return; }"),
    ("the idle scan of func_0029A8EC writes", "            nodes++;\n            if (o.result) { ready = true; break; }", "            nodes++; wr8(m, tok + 1, 0);\n            if (o.result) { ready = true; break; }"),
    ("func_00323D8C does not write its callee frames", "st_run<13>(m, ea, v, fc, fa + 0xB0u);", "(void)ea; (void)v;"),
    ("[arm64 only] the acquire fence after the first lane is gone", "PPU_FENCE(acq_rel);                                         /* lwsync */", "/* no fence */"),
]
SURVIVES_ON_X86 = {4, len(MUTANTS)}    # 1-based numbers a host test cannot kill: #4 reads lane 0 a second time after the fence, which only a CONCURRENT write
                                       # can tell from the first read (equivalent on static memory); the last is the barrier itself
