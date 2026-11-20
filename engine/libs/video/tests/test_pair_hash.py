#!/usr/bin/env python3
"""Host gate for PS3RECOMP_ENG_PAIR_HASH: the pair memo and the delta engine's vertex/index reuse
(DL_CONSTS) with no write tracker, validated by hashing the remembered guest bytes.

For every seed, with and without DELTA_PAIR_STRESS (vertex and index bytes of the repeated meshes
change, and change back, between draws), the recording backend's log with the memo ON must be
byte-identical to the one with PS3RECOMP_ENG_PAIR_HASH=0 (the memo off, which is what every
platform without a tracker ran before), under every verify mode, with address and undefined-behaviour
sanitizers, for both the Switch and the desktop configuration. The memo must really have run
(constants-only draws and pair-memo ways counted). Wrap in the project's heavy lock.

    python3 -I test_pair_hash.py --output-dir <dir> [--seeds 1-24] [--jobs 2]
"""
import argparse
import concurrent.futures
import os
import pathlib
import re
import subprocess
import sys

MODES = {
    "default": {},
    "delta-verify": {"PS3RECOMP_ENG_DELTA_VERIFY": "1"},
    "fastdraw-verify": {"PS3RECOMP_ENG_FASTDRAW_VERIFY": "1"},
    "fastdraw-verify2": {"PS3RECOMP_ENG_FASTDRAW_VERIFY": "2"},
    "delta-off": {"PS3RECOMP_ENG_DELTA": "0"},
    "fastdraw-off": {"PS3RECOMP_ENG_FASTDRAW": "0"},
    "one-way": {"PS3RECOMP_FASTDRAW2": "0"},
    "lazy-off": {"PS3RECOMP_ENG_LAZY_HASH": "0"},
}


def parse_seeds(text):
    out = []
    for part in text.split(","):
        if "-" in part:
            a, b = part.split("-")
            out += range(int(a), int(b) + 1)
        else:
            out.append(int(part))
    return out


def build(video, engine, out, platform):
    sources = ["rsx_draw_engine.c", "rsx_dispatch.c", "rsx_vertex_compact.c", "rsx_vertex_fetch.c",
               "rsx_texture_layout.c", "rsx_fp_decompiler.c", "rsx_vp_decompiler.c", "rsx_button_icons.c",
               "rsx_wtrack.c", "rsx_split.c"]
    flags = ["cc", "-std=gnu11", "-O1", "-g", "-fno-strict-aliasing", "-ffp-contract=off",
             "-fsanitize=address,undefined", "-fno-omit-frame-pointer",
             "-I" + str(engine / "include"), "-I" + str(video),
             "-I" + str(engine / "libs/system"), "-I" + str(engine / "runtime/platform")]
    if platform == "switch":
        flags += ["-D__SWITCH__"]
    binary = out / ("test_rsx_draw_delta-" + platform)
    command = flags + [str(video / "tests/test_rsx_draw_delta.c")] + [str(video / s) for s in sources] + \
        [str(video / "tests/delta_test_stubs.c"), "-lm", "-o", str(binary)]
    result = subprocess.run(command, capture_output=True, text=True)
    (out / (binary.name + "-build.log")).write_text(result.stdout + result.stderr)
    result.check_returncode()
    return binary


def run_one(binary, out, platform, seed, stress, mode, extra, pair):
    env = {k: v for k, v in os.environ.items() if not k.startswith(("PS3RECOMP_", "PS3_TOGGLE", "DELTA_"))}
    env["ASAN_OPTIONS"] = "detect_leaks=0"
    env["UBSAN_OPTIONS"] = "halt_on_error=1"
    env["PS3RECOMP_VK_SPARSE_CONSTANTS"] = "1"
    env["PS3RECOMP_ENG_PAIR_HASH"] = "1" if pair else "0"
    env["PS3RECOMP_ENG_DELTA_STATS"] = "1"
    if stress:
        env["DELTA_PAIR_STRESS"] = "1"
    env.update(extra)
    log = out / f"pair-{platform}-{seed}-{int(stress)}-{mode}-{int(pair)}.log"
    result = subprocess.run([str(binary), str(log), str(seed)], env=env, capture_output=True, text=True, timeout=900)
    diagnostics = result.stdout + result.stderr
    log.with_suffix(".stderr").write_text(diagnostics)
    result.check_returncode()
    assert "[delta-verify]" not in diagnostics and "[fastdraw-verify]" not in diagnostics, diagnostics[-2000:]
    data = log.read_bytes()
    stats = (0.0, 0.0)
    for line in diagnostics.splitlines():
        m = re.search(r"constants-only ([\d.]+)%", line)
        if m:
            stats = (max(stats[0], float(m.group(1))), stats[1])
        m = re.search(r"pair memo: way 0 ([\d.]+)%, later ways ([\d.]+)%", line)
        if m:
            stats = (stats[0], max(stats[1], float(m.group(1)) + float(m.group(2))))
    log.unlink()   # the byte comparison below needs only the contents
    log.with_suffix(".stderr").unlink()
    return data, stats


def one_seed(args):
    binary, out, platform, seed, stress = args
    best = (0.0, 0.0)
    for mode, extra in MODES.items():
        # the control: the same mode with the memo off (what a platform without a tracker ran before)
        base, base_stats = run_one(binary, out, platform, seed, stress, mode + "-off", extra, pair=False)
        assert base_stats == (0.0, 0.0), f"memo-off run counted memo hits: {base_stats}"
        data, stats = run_one(binary, out, platform, seed, stress, mode, extra, pair=True)
        assert data == base, f"{platform} seed {seed} stress {stress} mode {mode}: recording differs from PAIR_HASH=0"
        best = (max(best[0], stats[0]), max(best[1], stats[1]))
    return platform, seed, stress, best


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--output-dir", type=pathlib.Path, required=True)
    parser.add_argument("--seeds", default="1-24")
    parser.add_argument("--jobs", type=int, default=2)
    args = parser.parse_args()
    video = pathlib.Path(__file__).resolve().parent.parent
    engine = video.parent.parent
    out = args.output_dir.resolve()
    out.mkdir(parents=True, exist_ok=True)
    seeds = parse_seeds(args.seeds)
    failed = False
    for platform in ("switch", "desktop"):
        binary = build(video, engine, out, platform)
        jobs = [(binary, out, platform, s, st) for s in seeds for st in (False, True)]
        hit_consts = hit_pair = 0
        with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
            for _, seed, stress, (consts, pair) in pool.map(one_seed, jobs):
                hit_consts += consts > 0
                hit_pair += pair > 0
        print(f"{platform}: {len(seeds)} seeds x stress off/on x {len(MODES)} modes byte-identical to the memo-off recording; "
              f"memo ran in {hit_pair}/{len(jobs)} runs (constants-only draws in {hit_consts})", flush=True)
        if not hit_pair or not hit_consts:
            print(f"{platform}: FAIL the memo never ran")
            failed = True
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
