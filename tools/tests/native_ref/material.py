#!/usr/bin/env python3
"""The native material set-up (app/me2nx_src/me2nx_material.h) against the game's own, as the converter made it.

  python3 tools/tests/native_ref/material.py [--seconds 6]
"""
import argparse, hashlib, os, re, subprocess, sys, tempfile
from native_ref import HERE, ROOT, converted
FUNCTIONS = ('825DD2C0', '822EC168', '822C8CD8', '822C8B90', '822EA4D8', '827CC480', '82A82BE8', '82A82B10', '82A8AE30', '82A8D128', '82A8CF80', '82D55AA0')
# What the game's functions reach by address, or with things this test leaves out. material.cpp has the same calls.
CALLS = '''
static uint32_t rd(uint8_t* m, uint32_t a) { uint32_t v; memcpy(&v, m + a, 4); return __builtin_bswap32(v); }
static void wr(uint8_t* m, uint32_t a, uint32_t v) { v = __builtin_bswap32(v); memcpy(m + a, &v, 4); }
static void c0(PPCContext& c, uint8_t* m) { c.r3.u64 = rd(m, c.r3.u32 + 4); }
static void c1(PPCContext& c, uint8_t* m) { for (int i = 0; i < 4; ++i) wr(m, c.r5.u32 + 4 * i, rd(m, c.r3.u32 + 4 + 4 * i) ^ rd(m, c.r4.u32 + 4)); }
static void c2(PPCContext& c, uint8_t* m) { wr(m, c.r5.u32, rd(m, c.r3.u32 + 4)); }
static void c3(PPCContext& c, uint8_t* m) { c.r3.u64 = rd(m, c.r3.u32 + 4); }
namespace rex::runtime { PPCFunc* ResolveIndirectFunction(uint32_t a) { switch (a - 0x50000000u) { case 0: return c0; case 4: return c1; case 8: return c2; case 12: return c3; } printf("a call to %08X\\n", a); exit(1); } }
'''
# The game fills up the last vector of a value with as many zeros as it has bytes, not as many as are missing; what follows is
# left from the value before. No shader reads it. Zeros here, as in the native one.
CLEAR = '{ const uint32_t to = c.r3.u32; memset(m + to, c.r4.u32, to - 0x60000000u < 80 ? 0x60000050u - to : c.r5.u32); }'
SCENE = '{ if (!(rd(m, c.r3.u32) & 0xFFFF) && !(rd(m, c.r3.u32 + 8) >> 16)) return; wr(m, 0x40007000, rd(m, 0x40007000) + (c.r3.u32 ^ c.r4.u32)); }'


def main():
    ap = argparse.ArgumentParser(); ap.add_argument('--seconds', type=float, default=6); ap.add_argument('--image', default=os.path.join(ROOT, 'out/default_image.bin'))
    A = ap.parse_args()
    sdk = subprocess.run(['xcrun', '--show-sdk-path'], capture_output=True, text=True).stdout.strip() if sys.platform == 'darwin' else ''
    cxx = ['c++', *(['-isysroot', sdk, '-isystem', sdk + '/usr/include/c++/v1'] if sdk else []), '-O2', '-march=native']
    text = converted(FUNCTIONS)
    text = re.sub(r'\b(?:__imp__)?sub_([0-9A-F]{8})\(', r'__imp__sub_\1(', text)   # the game's own, also where a hook is
    text = re.sub(r'DECLARE_REX_FUNC\(__imp__sub_', 'DECLARE_REX_FUNC(sub_', text); text = re.sub(r'DEFINE_REX_FUNC\(__imp__sub_', 'DEFINE_REX_FUNC(sub_', text)
    other = sorted(set(re.findall(r'__imp__sub_([0-9A-F]{8})\(', text)) - set(FUNCTIONS))
    stubs = ''.join(f'extern "C" void __imp__sub_{a}(PPCContext& __restrict c, uint8_t* m) ' + (SCENE if a == '826A3A88' else CLEAR if a == '82D55A00' else f'{{ printf("sub_{a} is not in this test\\n"); exit(1); }}') + '\n' for a in other)
    text = text.replace('#include "sa2_pch.h"\n', '#include <cstdio>\n#include <cstdlib>\n#include <cstring>\n#include "sa2_pch.h"\n' + CALLS + stubs, 1)
    kept = os.path.join(ROOT, 'out/native_ref'); os.makedirs(kept, exist_ok=True)
    ref = os.path.join(kept, hashlib.sha256(text.encode()).hexdigest()[:16] + '.o')
    with tempfile.TemporaryDirectory() as t:
        src, exe = os.path.join(t, 'ref.cpp'), os.path.join(t, 'test'); open(src, 'w').write(text)
        inc = [f'-I{ROOT}/{p}' for p in ('app/generated/default', 'sdk/include', 'sdk/thirdparty/simde', 'sdk/thirdparty/fmt/include', 'sdk/thirdparty/spdlog/include')]
        jobs = [subprocess.Popen([*cxx, '-std=c++20', '-Wall', '-c', '-o', exe + '.o', os.path.join(HERE, 'material.cpp')])]
        if not os.path.exists(ref): jobs.append(subprocess.Popen([*cxx, '-std=c++2b', '-w', '-DREX_FLUSH_FLOW_OFF', '-DFMT_HEADER_ONLY', *inc, '-c', '-o', ref, src]))
        if any([j.wait() for j in jobs]): raise SystemExit('does not compile')
        subprocess.run([*cxx, '-o', exe, exe + '.o', ref], check=True)
        runs = [subprocess.Popen([exe, A.image, str(A.seconds), str(i)]) for i in range(4)]
        if any([r.wait() for r in runs]): raise SystemExit('NOT the same')


if __name__ == '__main__':
    main()
