#!/usr/bin/env python3
"""The statements of tools/fetch_ahead.py on made-up actors, components, films and meshes: they must read only memory that the
lists really point to (a load of anything else can crash the console: run this after every change), and ask for the right
lines. No game files needed.   python3 tools/tests/fetch_ahead/test.py [--rounds N]"""
import os
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, '..', '..'))
import fetch_ahead  # noqa: E402

HEAD = r'''
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <random>
#include <set>
#include <vector>
struct R { uint32_t u32 = 0; int32_t s32 = 0; };
struct Ctx { R r1; } ctx;
static std::map<uint32_t, uint32_t> memory;   // every word there is
static std::set<uint32_t> fetched;
static const char* place = "";
static uint32_t load(uint32_t a) {
  auto it = memory.find(a);
  if (it == memory.end()) { std::printf("BAD  %s reads %08X, which is not there\n", place, a); std::exit(1); }
  return it->second;
}
#define REX_LOAD_U32(a) load(a)
#define REX_PREFETCH(a, w) fetched.insert(a)
static std::mt19937 rnd(7);
static uint32_t pick(uint32_t n) { return rnd() % n; }
static uint32_t top;
static uint32_t object(uint32_t bytes) {          // its words hold what is no pointer
  const uint32_t a = top; top += bytes + 64;
  for (uint32_t i = 0; i < bytes; i += 4) memory[a + i] = 0xDEAD0000u + i + 1;
  return a;
}
static uint32_t array(const std::vector<uint32_t>& v) {   // not one word more than its elements
  if (v.empty()) return pick(2) ? 0 : object(4);
  const uint32_t a = top; top += uint32_t(v.size()) * 4 + 64;
  for (size_t i = 0; i < v.size(); ++i) memory[a + uint32_t(i) * 4] = v[i];
  return a;
}
static void need(bool ok, const char* what) { if (!ok) { std::printf("BAD  %s: %s\n", place, what); std::exit(1); } }
static void asked(uint32_t a) { need(fetched.count(a), "a line that comes soon was not asked for"); }
struct World { uint32_t level; std::vector<uint32_t> actors, clips; std::vector<std::vector<uint32_t>> parts[2]; uint32_t movie;
  std::vector<uint32_t> links, infos, bits, numbers; std::vector<std::vector<uint32_t>> meshes; uint32_t list, visible, row; } w;
static void make() {
  memory.clear(); top = 0x40000000; w = {};
  auto parts = [&](uint32_t n) { std::vector<uint32_t> v; for (uint32_t i = 0; i < n; ++i) v.push_back(pick(8) ? object(1200) : 0); return v; };
  for (uint32_t i = 0, n = 1 + pick(12); i < n; ++i) {
    const uint32_t a = pick(5) ? object(500) : 0; w.actors.push_back(a);
    for (int k = 0; k < 2; ++k) {
      auto v = a ? parts(pick(4)) : std::vector<uint32_t>{}; w.parts[k].push_back(v);
      if (a) { memory[a + (k ? 60 : 92)] = array(v); memory[a + (k ? 64 : 96)] = uint32_t(v.size()); }
    }
  }
  w.level = object(400); memory[w.level + 60] = array(w.actors); memory[w.level + 64] = uint32_t(w.actors.size());
  std::vector<uint32_t> entries;  // a movie's list: 8 bytes an entry, the object behind
  for (uint32_t i = 0, n = 1 + pick(6); i < n; ++i) { w.clips.push_back(pick(5) ? object(200) : 0); entries.push_back(0xDEAD0001u); entries.push_back(w.clips.back()); }
  w.movie = array(entries);
  // The scene's primitives in one row of 56 bytes each, a bit for each that is in view (what is not has nothing to read), and
  // the lists of their meshes.
  w.bits.assign(1 + pick(3), 0); std::vector<uint32_t> row; size_t last = 0;
  for (uint32_t i = 0; i < w.bits.size() * 32; ++i) {
    const bool in = pick(3) == 0; if (in) w.bits[i / 32] |= 1u << (i % 32);
    const uint32_t info = in ? object(260) : 0; w.infos.push_back(info);
    if (in) memory[info + 20] = pick(4) ? object(16) : 0;
    row.insert(row.end(), {info ? info : 0xDEAD0001u, in ? object(300) : 0xDEAD0001u}); row.resize(row.size() + 12, 0xDEAD0001u);
    if (in) last = row.size();
  }
  row.resize(last); w.row = array(row);  // it ends with one in view
  const uint32_t words = 32 * uint32_t(w.bits.size());
  w.visible = array({array(w.bits), pick(4) ? words - pick(31) : words});
  for (uint32_t i = 0, n = 1 + pick(9); i < n; ++i) {
    const uint32_t link = object(80); std::vector<uint32_t> all, meshes;
    for (uint32_t j = 0, m = pick(4); j < m; ++j) { const uint32_t mesh = object(320); meshes.push_back(mesh);
      all.insert(all.end(), {pick(9) ? pick(words) : 0xFFFFFFFFu, mesh, 0xDEAD0001u, 0xDEAD0001u}); }
    if (all.empty() && pick(2)) all = {pick(2) ? 0xFFFFFFFFu : 0u, 0xDEAD0001u, 0xDEAD0001u, 0xDEAD0001u};  // room for one, not used
    const uint32_t a = all.empty() ? 0 : array(all);
    for (int at : {28, 36, 40, 44, 52}) memory[link + at] = a;
    w.links.push_back(link); w.meshes.push_back(meshes); w.numbers.push_back(all.empty() ? 0xFFFFFFFFu : all[0]);
  }
  w.list = array(w.links);
}
'''

# How each place is run: the registers it reads, and what must have been asked for. {S}: the statement.
CASES = {
    ('82482850', '82482970'): '''for (uint32_t k = 0; k < w.actors.size(); ++k) {
      R r11, l_r10, l_r8, l_r7; r11.u32 = w.level; l_r10.u32 = load(w.level + 60); l_r8.u32 = k; l_r7.u32 = load(w.level + 64); fetched.clear(); {S}
      auto ahead = [&](uint32_t n) { return w.actors[k + n < w.actors.size() ? k + n : k]; };
      if (ahead(6)) { asked(ahead(6)); asked(ahead(6) + 64); asked(ahead(6) + 128); }
      if (ahead(4)) asked(load(ahead(4) + 92));
      const auto& v = w.parts[0][k + 2 < w.actors.size() ? k + 2 : k];
      for (size_t j = 0; j < v.size() && j < 2; ++j) { asked(v[j]); asked(v[j] + 80); } }''',
    ('8247F098', '8247F0FC'): '''for (size_t a = 0; a < w.actors.size(); ++a) for (uint32_t k = 0; k < w.parts[0][a].size(); ++k) {
      R r30, r10, r31; r30.u32 = w.actors[a]; r10.u32 = load(r30.u32 + 92); r31.u32 = k * 4; fetched.clear(); {S}
      const auto& v = w.parts[0][a]; if (k + 2 < v.size()) { asked(v[k + 2]); asked(v[k + 2] + 80); } }''',
    ('8247FD68', '8248073C'): '''for (size_t a = 0; a < w.actors.size(); ++a) for (uint32_t k = 0; k < w.parts[0][a].size(); ++k) {
      R r11, r30, r31; r11.u32 = load(w.actors[a] + 92); r31.u32 = k * 4; r30.u32 = uint32_t(w.parts[0][a].size()) - k; fetched.clear(); {S}
      const auto& v = w.parts[0][a]; if (k + 2 < v.size()) { asked(v[k + 2]); asked(v[k + 2] + 80); } }''',
    ('825637B8', '825637F8'): '''for (size_t a = 0; a < w.actors.size(); ++a) for (uint32_t k = 0; k < w.parts[1][a].size(); ++k) {
      R r31, r11, r27; r31.u32 = w.actors[a]; r11.u32 = load(r31.u32 + 60); r27.u32 = k; fetched.clear(); {S}
      const auto& v = w.parts[1][a]; if (k + 2 < v.size()) { asked(v[k + 2]); asked(v[k + 2] + 80); } }''',
    ('82B9B610', '82B9B63C'): '''for (uint32_t k = uint32_t(w.clips.size()); k-- > 0;) {
      R r11, r30; r11.u32 = w.movie; r30.u32 = k; fetched.clear(); {S}
      if (k >= 2) { asked(w.clips[k - 2]); asked(w.clips[k - 2] + 128); } }''',
    ('82852700', None): '''{ R r10; r10.u32 = 0x40000000; fetched.clear(); {S} asked(0x40000000); }''',
}
# The lists of meshes: 4 * the link's number, the list, the bits, where a link has its meshes.
for function, label, index, lists, visible, elements in (
        ('826A0280', '826A02B8', 'r19', 'r20', 'r23', 28), ('826A03D8', '826A0410', 'r19', 'r20', 'r23', 36),
        ('826A0530', '826A0568', 'r19', 'r20', 'r23', 44), ('826A0688', '826A06C0', 'r19', 'r20', 'r24', 44),
        ('826A07E8', '826A0820', 'r19', 'r20', 'r24', 44), ('826A0948', '826A0980', 'r19', 'r20', 'r24', 52),
        ('826A0AA8', '826A0AE0', 'r19', 'r20', 'r24', 44), ('826A0C08', '826A0C3C', 'r14', 'r15', 'r18', 44),
        *((f, l, 'r19', 'r20', 'r23', 40) for f, l in (
            ('822E50F8', '822E5130'), ('822E5A40', '822E5A78'), ('823292B8', '823292F0'), ('82329A68', '82329AA0'),
            ('82341438', '82341470'), ('82341D00', '82341D38'), ('82346BD0', '82346C08'), ('823473B0', '823473E8'))),
        *((f, l, 'r14', 'r15', 'r17', 40) for f, l in (
            ('822E5650', '822E5684'), ('823295B0', '823295E4'), ('823416D8', '8234170C'), ('82346F20', '82346F54')))):
    CASES[(function, label)] = '''for (uint32_t k = 0; k < w.links.size(); ++k) {
      R r11, %s, %s, %s; r11.u32 = w.list; %s.u32 = array({w.list, uint32_t(w.links.size())}); %s.u32 = k * 4; %s.u32 = w.visible; fetched.clear(); {S}
      if (k + 5 < w.links.size()) { asked(w.links[k + 5]); asked(w.links[k + 5] + 64); }
      if (k + 3 < w.links.size()) asked(load(w.links[k + 3] + %d));
      if (k + 1 < w.links.size() && !w.meshes[k + 1].empty()) { const uint32_t id = w.numbers[k + 1];
        if (id != 0xFFFFFFFFu && (w.bits[id / 32] >> (id %% 32) & 1)) { asked(w.meshes[k + 1][0]); asked(w.meshes[k + 1][0] + 256); }
        if (id != 0xFFFFFFFFu && !(w.bits[id / 32] >> (id %% 32) & 1)) need(!fetched.count(w.meshes[k + 1][0]), "a mesh that is not drawn was asked for"); } }''' % (
        lists, index, visible, lists, index, visible, elements)
CASES[('8269BED8', '8269BF38')] = '''for (uint32_t k = 0; k < w.infos.size(); ++k) if (w.infos[k]) {
      R r10, r11, r24, r25, r26; r25.u32 = w.bits[k / 32] & (0u - (1u << (k % 32))); r26.u32 = 1u << (k % 32); r24.u32 = k / 32 * 32; r10.u32 = k; r11.u32 = w.row; fetched.clear(); {S}
      uint32_t next[2] = {}, n = 0; for (uint32_t j = k + 1; j % 32 && n < 2; ++j) if (w.infos[j]) next[n++] = j;
      if (n == 2) { asked(w.infos[next[1]]); asked(load(w.row + 56 * next[1] + 4)); asked(load(w.row + 56 * next[1] + 4) + 128); }
      if (n) asked(load(w.infos[next[0]] + 20)); }'''
NAMES = {('82482850', r): 'l_' + r for r in ('r7', 'r8', 'r10')}


def source(places):
    out = [HEAD, 'int main(int, char** argv) { for (long n = std::atol(argv[1]); n-- > 0;) { make();']
    for function, label, _, statement in places:
        text = fetch_ahead.expand(statement, lambda r: 'ctx.r1' if r == 'r1' else NAMES.get((function, r), r))
        out.append('place = "%s"; %s' % (function, CASES[(function, label)].replace('{S}', '{ ' + text + ' }')))
    return '\n'.join(out) + '\n} std::puts("ok   all places read only what is there, and ask for what comes"); }\n'


def run(places, rounds):
    with tempfile.TemporaryDirectory() as t:
        cpp, exe = os.path.join(t, 't.cpp'), os.path.join(t, 't')
        open(cpp, 'w').write(source(places))
        sdk = subprocess.run(['xcrun', '--show-sdk-path'], capture_output=True, text=True).stdout.strip() if sys.platform == 'darwin' else ''
        inc = ['-isysroot', sdk, '-isystem', sdk + '/usr/include/c++/v1'] if sdk else []
        subprocess.run(['c++', *inc, '-std=c++20', '-O1', '-w', '-o', exe, cpp], check=True)
        r = subprocess.run([exe, str(rounds)], capture_output=True, text=True)
        return r.returncode, r.stdout.strip()


def main():
    rounds = int(sys.argv[sys.argv.index('--rounds') + 1]) if '--rounds' in sys.argv else 3000
    # The test itself: each of these mistakes must be found.
    mistakes = [('a component of a null actor', 'd = OF(c, d0)', 'd = d0'), ('past the end of a list', 'AT(i, 2, n)', '(i + 2)'),
                ('a null list', 'd1 = SAFE(d,', 'd1 = d + 0 * SAFE(d,'), ('the wrong field', '(e + 80)', '(e + 16)'),
                ('before the start of a list', '(2u & uint32_t((1 - int32_t(i)) >> 31))', '2u'),
                ('a list of meshes that is null', 'd1 = SAFE(d, c)', 'd1 = d'),
                ('a bit past the end', '(w & uint32_t(int32_t(w - words) >> 31))', 'w'),
                ('a primitive that is not there', '& (0u - uint32_t(q1 != 0))', '')]
    with ThreadPoolExecutor(4) as pool:
        good = pool.submit(run, fetch_ahead.PLACES, rounds)
        planted = []
        for what, old, new in mistakes:
            places = [(*p[:3], p[3].replace(old, new)) for p in fetch_ahead.PLACES]
            assert places != fetch_ahead.PLACES, what
            planted.append((what, pool.submit(run, places, rounds)))
        code, text = good.result()
        print(text)
        for what, result in planted:
            bad, said = result.result()
            print('%s planted: %s -> %s' % ('ok  ' if bad else 'MISSED', what, said))
            code |= not bad
    return code


if __name__ == '__main__':
    sys.exit(main())
