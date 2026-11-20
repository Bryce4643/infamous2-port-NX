"""mut.py -- mutation and negative controls of switch/natives/job218_native.c through the host job-replay oracle.
usage: python3 -I mut.py [name ...]     (no name: all)   -> one line per control: variant, replay result (mode 1 = native on, mode 2 = check run)
Each variant is the native source with ONE text mutation (or a broken image id), built into its own copy of the replay exe
(the lifted module objects are shared by copy) and run over the 60 recordings of job 218. EXPECT: the mutations must FAIL the replay
(mode 1) or show 'differ N' in the check run (mode 2); the negative control (native registered for another image) must show
the native did not run (no [j218] stats at all) and the replay must still pass."""
import os, re, shutil, subprocess, sys

S = os.environ.get("I2_SPIKE_ROOT") or str(__import__("pathlib").Path(__file__).resolve().parents[4])
W = S + "/codex-work/2026-11-20/job218-native"
SRC = S + "/upstream-052/switch/natives/job218_native.c"
BASE = W + "/host/build/nat2"
REC = W + "/rec218"
src = open(SRC).read()

MUT = {
    # name: (old text, new text, what it breaks)
    "q15_sqrt2": ("#define F_SQ2   0x3FB504F3u", "#define F_SQ2   0x3FB504F4u", "0x1A570 component scale off by one ulp"),
    "q15_shift": ("q15_cvt(vshrq_n_u32(w, 17))", "q15_cvt(vshrq_n_u32(w, 16))", "0x1A570 first packed component shifted by one bit"),
    "q15_perm": ("case 1:  o[0] = xa; o[1] = xw; o[2] = xb; o[3] = xc; break;", "case 1:  o[0] = xw; o[1] = xa; o[2] = xb; o[3] = xc; break;", "0x1A570 index 1 placed as index 0"),
    "q15_slot": ("sl[j] = be16(L + 2 * j);", "sl[j] = be16(L + 2 * (j ^ 1));", "0x1A570 slot of a quaternion taken from its neighbour"),
    "q15_order": ("static const uint8_t order[8] = { 3, 6, 1, 7, 5, 0, 4, 2 };", "static const uint8_t order[8] = { 0, 1, 2, 3, 4, 5, 6, 7 };", "0x1A570 store order (only visible when two slots name one joint)"),
    "q15_nohaz": ("OVL(at, at + 16, data, dEnd) || ", "0 || ", "0x1A570 hazard check against the data dropped (only visible when a store hits the data)"),
    "copy_short": ("memcpy(ls + d, ls + s, (size_t)span);", "memcpy(ls + d, ls + s, (size_t)(span - 16));", "0x13FC0 last quadword not copied"),
    "copy_r14": ("gpr[14]._u32[k] = gpr[4]._u32[k];", "gpr[14]._u32[k] = gpr[3]._u32[k];", "0x13FC0 r14 (a register a caller may read) wrong (check run only)"),
    "copy_overlap": ("if (n && d != s && OVL(d, d + span, s, s + span)) { *why = DECL_OVERLAP; return 0; }", "", "0x13FC0 overlap check dropped (only visible with overlapping copies)"),
    "blend_t": ("#define F_K512  0x3B000000u", "#define F_K512  0x3B000001u", "0x16320 output weight constant (existing native)"),
    "hier_rev": ("for (uint32_t g = 0; g < groups; g++) hier_one(", "for (uint32_t g = groups; g-- > 0;) hier_one(", "0x179C0 groups in reverse order (a dependency between groups must break)"),
    "hier_flag": ("L100_81 = vdupq_laneq_u32(flag, 1)", "L100_81 = vdupq_laneq_u32(flag, 2)", "0x179C0 inverse-scale flag of joint 1 taken from joint 2"),
    "hier_two": ("const V one = K_(F_ONE), half = K_(F_HALF), two = K_(0x40000000u);", "const V one = K_(F_ONE), half = K_(F_HALF), two = K_(0x40000001u);", "0x179C0 the factor 2 of the rotation of the translation"),
    "hier_scale": ("const V L73_94 = FM(lsc[2], pps[2]);", "const V L73_94 = FM(lsc[1], pps[2]);", "0x179C0 a scale product with the wrong joint"),
    "hier_spill": ("spill_regs(gpr, ls, sp, 31);\n    if (!n) return 1;\n    perm_init();", "spill_regs(gpr, ls, sp, 30);\n    if (!n) return 1;\n    perm_init();", "0x179C0 one register fewer spilled (the stack area of the store differs)"),
    "hier_wide": ("raw = vmaxvq_u32(mx) < 0x4B800000u &&", "raw = vmaxvq_u32(mx) < 0x7F800000u &&", "0x179C0 raw bound widened to every normal number (raw may then see overflow)"),
    "hier_zero": (" && vmaxvq_u32(mr) < 0x18000000u;", ";", "0x179C0 raw allowed with a zero scale in a reciprocal"),
    "hier_nolen": ("raw = vmaxvq_u32(vsubq_u32(len2, K_(0x0D800000u))) < (201u << 23);", "raw = 1;", "0x179C0 raw taken whatever the squared length of the rotation is"),
    "hier_noqhaz": ("OVL(w0, w1, Qa + 48ull * dmin, Qa + 48ull * dmax + 48) ||", "0 ||", "0x179C0 hazard check of the local-array reads dropped (needed when that aliases the world array)"),
    "hier_nolist": ("if (OVL(w0, w1, lo, lo + (uint64_t)lq) ||", "if (0 ||", "0x179C0 hazard check of the stores against the list dropped"),
    "hier_nopool": ("OVL(w0, w1, 0x1E100u, 0x1E500u) ||", "0 ||", "0x179C0 hazard check of the stores against the job's constants dropped"),
    "img_219": ("#define J218_IMAGE 218 ", "#define J218_IMAGE 219 ", "NEGATIVE CONTROL: the natives registered for another image: none may run"),
}


def run(variant, text, mode):
    d = W + "/host/build/" + variant
    if not os.path.isdir(d):
        shutil.copytree(BASE, d, symlinks=True)
        for f in ("replay", "native_job218_native.c.o"):
            if os.path.exists(d + "/" + f):
                os.remove(d + "/" + f)
    sf = W + "/mutsrc/" + variant + "_job218_native.c"
    os.makedirs(W + "/mutsrc", exist_ok=True)
    open(sf, "w").write(text)
    os.utime(sf, None)
    env = dict(os.environ, MODS="jobmod_ab654d30fd90_efe70", JOBS="2", NATIVE_SRCS=sf)
    r = subprocess.run(["systemd-run", "--user", "--scope", "-q", "-p", "MemoryMax=4G", "-p", "MemorySwapMax=0", sys.executable, "-I", W + "/host/build.py", variant],
                       env=env, capture_output=True, text=True)
    if r.returncode:
        return "BUILD FAILED " + (r.stdout + r.stderr)[-400:]
    out = []
    for m in mode:
        rep = "%s/out/mut_%s_%d.txt" % (W, variant, m)
        env = dict(os.environ, PS3_JOBREPLAY=REC, PS3_JOBREPLAY_THREADS="1", PS3_JOBREPLAY_REPORT=rep, PS3_JOBREPLAY_RESIDENT="soft", PS3_NATIVE_J218=str(m))
        p = subprocess.run(["systemd-run", "--user", "--scope", "-q", "-p", "MemoryMax=4G", "-p", "MemorySwapMax=0", d + "/replay"],
                           env=env, capture_output=True, text=True)
        rows = [l.split("\t") for l in open(rep, errors="replace").read().split("\n") if l.startswith(("PASS", "FAIL"))]
        npass = sum(1 for x in rows if x[0] == "PASS")
        nfail = sum(1 for x in rows if x[0] == "FAIL")
        st = [l for l in p.stderr.split("\n") if l.startswith("[j218] ") and "calls;" in l]
        ran = len([l for l in p.stderr.split("\n") if "first native run: image 218" in l])
        info = ""
        if st:
            last = st[-1]
            info = " | " + "; ".join("%s native %s differ %s" % (a, b, c or "-") for a, b, c in re.findall(r"; (\w+) 0x[0-9A-F]+: native (\d+), .*?(?:differ (\d+) )?\(", last))
            tot_differ = sum(int(x) for x in re.findall(r"differ (\d+) \(", last))
            info = " | check run differ total %d" % tot_differ if m == 2 else ""
        out.append("mode %d: replay %d PASS %d FAIL, 'first native run' lines %d%s" % (m, npass, nfail, ran, info))
    return "; ".join(out)


def run_fuzz(variant, text):
    d = W + "/host/build/" + variant
    if not os.path.isdir(d):
        shutil.copytree(BASE, d, symlinks=True)
        for f in ("replay", "native_job218_native.c.o", "native_fuzz_native.c.o"):
            if os.path.exists(d + "/" + f):
                os.remove(d + "/" + f)
    sd = W + "/mutsrc/" + variant
    os.makedirs(sd, exist_ok=True)
    open(sd + "/job218_native.c", "w").write(text)
    shutil.copy(W + "/host/fuzz_native.c", sd + "/fuzz_native.c")
    env = dict(os.environ, MODS="jobmod_ab654d30fd90_efe70", JOBS="2", NATIVE_SRCS=sd + "/fuzz_native.c")
    r = subprocess.run(["systemd-run", "--user", "--scope", "-q", "-p", "MemoryMax=4G", "-p", "MemorySwapMax=0", sys.executable, "-I", W + "/host/build.py", variant],
                       env=env, capture_output=True, text=True)
    if r.returncode:
        return "BUILD FAILED " + (r.stdout + r.stderr)[-400:]
    rep = "%s/out/fz_%s.txt" % (W, variant)
    env = dict(os.environ, PS3_JOBREPLAY=REC, PS3_JOBREPLAY_THREADS="1", PS3_JOBREPLAY_REPORT=rep, PS3_JOBREPLAY_RESIDENT="soft", PS3_NATIVE_J218="1", PS3_J218_FUZZ="60")
    p = subprocess.run(["systemd-run", "--user", "--scope", "-q", "-p", "MemoryMax=4G", "-p", "MemorySwapMax=0", d + "/replay"], env=env, capture_output=True, text=True)
    res = re.findall(r"\[j218-fuzz\] (\w+) 0x[0-9A-F]+: (\d+) cases, model took (\d+), declined (\d+), DIFFER (\d+)", p.stderr)
    return "; ".join("%s %s/%s differ %s" % (n, t, c, df) for n, c, t, dcl, df in res if int(df) or n in ("copy", "quat15"))


if __name__ == "__main__":
    args = sys.argv[1:]
    fuzz = "--fuzz" in args
    args = [a for a in args if a != "--fuzz"]
    names = args or ["none"] + list(MUT)
    if fuzz:
        for n in names:
            if n == "none":
                print("%-13s FUZZ %s" % (n, run_fuzz("fz_none", src))); continue
            old, new, what = MUT[n]
            print("%-13s FUZZ %s" % (n, run_fuzz("fz_" + n, src.replace(old, new, 1))))
            sys.stdout.flush()
        sys.exit(0)
    for n in names:
        if n == "none":
            print("%-13s %-70s %s" % (n, "no mutation (reference)", run("mut_none", src, (1, 2))))
            continue
        old, new, what = MUT[n]
        if old not in src:
            print("%-13s MUTATION TEXT NOT FOUND: %s" % (n, old[:60])); continue
        print("%-13s %-70s %s" % (n, what[:70], run("mut_" + n, src.replace(old, new, 1), (1, 2))))
        sys.stdout.flush()
