#!/usr/bin/env python3
"""The recorder's trees (sdk/src/ui/switch_stack_tree.h) as tools/stack_tree.py reads them, against the stacks put in.

  python3 tools/tests/stack_tree/test.py
"""
import collections, os, random, struct, subprocess, sys, tempfile
HERE = os.path.dirname(os.path.abspath(__file__)); ROOT = os.path.join(HERE, '../../..'); sys.path.insert(0, os.path.join(ROOT, 'tools'))
import stack_tree
MAIN = r'''
#include "%s"
#include <cstdio>
// in: threads; each: stacks; each: depth, pc, frames. out: a record as switch_perf.cpp writes it.
int main() {
  using rex::perf::StackTree; std::vector<uint8_t> out; StackTree tree; uint32_t threads, stacks, depth, pc, frames[64];
  const auto in = [](uint32_t& v) { if (std::fread(&v, 4, 1, stdin) != 1) std::exit(1); };
  in(threads); StackTree::Put(out, 0x314B5453u); StackTree::Put(out, 0u); StackTree::Put(out, 12.5f); StackTree::Put(out, 5.0f); StackTree::Put(out, 30.0f); StackTree::Put(out, threads);
  for (uint32_t t = 0; t < threads; ++t) {
    char name[32] = {}; std::snprintf(name, 32, "thread %%u", t); out.insert(out.end(), name, name + 32); StackTree::Put(out, 50.0f);
    tree.Begin(); in(stacks);
    while (stacks--) { in(depth), in(pc); for (uint32_t i = 0; i < depth; ++i) in(frames[i]); tree.Add(pc, frames, depth); }
    tree.Write(out);
  }
  const uint32_t size = uint32_t(out.size()) - 8; std::memcpy(&out[4], &size, 4); std::fwrite(out.data(), 1, out.size(), stdout);
}
''' % os.path.join(ROOT, 'sdk/src/ui/switch_stack_tree.h')
rnd = random.Random(5)
def stacks(n, wide):   # paths that share their beginnings, innermost first
    out = []
    for _ in range(n):
        path, at = [], 0
        for _ in range(rnd.randint(0, 48)): at = (at * 31 + (rnd.randint(1, wide) if rnd.random() < 0.12 else 1)) & 0xFFFFFF; path.append(at)
        out.append((rnd.randint(1, 1 << 27), tuple(reversed(path))))
    return out
with tempfile.TemporaryDirectory() as t:
    cpp, exe = os.path.join(t, 't.cpp'), os.path.join(t, 't'); open(cpp, 'w').write(MAIN)
    sdk = subprocess.run(['xcrun', '--show-sdk-path'], capture_output=True, text=True).stdout.strip() if sys.platform == 'darwin' else ''
    inc = ['-isysroot', sdk, '-isystem', sdk + '/usr/include/c++/v1'] if sdk else []
    subprocess.run(['c++', *inc, '-std=c++20', '-O1', '-Wall', '-fsanitize=address,undefined', '-o', exe, cpp], check=True)
    for case, (n, wide) in enumerate(((0, 1), (1, 1), (5000, 2), (5000, 3), (9000, 5000))):
        threads = [stacks(n, wide), stacks(n // 2, wide), []]
        data = struct.pack('<I', 3)
        for s in threads:
            data += struct.pack('<I', len(s)) + b''.join(struct.pack('<%dI' % (2 + len(f)), len(f), pc, *f) for pc, f in s)
        out = subprocess.run([exe], input=data, capture_output=True, check=True).stdout
        p = os.path.join(t, 'r.bin'); open(p, 'wb').write(out + out + out[:len(out) // 2])   # and one cut off
        pieces = stack_tree.read(p); assert len(pieces) == 2 and pieces[0] == pieces[1] and pieces[0].start == 12.5 and pieces[0].fps == 30
        lost = 0
        for s, got in zip(threads, pieces[1].threads):
            written = sum(c for _, _, c in got.nodes); lost += got.lost
            assert got.samples == len(s) and written <= len(s) and (got.lost or written == len(s)), 'samples'
            if got.lost: assert len(got.nodes) == 48001; continue
            back = collections.Counter()
            for i, (address, parent, count) in enumerate(got.nodes):
                if count:
                    path, at = [], i
                    while at: path.append(got.nodes[at][0]); at = got.nodes[at][1]
                    back[(path[0], tuple(path[1:]))] += count
            assert back == collections.Counter(s), 'the stacks'
        print(f'ok   case {case}: {n} stacks, {sum(len(x.nodes) for x in pieces[0].threads)} nodes, {len(out)} bytes, {lost} lost')
    assert lost, 'the case without room'
