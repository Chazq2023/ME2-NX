#!/usr/bin/env python3
"""The call tree of every stutter in logs/rex/rex_hitches.log (sdk/src/ui/switch_perf.cpp, switch_profile_stacks = true).

  python3 tools/hitch_report.py rex_hitches.log --elf out/deployments/<id>/me2.elf [--min 45] [--max 2000]
          [--thread X82216EF0] [--percent 8] [--flat 12] [--hitch 3,5]

The ELF must be the one of the NRO that wrote the log. For each stutter: its length, the functions the time was in
(self) and the tree from the outermost call inwards, with the milliseconds each branch was sampled in (a branch under
--percent of the stutter is left out, and a chain of single calls is printed on one line).
"""
import argparse
import bisect
import collections
import os
import subprocess

NM = os.path.join(os.environ.get('DEVKITPRO', '/opt/devkitpro'), 'devkitA64/bin/aarch64-none-elf-nm')


def symbols(elf):
    out = subprocess.run([NM, '-n', '-C', '--defined-only', elf], capture_output=True, text=True, check=True).stdout
    addrs, names = [], []
    for line in out.splitlines():
        parts = line.split(' ', 2)
        if len(parts) == 3 and parts[1] in 'tTwW':
            addrs.append(int(parts[0], 16))
            names.append(parts[2].replace('(anonymous namespace)::', '').split('(')[0].replace('__imp__', ''))
    return addrs, names


def read(path):
    hitches, thread = [], '?'
    with open(path, errors='replace') as f:
        for line in f:
            p = line.split()
            if not p:
                continue
            if p[0] == 'hitch':
                hitches.append((int(p[1]), float(p[2]), collections.defaultdict(list)))
            elif p[0] == 't':
                thread = line[2:].strip()
            elif hitches:
                hitches[-1][2][thread].append((float(p[0]), [int(x, 16) for x in p[1:]]))
    return hitches


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('log')
    ap.add_argument('--elf', required=True)
    ap.add_argument('--min', type=float, default=0)
    ap.add_argument('--max', type=float, default=1e9)
    ap.add_argument('--thread', default='X82216EF0')
    ap.add_argument('--percent', type=float, default=8)
    ap.add_argument('--flat', type=int, default=12)
    ap.add_argument('--hitch', default='')
    a = ap.parse_args()
    addrs, names = symbols(a.elf)
    only = {int(x) for x in a.hitch.split(',') if x}

    def name(addr, is_return):
        i = bisect.bisect_right(addrs, addr - (4 if is_return else 0)) - 1
        return names[i] if i >= 0 and addr < addrs[-1] + 65536 else hex(addr)

    for number, ms, threads in read(a.log):
        if not a.min <= ms <= a.max or (only and number not in only):
            continue
        samples = [s for t, v in threads.items() if a.thread in t for s in v]
        print(f'\n===== stutter {number}: {ms:.1f} ms, {len(samples)} samples')
        if not samples:
            continue
        each = ms / len(samples)
        stacks = []
        for _, st in samples:
            path = [name(x, k > 0) for k, x in enumerate(st)]
            stacks.append([n for k, n in enumerate(path) if k == 0 or n != path[k - 1]][::-1])
        self_time = collections.Counter(s[-1] for s in stacks)
        inclusive = collections.Counter(n for s in stacks for n in set(s))
        print('  self:      ' + ', '.join(f'{n} {c * each:.0f}' for n, c in self_time.most_common(a.flat)))
        print('  inclusive: ' + ', '.join(f'{n} {c * each:.0f}' for n, c in inclusive.most_common(a.flat * 3)))

        def tree(group, depth, indent):
            kids = collections.defaultdict(list)
            for s in group:
                if len(s) > depth:
                    kids[s[depth]].append(s)
            for n, g in sorted(kids.items(), key=lambda kv: -len(kv[1])):
                if len(g) * 100 < a.percent * len(stacks):
                    continue
                chain, d = [n], depth + 1
                while all(len(s) > d for s in g) and len({s[d] for s in g}) == 1:
                    chain.append(g[0][d])
                    d += 1
                print(f'  {"  " * indent}{len(g) * each:6.1f} ms  ' + ' > '.join(chain))
                tree(g, d, indent + 1)

        tree(stacks, 0, 0)


if __name__ == '__main__':
    main()
