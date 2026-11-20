"""Build the real-path test of the native job-status scan (host x86-64, clang from tools-cache).

usage: python3 -I build_test.py [--san=address,undefined] [--mutant=N] [--tag=name]
  default      : the header as it is in the tree (engine/runtime/ppu/ppu_scan_native.h)
  --mutant=N   : the same header with mutation N applied (mutants.py): a negative control, the test must fail
  --san=...    : -fsanitize=... for every object (ASan + UBSan: --san=address,undefined)

What is real: engine/runtime/ppu/ppu_loader.cpp (the guest accessors, the hook registry, ppu_hook_call, ppu_indirect_call,
which includes ppu_scan_native.h itself), engine/runtime/{spu,syscalls,prx,diag}/*.c, and the four lifted functions with their
hook entries, extracted verbatim from work/port-switch/recompiled (extract_hot.py).  The test TU includes its own copy of the
header under test (mutated or not) in a private namespace and installs ITS hooks through the real registry.
Only the guest process (HLE tables, the other lifted functions the four call: logging stubs) is stubbed.
"""
import glob
import os
import re
import subprocess
import sys
import time
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
R = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../../../.."))
W = os.environ.get("SCAN_OUT", os.path.join(os.environ.get("TMPDIR", "/tmp"), "scan-test"))
CLANG = R + "/tools-cache/llvm/bin/clang"
CLANGXX = R + "/tools-cache/llvm/bin/clang++"
san = next((a.split("=")[1] for a in sys.argv[1:] if a.startswith("--san=")), "")
mut = int(next((a.split("=")[1] for a in sys.argv[1:] if a.startswith("--mutant=")), "0"))
tag = next((a.split("=")[1] for a in sys.argv[1:] if a.startswith("--tag=")), "")
sdir = (san.replace(",", "+") if san else "plain")
objdir = f"{W}/{sdir}/obj"
out = f"{W}/{sdir}/{tag or ('mut%d' % mut if mut else 'real')}"
os.makedirs(objdir, exist_ok=True)
os.makedirs(out, exist_ok=True)

subprocess.run([sys.executable, "-I", f"{HERE}/extract_hot.py", f"{W}/hot.cpp", os.environ.get("SCAN_LIFT", R + "/work/port-switch/recompiled")], check=True, stdout=subprocess.DEVNULL)

header = os.environ.get("SCAN_HEADER_SRC", R + "/engine/runtime/ppu/ppu_scan_native.h")
if mut:
    sys.path.insert(0, HERE)
    import mutants
    text = open(header).read()
    name, old, new = mutants.MUTANTS[mut - 1]
    assert text.count(old) == 1, f"mutant {mut} ({name}): the text to replace occurs {text.count(old)} times"
    header = f"{out}/ppu_scan_native.h"
    open(header, "w").write(text.replace(old, new))
    print(f"mutant {mut}: {name}")

inc = ["-I", os.environ.get("SCAN_LIFT", R + "/work/port-switch/recompiled"), "-I", R + "/engine/include", "-I", R + "/engine/runtime/ppu",
       "-I", R + "/engine/runtime/spu", "-I", R + "/engine/runtime/memory", "-I", R + "/engine/runtime/syscalls",
       "-I", R + "/engine/runtime/prx", "-I", R + "/engine/runtime/platform", "-I", R + "/engine/libs/video",
       "-I", R + "/engine/runtime/ppu/tests", "-I", R + "/engine/libs/spurs"]
common = [os.environ.get("SCAN_OPT", "-O1"), "-g", "-fno-strict-aliasing", "-fwrapv", "-ffp-contract=off", "-w", "-D_GNU_SOURCE", "-pthread"]
if san:
    common += [f"-fsanitize={san}", "-fno-omit-frame-pointer", "-fno-sanitize=alignment,function"]
cflags = ["-std=gnu17"] + common
cxxflags = ["-std=gnu++20"] + common

c_sources = []
for d in ("runtime/spu", "runtime/syscalls", "runtime/prx", "runtime/diag"):
    for f in sorted(glob.glob(f"{R}/engine/{d}/*.c")):
        if f.endswith("spu_dispatch_mt.c"):
            continue
        c_sources.append(f)
c_sources.append(R + "/engine/libs/spurs/spurs_native.c")
for f in ("win32_compat.c", "host_place.c"):
    c_sources.append(f"{R}/engine/runtime/platform/{f}")
# the loader includes ppu_scan_native.h: its object depends on it too
dep_mtime = max(os.path.getmtime(R + "/engine/runtime/spu/spu_dma.h"), os.path.getmtime(R + "/engine/runtime/syscalls/ps3_jobwait.h"))
cxx_shared = [R + "/engine/runtime/ppu/ppu_loader.cpp", f"{W}/hot.cpp", R + "/engine/runtime/ppu/tests/jobwait/stubs_known.cpp"]


def compile_one(src, extra=(), obj=None, deps=()):
    obj = obj or f"{objdir}/{os.path.basename(src)}.o"
    newest = max([os.path.getmtime(src), dep_mtime] + [os.path.getmtime(d) for d in deps])
    if os.path.exists(obj) and os.path.getmtime(obj) >= newest:
        return obj, 0, ""
    cc, fl = (CLANGXX, cxxflags) if src.endswith(".cpp") else (CLANG, cflags)
    r = subprocess.run([cc, *fl, *inc, *extra, "-c", src, "-o", obj], capture_output=True, text=True)
    return obj, r.returncode, r.stderr[-3000:]


t = time.time()
objs = []
jobs = [(s, (), None, ()) for s in c_sources]
jobs.append((cxx_shared[0], (), None, (R + "/engine/runtime/ppu/ppu_scan_native.h", R + "/engine/runtime/ppu/ppu_mm_gate.h")))
jobs.append((cxx_shared[1], (), None, (R + "/work/port-switch/recompiled/ppu_recomp.h",)))
jobs.append((cxx_shared[2], (), None, ()))
with ThreadPoolExecutor(max_workers=1) as ex:
    for obj, rc, err in ex.map(lambda j: compile_one(j[0], j[1], j[2], j[3]), jobs):
        if rc:
            print("COMPILE FAIL", obj, "\n", err)
            sys.exit(1)
        objs.append(obj)
print(f"runtime + hot objects: {len(objs)} in {time.time() - t:.0f}s")

# stubs: every lifted function the four call (they are not in the TU), a logging effect each
nm = subprocess.run(["nm", "-u", f"{objdir}/hot.cpp.o"], capture_output=True, text=True).stdout
und = sorted(set(l.split()[-1] for l in nm.splitlines()))
funcs = [u for u in und if re.fullmatch(r"_Z\d+func_[0-9A-F]{8}P11ppu_context", u)]
defined = subprocess.run(["nm", "--defined-only", f"{objdir}/stubs_known.cpp.o"], capture_output=True, text=True).stdout
with open(f"{objdir}/stubs_gen.cpp", "w") as f:
    f.write('#include "ppu_recomp.h"\nextern "C" void scan_stub_effect(ppu_context*, uint32_t);\n')
    for u in funcs:
        a = re.search(r"func_([0-9A-F]{8})", u).group(1)
        if u in defined:
            continue
        f.write(f"void func_{a}(ppu_context* ctx) {{ scan_stub_effect(ctx, 0x{a}u); }}\n")
objs.append(compile_one(f"{objdir}/stubs_gen.cpp", (), f"{objdir}/stubs_gen.o")[0])

test_o, rc, err = compile_one(f"{HERE}/test_scan_real.cpp", [f'-DSCAN_HEADER="{header}"'], f"{out}/test_scan_real.o",
                              (header, f"{R}/engine/runtime/ppu/ppu_scan_native.h"))
if rc:
    print("COMPILE FAIL test_scan_real\n", err)
    sys.exit(1)
objs.append(test_o)
link = [CLANGXX, *cxxflags, *objs, "-lpthread", "-lm", "-ldl", "-o", f"{out}/test_scan_real"]
r = subprocess.run(link, capture_output=True, text=True)
und = sorted(set(re.findall(r"undefined reference to `([^']+)'", r.stderr)))
print("link rc", r.returncode, "undefined:", len(und), "->", f"{out}/test_scan_real")
if und:
    print(" ".join(und))
if r.returncode and not und:
    print(r.stderr[-1500:])
sys.exit(r.returncode)
