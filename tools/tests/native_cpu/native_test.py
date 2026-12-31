#!/usr/bin/env python3
"""The game's own PowerPC code against the native versions (app/me2nx_src/me2nx_native_cpu.cpp), on random data.

  python3 tools/tests/native_cpu/native_test.py [--image out/default_image.bin] [--seconds 15] [--only gc|purge|packer|objects|names|properties|copies|bones]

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
GLOBALS = (0x82E80000, 0x82ED0000)
u32 = lambda v: v & 0xFFFFFFFF


class Reg(ctypes.Union): _fields_ = [('u64', ctypes.c_uint64), ('f64', ctypes.c_double)]
class Ctx(ctypes.Structure): _fields_ = [(n, Reg) for n in ('r1', 'r3', 'r4', 'r5', 'r6', 'r7', 'r8', 'r9', 'r10', 'f1')]
GAME = ctypes.CFUNCTYPE(None, ctypes.c_uint32, ctypes.POINTER(Ctx))


class Mem:
    """The console's 4 GB, of which only what is touched exists."""
    def __init__(s):
        s.m = mmap.mmap(-1, 4 << 30); s.address = ctypes.addressof(ctypes.c_char.from_buffer(s.m))
    def begin(s):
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


def compare(lib, address, args, stubs, what, limit=3_000_000, outside=(), tidy=lambda m: None, again=lambda m: False, heap=(HEAP, HEAP + SIZE)):
    """Runs the function both ways on ONE and TWO (laid out the same) and compares them."""
    regs = [0] * 32; regs[1] = STACK; regs[13] = 0x70020000
    for i, v in enumerate(args): regs[3 + i] = v
    a, _ = run(IMG, address, (), ONE, limit, (), {k: (lambda g, f, m, k=k, v=v: v(g, f, m)) for k, v in stubs.items()}, regs)
    ctx = Ctx(); ctx.r1.u64 = STACK
    for i, v in enumerate(args): getattr(ctx, 'r%d' % (3 + i)).u64 = v & (2**64 - 1)
    failed = []
    def game(addr, c):
        try:
            c = c.contents; g = [0] * 32; g[1] = c.r1.u64; g[13] = 0x70020000
            for i in range(3, 11): g[i] = getattr(c, 'r%d' % i).u64
            f = [0.0] * 32; f[1] = c.f1.f64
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
            if d: raise SystemExit(f'{what}: {len(d)} bytes differ, the first at {d[0]:08X}: {x[d[0]-lo]:02X} {y[d[0]-lo]:02X}')
    return a, ctx.r3.u64


def both(layout):
    """The same layout in both memories."""
    state = random.getstate(); ONE.begin(); a = layout(ONE); random.setstate(state); TWO.begin(); b = layout(TWO)
    assert a == b; return a


def heap_stubs():
    def realloc(g, f, m):   # sub_822100F8(pointer, bytes, align), outside the compared heap
        m.big = getattr(m, 'big', 0x60000000); new = m.big; m.big += (u32(g[4]) + 64) & ~15
        if g[3] and g[4]: n = min(u32(g[4]), 65536); m.m[new:new + n] = m.m[u32(g[3]):u32(g[3]) + n]
        g[3] = new if g[4] else 0
    return {0x822100F8: realloc, 0x82210150: lambda g, f, m: None}


def gc_case(rnd, lib):
    OWN, KILL = HOST, HOST + 16
    random.seed(rnd.random())
    def layout(m):
        r = random; w = m.w
        vts = []
        for kill, refs in ((0x822419B8, 0x823621D0), (0x822419B8, OWN), (0x8225C188, 0x823621D0), (0x8244C768, 0x823621D0), (KILL, 0x823621D0)):
            v = m.alloc(256); w(v + 40, HOST + 64); w(v + 56, kill); w(v + 216, refs); vts.append(v)
        n_cls, n_obj = r.randint(2, 9), r.choice((r.randint(20, 160), r.randint(20, 160), 900))
        classes = [m.alloc(400) for _ in range(n_cls)]; objs = [m.alloc(r.choice((700, 704, 720))) for _ in range(n_obj)]
        every = classes + objs; r.shuffle(every)
        pick = lambda: r.choice(every) if r.random() < 0.6 else 0
        def fill_array(at, n):
            d = m.alloc(4 * n + 4, 4); w(at, d); w(at + 4, n)
            for i in range(n): w(d + 4 * i, pick())
        layouts = []
        for c in classes:   # the token stream, as Unreal builds it: (type, offset, levels left), sizes, skips
            toks, fields, off = [], [], 140
            for _ in range(r.randint(0, 9)):
                k = r.choice((1, 1, 1, 2, 3, 3, 4, 4, 5, 7))
                if k in (1, 2): toks.append((k, off, 0)); fields.append((k, off)); off += r.choice((4, 8, 60))
                elif k in (3, 7): toks.append((k, off, 0)); fields.append((k, off)); off += 12
                elif k == 5:
                    cnt = r.randint(1, 4); toks += [(5, 0, 0), 8, cnt, (1, off, 1)]; fields.append((5, off, 8, cnt)); off += 8 * cnt
                elif r.random() < 0.5:   # an array of {object, array of objects}
                    toks += [(4, off, 0), 24, ('skip', 3, 0), (1, 0, 0), (3, 4, 1)]; fields.append((4, off, 24, 'one')); off += 12
                else:                    # an array of {object, array of {object}}
                    toks += [(4, off, 0), 24, ('skip', 6, 1), (1, 0, 0), (4, 4, 0), 8, ('skip', 2, 0), (1, 4, 2)]
                    fields.append((4, off, 24, 'nested')); off += 12
                if off > 560: break
            toks.append((6, 0, 0)); t = m.alloc(4 * len(toks) + 4, 4)
            for i, k in enumerate(toks):
                w(t + 4 * i, k if isinstance(k, int) else k[2] << 24 | k[1] if k[0] == 'skip' else k[2] << 24 | k[0] << 16 | k[1])
            w(c + 352, t); layouts.append(fields)
        none = m.alloc(8); w(none, 6 << 16); layouts[0] = []; w(classes[0] + 352, none)
        for c in classes: w(c, vts[0]); w(c + 52, classes[0]); w(c + 4, 5)
        for at_, o in enumerate(objs):
            ci = r.randrange(n_cls); v = r.choice((0, 0, 0, 0, 1, 2, 2, 3, 3, 4)); own = v == 1
            w(o, vts[v]); w(o + 4, r.choice((7, 7, 7, -1))); w(o + 52, classes[ci])
            if v == 2: w(o + 132, r.choice((0, 0, 0x10000000)))
            if v == 3: w(o + 68, r.choice(objs[:at_] + [0]))   # its owner: never in a circle, the game's code would not end
            for fl in layouts[ci]:
                k, at = fl[0], o + fl[1]
                if k in (1, 2): w(at, pick())
                elif k == 7: w(at, pick()); w(at + 4, 0x1234); w(at + 8, 0x77)
                elif k == 3: fill_array(at, r.choice((0, 0, 1, 5, 40)))
                elif k == 5:
                    for i in range(fl[3]): w(at + i * fl[2], pick())
                else:
                    n = r.choice((0, 1, 3)); d = m.alloc(fl[2] * n + 4, 4); w(at, d); w(at + 4, n)
                    for i in range(n):
                        e = d + i * fl[2]; w(e, pick())
                        if fl[3] == 'one': fill_array(e + 4, r.choice((0, 2)))
                        else:
                            q = r.choice((0, 0, 2)); dd = m.alloc(8 * q + 4, 4); w(e + 4, dd); w(e + 8, q)
                            for j in range(q): w(dd + 8 * j + 4, pick())
            if own:
                n = r.randint(0, 6); w(o + 640, n)
                for i in range(n): w(o + 644 + 4 * i, r.choice(every))
        keep = r.choice((0, 1 << 5, 1 << 58, 0xFFFFFFFFFFFFFFFF))
        for o in every:
            f = r.getrandbits(8) & ~(1 << 5)
            for p, b in ((0.06, 14), (0.06, 5), (0.06, 58), (0.12, 61), (0.5, 12), (0.1, 15)):
                if r.random() < p: f |= 1 << b
            m.store(o + 8, 8, f)
        ls = every + [0] * r.randint(0, 5); r.shuffle(ls); glist = m.alloc(4 * len(ls) + 64, 4)
        for i, o in enumerate(ls): w(glist + 4 * i, o)
        low, high = (min(objs), min(objs) + 2000) if r.random() < 0.5 else (0, 0)
        for a, v in ((0x82EC12E0, glist), (0x82EC12E4, len(ls)), (0x82EAE9E8, r.randint(0, 3)), (0x82EAE9F0, low), (0x82EAE9F4, high),
                     (0x82EAE9D8, r.choice((0, 0, 1))), (0x82EAE9E0, r.choice((0, 0, 1))), (0x82EAA0AC, r.choice((0, objs[0]))), (0x82EAE954, 77)): w(a, v)
        w(vts[0] + 12, HOST + 80); [w(v + 12, HOST + 80) for v in vts]
        for i in range(10):
            w(0x82E87454 + 4 * i, r.choice((0, HOST + 96 + 4 * i))); w(0x82E8742C + 4 * i, r.choice((0, HOST + 160 + 4 * i)))
        return keep, classes[0], r.choice((0, 0, 1)), len(every), every
    keep, class0, full, n, every = both(layout)
    def own_code(g, f, m):   # an AddReferencedObjects: adds through the game's own helper
        o, arr = u32(g[3]), u32(g[4]); assert m.r(arr + 12) == o
        for i in range(m.r(o + 640)):
            t = m.r(o + 644 + 4 * i); h = m.r(t + 8)
            if h & 2:
                m.w(t + 8, h & ~2); m.w(0x70040000, t); sub = list(g); sub[3], sub[4] = arr, 0x70040000
                run(IMG, 0x824BF0C0, (), m, 4000, (), stubs, sub)
    def build(g, f, m): a = u32(g[3]) + 12; assert m.r(a) & 0x1000 == 0; m.w(a, m.r(a) | 0x1000)
    note = lambda name: lambda g, f, m: m.calls.append((name, u32(g[3])))
    stubs = {**heap_stubs(), 0x82210A50: lambda g, f, m: g.__setitem__(3, class0), 0x82303830: build, OWN: own_code,
             KILL: lambda g, f, m: g.__setitem__(3, int(m.r(u32(g[3]) + 640) & 1 or m.r(u32(g[3]) + 8) >> 29 & 1)),
             HOST + 64: note('destroy'), HOST + 80: note('listener'), 0x822FE7B0: lambda g, f, m: m.calls.append(('after full',)),
             0x823029B8: lambda g, f, m: m.calls.append(('purge', u32(g[3]), f[1], m.r(0x82EAA088), m.r(0x82EAE9E0))),
             0x828113C0: lambda g, f, m: None}
    for i in range(10):
        for b in (96, 160): stubs[HOST + b + 4 * i] = lambda g, f, m, k=(b, i): m.calls.append(k + (m.r(0x82EAA088),))
    lib.set_helpers(3)
    compare(lib, 0x82302CF0, (keep, full), stubs, 'garbage collection')
    return n, sum(ONE.load(o + 8, 8) >> 33 & 1 for o in every), sum(c[0] == 'destroy' for c in ONE.calls), lib.gc_threads() > 1


def purge_case(rnd, lib):
    """The deletion after a collection. With a limit the clock of the game's code stands still, so it does everything in
    one call; the native code, whose stand-ins for the objects' own functions take their time, in as many as it needs."""
    READY, FINISH, DELETE = HOST, HOST + 16, HOST + 32
    random.seed(rnd.random()); slow = random.random() < 0.3
    def layout(m):
        r = random; w = m.w; v = m.alloc(64); w(v + 44, READY); w(v + 48, FINISH); w(v + 8, DELETE)
        n = r.choice((0, 1, 12, 12)) if slow else r.choice((r.randint(0, 40), 700)); share = r.choice((0.05, 0.5, 1))
        objs = [m.alloc(32) for _ in range(n)]; ls = objs + [0] * r.choice((0, 3, 200)); r.shuffle(ls); glist = m.alloc(4 * len(ls) + 64, 4)
        for i, o in enumerate(ls):
            w(glist + 4 * i, o)
            if o:
                f = r.getrandbits(64) & ~(1 << 33 | 1 << 16) | (r.random() < share) << 33 | (r.random() < 0.1) << 16
                w(o, v); w(o + 4, i if r.random() < 0.9 else 0xFFFFFFFF); m.store(o + 8, 8, f); w(o + 16, r.choice((0, 0, 0, 1, 3))); w(o + 20, i)
        first = r.randint(0, min(3, len(ls))); half = r.random() < 0.3
        for a, x in ((0x82EC12E0, glist), (0x82EC12E4, len(ls)), (0x82EAE9E8, first), (0x82EAE9E0, r.random() < 0.9), (0x82EAE9DC, half),
                     (0x82EAE9E4, r.randint(0, len(ls)) if half else first), (0x82EAC8C8, r.choice((0, 1))), (0x82EAE950, 5), (0x82EAE954, 7),
                     (0x82EC52B4, r.randint(0, 99)), (0x82EAA09C, r.choice((0, 1))), (0x82EAC8E4, 0), (0x82EAE9D8, half)): w(a, int(x))
        return len(ls), slow or r.random() < 0.5
    n, timed = both(layout)
    note = lambda m, name, o: m.calls.append((name, o, m.r(0x82EAA088), m.r(0x82EAA09C), m.r(0x82EAC8E4), m.r(o + 12)))
    def rest(m):
        if slow and m is TWO: time.sleep(0.0007)
    def ready(g, f, m):
        o = u32(g[3]); note(m, 'ready', o); left = m.r(o + 16); g[3] = int(left == 0); rest(m)
        if left: m.w(o + 16, left - 1)
    def finish(g, f, m): note(m, 'finish', u32(g[3])); rest(m)
    def delete(g, f, m):   # as ~UObject: its place in the list is empty afterwards
        o = u32(g[3]); assert g[4] == 1; note(m, 'delete', o); m.w(m.r(0x82EC12E0) + 4 * m.r(o + 20), 0); rest(m)
    calls = [0]
    def going(m): more = m.r(0x82EAE9E0) != 0; calls[0] += more; return more
    compare(lib, 0x823029B8, (int(timed),), {READY: ready, FINISH: finish, DELETE: delete, 0x828113C0: lambda g, f, m: m.store(u32(g[3]), 8, 0)},
            'deletion', again=going)
    return n, sum(c[0] == 'delete' for c in ONE.calls), calls[0]


def pack_case(rnd, lib):
    P, RECTS, ANCH, VT, TEX, OUT = HEAP + 0x100, HEAP + 0x10000, HEAP + 0x80000, HEAP + 0x200, HEAP + 0x300, HEAP + 0x400
    tw, th = rnd.choice(((64, 64), (64, 64), (70, 100), (128, 64), (200, 130)))
    room = rnd.choice((5, 9999))
    for m in (ONE, TWO):
        m.begin(); w = m.w; w(P, TEX); w(TEX, VT); w(VT + 20, HOST); w(VT + 28, HOST + 16)
        w(P + 20, RECTS); w(P + 24, 0); w(P + 28, room); w(P + 36, ANCH); w(P + 40, 1); w(P + 44, room)
    def grow(at):   # the game's own resize; only where the memory comes from is left out: a list stays where it is
        def f_(g, f, m): m.w(u32(g[3]) + 12, max(u32(g[4]), 8)); m.w(u32(g[3]) + 4, at)
        return f_
    def free(g, f, m): m.m[ANCH:ANCH + 0x10000] = bytes(0x10000)   # what freed memory holds is not compared
    def move(g, f, m): d, s_, n = (u32(g[i]) for i in (3, 4, 5)); m.m[d:d + n] = bytes(m.m[s_:s_ + n])
    stubs = {HOST: lambda g, f, m: g.__setitem__(3, tw), HOST + 16: lambda g, f, m: g.__setitem__(3, th),
             0x82B65AC0: grow(RECTS), 0x82B74BD8: grow(ANCH), 0x82AC5400: move, 0x82B50420: free}
    def tidy(m):   # behind a list's last entry is whatever was moved away from there
        n = m.r(P + 40); m.m[ANCH + 8 * n:ANCH + 0x10000] = bytes(0x10000 - 8 * n)
    # A font asks for the same few sizes again and again, long after the first did not fit: tall, wide, small ones.
    side = lambda: rnd.randint(1, rnd.choice((6, 16, 30, 60)))
    sizes = [(side(), side()) for _ in range(rnd.randint(4, 14))] + [(rnd.randint(0, 9), rnd.randint(0, 9))]
    sizes += [(rnd.randint(tw * 6 // 10, tw), rnd.randint(2, 12)) for _ in range(3)] + [(rnd.randint(2, 12), rnd.randint(th * 6 // 10, th)) for _ in range(3)]
    placed = full = 0
    for _ in range(rnd.randint(10, 120)):
        gw, gh = rnd.choice(sizes)
        # how much room a list has may differ (the game gives some back, the hook does not): not part of the comparison
        a, b = compare(lib, 0x82B5FE38, (P, OUT, OUT + 4, gw, gh), stubs, 'packer', outside=(P + 28, P + 44), tidy=tidy)
        assert a & 0xFF == b & 0xFF, ('placed', a, b)
        placed += b & 1; full += not b & 1
        if not b & 1 and rnd.random() < 0.02:
            for m in (ONE, TWO): m.w(P + 24, 0); m.w(P + 40, 1); m.w(ANCH, 0); m.w(ANCH + 4, 0)
    return placed, full


def objects_case(rnd, lib):
    random.seed(rnd.random())
    def layout(m):
        r = random; classes = [m.alloc(80) for _ in range(12)]
        for i, c in enumerate(classes): m.w(c + 60, r.choice(classes[:i]) if i and r.random() < 0.8 else 0)
        n = r.randint(0, 200); objs = [m.alloc(64) if r.random() < 0.95 else 0 for _ in range(n)]
        for o in objs:
            if o:
                m.w(o + 52, r.choice(classes + [0])); f = r.getrandbits(8)
                for p, b in ((0.2, 33), (0.2, 42), (0.2, 32), (0.2, 61)): f |= (r.random() < p) << b
                m.store(o + 8, 8, f)
        ls = m.alloc(4 * n + 4)
        for i, o in enumerate(objs): m.w(ls + 4 * i, o)
        m.w(0x82EC12E0, ls); m.w(0x82EC12E4, n); m.w(0x82EAC8CC, r.choice((0, 1)))
        it = m.alloc(16); m.w(it, r.choice(classes + [0])); m.w(it + 4, -1); return it, n
    it, n = both(layout); found = 0
    while True:
        compare(lib, 0x82210970, (it,), {}, 'objects')
        if ONE.r(it + 4) >= n and ONE.r(it + 4) < 1 << 31: break
        found += 1
    return n, found


WORDS = 'Bone Weapon None Human_Male BioPawn x X_ _5 a_0 a_01 A_1 a_123456789 a_1234567890 12 Root\u00e9 root\u00c9 \u0153uvre \u00ff \u0178 b__7 Long' .split()
def names_case(rnd, lib):
    text = lambda: rnd.choice(WORDS) + rnd.choice(('', '', '_%d' % rnd.randint(0, 30), rnd.choice('abC'), 'L' * rnd.choice((1, 100, 130))))
    def put(m, a, t):
        for i, c in enumerate(t + '\0'): m.store(a + 2 * i, 2, ord(c))
    for m in (ONE, TWO):
        m.begin(); m.w(0x82EC52B0, 1); m.m[0x82E98098:0x82E98098 + 16384] = bytes(16384)
        t = []   # the usual table of CRC-32
        for i in range(256):
            c = i << 24
            for _ in range(8): c = u32(c << 1 ^ (0x04C11DB7 if c >> 31 else 0))
            t.append(c)
        for i, c in enumerate(t): m.w(0x82E97C98 + 4 * i, c)
    def make(g, f, m):   # sub_8238D748: a new entry, the first of its chain
        s_ = u32(g[3]); n = 0
        while m.load(s_ + 2 * n, 2): n += 1
        e = m.alloc(18 + 2 * n); m.w(e, g[4]); m.w(e + 12, g[6]); m.m[e + 16:e + 18 + 2 * n] = m.m[s_:s_ + 2 * n + 2]; g[3] = e
    lib.forget_names()
    fixed = {}   # texts among the constants of the program, which stay where they are and as they are
    count = {id(ONE): 0, id(TWO): 0}
    def index(g, f, m): g[3] = count[id(m)]; count[id(m)] += 1
    names = HEAP + 0x300000
    stubs = {**heap_stubs(), 0x8238D748: make, 0x823894D8: lambda g, f, m: None, 0x82210298: index}
    for m in (ONE, TWO): m.w(0x82EC2608, names)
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
        compare(lib, 0x82389648, args, stubs, 'names %r' % t); done += 1
    return done, count[id(ONE)]


def properties_case(rnd, lib):
    """Classes with parents, components and structures; the list of each asked for again and again, by several objects, into
    arrays with something in them, and classes that go and leave their place to others."""
    random.seed(rnd.random())
    PROPERTY, STRUCTURE, PARENT = HOST + 0x1000, HOST + 0x1010, HOST
    text = lambda m, a: m.texts[u32(a)] if a else ''
    def say(m, a, t):   # an FString at `a` whose text is known by its address alone
        at = 0x50000000 + 16 * len(m.texts); m.texts[at] = t; m.w(a, at); m.w(a + 4, len(t) + 1); m.w(a + 8, len(t) + 1); return a
    def to_string(g, f, m): m.made += 1; g[3] = say(m, u32(g[3]), 'n%X_%d' % (m.r(u32(g[4])), m.r(u32(g[4]) + 4)))
    def joined(g, f, m): g[3] = say(m, u32(g[3]), text(m, g[5]) + '.' + text(m, g[6]))
    def init(g, f, m):
        t = text(m, g[4]); m.w(u32(g[3]), sum((i + 1) * ord(c) * 7919 for i, c in enumerate(t)) & 0xFFFFFF); m.w(u32(g[3]) + 4, len(t))
    stubs = {**heap_stubs(), 0x82389790: to_string, 0x82210490: lambda g, f, m: say(m, u32(g[3]), 'none'), 0x822F68F8: joined,
             0x82389648: init, 0x822105C8: lambda g, f, m: None, PARENT: lambda g, f, m: g.__setitem__(3, m.r(u32(g[3]) + 60)),
             0x82267B38: lambda g, f, m: g.__setitem__(3, PROPERTY), 0x82267A48: lambda g, f, m: g.__setitem__(3, STRUCTURE)}
    def layout(m):
        r = random; w = m.w; m.texts, m.made = {}, 0
        w(STRUCTURE + 60, PROPERTY); w(PROPERTY + 60, 0)
        table = m.alloc(400); w(table + 304, PARENT); other = m.alloc(80); w(other + 60, 0)
        def fill(c, structures, parent):   # a class or a structure, with its properties
            first = last = 0
            for _ in range(r.randint(0, 7)):
                p = m.alloc(140); kind = r.choice((PROPERTY, PROPERTY, STRUCTURE if structures else PROPERTY, other))
                w(p + 52, kind); w(p + 4, r.choice((r.randint(0, 99), r.randint(0, 99), -1))); w(p + 44, r.randint(1, 0xFFFF)); w(p + 48, r.randint(0, 2))
                m.store(p + 76, 8, r.getrandbits(33) | (r.random() < 0.6) << 33 | r.getrandbits(8) << 34)
                if kind == STRUCTURE: w(p + 128, r.choice(structures))
                if last: w(last + 64, p)
                else: first = p
                last = p
            w(c, table); w(c + 4, r.randint(0, 99999)); w(c + 44, r.randint(1, 0xFFFF)); w(c + 48, 0); w(c + 60, parent); w(c + 76, first)
        structures = []
        for _ in range(3): s_ = m.alloc(140); fill(s_, [], r.choice((0, *structures))); structures.append(s_)
        classes, objects = [], []
        for _ in range(r.randint(2, 6)):
            c = m.alloc(400); fill(c, structures, r.choice((0, *classes))); n = r.choice((0, 0, r.randint(1, 3))); d = m.alloc(16 * n + 4)
            for i in range(n):
                w(d + 16 * i + 4, r.randint(1, 0xFFFF)); w(d + 16 * i + 8, 0); o = m.alloc(80) if classes and r.random() < 0.8 else 0
                w(d + 16 * i + 12, o)
                if o: w(o + 52, r.choice(classes))
            w(c + 296, d); w(c + 300, n); classes.append(c)
        for _ in range(8): o = m.alloc(80); w(o + 52, r.choice((*classes, *classes, 0))); objects.append(o)
        return classes, objects, m.alloc(12), table
    if rnd.random() < 0.2: lib.forget_properties()
    classes, objects, out, _ = both(layout)
    names = 0
    for step in range(24):
        if rnd.random() < 0.15:   # another class where one was, told apart by one of the things looked at
            c = rnd.choice(classes); at, v = rnd.choice(((4, rnd.randint(100000, 200000)), (44, rnd.randint(0x10000, 0x20000)), (60, 0), (76, 0), (300, 0)))
            for m in (ONE, TWO):
                m.w(c + at, v)
                for o in classes:   # those made from it go with it
                    if o != c: m.w(o + 4, rnd.randint(300000, 400000) if m is ONE else ONE.r(o + 4))
        had = rnd.choice((0, 0, rnd.randint(1, 5)))
        for m in (ONE, TWO):
            d = 0x58000000 + 0x1000 * step; m.w(out, d if had else 0); m.w(out + 4, had); m.w(out + 8, had)
            for i in range(had): m.store(d + 8 * i, 8, 0x1234567 * (i + 1))
        compare(lib, 0x8244BD40, (rnd.choice(objects), out), stubs, 'properties', outside=(out, out + 8))
        n = ONE.r(out + 4); one, two = (m.m[m.r(out):m.r(out) + 8 * n] for m in (ONE, TWO))
        assert one == two and TWO.r(out + 8) >= n, ('the names', step, one, two); names += n
    return 24, names, ONE.made, TWO.made


def copies_case(rnd, lib):
    random.seed(rnd.random())
    data = random.randbytes(0x3000)
    at = rnd.choice((HEAP + 0x100000, 0xA0100000, 0xE0100000, 0xFFCF0000))   # the heap and the views of physical memory
    for m in (ONE, TWO): m.begin(); m.m[at:at + len(data)] = data
    copied = 0
    for _ in range(24):
        n = rnd.choice((rnd.randint(0, 40), rnd.randint(0, 300), rnd.randint(0, 1500))); f = rnd.choice((0x82AC4AF0, 0x82AC5400, 0x82AC4A50))
        odd = lambda: rnd.choice((0, 0, 4, 8, rnd.randint(0, 127)))
        a = at + 0x800 + odd(); b = rnd.choice((at + 0x1800 + odd(), at + 0x800 + odd(), a + rnd.randint(-40, 40)))
        args = (a, rnd.getrandbits(32) if f == 0x82AC4A50 else b, n)
        one, two = compare(lib, f, args, {}, '%08X(%X, %X, %d)' % (f, *args), heap=(at, at + len(data)))
        assert u32(one) == u32(two) == a, 'what is returned'; copied += n
    return 24, copied


def bones_case(rnd, lib):
    """A skeleton, by itself or on another's bones, with controllers on some bones; composed, then made ready for the GPU."""
    random.seed(rnd.random())
    CHOSEN, MOVED, ALPHA = HOST, HOST + 16, HOST + 32
    def number(m, a, v): m.store(a, 4, struct.unpack('>I', struct.pack('>f', v))[0])
    def layout(m):
        r = random; w = m.w; place = lambda: r.uniform(-300, 300)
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
        world, level, actors, info = (m.alloc(800) for _ in range(4))
        w(0x82EAEA94, world); w(world + 84, level); w(level + 60, actors); w(actors, info); number(m, info + 740, 50.0)
        c = m.alloc(1200); w(c + 640, mesh); number(m, c + 608, r.choice((50.0, 49.5, 49.0, 20.0)))
        array(c + 684, matrices(n), n); atoms = m.alloc(32 * n); at = m.alloc(16); array(at, atoms, n)
        for i in range(n):
            q = [r.gauss(0, 1) for _ in range(4)]; l = math.sqrt(sum(x * x for x in q))
            for k, x in enumerate([x / l for x in q] + [place(), place(), place(), r.choice((1.0, 1.0, r.uniform(0.3, 2)))]): number(m, atoms + 32 * i + 4 * k, x)
        need = sorted({0, *r.sample(range(n), r.randint(1, n))}); nd = m.alloc(n + 8)
        for i, b in enumerate(need): m.store(nd + i, 1, b)
        required = m.alloc(16); array(required, nd, len(need))
        if r.random() < 0.5:   # on another's bones
            other = m.alloc(1200); k = r.randint(1, 80); w(c + 720, other); array(other + 684, matrices(k), k)
            mp = m.alloc(4 * n); array(c + 724, mp, r.choice((n, n, n, n + 1)))
            for i in range(n): w(mp + 4 * i, r.choice((-1, r.randint(0, k - 1), r.randint(0, k - 1), r.randint(0, k + 2))))
        if r.random() < 0.7:   # an animation tree, some bones first, some with a controller
            tree = m.alloc(400); w(c + 648, tree); w(c + 840, r.random() < 0.1); w(c + 868, r.choice((0, 0x40000000)))
            if r.random() < 0.5:
                pr = m.alloc(n + 8)
                for i in range(n): m.store(pr + i, 1, r.choice((0, 0, 1)))
                array(tree + 200, HEAP, r.choice((0, 1, 2))); array(tree + 208, pr, r.choice((n, n, n, n // 2)))
            if r.random() < 0.7:
                which = m.alloc(n + 8); array(c + 792, which, n)
                vt = m.alloc(400); w(vt + 288, CHOSEN); w(vt + 292, MOVED); w(vt + 296, ALPHA); w(vt + 320, ALPHA)
                ctl = [m.alloc(160) for _ in range(3)]; ls2 = m.alloc(16 * 3); array(tree + 232, ls2, 3)
                for i, x in enumerate(ctl): w(x, vt); number(m, x + 68, r.choice((0.0, 1.0, 1.0))); w(ls2 + 16 * i + 8, x)
                if r.random() < 0.3: w(ctl[0] + 124, ctl[1])
                for i in range(n): m.store(which + i, 1, r.choice((255,) * 9 + (0, 1, 2)))
        return c, at, required, lod
    c, at, required, lod = both(layout)
    for m in (ONE, TWO): m.controlled = 0
    def chosen(g, f, m):   # the bone alone: an array of one number
        a = m.alloc(4); m.w(a, g[4]); m.w(u32(g[6]), a); m.w(u32(g[6]) + 4, 1); m.w(u32(g[6]) + 8, 1); m.controlled += 1
    def moved(g, f, m):    # where it is, somewhat turned and moved
        a = m.alloc(64); s = m.r(u32(g[5]) + 684) + 64 * u32(g[4]); m.m[a:a + 64] = m.m[s:s + 64]
        m.w(a + 48, m.r(a + 48) ^ 0x00100000); m.w(u32(g[6]), a); m.w(u32(g[6]) + 4, 1); m.w(u32(g[6]) + 8, 1)
    def alpha(g, f, m): f[1] = [1.0, 0.25, 0.75][(u32(g[3]) >> 5) % 3]
    def nothing(g, f, m): pass
    stubs = {**heap_stubs(), CHOSEN: chosen, MOVED: moved, ALPHA: alpha, 0x82262ED8: nothing, 0x822711E8: nothing, 0x82248CC0: nothing,
             0x82AC4AF0: lambda g, f, m: m.m.__setitem__(slice(u32(g[3]), u32(g[3]) + g[5]), m.m[u32(g[4]):u32(g[4]) + g[5]])}
    count = (ONE.r(required + 4), ONE.r(ONE.r(ONE.r(ONE.r(c + 640) + 160) + 4 * lod) + 28))
    scratch = lambda m: None
    compare(lib, 0x824C2318, (c, at, required), stubs, 'compose', heap=(HEAP, min(ONE.top, HEAP + SIZE)), tidy=scratch)
    n_controlled = ONE.controlled; assert TWO.controlled == n_controlled
    for m in (ONE, TWO): m.big = 0x60000000; out = m.alloc(16); m.m[0x60000000:0x60002000] = bytes(0x2000)
    compare(lib, 0x826545D0, (out, c, lod), stubs, 'for the GPU')
    assert ONE.m[0x60000000:0x60002000] == TWO.m[0x60000000:0x60002000], 'the matrices for the GPU'
    return count[0], count[1], n_controlled


def main():
    with tempfile.TemporaryDirectory() as t:
        so = os.path.join(t, 'native.dylib')
        sdk = subprocess.run(['xcrun', '--show-sdk-path'], capture_output=True, text=True).stdout.strip() if sys.platform == 'darwin' else ''
        inc = ['-isysroot', sdk, '-isystem', sdk + '/usr/include/c++/v1'] if sdk else []
        subprocess.run(['c++', *inc, '-I', os.path.join(HERE, 'stub'), '-std=c++20', '-O2', '-Wall', '-shared', '-fPIC', '-pthread', '-o', so,
                        os.path.join(HERE, 'native_test.cpp'), os.path.join(HERE, '../../../app/me2nx_src/me2nx_native_bones.cpp')], check=True)
        lib = ctypes.CDLL(so); lib.native.argtypes = [ctypes.c_uint32, ctypes.c_void_p, ctypes.c_void_p]
        for name, case, say in (('gc', gc_case, '{} objects, {} unreachable, {} destroyed; {} passes with helpers'),
                                ('purge', purge_case, '{} places, {} deleted; {} times gone on with in the next frame'),
                                ('packer', pack_case, '{} rectangles placed, {} times no room'),
                                ('objects', objects_case, '{} objects, {} found'), ('names', names_case, '{} lookups, {} names'),
                                ('properties', properties_case, '{} lists, {} names; {} texts made by the game, {} with the lists kept'),
                                ('copies', copies_case, '{} calls, {} bytes'),
                                ('bones', bones_case, '{} bones composed, {} for the GPU, {} by a controller')):
            if A.only not in ('', name): continue
            if name == 'packer':
                n = ctypes.c_int(0); bad = lib.packer_memory(A.first, 3000, ctypes.byref(n))
                if bad >= 0: raise SystemExit(f'packer: with and without its memory of what did not fit differ, texture {bad}')
                print(f'packer: 3000 textures, the same with and without its memory; {n.value} times no room', flush=True)
            end, seed, tot = time.time() + A.seconds, A.first, [0] * 4
            while time.time() < end:
                try: r = case(random.Random(seed), lib)
                except BaseException: print(f'{name}, case {seed}:', file=sys.stderr); raise
                for i, v in enumerate(r): tot[i] += v
                seed += 1
            print(f'{name}: {seed - A.first} cases, all the same; ' + say.format(*tot), flush=True)


if __name__ == '__main__':
    main()
