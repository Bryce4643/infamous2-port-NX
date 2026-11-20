# Switch renderer PGO

Build the ordinary Switch objects with the existing toolchain and LSFG SDK. Then run `python3 switch/pgo/fetch_runtime.py` and `bash switch/build.sh renderer-pgo` with the usual `SWITCH_DEV_IMAGE` and `SWITCH_LSFG_SDK` settings. The training launcher is `work/build-switch-pgo/Infamous2Recomp.nro`. The training build uses LLVM 22.1.8 IR execution counters in five C modules covering FIFO processing, RSX dispatch, draw preparation, vertex fetch and the Vulkan backend.

Use the logged launcher with the usual 540p route settings, LSFG enabled and the existing DLL. The training launcher selects 3×. Play from the dock to the tower and hold the tower-facing angle for at least 35 seconds. The launcher thread alternates two cumulative checkpoints in `sdmc:/switch/infamous2-port/logs/` every 30 seconds and attempts one more on normal exit. Wait longer if a stack capture is running. Each completed write is synced and logged with its slot and elapsed time.

Pull `stderr.log`, `renderer-a.profraw` and `renderer-b.profraw`. Use the last successful checkpoint from this run. If the app lost power during a write, use the last intact slot from this run. Never sum checkpoints from a single launch. With the matching LLVM installation, run:

```sh
python3 switch/pgo/check_profile.py renderer-a.profraw tower.profdata \
    --profdata tools-cache/llvm/bin/llvm-profdata
```

Substitute the selected slot. The check requires executed internal functions in all five modules. The counters record execution frequency. Compare FPS and render-thread time later on a profile-use build with instrumentation removed and the same clocks and camera.

Build the logged and quiet launchers with the same SDK image and LSFG SDK used for the training build.

```sh
bash switch/build.sh renderer-pgo-use tower.profdata
```

Both launchers are under `work/build-switch-pgo-use/`. This target consumes the five renderer profiles and links those modules with the Switch write-tracking stubs using full LTO. Missing or stale function profiles fail the compile. The two launchers share the same executable, select 3× frame generation when LSFG is enabled, and omit the training counters and checkpoint writer.
