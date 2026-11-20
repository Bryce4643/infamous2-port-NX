"""Build and run test_ppu_gate: the PPU_MM_GATE header against the PPU_MM header it replaces.

    python3 engine/runtime/ppu/tests/test_ppu_gate.py [configs] [seed]

Generates the two headers with the lifter's own code (tools/ppu_lifter.py HEADER_PREAMBLE through
tools/ppu_fastpath.py, with the Switch lift's switches; PPU_MM_GATE unset / set), compiles
test_ppu_gate_old.cpp and test_ppu_gate_new.cpp against them and test_ppu_gate.cpp, under
ASan + UBSan, and runs it.  Needs clang++ or g++ on the host.
"""
import os
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ENGINE = os.path.abspath(os.path.join(HERE, "..", "..", ".."))
TOOLS = os.path.join(ENGINE, "tools")
RUNTIME_PPU = os.path.join(ENGINE, "runtime", "ppu")

SWITCH_LIFT = {"PPU_NV_LOCALS": "1", "PPU_MM": "1", "PPU_DRAIN_ELIDE": "1", "PPU_SO_ZERO": "1",
               "PPU_FP_ONE_NAN": "1", "PPU_ST_LEAN": "1", "PPU_XTAIL": "1", "PPU_XINLINE": "1",
               "PPU_TLS_CONSTINIT": "1", "PPU_ST_PMAP": "1", "PPU_MOVBE": "1", "PPU_TOC_FOLD": "1"}


def header_text(gate: bool) -> str:
    """ppu_lifter.emit_header's preamble for the Switch lift (a toy TOC: the macros only need its numbers)."""
    code = r"""
import os, sys
sys.path.insert(0, %r)
import ppu_fastpath, ppu_lifter
ppu_fastpath._TOC.update(base=0x009DB730, lo=0x009D3730, hi=0x009D68D0, image=b"", fold=True)
pre = ppu_lifter.HEADER_PREAMBLE.replace("\n/*@@PPU_MM@@*/\n", "\n").replace("/*@@PPU_MM_END@@*/\n", "")
sys.stdout.write(ppu_fastpath.header_preamble(pre))
""" % TOOLS
    env = dict(os.environ, **SWITCH_LIFT)
    env.pop("PPU_MM_GATE", None)
    if gate:
        env["PPU_MM_GATE"] = "1"
    return subprocess.run([sys.executable, "-I", "-c", code], env=env, check=True, capture_output=True, text=True).stdout


def main():
    configs = sys.argv[1] if len(sys.argv) > 1 else "600"
    seed = sys.argv[2] if len(sys.argv) > 2 else "0x5eed1234abcd"
    cxx = shutil.which("clang++") or shutil.which("g++")
    if not cxx:
        print("no clang++ or g++")
        return 2
    tmp = tempfile.mkdtemp(prefix="test_ppu_gate_")
    try:
        for name, gate in (("old", False), ("new", True)):
            os.makedirs(os.path.join(tmp, name))
            with open(os.path.join(tmp, name, "ppu_recomp.h"), "w") as f:
                f.write(header_text(gate))
        base = [cxx, "-std=gnu++17", "-O1", "-g", "-fsanitize=address,undefined", "-fno-sanitize-recover=undefined",
                "-fno-strict-aliasing", "-fwrapv", "-w", "-I", RUNTIME_PPU]
        objs = []
        for name in ("old", "new"):
            obj = os.path.join(tmp, name + ".o")
            subprocess.run(base + ["-I", os.path.join(tmp, name), "-I", HERE, "-c",
                                   os.path.join(HERE, "test_ppu_gate_%s.cpp" % name), "-o", obj], check=True)
            objs.append(obj)
        exe = os.path.join(tmp, "test_ppu_gate")
        subprocess.run(base + ["-I", HERE, os.path.join(HERE, "test_ppu_gate.cpp")] + objs + ["-o", exe], check=True)
        return subprocess.run([exe, configs, seed]).returncode
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
