#!/usr/bin/env python3
"""replay_suite.py -- the host job-replay ORACLE: build the replay exe from the live runtime and replay every recorded
job window through the real lifted code (policy module + libsre kernel + job modules), printing pass counts per module.

  python3 replay_suite.py                      build (cached) + run rec204, rec_all, rec1, rec_cut, then the self-test
  python3 replay_suite.py --sets rec204,rec_all --threads 4
  python3 replay_suite.py --eng /path/to/engine-tree        runtime tree to test (default: upstream-052/engine)
  python3 replay_suite.py --no-build                        reuse build/<variant>/replay as it is
  python3 replay_suite.py --extra-src a.c,b.c               link more translation units (a native under test)
  python3 replay_suite.py --repeat 2                        replay each recording twice: a differing result = nondeterminism
  python3 replay_suite.py --dir mine=/path/to/jrec/dir      add a recording set

Natives are OFF unless --extra-src links some (no native is registered by the harness).
Exit code: 0 = every recording of every selected set passed (a PASS whose only difference is the end state's
resident_code table is counted separately and, with --strict-resident, fails the run); 1 = failures; 2 = build/usage.

Each replay is the engine's own PS3_JOBREPLAY path (runtime/spu/spu_jobrec.c): the recorded outside world is served to
the lifted code (GET data, atomics, channel reads), and every operation the code performs (stream 0: the job and the
job-manager code it calls; stream 1: inside the interrupt handler), the end context, the 128 registers and all 256 KB
of local store are compared with the recording. See RESULT.md of codex-work/2026-11-20/spurs-replay.
"""
import argparse, collections, hashlib, os, re, shutil, subprocess, sys, time

S = os.environ.get("I2_SPIKE_ROOT") or str(__import__("pathlib").Path(__file__).resolve().parents[5])
HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.normpath(HERE + '/../out')
DEFAULT_SETS = collections.OrderedDict([
    ('rec204', S + '/edge-gpu/rec204'),         # 1,500 recordings of the WWS job module 204
    ('rec_all', S + '/native-jobs/rec_all'),    # 948 recordings of 17 other job modules
    ('rec1', S + '/edge-gpu/rec1'),             # 3,001 recordings of the Edge job module 223
    ('rec_cut', S + '/edge-gpu/rec_cut'),       # 3,002 more of 223
    ('pmw204', os.path.normpath(HERE + '/../pmw/real204')),   # 237 POLICY-MODULE windows (job 204 return -> next job call), recorded by
                                                              # PS3_POLICYREC on the real lifted policy module (host/pm_follow.c)
])


def tree_stamp(eng):
    """a short hash of the runtime sources the exe is built from (so a result names the tree it was made on)"""
    h = hashlib.sha256()
    for sub in ('runtime/spu', 'libs/spurs'):
        d = eng + '/' + sub
        if not os.path.isdir(d):
            continue
        for f in sorted(os.listdir(d)):
            if f.endswith(('.c', '.h', '.inc')):
                h.update(f.encode())
                h.update(open(d + '/' + f, 'rb').read())
    return h.hexdigest()[:12]


def scope(mem):
    if shutil.which('systemd-run'):
        return ['systemd-run', '--user', '--scope', '-q', '-p', 'MemoryMax=' + mem]
    return []


def parse_report(path):
    """-> (per-module {ovl: [jobs, pass, fail]}, rows [(verdict, name, why)])"""
    mods, rows = collections.OrderedDict(), []
    for line in open(path, errors='replace'):
        line = line.rstrip('\n')
        m = re.match(r'^(\d+)\s+0x[0-9A-F]+\s+(\d+)\s+(\d+)\s+(\d+)\s', line)
        if m:
            mods[int(m.group(1))] = [int(m.group(2)), int(m.group(3)), int(m.group(4))]
            continue
        p = line.split('\t')
        if len(p) >= 6 and p[0] in ('PASS', 'FAIL', 'BAD', 'SKIP'):
            rows.append((p[0], p[1], p[5]))
    return mods, rows


def classify(why):
    if why.startswith('resident_code differs'):
        return 'resident_code-only'
    m = re.search(r'(extra|operation differs|missing operations|end context \w+|end register|end local store|did not return)', why)
    return m.group(1) if m else 'other'


def run_set(exe, name, path, threads, mem, repeat, extra_env, stamp):
    rep = '%s/%s_%s.txt' % (OUT, name, stamp)
    env = dict(os.environ, PS3_JOBREPLAY=path, PS3_JOBREPLAY_THREADS=str(threads), PS3_JOBREPLAY_REPORT=rep,
               PS3_JOBREPLAY_REPEAT=str(repeat), PS3_JOBREPLAY_RESIDENT='soft', **extra_env)
    t0 = time.time()
    with open('%s/%s_%s.stdout' % (OUT, name, stamp), 'w') as so, open('%s/%s_%s.stderr' % (OUT, name, stamp), 'w') as se:
        rc = subprocess.run(scope(mem) + [exe], env=env, stdout=so, stderr=se).returncode
    return rc, rep, time.time() - t0


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--sets', default=','.join(DEFAULT_SETS))
    ap.add_argument('--dir', action='append', default=[], help='name=path of an extra recording set')
    ap.add_argument('--eng', default=os.environ.get('ENGR', S + '/codex-work/2026-11-20/job218-native/eng'))
    ap.add_argument('--variant', default='suite')
    ap.add_argument('--threads', type=int, default=4)
    ap.add_argument('--mem', default='6G')
    ap.add_argument('--repeat', type=int, default=1)
    ap.add_argument('--no-build', action='store_true')
    ap.add_argument('--no-selftest', action='store_true')
    ap.add_argument('--extra-src', default='')
    ap.add_argument('--cflags', default='', help='extra compiler flags for the runtime objects (space separated)')
    ap.add_argument('--strict-resident', action='store_true', help='a resident_code-only difference fails the run')
    ap.add_argument('--quiet-fails', action='store_true')
    a = ap.parse_args()
    threads = max(1, min(4, a.threads))        # the machine's rule: at most 4 workers
    sets = collections.OrderedDict(DEFAULT_SETS)
    for d in a.dir:
        k, v = d.split('=', 1)
        sets[k] = v
    want = [s for s in a.sets.split(',') if s]
    for s in want:
        if s not in sets:
            print('unknown set', s, '(have %s)' % ','.join(sets)); return 2
    os.makedirs(OUT, exist_ok=True)
    stamp = tree_stamp(a.eng)
    exe = '%s/build/%s/replay' % (HERE, a.variant)
    if not a.no_build:
        env = dict(os.environ, ENGR=a.eng, JOBS=str(threads), EXTRA_SRCS=a.extra_src)
        t0 = time.time()
        r = subprocess.run(scope(a.mem) + [sys.executable, HERE + '/build.py', a.variant] + a.cflags.split(), env=env,
                           capture_output=True, text=True)
        if r.returncode:
            print('BUILD FAILED\n' + r.stdout[-3000:] + r.stderr[-3000:]); return 2
        print('[suite] build ok (%.0f s)' % (time.time() - t0))
    if not os.path.exists(exe):
        print('no exe', exe); return 2
    print('[suite] tree %s  eng %s  natives %s  threads %d  repeat %d' %
          (stamp, a.eng, 'EXTRA(%s)' % a.extra_src if a.extra_src else 'off', threads, a.repeat))
    tot = collections.Counter()
    summary = []
    failed_any = False
    for name in want:
        rc, rep, secs = run_set(exe, name, sets[name], threads, a.mem, a.repeat, {}, stamp)
        if not os.path.exists(rep):
            print('[suite] %s: no report (exe rc=%d); see %s/%s_%s.stderr' % (name, rc, OUT, name, stamp)); failed_any = True
            summary.append('%s NO-REPORT' % name); continue
        mods, rows = parse_report(rep)
        n = len(rows)
        npass = sum(1 for r in rows if r[0] == 'PASS' and not r[2].startswith('resident_code differs'))
        nrc = sum(1 for r in rows if r[0] == 'PASS' and r[2].startswith('resident_code differs'))
        nfail = sum(1 for r in rows if r[0] != 'PASS')
        print('== %s (%s)  %d recordings, %.1f s' % (name, sets[name], n, secs))
        print('   %-5s %7s %7s %7s' % ('ovl', 'jobs', 'pass', 'FAIL'))
        for o, (j, p, f) in mods.items():
            print('   %-5d %7d %7d %7d' % (o, j, p, f))
        kinds = collections.Counter(classify(r[2]) for r in rows if r[0] != 'PASS')
        print('   TOTAL %d: exact pass %d, resident_code-only %d, FAIL %d%s' %
              (n, npass, nrc, nfail, ('  (' + ', '.join('%s %d' % kv for kv in kinds.items()) + ')') if kinds else ''))
        if nfail and not a.quiet_fails:
            seen = set()
            for v, nm, why in rows:
                if v != 'PASS' and classify(why) not in seen:
                    seen.add(classify(why)); print('   first %s: %s: %s' % (classify(why), nm, why[:240]))
        if nfail or (nrc and a.strict_resident) or (rc not in (0, 1)):
            failed_any = True
        summary.append('%s %d/%d%s' % (name, npass + nrc, n, ' (rc-only %d)' % nrc if nrc else ''))
        tot.update(n=n, ok=npass + nrc, rc=nrc, fail=nfail)
    # the oracle must not be vacuous: with one served GET byte flipped every replay has to fail
    if not a.no_selftest and want:
        name = want[0]
        env = dict(os.environ, PS3_JOBREPLAY=sets[name], PS3_JOBREPLAY_THREADS=str(threads), PS3_JOBREPLAY_MAX='5',
                   PS3_JOBREPLAY_BREAK='get', PS3_JOBREPLAY_REPORT='%s/selftest_%s.txt' % (OUT, stamp))
        r = subprocess.run(scope(a.mem) + [exe], env=env, capture_output=True, text=True)
        mods, rows = parse_report('%s/selftest_%s.txt' % (OUT, stamp))
        broke = sum(1 for x in rows if x[0] == 'FAIL')
        ok = rows and broke == len(rows)
        print('== self-test (PS3_JOBREPLAY_BREAK=get on %s, up to 5 per module): %d of %d replays failed -> %s' %
              (name, broke, len(rows), 'OK, the oracle detects a corrupted input' if ok else 'ORACLE IS BLIND'))
        if not ok:
            failed_any = True
    print('[suite] SUMMARY tree %s: %s | passed %d of %d, resident_code-only %d, FAIL %d -> %s' %
          (stamp, ' | '.join(summary), tot['ok'], tot['n'], tot['rc'], tot['fail'], 'FAIL' if failed_any else 'PASS'))
    return 1 if failed_any else 0


if __name__ == '__main__':
    sys.exit(main())
