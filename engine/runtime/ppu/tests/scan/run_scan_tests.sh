#!/usr/bin/env bash
# PS3_MAIN_SCAN_NATIVE: build and run the real-path tests (host x86-64 Linux; tools-cache clang; a lift with
# switch/hooks-switch.txt: SCAN_LIFT=<dir>, default work/port-switch/recompiled).  One heavy job at a time: run it under
#   systemd-run --user --scope -p MemoryMax=4G -p MemorySwapMax=0 engine/runtime/ppu/tests/scan/run_scan_tests.sh [trials] [san]
# Every line is PASS/FAIL; the exit code is 0 only if every case behaves as listed.
set -u
HERE="$(cd "$(dirname "$0")" && pwd)"
TRIALS="${1:-20000}"
SAN="${2:-}"                         # "san": also the ASan + UBSan build of the whole test
OUT="${SCAN_OUT:-}"
export PS3_MAIN_SCAN_NATIVE=1
BUILD="python3 -I $HERE/build_test.py"
fail=0
LOGS="${SCAN_LOGS:-/tmp/scan-test-logs}"; mkdir -p "$LOGS"
run() {   # name, want (0 = must pass, 1 = must FAIL), binary, args...
    local name="$1" want="$2" bin="$3"; shift 3
    timeout 400 "$bin" "$@" > "$LOGS/$name.log" 2>&1; local rc=$?
    local got=0; [ $rc -ne 0 ] && got=1
    if [ $got -eq $want ]; then printf 'PASS  %-52s (%s)\n' "$name" "$(awk '/^RESULT/' "$LOGS/$name.log")"
    else printf 'FAIL  %-52s rc=%d, wanted %s\n' "$name" $rc "$([ $want -eq 0 ] && echo pass || echo fail)"; fail=1; fi
}
$BUILD > "$LOGS/build_real.log" 2>&1 || { echo "BUILD FAILED (real), see $LOGS/build_real.log"; exit 1; }
REAL="$(awk '/^link rc/ {print $NF}' "$LOGS/build_real.log")"
for seed in 1 2 3; do run "equiv_seed$seed"        0 "$REAL" equiv --trials "$TRIALS" --seed "$seed"; done
run unit_and_equiv_small                           0 "$REAL" equiv --trials 400 --seed 77
run spin_native_idle_scan                          0 "$REAL" spin --trials 120 --seed 5
PS3_MAIN_SCAN_IDLE_SLEEP_US=50 PS3_MAIN_SCAN_IDLE_SPIN=4 run spin_with_idle_sleep 0 "$REAL" spin --trials 120 --seed 6
PS3_MAIN_SCAN_NATIVE=0 run off_by_env              0 "$REAL" off --trials 800
env -u PS3_MAIN_SCAN_NATIVE "$REAL" off --trials 800 > "$LOGS/off_default.log" 2>&1 && echo "PASS  off_default (PS3_MAIN_SCAN_NATIVE unset: $(awk '/^RESULT/' "$LOGS/off_default.log"))" || { echo "FAIL  off_default"; fail=1; }
run NEGATIVE_nohook                                1 "$REAL" nohook --trials 2000       # no hook installed: the coverage checks must fail
run NEGATIVE_swapped_slots                         1 "$REAL" swap --trials 2000         # hooks in the wrong slots: results must differ
nmut=$(python3 -I -c "import sys; sys.path.insert(0, '$HERE'); import mutants; print(len(mutants.MUTANTS))")
for n in $(seq 1 "$nmut"); do
    $BUILD --mutant=$n > "$LOGS/build_mut$n.log" 2>&1 || { echo "BUILD FAILED (mutant $n)"; fail=1; continue; }
    bin="$(awk '/^link rc/ {print $NF}' "$LOGS/build_mut$n.log")"
    name="$(python3 -I -c "import sys; sys.path.insert(0, '$HERE'); import mutants; print(mutants.MUTANTS[$n-1][0])")"
    survives=$(python3 -I -c "import sys; sys.path.insert(0, '$HERE'); import mutants; print(1 if $n in mutants.SURVIVES_ON_X86 else 0)")
    if [ "$survives" = 1 ]; then run "MUTANT_$n (survives on x86: $name)" 0 "$bin" equiv --trials 4000
    else run "MUTANT_$n killed: $name" 1 "$bin" equiv --trials 4000; fi
done
if [ "$SAN" = san ]; then
    $BUILD --san=address,undefined > "$LOGS/build_san.log" 2>&1 || { echo "BUILD FAILED (san)"; exit 1; }
    export SCAN_WATCHDOG_S=900
    SANBIN="$(awk '/^link rc/ {print $NF}' "$LOGS/build_san.log")"
    ASAN_OPTIONS=detect_leaks=0:allocator_may_return_null=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 run asan_ubsan_equiv 0 "$SANBIN" equiv --trials 6000 --seed 11
    ASAN_OPTIONS=detect_leaks=0 UBSAN_OPTIONS=halt_on_error=1 run asan_ubsan_spin 0 "$SANBIN" spin --trials 60 --seed 12
fi
[ $fail -eq 0 ] && echo "ALL SCAN TESTS BEHAVED AS EXPECTED" || echo "SCAN TESTS: FAILURES (logs in $LOGS)"
exit $fail
