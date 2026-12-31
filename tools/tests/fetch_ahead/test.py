#!/usr/bin/env python3
"""The statements of tools/fetch_ahead.py on made-up actors, components and textures: they must read only memory that the
lists really point to (a load of anything else can crash the console: run this after every change), and ask for the right
lines. No game files needed.   python3 tools/tests/fetch_ahead/test.py [--rounds N]"""
import os
import subprocess
import sys
import tempfile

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
struct World { uint32_t level, r24; std::vector<uint32_t> actors, first[2], count[2], loose[3], textures; std::vector<std::vector<uint32_t>> parts[2]; } w;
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
      for (size_t j = 0; j < v.size() && j < 2; ++j) { asked(v[j] + 80); asked(v[j] + 212); } }''',
    ('82485D60', '824866EC'): '''for (uint32_t k = 0; k < w.actors.size(); ++k) {
      ctx.r1.u32 = object(400); memory[ctx.r1.u32 + 144] = k; memory[ctx.r1.u32 + 148] = 1; fetched.clear(); {S}
      auto ahead = [&](uint32_t n) { return w.actors[k + n < w.actors.size() ? k + n : k]; };
      if (ahead(4)) asked(load(ahead(4) + 60));
      const auto& v = w.parts[1][k + 2 < w.actors.size() ? k + 2 : k];
      for (size_t j = 0; j < v.size() && j < 2; ++j) { asked(v[j]); asked(v[j] + 80); } }''',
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
    code, text = run(fetch_ahead.PLACES, rounds)
    print(text)
    # The test itself: each of these mistakes must be found.
    for what, old, new in (('a component of a null actor', 'd = OF(c, d0)', 'd = d0'), ('past the end of a list', 'AT(i, 2, n)', '(i + 2)'),
                           ('a null list', 'd1 = SAFE(d,', 'd1 = d + 0 * SAFE(d,'), ('the next texture of none', 'q = OF(p, q0)', 'q = q0'),
                           ('the wrong field', '(e + 212)', '(e + 112)')):
        planted = [(*p[:3], p[3].replace(old, new)) for p in fetch_ahead.PLACES]
        assert planted != fetch_ahead.PLACES, what
        bad, said = run(planted, rounds)
        print('%s planted: %s -> %s' % ('ok  ' if bad else 'MISSED', what, said))
        code |= not bad
    return code


if __name__ == '__main__':
    sys.exit(main())
