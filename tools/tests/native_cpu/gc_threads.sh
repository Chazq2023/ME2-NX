#!/bin/bash
# The garbage collection's threads on a large heap, plain and with ThreadSanitizer (gc_threads.cpp).
set -e
cd "$(dirname "$0")"
out=$(mktemp -d); trap 'rm -rf "$out"' EXIT
flags="-std=c++20 -pthread"
if [ "$(uname)" = Darwin ]; then sdk=$(xcrun --show-sdk-path); flags="$flags -isysroot $sdk -isystem $sdk/usr/include/c++/v1"; fi
c++ $flags -O2 -o "$out/plain" gc_threads.cpp & c++ $flags -O1 -g -fsanitize=thread -o "$out/tsan" gc_threads.cpp; wait
"$out/plain" 65000 "${1:-300}"
"$out/tsan" 20000 "${2:-40}"
