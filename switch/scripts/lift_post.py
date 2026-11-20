"""Post step of the Switch lift (switch/scripts/lift.sh): check that every native in switch/natives-switch.txt got
its hook in the lifted SPU modules, and add the Edge index kernel's check call.

    python -I switch/scripts/lift_post.py <work/port-switch/spu>

The index kernel's check run (PS3_NATIVE_EDGE_IDX=2, natives/spu/edge223_native.c) compares the native's result
with what the lifted 0xC7B8 left; the compare runs after each of the two lifted calls of 0xC7B8 returns, so a
call to edge_idx_check_after is added after both (idempotent)."""
import os
import subprocess
import sys

spu = sys.argv[1]
want = {   # module -> the hooks (spu_native_entry) its lift must carry
    "jobmod_3af9ed8fe0d4_e14ff0": ["0x12C60u"],
    "jobmod_d0d15ec83992_ea2a0": ["0xD0A8u", "0xA3C8u", "0xA798u", "0x4448u", "0x99E8u", "0xC7B8u"],
    "jobmod_867e5d2348b3_e2898": ["0x4358u", "0x698Cu"],
    "jobmod_7393701cbd39_e1390": ["0x4030u"],
    "jobmod_867e48f161e0_e10e8": ["0x4030u"],
    "jobmod_87926738de5c_e4640": ["0x45F8u", "0x40E8u", "0x54E8u", "0x5118u", "0x6EB8u", "0x7860u", "0x67A8u"],
    "jobmod_9cb47b0cc0eb_e60c0": ["0x68D8u"],
    "jobmod_87c8e5f63136_e2f28": ["0x701Cu"],
    "jobmod_ab654d30fd90_efe70": ["0x16320u", "0x17280u", "0x1C510u", "0x17780u", "0x18B80u", "0x5814u"],
    "jobmod_14e77a6441c8_e6ce0": ["0x6D28u"],
}
bad = []
for mod, addrs in want.items():
    p = os.path.join(spu, mod, "spu_recomp.c")
    if not os.path.exists(p):
        bad.append("no lifted module " + mod)
        continue
    src = open(p, errors="replace").read()
    for a in addrs:
        if "if (spu_native_entry(ctx, %s))" % a not in src:
            bad.append("%s: no hook at %s" % (mod, a))
if bad:
    sys.exit("FAIL: " + "; ".join(bad))

edge = os.path.join(spu, "jobmod_d0d15ec83992_ea2a0", "spu_recomp.c")
src = open(edge, errors="replace").read()
call = "jobmod_d0d15ec83992_ea2a0_spu_func_0000C7B8(ctx); spu_drain_call(ctx, 0xD0A0);"
check = " { extern void edge_idx_check_after(spu_context*); edge_idx_check_after(ctx); }"
if check not in src:
    n = src.count(call)
    if n != 2:
        sys.exit("FAIL: expected two lifted calls of 0xC7B8, found %d" % n)
    src = src.replace(call, call + check)
    open(edge, "w").write(src)
print("natives hooked:", {m: len(a) for m, a in want.items()}, "; index check calls:", src.count(check))

# The audio reverb loop (switch/natives/audio/aud_fdn_native.c, image 322 = relocmod_0090ce80): its hook at the head of the
# 4-sample loop and the check run's hook after the loop sit INSIDE the merged body of 0x16D8, where the lifter's own
# SPU_NATIVE_FILE hooks (function starts) do not reach. Idempotent; stops on any text it does not know.
reg = open(os.path.join(spu, "relocmods_register.c"), errors="replace").read()
if "spu_begin_image(322); relocmod_0090ce80_spu_recomp_register();" not in reg:
    sys.exit("FAIL: relocmod_0090ce80 is not image 322 any more (AUD_IMAGE in switch/natives/audio/aud_fdn_native.c)")
patcher = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "natives", "audio", "patch_lifted.py")
r = subprocess.run([sys.executable, "-I", patcher, "merged", os.path.join(spu, "relocmod_0090ce80", "spu_recomp.c")])
if r.returncode:
    sys.exit("FAIL: the audio reverb loop hooks (switch/natives/audio/patch_lifted.py)")

# The other audio natives (switch/natives/audio/): each is a hook text-patched into its lifted relocmod by patch_lifted.py, which stops
# the lift step on any text it does not know (a block whose statements changed, a half-edited hook). mode -> (relocmod, image id in
# relocmods_register.c, what it is). Idempotent.
for mode, module, image, what in (
        ("biquad", "relocmod_00907980", 319, "the biquad filter bank, function 0x30 (aud_biquad_native.c)"),
        ("flt4", "relocmod_008f4300", 312, "the four-state filter, function 0x30 (aud_flt4_native.c)"),
        ("gain", "relocmod_00905b00", 318, "the channel gain curve, the float block at loc_00001328 of function 0x30 (aud_gain_native.c)"),
        ("allpass", "relocmod_0090ce80", 322, "the two all-pass loops of the reverb at loc_00003428 / loc_00003278 of function 0x16D8 (aud_allpass_native.c)"),
        ("tabmul", "relocmod_008f7300", 314, "the table-gain loop at loc_00002568 of function 0x2320 (aud_tabmul_native.c)"),
        ("dec", "relocmod_008f7300", 314, "the IMDCT / FFT function 0x3650, whole (aud_dec_native.c, gen/aud_dec_3650.inc by funcgen.py)")):
    if "spu_begin_image(%d); %s_spu_recomp_register();" % (image, module) not in reg:
        sys.exit("FAIL: %s is not image %d any more (the *_IMAGE of switch/natives/audio/ for %s)" % (module, image, what))
    r = subprocess.run([sys.executable, "-I", patcher, mode, os.path.join(spu, module, "spu_recomp.c")])
    if r.returncode:
        sys.exit("FAIL: the audio %s hook (switch/natives/audio/patch_lifted.py)" % mode)

# ---- enemy-job natives (switch/natives/enemy/, switch/natives/job217_native.c) ----
# natives-switch.txt makes a full lift emit the hook of jobmod_a8878f357356_e58a0 0x9A78 itself; for a lift that already exists
# patch_hooks.py puts the very same statement in (idempotent, stops on text it does not know). check_images.py: every job-module native
# registers by numeric image id, the hooks sit by module NAME, so the id of each native must be the one jobmods_register.c gives its module.
_enemy = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "natives", "enemy")
r = subprocess.run([sys.executable, "-I", os.path.join(_enemy, "patch_hooks.py"),
                    os.path.join(spu, "jobmod_a8878f357356_e58a0", "spu_recomp.c"), "jobmod_a8878f357356_e58a0", "9A78"])
if r.returncode:
    sys.exit("FAIL: the job 217 hook (switch/natives/enemy/patch_hooks.py)")
r = subprocess.run([sys.executable, "-I", os.path.join(_enemy, "check_images.py"),
                    os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."), spu])
if r.returncode:
    sys.exit("FAIL: a native's image id is not the one the lift gives its module (switch/natives/enemy/check_images.py)")

# The collision-query cull fast-forward (switch/natives/job213_220_native.c, jobmod_8fd02a060da4_ef430 = image 213 and jobmod_cbb4b5c85d75_e59f8 = image 220): its hook is
# a label inside the tree-walk function, so it is put in by text (patch_cull.py: checks the loop's shape and text, proves with liveness.py that the skipped iterations
# write nothing live but r81 (r80 at the loop's exit label, r80 and r81 at the hit path's), puts the hook after the loop head's label and the check twin at the end
# of the module). Idempotent; stops on text it does not know. PS3_NATIVE_J213 / PS3_NATIVE_J220 = 0 / 2 and PS3_NATIVE_COL_JUMP = 0 are the run-time switches.
r = subprocess.run([sys.executable, "-I", os.path.join(_enemy, "patch_cull.py"), spu])
if r.returncode:
    sys.exit("FAIL: the cull fast-forward hooks (switch/natives/enemy/patch_cull.py)")
