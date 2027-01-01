#!/usr/bin/env python3
"""Compares what git would publish with the game itself: no file of the history may hold a piece of it.

  python3 tools/check_against_game.py                    every file version in every commit of every branch
  python3 tools/check_against_game.py main~3..main       only what those commits add

tools/check_commit.py knows the shape of game files and of generated code; this one has your own copy of the game to
compare with (so it only works after a build: assets/game_root, out/default_image.bin, out/shaders/dump, app/generated):

  1. whole files: a git blob that is a file of the game, or one of its shaders
  2. pieces: bytes in a row that are also in the game's program image or in one of its shaders, both in the file as it is
     and in the numbers of its tables ("0x7C, 0x08, ..." or 32-bit words, either byte order). 31 bytes are always found;
     readable text only counts from 63 (the image holds the error messages of Microsoft's shader compiler, whose
     phrases are plain English)
  3. lines: a line of 40 characters or more that is also in the C++ made from the game or in a converted shader. The
     generators' own fixed text is left out: the files in FIXED, and what stands in half of all files of a folder

The game was built with public libraries, so some tables are in both (a CRC table): KNOWN lists those, each looked at.
Every run also looks at PROBES: pieces of your game, made up as files in memory. If one of them is not noticed, the
check itself is broken and says so.
Exit code 1 and one line per finding.
"""
import argparse
import collections
import hashlib
import os
import re
import subprocess
import sys
from concurrent.futures import ProcessPoolExecutor

CHUNK = 16
IMAGE = 'out/default_image.bin'
SHADERS = ['out/shaders/dump', 'out/shaders/capture']
MADE = ['app/generated', 'out/shaders', 'app/out']         # text made from the game: .cpp .h .inc .glsl .hlsl
PROBE = 'probe: '
TEXT = ('.cpp', '.h', '.inc', '.glsl', '.hlsl', '.vert', '.frag')
NUMBERS = re.compile(rb'(?:(?:0[xX][0-9a-fA-F]+|\d+)[uUlL]*\s*,\s*){8,}')
NUMBER = re.compile(rb'0[xX][0-9a-fA-F]+|\d+')

# made by the generator but with no code of the game in them: its macros and the lists of function names
FIXED = {'sa2_pch.h', 'sa2_funcs.h', 'sa2_init.cpp', 'sa2_init.h', 'sa2_register.cpp'}
# path pattern, and the start of what it shares with the game (as printed): public tables and texts, each looked at
KNOWN = [
    (r'^sdk/', r'^std::atomic_thread_fence\(std::memory_order_\w+\);$'),                      # one statement of C++
    (r'^sdk/src/kernel/xboxkrnl/xboxkrnl_rtl\.cpp$|^app/thirdparty/imgui/imgui\.cpp$',
     r'^(00000000(77073096|96300777)|ee0e612c990951ba|2c610eeeba510999)'),                      # the CRC-32 table
    (r'^forwarder/icon_me2nx\.jpg$', r'^(2131410613516107|88898a9293949596|0001020311040521|999aa2a3a4a5a6a7|'
     r'0102030004110512|9798999aa2a3a4a5|3106124151076171|8a92939495969798)'),
    #                                                                       ^ JPEG's standard Huffman tables (T.81 K.3)
    (r'^sdk/include/rex/graphics/format/ucode\.h$', r'^(When three constants are| third constant must)'),  # Xenia's
    (r'^app/thirdparty/uam/generated/glsl/glcpp/glcpp-parse\.c$', r'^012122232425262728292a2b2c2d2e2f'),  # bison's, counting up
    (r'^tools/mac/build_switch\.sh$', r'^const size_t g_(dxil|spirv)Cache(Dec|C)ompressedSize = 0;$'),  # the empty table
]


def git(*args, **kw):
    return subprocess.run(['git', *args], capture_output=True, check=True, **kw).stdout


def busy(c):
    """A chunk that says something: not padding, a repeated value or a table counting up (in 8 or 16 bits)."""
    if len(set(c)) < 7 or c[:8] == c[8:]:
        return False
    return not all(len({(y - x) & 255 for x, y in zip(half, half[1:])}) == 1 for half in (c[::2], c[1::2]))


def number_streams(data):
    """The tables of a source file as bytes: 8-bit entries as they are, larger ones as 32-bit words both ways round."""
    for m in NUMBERS.finditer(data):
        v = [int(x, 16 if x[:2] in (b'0x', b'0X') else 10) for x in NUMBER.findall(m.group(0).replace(b"'", b''))]
        if max(v) < 256:
            yield bytes(v)
        elif max(v) < 1 << 32:
            yield b''.join(x.to_bytes(4, 'big') for x in v)
            yield b''.join(x.to_bytes(4, 'little') for x in v)


_chunks = None


def load_chunks():
    global _chunks
    _chunks = set()
    files = [IMAGE] + [os.path.join(d, n) for d in SHADERS if os.path.isdir(d) for n in sorted(os.listdir(d)) if n.endswith('.bin')]
    for f in files:
        data = open(f, 'rb').read()
        for i in range(0, len(data) - CHUNK + 1, CHUNK):
            c = data[i:i + CHUNK]
            if busy(c):
                _chunks.add(c)


def pieces(job):
    path, sha, data = job
    found = []
    for kind, stream in [('bytes', data)] + [('table', s) for s in number_streams(data)]:
        hits = {i for i in range(len(stream) - CHUNK + 1) if stream[i:i + CHUNK] in _chunks}
        for i in sorted(hits):
            if i - CHUNK in hits:
                continue
            end = i + CHUNK
            while end in hits:
                end += CHUNK
            run = stream[i:end]
            text = all(32 <= c < 127 or c in (9, 10, 13) for c in run)
            if not text or len(run) >= 3 * CHUNK:
                found.append((kind, i, len(run), run[:40].decode('latin1') if text else run[:20].hex()))
    return path, sha, found


def blobs(rev):
    """(path, sha, content) of every file version, in one pass over git."""
    seen = {}
    for line in git('rev-list', '--objects', *(rev or ['--all'])).decode('utf-8', 'replace').splitlines():
        sha, _, path = line.partition(' ')
        if path:
            seen.setdefault(sha, path)
    out, at, items = git('cat-file', '--batch', input=''.join(s + '\n' for s in seen).encode()), 0, []
    while at < len(out):
        end = out.index(b'\n', at)
        sha, kind, size = out[at:end].decode().split()
        at = end + 1 + int(size) + 1
        if kind == 'blob':
            items.append((seen[sha], sha, out[end + 1:at - 1]))
    return items


def known(path, what):
    return any(re.search(p, path) and re.search(w, what) for p, w in KNOWN)


def probes(made):
    """Pieces of the game as someone could add them by mistake: (path, sha, content), one per way of looking."""
    shader = open(min(walk(SHADERS[0]), key=os.path.getsize), 'rb').read()
    code = open(IMAGE, 'rb').read()[0x200000:0x200100]
    body = max((p for p in made if p.startswith('app/generated')), key=os.path.getsize)
    glsl = min((p for p in made if p.endswith('.glsl')), key=lambda p: (abs(os.path.getsize(p) - 4000), p))
    words = [int.from_bytes(code[i:i + 4], 'big') for i in range(0, len(code), 4)]
    out = {'shader file': shader, 'program in a binary': b'x' * 5 + code,
           'program as bytes in a table': b'{' + b', '.join(b'0x%02X' % c for c in code) + b', };',
           'program as words in a table': b'{' + b', '.join(b'%d' % w for w in words) + b', };',
           'generated C++': b'\n'.join(open(body, 'rb').read().split(b'\n')[2000:2200]),
           'converted shader': open(glsl, 'rb').read()}
    return [(PROBE + name, hashlib.sha1(b'blob %d\0' % len(d) + d).hexdigest(), d) for name, d in out.items()]


def blob_id(path):
    size = os.path.getsize(path)
    h = hashlib.sha1(b'blob %d\0' % size)
    with open(path, 'rb') as f:
        while block := f.read(1 << 22):
            h.update(block)
    return h.hexdigest(), path


def walk(*roots):
    return [os.path.join(r, n) for root in roots for r, _, ns in os.walk(root) for n in ns if n != '.DS_Store']


def lines_of(path):
    with open(path, 'rb') as f:
        return {l for l in (x.strip() for x in f) if len(l) >= 40}


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('rev', nargs='*', help='revisions as for git rev-list (default: --all)')
    ap.add_argument('--jobs', type=int, default=os.cpu_count())
    a, revs = ap.parse_known_args()  # git's own options (--not, --remotes=...) pass through
    a.rev += revs
    os.chdir(git('rev-parse', '--show-toplevel').decode().strip())
    for need in ('assets/game_root/default.xex', IMAGE, 'app/generated', SHADERS[0]):
        if not os.path.exists(need):
            sys.exit(f'{need} is missing: this check compares with your own game, after a build')
    items = blobs(a.rev)
    made = [p for p in walk(*MADE) if p.endswith(TEXT) and os.path.basename(p) not in FIXED]
    versions = len(items)
    items += probes(made)
    found, passed = [], 0
    ours = {}  # every long line of ours -> the files that have it
    for path, _, data in items:
        for l in data.split(b'\n'):
            l = l.strip()
            if len(l) >= 40 and len(set(l)) > 5:
                ours.setdefault(l, set()).add(path)

    with ProcessPoolExecutor(a.jobs, initializer=load_chunks) as pool:
        # the big ones first, so that no worker is left alone with one at the end
        parts = pool.map(pieces, sorted(items, key=lambda i: -len(i[2])), chunksize=1)
        ids = pool.map(blob_id, sorted(walk('assets/game_root', *SHADERS), key=os.path.getsize, reverse=True), chunksize=4)
        texts = pool.map(lines_of, made, chunksize=8)
        ids = dict(ids)
        for path, sha, _ in items:
            if sha in ids and os.path.getsize(ids[sha]):
                found.append((path, f'the game\'s file {ids[sha]}'))
        for path, sha, runs in parts:
            for kind, at, size, what in runs:
                if known(path, what):
                    passed += 1
                else:
                    found.append((path, f'{kind} at {at} of {sha[:8]}: {size} bytes also in the game: {what}'))
        where, files = {}, collections.Counter(os.path.dirname(p) for p in made)
        for p, lines in zip(made, texts):
            for l in lines & ours.keys():
                where.setdefault(l, collections.defaultdict(list))[os.path.dirname(p)].append(p)
    for l, dirs in sorted(where.items()):
        if any(len(ps) * 2 >= files[d] and files[d] > 20 for d, ps in dirs.items()):
            continue
        first = min(ps[0] for ps in dirs.values())
        text = l.decode('utf-8', 'replace')
        for path in sorted(ours[l]):
            if known(path, text):
                passed += 1
            else:
                found.append((path, f'line also in {first}: {text[:110]}'))
    noticed = {path for path, _ in found if path.startswith(PROBE)}
    missed = [path for path, _, _ in items[versions:] if path not in noticed]
    found = [f for f in found if not f[0].startswith(PROBE)]
    for path, what in found:
        print(f'{path}: {what}')
    if missed:
        print('THE CHECK IS BROKEN, it did not notice: ' + ', '.join(missed))
    print(f'check_against_game: {len(noticed)} of {len(items) - versions} probes noticed; {versions} file versions against {len(ids)} game files and {len(made)} made from it: '
          f'{len(found)} finding(s), {passed} known')
    return 1 if found or missed else 0


if __name__ == '__main__':
    sys.exit(main())
