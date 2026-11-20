#!/usr/bin/env python3
"""build.py <variant> [extra cflags...]

Host x86-64 job-replay exe (and the real-dispatch-path test) from the LIVE engine tree.

What it links (this is the 2026-11-20 fix of the replay oracle):
  * the real runtime:       runtime/spu/{spu_channels,spu_drain,spu_lockstep,spu_coherency,spu_tsp_weak,spu_vm_pagemap,
                            spu_interp,spu_jobrec,spu_dispatch_mt}.c + libs/spurs/spurs_native.c (+ platform shims)
  * the lifted WWS policy module   wwsjob_pm_at_008E5B00           (image 3)
  * the lifted SPURS kernel + libsre SPU modules  lle_spu/libsre_*  (images 100..104)   <-- was MISSING
        libsre_spu_20380 is the SPU kernel (image 100): the job manager, the interrupt vector at LS 0 and the
        kernel code at LS 0x100..0x9FF run on it. Without its lift every call into the kernel is interpreted,
        and an interpreted callee that returns past a drain unwinds the whole host stack (spu_restart_dispatch),
        which also drops the replay's own wait for the job return (0x3218).
  * every WWS job module (images 200..226) registered exactly as the title does (jobmods_register.c)

Same compiler flags as the PC build's lifted code (build.ninja). Objects are cached under build/<variant> by mtime.

env: ENGR=<runtime tree> (default the live tree), MODS=<comma list of jobmod names | all>, TARGET=replay|path, JOBS=n
"""
import os, re, subprocess, sys, concurrent.futures as cf

S = os.environ.get("I2_SPIKE_ROOT") or str(__import__("pathlib").Path(__file__).resolve().parents[5])
HERE = os.path.dirname(os.path.abspath(__file__))
CLANG = S + '/infamous2-port/tools-cache/llvm/bin/clang'
LIVE = S + '/codex-work/2026-11-20/job218-native/eng'
ENG = os.environ.get('ENGR', LIVE)
LIFT = S + '/infamous2-port/work/port/spu'
LLE = S + '/infamous2-port/work/port/lle_spu'
JLIFT = os.environ.get('JLIFT', S + '/upstream-052/work/port-switch/spu')   # job modules: the SWITCH lift (with the native hooks)
variant = sys.argv[1]
extra = sys.argv[2:]
TARGET = os.environ.get('TARGET', 'replay')
out = '%s/build/%s' % (HERE, variant)
os.makedirs(out, exist_ok=True)

reg = open(LIFT + '/jobmods_register.c').read()
ALLMODS = re.findall(r'(jobmod_[0-9a-f]+_e[0-9a-f]+)_spu_recomp_register\(\);', reg)
ALLMODS = list(dict.fromkeys(ALLMODS))
MODS = os.environ.get('MODS', 'all')
MODS = ALLMODS if MODS == 'all' else MODS.split(',')

FOLLOW = os.environ.get('FOLLOW') == '1'     # the live driver pm_follow.c includes spu_jobrec.c itself
SRCS = [
    'runtime/spu/spu_channels.c', 'runtime/spu/spu_drain.c', 'runtime/spu/spu_lockstep.c',
    'runtime/spu/spu_coherency.c', 'runtime/spu/spu_tsp_weak.c', 'runtime/spu/spu_vm_pagemap.c',
    'runtime/spu/spu_interp.c', 'runtime/spu/spu_jobrec.c', 'runtime/spu/spu_dispatch_mt.c', 'runtime/spu/spurs_policy.c',
    'runtime/platform/win32_compat.c', 'runtime/diag/ps3_limits.c',
]
INC = ['-I', ENG + '/include', '-I', ENG + '/runtime/spu', '-I', ENG + '/runtime/platform',
       '-I', ENG + '/runtime/memory', '-I', ENG + '/runtime/diag']
if FOLLOW:
    SRCS.remove('runtime/spu/spu_jobrec.c')
if os.path.isdir(ENG + '/libs/spurs'):
    INC += ['-I', ENG + '/libs/spurs']
ENG_FLAGS = ['-O2', '-DNDEBUG', '-g', '-std=gnu17', '-fno-strict-aliasing', '-ffp-contract=off',
             '-msse4.1', '-D_GNU_SOURCE', '-Wall', '-Wno-unused-parameter', '-Wno-unused-function',
             '-DSPU_USE_DISPATCH_MT'] + extra
LIFT_FLAGS = ['-O2', '-DNDEBUG', '-g', '-std=gnu17', '-fno-strict-aliasing', '-fwrapv', '-ffp-contract=off',
              '-march=x86-64-v3', '-fno-stack-protector', '-DSPU_LS_FASTPATH=1', '-DSPU_FLOAT_RZ_ONLY=1',
              '-DSPU_USE_DISPATCH_MT', '-D_GNU_SOURCE', '-Wno-unused-parameter'] + [f for f in extra if f.startswith('-fsanitize')]


def newest_header():
    """newest header the runtime / lifted code can include: runtime/{spu,platform,memory,diag}, include/, libs/spurs"""
    m = 0
    for sub in ('runtime/spu', 'runtime/platform', 'runtime/memory', 'runtime/diag', 'include', 'libs/spurs'):
        for dp, dn, fn in os.walk(ENG + '/' + sub):
            for f in fn:
                if f.endswith(('.h', '.inc')):
                    m = max(m, os.path.getmtime(os.path.join(dp, f)))
    return m


HM = newest_header()


def build(job):
    src, obj, flags, inc = job
    if os.path.exists(obj) and os.path.getmtime(obj) >= max(os.path.getmtime(src), HM):
        return obj, 0, ''
    r = subprocess.run([CLANG] + flags + inc + ['-c', src, '-o', obj], capture_output=True, text=True)
    return obj, r.returncode, r.stderr[-3000:]


jobs = []
for s in SRCS:
    jobs.append((ENG + '/' + s, out + '/' + os.path.basename(s) + '.o', ENG_FLAGS, INC))
jobs.append((ENG + '/libs/spurs/spurs_native.c', out + '/spurs_native.o', ENG_FLAGS, INC))
STUB_FLAGS = ENG_FLAGS + (['-DHAVE_EDGE_MODULE'] if TARGET == 'replay' and 'jobmod_d0d15ec83992_ea2a0' in MODS else [])
jobs.append((HERE + '/stubs.c', out + '/stubs.o', STUB_FLAGS, INC))
# EXTRA_SRCS=a.c,b.c : more translation units (e.g. a native rewrite under test), compiled with the runtime's flags
for x in [e for e in os.environ.get('EXTRA_SRCS', '').split(',') if e]:
    jobs.append((x, out + '/extra_' + os.path.basename(x) + '.o', ENG_FLAGS, INC + ['-I', os.path.dirname(x)]))
# NATIVE_SRCS=a.c,b.c : natives written in NEON, compiled for x86 through SIMDe (the Switch natives' own NEON code), with the lifted code's flags
SIMDE = S + '/upstream-052/natives/spu/simde-0.8.2'
for x in [e for e in os.environ.get('NATIVE_SRCS', '').split(',') if e]:
    nf = [f for f in LIFT_FLAGS if not f.startswith('-fsanitize')] + ['-mavx2', '-mfma', '-include', HERE + '/x86neon.h', '-I', SIMDE] + \
         [d for d in os.environ.get('NATIVE_DEFS', '').split() if d]
    jobs.append((x, out + '/native_' + os.path.basename(x) + '.o', nf, INC + ['-I', os.path.dirname(x)]))
if TARGET == 'replay':
    LINC = ['-I', ENG + '/runtime/spu', '-I', ENG + '/include']
    lifted = [(LIFT, 'wwsjob_pm_at_008E5B00')] + [(JLIFT, m) for m in MODS] + \
             [(LLE, m) for m in ('libsre_spu_20380', 'libsre_spu_20C00', 'libsre_body_21480', 'libsre_body_23680', 'libsre_body_2A180')]
    for root, m in lifted:
        jobs.append((root + '/' + m + '/spu_recomp.c', out + '/' + m + '.o', LIFT_FLAGS, LINC + ['-I', root + '/' + m]))
    # the title registers the libsre SPU images from a constructor (lle_spu/libsre_spu_register.c): link it as is
    jobs.append((LLE + '/libsre_spu_register.c', out + '/libsre_spu_register.o', LIFT_FLAGS, LINC))
    # the continuation of PM function 0x3148 at the job return 0x3218 (policy-module window replays), cut from the lift
    subprocess.run([sys.executable, HERE + '/gen_pm_cont.py', out + '/pm_cont_3218.c'], check=True, stdout=subprocess.DEVNULL)
    jobs.append((out + '/pm_cont_3218.c', out + '/pm_cont_3218.o', LIFT_FLAGS, LINC + ['-I', LIFT + '/wwsjob_pm_at_008E5B00']))
    jobs.append((HERE + '/replay_main.c', out + '/replay_main.o', ENG_FLAGS + (['-DFOLLOW'] if FOLLOW else []), INC))
    if FOLLOW:
        jobs.append((HERE + '/pm_follow.c', out + '/pm_follow.o', ENG_FLAGS, INC))
    subprocess.run([sys.executable, HERE + '/gen_register.py', out + '/register_mods.c'] + MODS, check=True,
                   stdout=subprocess.DEVNULL)
    jobs.append((out + '/register_mods.c', out + '/register_mods.o', ENG_FLAGS, INC))
elif TARGET == 'pmw':        # the policy-module window recorder through the real dispatch path (stand-in PM + job code)
    jobs.append((HERE + '/pmw_test.c', out + '/pmw_test.o', LIFT_FLAGS, ['-I', ENG + '/runtime/spu', '-I', ENG + '/include']))
else:
    jobs.append((HERE + '/path_test.c', out + '/path_test.o', ENG_FLAGS, INC))
objs = []
bad = 0
nj = int(os.environ.get('JOBS', '4'))
with cf.ThreadPoolExecutor(max_workers=nj) as ex:
    for obj, rc, err in ex.map(build, jobs):
        objs.append(obj)
        if rc:
            bad += 1
            print('COMPILE FAIL', obj)
            print(err)
if bad:
    sys.exit(1)
exe = out + '/' + {'replay': 'replay', 'pmw': 'pmw_test'}.get(TARGET, 'path_test')
link = [CLANG, '-o', exe] + objs + ['-no-pie', '-lpthread', '-ldl', '-lm'] + [f for f in extra if f.startswith('-fsanitize')]
if os.environ.get('IGNORE_UNRESOLVED') == '1':
    link.insert(-4, '-Wl,--unresolved-symbols=ignore-all')
r = subprocess.run(link, capture_output=True, text=True)
if r.returncode:
    und = sorted(set(re.findall(r"undefined reference to `([^']+)'", r.stderr)))
    if und:
        print('UNDEFINED SYMBOLS (%d): %s' % (len(und), ' '.join(und)))
    else:
        print(r.stderr[-6000:])
    sys.exit(1)
print('built', exe)
