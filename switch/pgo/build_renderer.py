"""Build a training or profile-optimized renderer from the normal Switch compile database."""
import argparse
import json
import os
from pathlib import Path
import shlex
import shutil
import subprocess

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--use", type=Path, help="build ordinary launchers using this indexed profile")
profile = parser.parse_args().use
root = Path(__file__).resolve().parents[2]
base = root / "work/build-switch"
out = root / "work" / ("build-switch-pgo-use" if profile else "build-switch-pgo")
sdk = Path("/opt/devkitpro")
clang = root / "tools-cache/llvm/bin/clang"
crt = root / "work/compiler-rt-22.1.8/lib/profile"
modules = {"cellGcmSys.c", "rsx_dispatch.c", "rsx_draw_engine.c", "rsx_vertex_compact.c", "rsx_vulkan_backend.c"}
if "clang version 22.1.8" not in subprocess.check_output([clang, "--no-default-config", "--version"], text=True):
    raise SystemExit("Switch renderer PGO requires LLVM 22.1.8")
if not profile and not (crt / "InstrProfilingWriter.c").is_file():
    raise SystemExit("Run python3 switch/pgo/fetch_runtime.py on the host first")
out.mkdir(exist_ok=True)
(out / "ps3recomp_sdk").mkdir(exist_ok=True)

def link_input(src, dest):
    if not dest.is_symlink():
        dest.symlink_to(src)
    if dest.resolve() != src.resolve():
        raise SystemExit(f"Unexpected build input {dest}")

for name in ("build.ninja", "CMakeFiles"):
    link_input(base / name, out / name)
link_input(base / "ps3recomp_sdk/librl_achievements.a", out / "ps3recomp_sdk/librl_achievements.a")
archive = out / "ps3recomp_sdk/libps3recomp_runtime.a"
shutil.copyfile(base / archive.relative_to(out), archive)
commands = json.loads((base / "compile_commands.json").read_text())
# The Horizon write tracker supplies constant no-op definitions. Making these
# visible to the profiled callers lets LLVM fold the unreachable paths.
link_modules = modules | {"rsx_wtrack.c"} if profile else modules
entries = [e for e in commands if Path(e["file"]).name in link_modules]
if len(entries) != len(link_modules) or {Path(e["file"]).name for e in entries} != link_modules:
    raise SystemExit("Expected one compile command per renderer module")
objects = []
for e in entries:
    cmd = shlex.split(e["command"])
    obj = out / Path(e["output"]).name
    cmd[cmd.index("-o") + 1] = str(obj)
    cmd += ["-mllvm", "-disable-vp", "-mllvm", "-static-func-full-module-prefix=false"]
    if profile:
        cmd += ["-flto=full", "-DHZ_RENDERER_PROFILE_USE"]
    if profile and Path(e["file"]).name in modules:
        cmd += [f"-fprofile-use={profile}", "-Werror=profile-instr-out-of-date",
                "-Werror=profile-instr-missing", "-Werror=profile-instr-unprofiled"]
    elif not profile:
        cmd += ["-DHZ_RENDERER_PGO", "-fprofile-generate", "-fprofile-update=atomic", "-mno-outline-atomics"]
    subprocess.run(cmd, cwd=e["directory"], check=True)
    objects.append(obj)
ar = sdk / "devkitA64/bin/aarch64-none-elf-ar"
if profile:
    # Only this cluster goes through LLVM. The resulting native relocatable
    # object links normally with the devkitA64/libnx runtime and lifted game.
    combined = out / "renderer-route.o"
    subprocess.run([clang.with_name("ld.lld"), "-r", "--lto-O2", "-o", combined, *objects], check=True)
    members = subprocess.check_output([ar, "t", archive], text=True).splitlines()
    if any(members.count(obj.name) != 1 for obj in objects):
        raise SystemExit("Missing or ambiguous renderer archive member")
    subprocess.run([ar, "d", archive, *(obj.name for obj in objects)], check=True)
    objects = [combined]
subprocess.run([ar, "rs", archive, *objects], check=True)

if profile:
    subprocess.run(["sh", root / "switch/scripts/link.sh"], cwd=root,
                   env={**os.environ, "HZ_PROFILE_USE_BUILD": str(out)}, check=True)
    raise SystemExit(0)

# Nintendo's three-segment image requires explicit placement of the counters
# and of the metadata referenced by compiler-rt's bare-metal ELF accessors.
libnx = sdk / "libnx"
ld = (libnx / "switch.ld").read_text()
marker = "*(.data .data.* .gnu.linkonce.d.*)"
sections = ("__llvm_prf_cnts", "__llvm_prf_data", "__llvm_prf_names", "__llvm_prf_bits",
            "__llvm_prf_vtab", "__llvm_prf_vns", "__llvm_prf_vnds")
records = [f". = ALIGN(8); HIDDEN(__start_{s} = .); KEEP(*({s})) HIDDEN(__stop_{s} = .);" for s in sections]
if ld.count(marker) != 1:
    raise SystemExit("Unknown libnx linker layout")
(out / "switch-pgo.ld").write_text(ld.replace(marker, marker + "\n" + "\n".join(records)))
specs = (libnx / "switch.specs").read_text()
ld_ref = "%:getenv(DEVKITPRO /libnx/switch.ld)"
if specs.count(ld_ref) != 1:
    raise SystemExit("Unknown libnx link specs")
(out / "switch-pgo.specs").write_text(specs.replace(ld_ref, str(out / "switch-pgo.ld")))

runtime = ["InstrProfiling", "InstrProfilingBuffer", "InstrProfilingWriter", "InstrProfilingPlatformLinux"]
sources = [crt / (s + ".c") for s in runtime] + [Path(__file__).with_name("hz_renderer_pgo.c")]
runtime_objs = []
for source in sources:
    obj = out / (source.stem + ".o")
    subprocess.run([clang, "--no-default-config", "--target=aarch64-none-elf", "--sysroot=" + str(sdk / "devkitA64/aarch64-none-elf"),
                    "-O2", "-fPIE", "-ffunction-sections", "-fdata-sections", "-DCOMPILER_RT_PROFILE_BAREMETAL",
                    "-DCOMPILER_RT_HAS_ATOMICS=1", "-I", crt, "-c", source, "-o", obj], check=True)
    runtime_objs.append(obj)
subprocess.run(["sh", root / "switch/scripts/link.sh", *runtime_objs],
               cwd=root, env={**os.environ, "HZ_PGO_BUILD": str(out)}, check=True)
