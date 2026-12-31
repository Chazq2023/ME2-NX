#!/bin/bash
# ME1-NX (2026-12-30): what is running now, a line each that renews itself every 3 seconds. Only reads.
#
#   bash tools/mac/progress.sh          (Ctrl-C ends the view, not the build)
#
# Shows the code generator's build (tools/mac/build_rexglue.sh), the translation (tools/mac/codegen.sh), the shader build (tools/mac/build_shaders.sh), the NRO build (tools/mac/build_switch.sh) or an upload to the
# console (tools/me2nx_upload.py).
cd "$(dirname "$0")/../.." || exit 1
W=out/shaders
count() { find "$1" -name "$2" 2>/dev/null | wc -l | tr -d ' '; }
bar() {  # done, total
  [ "${2:-0}" -gt 0 ] 2>/dev/null || return
  local p=$(( $1 * 100 / $2 )) f
  f=$(( p / 5 ))
  printf '[%s%s] %3d%%  %s of %s' "$(printf '%*s' "$f" '' | tr ' ' '#')" "$(printf '%*s' $((20 - f)) '' | tr ' ' '.')" "$p" "$1" "$2"
}
since() {  # how long the package step that runs now has been running
  local t b
  t=$(grep -oE '^\[[0-9:]+\] package step' "$W/package.log" 2>/dev/null | tail -1 | tr -d '[]' | cut -d' ' -f1)
  b=$(date -j -f %H:%M:%S "$t" +%s 2>/dev/null) && printf '  %d min so far' $(( ($(date +%s) - b) / 60 ))
}
last_of() { grep -oE '[0-9]+/[0-9]+' "$1" 2>/dev/null | tail -1; }
shaders() {
  local total s p n
  total=$(count "$W/containers" '*.bin')
  s=$(grep -oE 'step [0-9] of 5' "$W/build.log" 2>/dev/null | tail -1 | cut -c6)
  case "$s" in
    1) echo "shaders 1/5, to SPIR-V   $(bar "$(count "$W/xenos/spirv" '*.spv')" "$total")" ;;
    2) n=$(last_of "$W/deko.log"); echo "shaders 2/5, to GLSL     $(bar "${n%/*}" "${n#*/}")" ;;
    3|4) echo "shaders $s/5, a few seconds" ;;
    5) p=$(grep -oE 'package step [0-9] of 5' "$W/package.log" 2>/dev/null | tail -1 | cut -c14)
       case "$p" in
         1) n=$(last_of "$W/package.log"); echo "shaders 5/5, part 1 of 5, optimising         $(bar "${n%/*}" "${n#*/}")$(since)" ;;
         2) echo "shaders 5/5, part 2 of 5, compiling          $(bar "$(count "$W/deko/glsl_opt_dksh" '*.dksh')" "$total")" ;;
         3) echo "shaders 5/5, part 3 of 5, packing$(since)" ;;
         4) n=$(last_of "$W/variants.log"); echo "shaders 5/5, part 4 of 5, compiling variants $(bar "${n%/*}" "${n#*/}")" ;;
         *) echo "shaders 5/5, part ${p:-1} of 5" ;;
       esac ;;
    *) echo "shaders: starting" ;;
  esac
}
running() { pgrep -f "[${1:0:1}]${1:1}" > /dev/null; }  # [t]ools/...: not another view's own pgrep
shown=0
while :; do
  lines=()
  if running tools/mac/build_rexglue.sh; then
    n=$(grep -oE '^\[[0-9]+/[0-9]+\]' out/rexglue_build.log 2>/dev/null | tail -1 | tr -d '[]')
    lines+=("code generator  $(bar "${n%/*}" "${n#*/}")")
  fi
  if running tools/mac/codegen.sh; then
    if running tools/post_codegen.py; then lines+=("translation 2/2, optimising: $(tail -1 out/post_codegen.log 2>/dev/null)")
    else lines+=("translation 1/2, $(grep -E '^ +(phase|start|done|write)' out/codegen.log 2>/dev/null | tail -1 | sed 's/^ *//'), $(ls app/generated/default 2>/dev/null | wc -l | tr -d ' ') files"); fi
  fi
  { running tools/mac/build_shaders.sh || running tools/mac/package_shaders.sh; } && lines+=("$(shaders)")
  if running tools/mac/build_switch.sh; then
    # The newest build's log: the test build's (out/nx-dev) or the release build's (out/nx), whose last step, the
    # link-time optimisation, takes minutes without a line.
    n=$(grep -oE '^\[[0-9]+/[0-9]+\]' "$(ls -t out/nx*-build.log 2>/dev/null | head -1)" 2>/dev/null | tail -1 | tr -d '[]')
    lines+=("NRO  $(bar "${n%/*}" "${n#*/}")")
  fi
  running tools/me2nx_upload.py && lines+=("copy to the Switch  $(tail -1 out/upload.log 2>/dev/null)")
  if [ ${#lines[@]} = 0 ]; then
    lines+=("nothing is running now")
    [ -f out/upload.log ] && lines+=("last copy: $(tail -1 out/upload.log)")
  fi
  [ "$shown" -gt 0 ] && printf '\033[%dA' "$shown"
  printf '\033[J'
  for l in "${lines[@]}"; do printf '%s  %s\n' "$(date +%H:%M:%S)" "$(printf '%s' "$l" | cut -c1-110)"; done
  shown=${#lines[@]}
  [ "${ONCE:-0}" = 1 ] && exit 0
  sleep 3
done
