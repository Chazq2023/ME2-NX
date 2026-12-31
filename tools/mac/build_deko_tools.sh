#!/bin/bash
# DAO-NX: the host shader tools, built for macOS: SPIRV-Cross and uam (app/thirdparty/uam, with the patches Lazarus
# carries), which the Switch build compiles the renderer's own shaders with (gpu.cmake renut_host_shader), and
# XenosRecomp, which converts the game's. The macOS counterpart of tools/deko3d_build_tools.sh (Windows / MSYS2) and
# tools/win/build_deko_shader_tools.ps1.
#
#   bash tools/mac/build_deko_tools.sh
#
# Output (never committed): out/deko3d_tools/spirv-cross-build/spirv-cross, out/deko3d_tools/uam-build/uam,
# out/deko3d_tools/xenos-build/XenosRecomp/XenosRecomp.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
. "$ROOT/tools/mac/env.sh"
OUT="$ROOT/out/deko3d_tools"
TAG=vulkan-sdk-1.4.304.0
mkdir -p "$OUT"
HOST=(-G Ninja -DCMAKE_BUILD_TYPE=Release
      -DCMAKE_C_COMPILER="$ME2NX_LLVM/bin/clang" -DCMAKE_CXX_COMPILER="$ME2NX_LLVM/bin/clang++"
      -DCMAKE_OSX_SYSROOT="$ME2NX_MACOS_SDK" -DCMAKE_EXE_LINKER_FLAGS=-fuse-ld=lld)

if [ ! -d "$OUT/SPIRV-Cross-$TAG" ]; then
  git clone -q --depth 1 --branch "$TAG" https://github.com/KhronosGroup/SPIRV-Cross.git "$OUT/SPIRV-Cross-$TAG"
fi
cmake -S "$OUT/SPIRV-Cross-$TAG" -B "$OUT/spirv-cross-build" "${HOST[@]}" \
  -DSPIRV_CROSS_ENABLE_TESTS=OFF -DSPIRV_CROSS_SHARED=OFF -DSPIRV_CROSS_ENABLE_C_API=OFF > "$OUT/tools.log"
cmake --build "$OUT/spirv-cross-build" --target spirv-cross -j "${JOBS:-8}" >> "$OUT/tools.log"

cmake -S "$ROOT/app/thirdparty/uam" -B "$OUT/uam-build" "${HOST[@]}" >> "$OUT/tools.log"
cmake --build "$OUT/uam-build" --target uam_tool -j "${JOBS:-8}" >> "$OUT/tools.log"

# XenosRecomp, Renut's flavour (app/thirdparty/reblue-XenosRecomp, as tools/win/build_deko_shader_tools.ps1 builds it):
# the game's Xbox 360 shaders -> SPIR-V and the renderer's shader table (tools/mac/build_shaders.sh). DXIL is
# Windows-only; the SPIR-V comes from the macOS build of DXC in its thirdparty/dxc-bin.
cmake -S "$ROOT/app/thirdparty/reblue-XenosRecomp" -B "$OUT/xenos-build" "${HOST[@]}" \
  -DXENOS_RECOMP_RENUT=ON -DXENOS_RECOMP_DXIL=OFF \
  -DZSTD_BUILD_PROGRAMS=OFF -DZSTD_BUILD_TESTS=OFF -DZSTD_BUILD_SHARED=OFF >> "$OUT/tools.log"
cmake --build "$OUT/xenos-build" --target XenosRecomp -j "${JOBS:-8}" >> "$OUT/tools.log"

ls -la "$OUT/spirv-cross-build/spirv-cross" "$OUT/uam-build/uam" "$OUT/xenos-build/XenosRecomp/XenosRecomp"
"$OUT/uam-build/uam" --version || true
