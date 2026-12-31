# DAO2-NX: the macOS (Intel) host toolchain. Source it: `. tools/mac/env.sh`
#
# Why these choices:
#  - cmake and ninja come from Python wheels: Homebrew has no Intel bottles on this macOS ("Tier 3").
#  - LLVM 19.1.7 (the last official macOS-X64 release) compiles: Apple clang 16's libc++ lacks std::atomic_ref.
#  - lld links: Apple's ld loads LLVM's libLTO, which pulls in LLVM's libc++ and aborts.
#  - The SYSTEM libc++ (/usr/lib/libc++.1.dylib) is linked: LLVM 19's own libc++ crashes in its iostream initialiser
#    on this machine, even for a one-line hello world, both statically and as a dylib.

#
# The toolchain folder (README, "Building"): ME1_TOOLCHAIN, by default a folder called toolchain next to the repository
# (<parent>/DAO2-NX and <parent>/toolchain), holding venv/ (cmake, ninja, xxhash) and LLVM-19.1.7-macOS-X64/.
# The macOS SDK: ME1_MACOS_SDK, by default 15.2 when the Command Line Tools have it (the tested one), else the
# current one (xcrun --show-sdk-path).
_me1_root=$(cd "$(dirname "${BASH_SOURCE[0]:-$0}")/../.." && pwd)
ME1_TOOLCHAIN=${ME1_TOOLCHAIN:-$(cd "$_me1_root/.." && pwd)/toolchain}
export ME1_LLVM=${ME1_LLVM:-$ME1_TOOLCHAIN/LLVM-19.1.7-macOS-X64}
if [ -z "${ME1_MACOS_SDK:-}" ]; then
  if [ -d /Library/Developer/CommandLineTools/SDKs/MacOSX15.2.sdk ]; then
    ME1_MACOS_SDK=/Library/Developer/CommandLineTools/SDKs/MacOSX15.2.sdk
  else
    ME1_MACOS_SDK=$(xcrun --show-sdk-path 2>/dev/null || true)
  fi
fi
export ME1_MACOS_SDK
unset _me1_root
export PATH="$ME1_TOOLCHAIN/venv/bin:$PATH"
export DEVKITPRO=${DEVKITPRO:-/opt/devkitpro}

for tool in "$ME1_LLVM/bin/clang++" "$ME1_TOOLCHAIN/venv/bin/cmake" "$ME1_TOOLCHAIN/venv/bin/ninja"; do
  [ -x "$tool" ] || echo "me1 env: missing $tool (README, \"Building\", step 0)" >&2
done
