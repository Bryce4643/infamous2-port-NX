#!/usr/bin/env bash
# PS3_MAIN_JOBWAIT: build and run the real-path tests (host x86-64 Linux; tools-cache clang; the live lift).
#   usage: engine/runtime/ppu/tests/jobwait/run_jobwait_tests.sh [repeat]      (repeat = runs of the main test, default 5)
# Every case prints PASS/FAIL; the exit code is 0 only if all cases behave as listed.
set -u
HERE="$(cd "$(dirname "$0")" && pwd)"
R="$(cd "$HERE/../../../../.." && pwd)"
OUT="${JW_OUT:-$R/work/jobwait-test}"
REPEAT="${1:-5}"
mkdir -p "$OUT/logs"
for v in hook nohook noclosure; do
    python3 -I "$HERE/build_test.py" "$v" > "$OUT/logs/build_$v.log" 2>&1 || { echo "BUILD FAILED ($v), see $OUT/logs/build_$v.log"; tail -5 "$OUT/logs/build_$v.log"; exit 1; }
done
fail=0
run() {   # name, want (0 = must pass, 1 = must FAIL), cmd...
    local name="$1" want="$2"; shift 2
    "$@" > "$OUT/logs/$name.log" 2>&1; local rc=$?
    local got=0; [ $rc -ne 0 ] && got=1
    if [ $got -eq $want ]; then printf 'PASS  %-46s (%s)\n' "$name" "$(awk '/^RESULT/' "$OUT/logs/$name.log")"
    else printf 'FAIL  %-46s rc=%d, wanted %s\n' "$name" $rc "$([ $want -eq 0 ] && echo pass || echo fail)"; fail=1; fi
}
for i in $(seq 1 "$REPEAT"); do run "hook_on_expect_wake_$i" 0 "$OUT/hook/test_jobwait_real" on --expect-wake; done
run hook_off                      0 "$OUT/hook/test_jobwait_real" off
run hook_env                      0 env PS3_MAIN_JOBWAIT=1 PS3_MAIN_JOBWAIT_US=20000 "$OUT/hook/test_jobwait_real" env --expect-wake
run hook_timeout_growth           0 env PS3_MAIN_JOBWAIT=1 JW_TEST_RACE=3000 "$OUT/hook/test_jobwait_real" env --expect-wake
run hook_miss_line                0 env PS3_MAIN_JOBWAIT=1 PS3_MAIN_JOBWAIT_LOG=1 PS3_MAIN_JOBWAIT_MISS_S=1 "$OUT/hook/test_jobwait_real" miss
if awk '/\[jobwait\] MISS: no poll site was armed/ && /0x00123456/' "$OUT/logs/hook_miss_line.log" | grep -q .; then echo "PASS  hook_miss_line names the unexpected lr"; else echo "FAIL  hook_miss_line: no MISS line naming 0x00123456"; fail=1; fi
run nohook_expect_nowake          0 "$OUT/nohook/test_jobwait_real" on --expect-nowake
run NEGATIVE_nohook_expect_wake   1 "$OUT/nohook/test_jobwait_real" on --expect-wake     # must fail: the call sites are the wake
run MUTANT_noclosure_expect_wake  1 "$OUT/noclosure/test_jobwait_real" on --expect-wake   # must fail: the race test has teeth
[ $fail -eq 0 ] && echo "ALL JOBWAIT TESTS BEHAVED AS EXPECTED" || echo "JOBWAIT TESTS: FAILURES (logs in $OUT/logs)"
exit $fail
