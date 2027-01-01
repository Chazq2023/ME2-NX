#!/usr/bin/env python3
"""DA2-NX (2026-12-29, run 3): do the passes of one mesh put their vertices in the same place on the Switch?

    python3 tools/vs_position_check.py out/shaders/deko/glsl_opt                     # every vertex shader, grouped
    python3 tools/vs_position_check.py out/shaders/deko/glsl_opt --pair A B          # two shaders, with numbers

A game that draws a mesh twice (DA2's MultipassHair: depth where the texture is opaque, then the blended strands with
LESSEQUAL) needs both vertex shaders to give the very same position. The Xbox 360's dot product adds its products in one
wide adder, so the order the compiler wrote them in does not matter, and it writes them in any order; the Switch's is a
multiply and three multiply-adds, each rounded, so it does. tools/deko3d_glsl_opt.py's pass dotorder gives every dot
product one order; this tool reads the shaders' text back into expressions and compares them.

For each vertex shader: gl_Position as a tree over the inputs, uniforms and constants. Two trees are "the same maths" when
they are equal with the products of each dot in any order and the uniforms' register numbers taken relative to each
matrix; they are "the same on the Switch" when they are also equal with the order kept. A group of the first kind with
more than one of the second is a mesh whose passes can differ. --pair also evaluates both with random skinned vertices in
32-bit floats, as the Switch does. Reads the shaders only; no game data in the output but hashes.
"""
import argparse
import collections
import os
import random
import re
import struct
import sys

TOKEN = re.compile(r'\s*(?:(0x[0-9a-fA-F]+u?|\d+\.\d*(?:[eE][-+]?\d+)?|\d+(?:[eE][-+]?\d+)?u?)|([A-Za-z_]\w*)|'
                   r'(<<=|>>=|<=|>=|==|!=|&&|\|\||\^\^|<<|>>|\+=|-=|\*=|/=|[-+*/%<>=!&|^~?:.,;(){}\[\]]))')
BINARY = {'||': 1, '^^': 2, '&&': 3, '|': 4, '^': 5, '&': 6, '==': 7, '!=': 7, '<': 8, '>': 8, '<=': 8, '>=': 8,
          '<<': 9, '>>': 9, '+': 10, '-': 10, '*': 11, '/': 11, '%': 11}
TYPE = re.compile(r'^(?:(b|i|u)?vec([234])|(float|int|uint|bool))$')
COMPONENT = {c: i for s in ('xyzw', 'rgba', 'stpq') for i, c in enumerate(s)}


class Unsupported(Exception):
    pass


def tokens_of(text):
    text = re.sub(r'//[^\n]*', '', text)
    out, at = [], 0
    text = text.rstrip()
    while at < len(text):
        m = TOKEN.match(text, at)
        if not m:
            raise Unsupported(f'token at {text[at:at + 30]!r}')
        out.append(m.group(m.lastindex))
        at = m.end()
    return out


class Reader:
    """main()'s statements into scalar expression trees (nested tuples). A value is a list of scalars."""

    def __init__(self, tokens):
        self.t, self.i, self.env = tokens, 0, {}

    def peek(self, k=0):
        return self.t[self.i + k] if self.i + k < len(self.t) else None

    def take(self, want=None):
        v = self.peek()
        if v is None or (want and v != want):
            raise Unsupported(f'wanted {want}, found {v}')
        self.i += 1
        return v

    # expressions
    def ternary(self):
        c = self.binary(1)
        if self.peek() != '?':
            return c
        self.take()
        a = self.ternary()
        self.take(':')
        b = self.ternary()
        return [('sel', c[0], x, y) for x, y in zip(a, b)]

    def binary(self, level):
        a = self.unary()
        while self.peek() in BINARY and BINARY[self.peek()] >= level:
            op = self.take()
            b = self.binary(BINARY[op] + 1)
            n = max(len(a), len(b))
            a, b = a * n if len(a) == 1 else a, b * n if len(b) == 1 else b
            a = [(op, x, y) for x, y in zip(a, b)]
        return a

    def unary(self):
        if self.peek() in ('-', '!', '~', '+'):
            op = self.take()
            v = self.unary()
            if op == '+':
                return v
            return [('num', -x[1]) if op == '-' and x[0] == 'num' else ('u' + op, x) for x in v]
        return self.postfix()

    def postfix(self):
        v = self.primary()
        while self.peek() in ('.', '['):
            if self.take() == '.':
                v = [v[COMPONENT[c]] for c in self.take()]
            else:
                k = self.ternary()[0]
                self.take(']')
                if k[0] != 'num':
                    raise Unsupported('a component chosen at run time')
                v = [v[int(k[1])]]
        return v

    def arguments(self):
        self.take('(')
        args = []
        while self.peek() != ')':
            args.append(self.ternary())
            if self.peek() == ',':
                self.take()
        self.take(')')
        return args

    def primary(self):
        t = self.take()
        if t == '(':
            v = self.ternary()
            self.take(')')
            return v
        if t[0].isdigit():
            return [('num', float(int(t.rstrip('u'), 0)) if re.fullmatch(r'(0x[0-9a-fA-F]+|\d+)u?', t) else float(t))]
        if t in ('true', 'false'):
            return [('num', float(t == 'true'))]
        m = TYPE.match(t)
        if m and self.peek() == '(':
            flat = [x for a in self.arguments() for x in a]
            n = int(m.group(2) or 1)
            kind = (m.group(1) or 'f') if m.group(2) else m.group(3)[0]
            if len(flat) == 1:
                flat = flat * n
            return [x if kind == 'f' and x[0] == 'num' else ('to_' + kind, x) if kind != 'f' else x for x in flat[:n]]
        if self.peek() == '(':
            args = self.arguments()
            if t == 'dot':
                return [('dot',) + tuple(zip(args[0], args[1]))]
            n = max(len(a) for a in args)
            if t in ('any', 'all', 'length', 'normalize', 'cross', 'texture', 'textureLod', 'texelFetch'):
                raise Unsupported(t)
            args = [a * n if len(a) == 1 else a for a in args]
            return [(t,) + tuple(a[k] for a in args) for k in range(n)]
        if t.startswith('g_Ubo') and self.peek() == '.':
            self.take()
            self.take('v')
            self.take('[')
            k = self.ternary()[0]
            self.take(']')
            return [('ubo', t, k, c) for c in range(4)]
        if t in self.env:
            return self.env[t]
        return [('in', t, c) for c in range(4)]

    # statements
    def block(self):
        if self.peek() != '{':
            return self.statement()
        self.take('{')
        while self.peek() != '}':
            self.statement()
        self.take('}')

    def statement(self):
        t = self.peek()
        if t == ';':
            self.take()
            return
        if t == '{':
            return self.block()
        if t in ('for', 'while', 'do', 'switch', 'discard', 'return', 'break', 'continue'):
            raise Unsupported(t)
        if t == 'if':
            self.take()
            self.take('(')
            c = self.ternary()[0]
            self.take(')')
            before = self.env
            self.env = dict(before)
            self.block()
            yes = self.env
            self.env = dict(before)
            if self.peek() == 'else':
                self.take()
                self.block()
            no = self.env
            self.env = {}
            for k in set(yes) | set(no):
                a, b = yes.get(k), no.get(k)
                if a is None or b is None or a is b:
                    self.env[k] = a if a is not None else b
                else:
                    self.env[k] = [x if x == y else ('sel', c, x, y) for x, y in zip(a, b)]
            return
        if t == 'const':
            self.take()
            t = self.peek()
        m = TYPE.match(t)
        if m and self.peek(1) != '(':
            self.take()
            name, n = self.take(), int(m.group(2) or 1)
            if self.peek() == '[':
                raise Unsupported('an array')
            self.env[name] = [('num', 0.0)] * n
            if self.peek() == '=':
                self.take()
                self.env[name] = self.ternary()
            self.take(';')
            return
        name, swizzle = self.take(), None
        if self.peek() == '.':
            self.take()
            swizzle = self.take()
        op = self.take()
        v = self.ternary()
        self.take(';')
        old = self.env.get(name, [('num', 0.0)] * 4)
        where = [COMPONENT[c] for c in swizzle] if swizzle else range(len(v))
        if len(v) == 1 and swizzle:
            v = v * len(swizzle)
        new = list(old) + [('num', 0.0)] * (max(where) + 1 - len(old))
        for k, x in zip(where, v):
            if op != '=' and op[:-1] not in BINARY:
                raise Unsupported(op)
            new[k] = x if op == '=' else (op[:-1], old[k], x)
        self.env[name] = new


def position_of(text):
    """gl_Position's four scalars, without the screen-space branch (the draws in question are not in screen space)."""
    m = re.search(r'\nvoid main\(\)\n\{', text)
    body = text[m.end():]
    body = body[:re.search(r'\n\s*gl_Position = [^;]*;', body).end()]
    r = Reader(tokens_of(body))
    while r.i < len(r.t):
        r.statement()
    return [without_screen_space(x) for x in r.env['gl_Position']]


def without_screen_space(x):
    if x[0] == 'sel' and 'g_UboShared' in str(x[1]):
        return without_screen_space(x[3])
    return x


def children(x):
    if x[0] == 'dot':
        return [c for p in x[1:] for c in p]
    return [c for c in x[1:] if isinstance(c, tuple)]


def register_of(k):
    """(relative to a bone index?, the constant part) of a uniform's register expression."""
    parts, constant, todo = [], 0, [k]
    while todo:
        x = todo.pop()
        if x[0] == 'num':
            constant += int(x[1])
        elif x[0] == '+':
            todo += x[1:]
        elif x[0] in ('to_u', 'to_i'):
            todo.append(x[1])
        elif x[0] == 'min':
            todo.append(x[1])
        else:
            parts.append(x)
    return parts, constant


def signature(position, ordered):
    """The trees as text, the registers relative to the lowest of their kind; ordered: each dot's products as written."""
    lowest, seen, todo = {}, set(), list(position)
    while todo:
        x = todo.pop()
        if id(x) in seen:
            continue
        seen.add(id(x))
        if x[0] == 'ubo':
            parts, constant = register_of(x[2])
            key = (x[1], bool(parts))
            lowest[key] = min(lowest.get(key, 1 << 30), constant)
        todo += children(x)
    memo, table = {}, {}

    def of(x):
        if id(x) in memo:
            return memo[id(x)]
        if x[0] == 'num':
            s = ('num', x[1])
        elif x[0] == '>=' and x[1][0] == 'abs' and x[2] == ('num', 0.0):  # the compiler's way to write 1
            s = ('num', 1.0)
        elif x[0] == 'in':
            s = x
        elif x[0] == 'ubo':
            parts, constant = register_of(x[2])
            s = ('ubo', x[1], constant - lowest[(x[1], bool(parts))], tuple(sorted(of(p) for p in parts)), x[3])
        elif x[0] == 'dot':
            pairs = [tuple(sorted((of(a), of(b)))) for a, b in x[1:]]
            s = ('dot',) + tuple(pairs if ordered else sorted(pairs))
        elif x[0] in ('*', '+'):
            s = (x[0],) + tuple(sorted(of(c) for c in x[1:]))
        else:
            s = (x[0],) + tuple(of(c) for c in x[1:])
        s = table.setdefault(s, repr(s) if len(repr(s)) < 60 else '#%016x' % (hash64(repr(s))))
        memo[id(x)] = s
        return s

    sys.setrecursionlimit(20000)
    return tuple(of(x) for x in position)


def hash64(s):
    h = 0xCBF29CE484222325
    for c in s.encode():
        h = ((h ^ c) * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return h


def f32(v):
    try:
        return struct.unpack('<f', struct.pack('<f', v))[0]
    except OverflowError:
        return float('inf') if v > 0 else float('-inf')


def evaluate(position, inputs, uniform):
    """The scalars in 32-bit floats: a dot is a multiply and multiply-adds (one rounding each), in the order written."""
    memo = {}

    def of(x):
        k = id(x)
        if k in memo:
            return memo[k]
        op = x[0]
        if op == 'num':
            v = f32(x[1])
        elif op == 'in':
            v = inputs[re.sub(r'^in_var_', '', x[1])][x[2]] if x[1].startswith('in_var_') else 0.0
        elif op == 'ubo':
            v = uniform(x[1], int(of(x[2])), x[3])
        elif op == 'dot':
            v = None
            for a, b in x[1:]:
                v = f32(of(a) * of(b)) if v is None else f32(of(a) * of(b) + v)
        elif op == 'sel':
            v = of(x[2]) if of(x[1]) else of(x[3])
        else:
            a = [of(c) for c in x[1:]]
            fn = {'+': lambda: f32(a[0] + a[1]), '-': lambda: f32(a[0] - a[1]), '*': lambda: f32(a[0] * a[1]),
                  '/': lambda: f32(a[0] / a[1]) if a[1] else float('inf'), 'u-': lambda: -a[0], 'floor': lambda: a[0] // 1,
                  'min': lambda: min(a), 'max': lambda: max(a), 'clamp': lambda: min(max(a[0], a[1]), a[2]),
                  'abs': lambda: abs(a[0]), 'to_i': lambda: int(a[0]), 'to_u': lambda: int(a[0]), 'to_f': lambda: a[0],
                  '>=': lambda: float(a[0] >= a[1]), '>': lambda: float(a[0] > a[1]), '<': lambda: float(a[0] < a[1]),
                  '!=': lambda: float(a[0] != a[1]), '==': lambda: float(a[0] == a[1]),
                  'uintBitsToFloat': lambda: 3.4028234663852886e38}.get(op)
            if fn is None:
                raise Unsupported(op)
            v = fn()
        memo[k] = v
        return v

    return [of(x) for x in position]


def compare_pair(folder, a, b, count):
    trees = [position_of(open(os.path.join(folder, f'vs_{h}.glsl')).read()) for h in (a, b)]
    layouts = []
    for tree in trees:  # the first register of the bones and of the view projection, from the shader itself
        fixed, bones, todo, seen = [], [], list(tree), set()
        while todo:
            x = todo.pop()
            if id(x) in seen:
                continue
            seen.add(id(x))
            if x[0] == 'ubo' and x[1] == 'g_UboVertex':
                parts, constant = register_of(x[2])
                (bones if parts else fixed).append(constant)
            todo += children(x)
        layouts.append((min(fixed), min(bones) if bones else None))
    rng = random.Random(1)
    differ, depth_behind, largest = 0, 0, 0.0
    projection = [[1.3, 0.1, 0.2, 5.0], [0.05, 2.3, -0.1, -7.0], [0.02, 0.01, 1.0001, -0.1], [0.02, 0.01, 1.0, 0.0]]
    for _ in range(count):
        weights = [rng.randrange(1, 200) for _ in range(rng.choice((1, 2, 3, 4)))]
        total = sum(weights)
        weights = [w * 255 // total for w in weights]
        weights[0] += 255 - sum(weights)
        weights += [0] * (4 - len(weights))
        inputs = collections.defaultdict(lambda: [0.0] * 4)
        inputs['POSITION0'] = [f32(rng.uniform(-1, 2)) for _ in range(3)] + [1.0]
        inputs['BLENDWEIGHT0'] = [f32(w / 255.0) for w in weights]
        inputs['BLENDINDICES0'] = [float(rng.randrange(0, 40)) for _ in range(4)]
        seed = rng.random()
        got = []
        for tree, (fixed, bones) in zip(trees, layouts):
            def uniform(name, register, c, fixed=fixed, bones=bones):
                if name != 'g_UboVertex':
                    return 0.0
                if bones is not None and register >= bones:
                    r = random.Random(f'{seed} {register - bones} {c}')
                    base = 1.0 if (register - bones) % 3 == c else 0.0
                    return f32(base + r.uniform(-0.1, 0.1)) if c < 3 else f32((2.0, 1.5, 3.0)[(register - bones) % 3])
                return f32(projection[(register - fixed) & 3][c])
            got.append(evaluate(tree, inputs, uniform))
        if got[0] != got[1]:
            differ += 1
        za, zb = (g[2] / g[3] for g in got)
        depth_behind += zb > za
        largest = max(largest, abs(za - zb))
    print(f'{a} and {b}: {count} random skinned vertices, {differ} in another place ({100.0 * differ / count:.1f}%), '
          f'{depth_behind} of them behind the first shader\'s depth; largest depth difference {largest:.3g}')
    return differ


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('folder')
    ap.add_argument('--pair', nargs=2, action='append', default=[], metavar='HASH')
    ap.add_argument('--count', type=int, default=3000)
    ap.add_argument('--list', action='store_true', help='print the groups whose passes can differ')
    args = ap.parse_args()
    for a, b in args.pair:
        compare_pair(args.folder, a.upper(), b.upper(), args.count)
    if args.pair:
        return 0
    groups, skipped = collections.defaultdict(lambda: collections.defaultdict(list)), collections.Counter()
    names = sorted(n for n in os.listdir(args.folder) if n.startswith('vs_') and n.endswith('.glsl'))
    for name in names:
        try:
            p = position_of(open(os.path.join(args.folder, name)).read())
            groups[signature(p, False)][signature(p, True)].append(name[3:19])
        except (Unsupported, KeyError, IndexError, AttributeError) as e:
            skipped[f'{type(e).__name__} {e}'[:60]] += 1
    several = {k: v for k, v in groups.items() if sum(map(len, v.values())) > 1}
    bad = {k: v for k, v in several.items() if len(v) > 1}
    print(f'{len(names)} vertex shaders: {sum(skipped.values())} not read; {len(groups)} position formulas, {len(several)} '
          f'of them in several shaders; {len(bad)} formulas that the Switch computes in more than one way '
          f'({sum(len(h) for v in bad.values() for h in v.values())} shaders)')
    for k, n in skipped.most_common():
        print(f'  not read: {n} x {k}')
    if args.list:
        for v in bad.values():
            print('  ' + ' | '.join(' '.join(h) for h in v.values()))
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main())
