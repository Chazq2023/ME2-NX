#!/usr/bin/env python3
"""DA2-NX (2026-12-29, run 4): do two versions of the pixel shaders give the same colours?

    python3 tools/ps_same_result_check.py out/shaders/deko/glsl_opt <other folder> [--count 400] [--jobs 10]
    python3 tools/ps_same_result_check.py out/shaders/deko/glsl_opt --passes powclamp
    python3 tools/ps_same_result_check.py out/shaders/deko/glsl_opt --self-test

For a pass of tools/deko3d_glsl_opt.py: each ps_<hash>.glsl of both folders (or the first one and what --passes makes of
it) is written as C++ (clang's vector types have GLSL's swizzles), compiled for this computer and run with the same
random inputs, uniforms and textures, in 32-bit floats and with the GPU's rule for a NaN in min and max (the other
operand). The shader's own literal constants have their real values. The inputs hold many exact zeros and ones, small
and large values: the cases a clamp is there for. Reported: outputs that are the same to the bit; that differ but are
stored the same in an 8-bit target (a NaN is stored as 0); and that differ there. Shaders whose text is the same are not
run. Reads the shaders only; no game data in the output but hashes.
"""
import argparse
import concurrent.futures
import glob
import os
import re
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import deko3d_glsl_opt as opt  # noqa: E402

PRELUDE = r'''
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef unsigned int uint;
typedef float vec2 __attribute__((ext_vector_type(2))); typedef float vec3 __attribute__((ext_vector_type(3)));
typedef float vec4 __attribute__((ext_vector_type(4)));
typedef int ivec2 __attribute__((ext_vector_type(2))); typedef int ivec3 __attribute__((ext_vector_type(3)));
typedef int ivec4 __attribute__((ext_vector_type(4)));
typedef uint uvec2 __attribute__((ext_vector_type(2))); typedef uint uvec3 __attribute__((ext_vector_type(3)));
typedef uint uvec4 __attribute__((ext_vector_type(4)));
typedef ivec2 bvec2; typedef ivec3 bvec3; typedef ivec4 bvec4;
struct Args { double v[20]; int n = 0; };
static inline void put(Args &a, float x) { a.v[a.n++] = x; }
static inline void put(Args &a, int x) { a.v[a.n++] = x; }
static inline void put(Args &a, uint x) { a.v[a.n++] = x; }
static inline void put(Args &a, bool x) { a.v[a.n++] = x; }
#define PUT(T, N) static inline void put(Args &a, T x) { for (int i = 0; i < N; ++i) a.v[a.n++] = x[i]; }
PUT(vec2, 2) PUT(vec3, 3) PUT(vec4, 4) PUT(ivec2, 2) PUT(ivec3, 3) PUT(ivec4, 4) PUT(uvec2, 2) PUT(uvec3, 3) PUT(uvec4, 4)
template <class V, class E, int N, class... A> static inline V make(A... a) {
  Args s; (put(s, a), ...); V r;
  for (int i = 0; i < N; ++i) r[i] = (E)s.v[s.n == 1 ? 0 : i];
  return r;
}
#define MAKE(F, V, E, N) template <class... A> static inline V F(A... a) { return make<V, E, N>(a...); }
MAKE(mk_vec2, vec2, float, 2) MAKE(mk_vec3, vec3, float, 3) MAKE(mk_vec4, vec4, float, 4)
MAKE(mk_ivec2, ivec2, int, 2) MAKE(mk_ivec3, ivec3, int, 3) MAKE(mk_ivec4, ivec4, int, 4)
MAKE(mk_uvec2, uvec2, uint, 2) MAKE(mk_uvec3, uvec3, uint, 3) MAKE(mk_uvec4, uvec4, uint, 4)
MAKE(mk_bvec2, ivec2, int, 2) MAKE(mk_bvec3, ivec3, int, 3) MAKE(mk_bvec4, ivec4, int, 4)
template <class T> static inline float mk_float(T x) { return (float)x; }
template <class T> static inline int mk_int(T x) { return (int)x; }
template <class T> static inline uint mk_uint(T x) { return (uint)x; }
static inline float uintBitsToFloat(uint x) { float f; memcpy(&f, &x, 4); return f; }
static inline vec2 uintBitsToFloat(uvec2 x) { return (vec2)x; }
static inline vec3 uintBitsToFloat(uvec3 x) { return (vec3)x; }
static inline vec4 uintBitsToFloat(uvec4 x) { return (vec4)x; }
static inline uint floatBitsToUint(float x) { uint f; memcpy(&f, &x, 4); return f; }
static inline float g_rsq(float x) { return 1.0f / sqrtf(x); }
static inline float g_fract(float x) { return x - floorf(x); }
#define ONE(NAME, CALL) static inline float NAME(float x) { return CALL(x); } \
  static inline vec2 NAME(vec2 x) { return vec2{CALL(x[0]), CALL(x[1])}; } \
  static inline vec3 NAME(vec3 x) { return vec3{CALL(x[0]), CALL(x[1]), CALL(x[2])}; } \
  static inline vec4 NAME(vec4 x) { return vec4{CALL(x[0]), CALL(x[1]), CALL(x[2]), CALL(x[3])}; }
ONE(G_log2, log2f) ONE(G_exp2, exp2f) ONE(G_sqrt, sqrtf) ONE(G_inversesqrt, g_rsq) ONE(G_abs, fabsf) ONE(G_floor, floorf)
ONE(G_fract, g_fract) ONE(G_sin, sinf) ONE(G_cos, cosf) ONE(G_roundEven, rintf) ONE(G_trunc, truncf) ONE(G_ceil, ceilf)
#define TWO(NAME, CALL) static inline float NAME(float x, float y) { return CALL(x, y); } \
  static inline vec2 NAME(vec2 x, vec2 y) { return vec2{CALL(x[0], y[0]), CALL(x[1], y[1])}; } \
  static inline vec3 NAME(vec3 x, vec3 y) { return vec3{CALL(x[0], y[0]), CALL(x[1], y[1]), CALL(x[2], y[2])}; } \
  static inline vec4 NAME(vec4 x, vec4 y) { return vec4{CALL(x[0], y[0]), CALL(x[1], y[1]), CALL(x[2], y[2]), CALL(x[3], y[3])}; } \
  static inline vec2 NAME(vec2 x, float y) { return NAME(x, vec2{y, y}); } \
  static inline vec3 NAME(vec3 x, float y) { return NAME(x, vec3{y, y, y}); } \
  static inline vec4 NAME(vec4 x, float y) { return NAME(x, vec4{y, y, y, y}); }
TWO(G_max, fmaxf) TWO(G_min, fminf)
template <class T, class U> static inline T G_clamp(T x, U a, U b) { return G_min(G_max(x, a), b); }
static inline float G_dot(vec2 a, vec2 b) { return a.x * b.x + a.y * b.y; }
static inline float G_dot(vec3 a, vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static inline float G_dot(vec4 a, vec4 b) { return a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w; }
#define CMP(NAME, OP) template <class T> static inline auto NAME(T a, T b) { return (a OP b) & 1; }
CMP(greaterThan, >) CMP(greaterThanEqual, >=) CMP(lessThan, <) CMP(lessThanEqual, <=) CMP(equal, ==) CMP(notEqual, !=)
static inline bool any(ivec2 b) { return b[0] || b[1]; } static inline bool any(ivec3 b) { return b[0] || b[1] || b[2]; }
static inline bool any(ivec4 b) { return b[0] || b[1] || b[2] || b[3]; }
static inline bool all(ivec2 b) { return b[0] && b[1]; } static inline bool all(ivec3 b) { return b[0] && b[1] && b[2]; }
static inline bool all(ivec4 b) { return b[0] && b[1] && b[2] && b[3]; }
static inline bool G_isnan(float x) { return x != x; }
template <class T> static inline auto G_isnan(T x) { return (x != x) & 1; }
#define MIXV(V, B, N) static inline V G_mix(V a, V b, B c) { V r; for (int i = 0; i < N; ++i) r[i] = c[i] ? b[i] : a[i]; return r; } \
  static inline V G_mix(V a, V b, V c) { return a * (1.0f - c) + b * c; } static inline V G_mix(V a, V b, float c) { return a * (1.0f - c) + b * c; }
MIXV(vec2, ivec2, 2) MIXV(vec3, ivec3, 3) MIXV(vec4, ivec4, 4)
static inline float G_mix(float a, float b, bool c) { return c ? b : a; }
static inline float G_mix(float a, float b, float c) { return a * (1.0f - c) + b * c; }
template <class T> static inline T dk_sel(bool c, T a, T b) { return c ? a : b; }
static inline bool dk_alpha_pass(uint f, float a, float r) {
  uint m = a < r ? 1u : a > r ? 4u : a == r ? 2u : 5u;
  return m == 5u ? (f & 5u) == 5u : (f & m) != 0u;
}
struct Sampler { int unit; };
static uint g_seed;
static bool g_plain;
static inline uint stir(uint h) { h ^= h >> 16; h *= 0x7feb352du; h ^= h >> 15; h *= 0x846ca68bu; return h ^ (h >> 16); }
template <class T> static inline vec4 fetch(int unit, T at) {  // a texel of the coordinates' own: 8 bits, many 0 and 255
  Args s; put(s, at); uint h = stir(g_seed * 31u + unit);
  for (int i = 0; i < s.n; ++i) h = stir(h ^ floatBitsToUint((float)s.v[i]) * 0x9E3779B9u);
  vec4 r;
  for (int i = 0; i < 4; ++i) { h = stir(h + i + 1); uint k = h & 1023u; r[i] = k < (g_plain ? 30 : 90) ? 0.0f : k < (g_plain ? 60 : 180) ? 1.0f : (float)((h >> 10) & 255u) / 255.0f; }
  return r;
}
template <class T> static inline vec4 texture(Sampler s, T at) { return fetch(s.unit, at); }
template <class T> static inline vec4 textureLod(Sampler s, T at, float lod) { return fetch(s.unit * 64 + 7, at) + 0.0f * (lod == lod ? 0.0f : 1.0f); }
static inline ivec3 dk_txq_check(ivec3 a, ivec3) { return a; } static inline ivec2 dk_txq_check(ivec2 a, ivec2) { return a; }
struct Size { operator ivec2() const { return ivec2{64, 64}; } operator ivec3() const { return ivec3{64, 64, 8}; } };
static inline Size textureSize(Sampler, int) { return Size(); }
struct FBlock { vec4 v[256]; }; struct UBlock { uvec4 v[256]; };
static FBlock g_UboPixel; static UBlock g_UboShared, g_UboTexSize;
static bool g_dkTxqBad = false;
static vec4 gl_FragCoord; static bool gl_FrontFacing, g_killed; static float gl_FragDepth;
static float rnd() { g_seed = g_seed * 1664525u + 1013904223u; return (float)(stir(g_seed) >> 8) / 16777216.0f; }
static float value() {
  float k = rnd(), x = rnd() * 2.0f - 1.0f;
  if (g_plain)  // most runs: values that leave the colours between black and white
    return k < 0.04f ? 0.0f : k < 0.10f ? 1.0f : k < 0.75f ? fabsf(x) : k < 0.90f ? x : 1.0f + fabsf(x) * 3.0f;
  return k < 0.10f ? 0.0f : k < 0.18f ? 1.0f : k < 0.70f ? x : k < 0.85f ? fabsf(x) : k < 0.92f ? x * 1e-4f : k < 0.97f ? x * 40.0f : x * 3000.0f;
}
static vec4 value4() { vec4 r; for (int i = 0; i < 4; ++i) r[i] = value(); return r; }
static int stored(float x) { return x != x || x <= 0.0f ? 0 : x >= 1.0f ? 255 : (int)rintf(x * 255.0f); }
'''
TYPES = 'vec2|vec3|vec4|ivec2|ivec3|ivec4|uvec2|uvec3|uvec4|bvec2|bvec3|bvec4|float|int|uint'
MATHS = 'log2|exp2|sqrt|inversesqrt|abs|floor|fract|sin|cos|roundEven|trunc|ceil|max|min|clamp|dot|mix|isnan'


def cpp_text(s):
    for m in reversed(list(re.finditer(r'\b\w+\[\d*\]\(', s))):  # an array's constructor
        end = opt.matching(s, m.end() - 1, '(', ')')
        s = s[:m.start()] + '{' + s[m.end():end] + '}' + s[end + 1:]
    s = re.sub(r'\b(%s)\(' % TYPES, r'mk_\1(', s)
    s = re.sub(r'\b(%s)\(' % MATHS, r'G_\1(', s)
    s = re.sub(r'(?<![\w.])(\d+\.\d*(?:e[-+]?\d+)?)(?![\w.])', r'\1f', s)
    return re.sub(r'\bdiscard;', '{ g_killed = true; return; }', s)


def globals_of(text, defines):
    """(what both versions share: the inputs and samplers; each version's own constants, macros and outputs)"""
    head = text[:opt.main_span(text)[0]]
    head = head[:head.rfind('void main')]
    shared, own = [], [f'#undef SPIRV_CROSS_CONSTANT_ID_{k}\n#define SPIRV_CROSS_CONSTANT_ID_{k} {v}u' for k, v in defines.items()]
    names = []
    for line in head.split('\n'):
        s = line.strip()
        m = re.match(r'layout\(binding = (\d+)\) uniform \w*sampler\w+ (\w+);', s)
        if m:
            shared.append(f'static const Sampler {m[2]} = {{{m[1]}}};')
            continue
        m = re.match(r'layout\(location = \d+\) (?:flat |centroid |noperspective )*(in|out) (\w+) (\w+);', s)
        if m:
            (shared if m[1] == 'in' else own).append(f'static {m[2]} {m[3]};')
            names.append((m[1], m[2], m[3]))
        elif re.match(r'const (uint|bool|float|int) \w+ = ', s) or re.match(r'(float|vec[234]|u?int|u?vec[234]|bool) _\d+;', s):
            own.append('static ' + cpp_text(s))
        elif re.match(r'#(ifndef|define SPIRV_CROSS_CONSTANT_ID|define DK_IN_|define DK_ALPHA_FUNC|endif|else|if )', s):
            own.append(cpp_text(s) if s.startswith('#define DK_') else s)
        elif s.startswith('#define DK_EARLY_Z') or s.startswith('layout(early_fragment_tests)'):
            own.append(s if s[0] == '#' else '')
    return shared, own, names


def unit_of(name, before, after, defines, count):
    """the C++ of one shader's two versions and the function that compares them"""
    h = name[3:19]
    parts, names = [], None
    for tag, text in (('before', before), ('after', after)):
        shared, own, names = globals_of(text, defines)
        a, b = opt.main_span(text)
        macros = set(re.findall(r'#define (\w+)', '\n'.join(own)))
        if tag == 'before':
            parts.append('\n'.join(shared))
        parts.append(f'namespace {tag} {{\n' + '\n'.join(own) + '\nstatic void run()\n{' + cpp_text(text[a:b]).lstrip('{') +
                     ('' if cpp_text(text[a:b]).rstrip().endswith('}') and text[a] == '{' else '}\n') + '}')
        parts.append('\n'.join(f'#undef {m}' for m in sorted(macros)))
    outs = [n for d, _, n in names if d == 'out']
    literals = [f'g_UboPixel.v[{r}] = vec4{{{", ".join(x.hex() + "f" for x in v)}}};' for r, v in opt.shader_literals(h).items()]
    body = ['for (int i = 0; i < 256; ++i) { g_UboPixel.v[i] = value4(); g_UboShared.v[i] = uvec4{0, 0, 0, 0}; }', *literals,
            'g_UboShared.v[83].w = 0x7F7FFFFFu; g_UboShared.v[34].w = rnd() < 0.7f ? 7u : stir(g_seed) & 7u;',
            'for (int i = 0; i < 256; ++i) g_UboTexSize.v[i] = uvec4{64, 64, 8, 1};',
            'gl_FragCoord = vec4{rnd() * 960.0f, rnd() * 540.0f, rnd(), 1.0f}; gl_FrontFacing = rnd() < 0.5f;',
            *(f'{n} = value4();' for d, t, n in names if d == 'in')]
    reset = ' '.join(f'before::{n} = vec4{{0, 0, 0, 0}}; after::{n} = vec4{{0, 0, 0, 0}};' for n in outs)
    compare = ' '.join(f'for (int i = 0; i < 4; ++i) {{ float x = before::{n}[i], y = after::{n}[i]; '
                       'if (x != x && y != y) continue; if (memcmp(&x, &y, 4)) { if (!(x == y)) worst = worst > 1 ? worst : 1; '
                       'if (stored(x) != stored(y)) worst = 2; } }' for n in outs)
    inside = ' '.join(f'for (int i = 0; i < 3; ++i) b |= stored(before::{n}[i]) % 255 != 0;' for n in outs)
    parts.append(f'static void check() {{\n  long same = 0, small = 0, large = 0, kept = 0, between = 0;\n  for (int n = 0; n < {count}; ++n) {{\n    '
                 f'g_seed = stir(n * 7919u + 13u); g_plain = n % 4 != 0;\n    ' + '\n    '.join(body) +
                 f'\n    {reset}\n    const uint at = g_seed; g_killed = false; before::run(); const bool k = g_killed;\n'
                 f'    g_seed = at; g_killed = false; after::run(); int worst = k != g_killed ? 2 : 0;\n    kept += !k;\n'
                 f'    if (!k) {{ bool b = false; {inside} between += b; }}\n    if (!k && !g_killed) {{ {compare} }}\n    ++(worst == 2 ? large : worst ? small : same);\n  }}\n'
                 f'  printf("{h} %ld %ld %ld %ld %ld\\n", same, small, large, kept, between);\n}}')
    return f'namespace s_{h} {{\n' + '\n'.join(parts) + '\n}\n'


def run_group(item):
    index, shaders, defines, count, folder = item
    src, exe = os.path.join(folder, f'g{index}.cpp'), os.path.join(folder, f'g{index}')
    with open(src, 'w', encoding='utf-8') as f:
        f.write(PRELUDE + '\n'.join(unit_of(n, a, b, defines, count) for n, a, b in shaders) + 'int main() {\n' +
                '\n'.join(f'  s_{n[3:19]}::check();' for n, _, _ in shaders) + '\n}\n')
    r = subprocess.run(['clang++', '-std=c++17', '-O0', '-w', '-ffp-contract=off', '-fno-fast-math',
                        '-ftrivial-auto-var-init=zero',  # a component never written reads the same in both
                        '-o', exe, src],
                       capture_output=True, text=True)
    if r.returncode:
        return None, r.stderr[:400]
    r = subprocess.run([exe], capture_output=True, text=True)
    return (r.stdout, '') if r.returncode == 0 else (None, f'stopped with {r.returncode}')


def broken(name, text):
    """--self-test: the text with one log2 or inversesqrt of its main() a little off (which one: from the hash)"""
    a, b = opt.main_span(text)
    places = [m for m in re.finditer(r'\b(log2|inversesqrt)\(', text[a:b])]
    if not places:
        return text
    m = places[int(name[3:19], 16) % len(places)]
    end = opt.matching(text, a + m.end() - 1, '(', ')')
    return f'{text[:a + m.start()]}({text[a + m.start():end + 1]} * 1.05){text[end + 1:]}'


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('before')
    ap.add_argument('after', nargs='?')
    ap.add_argument('--passes')
    ap.add_argument('--count', type=int, default=400)
    ap.add_argument('--jobs', type=int, default=max(1, (os.cpu_count() or 4) - 2))
    ap.add_argument('--group', type=int, default=8)
    ap.add_argument('--self-test', action='store_true', help='break one place of each shader: how many are noticed')
    ap.add_argument('--only', help='one shader hash')
    a = ap.parse_args()
    work, equal = [], 0
    for path in sorted(glob.glob(os.path.join(a.before, 'ps_*.glsl'))):
        name = os.path.basename(path)
        if a.only and a.only.upper() not in name:
            continue
        x = open(path, encoding='utf-8').read()
        y = broken(name, x) if a.self_test else opt.optimise(x, a.passes, 'frag', name[3:19]) if a.passes else open(os.path.join(a.after, name), encoding='utf-8').read()
        if x == y:
            equal += 1
        else:
            work.append((name, x, y))
    groups = [work[i:i + a.group] for i in range(0, len(work), a.group)]
    same = small = large = kept = between = 0
    failed, worst = [], []
    with tempfile.TemporaryDirectory() as folder, concurrent.futures.ThreadPoolExecutor(a.jobs) as ex:
        items = [(i, g, {913: 1}, a.count, folder) for i, g in enumerate(groups)]
        for g, (out, err) in zip(groups, ex.map(run_group, items)):
            if out is None:
                failed.append((g[0][0], err))
                continue
            for line in out.split('\n'):
                n = line.split()
                if len(n) == 6:
                    between += int(n[5])
                    same, small, large, kept = same + int(n[1]), small + int(n[2]), large + int(n[3]), kept + int(n[4])
                    if int(n[3]) or int(n[2]):
                        worst.append((int(n[3]), int(n[2]), n[0]))
    print(f'{len(work)} shaders with another text ({equal} the same), {a.count} runs each: {kept} pixels not discarded, '
          f'{between} of them neither black nor white')
    print(f'  the same to the bit {same}; other bits, stored the same in 8 bits {small}; stored differently {large}')
    if a.self_test:
        print(f'  self-test: {len(worst)} of the {len(work)} broken shaders noticed')
        return 0 if len(worst) > 0.9 * len(work) and not failed else 1
    for l, s, n in sorted(worst, reverse=True)[:12]:
        print(f'  ps_{n}: {l} stored differently, {s} other bits')
    for n, err in failed[:4]:
        print(f'  NOT RUN, the group of {n}: {err}')
    print(f'  groups not run: {len(failed)} of {len(groups)}')
    return 1 if large or failed else 0


if __name__ == '__main__':
    sys.exit(main())
