<p align="center"><img src="docs/switch2/banner.jpg" alt="inFAMOUS 2 for Nintendo Switch 2" width="100%"></p>

<div align="center">

# inFAMOUS 2 for Nintendo Switch 2

**Your own PS3 copy of inFAMOUS 2, recompiled into a native Switch 2 homebrew program.** No emulator on the console.

[![Switch 2: kaiHEN homebrew](https://img.shields.io/badge/Switch%202-kaiHEN%20homebrew%20(.nro)-E60012?logo=nintendoswitch&logoColor=white)](#play)
[![Handheld: 23-30 fps](https://img.shields.io/badge/handheld-23--30%20fps-1baf7a)](#status)
[![Renderer: Vulkan](https://img.shields.io/badge/renderer-Vulkan%20(OunceVK)-AC162C?logo=vulkan&logoColor=white)](#how-it-works)
[![License: MIT](https://img.shields.io/badge/license-MIT-2a78d6)](LICENSE)

</div>

The game's PowerPC code is translated to C ahead of time and compiled for the Switch 2's ARM cores, and its RSX
graphics are drawn with Vulkan through the console's own GPU driver (OunceVK). It runs as a homebrew program under
[kaiHEN](https://github.com/ouncebrew/kaihen), with an in-game settings menu, and an optional profile-guided
optimisation step that makes it about 6% faster.

This is a fork of [4evry1/infamous2-port-NX](https://github.com/4evry1/infamous2-port-NX) (the Switch 1 port), which
is a fork of [SamiEnazi/infamous2-port](https://github.com/SamiEnazi/infamous2-port) (the PC port). For the PC or
Switch 1 versions, go to those repositories.

> **Nothing of the game is in this repository, and there are no ready-made downloads.** You build the program
> yourself from your own copy of the game. Do not share what you build: the lifted code, the NROs, EBOOTs, logs and
> PGO profiles are all made from the game.

## Status

Playable in handheld mode, which is how it was tested (mostly in the New Marais city); docked mode is untested. Measured
on a Switch 2 in handheld mode with the settings this repository ships:

| Where | Base fps |
|---|---|
| Quieter streets and rooftops | 30 (the game's own cap) |
| A busy New Marais street, standing still | about 23 without PGO, about 25 with a PGO build |

The game is CPU-bound on Switch 2 in busy scenes: all six cores are busy and the GPU is idle for half of each
frame, so resolution has little effect on the frame rate. Frame pacing in busy scenes is uneven.

## What you need

| | |
|---|---|
| Your copy of inFAMOUS 2 | The **US PSN copy (NPUA80638)**: the game folder, your license file (`.rap`) and [RPCS3](https://rpcs3.net) with the PS3 firmware installed (the build takes three system modules from it). Sony's 01.01-01.03 updates are downloaded from Sony's update server by the setup script. |
| A PC | Windows with [Git for Windows](https://git-scm.com) (Git Bash) or Linux, with [Docker](https://www.docker.com) and about 60 GB free. Each lifted code unit takes several GB of RAM to compile, so give Docker as much memory as you can. |
| A Switch 2 running kaiHEN | A microSD card with about 20 GB free and the homebrew menu. |
| The ounce-devkit image | Built once from [ouncebrew/ounce-devkit](https://github.com/ouncebrew/ounce-devkit): devkitA64, libounce, OunceVK and libkaihen. |

## Build

Clone this repository (`git clone https://github.com/Bryce4643/infamous2-port-NX`), then run every command in Git
Bash (Windows) or a Linux shell from the checkout's root. Every compile step runs inside
the build image, so the PC needs nothing but Docker, bash and Python 3.

```bash
# 1. The build images (once).
git clone https://github.com/ouncebrew/ounce-devkit && (cd ounce-devkit && docker build -t ounce-devkit .)
docker build -t inf2-switch2 switch2/docker

# 2. Your game: Sony's updates, the decrypted 01.03 EBOOT and three firmware modules (once).
python switch2/tools/prepare_psn.py --game <your NPUA80638 folder> --rap <your .rap file> --rpcs3 <RPCS3's folder>

# 3. Sources, glslang, the translated game (15-60 min), every object (hours) and the NROs (minutes).
switch2/build.sh all
```

`switch2/build.sh all` runs the steps `deps glslang lift compile link`; you can run them one at a time too
(`switch2/build.sh compile`, and so on). `JOBS=<n>` sets how many compile jobs run at once (default 3; lower it if
Docker runs out of memory). The NROs land in `work/out-switch2/`:

- `Infamous2Recomp.nro`, shown as **inFAMOUS 2 port**: writes live logs to the card.
- `Infamous2Recomp-quiet.nro`, shown as **inFAMOUS 2 port (no logs)**: the same program for ordinary play.

## Put it on the SD card

With the card in your PC's reader (or any folder you then copy to the card's root):

```bash
switch2/scripts/sdcard.sh <card root, e.g. F:> --game <your NPUA80638 folder> --rpcs3 <RPCS3's folder>
```

This puts the NROs straight into the card's `switch/` folder and creates `switch/infamous2-port/` with your EBOOT,
`env.txt` (the settings), `logs/` and the game data (about 18 GB). The program always finds that folder by its
fixed path, so the NROs work from `switch/` or from a folder inside it. It never deletes or overwrites game data already there. After a new build, update only the
program with `switch2/scripts/sdcard.sh <card root> --program-only`, or copy the NRO over FTP.

## Play

1. Launch any game while **holding R** to open the homebrew menu in full-memory mode (the port needs the memory).
2. Choose **inFAMOUS 2 port (no logs)**.

| Buttons | |
|---|---|
| **L + R + ZL + ZR** (hold) | The settings menu: FPS cap, FPS counter, detail, edge smoothing, frame generation and CPU tuning. Up/Down to move, A to toggle or to edit a value (then Up/Down by one step, Left/Right by bigger steps, A or B when done), Left/Right to change a value directly, B to close. **Save to env.txt** keeps the current settings for the next launch. The game ignores the pad while the menu is open. |
| **FPS cap** | Press A on it, then Up/Down for ±1 fps (0 = no cap; the game's own cap is 30). |

Every setting is also a line in `switch/infamous2-port/env.txt`, read at start-up. The file explains each line;
[`switch2/env-switch2.txt`](switch2/env-switch2.txt) holds the Switch 2 additions and the settings the build was tuned with.

Useful ones:

| Setting | |
|---|---|
| `HZ_DETAIL_STEP=3` | The game's own detail ladder as a floor: smaller LOD radius, two shadow cascades, full draw distance. 0 = full detail (slower). |
| `HZ_DETAIL_LOD=<0.1..1>` | Scales the distance at which objects get detailed. Lower is faster but brings pop-in close. Unset = full. |
| `HZ_DETAIL_SHADOWS=<0..4>` | Sun-shadow cascades as a ceiling. |
| `PS3RECOMP_AA=off\|fxaa\|smaa` | Edge smoothing. |
| `HZ2_CPU_MHZ=1702` | Asks for the CPU's boost clock. Do not raise the GPU or memory clock in handheld: the firmware then halves the CPU. |

## Faster build with profile-guided optimisation (optional, +6%)

A PGO build lets the compiler lay out the code by how the game actually runs on the console. On the busy street it
raised the base frame rate from 23.4 to 24.9 fps (frame time p50 42.6 to 40.1 ms). The profile is made from the
game, so it is not in this repository: you train your own, which takes one extra build and about half an hour of
play.

```bash
# 1. The training build: counts how often each piece of code runs. It is slower than a normal build; that is expected.
SWITCH2_PGO=gen switch2/build.sh compile && SWITCH2_PGO=gen switch2/build.sh link
#    -> work/out-switch2/Infamous2Recomp-pgo.nro, shown as "inFAMOUS 2 port (PGO training)"
```

2. Copy `Infamous2Recomp-pgo.nro` into the card's `switch/` folder, next to the other NROs.
3. Launch **inFAMOUS 2 port (PGO training)** and play for 20 to 30 minutes in the places that are slow: the busy
   city, fights, climbing, powers. The counters are written to `switch/infamous2-port/logs/pgo.profraw` every 60
   seconds, so the last minute before you quit may be missing. That is fine.
4. Copy `logs/pgo.profraw` from the card to `work/pgo/` in the checkout (several training sessions can be merged:
   give them different names), then merge them into one profile:

```bash
switch2/build.sh shell
/opt/llvm/bin/llvm-profdata merge -o work/pgo/inf2.profdata work/pgo/*.profraw
exit
```

5. The optimised build (a full compile again; the training and optimised builds have build trees of their own, so
   the normal one is kept):

```bash
SWITCH2_PGO=use:/src/work/pgo/inf2.profdata switch2/build.sh compile
SWITCH2_PGO=use:/src/work/pgo/inf2.profdata switch2/build.sh link
```

It makes the usual `Infamous2Recomp.nro` and `-quiet.nro`; copy them to the card. A few lifted code units make
clang crash when the profile is applied. `compile.sh` rebuilds those few without the profile and marks them
`PGO-FALLBACK` in the build log. Retrain after you change the code, or the profile goes stale.

## Frame generation (optional)

The port can add interpolated frames with [lsfg-vk](https://lsfg-vk.dev) and the shaders from your own copy of
Lossless Scaling's `Lossless.dll`. It raises the frame count, not responsiveness, and in this game it shows artifacts
around the HUD, the crosshair and explosions. It is off by default.

1. Build the backend: `git clone https://git.lsfg-vk.dev/lsfg-vk-archive work/lsfg-vk`, then
   `git -C work/lsfg-vk checkout v2.0.0-dev && git -C work/lsfg-vk apply ../../switch2/lsfg/lsfg-vk-switch.patch`, then `switch2/build.sh lsfg`.
2. Run `switch2/build.sh link` again. The NROs are now `Infamous2Recomp-fg.nro` and `-fg-quiet.nro`, shown as
   **inFAMOUS 2 port (frame gen)**.
3. Put your own `Lossless.dll` at `switch/infamous2-port/lsfg/Lossless.dll` on the card, and turn frame generation
   on in the settings menu (or `PS3RECOMP_LSFG=1` in `env.txt`).

lsfg-vk is GPL-3.0, so a build that links it is GPL-3.0 too. Keep it to yourself, and never share `Lossless.dll`.

## Testing over FTP

With an FTP server running on the console, `switch2/tools/live.sh <console ip:port>` reads the live logs and sends
settings while you play: `status`, `tail [N] [log]`, `cmd 'KEY=VALUE'` (applied in the game within a second),
`mark 'TEXT'` and `ls`. `playlog.tsv` in `logs/` records fps, frame-time percentiles and draw counts every second.

## How it works

| Part | |
|---|---|
| `engine/`, `base/`, `natives/` | The ps3recomp engine and the PC port's game code and native SPU jobs, shared with the PC and Switch 1 builds. |
| `switch/horizon/` | The Horizon layer from the Switch 1 build: threads, TLS, audio, input, window, logs, the sampling profiler. |
| `switch2/horizon2/` | The kaiHEN layer: the guest's 4 GB window carved from the heap (kaiHEN refuses the process-memory calls the Switch 1 build used), a second malloc arena, live logs, the CPU clock (`hz2_clocks.c`). |
| `switch/horizon/src/hz_menu.c` | The in-game settings menu (input thread, live apply, save to env.txt); drawn by `engine/libs/video/vk_switch_fps.inc`. |
| `switch/horizon/src/hz_tls.c` | The sampling profiler also walks call chains (`HZPROF2`). |
| `switch2/scripts/` | The container build: `deps`, `glslang`, `lift`, `compile` (with PGO modes), `link` (libounce, OunceVK), `lsfg`, `pgo_rt.sh` (compiler-rt's profile runtime for the console), `sdcard.sh`. |
| `switch2/probe/` | A hardware probe NRO (`switch2/build.sh probe`) that reports what kaiHEN allows. |

The game threads are spread over all six cores, the decals read their G-buffer targets in place (GPU 65 to 38 ms a
frame in the city), and the Edge Geometry culling runs on the SPU threads as on the PS3.

## Credits

This port stands on other people's work:

- **[SamiEnazi/infamous2-port](https://github.com/SamiEnazi/infamous2-port)**: the native PC port of inFAMOUS 2
  and its maintained ps3recomp engine (`engine/`), which this whole build is made from (MIT).
- **[4evry1/infamous2-port-NX](https://github.com/4evry1/infamous2-port-NX)**: the Switch 1 port, whose Horizon
  layer, aarch64 work and NEON SPU paths this build is based on (MIT).
- **[ps3recomp](https://github.com/sp00nznet/ps3recomp)** by Ned Heller / sp00nznet and its contributors, and
  **[Noah Peterson's fork](https://github.com/NoahBPeterson/ps3recomp)**: the recompiler and runtime (MIT; full
  license in [`engine/LICENSE`](engine/LICENSE), contributors in `engine/CONTRIBUTORS.md`).
- **[erikomis/infamous2-recomp](https://github.com/erikomis/infamous2-recomp)** by Erik Martins: the port the PC
  port started from, kept as `base/` (MIT; [`base/LICENSE`](base/LICENSE), [`base/CREDITS.md`](base/CREDITS.md)).
- **[ThiagoFraga761/infamous2-pc](https://github.com/ThiagoFraga761/infamous2-pc)**: the native versions of the
  game's heaviest SPU jobs in `natives/spu/` (Edge geometry kernels, BSP clipper, render-list builder) and lighting
  work (MIT; his notice is kept in each file).
- **[ouncebrew](https://github.com/ouncebrew)**: kaiHEN, ounce-devkit, libounce and OunceVK, which make Switch 2
  homebrew possible.
- **bungholio** and [ArtemisPS3](https://github.com/bucanero/ArtemisPS3), **L_**, **tiffsomniac** and **Yahfz**:
  the cheat codes, patches and mod format behind the engine's cheats, mods and culling options (see
  `cheats/NOTES.md`).
- **[RPCS3](https://github.com/RPCS3/rpcs3)** and its team: it decrypts the game and firmware, and its research
  taught much of what the port knows about the PS3. No RPCS3 code is included (RPCS3 is GPL).
- [devkitPro](https://devkitpro.org), [LLVM](https://llvm.org), [SIMDe](https://github.com/simd-everywhere/simde)
  (MIT), [glslang](https://github.com/KhronosGroup/glslang), [SDL2](https://libsdl.org) headers, SMAA, AMD
  FidelityFX FSR 1 / CAS, NVIDIA FXAA 3.11 and the other libraries in `engine/third_party/`, each under its own
  license.

The Switch 2 work is by Bryce4643, written with [Claude Code](https://claude.com/claude-code).

## Legal

This is a fan project for people who own the game. It is not affiliated with or endorsed by Sony Interactive
Entertainment, Sucker Punch Productions or Nintendo. *inFAMOUS* is a trademark of Sony Interactive Entertainment
LLC; Nintendo Switch is a trademark of Nintendo.

This repository contains no game assets, firmware or keys. Everything game-specific is read from your own copy on
your own PC. Do not share builds of the game, or files taken from it.

The code in this repository is MIT-licensed (see [`LICENSE`](LICENSE)). The engine (`engine/`) and the port base
(`base/`) keep their own MIT licenses and copyright notices. The libraries in `engine/third_party/` keep theirs;
`engine/third_party/rl_achievements` is under the Recomp Achievements License 1.0, not MIT.
`switch2/lsfg/lsfg-vk-switch.patch` is a patch to lsfg-vk and is GPL-3.0 like it.
