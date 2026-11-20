# job 218 native tests (host, x86-64)

Tests of `switch/natives/job218_native.c` through the engine's own dispatch path (hooks in the Switch lift, `spu_native_entry`,
the job replay of the recordings of `native-jobs/rec_all/ovl218_*`). Nothing here is part of the Switch build.

The harness is the job-replay oracle of `codex-work/2026-11-20/spurs-replay/host` (copied to `codex-work/2026-11-20/job218-native/host` with three changes:
`build.py` takes the job modules from the SWITCH lift (`JLIFT`, default `upstream-052/work/port-switch/spu`, the one with the native hooks) and
compiles `NATIVE_SRCS` (NEON natives; `x86neon.h` stands in for `arm_neon.h`), and the default runtime tree is a snapshot `eng/`).

* `x86neon.h`     the NEON intrinsics the natives use, on SSE4.1/AVX2/FMA (MXCSR in round-toward-zero + FTZ + DAZ, as the SPU run sets it)
* `rb.py`         rebuild + replay the 60 recordings with the natives on (mode 1) and as a check run (mode 2, `PS3_NATIVE_J218=2`): pass counts and per-function native / declined / differ
* `fuzz_native.c` `PS3_J218_FUZZ=<rounds>`: every call that reaches a native first runs <rounds> mutated copies of itself, native model vs lifted function, whole local store + ABI registers;
                  `PS3_J218_HDEP=0..5` the dependency pattern of the hierarchy lists, `PS3_J218_BENCH=<reps>` timing (x86, model alone)
* `fz.py`         build + run the fuzz exe
* `mut.py`        mutation and negative controls: one text mutation of the native a variant, replay (and with --fuzz the fuzz) must fail; `img_219` registers the natives for another image: none may run
* `trace_native.c` records entry/exit state of lifted functions (used to read the formats)

`python3 -I rb.py nat2`; `python3 -I fz.py 150`; `python3 -I mut.py [--fuzz] [names]`. Each needs the clang of `infamous2-port/tools-cache`
and `systemd-run` (memory cap 4G, no swap); the scripts use absolute paths of this machine's tree.

`host/` is a copy of the scratch harness sources (build.py, replay_suite.py, replay_main.c, stubs.c, gen_register.py, gen_pm_cont.py) for reference; the scripts above run from
`codex-work/2026-11-20/job218-native` (the same files, plus the runtime snapshot `eng/`, the recording links `rec218/` and the build directories). Results: that folder's RESULT.md.
