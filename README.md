<div align="center">

# ME2-NX

### BioWare's *Mass Effect 2* (Xbox 360), statically recompiled for the Nintendo Switch

**[What it is](#what-it-is)** · **[Status](#status)** · **[Editions](#supported-editions)** ·
**[What you need](#what-you-need)** · **[Build](#building-step-by-step)** · **[Install](#installing-on-the-switch)** ·
**[Controls](#controls-and-options)** · **[FAQ](#faq)** · **[Troubleshooting](#troubleshooting)** ·
**[Credits](#credits)** · **[Legal](#legal)**

</div>

---

> [!IMPORTANT]
> **We do not supply the game, and there is no download of it here.** This repository holds only the port's own code.
> Every file that comes from the game (its data, the code translated from its program, its converted shaders and the
> finished `me2.nro`) is made **on your own computer from your own legally obtained Xbox 360 copy** of *Mass Effect 2*.
> You extract your own game files; nobody can send them to you, and none may ever be added to this repository or attached
> to a release.

## What it is

- **Static recompilation.** The game's PowerPC program (`default.xex`) is translated to C++ by the
  [ReXGlue](https://github.com/rexglue/rexglue-sdk) code generator and compiled for the Switch's ARM CPU. No emulator runs
  while you play: the Xbox 360 kernel, file system, audio and input come from the SDK's runtime.
- **A Direct3D-level renderer on deko3d.** *Renut* hooks the game's own Direct3D calls and draws them with deko3d, the
  Switch's native graphics API. The game's 36,000 shaders are converted ahead of time on your computer (Xenos microcode →
  SPIR-V → GLSL → DKSH) and read into memory before the game starts, so that none is compiled while you play.
- **Switch-specific work:** FSR 1 upscaling with sharpening, FXAA, dynamic resolution, an in-game options menu, an audio
  boost, Switch user saves and the 4th CPU core through a HOME-menu forwarder, both discs as one game (no disc change),
  all eight DLC packs, and saves written in the background.
- **The fourth port of its family**, after [DAO-NX](https://github.com/Chazq2023/DAO-NX) (*Dragon Age: Origins*),
  [DAO2-NX](https://github.com/Chazq2023/DAO2-NX) (*Dragon Age II*) and [ME1-NX](https://github.com/Chazq2023/ME1-NX) (*Mass
  Effect*), whose renderer, runtime and build chain it uses.

## Status

> [!WARNING]
> **Early work in progress.** On a real Switch the game starts, plays and saves: the films, the main menu, the prologue and
> the first mission's fights. Things to know:
> - **Only the beginning has been played.** The rest of the campaign, the map where the Xbox 360 asked for the other disc,
>   the DLC's missions, docked play and long sessions are untested.
> - **Close to a locked 30 fps, not all the way.** In the last measured test (handheld, 540p upscaled to 720p, CPU 1326 / GPU
>   537 MHz, the [clock profile](#clock-profile)) wide fights ran at 29.4 to 30 fps. Single frames take longer now and then:
>   when a panel of the HUD opens, characters appear, something explodes or the next part of a level comes in. **These figures
>   are from a build with a recorded profile ([step 8](#8-for-smooth-fights-a-recorded-profile-recommended)).**
> - **In the heaviest moments a little is left out:** while a frame does not get finished in time, a lamp fades out on
>   objects whose look it hardly changes, and back in later. `me2nx_overload = false` in `me2.toml` turns that off.
> - **Two early test builds crashed**, and the cause was not found. Later builds check for what was seen there and did not crash
>   in the four test sessions since. If it happens to you, [the report](#troubleshooting) helps.
> - **The first start is not complete.** The game makes a few of its shaders itself while it runs, so no disc has them:
>   until you have added them ([step 7](#7-after-the-first-start-the-games-own-shaders-once)), films are black and some
>   menus and text are missing.
> - **Known picture fault:** the orange panels in the first scene with the Illusive Man may flicker.
> - **The DLC** (all eight packs, from your own downloaded packages) is found and opened by the game; its missions have not been
>   played yet.
> - **It is built on a Mac.** The build has only been run on one Intel Mac with macOS 15. Apple Silicon, Linux and Windows
>   are untested.
> - **The on-screen button prompts are still the Xbox ones**, and there is no online play or marketplace.
>
> What was found out, and what comes next, is in [docs/plan.md](docs/plan.md).

## Supported editions

<div align="center">

| Disc (media ID) | `default.xex` | Status |
| :--- | :---: | :--- |
| Disc 1: `6EE5A52F` (title `454108CE`) | 0.0.0.1 | ✅ tested |
| Disc 2: `027D8AAF` (title `454108CE`) | 0.0.0.1 | 🛠 what the port is built with; its part of the game is not played yet |
| Other media IDs | | ❔ untested: other program builds, likely not working |
| PC, PS3, Legendary Edition | | ❌ different program and data |

</div>

No title update is used. `python3 tools/extract_iso.py assets/game_root/default.xex --info` tells you disc 1's
media ID after step 2.

## What you need

**Your game files** (you provide all of them, from your own copies):

- *Mass Effect 2* for Xbox 360: both discs as images (`.iso`), media IDs `6EE5A52F` and `027D8AAF`.
- Optional, for the **DLC**: the packages you downloaded on your Xbox 360
  (`Content/0000000000000000/454108CE/00000002/` on its drive).

**A computer** (the tested setup):

- An **Intel Mac**, macOS 15, 16 GB of RAM, about **45 GB free**.
- Xcode Command Line Tools, Python 3.10 or newer, git, [Homebrew](https://brew.sh) (for `zstd`).

**A Switch** that runs homebrew with **Atmosphère**, and an SD card with about 16 GB free (11 GB without the DLC). Recommended:
[sys-clk](https://github.com/retronx-team/sys-clk) (or a fork of it) for the clock profile, and an installer for homebrew
NSPs (with sigpatches) for the forwarder.

### What the releases contain

[Releases](../../releases) hold the **source code**, the **HOME-menu forwarder** (`ME2-NX-forwarder.nsp`) and the **sys-clk
clock profile** (`sys-clk-config.ini`). None of them contains anything from the game: the forwarder is only a small loader
that starts `sdmc:/switch/me2-nx/me2.nro`. **There is no `me2.nro` and there are no shader files to download**: you build
those from your own game as described below.

## Building, step by step

Everything below runs in Terminal, from the repository folder unless it says otherwise. The commands assume this layout,
with the toolchain in a folder next to the repository (the same one ME1-NX, DAO-NX and DAO2-NX use):

```text
some-folder/
  ├── ME2-NX/       ← this repository
  └── toolchain/    ← created in step 0 (or set ME2NX_TOOLCHAIN to put it elsewhere)
```

### 0. The toolchain (once)

In `some-folder/`:

```sh
# Apple's command line tools, zstd and git
xcode-select --install
brew install zstd git

# cmake, ninja and xxhash in a Python environment next to where the repository will be
mkdir -p toolchain
python3 -m venv toolchain/venv
toolchain/venv/bin/pip install cmake ninja xxhash
```

- **LLVM 19.1.7:** download `LLVM-19.1.7-macOS-X64.tar.xz` from the
  [LLVM 19.1.7 release](https://github.com/llvm/llvm-project/releases/tag/llvmorg-19.1.7) and unpack it into `toolchain/`,
  so that `toolchain/LLVM-19.1.7-macOS-X64/bin/clang++` exists. Apple's own clang cannot build the SDK.
- **devkitPro** (the Switch compiler): install the macOS pacman package from
  [devkitPro's installer releases](https://github.com/devkitPro/pacman/releases), then:

  ```sh
  sudo dkp-pacman -Syu
  sudo dkp-pacman -S switch-dev switch-portlibs
  ```

Then get the source, still in `some-folder/`, and check the setup (`env.sh` prints nothing when every tool is in place, and
names what is missing otherwise):

```sh
git clone https://github.com/Chazq2023/ME2-NX.git
cd ME2-NX
. tools/mac/env.sh
```

### The quick way: one command

```sh
bash tools/mac/build_all.sh --disc1 "/path/to/Mass Effect 2 Disc 1.iso" \
                            --disc2 "/path/to/Mass Effect 2 Disc 2.iso" \
                            --dlc "/path/to/folder/with/DLC packages"   # --dlc is optional
```

It does steps 1 to 6 below for you and leaves **`out/release_sd/`**, laid out like the SD card's root (`switch/me2-nx/` with
`me2.nro`, the shader files, `game_root/` and, with `--dlc`, the DLC). The first run takes **a few hours** on a 6-core
laptop, about an hour and a half of it for the shaders. `bash tools/mac/progress.sh` in a second window shows how far the
shaders and the NRO are.

- `--dlc` takes a folder with the DLC packages you downloaded on your Xbox 360, in any subfolders.
- The script stops if your discs are not the tested ones.
- It can be stopped and run again: finished steps are skipped. After a `git pull`, run it again to update your build.
  `--dry-run` shows what it would do; `--jobs 4` uses less RAM; `--help` lists everything.

Then copy it onto the card ([Installing on the Switch](#installing-on-the-switch)), start the game once, and do
[step 7](#7-after-the-first-start-the-games-own-shaders-once) and, for smooth fights,
[step 8](#8-for-smooth-fights-a-recorded-profile-recommended).

### Or step by step

#### 1. The libraries

```sh
python3 tools/fetch_thirdparty.py        # the SDK's libraries (ReXGlue v0.10.0 and its submodules)
python3 tools/fetch_app_thirdparty.py    # the renderer's libraries (Vulkan headers, DXC, zstd, ...)
```

#### 2. Your game

Extract both discs into `assets/game_root` (this folder is ignored by git). What is on both is compared and kept once:

```sh
python3 tools/me2nx_extract_discs.py "/path/to/Mass Effect 2 Disc 1.iso" "/path/to/Mass Effect 2 Disc 2.iso"
python3 tools/extract_iso.py assets/game_root/default.xex --info    # should name media ID 6EE5A52F
```

#### 3. The code generator, and the game's code as C++

```sh
bash tools/mac/build_rexglue.sh          # builds the ReXGlue code generator
bash tools/mac/codegen.sh                # ~15 minutes: default.xex -> app/generated/
```

#### 4. The DLC (optional)

```sh
python3 tools/me2nx_dlc_store.py "/path/to/folder/with/DLC packages" --keep-loose
```

It unpacks the DLC packages, writes the small header file the game reads for each, and packs each one into a single file:
**`out/dlc_sd/switch/me2-nx/me2/`**, 24 files and 5 GB for all eight. `--keep-loose` keeps the unpacked files for the next step: the DLC
have shaders of their own.

#### 5. The game's shaders

```sh
. tools/mac/env.sh                       # puts the toolchain's Python (with xxhash) first
python3 tools/me2nx_extract_shaders.py --dlc out/dlc_sd/switch/me2-nx/me2.loose    # without the DLC: leave out --dlc ...
bash tools/mac/build_deko_tools.sh       # XenosRecomp, SPIRV-Cross and uam for this Mac
bash tools/mac/build_shaders.sh          # ~1.5 hours: convert, optimise and precompile 36,000 shaders
```

The output is in `app/out/renut_switch_release/`: the shader table compiled into the NRO, and in `sd/` the files that go
next to it.

#### 6. The NRO

```sh
DEV=0 bash tools/mac/build_switch.sh     # the release build (link-time optimised)
```

Each compiler job needs 1–2 GB of RAM: lower their number with `JOBS=4` on a smaller machine. The result is the folder
**`out/sd/switch/me2-nx/`**: `me2.nro` and the shader files.

#### 7. After the first start: the game's own shaders (once)

*Mass Effect 2* compiles a few of its shaders itself while it runs: those of its films, its menus and its text. They cannot be
extracted from the disc. The port saves each one it meets to `sdmc:/switch/me2-nx/shader_capture/`, and until they are in
the build those parts stay black or missing. So start the game once, let it run to its main menu (and a little further, if
you like), then, with the SD card in your Mac:

```sh
bash tools/mac/build_all.sh --captured "/Volumes/<SD>/switch/me2-nx"
```

It adds them in minutes and builds the NRO again. Copy the result onto the card as before. If something is missing later in
the game, the same command adds what was saved since.

#### 8. For smooth fights: a recorded profile (recommended)

The compiler makes much better code when it knows which parts of the game run most. That has to be recorded once on your
Switch, and it is what keeps busy fights near 30 fps:

```sh
PGO=generate bash tools/mac/build_switch.sh       # an NRO that records; copy out/sd/switch/me2-nx/me2.nro onto the card
```

Play for 15 minutes or so, fights included (this build is slow: that is expected). It writes to
`sdmc:/switch/me2-nx/pgo/` every two minutes and when you press **HOME**; wait about 5 seconds after that before closing the
game. Then, with the card in your Mac:

```sh
bash tools/mac/pgo_merge.sh "/Volumes/<SD>/switch/me2-nx/pgo"
bash tools/mac/build_all.sh   # or: PGO=use DEV=0 bash tools/mac/build_switch.sh
```

`build_all.sh` uses the profile from then on. Copy the new `me2.nro` onto the card; the `pgo/` folder there can be deleted.
A profile fits the code it was recorded with: after an update that translates the game anew, record it again. Do not share
it: it is made from your game.

## Installing on the Switch

```text
sdmc:/switch/me2-nx/
  ├── me2.nro               ← out/sd/switch/me2-nx/ (step 6)
  ├── deko3d_glsl.bin       ← out/sd/switch/me2-nx/ (step 6)
  ├── deko3d_shaders.bin    ← out/sd/switch/me2-nx/ (step 6)
  ├── game_root/            ← assets/game_root, WITHOUT its $SystemUpdate folder (step 2)
  ├── me2/                  ← (optional) the DLC store (step 4); saves and user data also go here
  └── me2.toml              ← (optional) settings: the in-game options menu writes it
```

With the SD card in your Mac (replace `<SD>` with its name in `/Volumes`).

**If you used the one-command build**, everything is in `out/release_sd/`:

```sh
rsync -rt --modify-window=2 --exclude '._*' out/release_sd/ "/Volumes/<SD>/"
dot_clean -m "/Volumes/<SD>/switch/me2-nx"   # removes the ._ files macOS leaves on FAT cards
```

The first copy takes a while (10 GB, 15 with the DLC); after an update, the same command copies only the files that changed.

**If you built step by step:**

```sh
mkdir -p "/Volumes/<SD>/switch/me2-nx/me2"
cp -RX out/sd/switch/me2-nx/ "/Volumes/<SD>/switch/me2-nx/"
rsync -r --exclude '$SystemUpdate' --exclude '._*' assets/game_root/ "/Volumes/<SD>/switch/me2-nx/game_root/"
cp -RX out/dlc_sd/switch/me2-nx/me2/0000000000000000 "/Volumes/<SD>/switch/me2-nx/me2/"   # with the DLC (step 4)
dot_clean -m "/Volumes/<SD>/switch/me2-nx"   # removes the ._ files macOS leaves on FAT cards
```

`cp` and `rsync` add to folders that are already on the card; do not drag folders in Finder, whose "Replace" deletes the
folder already there (with your saves in `me2/`). No file is over 4 GB, so a FAT32 card is fine.

### Starting the game

- **From the homebrew menu:** start `me2.nro` with **full memory**, that is through a game title (hold **R** while starting
  any game, unless your setup does this by default), not from the album. It then has three CPU cores and saves to
  `sdmc:/switch/me2-nx/me2/`.
- **From the HOME menu (recommended):** install the [forwarder](#the-forwarder) from the release. It gives the game the 4th
  CPU core, the [clock profile](#clock-profile), and keeps your saves in the Switch user's own save data (your SD card
  saves are copied in at its first start).

At every start a short preparation screen reads the shaders into memory. The game writes no logs unless you
[ask for them](#troubleshooting).

### The forwarder

A forwarder is a small HOME-menu title that starts `sdmc:/switch/me2-nx/me2.nro` with full memory and all four CPU cores.
**Download** `ME2-NX-forwarder.nsp` from the [releases](../../releases) and install it with your NSP installer (it needs
sigpatches, like any homebrew NSP). It contains no game files and works with the `me2.nro` you built, as long as that sits
at `sdmc:/switch/me2-nx/me2.nro`.

<details>
<summary>Building the forwarder yourself</summary>

It needs **your own console's `prod.keys`** (dumped with Lockpick_RCM), only to encrypt the NSP's headers; never share them
or commit them.

```sh
. tools/mac/env.sh
python3 -m pip install --only-binary=:all: cryptography
git clone https://github.com/Skywalker25/Forwarder-Mod.git forwarder/loader
git -C forwarder/loader checkout 9853bd9
python3 forwarder/build_forwarder.py --nro sdmc:/switch/me2-nx/me2.nro --icon forwarder/icon_me2nx.jpg \
  --title ME2-NX --author ME2-NX --version 1.0.0 --tid 014D45324E580000 --save-mb 64 --journal-mb 32 \
  --keys /path/to/your/prod.keys --out out/forwarder --file-name ME2-NX
```

Keep the title ID `014D45324E580000`: the game moves the saves into the console's save data only under it, and the clock
profile is for it.
</details>

### Clock profile

The clocks the port is tuned for (all from the console's own clock table):

| | CPU | GPU | RAM |
| :--- | ---: | ---: | ---: |
| **Handheld** (540p → 720p with FSR) | 1326 MHz | 537 MHz | 1600 MHz |
| **Docked** (720p → 1080p with FSR) | 1785 MHz | 768 MHz | 1600 MHz |

They are ME1-NX's profile. The handheld row is what the port was tested with; the docked one has not been tried with
*Mass Effect 2* yet. The original sys-clk holds the
handheld GPU at 460 MHz at most, its forks allow 537. Turning on **dynamic resolution** in the options helps at any clock.

With [sys-clk](https://github.com/retronx-team/sys-clk) (or a fork of it) installed, add the `[014D45324E580000]` section of
[`config/sys-clk/config.ini`](config/sys-clk/config.ini) (`sys-clk-config.ini` in the release) to
`sdmc:/config/sys-clk/config.ini`, keeping the sections already there, or copy the file there if you have none. The clocks
are then set whenever the game is started from the forwarder, follow docking, and go back to normal when it exits. Started
from the homebrew menu, the game runs under another title's ID: set the clocks in sys-clk's overlay.

## Controls and options

**A** and **B** are the buttons the prompts name: the Switch's **A** confirms and **B** goes back. **X** and **Y** work by
position, so the left button is the Xbox **X** and the top one the Xbox **Y** (the prompts on screen are still Xbox letters).
To have A and B by position too, put `input_p1_a = "B"` and `input_p1_b = "A"` in `me2.toml`.

| Switch | Xbox 360 | | Switch | Xbox 360 |
| :--- | :--- | --- | :--- | :--- |
| **A** (right) / **B** (bottom) | A / B | | **L** / **R** | LB / RB |
| **Y** (left) / **X** (top) | X / Y | | **ZL** / **ZR** | LT / RT |
| **+** / **−** | Start / Back | | **L + R + −** | ME2-NX options |

**L + R + −** opens the port's own options at any time: shadow quality, the render resolution for handheld and TV (upscaled
with FSR), FXAA on or off, dynamic resolution (down to 480p handheld / 540p docked when a scene is heavy), an **audio boost**
(Medium +6 dB or High +10 dB, for the handheld's speakers; a limiter turns the loudest moments down instead of letting them
crackle) and a frame-rate counter. **Save** writes your choices to `sdmc:/switch/me2-nx/me2.toml`. **Logging** writes what the
game is busy with to `logs/` on the SD card, at most 20 MB a session: leave it off unless you are looking into a problem.
**Full** adds which of the game's code is running (up to 11 MB, and a slightly lower frame rate) until you quit.

## FAQ

<details>
<summary><b>Where is the download? Is there a release with the NRO?</b></summary>

There is none, and there will not be one. The NRO contains code translated from the game's own program, and the shader files
are made from the game's shaders: publishing them would be publishing the game. Releases contain the source code, the
forwarder NSP and the clock profile, none of which holds anything from the game; you build the NRO and its shader files from
your own copy as described above.
</details>

<details>
<summary><b>Can someone send me their game files, NRO or shader files?</b></summary>

No. Every file that comes from the game has to be made from your own legally obtained copy. Please do not share them or ask
for them in issues; that includes the files in `shader_capture/`.
</details>

<details>
<summary><b>Does it run on an unmodified Switch?</b></summary>

No. It is homebrew: you need a console running Atmosphère. The forwarder also needs sigpatches.
</details>

<details>
<summary><b>Can I use the PC, PS3 or Legendary Edition files?</b></summary>

No. ME2-NX is the Xbox 360 program, and it needs the Xbox 360 discs. Other versions have different program code and data.
</details>

<details>
<summary><b>Can I continue my Xbox 360 save?</b></summary>

An Xbox 360 save is an STFS package: `python3 tools/stfs_extract.py <package> <folder>` unpacks it. Saves are found in
`sdmc:/switch/me2-nx/me2/<profile>/454108CE/00000001/` (the game creates that folder at its first save; with the forwarder
they live in the Switch user's save data). This has not been tried with a console save yet.
</details>

<details>
<summary><b>Switch Lite / OLED / docked?</b></summary>

Any Switch that runs Atmosphère should work. Docked mode renders at a higher resolution; it has not been tested yet.
</details>

## Troubleshooting

| Problem | What to do |
| :--- | :--- |
| `me2nx env: missing ...` | A toolchain part is not where `tools/mac/env.sh` looks: see step 0, or set `ME2NX_TOOLCHAIN` / `ME2NX_LLVM`. |
| C++ headers not found (`<atomic>`, `<cstddef>`) when building on the Mac | Some Command Line Tools installs have a stray `/Library/Developer/CommandLineTools/usr/include/c++/v1` holding only `__cxx_version`: remove that folder (`sudo`), or set `ME2NX_MACOS_SDK` to an SDK of your Command Line Tools. |
| `sdk/thirdparty incomplete` | Run `python3 tools/fetch_thirdparty.py` (step 1). |
| The game closes at start, or says it needs more memory | Start it with full memory (through a game title or the forwarder), not from the album. |
| Films are black but can be heard, or menus have no text | Expected at the first start: do [step 7](#7-after-the-first-start-the-games-own-shaders-once). |
| Black or missing graphics in the game | The shader files must come from the same build as `me2.nro` (step 6 copies them together). Then step 7 again. |
| A DLC is missing in the game | Check that `sdmc:/switch/me2-nx/me2/0000000000000000/454108CE/` holds both `00000002/` and `Headers/00000002/`. |
| Anything else | Turn on **Logging** in the options (**L + R + −**, then Save), make it happen again, turn it off, and open an issue with the newest file from `sdmc:/switch/me2-nx/logs/` and your disc's media ID. After a crash, add `logs/rex/rex_crash.log`, which is always written. |

## Contributing

Nothing made from the game may enter this repository. Turn on the checks that enforce it, once per clone:

```sh
git config core.hooksPath tools/hooks
```

Every commit is then scanned for game files, translated code, converted shaders, binaries, keys and personal details
(`tools/check_commit.py`), and every push is also compared with your own copy of the game (`tools/check_against_game.py`).
How the port works, and what was found out about the game, is in [docs/plan.md](docs/plan.md).

## Credits

ME2-NX is built on **[ME1-NX](https://github.com/Chazq2023/ME1-NX)** (*Mass Effect*),
**[DAO2-NX](https://github.com/Chazq2023/DAO2-NX)** (*Dragon Age II*) and
**[DAO-NX](https://github.com/Chazq2023/DAO-NX)** (*Dragon Age: Origins*), and through them on
**[Lazarus](https://github.com/VibePorter/Lazarus)** by VibePorter (*Mass Effect 2*, Xbox 360 → Switch): their SDK,
renderer, tools and build chain, retargeted to this game's program. Lazarus in turn stands on mgr-nx-deko, sa2-nx,
banjo-nx, reNut, masseffect-nx, nfsmw-nx and many more; their licenses and the exact parts each contributed are in
**[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)** and **[UPSTREAM_SA2_NOTICES.md](UPSTREAM_SA2_NOTICES.md)**.

- **[SvR2007-NX](https://github.com/seaman-271/SvR2007-NX)** by seaman-271 and **[Mgrr-nx](https://github.com/Spawnn-7/Mgrr-nx)**
  by Spawnn-7: the designs behind the dynamic resolution governor and several shader optimisations.
- **[ReXGlue SDK](https://github.com/rexglue/rexglue-sdk)** by Tom Clay and contributors: the code generator and runtime;
  **[Xenia](https://xenia.jp)**: the Xbox 360 knowledge in the SDK.
- **[plume](https://github.com/renderbag/plume)**, **[deko3d](https://github.com/devkitPro/deko3d)** and
  **[uam](https://github.com/devkitPro/uam)** by fincs, **[XenosRecomp](https://github.com/hedge-dev/XenosRecomp)**,
  **[SPIRV-Cross](https://github.com/KhronosGroup/SPIRV-Cross)**, **[FSR 1](https://github.com/GPUOpen-Effects/FidelityFX-FSR)**
  (AMD) and **FXAA 3.11** (NVIDIA).
- **[libnx](https://github.com/switchbrew/libnx)**, **[devkitPro](https://devkitpro.org)**,
  **[Atmosphère](https://github.com/Atmosphere-NX/Atmosphere)** and
  **[Forwarder-Mod](https://github.com/Skywalker25/Forwarder-Mod)**.

## Legal

ME2-NX is an unofficial fan project, not affiliated with or endorsed by BioWare, Electronic Arts, Microsoft or Nintendo.
*Mass Effect* and *Mass Effect 2* are trademarks of EA International (Studio and Publishing) Ltd. No game files, code translated from the game,
converted shaders or built NROs are distributed here: you need your own legally obtained copy of the game and build
everything from it yourself. The port's own code is GPL-3.0 ([LICENSE](LICENSE)); the SDK is BSD-3-Clause, and the
third-party parts keep their licenses ([THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)).
