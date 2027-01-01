#!/usr/bin/env python3
"""The game's own PowerPC code against the native versions (app/me2nx_src/me2nx_native_cpu.cpp), on random data.

  python3 tools/tests/native_cpu/native_test.py [--image out/default_image.bin] [--seconds 15] [--only purge|objects|names|copies|bones|shadows|sound]

The game's code comes from the user's own copy (out/default_image.bin, made by the codegen) and runs in ppcrun.py. The
same start is laid out in two copies of the console's memory; in one the game's function runs, in the other the hook,
compiled for this computer, whose calls of game functions run in the interpreter too. Then the two must be the same: the
heap byte for byte, the game's variables, what was returned, and the order in which game functions with an effect outside
the heap were called.
"""
import argparse, ctypes, math, mmap, os, random, struct, subprocess, sys, tempfile, time
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [HERE, os.path.join(HERE, '..', '..')]
from ppc_mini import Image
from ppcrun import run

ap = argparse.ArgumentParser()
ap.add_argument('--image', default=os.path.join(HERE, '../../../out/default_image.bin'))
ap.add_argument('--seconds', type=float, default=15)
ap.add_argument('--only', default='')
ap.add_argument('--first', type=int, default=0, help='the first case (its random seed)')
A = ap.parse_args()
IMG = Image(A.image, 0x82000000)
HEAP, SIZE, STACK, HOST = 0x40000000, 4 << 20, 0x70010000, 0x91000000   # HOST..: addresses of stand-in functions
GLOBALS = (0x83390000, 0x83402000)
u32 = lambda v: v & 0xFFFFFFFF


class Reg(ctypes.Union): _fields_ = [('u64', ctypes.c_uint64), ('f64', ctypes.c_double)]
class Ctx(ctypes.Structure): _fields_ = [(n, Reg) for n in ('r1', 'r3', 'r4', 'r5', 'r6', 'r7', 'r8', 'r9', 'r10', 'f1', 'f2', 'f3', 'f4', 'f5', 'f6')]
GAME = ctypes.CFUNCTYPE(None, ctypes.c_uint32, ctypes.POINTER(Ctx))


class Mem:
    """The console's 4 GB, of which only what is touched exists."""
    def __init__(s):
        s.m = mmap.mmap(-1, 4 << 30); s.address = ctypes.addressof(ctypes.c_char.from_buffer(s.m))
    def begin(s):
        s.grown = []
        s.m[HEAP:HEAP + SIZE] = bytes(SIZE); s.m[STACK - 0x10000:STACK + 0x1000] = bytes(0x11000)
        s.m[GLOBALS[0]:GLOBALS[1]] = IMG.data[GLOBALS[0] - 0x82000000:GLOBALS[1] - 0x82000000]
        if s.m[0x82000000:0x82000004] != IMG.data[:4]: s.m[0x82000000:0x82000000 + len(IMG.data)] = IMG.data
        s.calls = []; s.top = HEAP + 0x100
    def load(s, a, n): return int.from_bytes(s.m[a:a + n], 'big')
    def store(s, a, n, v): s.m[a:a + n] = (v & ((1 << 8 * n) - 1)).to_bytes(n, 'big')
    def w(s, a, v): s.store(a, 4, v)
    def r(s, a): return s.load(a, 4)
    def alloc(s, n, align=16):
        s.top = (s.top + align - 1) & ~(align - 1); a = s.top; s.top += n
        assert s.top < HEAP + SIZE, 'heap'; return a


ONE, TWO = Mem(), Mem()


def compare(lib, address, args, stubs, what, limit=3_000_000, outside=(), tidy=lambda m: None, again=lambda m: False, heap=(HEAP, HEAP + SIZE), fargs=()):
    """Runs the function both ways on ONE and TWO (laid out the same) and compares them."""
    regs = [0] * 32; regs[1] = STACK; regs[13] = 0x70020000
    for i, v in enumerate(args): regs[3 + i] = v
    a, _ = run(IMG, address, (), ONE, limit, fargs, {k: (lambda g, f, m, k=k, v=v: v(g, f, m)) for k, v in stubs.items()}, regs)
    ctx = Ctx(); ctx.r1.u64 = STACK
    for i, v in enumerate(args): getattr(ctx, 'r%d' % (3 + i)).u64 = v & (2**64 - 1)
    for i, v in enumerate(fargs): getattr(ctx, 'f%d' % (1 + i)).f64 = v
    failed = []
    def game(addr, c):
        try:
            c = c.contents; g = [0] * 32; g[1] = c.r1.u64; g[13] = 0x70020000
            for i in range(3, 11): g[i] = getattr(c, 'r%d' % i).u64
            f = [0.0] * 32; f[1] = c.f1.f64; f[2] = c.f2.f64
            if addr in stubs: stubs[addr](g, f, TWO)
            else: run(IMG, addr, (), TWO, limit, (), stubs, g)
            for i in range(3, 11): getattr(c, 'r%d' % i).u64 = g[i] & (2**64 - 1)
        except BaseException as e: failed.append(e)
    cb = GAME(game); lib.set_game(cb)
    assert lib.native(address, TWO.address, ctypes.byref(ctx))
    while not failed and again(TWO):
        for i, v in enumerate(args): getattr(ctx, 'r%d' % (3 + i)).u64 = v
        assert ctx.r1.u64 == STACK, 'stack pointer'; lib.native(address, TWO.address, ctypes.byref(ctx))
    if failed: raise failed[0]
    assert ctx.r1.u64 == STACK, 'stack pointer'
    assert ONE.calls == TWO.calls, (what, 'calls', ONE.calls[:9], TWO.calls[:9])
    tidy(ONE); tidy(TWO)
    for lo, hi in (heap, GLOBALS):
        x, y = bytearray(ONE.m[lo:hi]), bytearray(TWO.m[lo:hi])
        for o in outside:
            if lo <= o < hi: x[o - lo:o - lo + 4] = y[o - lo:o - lo + 4]
        if x != y:
            d = [lo + i for i in range(hi - lo) if x[i] != y[i]]
            if d: raise SystemExit(f'{what}: {len(d)} bytes differ, the first at {d[0]:08X}: {x[d[0]-lo]:02X} {y[d[0]-lo]:02X}; ' +
                                   ' '.join(f'{a:08X}' for a in d[1:12]))
    return a, ctx.r3.u64


def both(layout):
    """The same layout in both memories."""
    state = random.getstate(); ONE.begin(); a = layout(ONE); random.setstate(state); TWO.begin(); b = layout(TWO)
    assert a == b; return a


MALLOC, REALLOC, FREE, TRIM = (HOST + 0x2000 + 16 * i for i in range(4))
def allocator(m):   # the game's (GMalloc), with virtual functions of ours, in the compared heap: asked for alike, it gives alike
    a, v = m.alloc(16), m.alloc(64); m.w(0x833C6790, a); m.w(a, v)
    for at, f in ((4, MALLOC), (8, REALLOC), (12, FREE), (40, TRIM)): m.w(v + at, f)
def heap_stubs():
    def realloc(g, f, m):   # (this, pointer, bytes, align)
        n = u32(g[5]); new = m.alloc(n + 16) if n else 0
        if g[4] and n: k = min(n, 65536); m.m[new:new + k] = m.m[u32(g[4]):u32(g[4]) + k]
        g[3] = new; m.grown = [*getattr(m, 'grown', []), (new, n)]
    def malloc(g, f, m): n = u32(g[4]) + 16; g[3] = m.alloc(n); m.newest = (g[3], n)
    def free(g, f, m):   # room for a moment (a long text as 8-bit characters): as if it had never been
        a, n = getattr(m, 'newest', (0, 0))
        if a and u32(g[4]) == a: m.m[a:a + n] = bytes(n); m.top = a; m.newest = (0, 0)
    return {MALLOC: malloc, REALLOC: realloc, FREE: free,
            TRIM: lambda g, f, m: m.calls.append(('trim',))}


def purge_case(rnd, lib):
    """The deletion after a collection. With a limit the clock of the game's code stands still, so it does everything in
    one call; the native code, whose stand-ins for the objects' own functions take their time, in as many as it needs."""
    READY, DELETE = HOST, HOST + 32
    random.seed(rnd.random()); slow = random.random() < 0.3
    def layout(m):
        r = random; w = m.w; allocator(m); v = m.alloc(64); w(v + 52, READY); w(v + 8, DELETE)
        n = r.choice((0, 1, 12, 12)) if slow else r.choice((r.randint(0, 40), 700)); share = r.choice((0.05, 0.5, 1))
        objs = [m.alloc(32) for _ in range(n)]; ls = objs + [0] * r.choice((0, 3, 200)); r.shuffle(ls); glist = m.alloc(4 * len(ls) + 64, 4)
        for i, o in enumerate(ls):
            w(glist + 4 * i, o)
            if o:
                f = r.getrandbits(64) & ~(1 << 33 | 1 << 9) | (r.random() < share) << 33 | (r.random() < 0.1) << 9
                w(o, v); w(o + 4, i); m.store(o + 8, 8, f); w(o + 16, r.choice((0, 0, 0, 1, 3))); w(o + 20, i)
        first = r.randint(0, min(3, len(ls))); stage = r.choice((0, 0, 0, 1, 2)); waiting = []
        at = r.randint(first, len(ls)) if stage else first
        if stage == 1:   # some of those before have not been ready
            waiting = [i for i in range(first, at) if ls[i] and m.r(ls[i] + 8) & 2 and r.random() < 0.3]
        k = r.choice((0, 4, 256)) if not waiting else len(waiting) + r.randint(0, 9); d = m.alloc(4 * k + 4) if k else 0; m.grown.append((d, 4 * k))
        for i, x in enumerate(waiting): w(d + 4 * i, x)
        for a, x in ((0x833F1ECC, glist), (0x833F1ED0, len(ls)), (0x833D91A4, first), (0x833D919C, r.random() < 0.9), (0x833D9198, stage == 2),
                     (0x833D91A0, at), (0x833D91C0, 5), (0x833D91C4, 7), (0x833D702C, r.choice((0, 1))), (0x833D9154, stage > 0),
                     (0x833F1F08, d), (0x833F1F0C, len(waiting)), (0x833F1F10, k), (0x833D91B4, len(waiting)),
                     (0x833CE7E0, 0), (0x833CE7F4, r.choice((0, 1))), (0x833D7050, 0)): w(a, int(x))
        return len(ls), slow or r.random() < 0.5
    n, timed = both(layout)
    note = lambda m, name, o: m.calls.append((name, o, m.r(0x833CE7E0), m.r(0x833CE7F4), m.r(0x833D7050), m.r(0x833D9154), m.r(o + 12)))
    def rest(m):
        if slow and m is TWO: time.sleep(0.0007)
    def ready(g, f, m):
        o = u32(g[3]); note(m, 'ready', o); left = m.r(o + 16); g[3] = int(left == 0); rest(m)
        if left: m.w(o + 16, left - 1)
    def finish(g, f, m): note(m, 'finish', u32(g[3])); rest(m)
    def delete(g, f, m):   # as ~UObject: its place in the list is empty afterwards
        o = u32(g[3]); assert g[4] == 1; note(m, 'delete', o); m.w(m.r(0x833F1ECC) + 4 * m.r(o + 20), 0); rest(m)
    calls = [0]
    # With a limit one call of the game's code can leave objects that were not ready for the next frame: both go on until done.
    stubs = {**heap_stubs(), READY: ready, 0x827A2680: finish, DELETE: delete, 0x82C36DD0: lambda g, f, m: m.store(u32(g[3]), 8, 0),
             0x82C39310: lambda g, f, m: None, 0x823362B8: lambda g, f, m: m.calls.append(('wait for drawing',))}
    while True:
        regs = [0] * 32; regs[1] = STACK; regs[13] = 0x70020000; regs[3] = int(timed)
        if ONE.r(0x833D919C) == 0: break
        run(IMG, 0x827AF930, (), ONE, 3_000_000, (), stubs, regs)
        if not timed: break
    def in_any_order(m):   # who is asked how often, and so who is ready first, depends on where the slices end
        m.calls = sorted(c for c in m.calls if c[0] != 'ready')
    def going(m):
        more = timed and m.r(0x833D919C) != 0; calls[0] += more
        if timed and not more: in_any_order(m)
        return more
    def tidy(m):   # the list of those not ready yet, in the order they were left
        for a, k in m.grown if timed else (): m.m[a:a + k] = bytes(k)
    if timed: in_any_order(ONE)
    # (the comparison's own run of the game's code finds nothing left to do)
    compare(lib, 0x827AF930, (int(timed),), stubs, 'deletion', again=going, tidy=tidy)
    return n, sum(c[0] == 'delete' for c in ONE.calls), calls[0]


def objects_case(rnd, lib):
    random.seed(rnd.random()); skip = rnd.choice((0, 1 << 33, 1 << 33 | 1 << 42, 1 << 61, 2**64 - 1, 5))
    def layout(m):
        r = random; classes = [m.alloc(80) for _ in range(12)]
        for i, c in enumerate(classes): m.w(c + 60, r.choice(classes[:i]) if i and r.random() < 0.8 else 0)
        n = r.randint(0, 200); objs = [m.alloc(64) if r.random() < 0.95 else 0 for _ in range(n)]
        for o in objs:
            if o:
                m.w(o + 52, r.choice(classes + [0])); f = r.choice((0, r.getrandbits(8)))
                for p, b in ((0.2, 33), (0.2, 42), (0.2, 32), (0.2, 61)): f |= (r.random() < p) << b
                m.store(o + 8, 8, f)
        ls = m.alloc(4 * n + 4)
        for i, o in enumerate(objs): m.w(ls + 4 * i, o)
        m.w(0x833F1ECC, ls); m.w(0x833F1ED0, n)
        it = m.alloc(16); m.w(it, r.choice(classes + [0])); m.w(it + 4, -1); m.store(it + 8, 8, skip); return it, n
    it, n = both(layout); found = 0
    while True:
        compare(lib, 0x822C1E88, (it,), {}, 'objects')
        if ONE.r(it + 4) >= n and ONE.r(it + 4) < 1 << 31: break
        found += 1
    return n, found


WORDS = 'Bone Weapon None Human_Male BioPawn x X_ _5 a_0 a_01 A_1 a_123456789 a_1234567890 12 Root\u00e9 root\u00c9 \u0153uvre \u00ff \u0178 b__7 Long' .split()
def names_case(rnd, lib):
    text = lambda: rnd.choice(WORDS) + rnd.choice(('', '', '_%d' % rnd.randint(0, 30), rnd.choice('abC'), 'L' * rnd.choice((1, 100, 130))))
    def put(m, a, t):
        for i, c in enumerate(t + '\0'): m.store(a + 2 * i, 2, ord(c))
    for m in (ONE, TWO):
        m.begin(); allocator(m); m.w(0x833F6564, 1); m.m[0x8339C2C0:0x8339C2C0 + 16384] = bytes(16384)
        m.m[0x833F1E88:0x833F1E9C] = bytes(20)   # no names yet, and no memory for their entries
        t = []   # the usual table of CRC-32
        for i in range(256):
            c = i << 24
            for _ in range(8): c = u32(c << 1 ^ (0x04C11DB7 if c >> 31 else 0))
            t.append(c)
        for i, c in enumerate(t): m.w(0x833A02C0 + 4 * i, c)
    def narrow(g, f, m):   # WideCharToMultiByte(code page, flags, text, its length, out, bytes, ..)
        n = min(u32(g[6]), u32(g[8]))
        for i in range(n): m.store(u32(g[7]) + i, 1, m.load(u32(g[5]) + 2 * i, 2))
        g[3] = n
    lib.forget_names()
    fixed = {}   # texts among the constants of the program, which stay where they are and as they are
    stubs = {**heap_stubs(), 0x82C36F80: narrow}
    done = 0
    for _ in range(120):
        t = text(); at = HEAP + 0x3F0010
        if rnd.random() < 0.6:
            if t not in fixed:   # few places of the native table for all of them
                a = 0x82100000 + 0x2200 * len(fixed)
                while ((a >> 1) ^ (a >> 12)) & 0xFFF not in range(0x700, 0x704): a += 2
                fixed[t] = a
            at = fixed[t]
        args = (HEAP + 0x3F0000, at, rnd.choice((0, 0, 0, 5)), rnd.choice((0, 1, 1, 2)), rnd.choice((0, 1, 1)))
        for m in (ONE, TWO): put(m, at, t)
        compare(lib, 0x8279C5E8, args, stubs, 'names %r' % t); done += 1
    return done, ONE.r(0x833F1E8C)


def copies_case(rnd, lib):
    random.seed(rnd.random())
    data = random.randbytes(0x3000)
    at = rnd.choice((HEAP + 0x100000, 0xA0100000, 0xE0100000, 0xFFCF0000))   # the heap and the views of physical memory
    for m in (ONE, TWO): m.begin(); m.m[at:at + len(data)] = data
    copied = 0
    for _ in range(24):
        n = rnd.choice((rnd.randint(0, 40), rnd.randint(0, 300), rnd.randint(0, 1500))); f = rnd.choice((0x82D55AA0, 0x82D51500, 0x82D55A00))
        odd = lambda: rnd.choice((0, 0, 4, 8, rnd.randint(0, 127)))
        a = at + 0x800 + odd(); b = rnd.choice((at + 0x1800 + odd(), at + 0x800 + odd(), a + rnd.randint(-40, 40)))
        args = (a, rnd.getrandbits(32) if f == 0x82D55A00 else b, n)
        one, two = compare(lib, f, args, {}, '%08X(%X, %X, %d)' % (f, *args), heap=(at, at + len(data)))
        assert u32(one) == u32(two) == a, 'what is returned'; copied += n
    return 24, copied


def bones_case(rnd, lib):
    """A skeleton, by itself or on another's bones, with controllers on some bones; composed, then made ready for the GPU."""
    random.seed(rnd.random())
    def number(m, a, v): m.store(a, 4, struct.unpack('>I', struct.pack('>f', v))[0])
    def layout(m):
        r = random; w = m.w; place = lambda: r.uniform(-300, 300); allocator(m)
        none = m.alloc(256); m.m[none:none + 256] = b'\xff' * 256   # the game's table for skeletons without controllers, made at its first use
        w(0x833FBCDC, none); w(0x833FBCE0, 256); w(0x833FBCE4, 256); w(0x833FBCE8, 1)
        def matrices(n):
            a = m.alloc(64 * n + 64)
            for i in range(n):
                for k in range(16): number(m, a + 64 * i + 4 * k, 0.0 if k in (3, 7, 11) else 1.0 if k == 15 else place() if k > 11 else r.uniform(-1, 1))
            return a
        def array(at, data, n): w(at, data); w(at + 4, n); w(at + 8, n)
        n = r.randint(1, 70); mesh = m.alloc(400); bones = m.alloc(68 * n)
        for i in range(n): w(bones + 68 * i + 56, r.randint(max(0, i - 6), i - 1) if i else 0)
        array(mesh + 124, bones, n); array(mesh + 172, matrices(n), n - (r.random() < 0.1))
        used = sorted(r.sample(range(n), r.randint(1, n))); ls = m.alloc(2 * n + 2); model = m.alloc(64); models = m.alloc(8)
        for i, b in enumerate(used): m.store(ls + 2 * i, 2, b)
        w(model + 24, ls); w(model + 28, len(used)); lod = r.randint(0, 1); w(models + 4 * lod, model); w(mesh + 160, models)
        c = m.alloc(1200); w(c + 496, mesh); space = matrices(n); array(c + 548, space, n)
        atoms = m.alloc(32 * n + 32); at = m.alloc(16); array(at, atoms, n); array(c + 560, atoms, n)
        for i in range(n):
            q = [r.gauss(0, 1) for _ in range(4)]; l = math.sqrt(sum(x * x for x in q))
            for k, x in enumerate([x / l for x in q] + [place(), place(), place(), r.choice((1.0, 1.0, r.uniform(0.3, 2)))]): number(m, atoms + 32 * i + 4 * k, x)
        need = sorted({*([0] if r.random() < 0.9 else []), *r.sample(range(n), r.randint(1, n))}); nd = m.alloc(n + 8)
        for i, b in enumerate(need): m.store(nd + i, 1, b)
        required = m.alloc(16); array(required, nd, len(need))
        seen = m.alloc(n + 8); array(c + 1120, seen, n)
        for i in range(n): m.store(seen + i, 1, r.random() < 0.9)
        if r.random() < 0.5:   # on another's bones
            other = m.alloc(1200); k = r.randint(1, 80); w(c + 584, other); array(other + 548, matrices(k), k)
            mp = m.alloc(4 * n); array(c + 588, mp, r.choice((n, n, n, n + 1)))
            for i in range(n): w(mp + 4 * i, r.choice((-1, r.randint(0, k - 1), r.randint(0, k - 1), r.randint(0, k + 2))))
        tree = m.alloc(400)   # some bones first, some with a controller
        if r.random() < 0.5:
            pr = m.alloc(n + 8)
            for i in range(n): m.store(pr + i, 1, r.choice((0, 0, 1)))
            array(tree + 208, HEAP, r.choice((0, 1, 2))); array(tree + 220, pr, r.choice((n, n, n, n // 2)))
        if r.random() < 0.7:
            which = m.alloc(n + 8); array(c + 660, which, n)
            for i in range(n): m.store(which + i, 1, r.choice((255,) * 9 + (0, 1, 2)))
        return c, at, required, lod, tree, space, n
    c, at, required, lod, tree, space, n = both(layout)
    for m in (ONE, TWO): m.controlled = []
    def controlled(g, f, m):   # sub_825399E0(component, atoms, bone, controller, for the controllers, tree): the bone turned and moved
        assert (u32(g[3]), u32(g[4]), u32(g[8])) == (c, at, tree); m.controlled.append((u32(g[5]), u32(g[6]), u32(g[7])))
        a = space + 64 * u32(g[5]) + 48; m.w(a, m.r(a) ^ 0x00100000)
    stubs = {**heap_stubs(), 0x825399E0: controlled}
    count = (ONE.r(required + 4), ONE.r(ONE.r(ONE.r(ONE.r(c + 496) + 160) + 4 * lod) + 28))
    # The same but for the last bits: the native code multiplies by the size in another order.
    worst = [0.0]
    def near(m):
        if m is ONE: return
        for i in range(16 * n):
            a, b = (struct.unpack('>f', x.m[space + 4 * i:space + 4 * i + 4])[0] for x in (ONE, TWO)); scale = 1.0 if i % 16 < 12 else 300.0
            assert math.isfinite(a) == math.isfinite(b), ('compose', i, a, b); d = abs(a - b) / max(scale, abs(a)); worst[0] = max(worst[0], d)
            if d > 3e-6: raise SystemExit(f'compose: bone {i // 16}, number {i % 16}: {a} {b}')
        TWO.m[space:space + 64 * n] = ONE.m[space:space + 64 * n]
    a, b = compare(lib, 0x8253A830, (c, at, required, 0x12345678, 0, tree), stubs, 'compose', tidy=near,
                   outside=range(0x833F9B40, 0x833F9B54, 4))   # constants of the function that makes a matrix, from its first use
    assert u32(a) == u32(b) == 1, ('compose: done by', a, b); assert ONE.controlled == TWO.controlled, 'the controllers'
    outs = []
    for m in (ONE, TWO): outs.append(m.alloc(16))
    compare(lib, 0x82555668, (outs[0], c, lod), stubs, 'for the GPU', outside=range(0x833F9B40, 0x833F9B54, 4))
    return count[0], count[1], len(ONE.controlled), round(worst[0] * 1e9)


def shadows_case(rnd, lib):
    """A character's mesh, bent for its shadow and bent again for the next light, then the shadow's volume for a light."""
    random.seed(rnd.random())
    def number(m, a, v): m.store(a, 4, struct.unpack('>I', struct.pack('>f', v))[0])
    V = {n: HOST + 0x3000 + 16 * i for i, n in enumerate(('relevance', 'level', 'bend', 'matrices', 'factory', 'draw'))}
    def layout(m):
        r = random; w = m.w; place = lambda: r.uniform(-100, 100); allocator(m)
        for i, v in enumerate((0x1F1F1F0C, 0x1F1F1F0D, 0x1F1F1F0E, 0x1F1F1F0F)): w(0x833DD7D0 + 4 * i, v)   # made when the program starts
        def matrices(n):
            a = m.alloc(64 * n + 64)
            for i in range(n):
                for k in range(16): number(m, a + 64 * i + 4 * k, 0.0 if k in (3, 7, 11) else 1.0 if k == 15 else place() if k > 11 else r.uniform(-1, 1))
            return a
        lod = r.randint(0, 1); model = m.alloc(256); bones = r.randint(1, 40); size = r.choice((28, 28, 32))
        parts = [(r.choice((0, 0, r.randint(1, 20))), r.randint(0, 60)) for _ in range(r.randint(1, 3))]; count = sum(map(sum, parts)) or 1
        if not sum(map(sum, parts)): parts = [(1, 0)]
        chunks = m.alloc(52 * len(parts)); at = 0; vertices = m.alloc(size * count + 16)
        for i, (rigid, soft) in enumerate(parts):
            c = chunks + 52 * i; k = r.randint(1, 30); ls = m.alloc(2 * k); w(c, at); w(c + 28, ls); w(c + 32, k); w(c + 36, k); w(c + 40, rigid); w(c + 44, soft)
            for j in range(k): m.store(ls + 2 * j, 2, r.randint(0, bones - 1))
            for j in range(rigid + soft):
                v = vertices + size * (at + j)
                for q in range(3): number(m, v + 4 * q, place())
                a, b, d = (r.choice((0, r.randint(0, 80))) for _ in range(3)); weights = (255 - a - b - d, a, b, d) if j >= rigid else (255, 0, 0, 0)
                for q in range(4): m.store(v + 20 + q, 1, r.randint(0, k - 1)); m.store(v + 24 + q, 1, weights[q])
            at += rigid + soft
        w(model + 12, chunks); w(model + 16, len(parts)); w(model + 132, count); w(model + 176, vertices); w(model + 180, size)
        n = r.choice((0, r.randint(1, 80), r.randint(1, 80))) if count > 2 else 0; idx = m.alloc(6 * n + 8)
        for i in range(n):   # three different corners: which way a triangle without a surface looks is chance
            for q, v in enumerate(r.sample(range(count), 3)): m.store(idx + 6 * i + 2 * q, 2, v)
        w(model + 104, idx); w(model + 108, 3 * n)
        e = r.randint(0, 120) if n else 0; edges = m.alloc(16 * e + 16)
        for i in range(e):
            for q, v in enumerate((r.randint(0, count - 1), r.randint(0, count - 1), r.randint(0, n - 1), r.choice((0xFFFFFFFF, *[r.randint(0, n - 1)] * 4)))): w(edges + 16 * i + 4 * q, v)
        w(model + 92, edges); w(model + 96, e)
        mesh = m.alloc(256); models = m.alloc(8); w(models + 4 * lod, model); w(mesh + 160, models)
        buffer = m.alloc(64); w(buffer + 24, 0x40000000 | 3); w(buffer + 28, r.getrandbits(32)); holder = m.alloc(16); w(holder + 8, buffer)
        level = m.alloc(64); w(level + 16 + 20, holder); w(level + 36, holder); levels = m.alloc(8); w(levels + 4 * lod, level)
        o, ov = m.alloc(128), m.alloc(64); w(o, ov); w(o + 24, mesh); w(o + 40, levels); w(o + 52, r.choice((0xFFFFFFFF, lod)))
        for at, f in ((32, V['factory']), (40, 0x8255BC98), (44, V['bend']), (52, V['level'])): w(ov + at, f)
        if r.random() < 0.5: w(o + 56, m.alloc(12 * count + 4)); w(o + 60, count); w(o + 64, count)
        dyn = m.alloc(32) if r.random() < 0.95 else 0; w(o + 68, dyn)
        if dyn: w(dyn + 4, matrices(bones)); w(dyn + 8, bones)
        proxy, pv = m.alloc(256), m.alloc(96); w(proxy, pv); w(pv + 44, V['relevance']); w(pv + 80, V['matrices']); w(proxy + 148, mesh); w(proxy + 152, o)
        draw, dv = m.alloc(16), m.alloc(16); w(draw, dv); w(dv, V['draw'])
        light = m.alloc(256)
        for q in range(3): number(m, light + 192 + 4 * q, r.uniform(-400, 400))
        number(m, light + 204, r.choice((0.0, 1.0)))
        gpu = m.alloc(32 * count + 64); spare = matrices(2)
        table = m.alloc(16); ib = m.alloc(64); res = m.alloc(64); data = m.alloc(2 * (6 * n + 6 * e) + 16)
        w(ib + 4, table); w(table + 4, 8); w(ib + 8, res); w(res + 24, 0x12345600)
        return dict(lod=lod, o=o, proxy=proxy, draw=draw, light=light, gpu=gpu, count=count, buffer=buffer, spare=spare, ib=ib, data=data, model=model, dyn=dyn, n=n, e=e,
                    group=r.randint(0, 3), shown=r.random() < 0.95, end=m.top)
    a = both(layout); heap = (HEAP, a['end']); note = lambda *x: (lambda g, f, m: m.calls.append((x[0], *[u32(g[i]) for i in x[1:]])))
    def lock(g, f, m):
        m.calls.append(('lock', *[u32(g[i]) for i in range(3, 11)], m.r(u32(g[1]) + 84))); g[3] = a['gpu']
    stubs = {**heap_stubs(), 0x82A7E880: lock, 0x82A7EB80: note('unlock', 3, 4, 5)}
    worst = [0.0]
    def near(m):   # the native code need not round each step alike
        if m is ONE: return
        at = ONE.r(a['o'] + 56)
        if at != TWO.r(a['o'] + 56) or not at: return
        for i in range(3 * a['count']):
            x, y = (struct.unpack('>f', q.m[at + 4 * i:at + 4 * i + 4])[0] for q in (ONE, TWO)); d = abs(x - y) / max(100.0, abs(x)); worst[0] = max(worst[0], d)
            if not d < 3e-6: raise SystemExit(f'bend: vertex {i // 3}, number {i % 3}: {x} {y}')
        for q in (ONE, TWO):
            for i in range(a['count']):
                if ONE.calls: assert q.m[a['gpu'] + 16 * i:a['gpu'] + 16 * i + 12] == q.m[at + 12 * i:at + 12 * i + 12] == q.m[a['gpu'] + 16 * (a['count'] + i):a['gpu'] + 16 * (a['count'] + i) + 12], 'the buffer'
        TWO.m[at:at + 12 * a['count']] = ONE.m[at:at + 12 * a['count']]
        for k in (0, 1):
            for i in range(a['count']): b = a['gpu'] + 16 * (k * a['count'] + i); TWO.m[b:b + 12] = ONE.m[b:b + 12]
    again, ready = random.choice((0, 1, 1)), random.random() < 0.95
    lib.next_frame()
    compare(lib, 0x8255BDE8, (a['o'], a['lod'], again, int(ready), 0), stubs, 'bend', tidy=near, heap=heap)
    bent = len(ONE.calls) > 0
    # For the next light: the same without doing it; after a change of the bones, or in the next frame, it is done.
    if bent:
        for change in random.sample(('none', 'bones', 'frame'), 2):
            if change == 'bones':
                for m in (ONE, TWO): m.w(m.r(a['dyn'] + 4) + 48, 0x42C80000 + random.Random(a['count']).getrandbits(20))
            if change == 'frame': lib.next_frame()
            for m in (ONE, TWO): m.calls = []
            before = bytes(TWO.m[a['gpu']:a['gpu'] + 32 * a['count']])
            def same(m):
                if m is TWO and change == 'none': assert not TWO.done and before == TWO.m[a['gpu']:a['gpu'] + 32 * a['count']], 'done again'
                elif m is TWO: assert TWO.done, 'not done again'
                near(m)
            def quiet(g, f, m): lock(g, f, m); m.done = True; m.calls = []
            for m in (ONE, TWO): m.done = False
            compare(lib, 0x8255BDE8, (a['o'], a['lod'], 1, 1, 0), {**stubs, 0x82A7E880: quiet, 0x82A7EB80: lambda g, f, m: None}, 'bend: ' + change, tidy=same, heap=heap)
    # The volume.
    if not ONE.r(a['o'] + 56):
        for m in (ONE, TWO): m.w(a['o'] + 56, a['gpu'])
    for m in (ONE, TWO): m.calls = []
    def relevance(g, f, m): m.calls.append(('relevance', *[u32(g[i]) for i in (4, 5)])); g[3] = u32(g[3]); m.w(g[3], 0xFFFFFFFF if a['shown'] else 0)
    def transforms(g, f, m):
        m.calls.append(('matrices', u32(g[3]), u32(g[4])))
        for k, i in ((5, 0), (6, 64)): m.m[u32(g[k]):u32(g[k]) + 64] = m.m[a['spare'] + i:a['spare'] + i + 64]
    def create(g, f, m): m.calls.append(('create', *[u32(g[i]) for i in (4, 5, 6)])); m.w(u32(g[3]), a['ib'])
    def answer(name, value, *of):
        def f_(g, f, m): m.calls.append((name, *[u32(g[i]) for i in of])); g[3] = value
        return f_
    def drawn(g, f, m): m.calls.append(('draw', *[u32(g[i]) for i in (3, 4, 5, 7, 8, 9, 10)], bytes(m.m[u32(g[6]):u32(g[6]) + 64]), bytes(m.m[a['data']:a['data'] + 6 * u32(g[8])]))); m.drawn = u32(g[8])
    for m in (ONE, TWO): m.drawn = 0
    compare(lib, 0x8254C078, (a['proxy'], a['draw'], 0x11110000, a['light'], a['group']), {**heap_stubs(),
            V['relevance']: relevance, V['level']: answer('level', a['lod'], 3), V['bend']: answer('bend', 0, 3, 4, 5, 6, 7), V['matrices']: transforms,
            V['factory']: answer('factory', 0x22220000, 3, 4), V['draw']: drawn, 0x827CF6F0: create, 0x827CF898: answer('lock', a['data'], 3, 4),
            0x82A7EB80: note('unlock', 3, 4, 5), 0x822C9338: note('release', 3)}, 'volume', heap=heap)
    return a['count'] if bent else 0, ONE.drawn, a['n'] + a['e'], round(worst[0] * 1e9)


def sound_case(rnd, lib):
    """The sound engine's loops: a channel added to the mix, and a piece of a sound at another speed, piece after piece as
    the engine asks. The numbers may differ in the last bit."""
    random.seed(rnd.random()); single = lambda x: struct.unpack('>f', struct.pack('>f', x))[0]
    worst = [0.0]
    def floats(at, n, size):
        def near(m):
            if m is ONE: return
            x, y = (struct.unpack('>%df' % n, q.m[at:at + 4 * n]) for q in (ONE, TWO))
            for i in range(n):
                d = abs(x[i] - y[i]); worst[0] = max(worst[0], d)
                if not d <= size * 1.3e-7: raise SystemExit(f'sound: number {i} of {n}: {x[i]} {y[i]}')
            TWO.m[at:at + 4 * n] = ONE.m[at:at + 4 * n]
        return near
    if random.random() < 0.4:
        frames = random.choice((0, 7, 16, 256, 1024, random.randint(1, 1024)))
        def layout(m):
            a = [m.alloc(4200) for _ in range(2)]
            for p in a: m.m[p:p + 4160] = struct.pack('>1040f', *[random.uniform(-1, 1) for _ in range(1040)])
            this = m.alloc(32); m.store(this + 8, 2, frames); return this, *a
        this, src, dst = both(layout); volume, step = random.choice((0.0, 1.0, random.random())), random.choice((0.0, 0.0, random.uniform(-1, 1) / 1024))
        compare(lib, 0x82E40AD0, (this, src, dst), {}, 'mix', heap=(HEAP, ONE.top), tidy=floats(dst, 1040, 4), fargs=(single(volume), single(step)))
        return 1, 0, 0, round(worst[0] * 1e9)
    channels = random.choice((1, 1, 2)); room = random.choice((1024, 256, random.randint(1, 1024))); have = random.choice((random.randint(1, 1500), random.randint(1, 20)))
    speed = random.choice((random.randint(1, 1 << 15), random.randint(1 << 15, 1 << 17), random.randint(1 << 15, 1 << 17), 1 << 16, random.randint(1 << 17, 1 << 20)))
    def layout(m):
        data = m.alloc(2 * channels * (have + 1)); m.m[data:data + 2 * channels * have] = random.randbytes(2 * channels * have)
        out = m.alloc(4 * channels * 1024 + 16, random.choice((4, 16))); i, o, st = m.alloc(32), m.alloc(32), m.alloc(64)
        m.w(i, data); m.store(i + 12, 2, have); m.store(i + 14, 2, have); m.w(o, out); m.store(o + 12, 2, 1024)
        m.store(st, 4, random.getrandbits(32)); m.w(st + 32, random.choice((0, random.getrandbits(16)))); m.w(st + 36, speed)
        return data, out, i, o, st
    data, out, i, o, st = both(layout); calls = samples = 0
    for _ in range(4):   # until the sound or the room is used up; then more of it, or a new block
        before = ONE.r(st + 28)
        a, b = compare(lib, (0x82E4A188, 0x82E4A510)[channels - 1], (i, o, room, st), {}, f'speed {speed:X}, {channels} channels', heap=(HEAP, ONE.top), tidy=floats(out, 1024 * channels, 1))
        assert u32(a) == u32(b), ('what it says', a, b)
        calls += 1; samples += ONE.load(o + 14, 2) - before
        for m in (ONE, TWO):
            if u32(a) == 45: m.w(st + 28, 0); m.store(o + 14, 2, 0)
            if not m.load(i + 14, 2): m.w(st + 24, 0); m.store(i + 14, 2, have)
    return 0, calls, samples, round(worst[0] * 1e9)


def main():
    with tempfile.TemporaryDirectory() as t:
        so = os.path.join(t, 'native.dylib')
        sdk = subprocess.run(['xcrun', '--show-sdk-path'], capture_output=True, text=True).stdout.strip() if sys.platform == 'darwin' else ''
        inc = ['-isysroot', sdk, '-isystem', sdk + '/usr/include/c++/v1'] if sdk else []
        subprocess.run(['c++', *inc, '-I', os.path.join(HERE, 'stub'), '-std=c++20', '-O2', '-Wall', '-shared', '-fPIC', '-pthread', '-o', so,
                        os.path.join(HERE, 'native_test.cpp'), *[os.path.join(HERE, '../../../app/me2nx_src/me2nx_native_%s.cpp' % n) for n in ('bones', 'shadows', 'sound')]], check=True)
        lib = ctypes.CDLL(so); lib.native.argtypes = [ctypes.c_uint32, ctypes.c_void_p, ctypes.c_void_p]
        for name, case, say in (('purge', purge_case, '{} places, {} deleted; {} times gone on with in the next frame'),
                                ('objects', objects_case, '{} objects, {} found'), ('names', names_case, '{} lookups, {} names'),
                                ('copies', copies_case, '{} calls, {} bytes'),
                                ('bones', bones_case, '{} bones composed, {} for the GPU, {} by a controller; furthest apart, summed: {} billionths'),
                                ('shadows', shadows_case, '{} vertices bent, {} triangles of volumes from {} triangles and edges; furthest apart, summed: {} billionths'),
                                ('sound', sound_case, '{} channels mixed, {} pieces at another speed, {} samples; furthest apart, summed: {} billionths')):
            if A.only not in ('', name): continue
            end, seed, tot = time.time() + A.seconds, A.first, [0] * 4
            while time.time() < end:
                try: r = case(random.Random(seed), lib)
                except BaseException: print(f'{name}, case {seed}:', file=sys.stderr); raise
                for i, v in enumerate(r): tot[i] += v
                seed += 1
            print(f'{name}: {seed - A.first} cases, all the same; ' + say.format(*tot), flush=True)


if __name__ == '__main__':
    main()
