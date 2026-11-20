"""Merge exactly one cumulative checkpoint and require active renderer paths."""
import argparse
import re
import subprocess
from pathlib import Path
from tempfile import TemporaryDirectory

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("raw", type=Path)
parser.add_argument("output", type=Path)
parser.add_argument("--profdata", required=True)
args = parser.parse_args()
# Single input only. Combining checkpoints from one route would count early frames twice.
text = subprocess.check_output([args.profdata, "merge", "--text", args.raw, "-o", "-"], text=True)
if ":ir" not in text.splitlines():
    raise SystemExit("Expected LLVM IR instrumentation")
active = {}
for name, count, values in re.findall(
    r"^([^#:\n][^\n]*)\n# Func Hash:\n\d+\n# Num Counters:\n(\d+)\n# Counter Values:\n((?:\d+\n)+)",
    text, re.MULTILINE,
):
    counters = list(map(int, values.split()))
    if len(counters) == int(count) and any(counters):
        active[name] = max(counters)
for module in ("cellGcmSys", "rsx_dispatch", "rsx_draw_engine", "rsx_vertex_compact", "rsx_vulkan_backend"):
    hits = {n:v for n,v in active.items() if n.startswith(module + ".c;")}
    if not hits:
        raise SystemExit(f"No executed internal functions in {module}")
    name = max(hits, key=hits.get)
    print(f"{module}: {len(hits)} active internal functions, {name} max block count {hits[name]}")
if args.output.resolve() == args.raw.resolve():
    raise SystemExit("Choose a separate output path for the indexed profile")
with TemporaryDirectory(dir=args.output.parent) as staging:
    merged = Path(staging) / "renderer.profdata"
    subprocess.run([args.profdata, "merge", args.raw, "-o", merged], check=True)
    merged.replace(args.output)
print(f"{len(active)} active renderer functions")
