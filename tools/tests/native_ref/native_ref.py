#!/usr/bin/env python3
"""The native sound loops against the game's own, as the converter made them.

  python3 tools/tests/native_ref/native_ref.py [--seconds 8]

Takes the functions out of app/generated (made from the user's own copy by the codegen), compiles them for this computer as
they are, and runs each beside its native version (app/me2nx_src/me2nx_sound.h, me2nx_reverb.h) on the same memory: many
blocks one after the other, so that a difference that grows shows too. Faster and stricter than native_cpu's interpreter.
"""
import argparse, glob, hashlib, os, re, subprocess, sys, tempfile
HERE = os.path.dirname(os.path.abspath(__file__)); ROOT = os.path.normpath(os.path.join(HERE, '../../..'))
FUNCTIONS = ('82E4A188', '82E4A510', '82E40AD0', '82E86220', '82E85600', '82E86A78', '82E7FF00')


def converted(functions=FUNCTIONS):
    left, body = set(functions), []
    for f in sorted(glob.glob(os.path.join(ROOT, 'app/generated/default/sa2_recomp.*.cpp'))):
        if not left: break
        s = open(f).read()
        for a in sorted(left):
            m = re.search(r'^(DEFINE_REX_FUNC\(sub_' + a + r'\) \{.*?^\})', s, re.M | re.S)
            if m: body.append(m[1]); left.discard(a)
    if left: raise SystemExit(f'not in app/generated: {left} (run the codegen first)')
    regs = ''.join(f' c->r{i}.u64 = r[{i}];' for i in range(1, 11)) + ''.join(f' c->f{i}.f64 = f[{i}];' for i in range(1, 9))
    return '#include "sa2_pch.h"\n' + ''.join(f'DECLARE_REX_FUNC(sub_{a});\n' for a in functions) + '\n'.join(body) + '''
extern "C" PPCContext* ref_new() { auto* c = new (std::align_val_t(64)) PPCContext(); c->fpscr.InitHost(); return c; }
extern "C" void ref_set(PPCContext* c, const uint64_t* r, const double* f) {''' + regs + ''' }
extern "C" uint64_t ref_r3(PPCContext* c) { return c->r3.u64; }
extern "C" void ref_run(uint32_t a, PPCContext* c, uint8_t* base) { switch (a) {''' + ''.join(
        f' case 0x{a}u: sub_{a}(*c, base); return;' for a in functions) + ' } __builtin_trap(); }\n'


def main():
    ap = argparse.ArgumentParser(); ap.add_argument('--seconds', type=float, default=8); ap.add_argument('--image', default=os.path.join(ROOT, 'out/default_image.bin'))
    A = ap.parse_args()
    sdk = subprocess.run(['xcrun', '--show-sdk-path'], capture_output=True, text=True).stdout.strip() if sys.platform == 'darwin' else ''
    cxx = ['c++', *(['-isysroot', sdk, '-isystem', sdk + '/usr/include/c++/v1'] if sdk else []), '-O2', '-march=native']
    text = converted(); kept = os.path.join(ROOT, 'out/native_ref'); os.makedirs(kept, exist_ok=True)
    ref = os.path.join(kept, hashlib.sha256(text.encode()).hexdigest()[:16] + '.o')   # compiled once for a codegen
    with tempfile.TemporaryDirectory() as t:
        src, exe = os.path.join(t, 'ref.cpp'), os.path.join(t, 'test'); open(src, 'w').write(text)
        inc = [f'-I{ROOT}/{p}' for p in ('app/generated/default', 'sdk/include', 'sdk/thirdparty/simde', 'sdk/thirdparty/fmt/include', 'sdk/thirdparty/spdlog/include')]
        jobs = [subprocess.Popen([*cxx, '-std=c++20', '-Wall', '-c', '-o', exe + '.o', os.path.join(HERE, 'native_ref.cpp')])]
        if not os.path.exists(ref): jobs.append(subprocess.Popen([*cxx, '-std=c++2b', '-w', '-DREX_FLUSH_FLOW_OFF', '-DFMT_HEADER_ONLY', *inc, '-c', '-o', ref, src]))
        if any([j.wait() for j in jobs]): raise SystemExit('does not compile')
        subprocess.run([*cxx, '-o', exe, exe + '.o', ref], check=True)
        runs = [subprocess.Popen([exe, A.image, str(A.seconds), str(i)]) for i in range(6)]
        if any([r.wait() for r in runs]): raise SystemExit('NOT the same')


if __name__ == '__main__':
    main()
