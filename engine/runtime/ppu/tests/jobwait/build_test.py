"""Build the real-path job-wait test (host x86-64, clang 22 from tools-cache).

usage: python3 -I build_test.py <variant> [--san=thread|address]   variant: hook | nohook
  hook   : the runtime as it is (PS3_JOBWAIT_HOOK call sites live)
  nohook : the SPU runtime compiled with -DPS3_JW_NO_CALLSITES: the negative control (no writer ever notifies)

Everything the test exercises is the repository's own code, compiled unmodified:
  * the lifted poll functions, extracted verbatim from work/port-switch/recompiled (tools/extract_hot.py)
  * engine/runtime/ppu/ppu_loader.cpp (lv2_syscall, the guest memory accessors)
  * engine/runtime/syscalls/*.c (lv2_try_syscall's table, sys_timer_usleep, ps3_jobwait.c)
  * engine/runtime/spu/*.c (spu_wrch -> the MFC PUT and lock-line paths, coherence)
Only what a guest process brings (thread bootstrap, the HLE tables, the lifted function table) is stubbed, in
stubs_gen.cpp, generated from the link's own undefined-symbol list.
"""
import glob
import os
import re
import subprocess
import sys
import time
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
R = os.path.abspath(os.path.join(HERE, "..", "..", "..", "..", ".."))          # <repo>
W = os.environ.get("JW_OUT", R + "/work/jobwait-test")                          # scratch: objects, hot.cpp, binaries
CLANG = R + "/tools-cache/llvm/bin/clang"
CLANGXX = R + "/tools-cache/llvm/bin/clang++"
variant = sys.argv[1]
assert variant in ("hook", "nohook", "noclosure")
san = next((a.split("=")[1] for a in sys.argv[2:] if a.startswith("--san=")), "")
out = f"{W}/{variant}{'-' + san if san else ''}"
os.makedirs(out, exist_ok=True)
subprocess.run([sys.executable, "-I", f"{HERE}/extract_hot.py", f"{W}/hot.cpp"], check=True, stdout=subprocess.DEVNULL)

inc = ["-I", R + "/work/port-switch/recompiled", "-I", R + "/engine/include", "-I", R + "/engine/runtime/ppu",
       "-I", R + "/engine/runtime/spu", "-I", R + "/engine/runtime/memory", "-I", R + "/engine/runtime/syscalls",
       "-I", R + "/engine/runtime/prx", "-I", R + "/engine/runtime/platform", "-I", R + "/engine/libs/video",
       "-I", R + "/engine/runtime/ppu/tests", "-I", R + "/engine/libs/spurs"]
common = ["-O1", "-g", "-fno-strict-aliasing", "-fwrapv", "-ffp-contract=off", "-w", "-D_GNU_SOURCE", "-pthread"]
if san:
    common += [f"-fsanitize={san}", "-fno-omit-frame-pointer"]
cflags = ["-std=gnu17"] + common
cxxflags = ["-std=gnu++20"] + common
if variant == "noclosure":
    cflags += ["-DPS3_JW_TEST_NO_CLOSURE"]
if variant == "nohook":
    cflags += ["-DPS3_JW_NO_CALLSITES"]
    cxxflags += ["-DPS3_JW_NO_CALLSITES"]

c_sources = []
for d in ("runtime/spu", "runtime/syscalls", "runtime/prx", "runtime/diag"):
    for f in sorted(glob.glob(f"{R}/engine/{d}/*.c")):
        if f.endswith("spu_dispatch_mt.c"):
            continue
        c_sources.append(f)
c_sources.append(R + "/engine/libs/spurs/spurs_native.c")
c_sources.append(f"{HERE}/spu_shim.c")
for f in ("win32_compat.c", "host_place.c"):
    c_sources.append(f"{R}/engine/runtime/platform/{f}")
cxx_sources = [R + "/engine/runtime/ppu/ppu_loader.cpp", f"{W}/hot.cpp", f"{HERE}/test_jobwait_real.cpp"]


def compile_one(src):
    obj = f"{out}/{os.path.basename(src)}.o"
    if os.path.exists(obj) and os.path.getmtime(obj) >= max(os.path.getmtime(src), os.path.getmtime(R + "/engine/runtime/spu/spu_dma.h"),
                                                         os.path.getmtime(R + "/engine/runtime/syscalls/ps3_jobwait.h")):
        return obj, 0, ""
    cc, fl = (CLANGXX, cxxflags) if src.endswith(".cpp") else (CLANG, cflags)
    r = subprocess.run([cc, *fl, *inc, "-c", src, "-o", obj], capture_output=True, text=True)
    return obj, r.returncode, r.stderr[-2500:]


t = time.time()
objs = []
with ThreadPoolExecutor(max_workers=3) as ex:
    for obj, rc, err in ex.map(compile_one, c_sources + cxx_sources):
        if rc:
            print("COMPILE FAIL", obj, "\n", err)
            sys.exit(1)
        objs.append(obj)
print(f"compiled {len(objs)} objects in {time.time() - t:.0f}s")

# link, with generated stubs for whatever is still undefined
known = f"{HERE}/stubs_known.cpp"
link = [CLANGXX, *cxxflags, *objs, "-lpthread", "-lm", "-ldl", "-o", f"{out}/test_jobwait_real"]
if os.path.exists(known):
    kobj = f"{out}/stubs_known.o"
    r = subprocess.run([CLANGXX, *cxxflags, *inc, "-c", known, "-o", kobj], capture_output=True, text=True)
    if r.returncode:
        print(r.stderr[-3000:]); sys.exit(1)
    link.insert(len(link) - 4, kobj)
r = subprocess.run(link, capture_output=True, text=True)
und = sorted(set(re.findall(r"undefined reference to `([^']+)'", r.stderr)))
print("link rc", r.returncode, "undefined:", len(und))
if und:
    print(" ".join(und))
    print(r.stderr[-1500:] if r.returncode and not und else "")
sys.exit(r.returncode)
