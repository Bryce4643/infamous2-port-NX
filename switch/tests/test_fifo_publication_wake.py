"""Run the shipping protocol against a host kernel using equivalent compare-and-wait semantics."""
import os
from pathlib import Path
import subprocess
import tempfile

here = Path(__file__).resolve().parent
horizon = here.parent / "horizon"
with tempfile.TemporaryDirectory() as tmp:
    tmp = Path(tmp)
    (tmp / "switch.h").write_text(
        "#pragma once\ntypedef int Result;\n#define KERNELRESULT(value) Kernel_##value\n"
        "enum { Kernel_TimedOut=117, Kernel_InvalidState=125, Kernel_Cancelled=118 };\n"
        "#include <stdint.h>\nenum { ArbitrationType_WaitIfEqual=2, SignalType_Signal=0 };\n"
        "int svcWaitForAddress(void*,int,int64_t,int64_t);\n"
        "int svcSignalToAddress(void*,int,int,int);\n"
    )
    subprocess.run([os.environ.get("CC", "cc"), "-std=gnu17", "-Wall", "-Wextra", "-Werror",
                    "-O2", "-pthread", "-I", str(tmp), "-iquote", str(horizon / "include"),
                    str(here / "fifo_publication_wake.c"), str(horizon / "src/hz_fifo_wake.c"),
                    "-o", str(tmp / "test")], check=True)
    subprocess.run([str(tmp / "test")], check=True, timeout=6)
print("PASS: ready, publication before/during park, timeout and off in both trace modes")
