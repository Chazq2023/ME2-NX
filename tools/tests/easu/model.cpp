// A model of the upscale's pixel shader (app/src/renut_engine/gpu/shaders/host/fsr_easu_ps.hlsl) on the computer: AMD's
// EASU, the shorter form of its filter, and the bilinear way out for flat neighbourhoods. For screenshots it prints how
// many pixels are flat and how far each differs from AMD's.
//   clang++ -O2 -std=c++20 tools/tests/easu/model.cpp -o /tmp/easu && /tmp/easu shot.bmp ...
// Screenshots: 1280x720 bitmaps (sips -s format bmp shot.jpg --out shot.bmp). They are scaled down to 853x480 first.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iterator>
#include <vector>
struct V { float r, g, b; };
struct Img { int w = 0, h = 0; std::vector<V> p; const V &at(int x, int y) const { return p[size_t(std::clamp(y,0,h-1))*w+std::clamp(x,0,w-1)]; } };
static Img Bmp(const char *f) {
  std::ifstream s(f, std::ios::binary); std::vector<uint8_t> d((std::istreambuf_iterator<char>(s)), {});
  Img i; if (d.size() < 54) return i;
  auto u32 = [&](int o) { uint32_t v; memcpy(&v, &d[o], 4); return v; };
  int off = u32(10), w = int(u32(18)), h = int(u32(22)), bpp = d[28] / 8; bool top = h < 0; h = std::abs(h);
  size_t st = (size_t(w) * bpp + 3) & ~size_t(3); i.w = w; i.h = h; i.p.resize(size_t(w) * h);
  for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) { const uint8_t *q = &d[off + st * (top ? y : h - 1 - y) + size_t(x) * bpp]; i.p[size_t(y) * w + x] = {q[2] / 255.f, q[1] / 255.f, q[0] / 255.f}; }
  return i;
}
static Img Down(const Img &a, int w, int h) {  // area average
  Img o; o.w = w; o.h = h; o.p.resize(size_t(w) * h);
  for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) {
    float x0 = float(x) * a.w / w, x1 = float(x + 1) * a.w / w, y0 = float(y) * a.h / h, y1 = float(y + 1) * a.h / h; V s{0,0,0}; float n = 0;
    for (int yy = int(y0); yy < std::min(a.h, int(std::ceil(y1))); ++yy) for (int xx = int(x0); xx < std::min(a.w, int(std::ceil(x1))); ++xx) {
      float k = (std::min(x1, xx + 1.f) - std::max(x0, float(xx))) * (std::min(y1, yy + 1.f) - std::max(y0, float(yy))); const V &c = a.at(xx, yy); s.r += c.r * k; s.g += c.g * k; s.b += c.b * k; n += k; }
    o.p[size_t(y) * w + x] = {std::round(s.r / n * 255) / 255, std::round(s.g / n * 255) / 255, std::round(s.b / n * 255) / 255}; }
  return o;
}
static float L(const V &c) { return c.b * .5f + (c.r * .5f + c.g); }
static float Rcp(float a){uint32_t u;memcpy(&u,&a,4);u=0x7ef07ebbu-u;memcpy(&a,&u,4);return a;}
static float Rsq(float a){uint32_t u;memcpy(&u,&a,4);u=0x5f347d74u-(u>>1);memcpy(&a,&u,4);return a;}
static float sat(float x) { return std::clamp(x, 0.f, 1.f); }
static void Set(float &dx, float &dy, float &len, float w, float a, float b, float c, float d, float e) {
  auto part = [&](float hi, float mid, float lo, float &dir) { float m = std::max(std::fabs(hi - mid), std::fabs(mid - lo)), g = hi - lo; dir += g * w; float l = sat(std::fabs(g) * Rcp(m)); len += l * l * w; };
  part(d, c, b, dx); part(e, c, a, dy);
}
struct Out { V full, bil, quick; float range, rangeAll; };
static Out Easu(const Img &s, int ox, int oy, float sx, float sy) {
  float px = (ox + .5f) * sx - .5f, py = (oy + .5f) * sy - .5f; int fx = int(std::floor(px)), fy = int(std::floor(py)); px -= fx; py -= fy;
  static const int T[12][2] = {{0,-1},{1,-1},{-1,1},{0,1},{0,0},{-1,0},{1,1},{2,1},{2,0},{1,0},{1,2},{0,2}}; V c[12]; float l[12];
  for (int i = 0; i < 12; ++i) c[i] = s.at(fx + T[i][0], fy + T[i][1]), l[i] = L(c[i]);
  enum { b, cc, i_, j, f, e, k, l_, h, g, o, n };
  float dx = 0, dy = 0, len = 0;
  Set(dx, dy, len, (1 - px) * (1 - py), l[b], l[e], l[f], l[g], l[j]); Set(dx, dy, len, px * (1 - py), l[cc], l[f], l[g], l[h], l[k]);
  Set(dx, dy, len, (1 - px) * py, l[f], l[i_], l[j], l[k], l[n]); Set(dx, dy, len, px * py, l[g], l[j], l[k], l[l_], l[o]);
  float r = dx * dx + dy * dy; if (r < 1 / 32768.f) { r = 1; dx = 1; } else r = Rsq(r); dx *= r; dy *= r;
  len *= .5f; len *= len; float st = (dx * dx + dy * dy) * Rcp(std::max(std::fabs(dx), std::fabs(dy))), l2x = 1 + (st - 1) * len, l2y = 1 - .5f * len, lob = .5f + (.25f - .04f - .5f) * len, clp = Rcp(lob);
  V a{0,0,0}; float aw = 0;
  for (int t = 0; t < 12; ++t) { float x = T[t][0] - px, y = T[t][1] - py, vx = (x * dx + y * dy) * l2x, vy = (-x * dy + y * dx) * l2y, d2 = std::min(vx * vx + vy * vy, clp), wb = .4f * d2 - 1, wa = lob * d2 - 1; wb *= wb; wa *= wa; wb = 25 / 16.f * wb - 9 / 16.f; float w = wb * wa; a.r += c[t].r * w; a.g += c[t].g * w; a.b += c[t].b * w; aw += w; }
  auto cl = [&](float v, float V::*m) { float lo = std::min({c[f].*m, c[g].*m, c[j].*m, c[k].*m}), hi = std::max({c[f].*m, c[g].*m, c[j].*m, c[k].*m}); return std::clamp(v / aw, lo, hi); };
  Out q; q.full = {cl(a.r, &V::r), cl(a.g, &V::g), cl(a.b, &V::b)};
  { // the new shader's form
    float d2x = dx * dx, d2y = dy * dy, sx2 = l2x * l2x, sy2 = l2y * l2y, clp1 = 1 / lob, B = 2 * clp1 - 5, C = (clp1 - 1) * (clp1 - 4), A = d2x * sx2 + d2y * sy2, Cc = d2y * sx2 + d2x * sy2, Bb = 2 * dx * dy * (sx2 - sy2); a = {0,0,0}; aw = 0;
    for (int t = 0; t < 12; ++t) { float x = T[t][0] - px, y = T[t][1] - py, d = std::min(x * Bb * y + ((x * x * A - clp1) + y * y * Cc), 0.f), w = ((d + B) * d + C) * d * d; a.r += c[t].r * w; a.g += c[t].g * w; a.b += c[t].b * w; aw += w; }
    q.quick = {cl(a.r, &V::r), cl(a.g, &V::g), cl(a.b, &V::b)}; }
  auto bi = [&](float V::*m) { return (c[f].*m * (1 - px) + c[g].*m * px) * (1 - py) + (c[j].*m * (1 - px) + c[k].*m * px) * py; }; q.bil = {bi(&V::r), bi(&V::g), bi(&V::b)};
  float lo = 9, hi = -9, la = 9, ha = -9; for (auto &v : c) { lo = std::min(lo, v.g); hi = std::max(hi, v.g); } (void)la; (void)ha; q.range = hi - lo;
  auto rg = [&](float V::*m) { float lo2 = 9, hi2 = -9; for (auto &v : c) lo2 = std::min(lo2, v.*m), hi2 = std::max(hi2, v.*m); return hi2 - lo2; }; q.rangeAll = std::max({q.range, rg(&V::r), rg(&V::b)});
  return q;
}
int main(int argc, char **argv) {
  const float th[] = {4, 6, 8, 12, 16}; double flat[5] = {}, blk[5] = {}, mse[5] = {}, worst[5] = {}, over[5] = {}; double qm = 0, qs = 0; double nPix = 0, nBlk = 0; int files = 0;
  for (int a = 1; a < argc; ++a) { Img big = Bmp(argv[a]); if (big.w != 1280 || big.h != 720) { fprintf(stderr, "skip %s %dx%d\n", argv[a], big.w, big.h); continue; } ++files;
    Img s = Down(big, 853, 480); float sx = 853 / 1280.f, sy = 480 / 720.f; std::vector<float> rg(1280 * 720); double f1[5] = {};
    for (int y = 0; y < 720; ++y) for (int x = 0; x < 1280; ++x) { Out o = Easu(s, x, y, sx, sy); rg[size_t(y) * 1280 + x] = o.range * 255; ++nPix;
      float d = std::max({std::fabs(o.full.r - o.bil.r), std::fabs(o.full.g - o.bil.g), std::fabs(o.full.b - o.bil.b)}) * 255;
      { float e = std::max({std::fabs(o.full.r - o.quick.r), std::fabs(o.full.g - o.quick.g), std::fabs(o.full.b - o.quick.b)}) * 255; qm = std::max<double>(qm, e); qs += double(e) * e; }
      for (int t = 0; t < 5; ++t) if (o.range * 255 <= th[t] + .01f) { ++flat[t]; ++f1[t]; mse[t] += d * d; worst[t] = std::max<double>(worst[t], d); if (d > 4.f) ++over[t]; } }
    for (int y = 0; y < 720; y += 4) for (int x = 0; x < 1280; x += 8) { ++nBlk; float m = 0; for (int yy = 0; yy < 4; ++yy) for (int xx = 0; xx < 8; ++xx) m = std::max(m, rg[size_t(y + yy) * 1280 + x + xx]); for (int t = 0; t < 5; ++t) if (m <= th[t] + .01f) ++blk[t]; }
    printf("%-34s flat pixels at 8/255: %4.1f %%\n", strrchr(argv[a], '/') ? strrchr(argv[a], '/') + 1 : argv[a], 100 * f1[2] / (1280 * 720)); }
  printf("the shorter filter against AMD's: rms %.4f, largest %.3f of 255\n", std::sqrt(qs / nPix), qm);
  for (int t = 0; t < 5; ++t) printf("threshold %2.0f/255: flat pixels %5.1f %%, whole 8x4 blocks %5.1f %%; difference to full EASU there: rms over the picture %.2f, largest %.0f, more than 4 steps: %.3f %% of the picture\n", th[t], 100 * flat[t] / nPix, 100 * blk[t] / nBlk, std::sqrt(mse[t] / nPix), worst[t], 100 * over[t] / nPix);
}
