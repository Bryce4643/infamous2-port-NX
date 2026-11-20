"""Exercise the Switch writer and symbol reader even if the full trace cannot be opened."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile

switch = Path(__file__).resolve().parents[1]
with tempfile.TemporaryDirectory() as tmp:
    work = Path(tmp)
    (work / "switch.h").write_text("""
#include <stdint.h>
typedef int Handle, Result;
typedef struct { struct { uint64_t x; } pc; uint64_t lr; } ThreadContext;
enum { ThreadActivity_Paused, ThreadActivity_Runnable };
#define R_SUCCEEDED(r) ((r)==0)
#define R_FAILED(r) ((r)!=0)
Handle threadGetCurHandle(void);
void svcSleepThread(int64_t);
Result svcSetThreadActivity(Handle, int);
Result svcGetThreadContext3(ThreadContext *, Handle);
""")
    (work / "fixture.c").write_text("""
#include "hz_target.c"
#include <sys/stat.h>
void __libnx_exception_handler(void) {}
void batch_a(void) {}
void batch_b(void) {}
int main(int argc, char **argv) {
    const uintptr_t a=(uintptr_t)&batch_a, b=(uintptr_t)&batch_b, ref=(uintptr_t)&__libnx_exception_handler;
    phase_event ev[] = {
        {10,10,HZ_DRAIN_DONE}, {20,20,HZ_DRAIN}, {300,300,HZ_DRAIN_DONE},
        {1000,100,HZ_DRAIN}, {1001000,800100,HZ_DRAIN_DONE},
        {2000000,900100,HZ_DRAIN}, {4999000,UINT64_MAX,HZ_DRAIN_DONE},
        {6000000,6000000,HZ_DRAIN}
    };
    pc_sample samples[] = {{0,1,b,b}, {200,201,b,b}, {1000,1001,a,b+4},
        {1000999,1001000,a,b+4}, {1001000,1001001,b,b},
        {2100000,2100001,b,a+4}, {6500000,6500001,b,b}};
    capture.events=ev;
    atomic_store(&capture.count,sizeof(ev)/sizeof(ev[0]));
    atomic_store(&capture.dropped,2);
    memcpy(capture.samples,samples,sizeof(samples));
    char blocked[512];
    snprintf(blocked,sizeof blocked,"%s/target-" HZ_VERSION "-1.tsv.part",argv[1]);
    if (mkdir(blocked,0700)) return 2;
    save_capture(argv[1],ref,1,7000000,sizeof(samples)/sizeof(samples[0]),1);
    return 0;
}
""")
    binary = work / "fixture"
    subprocess.run(["cc", "-std=gnu17", "-O0", "-fno-pie", "-no-pie", "-ffunction-sections",
                    "-Wl,--gc-sections", "-I", work, "-I", switch/"horizon/src",
                    "-I", switch/"horizon/include", work/"fixture.c", "-o", binary], check=True)
    subprocess.run([binary, work], check=True)
    summary, = work.glob("drain-profile-*.tsv")
    cmd = [sys.executable, switch/"tools/hz_target_report.py", summary, binary]
    result = json.loads(subprocess.check_output(cmd, text=True))
    assert result["qualifying_drains"] == 2 and result["complete_drains"] == 3
    assert result["qualifying_drain_wall_ms"] == 3.999
    assert result["qualifying_drain_cpu_ms"] == 0.8 and result["drains_with_cpu_clock"] == 1
    assert result["samples_in_qualifying_drains"] == 3
    assert result["pc_counts"] == [["batch_a", 2], ["batch_b", 1]]
    assert result["pc_and_caller_counts"] == [["batch_a", "batch_b", 2], ["batch_b", "batch_a", 1]]
    assert result["metadata"]["dropped"] == "2" and result["metadata"]["failures"] == "1"
    summary.write_text(summary.read_text().rsplit("B", 1)[0])
    assert subprocess.run(cmd, capture_output=True).returncode != 0
