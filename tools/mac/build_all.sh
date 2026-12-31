#!/bin/bash
# ME1-NX: everything from your own game files to a folder you copy onto the SD card, in one command (macOS).
#
#   bash tools/mac/build_all.sh --disc "Mass Effect.iso" [--dlc dlc]
#   bash tools/mac/build_all.sh --captured "/Volumes/<SD>/switch/me2-nx"     once, after the first start on the Switch
#
#   --disc PATH   your Xbox 360 disc image (.iso) of Mass Effect (media ID 38575660); there is no title update to add
#   --dlc PATH    optional: the folder of your downloaded DLC packages
#   --captured PATH   the port's folder on the SD card after a first start: the shaders the game made itself while it ran
#                 (its movies', menus' and text's; no disc has them) are added to the build
#   --jobs N      parallel compiles (default 6; each needs 1-2 GB of RAM)
#   --fresh       redo the code generation and the shaders even when their output is already there
#   --any-media   go on with a disc whose media ID is not the tested one (it will most likely not work)
#   --dry-run     only say what would be done
#
# The toolchain (README, "Building", step 0) must be installed first. Every step that already has its output is
# skipped, so the script can be run again after an interruption or a `git pull`: the NRO is always brought up to date
# (only what changed is compiled again). The first run takes a few hours: Mass Effect has 30,000 shaders.
#
# Output: out/release_sd/, the layout of the SD card's root (switch/me2-nx/: me2.nro, the shader files, game_root/
# and, with --dlc, me2/ with the DLC). On APFS its files are clones of the build's: no extra space.
# Nothing in it may be shared: it is made from your game.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
cd "$ROOT"

DISC="" DLC="" CAPTURED="" JOBS_ARG=6 FRESH=0 ANY_MEDIA=0 DRY=0
TESTED_MEDIA=38575660
usage() { sed -n '2,22p' "$0" | sed 's/^# \{0,1\}//'; exit "${1:-0}"; }
while [ $# -gt 0 ]; do
  case "$1" in
    --disc) DISC=${2:-}; shift 2 ;;
    --dlc) DLC=${2:-}; shift 2 ;;
    --captured) CAPTURED=${2:-}; shift 2 ;;
    --jobs) JOBS_ARG=${2:-6}; shift 2 ;;
    --fresh) FRESH=1; shift ;;
    --any-media) ANY_MEDIA=1; shift ;;
    --dry-run) DRY=1; shift ;;
    -h|--help) usage 0 ;;
    *) echo "unknown option: $1"; usage 1 ;;
  esac
done

START=$(date +%s)
step() { echo; echo "[$(date +%H:%M:%S)] == $* =="; }
skip() { echo "   already done: $*"; }
run() {  # run <description> <command...>: the command, or only its description with --dry-run
  local what=$1; shift
  if [ "$DRY" = 1 ]; then echo "   would run: $what"; else echo "   $what"; "$@"; fi
}
die() { echo; echo "STOPPED: $*"; exit 1; }

# --- 0. Checks -------------------------------------------------------------------------------------------------
step "0/9 checking the toolchain and your files"
. tools/mac/env.sh
missing=""
[ -x "$ME2NX_LLVM/bin/clang++" ] || missing="$missing LLVM-19.1.7 ($ME2NX_LLVM)"
command -v cmake > /dev/null || missing="$missing cmake"
command -v ninja > /dev/null || missing="$missing ninja"
python3 -c 'import xxhash' 2> /dev/null || missing="$missing xxhash(python)"
command -v zstd > /dev/null || missing="$missing zstd"
command -v git > /dev/null || missing="$missing git"
[ -x "$DEVKITPRO/devkitA64/bin/aarch64-none-elf-gcc" ] || missing="$missing devkitPro($DEVKITPRO)"
[ -z "$missing" ] || die "missing:$missing. See the README, \"Building\", step 0."
echo "   toolchain: OK ($ME2NX_TOOLCHAIN)"

have_game() { [ -f assets/game_root/Layer0/MEInit/Engine.xxx ] && [ -f assets/game_root/default.xex ]; }
if ! have_game; then
  [ -n "$DISC" ] || die "no game in assets/game_root yet: give --disc <your .iso>"
  [ -f "$DISC" ] || die "--disc: $DISC not found"
fi
if [ -n "$DLC" ] && [ ! -e "$DLC" ]; then die "--dlc: $DLC not found"; fi
if [ -n "$CAPTURED" ]; then
  [ "$(basename "$CAPTURED")" = shader_capture ] && CAPTURED=$(dirname "$CAPTURED")
  ls "$CAPTURED"/shader_capture/[pv]s_*.bin > /dev/null 2>&1 ||
    die "--captured: no shaders in $CAPTURED/shader_capture (start the game on the Switch once, up to its main menu)"
fi
free_gb=$(df -g . | awk 'NR==2 {print $4}')
echo "   free disk space: ${free_gb} GB"
[ "$free_gb" -ge 25 ] || echo "   WARNING: less than 25 GB free; the build may run out of space"

# --- 1. Libraries ----------------------------------------------------------------------------------------------
step "1/9 third-party libraries"
if [ -f sdk/thirdparty/fmt/CMakeLists.txt ]; then skip "SDK libraries"
else run "fetching the SDK's libraries (ReXGlue v0.10.0)" python3 tools/fetch_thirdparty.py; fi
if [ -d app/thirdparty/plume/contrib/Vulkan-Headers ] && [ -d app/thirdparty/reblue-XenosRecomp/thirdparty/dxc-bin ]; then
  skip "renderer libraries"
else run "fetching the renderer's libraries" python3 tools/fetch_app_thirdparty.py; fi

# --- 2. Your game ----------------------------------------------------------------------------------------------
step "2/9 your game (assets/game_root)"
media_of() { python3 tools/extract_iso.py "$1" --info 2> /dev/null | awk -F': *' '/Media ID/ {print $2; exit}'; }
if have_game; then
  skip "assets/game_root holds the disc"
elif [ "$DRY" = 1 ]; then
  echo "   would extract $DISC into assets/game_root"
else
  mkdir -p assets/game_root out
  python3 tools/extract_iso.py "$DISC" --xex-only > out/extract_probe.log 2>&1 ||
    { cat out/extract_probe.log; die "the disc image could not be read"; }
  MEDIA=$(media_of assets/game_root/default.xex)
  echo "   disc media ID: ${MEDIA:-unknown}"
  if [ "$MEDIA" != "$TESTED_MEDIA" ] && [ "$ANY_MEDIA" = 0 ]; then
    die "this disc's media ID is ${MEDIA:-unknown}; the port is built for $TESTED_MEDIA (README, \"Supported editions\"). --any-media goes on anyway."
  fi
  run "extracting the disc (6 GB)" python3 tools/extract_iso.py "$DISC"
  have_game || die "assets/game_root is incomplete after the extraction"
fi

# --- 3. Code generator ---------------------------------------------------------------------------------------------
step "3/9 the ReXGlue code generator"
if [ -x sdk/out/mac-amd64/Release/rexglue ] && [ "$FRESH" = 0 ]; then skip "rexglue"
else run "building rexglue" bash tools/mac/build_rexglue.sh; fi

# --- 4. The game's code as C++ ---------------------------------------------------------------------------------
step "4/9 translating the game's program to C++ (~15 min)"
if [ -f app/generated/default/codegen.build.stamp ] && [ "$FRESH" = 0 ] &&
   [ app/generated/default/codegen.build.stamp -nt assets/game_root/default.xex ]; then
  skip "app/generated"
  # Which calls go through this port's own code, and what is fetched ahead, is written into the translated code: brought
  # up to date after a `git pull` (seconds; only files that differ are written, and a recorded profile still fits).
  update_generated() { python3 tools/direct_calls.py --redo && python3 tools/fetch_ahead.py; }
  run "its links to this version's code" update_generated
else run "codegen (log: out/codegen.log, out/post_codegen.log)" bash tools/mac/codegen.sh; fi

# --- 5. DLC ----------------------------------------------------------------------------------------------------------
step "5/9 the DLC"
if [ -z "$DLC" ]; then
  if [ -d out/dlc_sd/switch/me2-nx/me2/0000000000000000 ]; then skip "out/dlc_sd (from an earlier run)"
  else echo "   skipped (no --dlc)"; fi
else
  run "preparing the DLC packages (log: out/dlc_store.log)" sh -c 'python3 -u tools/me2nx_dlc_store.py "$1" --keep-loose > out/dlc_store.log 2>&1 || { tail -20 out/dlc_store.log; exit 1; }; tail -1 out/dlc_store.log' _ "$DLC"
fi

# --- 6. Shaders ----------------------------------------------------------------------------------------------------
step "6/9 the game's shaders (hours the first time: 30,000)"
DLC_LOOSE=out/dlc_sd/switch/me2-nx/me2.loose
dlc_args=(); if [ -d "$DLC_LOOSE" ]; then dlc_args=(--dlc "$DLC_LOOSE"); fi
if [ -f out/shaders/dump/index.tsv ] && [ "$FRESH" = 0 ] && [ -z "$DLC" ]; then skip "out/shaders/dump"
else run "extracting the shaders from the game's packages" python3 tools/me2nx_extract_shaders.py ${dlc_args[@]+"${dlc_args[@]}"}; fi
if [ -x out/deko3d_tools/uam-build/uam ] && [ -x out/deko3d_tools/xenos-build/XenosRecomp/XenosRecomp ] &&
   [ -x out/deko3d_tools/spirv-cross-build/spirv-cross ] && [ "$FRESH" = 0 ]; then
  skip "shader tools"
else run "building XenosRecomp, SPIRV-Cross and uam" bash tools/mac/build_deko_tools.sh; fi
REL=app/out/renut_switch_release
if [ -f "$REL/shader_cache_switch.cpp" ] && [ -f "$REL/deko3d_shaders_all.bin" ] && [ "$FRESH" = 0 ]; then
  skip "converted shaders ($REL)"
else run "converting and precompiling (log: out/shaders/build.log)" bash tools/mac/build_shaders.sh; fi
add_captured() {
  mkdir -p out/shaders/capture out/shaders/pipeline_lists
  cp -X "$CAPTURED"/shader_capture/[pv]s_*.bin out/shaders/capture/
  [ ! -f "$CAPTURED/pipeline_list.bin" ] || cp -X "$CAPTURED/pipeline_list.bin" out/shaders/pipeline_lists/console.bin
  bash tools/mac/add_shaders.sh
}
if [ -n "$CAPTURED" ]; then run "adding the shaders captured on the console (log: out/shaders/add.log)" add_captured; fi

# --- 7. The NRO ----------------------------------------------------------------------------------------------------
step "7/9 the NRO (first time 20-30 min, then less)"
# A profile recorded on the console (README, step 8) is used when there is one: a third less work for the game's thread.
PGO_ARG=""; if ls out/pgo/profile/*.gcda > /dev/null 2>&1; then PGO_ARG=use; echo "   with the profile in out/pgo/profile"; fi
run "DEV=0 build_switch.sh (log: out/nx-build.log)" env DEV=0 PGO="$PGO_ARG" JOBS="$JOBS_ARG" bash tools/mac/build_switch.sh
[ "$DRY" = 1 ] || [ -f out/sd/switch/me2-nx/me2.nro ] || die "no out/sd/switch/me2-nx/me2.nro after the build"

# --- 8. The SD card folder -----------------------------------------------------------------------------------------
step "8/9 out/release_sd (the SD card's layout)"
SD=out/release_sd/switch/me2-nx
# clone <from> <to>: an APFS clone (no extra space), else a plain copy. -p keeps the files' times, so that
# `rsync -t` skips what is already on the card.
clone() {
  cp -cpR "$1" "$2" 2> /dev/null || cp -pR "$1" "$2"
}
if [ "$DRY" = 1 ]; then
  echo "   would assemble $SD: me2.nro, deko3d_glsl.bin, deko3d_shaders.bin, game_root/, me2/ (DLC)"
else
  rm -rf out/release_sd
  mkdir -p "$SD"
  for f in me2.nro deko3d_glsl.bin deko3d_shaders.bin; do
    [ -f "out/sd/switch/me2-nx/$f" ] || die "out/sd/switch/me2-nx/$f is missing"
    clone "out/sd/switch/me2-nx/$f" "$SD/$f"
  done
  clone assets/game_root "$SD/game_root"
  rm -rf "$SD/game_root/\$SystemUpdate"
  if [ -d out/dlc_sd/switch/me2-nx/me2/0000000000000000 ]; then
    mkdir -p "$SD/me2"
    clone out/dlc_sd/switch/me2-nx/me2/0000000000000000 "$SD/me2/0000000000000000"
  fi
  echo "   $(du -sh out/release_sd | cut -f1) in $SD"
fi

# --- 9. Done -------------------------------------------------------------------------------------------------------
step "9/9 done in $(( ($(date +%s) - START) / 60 )) min"
cat <<EOF
   Copy it onto the SD card (replace <SD> with the card's name in /Volumes), adding to what is already there:

     rsync -rt --modify-window=2 --exclude '._*' out/release_sd/ "/Volumes/<SD>/"
     dot_clean -m "/Volumes/<SD>/switch/me2-nx"

   Then: the forwarder and the clock profile from the release (README, "Installing on the Switch").
   Never share these files: they are made from your game.
EOF
