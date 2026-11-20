"""check_sysregs.py -- static guard for what the x86 shim tests cannot see: an AArch64 `mrs` / `msr` of a system register Horizon does not let a program use.

    python -I check_sysregs.py <file-or-dir> [...]        exit 1 if any access is outside the allow-list

run95 / run96: aud_common.h read `cntvct_el0` for its stats clock. The x86 tests build that clock from clock_gettime, so they never executed the
instruction; on the console the read raised an exception and the audio SPURS thread sat in the exception handler at 100% CPU (the same fault as the
run95 "tabmul hang"). Horizon does not let a program read the virtual counter (switch/horizon/horizon_pre.h, 2026-11-12); libnx reads cntpct_el0
(the system tick) and cntfrq_el0 (its frequency).
Allowed: fpcr, fpsr, cntpct_el0, cntfrq_el0, tpidr_el0, tpidrro_el0, nzcv. Anything else in an inline-asm `"mrs ..."` / `"msr ..."` string is reported.
"""
import os, re, sys

ALLOWED = {"fpcr", "fpsr", "cntpct_el0", "cntfrq_el0", "tpidr_el0", "tpidrro_el0", "nzcv"}
ASM = re.compile(r'"\s*(mrs|msr)\s+([^"]*)"', re.I)
OPERAND = re.compile(r"%\d+|%\[[^\]]*\]|[xw]\d+|xzr|wzr|sp", re.I)


def scan(path):
    bad = []
    try:
        text = open(path, errors="replace").read()
    except OSError:
        return bad
    for n, line in enumerate(text.split("\n"), 1):
        for m in ASM.finditer(line):
            rest = OPERAND.sub(" ", m.group(2).lower())
            for reg in re.findall(r"[a-z][a-z0-9_]*", rest):
                if reg not in ALLOWED:
                    bad.append((path, n, m.group(1).lower(), reg, line.strip()[:140]))
    return bad


def main(argv):
    files = []
    for a in argv:
        if os.path.isdir(a):
            for root, _d, fs in os.walk(a):
                files += [os.path.join(root, f) for f in fs if f.endswith((".c", ".h", ".inc", ".S", ".s", ".cpp"))]
        else:
            files.append(a)
    bad = []
    for f in sorted(files):
        bad += scan(f)
    for b in bad:
        print("FORBIDDEN %s:%d: %s %s  | %s" % b)
    print("check_sysregs: %d file(s) scanned, %d forbidden system-register access(es)" % (len(files), len(bad)))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
