#!/usr/bin/env python3
"""What the game's threads did, from a recording made with "Logging: Full" (logs/rex/rex_trees.bin, sdk/src/ui/switch_stack_tree.h).

  python3 tools/stack_tree.py rex_trees.bin                                  the pieces of the recording: time, fps, CPU
  python3 tools/stack_tree.py rex_trees.bin --elf out/deployments/<id>/me2.elf [--thread X82216EF0] [--from 0 --to 1e9]
          [--fps-below 29.5 | --fps-above 29.5] [--root sub_82485058] [--min 0.3] [--depth 40] [--own 30] [--not-in REGEX]

The ELF must be the one of the NRO that made the recording. With it: the functions by their own time and the tree of
calls, in milliseconds a frame (a sample is a millisecond), over the pieces chosen. --root: only what is called by that
function. A branch below --min ms a frame is left out; a chain of single calls stays on one line.
"""
import argparse
import bisect
import collections
import os
import re
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

Thread = collections.namedtuple('Thread', 'name cpu samples lost nodes')   # nodes: (address, parent, count), number 0 the root
Piece = collections.namedtuple('Piece', 'start seconds fps threads')


def read(path):
    with open(path, 'rb') as f:
        data = f.read()
    pieces, at = [], 0
    while at + 24 <= len(data):
        magic, size, start, seconds, fps, count = struct.unpack_from('<4sIfffI', data, at)
        end = at + 8 + size
        if magic != b'STK1' or end > len(data):
            break   # cut off: the game ended while it was written
        at += 24
        threads = []
        for _ in range(count):
            name, cpu, samples, lost, n = struct.unpack_from('<32sfIII', data, at)
            at += 48
            nodes = [(0, 0, 0)]
            for i in range(1, n + 1):
                address, = struct.unpack_from('<I', data, at)
                at += 4
                values = []
                for _ in range(2):
                    v = shift = 0
                    while True:
                        b = data[at]
                        at += 1
                        v |= (b & 127) << shift
                        shift += 7
                        if b < 128:
                            break
                    values.append(v)
                nodes.append((address, i - values[0], values[1]))
            threads.append(Thread(name.split(b'\0')[0].decode(errors='replace'), cpu, samples, lost, nodes))
        if at != end:
            raise ValueError(f'{path}: a record of {size} bytes ends elsewhere')
        pieces.append(Piece(start, seconds, fps, threads))
    return pieces


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('file')
    ap.add_argument('--elf')
    ap.add_argument('--thread', default='X82216EF0')
    ap.add_argument('--from', dest='first', type=float, default=0)
    ap.add_argument('--to', type=float, default=1e9)
    ap.add_argument('--fps-below', type=float, default=1e9)
    ap.add_argument('--fps-above', type=float, default=0)
    ap.add_argument('--root', default='')
    ap.add_argument('--not-in', default='', help='without what is below a function that matches')
    ap.add_argument('--min', type=float, default=0.3)
    ap.add_argument('--depth', type=int, default=40)
    ap.add_argument('--own', type=int, default=30)
    a = ap.parse_args()
    pieces = read(a.file)
    if not a.elf:
        for p in pieces:
            print(f'{p.start:7.1f} s  {p.seconds:4.1f} s  {p.fps:5.1f} fps  ' + ', '.join(
                f'{t.name} {t.cpu:.0f}% ({t.samples} samples{", %d lost" % t.lost if t.lost else ""})' for t in p.threads))
        return
    from hitch_report import symbols
    addrs, names = symbols(a.elf)
    memo = {}

    def name(address):
        if address not in memo:
            i = bisect.bisect_right(addrs, address) - 1
            memo[address] = names[i] if address and i >= 0 else '?'
        return memo[address]

    chosen = [p for p in pieces if a.first <= p.start < a.to and a.fps_above <= p.fps < a.fps_below]
    frames = sum(p.seconds * p.fps for p in chosen)
    if not frames:
        sys.exit('nothing chosen')
    tree = lambda: [0, collections.defaultdict(tree)]   # samples with all below, the called functions
    root, own, total = tree(), collections.Counter(), 0
    for p in chosen:
        for t in p.threads:
            if a.thread not in t.name:
                continue
            scale = p.seconds * 1000.0 / t.samples if t.samples else 0   # a sample's milliseconds: some come late
            # Every node's place in the tree of functions; recursion and the lines of one function are one place.
            place = [None if a.root else root] + [None] * (len(t.nodes) - 1)
            last = [''] * len(t.nodes)
            above = [()] * len(t.nodes)
            for i, (address, parent, count) in enumerate(t.nodes):
                if i:
                    f = last[i] = name(address)
                    if place[parent] is None and not (a.root and f == a.root):
                        continue
                    if place[parent] is None:
                        place[i], above[i] = root[1][f], ()
                    elif a.not_in and re.search(a.not_in, f):
                        place[i] = None
                        continue
                    elif f == last[parent]:
                        place[i], above[i] = place[parent], above[parent]
                    else:
                        place[i], above[i] = place[parent][1][f], above[parent] + (place[parent],)
                if count and place[i] is not None and i:
                    ms = count * scale
                    own[last[i]] += ms
                    total += ms
                    place[i][0] += ms
                    for up in above[i]:
                        up[0] += ms
    print(f'{len(chosen)} pieces, {sum(p.seconds for p in chosen):.0f} s, {frames:.0f} frames, '
          f'{frames / sum(p.seconds for p in chosen):.1f} fps; {total / frames:.1f} ms a frame in {a.thread}'
          + (f' below {a.root}' if a.root else ''))
    for f, ms in own.most_common(a.own):
        print(f'  {ms / frames:6.2f}  {f[:110]}')

    def show(node, indent, line):
        kids = sorted(((k, v) for k, v in node[1].items() if v[0] / frames >= a.min), key=lambda kv: -kv[1][0])
        while len(kids) == 1 and kids[0][1][0] > 0.93 * node[0] and len(line) < 150:
            f, node = kids[0]
            line += ' > ' + f[:70]
            kids = sorted(((k, v) for k, v in node[1].items() if v[0] / frames >= a.min), key=lambda kv: -kv[1][0])
        print(f'{"  " * indent}{node[0] / frames:6.2f}  {line}')
        if indent < a.depth:
            for f, v in kids:
                show(v, indent + 1, f[:110])
    print()
    for f, v in sorted(root[1].items(), key=lambda kv: -kv[1][0]):
        if v[0] / frames >= a.min:
            show(v, 0, f[:110])


if __name__ == '__main__':
    main()
