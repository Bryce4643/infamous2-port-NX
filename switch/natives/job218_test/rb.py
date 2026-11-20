"""rb.py [variant] [native.c] -- rebuild the host replay exe with the native and run the 60 job-218 recordings with the native ON (1) and as a check run (2).
Prints the pass counts, the per-function native / declined counts of the check run and every 'check DIFFER' line."""
import os, re, subprocess, sys

S = os.environ.get("I2_SPIKE_ROOT") or str(__import__("pathlib").Path(__file__).resolve().parents[4])
W = S + "/codex-work/2026-11-20/job218-native"
variant = sys.argv[1] if len(sys.argv) > 1 else "nat2"
native = sys.argv[2] if len(sys.argv) > 2 else S + "/upstream-052/switch/natives/job218_native.c"
extra = os.environ.get("NATIVE_DEFS", "")
scope = ["systemd-run", "--user", "--scope", "-q", "-p", "MemoryMax=4G", "-p", "MemorySwapMax=0"]
d = W + "/host/build/" + variant
for f in ("replay", "native_job218_native.c.o", "native_fuzz_native.c.o"):
    if os.path.exists(d + "/" + f):
        os.remove(d + "/" + f)
env = dict(os.environ, MODS="jobmod_ab654d30fd90_efe70", JOBS="2", NATIVE_SRCS=native, NATIVE_DEFS=extra)
r = subprocess.run(scope + [sys.executable, "-I", W + "/host/build.py", variant], env=env, capture_output=True, text=True)
if r.returncode:
    print("BUILD FAILED\n", (r.stdout + r.stderr)[-4000:])
    sys.exit(1)
for m in (1, 2):
    rep = "%s/out/rb_%s_%d.txt" % (W, variant, m)
    env = dict(os.environ, PS3_JOBREPLAY=W + "/rec218", PS3_JOBREPLAY_THREADS="1", PS3_JOBREPLAY_REPORT=rep, PS3_JOBREPLAY_RESIDENT="soft",
               PS3_NATIVE_J218=str(m))
    for k in ("PS3_J218_FUZZ", "PS3_J218_BENCH"):
        env.pop(k, None)
    p = subprocess.run(scope + [d + "/replay"], env=env, capture_output=True, text=True)
    rows = [l.split("\t") for l in open(rep, errors="replace").read().split("\n") if l.startswith(("PASS", "FAIL"))]
    print("mode %d: replay %d PASS %d FAIL" % (m, sum(1 for x in rows if x[0] == "PASS"), sum(1 for x in rows if x[0] == "FAIL")))
    for x in rows:
        if x[0] == "FAIL":
            print("  FAIL", x[1], x[5][:200]); break
    st = [l for l in p.stderr.split("\n") if l.startswith("[j218] ") and "calls;" in l]
    if st and m == 2:
        for mm in re.finditer(r"; (\w+) 0x[0-9A-F]+: native (\d+), declined (\d+) \(args (\d+), overlap (\d+), fpcr (\d+), short (\d+)\), groups (\d+) \((\d+) not raw, (\d+) of those redone exact\)(?:, hazard map (\d+))?(?:, compared (\d+), differ (\d+))?", st[-1]):
            print("   %-8s native %-6s declined %-5s (args %s overlap %s) groups %s (%s not raw, %s exact) compared %s differ %s" % (
                mm.group(1), mm.group(2), mm.group(3), mm.group(4), mm.group(5), mm.group(8), mm.group(9), mm.group(10), mm.group(12), mm.group(13)) + ("  [hazard map %s]" % mm.group(11) if mm.group(11) else ""))
    for l in p.stderr.split("\n"):
        if "check DIFFER" in l:
            print("  ", l[:300])
