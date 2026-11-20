"""fz.py [rounds] [VAR=value ...] -- build the fuzz exe (host/fuzz_native.c + the repo's job218_native.c) and run the 60 recordings with PS3_J218_FUZZ=<rounds>.
Extra VAR=value arguments go to the environment (PS3_J218_HDEP, PS3_J218_FUZZ_SEED, PS3_J218_BENCH ...). Prints the [j218-fuzz] / [j218-bench] lines."""
import os, subprocess, sys

S = os.environ.get("I2_SPIKE_ROOT") or str(__import__("pathlib").Path(__file__).resolve().parents[4])
W = S + "/codex-work/2026-11-20/job218-native"
rounds = sys.argv[1] if len(sys.argv) > 1 else "60"
extra = dict(a.split("=", 1) for a in sys.argv[2:] if "=" in a)
scope = ["systemd-run", "--user", "--scope", "-q", "-p", "MemoryMax=4G", "-p", "MemorySwapMax=0"]
d = W + "/host/build/fuzz"
if not os.environ.get("NOBUILD"):
    for f in ("replay", "native_job218_native.c.o", "native_fuzz_native.c.o"):
        if os.path.exists(d + "/" + f):
            os.remove(d + "/" + f)
    env = dict(os.environ, MODS="jobmod_ab654d30fd90_efe70", JOBS="2", NATIVE_SRCS=W + "/host/fuzz_native.c",
               NATIVE_DEFS="-I" + S + "/upstream-052/switch/natives " + os.environ.get("EXTRA_DEFS", ""))
    r = subprocess.run(scope + [sys.executable, "-I", W + "/host/build.py", "fuzz"], env=env, capture_output=True, text=True)
    if r.returncode:
        print("BUILD FAILED\n", (r.stdout + r.stderr)[-4000:])
        sys.exit(1)
env = dict(os.environ, PS3_JOBREPLAY=W + "/rec218", PS3_JOBREPLAY_THREADS="1", PS3_JOBREPLAY_REPORT=W + "/out/fz_run.txt", PS3_JOBREPLAY_RESIDENT="soft",
           PS3_NATIVE_J218="1", PS3_J218_FUZZ=rounds, **extra)
p = subprocess.run(scope + [d + "/replay"], env=env, capture_output=True, text=True)
for l in p.stderr.split("\n"):
    if "j218-fuzz" in l or "j218-bench" in l:
        print(l[:300])
rows = [l.split("\t")[0] for l in open(W + "/out/fz_run.txt", errors="replace").read().split("\n") if l.startswith(("PASS", "FAIL"))]
print("replay: %d PASS %d FAIL" % (rows.count("PASS"), rows.count("FAIL")))
