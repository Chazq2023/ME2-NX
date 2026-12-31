#!/usr/bin/env python3
"""The statements of tools/fetch_ahead.py on made-up actors, components and textures: they must read only memory that the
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
struct World { uint32_t level, r24; std::vector<uint32_t> actors, first[2], count[2], loose[3], textures; std::vector<std::vector<uint32_t>> parts[2];
  std::vector<uint32_t> clips, links, primitives, bits; std::vector<std::vector<uint32_t>> meshes; std::vector<uint32_t> numbers; uint32_t movie, list, visible, elements; } w;
static void make() {
  memory.clear(); top = 0x40000000; w = {};
  auto parts = [&](uint32_t n) { std::vector<uint32_t> v; for (uint32_t i = 0; i < n; ++i) v.push_back(pick(8) ? object(1200) : 0); return v; };
  for (uint32_t i = 0, n = 1 + pick(12); i < n; ++i) {
    const uint32_t a = pick(5) ? object(400) : 0; w.actors.push_back(a);
    for (int k = 0; k < 2; ++k) {
      auto v = a ? parts(pick(4)) : std::vector<uint32_t>{}; w.parts[k].push_back(v);
      if (a) { memory[a + (k ? 60 : 76)] = array(v); memory[a + (k ? 64 : 80)] = uint32_t(v.size()); }
    }
  }
  w.level = object(400); memory[w.level + 60] = array(w.actors); memory[w.level + 64] = uint32_t(w.actors.size());
  const uint32_t world = object(400), levels = array({object(80), w.level}); memory[0x82EAEA94u] = world; memory[world + 72] = levels;
  w.r24 = object(100);
  const int at[] = {12, 36, 68};
  for (int k = 0; k < 3; ++k) { w.loose[k] = parts(1 + pick(6)); memory[w.r24 + at[k]] = array(w.loose[k]); memory[w.r24 + at[k] + 4] = uint32_t(w.loose[k].size()); }
  uint32_t next = 0; w.textures.clear();
  for (uint32_t i = 0, n = 1 + pick(5); i < n; ++i) { const uint32_t t = object(300), node = array({t, next, 0xDEAD0001u}); next = node; w.textures.insert(w.textures.begin(), node); }
  // A movie's list: 8 bytes an entry, the object behind (the word at +156 of the list itself is read for an object that is not there).
  std::vector<uint32_t> entries; for (uint32_t i = 0, n = 1 + pick(6); i < n; ++i) { w.clips.push_back(pick(5) ? object(200) : 0); entries.push_back(0xDEAD0001u); entries.push_back(w.clips.back()); }
  while (entries.size() < 40) entries.push_back(0xDEAD0001u);
  w.movie = array(entries);
  // The scene's primitives, a bit for each that is in view, and the lists of their meshes.
  w.bits.assign(1 + pick(3), 0);
  for (uint32_t i = 0; i < w.bits.size() * 32; ++i) {
    const bool in = pick(3) == 0; if (in) w.bits[i / 32] |= 1u << (i % 32);
    const uint32_t p = in ? object(160) : 0; w.primitives.push_back(p);
    if (in) { memory[p + 12] = object(700); memory[p + 16] = pick(4) ? object(200) : 0; }
  }
  while (w.primitives.size() > 1 && !w.primitives.back()) w.primitives.pop_back();  // the list ends with one in view
  w.elements = array(w.primitives);
  const uint32_t words = 32 * uint32_t(w.bits.size());
  w.visible = array({array(w.bits), pick(4) ? words - pick(31) : words});
  for (uint32_t i = 0, n = 1 + pick(9); i < n; ++i) {
    const uint32_t link = object(80); std::vector<uint32_t> all, meshes;
    for (uint32_t j = 0, m = pick(4); j < m; ++j) { const uint32_t mesh = object(320); meshes.push_back(mesh);
      all.insert(all.end(), {pick(9) ? pick(words) : 0xFFFFFFFFu, mesh, 0xDEAD0001u, 0xDEAD0001u}); }
    if (all.empty() && pick(2)) all = {pick(2) ? 0xFFFFFFFFu : 0u, 0xDEAD0001u, 0xDEAD0001u, 0xDEAD0001u};  // room for one, not used
    const uint32_t a = all.empty() ? 0 : array(all);
    for (int at : {32, 36, 44}) memory[link + at] = a;
    w.links.push_back(link); w.meshes.push_back(meshes); w.numbers.push_back(all.empty() ? 0xFFFFFFFFu : all[0]);
  }
  w.list = array(w.links);
}
'''

# How each place is run: the registers it reads, and what must have been asked for. {S}: the statement.
CASES = {
    ('8225CA80', '8225CB58'): '''for (uint32_t k = 0; k < w.actors.size(); ++k) {
      R r11, l_r10, l_r5; r11.u32 = w.level; l_r10.u32 = load(w.level + 60); l_r5.u32 = k * 4; fetched.clear(); {S}
      auto ahead = [&](uint32_t n) { return w.actors[k + n < w.actors.size() ? k + n : k]; };
      if (ahead(6)) { asked(ahead(6)); asked(ahead(6) + 64); asked(ahead(6) + 128); }
      if (ahead(4)) asked(load(ahead(4) + 76));
      const auto& v = w.parts[0][k + 2 < w.actors.size() ? k + 2 : k];
      for (size_t j = 0; j < v.size() && j < 2; ++j) { asked(v[j]); asked(v[j] + 80); asked(v[j] + 212); } }''',
    ('82485D60', '824866EC'): '''for (uint32_t k = 0; k < w.actors.size(); ++k) {
      ctx.r1.u32 = object(400); memory[ctx.r1.u32 + 144] = k; memory[ctx.r1.u32 + 148] = 1; fetched.clear(); {S}
      auto ahead = [&](uint32_t n) { return w.actors[k + n < w.actors.size() ? k + n : k]; };
      if (ahead(4)) asked(load(ahead(4) + 60));
      const auto& v = w.parts[1][k + 2 < w.actors.size() ? k + 2 : k];
      for (size_t j = 0; j < v.size() && j < 2; ++j) { asked(v[j]); asked(v[j] + 80); } }''',
    ('82485D60', '82486720'): '''for (size_t a = 0; a < w.actors.size(); ++a) for (uint32_t k = 0; k < w.parts[0][a].size(); ++k) {
      R r11, r30, r31; r11.u32 = load(w.actors[a] + 76); r31.u32 = k * 4; r30.u32 = uint32_t(w.parts[0][a].size()) - k; fetched.clear(); {S}
      const auto& v = w.parts[0][a]; if (k + 2 < v.size()) { asked(v[k + 2]); asked(v[k + 2] + 80); } }''',
    ('823EBBC0', '823EBC34'): '''for (size_t a = 0; a < w.actors.size(); ++a) for (uint32_t k = 0; k < w.parts[1][a].size(); ++k) {
      R r31, r11, r29; r31.u32 = w.actors[a]; r11.u32 = load(r31.u32 + 60); r29.u32 = k; fetched.clear(); {S}
      const auto& v = w.parts[1][a]; if (k + 2 < v.size()) { asked(v[k + 2]); asked(v[k + 2] + 80); } }''',
    ('82484D20', '82484D7C'): '''for (size_t a = 0; a < w.actors.size(); ++a) for (uint32_t k = 0; k < w.parts[0][a].size(); ++k) {
      R r30, r11, r31; r30.u32 = w.actors[a]; r11.u32 = load(r30.u32 + 76); r31.u32 = k * 4; fetched.clear(); {S}
      const auto& v = w.parts[0][a]; if (k + 2 < v.size()) { asked(v[k + 2] + 80); asked(v[k + 2] + 212); } }''',
    ('824C1058', None): '''{ R r31; r31.u32 = 0; {S} } { R r31; r31.u32 = 0x40000000; fetched.clear(); {S} asked(0x40000000 + 868); }''',
    ('82300C70', '82301064'): '''for (size_t k = 0; k < w.textures.size(); ++k) {
      R r28; ctx_r10.u32 = load(w.textures[k] + 4); r28.u32 = load(w.textures[k]); fetched.clear(); {S}
      for (size_t j = k + 1; j < w.textures.size() && j < k + 3; ++j) { asked(load(w.textures[j]) + 60); asked(load(w.textures[j]) + 212); } }''',
}
for nr, label in enumerate(('824861C4', '82486278', '82486844')):
    CASES[('82485D60', label)] = '''for (uint32_t k = 0; k < w.loose[%d].size(); ++k) {
      R r24, r30; r24.u32 = w.r24; r30.u32 = k; fetched.clear(); {S}
      const auto& v = w.loose[%d]; if (k + 2 < v.size()) { asked(v[k + 2]); asked(v[k + 2] + 80); asked(v[k + 2] + 212); } }''' % (nr, nr)
CASES[('82BBDC78', '82BBDCA4')] = '''for (uint32_t k = uint32_t(w.clips.size()); k-- > 0;) {
      R r11, r30; r11.u32 = w.movie; r30.u32 = k; fetched.clear(); {S}
      if (k >= 2) { asked(w.clips[k - 2]); asked(w.clips[k - 2] + 128); }
      if (k >= 1 && w.clips[k - 1]) asked(load(w.clips[k - 1] + 156)); }'''
for function, label, count_of, index, visible, elements in (('824F8168', '824F819C', 'r19', 'r15', 'r17', 32), ('824F8758', '824F878C', 'r21', 'r17', 'r19', 44),
                                                            ('824F8578', '824F85AC', 'r21', 'r17', 'r19', 36), ('824F8398', '824F83CC', 'r21', 'r17', 'r19', 36)):
    CASES[(function, label)] = '''for (uint32_t k = 0; k < w.links.size(); ++k) {
      R r11, %s, %s, %s; r11.u32 = w.list; %s.u32 = array({w.list, uint32_t(w.links.size())}); %s.u32 = k; %s.u32 = w.visible; fetched.clear(); {S}
      if (k + 5 < w.links.size()) { asked(w.links[k + 5]); asked(w.links[k + 5] + 64); }
      if (k + 3 < w.links.size()) asked(load(w.links[k + 3] + %d));
      if (k + 1 < w.links.size() && !w.meshes[k + 1].empty()) { const uint32_t id = w.numbers[k + 1];
        if (id != 0xFFFFFFFFu && (w.bits[id / 32] >> (id %% 32) & 1)) { asked(w.meshes[k + 1][0]); asked(w.meshes[k + 1][0] + 256); }
        if (id != 0xFFFFFFFFu && !(w.bits[id / 32] >> (id %% 32) & 1)) need(!fetched.count(w.meshes[k + 1][0]), "a mesh that is not drawn was asked for"); } }''' % (
        count_of, index, visible, count_of, index, visible, elements)
# The primitives in view: `left`, `bit`, `at4`, `array` are registers, `first` one too or None (it is at r1 + 112); then what the next one's asks for.
for function, label, left, bit, first, at4, elements, then in (
        ('824F50B0', '824F5438', 'r16', 'r20', None, 'r11', 'r9', 'asked(load(b + 8)); asked(load(b + 20));'),
        ('82392F28', '82393168', 'r27', 'r26', 'r24', 'r28', 'r11', 'asked(b + 8);'),
        ('824F7820', '824F78C0', 'r31', 'r29', 'r27', 'r10', 'r11', 'asked(load(b + 12) + 608); asked(load(b + 16)); asked(load(b + 16) + 188);')):
    CASES[(function, label)] = '''for (uint32_t k = 0; k < w.primitives.size(); ++k) if (w.primitives[k]) {
      R %s; %s.u32 = w.bits[k / 32] & (0u - (1u << (k %% 32))); %s.u32 = 1u << (k %% 32); %s.u32 = k * 4; %s.u32 = w.elements;
      %s = k / 32 * 32; fetched.clear(); {S}
      uint32_t next[2] = {}, n = 0; for (uint32_t j = k + 1; j %% 32 && n < 2; ++j) if (w.primitives[j]) next[n++] = w.primitives[j];
      if (n == 2) { asked(next[1]); asked(next[1] + 64); }
      if (n) { const uint32_t b = next[0]; %s } }''' % (
        ', '.join([left, bit, at4, elements] + ([first] if first else [])), left, bit, at4, elements,
        first + '.u32' if first else 'ctx.r1.u32 = object(120); memory[ctx.r1.u32 + 112]', then)
CASES[('82392F28', '823931F0')] = '''{ R r6, r7, r8, r21, r30; r30.u32 = 0x40000000; r21.u32 = 0x50000000; {S}
      need(r6.u32 == 0x40000000 && r7.u32 == 0x4D453142u && r8.u32 == 0x50000000, "the object or the view was not said"); }'''
CASES[('82211610', None)] = '''{ R r10; r10.u32 = 0x40000000; fetched.clear(); {S} asked(0x40000000); }'''
NAMES = {('8225CA80', 'r10'): 'l_r10', ('8225CA80', 'r5'): 'l_r5', ('82300C70', 'r10'): 'ctx_r10'}


def source(places):
    out = [HEAD, 'static R ctx_r10;', 'int main(int, char** argv) { for (long n = std::atol(argv[1]); n-- > 0;) { make();']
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
                ('a null list', 'd1 = SAFE(d,', 'd1 = d + 0 * SAFE(d,'), ('the next texture of none', 'q = OF(p, q0)', 'q = q0'),
                ('the wrong field', '(e + 212)', '(e + 112)'), ('a list of meshes that is null', 'd1 = SAFE(d, c)', 'd1 = d'),
                ('a bit past the end', '(w & uint32_t(int32_t(w - words) >> 31))', 'w'),
                ('a primitive that is not there', '& (0u - uint32_t(q2 != 0))', '')]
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
