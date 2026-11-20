"""Cache only the matching freestanding LLVM profile writer sources for Switch training."""
from hashlib import sha256
from pathlib import Path
from urllib.request import urlopen

base = "https://raw.githubusercontent.com/llvm/llvm-project/llvmorg-22.1.8/compiler-rt/lib/profile/"
dest = Path(__file__).resolve().parents[2] / "work/compiler-rt-22.1.8/lib/profile"
dest.mkdir(parents=True, exist_ok=True)
files = {
    "InstrProfiling.c": "a573ba08d49b9d015523b1975c643e7987e0b2e0cabf2780df04dc350cf2dcd0",
    "InstrProfilingBuffer.c": "2cd53d0ad1267ac5710638256fae583039101fac5b09947bf0a0a3c69a8e860d",
    "InstrProfilingWriter.c": "7b4ce229d31fbd1d15bd524876627d6b4f661f177496679af28200b7695e5396",
    "InstrProfilingPlatformLinux.c": "9e2b373a338eaa6dc370187e2912ef2acb3eeb61d76f8bb032bb364a08c25562",
    "InstrProfiling.h": "a378461a6e38287f2a0f749c43334546a9d9e5b7135abab776a5cc609e8117db",
    "InstrProfilingInternal.h": "15f5865177030c25fc4190a4aa1b87a39fe8c908e506770400baffb10190ea1d",
    "InstrProfilingPort.h": "19055831ea9fd98b8d056b906a272323484ee4d948962ad597c263a77332fbb5",
    "InstrProfilingUtil.h": "8acefed462a4370ef552627de3267e1fd98ec309f93776cd51403e741b75740c",
}
for name, digest in files.items():
    path = dest / name
    if path.exists() and sha256(path.read_bytes()).hexdigest() == digest:
        continue
    with urlopen(base + name, timeout=30) as response:
        data = response.read()
    if sha256(data).hexdigest() != digest:
        raise SystemExit(f"Compiler runtime digest mismatch for {name}")
    path.write_bytes(data)
