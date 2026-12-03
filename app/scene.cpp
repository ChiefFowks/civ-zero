#include "scene.h"
#include <algorithm>
#include <cmath>

namespace cz {
namespace {

uint32_t hsh(uint32_t a) { a ^= a >> 16; a *= 0x7feb352du; a ^= a >> 15; a *= 0x846ca68bu; a ^= a >> 16; return a; }
uint16_t blend(uint16_t a, uint16_t b, float f) { return mix(a, b, static_cast<int>(std::max(0.f, std::min(1.f, f)) * 255)); }
struct RGB { int r, g, b; };
uint16_t pack(RGB c) { return rgb(c.r, c.g, c.b); }
uint16_t shade(uint16_t c, float f) { return blend(c, rgb(0, 0, 0), 1.f - f); }   // f<1 darkens

// ---- one themed palette per era
struct Theme { RGB skyDay, skyNight, ground, shirt; };
const Theme kTheme[ERA_COUNT] = {
  {{120, 180, 230}, {10, 14, 36}, {72, 128, 60}, {150, 100, 60}},     // Stone Age: hide
  {{125, 185, 230}, {10, 14, 36}, {150, 122, 72}, {200, 160, 90}},    // Bronze Age: linen, dry earth
  {{110, 170, 220}, {10, 14, 36}, {70, 120, 58}, {130, 80, 50}},      // Iron Age
  {{100, 175, 235}, {10, 14, 36}, {188, 170, 110}, {236, 232, 220}},  // Classical: togas
  {{140, 168, 200}, {10, 14, 36}, {80, 124, 60}, {170, 50, 50}},      // Medieval
  {{150, 185, 215}, {10, 14, 36}, {92, 122, 62}, {60, 90, 160}},      // Renaissance
  {{150, 148, 140}, {14, 14, 24}, {82, 80, 72}, {96, 96, 100}},       // Industrial: smog
  {{110, 170, 235}, {10, 14, 36}, {92, 98, 104}, {60, 150, 200}},     // Modern
  {{90, 150, 225}, {8, 12, 40}, {78, 90, 104}, {40, 170, 130}},       // Information
  {{28, 36, 84}, {10, 10, 34}, {132, 98, 88}, {232, 232, 240}},       // Space: dark sky, red ground, suits
  {{36, 46, 108}, {10, 12, 40}, {56, 68, 92}, {160, 172, 192}},       // Intelligence: robots
  {{58, 28, 100}, {20, 10, 50}, {40, 30, 70}, {190, 150, 255}},       // Pre-Singularity: light-forms
};

struct Ctx {
  Canvas& c;
  int x0, y0, w, h, gy;
  uint32_t t;
  float ft, night;
  int era;
  uint32_t seed;
  uint16_t sky = 0, skyTop = 0, skyBot = 0;
  struct Glow { int x, y, r; uint16_t c; float s; };
  Glow gl[28] = {};
  int ng = 0;
  int sk1[3] = {0, 0, 0}, sk2[3] = {0, 0, 0};          // unpacked sky gradient ends (for the dithered sky)

  void px(int x, int y, uint16_t col) { if (x >= x0 && x < x0 + w && y >= y0 && y < y0 + h) c.pixel(x, y, col); }
  void rect(int x, int y, int rw, int rh, uint16_t col) {
    int ax = std::max(x, x0), ay = std::max(y, y0), bx = std::min(x + rw, x0 + w), by = std::min(y + rh, y0 + h);
    if (bx > ax && by > ay) c.rect(ax, ay, bx - ax, by - ay, col);
  }
  void disc(int cx, int cy, int r, uint16_t col) {
    for (int j = -r; j <= r; j++) for (int i = -r; i <= r; i++) if (i * i + j * j <= r * r + r / 2) px(cx + i, cy + j, col);
  }
  void ring(int cx, int cy, int r, uint16_t col) {
    int n = std::max(12, r * 6);
    for (int k = 0; k < n; k++) { float a = 6.2831853f * k / n; px(cx + static_cast<int>(std::lround(std::cos(a) * r)), cy + static_cast<int>(std::lround(std::sin(a) * r)), col); }
  }
  void line(int xa, int ya, int xb, int yb, uint16_t col) {
    int dx = std::abs(xb - xa), dy = -std::abs(yb - ya), sx = xa < xb ? 1 : -1, sy = ya < yb ? 1 : -1, err = dx + dy;
    for (int guard = 0; guard < 400; guard++) {
      px(xa, ya, col);
      if (xa == xb && ya == yb) break;
      int e2 = 2 * err;
      if (e2 >= dy) { err += dy; xa += sx; }
      if (e2 <= dx) { err += dx; ya += sy; }
    }
  }
  void tri(int cx, int baseY, int halfW, int ht, uint16_t col) {        // apex up
    for (int j = 0; j < ht; j++) { int hw = halfW * (j + 1) / ht; rect(cx - hw, baseY - ht + j, 2 * hw + 1, 1, col); }
  }
  int fx(float f) const { return x0 + static_cast<int>(w * f); }
  bool lit() const { return night > 0.35f; }
};

// ---- scenery pieces
// ---- shared drawing helpers (shaded buildings, plants, animals, light)
const uint16_t kWhite = rgb(255, 255, 255);
uint16_t lighten(uint16_t c, float f) { return blend(c, kWhite, f); }

float vnoise(uint32_t sd, float x) {                       // smooth 1-D value noise, 0..1
  int i = static_cast<int>(std::floor(x));
  float f = x - i; f = f * f * (3.f - 2.f * f);
  float a = (hsh(sd + static_cast<uint32_t>(i) * 374761393u) & 1023u) / 1023.f;
  float b = (hsh(sd + static_cast<uint32_t>(i + 1) * 374761393u) & 1023u) / 1023.f;
  return a + (b - a) * f;
}

void blendPx(Ctx& k, int x, int y, uint16_t col, float f) {
  if (x < k.x0 || x >= k.x0 + k.w || y < k.y0 || y >= k.y0 + k.h || x >= k.c.w() || y >= k.c.h()) return;
  k.c.pixel(x, y, blend(k.c.get(x, y), col, f));
}
void glow(Ctx& k, int cx, int cy, int r, uint16_t col, float strength) {   // soft light, only visible as it gets dark
  const float s = strength * std::min(1.f, k.night * 1.6f);
  if (s < 0.03f || r < 2) return;
  for (int j = -r; j <= r; j++)
    for (int i = -r; i <= r; i++) {
      float d2 = static_cast<float>(i * i + j * j) / (r * r);
      if (d2 >= 1.f) continue;
      float a = (1.f - d2); a *= a;
      blendPx(k, cx + i, cy + j, col, a * s);
    }
}
void light(Ctx& k, int cx, int cy, int r, uint16_t col, float strength) {  // queue a glow for after the night tint
  if (k.ng < 28) k.gl[k.ng++] = {cx, cy, r, col, strength};
}

void flame(Ctx& k, int cx, int gy, int sz) {
  uint32_t f = hsh(k.t / 90 + cx);
  int a = sz + static_cast<int>(f % 3), b = sz / 2 + 1 + static_cast<int>((f >> 4) % 2);
  k.rect(cx - 1, gy - 1, 3, 1, rgb(90, 60, 40));
  k.rect(cx - 1, gy - 1 - a, 3, a, rgb(240, 110, 30));
  k.rect(cx, gy - 1 - b, 1, b, rgb(255, 220, 90));
  if (a > 3) k.px(cx, gy - 2 - a, rgb(240, 110, 30));
  light(k, cx, gy - 3, 7 + sz * 2, rgb(255, 160, 60), 0.75f);
}
void smoke(Ctx& k, int cx, int gy, int rise, uint16_t col, int n = 5) {
  for (int i = 0; i < n; i++) {
    float ph = std::fmod(k.ft * 0.5f + i * 0.2f + (cx % 7) * 0.13f, 1.f);
    int py = gy - static_cast<int>(ph * rise), pxx = cx + static_cast<int>(std::sin(ph * 5 + i) * 3) + static_cast<int>(ph * 4);
    int r = 1 + static_cast<int>(ph * 2);
    k.disc(pxx, py, r, blend(k.sky, col, 0.75f - ph * 0.6f));
  }
}

void shadow(Ctx& k, int x, int w, int len = 4);
uint16_t treeLeaf(const Ctx& k) {                         // green foliage even where the ground is sand or concrete
  if (k.era == 1 || k.era == 3) return rgb(104, 128, 58);
  if (k.era >= 6) return rgb(58, 120, 66);
  return shade(pack(kTheme[k.era].ground), 0.85f);
}
// A leafy tree: trunk, three tones of canopy (lit left, shaded right and underneath).
void tree(Ctx& k, int cx, int gy, int ht, int kind = 0) {
  const uint16_t leaf = treeLeaf(k);
  shadow(k, cx - ht / 5, ht / 3 + 3, 3);
  k.rect(cx, gy - ht / 2, 2, ht / 2, rgb(96, 64, 40)); k.rect(cx + 1, gy - ht / 2, 1, ht / 2, rgb(70, 46, 30));
  if (kind == 1) {                                                   // pine: stacked triangles
    for (int i = 0; i < 3; i++) k.tri(cx + 1, gy - ht / 3 - i * (ht / 4), ht / 4 + 3 - i, ht / 3 + 1, shade(leaf, 0.8f + i * 0.08f));
    return;
  }
  if (kind == 2) {                                                   // cypress / poplar: tall thin
    k.disc(cx + 1, gy - ht / 2 - ht / 4, ht / 5 + 1, shade(leaf, 0.75f)); k.rect(cx - 1, gy - ht, 5, ht / 2 + 1, shade(leaf, 0.75f)); k.rect(cx, gy - ht - 1, 3, 2, shade(leaf, 0.75f));
    k.rect(cx + 2, gy - ht, 2, ht / 2, shade(leaf, 0.6f));
    return;
  }
  int r = ht / 3 + 1, cy = gy - ht / 2 - ht / 5;
  k.disc(cx + 1, cy + 1, r, shade(leaf, 0.7f));
  k.disc(cx, cy, r, leaf);
  k.disc(cx - r / 3, cy - r / 3, std::max(1, r / 2), lighten(leaf, 0.22f));
}
void palm(Ctx& k, int cx, int gy, int ht) {
  for (int j = 0; j < ht; j++) k.px(cx + static_cast<int>(std::sin(j * 0.25f) * 1.5f), gy - j, j % 3 ? rgb(130, 96, 60) : rgb(100, 72, 46));
  int tx = cx + static_cast<int>(std::sin(ht * 0.25f) * 1.5f), ty = gy - ht;
  float sway = std::sin(k.ft * 1.3f + cx) * 1.2f;
  for (int a = 0; a < 6; a++) {
    float ang = -3.14159f + a * 0.628f;
    k.line(tx, ty, tx + static_cast<int>(std::cos(ang) * 6 + sway), ty - static_cast<int>(std::sin(ang) * 3) + (a == 0 || a == 5 ? 3 : 0), a % 2 ? rgb(70, 140, 60) : rgb(50, 110, 50));
  }
  k.px(tx, ty + 1, rgb(110, 70, 40)); k.px(tx + 1, ty + 1, rgb(110, 70, 40));
}
void bush(Ctx& k, int cx, int gy, int r) {
  uint16_t g = shade(treeLeaf(k), 0.95f);
  k.disc(cx - r / 2, gy - r / 2, r / 2 + 1, shade(g, 0.8f)); k.disc(cx + r / 2, gy - r / 2, r / 2 + 1, shade(g, 0.8f)); k.disc(cx, gy - r / 2 - 1, r / 2 + 1, g);
  k.px(cx - 1, gy - r - 1, lighten(g, 0.3f));
}

// A soft shadow on the ground, cast to the right of whatever stands at x..x+w.
void shadow(Ctx& k, int x, int w, int len) {
  for (int i = 0; i < w + len; i++) {
    float f = i < w ? 0.30f : 0.30f * (1.f - static_cast<float>(i - w) / len);
    blendPx(k, x + i, k.gy, rgb(0, 0, 0), f); blendPx(k, x + i + 1, k.gy + 1, rgb(0, 0, 0), f * 0.8f);
  }
}
// A solid block lit from the left: bright top edge, darker right side and base.
void block(Ctx& k, int x, int y, int w, int h, uint16_t c) {
  if (w <= 0 || h <= 0) return;
  int side = std::max(2, w / 4);
  if (y + h >= k.gy - 1 && y + h <= k.gy + 1) shadow(k, x + 1, w, std::min(6, 2 + h / 4));
  k.rect(x, y, w, h, c); k.rect(x + w - side, y, side, h, shade(c, 0.8f));
  k.rect(x, y, w, 1, lighten(c, 0.2f)); k.rect(x, y + h - 1, w, 1, shade(c, 0.7f));
}
void bricks(Ctx& k, int x, int y, int w, int h, uint16_t mortar, int step = 3) {
  for (int r = 0, j = y + step - 1; j < y + h - 1; j += step, r++) {
    k.rect(x, j, w, 1, mortar);
    for (int i = x + ((r & 1) ? 3 : 0); i < x + w; i += 6) k.rect(i, j - step + 1, 1, step - 1, mortar);
  }
}
// A window: lit gold at night, otherwise a bit of reflected sky; small frame.
void win(Ctx& k, int x, int y, int w, int h, uint16_t frame, uint32_t sd = 0) {
  bool on = k.lit() && (hsh(x * 31 + y * 17 + sd + k.seed) % 5) < 4;
  k.rect(x - 1, y - 1, w + 2, h + 2, frame);
  k.rect(x, y, w, h, on ? rgb(255, 222, 120) : blend(k.sky, rgb(40, 60, 90), 0.35f));
  if (!on && w > 2) k.px(x, y, lighten(k.sky, 0.3f));
  if (w >= 4) k.rect(x + w / 2, y, 1, h, frame);
}
void doorway(Ctx& k, int cx, int gyb, int w, int h, uint16_t c, bool arch) {
  k.rect(cx - w / 2, gyb - h, w, h, c);
  if (arch) { k.disc(cx, gyb - h, w / 2, c); }
  k.px(cx + w / 2 - 2, gyb - h / 2, rgb(220, 190, 90));
  if (k.lit()) k.rect(cx - w / 2 + 1, gyb - h + 1, 1, h - 1, rgb(255, 200, 100));
}
void roof(Ctx& k, int cx, int baseY, int halfW, int ht, uint16_t c, bool thatch) {
  for (int j = 0; j < ht; j++) {
    int hw = halfW * (j + 1) / ht + 1;
    uint16_t row = (j & 1) ? shade(c, 0.9f) : c;
    k.rect(cx - hw, baseY - ht + j, hw + 1, 1, row);                          // lit side
    k.rect(cx + 1, baseY - ht + j, hw, 1, shade(row, 0.72f));                  // shaded side
    if (thatch && j > 0) for (int i = -hw; i <= hw; i += 3) k.px(cx + i + (j & 1), baseY - ht + j, shade(c, 0.6f));
  }
  k.rect(cx - halfW - 1, baseY - 1, 2 * halfW + 3, 1, shade(c, 0.55f));        // eaves shadow
}
// A cottage: walls, roof, door, window, chimney with smoke.
void house(Ctx& k, int cx, int gyb, int w, int h, uint16_t wall, uint16_t roofc, int roofH, bool thatch, bool chimney, uint32_t sd = 0) {
  block(k, cx - w / 2, gyb - h, w, h, wall);
  roof(k, cx, gyb - h, w / 2 + 1, roofH, roofc, thatch);
  doorway(k, cx - w / 6, gyb, std::max(3, w / 4), std::max(5, h * 2 / 3), shade(wall, 0.35f), false);
  if (w >= 12) win(k, cx + w / 5, gyb - h + h / 3, 3, 3, shade(wall, 0.5f), sd);
  if (chimney) {
    int chx = cx + w / 3; k.rect(chx, gyb - h - roofH + 1, 3, roofH / 2 + 2, shade(wall, 0.65f));
    smoke(k, chx + 1, gyb - h - roofH, 14, rgb(170, 170, 175), 3);
  }
}
void windows(Ctx& k, int bx, int by, int bw, int bh, int stepx, int stepy) {
  for (int j = by + 2; j < by + bh - 2; j += stepy)
    for (int i = bx + 2; i < bx + bw - 3; i += stepx) {
      bool on = k.lit() && (hsh(i * 31 + j * 17 + k.seed) % 5) < 3;
      k.rect(i, j, 2, 2, on ? rgb(255, 224, 120) : blend(rgb(60, 80, 110), k.sky, 0.25f));
    }
}
void crenels(Ctx& k, int x, int y, int w, uint16_t col) { for (int i = 0; i < w; i += 4) k.rect(x + i, y - 2, 2, 2, col); }

// Animals that wander slowly about the scene.
void critter(Ctx& k, int kind, float f0, float range, float speed, int sd) {
  float ph = k.ft * speed + sd * 1.7f;
  int x = k.fx(f0) + static_cast<int>(std::sin(ph) * range), dir = std::cos(ph) >= 0 ? 1 : -1;
  int gb = k.gy + 5 - (sd % 2);
  bool step = (k.t / 260 + sd) % 2 == 0;
  switch (kind) {
    case 0: {  // sheep
      k.rect(x - 3, gb - 5, 6, 3, rgb(236, 232, 222)); k.px(x - 2, gb - 6, rgb(246, 242, 232)); k.px(x, gb - 6, rgb(246, 242, 232));
      k.rect(x + dir * 3 - (dir < 0 ? 1 : 0), gb - 5, 2, 2, rgb(60, 50, 44));
      k.px(x - 2, gb - 2, rgb(60, 50, 44)); k.px(x + 1, gb - 2 + (step ? 0 : -1), rgb(60, 50, 44)); k.px(x + 2, gb - 2, rgb(60, 50, 44)); k.px(x - 3, gb - 2 - (step ? 1 : 0), rgb(60, 50, 44));
      break;
    }
    case 1: {  // dog
      k.rect(x - 3, gb - 4, 5, 2, rgb(150, 104, 62)); k.rect(x + dir * 3 - (dir < 0 ? 1 : 0), gb - 5, 2, 2, rgb(130, 90, 54));
      k.px(x - dir * 3, gb - 5 - (step ? 1 : 0), rgb(130, 90, 54));
      k.px(x - 2, gb - 2, rgb(110, 76, 46)); k.px(x + 1, gb - 2 + (step ? 0 : -1), rgb(110, 76, 46));
      break;
    }
    case 2: {  // cow
      k.rect(x - 4, gb - 6, 8, 4, rgb(240, 238, 230)); k.rect(x - 2, gb - 6, 3, 2, rgb(70, 56, 50)); k.rect(x + 1, gb - 4, 2, 2, rgb(70, 56, 50));
      k.rect(x + dir * 4 - (dir < 0 ? 2 : 0), gb - 7, 3, 3, rgb(226, 220, 208)); k.px(x + dir * 5, gb - 8, rgb(230, 224, 200));
      for (int i : {-3, 2}) k.rect(x + i, gb - 2, 1, 2 - (step && i < 0 ? 1 : 0), rgb(90, 76, 66));
      break;
    }
    case 3: {  // chicken
      k.rect(x - 1, gb - 3, 3, 2, rgb(236, 230, 214)); k.px(x + dir * 2, gb - 4, rgb(236, 230, 214)); k.px(x + dir * 3, gb - 3, rgb(240, 180, 60)); k.px(x + dir * 2, gb - 5, rgb(210, 50, 50));
      k.px(x, gb - 1, rgb(240, 180, 60));
      break;
    }
    case 4: {  // mammoth (far away, big and slow)
      uint16_t fur = rgb(86, 58, 42), dk = rgb(60, 40, 30);
      k.disc(x, gb - 8, 5, fur); k.rect(x - 6, gb - 8, 12, 5, fur); k.disc(x + dir * 5, gb - 9, 3, dk);
      k.line(x + dir * 7, gb - 8, x + dir * 8, gb - 4, dk);                              // trunk
      k.line(x + dir * 6, gb - 7, x + dir * 9, gb - 8, rgb(236, 230, 210));              // tusk
      for (int i : {-5, -2, 1, 4}) k.rect(x + i, gb - 3, 2, 3 - ((i + (step ? 1 : 0)) & 1 ? 1 : 0), dk);
      break;
    }
    default: {  // donkey / camel
      k.rect(x - 4, gb - 6, 8, 3, rgb(176, 140, 96)); k.rect(x + dir * 4 - (dir < 0 ? 1 : 0), gb - 8, 2, 4, rgb(160, 124, 84)); k.rect(x + dir * 4 - (dir < 0 ? 2 : 0), gb - 9, 3, 2, rgb(150, 114, 76));
      if (kind == 6) k.rect(x - 1, gb - 8, 3, 2, rgb(176, 140, 96));
      for (int i : {-3, 3}) k.rect(x + i, gb - 3, 1, 3 - (step && i < 0 ? 1 : 0), rgb(120, 90, 60));
      break;
    }
  }
}
void sailboat(Ctx& k, int x, int wy) {
  float bob = std::sin(k.ft * 1.5f + x) * 0.6f; int y = wy + static_cast<int>(bob);
  k.rect(x - 4, y - 1, 9, 2, rgb(110, 76, 50)); k.px(x - 5, y - 2, rgb(110, 76, 50)); k.px(x + 5, y - 2, rgb(110, 76, 50));
  k.line(x, y - 2, x, y - 9, rgb(90, 66, 46)); k.tri(x + 2, y - 2, 3, 7, rgb(244, 240, 228)); k.rect(x + 1, y - 8, 1, 6, rgb(230, 226, 214));
}

// ---- background layers: far mountains / hills / skylines, clouds, water, ground
// Sky colour at a pixel: a vertical gradient with ordered dithering so there are no visible bands.
uint16_t skyAt(const Ctx& k, int x, int j) {
  static const uint8_t bay[16] = {0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5};
  const int r1 = k.sk1[0], g1 = k.sk1[1], b1 = k.sk1[2], r2 = k.sk2[0], g2 = k.sk2[1], b2 = k.sk2[2];
  const float f = static_cast<float>(j) / k.h, d = (bay[(j & 3) * 4 + (x & 3)] / 16.f - 0.47f) * 4.5f;
  auto cl = [](float v) { return static_cast<int>(std::max(0.f, std::min(255.f, v))); };
  return rgb(cl(r1 + (r2 - r1) * f + d), cl(g1 + (g2 - g1) * f + d), cl(b1 + (b2 - b1) * f + d));
}

// One ridge line of rolling hills. Returns nothing; draws columns from the ridge down to the ground line.
void ridge(Ctx& k, uint32_t sd, float base, float amp, float freq, uint16_t col, uint16_t snow = 0, int treeEvery = 0, uint16_t treeCol = 0) {
  for (int i = 0; i < k.w; i++) {
    float n = vnoise(sd, i * freq) * 0.7f + vnoise(sd + 99, i * freq * 2.7f) * 0.3f;
    int ht = static_cast<int>(base + amp * n), top = k.gy - ht;
    k.rect(k.x0 + i, top, 1, ht + 1, col);
    k.px(k.x0 + i, top, lighten(col, 0.16f));
    if (ht > 6) k.rect(k.x0 + i, k.gy - 2, 1, 2, shade(col, 0.88f));
    if (snow && ht > base + amp * 0.62f) k.rect(k.x0 + i, top, 1, 1 + static_cast<int>((ht - base - amp * 0.62f) / 3), snow);
    if (treeEvery && (i % treeEvery) == static_cast<int>(hsh(sd + i / treeEvery) % treeEvery)) {
      int th = 2 + static_cast<int>(hsh(i + sd) % 3);
      k.rect(k.x0 + i, top - th + 1, 1, th, treeCol);
      k.px(k.x0 + i - 1, top - 1, treeCol); k.px(k.x0 + i + 1, top - 1, treeCol);
    }
  }
}
// A city skyline made of boxes with lit windows at night.
void skyline(Ctx& k, uint32_t sd, int hMax, int wMin, int wMax, uint16_t col, bool windowsOn, bool antennas) {
  int x = 0, idx = 0;
  while (x < k.w) {
    uint32_t h0 = hsh(sd + idx * 7919);
    int bw = wMin + static_cast<int>(h0 % std::max(1, wMax - wMin + 1)), bh = hMax / 3 + static_cast<int>((h0 >> 8) % std::max(1, hMax * 2 / 3));
    k.rect(k.x0 + x, k.gy - bh, bw, bh, col);
    if (antennas && (h0 >> 20) % 4 == 0) k.rect(k.x0 + x + bw / 2, k.gy - bh - 4, 1, 4, col);
    if (windowsOn && bw >= 5)
      for (int j = k.gy - bh + 2; j < k.gy - 2; j += 3)
        for (int i = x + 1; i < x + bw - 1; i += 2)
          if (k.lit() && hsh(i * 13 + j * 29 + sd) % 4 == 0) k.px(k.x0 + i, j, rgb(255, 224, 140));
    x += bw + static_cast<int>((h0 >> 12) % 2);
    idx++;
  }
}
void cloud(Ctx& k, int cx, int cy, int sz, uint16_t top, uint16_t under) {
  k.disc(cx + 1, cy + 1, sz, under); k.disc(cx + sz + 1, cy + 2, sz - 1, under); k.disc(cx - sz, cy + 2, sz - 1, under);
  k.disc(cx, cy, sz, top); k.disc(cx + sz, cy + 1, sz - 1, top); k.disc(cx - sz, cy + 1, sz - 1, top);
  k.rect(cx - sz - 1, cy + sz - 1, 2 * sz + 3, 1, under);
}
void clouds(Ctx& k) {
  int n = k.era == 6 ? 2 : 3;
  uint16_t top = k.era == 6 ? rgb(176, 172, 166) : rgb(246, 248, 252), under = k.era == 6 ? rgb(130, 126, 122) : rgb(196, 206, 226);
  for (int i = 0; i < n; i++) {
    float speed = 3.5f + i * 1.7f, span = static_cast<float>(k.w + 60);
    int cx = k.x0 - 30 + static_cast<int>(std::fmod(k.ft * speed + (hsh(k.seed + i) % 400), span));
    int cy = k.y0 + 6 + i * 6 + static_cast<int>(hsh(k.seed * 3 + i) % 6), sz = 3 + (i % 2);
    if (cy + sz < k.gy - 12) cloud(k, cx, cy, sz, top, under);
  }
}
// Soft bands of colour in the space eras.
void nebula(Ctx& k) {
  for (int b = 0; b < 3; b++) {
    uint16_t c = b == 0 ? rgb(120, 60, 200) : b == 1 ? rgb(40, 120, 220) : rgb(200, 60, 160);
    for (int i = 0; i < k.w; i++) {
      float y = k.y0 + k.h * (0.2f + 0.18f * b) + std::sin(i * 0.035f + b * 2.f + k.ft * 0.15f) * 4.f;
      for (int j = -3; j <= 3; j++) blendPx(k, k.x0 + i, static_cast<int>(y) + j, c, 0.10f * (1.f - std::abs(j) / 4.f));
    }
  }
}

void backdrop(Ctx& k) {
  const int H = k.gy - k.y0;
  const uint16_t sk = k.sky;
  auto haze = [&](RGB c, float f) { return blend(pack(c), sk, f); };
  switch (k.era) {
    case 0:
      ridge(k, k.seed + 1, H * 0.20f, H * 0.42f, 0.018f, haze({150, 160, 190}, 0.45f), rgb(244, 248, 255));
      ridge(k, k.seed + 2, H * 0.08f, H * 0.2f, 0.03f, haze({70, 110, 80}, 0.25f), 0, 6, haze({40, 80, 56}, 0.1f));
      break;
    case 1:
      ridge(k, k.seed + 3, H * 0.10f, H * 0.18f, 0.015f, haze({200, 170, 120}, 0.40f));
      ridge(k, k.seed + 4, H * 0.06f, H * 0.10f, 0.03f, haze({190, 156, 104}, 0.25f));
      break;
    case 2:
      ridge(k, k.seed + 5, H * 0.16f, H * 0.36f, 0.02f, haze({110, 130, 170}, 0.45f));
      ridge(k, k.seed + 6, H * 0.08f, H * 0.2f, 0.035f, haze({50, 96, 64}, 0.2f), 0, 5, haze({34, 70, 46}, 0.1f));
      break;
    case 3:
      ridge(k, k.seed + 7, H * 0.18f, H * 0.34f, 0.017f, haze({130, 150, 190}, 0.45f));
      ridge(k, k.seed + 8, H * 0.07f, H * 0.18f, 0.03f, haze({120, 140, 80}, 0.28f), 0, 9, haze({70, 100, 56}, 0.1f));
      break;
    case 4:
      ridge(k, k.seed + 9, H * 0.20f, H * 0.34f, 0.02f, haze({120, 140, 180}, 0.5f), rgb(236, 240, 248));
      ridge(k, k.seed + 10, H * 0.08f, H * 0.16f, 0.028f, haze({90, 130, 70}, 0.25f), 0, 8, haze({50, 90, 50}, 0.1f));
      break;
    case 5:
      ridge(k, k.seed + 11, H * 0.14f, H * 0.28f, 0.02f, haze({130, 150, 190}, 0.5f));
      ridge(k, k.seed + 12, H * 0.06f, H * 0.16f, 0.03f, haze({110, 150, 80}, 0.25f));
      for (int i = 0; i < 3; i++) {                                              // far windmills
        int mx = k.fx(0.12f + i * 0.31f) + static_cast<int>(hsh(k.seed + i) % 9), my = k.gy - H / 4 - 3;
        k.rect(mx, my, 1, 5, haze({220, 214, 196}, 0.3f));
        float a = k.ft * 0.7f + i; k.line(mx, my, mx + static_cast<int>(std::cos(a) * 3), my + static_cast<int>(std::sin(a) * 3), haze({140, 110, 80}, 0.3f));
        k.line(mx, my, mx - static_cast<int>(std::cos(a) * 3), my - static_cast<int>(std::sin(a) * 3), haze({140, 110, 80}, 0.3f));
      }
      break;
    case 6:
      skyline(k, k.seed + 13, H * 4 / 10, 5, 11, haze({96, 90, 88}, 0.45f), false, false);
      for (int i = 0; i < 4; i++) {                                              // far chimneys
        int cx = k.fx(0.08f + i * 0.27f) + static_cast<int>(hsh(k.seed + i) % 7);
        k.rect(cx, k.gy - H * 6 / 10, 2, H * 6 / 10, haze({96, 90, 88}, 0.45f));
        smoke(k, cx, k.gy - H * 6 / 10, 12, rgb(120, 118, 116), 3);
      }
      break;
    case 7:
      skyline(k, k.seed + 14, H * 7 / 10, 7, 15, haze({120, 140, 170}, 0.55f), true, true);
      break;
    case 8:
      skyline(k, k.seed + 15, H * 7 / 10, 6, 13, haze({90, 130, 170}, 0.55f), true, true);
      ridge(k, k.seed + 16, H * 0.06f, H * 0.12f, 0.03f, haze({90, 130, 100}, 0.35f));
      for (int i = 0; i < 4; i++) {                                              // wind turbines on the far ridge
        int tx = k.fx(0.1f + i * 0.24f), ty = k.gy - H / 3;
        k.rect(tx, ty, 1, H / 4, rgb(220, 226, 232));
        float a = k.ft * 1.1f + i * 2.1f;
        for (int b = 0; b < 3; b++) { float ab = a + b * 2.094f; k.line(tx, ty, tx + static_cast<int>(std::cos(ab) * 5), ty + static_cast<int>(std::sin(ab) * 5), rgb(236, 240, 244)); }
      }
      break;
    case 9:
      ridge(k, k.seed + 17, H * 0.12f, H * 0.34f, 0.022f, haze({150, 90, 80}, 0.4f));
      ridge(k, k.seed + 18, H * 0.05f, H * 0.14f, 0.04f, haze({120, 70, 64}, 0.2f));
      break;
    case 10:
      skyline(k, k.seed + 19, H * 8 / 10, 4, 9, haze({70, 60, 140}, 0.5f), true, true);
      for (int i = 0; i < k.w; i++) blendPx(k, k.x0 + i, k.gy - 1, rgb(90, 240, 255), 0.5f);
      break;
    default:
      ridge(k, k.seed + 20, H * 0.12f, H * 0.34f, 0.02f, haze({110, 60, 190}, 0.45f));
      ridge(k, k.seed + 21, H * 0.06f, H * 0.18f, 0.034f, haze({150, 100, 240}, 0.3f));
      break;
  }
}

// ---- water: a small lake in the middle distance (early eras)
bool hasLake(const Ctx& k) { return k.era <= 5; }
int lakeX(const Ctx& k) { return k.x0 + 6 + static_cast<int>(hsh(k.seed * 7 + k.era) % std::max(1, k.w - 70)); }
void lake(Ctx& k) {
  if (!hasLake(k)) return;
  int x = lakeX(k), wd = 44, gy = k.gy;
  uint16_t w1 = blend(rgb(70, 130, 190), k.sky, 0.25f), w2 = shade(w1, 0.82f);
  k.rect(x + 6, gy - 4, wd - 12, 1, w1); k.rect(x + 2, gy - 3, wd - 4, 1, w1); k.rect(x, gy - 2, wd, 2, w2);
  for (int i = 0; i < 6; i++) {                                                   // glints
    uint32_t hh = hsh(i * 131 + k.seed);
    int gx = x + 3 + static_cast<int>(hh % (wd - 6)), gyy = gy - 3 + static_cast<int>((hh >> 8) % 3);
    if (((k.t / 400 + i) % 3) != 0) k.px(gx, gyy, lighten(w1, 0.55f));
  }
  for (int i : {2, wd - 4}) { k.rect(x + i, gy - 6, 1, 4, rgb(86, 124, 60)); k.rect(x + i + 1, gy - 5, 1, 3, rgb(70, 106, 50)); }   // reeds
}

// ---- ground: grass or earth with a path / road, and the details that make it feel lived in
void ground(Ctx& k) {
  const int w = k.w, gy = k.gy;
  uint16_t g = pack(kTheme[k.era].ground), gl = lighten(g, 0.16f), gd = shade(g, 0.82f);
  k.rect(k.x0, gy, w, 7, g);
  k.rect(k.x0, gy, w, 1, gl);
  k.rect(k.x0, gy + 1, w, 1, blend(g, gl, 0.4f));
  k.rect(k.x0, gy + 6, w, 1, gd);
  switch (k.era) {
    case 6: case 7: case 8: {                                                    // sidewalk, asphalt, lane markings
      uint16_t road = k.era == 6 ? rgb(70, 66, 62) : rgb(58, 60, 66), side = k.era == 6 ? rgb(110, 104, 98) : rgb(120, 126, 134);
      k.rect(k.x0, gy, w, 2, side); k.rect(k.x0, gy + 2, w, 4, road); k.rect(k.x0, gy + 6, w, 1, side);
      if (k.era != 6) for (int i = 0; i < w; i += 10) k.rect(k.x0 + i, gy + 4, 5, 1, k.era == 7 ? rgb(230, 200, 80) : rgb(220, 224, 230));
      else for (int i = 0; i < w; i += 5) k.rect(k.x0 + i, gy + 3, 1, 2, rgb(54, 50, 46));
      break;
    }
    case 9: {                                                                    // regolith, craters and rocks
      for (int i = 0; i < w; i += 17) {
        uint32_t hh = hsh(i + k.seed);
        int cx = k.x0 + i + static_cast<int>(hh % 12), r = 2 + static_cast<int>((hh >> 6) % 3);
        k.rect(cx - r, gy + 3, 2 * r + 1, 2, gd); k.rect(cx - r + 1, gy + 3, 2 * r - 1, 1, shade(g, 0.65f));
        if ((hh >> 10) % 3 == 0) { k.rect(cx + 6, gy + 1, 3, 2, shade(g, 0.7f)); k.px(cx + 6, gy + 1, gl); }
      }
      break;
    }
    case 10: case 11: {                                                          // dark floor with glowing seams
      uint16_t seam = k.era == 10 ? rgb(60, 190, 220) : rgb(170, 120, 255);
      float pulse = 0.5f + 0.5f * std::sin(k.ft * 1.5f);
      for (int i = 0; i < w; i += 14) k.rect(k.x0 + i, gy + 1, 1, 6, blend(g, seam, 0.35f + 0.3f * pulse));
      k.rect(k.x0, gy + 3, w, 1, blend(g, seam, 0.25f + 0.2f * pulse));
      break;
    }
    default: {                                                                   // dirt path, wandering a little
      uint16_t path = k.era == 1 || k.era == 3 ? rgb(214, 190, 140) : rgb(176, 146, 104);
      for (int i = 0; i < w; i++) {
        int off = static_cast<int>(std::sin(i * 0.045f + k.seed) * 1.2f);
        k.px(k.x0 + i, gy + 3 + off, path); k.px(k.x0 + i, gy + 4 + off, shade(path, 0.9f));
        if (k.era >= 4 && (i + off) % 5 == 0) k.px(k.x0 + i, gy + 4 + off, shade(path, 0.7f));      // cobbles
      }
      break;
    }
  }
  if (k.era <= 5) {                                                              // grass tufts, flowers, pebbles
    for (int i = 0; i < w; i += 6) {
      uint32_t hh = hsh(i * 31 + k.seed);
      int x = k.x0 + i + static_cast<int>(hh % 5);
      uint16_t blade = k.era == 1 ? rgb(150, 150, 70) : shade(g, 0.7f);
      k.px(x, gy - 1, blade); k.px(x + 1, gy - 2 + static_cast<int>(hh % 2), blade);
      if ((hh >> 8) % 7 == 0) { uint16_t fl[] = {rgb(240, 90, 90), rgb(250, 220, 80), rgb(250, 250, 250), rgb(200, 120, 240)}; k.px(x + 2, gy - 2, fl[(hh >> 12) % 4]); k.px(x + 2, gy - 1, rgb(70, 130, 60)); }
      if ((hh >> 16) % 9 == 0) k.rect(x, gy + 5, 2, 1, rgb(140, 138, 134));
    }
  } else {
    for (int i = 0; i < w; i += 9) k.px(k.x0 + i + static_cast<int>(hsh(i + k.seed) % 6), gy + 5, shade(g, 0.8f));
  }
}

// ---- night: everything that is not sky or a light gets darker and bluer
void nightPass(Ctx& k) {
  const float dusk = k.era < 9 ? std::max(0.f, 1.f - std::abs(k.night - 0.45f) * 3.f) : 0.f;   // peaks as the sun gets low
  if (k.night < 0.04f && dusk < 0.04f) return;
  const float a = (k.era >= 9 ? 0.34f : 0.55f) * k.night;
  const int tr = 8, tg = 14, tb = 40;
  const float wa = 0.20f * dusk;                                                                // warm orange wash at sunset / sunrise
  for (int j = 0; j < k.h; j++) {
    const int y = k.y0 + j; if (y < 0 || y >= k.c.h()) continue;
    for (int i = 0; i < k.w; i++) {
      const int x = k.x0 + i; if (x < 0 || x >= k.c.w()) continue;
      uint16_t p = k.c.get(x, y);
      if (p == skyAt(k, x, j)) continue;
      int r, g, b; unpack(p, r, g, b);
      int mx = std::max(r, std::max(g, b)), mn = std::min(r, std::min(g, b));
      if (mx >= 205 && mx - mn >= 105) continue;                                  // lit windows, flames, neon stay bright
      r = static_cast<int>(r + (tr - r) * a + (255 - r) * wa); g = static_cast<int>(g + (tg - g) * a + (150 - g) * wa); b = static_cast<int>(b + (tb - b) * a + (70 - b) * wa);
      k.c.pixel(x, y, rgb(r, g, b));
    }
  }
  if (k.night < 0.04f) return;
  for (int i = 0; i < k.ng; i++) glow(k, k.gl[i].x, k.gl[i].y, k.gl[i].r, k.gl[i].c, k.gl[i].s);
}

// ---- sky: gradient first (so hills and buildings can cover it), then the sun, moon, stars and flyers where nothing covers them
void skyBase(Ctx& k) {
  const Theme& th = kTheme[k.era];
  uint16_t dayTop = pack(th.skyDay), nightTop = pack(th.skyNight);
  uint16_t top = blend(nightTop, dayTop, 1.f - k.night);
  uint16_t bot = blend(top, rgb(255, 214, 160), 0.22f * (1.f - k.night));
  if (k.era >= 9) bot = blend(top, rgb(120, 90, 200), 0.3f);
  // low sun / moon tint toward the horizon at dusk and dawn
  float dusk = 1.f - std::abs(k.night - 0.5f) * 2.f;
  if (k.era < 9 && dusk > 0.f) bot = blend(bot, rgb(250, 130, 80), 0.35f * dusk);
  k.skyTop = top; k.skyBot = bot;
  unpack(top, k.sk1[0], k.sk1[1], k.sk1[2]); unpack(bot, k.sk2[0], k.sk2[1], k.sk2[2]);
  for (int j = 0; j < k.h; j++) for (int i = 0; i < k.w; i++) k.c.pixel(k.x0 + i, k.y0 + j, skyAt(k, k.x0 + i, j));
  k.sky = blend(top, bot, 0.5f);
}
void skyBodies(Ctx& k) {
  auto spx = [&](int x, int y, uint16_t col) {                                     // only on bare sky: hills and buildings stay in front
    if (x < k.x0 || x >= k.x0 + k.w || y < k.y0 || y >= k.y0 + k.h || x >= k.c.w() || y >= k.c.h()) return;
    if (k.c.get(x, y) == skyAt(k, x, y - k.y0)) k.c.pixel(x, y, col);
  };
  auto sdisc = [&](int cx, int cy, int r, uint16_t col) { for (int j = -r; j <= r; j++) for (int i = -r; i <= r; i++) if (i * i + j * j <= r * r + r / 2) spx(cx + i, cy + j, col); };
  float stars = std::max(k.night, k.era >= 9 ? 0.9f : 0.f);
  if (stars > 0.25f)
    for (int i = 0; i < 34; i++) {
      uint32_t hh = hsh(i * 977 + k.seed);
      int sx = k.x0 + static_cast<int>(hh % k.w), sy = k.y0 + static_cast<int>((hh >> 8) % std::max(1, k.h - 14));
      if (((k.t / 500 + i) % 7) != 0) spx(sx, sy, (i % 5 == 0) ? rgb(255, 244, 200) : rgb(220, 224, 255));
    }
  float day = std::fmod(k.ft / 90.f, 1.f), ang = day * 6.2831853f;
  int sxp = k.x0 + static_cast<int>((0.5f + 0.42f * std::sin(ang)) * k.w), syp = k.gy - 6 - static_cast<int>((std::cos(ang) * 0.5f + 0.5f) * (k.gy - k.y0 - 14));
  if (k.night < 0.6f && k.era < 9) {
    for (int r = 6; r >= 4; r--)                                                    // soft halo around the sun
      for (int j = -r; j <= r; j++) for (int i = -r; i <= r; i++)
        if (i * i + j * j <= r * r) { int x = sxp + i, y = syp + j; if (x >= k.x0 && x < k.x0 + k.w && y >= k.y0 && y < k.y0 + k.h && k.c.get(x, y) == skyAt(k, x, y - k.y0)) blendPx(k, x, y, rgb(255, 236, 170), 0.10f); }
    sdisc(sxp, syp, 3, rgb(255, 242, 170));
  } else if (k.era < 9) {
    int mx = k.fx(0.82f), my = k.y0 + 9;
    sdisc(mx, my, 3, rgb(236, 236, 224)); spx(mx - 1, my - 1, rgb(206, 206, 196)); spx(mx + 1, my + 1, rgb(206, 206, 196));
  } else if (k.era == 9) {
    int px0 = k.fx(0.86f), py0 = k.y0 + 9;
    sdisc(px0, py0, 4, rgb(200, 150, 120)); spx(px0 - 1, py0 - 1, rgb(226, 180, 150)); spx(px0 + 1, py0 + 1, rgb(160, 110, 90));
    sdisc(k.fx(0.2f), k.y0 + 6, 1, rgb(220, 220, 230));                              // a second moon
  }
  if (k.era <= 5) {                                                                // birds
    for (int b = 0; b < 2; b++) {
      int bx = k.x0 + static_cast<int>(std::fmod(k.ft * (12.f + b * 5) + k.seed % 50 + b * 90, static_cast<float>(k.w + 20))) - 10, by = k.y0 + 6 + b * 5 + static_cast<int>(std::sin(k.ft * 2 + b) * 2);
      bool up = (k.t / 180 + b) % 2; uint16_t bc = rgb(40, 40, 50);
      spx(bx, by + (up ? 0 : 1), bc); spx(bx + 1, by + 1, bc); spx(bx + 2, by + (up ? 0 : 1), bc);
    }
  } else if (k.era == 7 || k.era == 8) {
    int bx = k.w - static_cast<int>(std::fmod(k.ft * 20.f, static_cast<float>(k.w + 40))) + k.x0, by = k.y0 + 6;
    for (int i = 0; i < 5; i++) spx(bx + i, by, rgb(230, 230, 240));
    spx(bx + 1, by - 1, rgb(230, 230, 240));
    for (int i = 1; i < 14; i++) spx(bx + 5 + i, by, blend(k.sky, rgb(255, 255, 255), 0.5f - i * 0.035f));
  } else if (k.era >= 9) {
    int sx = k.x0 + static_cast<int>(std::fmod(k.ft * 9.f + 40, static_cast<float>(k.w))), sy = k.y0 + 4 + (sx - k.x0) / 8;
    spx(sx, sy, rgb(255, 255, 255)); spx(sx - 1, sy - 1, rgb(190, 200, 230)); spx(sx - 2, sy - 1, rgb(120, 130, 170));
  }
}

void props(Ctx& k) {
  const int gy = k.gy, H = gy - k.y0;
  const uint16_t earth = pack(kTheme[k.era].ground);
  switch (k.era) {
    case 0: {  // Stone Age: hide tents, campfire, drying rack, mammoth, pines
      critter(k, 4, 0.74f, 14, 0.12f, 3);
      for (auto t : {std::make_pair(0.17f, 11), std::make_pair(0.64f, 12), std::make_pair(0.38f, 7)}) {
        int cx = k.fx(t.first), hw = t.second, th = std::min(H / 2 + 3, hw + 8);
        bool far = hw < 9;
        uint16_t hide = far ? blend(rgb(168, 120, 78), k.sky, 0.25f) : rgb(168, 120, 78);
        for (int j = 0; j < th; j++) { int w2 = hw * (j + 1) / th; k.rect(cx - w2, gy - th + j, w2 + 1, 1, hide); k.rect(cx + 1, gy - th + j, w2, 1, shade(hide, 0.74f)); }
        for (int j = 3; j < th; j += 4) k.rect(cx - hw * (j + 1) / th, gy - th + j, 2 * hw * (j + 1) / th + 1, 1, shade(hide, 0.86f));      // stitched seams
        k.tri(cx, gy, std::max(2, hw / 4), std::max(4, th / 2), rgb(34, 24, 18));                                                     // doorway
        for (int p : {-1, 1}) k.line(cx + p, gy - th, cx + p * 3, gy - th - 5, rgb(120, 90, 60));                                      // crossed poles
        if (!far && k.lit()) k.rect(cx - 1, gy - 4, 2, 3, rgb(255, 190, 90));
      }
      int fx = k.fx(0.42f);
      for (int i : {-4, -2, 0, 2, 4}) k.disc(fx + i, gy - 1 + (i == 0), 1, rgb(104 + (i & 1) * 14, 100, 96));                         // ring of stones
      k.line(fx - 3, gy - 2, fx + 3, gy - 3, rgb(96, 64, 40)); k.line(fx - 3, gy - 3, fx + 3, gy - 2, rgb(80, 54, 34));
      flame(k, fx, gy - 1, 5); smoke(k, fx, gy - 9, 18, rgb(160, 160, 160), 3);
      int rk = k.fx(0.53f);                                                                                                         // drying rack with hides and fish
      k.line(rk, gy, rk - 1, gy - 9, rgb(110, 80, 52)); k.line(rk + 12, gy, rk + 13, gy - 9, rgb(110, 80, 52)); k.line(rk - 2, gy - 9, rk + 14, gy - 9, rgb(120, 90, 60));
      k.rect(rk + 1, gy - 8, 4, 6, rgb(150, 100, 70)); k.rect(rk + 7, gy - 8, 2, 4, rgb(150, 150, 160)); k.px(rk + 7, gy - 4, rgb(200, 200, 210)); k.rect(rk + 10, gy - 8, 2, 3, rgb(150, 150, 160));
      int bx = k.fx(0.9f);                                                                                                          // rocky outcrop with a cave
      k.disc(bx, gy - 3, 9, rgb(122, 118, 114)); k.disc(bx - 6, gy - 2, 6, rgb(104, 100, 98)); k.disc(bx + 6, gy - 1, 5, rgb(132, 126, 120));
      k.rect(bx - 9, gy, 20, 1, earth); k.disc(bx - 1, gy - 2, 3, rgb(26, 20, 18)); k.rect(bx - 4, gy - 2, 7, 3, rgb(26, 20, 18));
      k.px(bx - 5, gy - 9, lighten(rgb(122, 118, 114), 0.3f)); k.px(bx - 3, gy - 10, lighten(rgb(122, 118, 114), 0.3f));
      tree(k, k.fx(0.03f), gy, H / 2 + 8, 1); tree(k, k.fx(0.08f), gy, H / 2 + 2, 0); tree(k, k.fx(0.97f), gy, H / 2 + 8, 1);
      bush(k, k.fx(0.29f), gy, 4);
      break;
    }
    case 1: {  // Bronze Age: mud-brick town, ziggurat, palms, well, fields
      critter(k, 6, 0.4f, 16, 0.14f, 4);
      int zx = k.fx(0.5f), zw = 40, zh = std::min(H - 8, 34);
      for (int i = 0; i < 4; i++) block(k, zx - (zw - i * 9) / 2, gy - (i + 1) * zh / 4, zw - i * 9, zh / 4 + (i == 0 ? 0 : 1), blend(rgb(210, 172, 120), rgb(180, 140, 96), i * 0.18f));
      for (int j = 0; j < zh; j++) k.px(zx + 1 + j / 5, gy - j - 1, rgb(232, 204, 150));                                              // stair
      k.rect(zx - 3, gy - zh - 4, 6, 4, rgb(70, 110, 170)); k.rect(zx - 3, gy - zh - 5, 6, 1, rgb(230, 200, 90)); k.rect(zx - 1, gy - zh - 2, 2, 2, rgb(20, 20, 30));
      for (float f : {0.12f, 0.8f}) {
        int cx = k.fx(f), bw = 22, bh = H / 2;
        block(k, cx - bw / 2, gy - bh, bw, bh, rgb(206, 160, 108));
        k.rect(cx - bw / 2 - 1, gy - bh - 2, bw + 2, 2, rgb(170, 128, 84));
        for (int i = 0; i < 4; i++) k.rect(cx - bw / 2 + 2 + i * 5, gy - bh - 3, 3, 1, rgb(170, 128, 84));                              // parapet
        doorway(k, cx - 4, gy, 5, 9, rgb(60, 40, 28), true); win(k, cx + 5, gy - bh + 4, 3, 3, rgb(120, 86, 56));
        k.line(cx + bw / 2 - 4, gy, cx + bw / 2 - 4, gy - bh - 6, rgb(120, 86, 54)); k.line(cx + bw / 2 - 2, gy - 2, cx + bw / 2 - 2, gy - bh - 4, rgb(120, 86, 54));  // ladder
        k.rect(cx - 8, gy - bh + 1, 6, 5, rgb(236, 120, 90)); k.rect(cx - 8, gy - bh + 4, 6, 2, rgb(70, 110, 170));                    // hanging cloth
      }
      int wx = k.fx(0.31f);                                                                                                         // well
      k.rect(wx - 4, gy - 5, 8, 5, rgb(150, 150, 150)); k.rect(wx - 4, gy - 5, 8, 1, rgb(190, 190, 190)); k.rect(wx - 4, gy - 9, 1, 4, rgb(110, 80, 52)); k.rect(wx + 3, gy - 9, 1, 4, rgb(110, 80, 52));
      k.rect(wx - 5, gy - 10, 10, 1, rgb(130, 96, 62)); k.px(wx, gy - 8, rgb(110, 80, 52)); k.rect(wx - 1, gy - 7, 2, 2, rgb(140, 100, 70));
      palm(k, k.fx(0.02f), gy, H / 2 + 8); palm(k, k.fx(0.62f), gy, H / 2 + 2); palm(k, k.fx(0.97f), gy, H / 2 + 6);
      for (int i = 0; i < 6; i++) { int rx = k.fx(0.66f) + i * 5; k.rect(rx, gy - 3, 2, 3, rgb(90 + i * 8, 160, 70)); k.px(rx + 1, gy - 4, rgb(140, 190, 80)); }
      flame(k, k.fx(0.24f), gy, 3);
      break;
    }
    case 2: {  // Iron Age: longhouse, round huts, palisade with watchtower, forge, pen
      critter(k, 0, 0.5f, 10, 0.2f, 1); critter(k, 0, 0.58f, 8, 0.17f, 2); critter(k, 3, 0.3f, 6, 0.4f, 5);
      for (int i = 0; i < 24; i++) { int px = k.x0 + 2 + i * (k.w / 24); int ph = H / 3 + static_cast<int>(hsh(i + k.seed) % 3); k.rect(px, gy - ph, 2, ph, rgb(120, 86, 54)); k.rect(px + 1, gy - ph, 1, ph, rgb(92, 64, 40)); k.px(px, gy - ph - 1, rgb(140, 100, 66)); }
      int tx = k.fx(0.92f);                                                                                                         // watchtower
      k.rect(tx - 4, gy - H + 10, 2, H - 10, rgb(110, 80, 52)); k.rect(tx + 3, gy - H + 10, 2, H - 10, rgb(110, 80, 52));
      block(k, tx - 6, gy - H + 4, 13, 7, rgb(150, 110, 70)); roof(k, tx, gy - H + 4, 8, 6, rgb(176, 150, 80), true); k.rect(tx - 2, gy - H + 6, 4, 3, rgb(30, 22, 16));
      int lx = k.fx(0.2f), lw = 36;                                                                                                 // longhouse
      block(k, lx - lw / 2, gy - 12, lw, 12, rgb(176, 146, 104)); roof(k, lx, gy - 12, lw / 2 + 2, H / 2 - 6, rgb(190, 160, 70), true);
      for (int i = 0; i < 4; i++) k.rect(lx - lw / 2 + 3 + i * 9, gy - 12, 1, 12, rgb(120, 90, 60));
      doorway(k, lx, gy, 6, 9, rgb(48, 32, 22), false); smoke(k, lx + 8, gy - 12 - (H / 2 - 6) + 2, 16, rgb(150, 150, 150), 3);
      int hx = k.fx(0.56f);                                                                                                         // round hut
      k.disc(hx, gy - 5, 8, rgb(170, 140, 100)); k.rect(hx - 8, gy - 5, 17, 5, rgb(170, 140, 100)); k.rect(hx + 3, gy - 12, 6, 12, rgb(140, 114, 80));
      roof(k, hx, gy - 11, 11, 9, rgb(196, 166, 78), true); doorway(k, hx - 2, gy, 4, 7, rgb(48, 32, 22), true);
      int fx = k.fx(0.77f);                                                                                                         // forge
      block(k, fx - 7, gy - 9, 14, 9, rgb(110, 108, 112)); k.rect(fx - 3, gy - 6, 6, 4, rgb(40, 30, 28)); flame(k, fx, gy - 4, 3);
      k.rect(fx + 8, gy - 4, 5, 2, rgb(70, 70, 76)); k.rect(fx + 9, gy - 2, 3, 2, rgb(70, 70, 76)); k.px(fx + 10, gy - 5, rgb(255, 160, 60));       // anvil
      k.rect(fx - 4, gy - 14, 3, 5, rgb(88, 76, 70)); smoke(k, fx - 3, gy - 14, 20, rgb(120, 120, 120), 4);
      tree(k, k.fx(0.4f), gy, H / 2 + 4, 0); bush(k, k.fx(0.67f), gy, 4); bush(k, k.fx(0.08f), gy, 3);
      break;
    }
    case 3: {  // Classical: temple, aqueduct, statue, cypresses, olive groves, sailing boat
      critter(k, 0, 0.82f, 8, 0.18f, 6);
      int cx = k.fx(0.28f), tw = 50, th = H - 16;
      for (int i = 0; i < 3; i++) k.rect(cx - tw / 2 - 3 + i, gy - 1 - i * 2, tw + 6 - 2 * i, 2, i == 2 ? rgb(244, 240, 228) : rgb(228, 222, 208));          // steps
      for (int i = 0; i < 6; i++) { int px = cx - tw / 2 + 2 + i * 9; k.rect(px, gy - 6 - th, 3, th, rgb(244, 240, 228)); k.rect(px + 2, gy - 6 - th, 1, th, rgb(206, 200, 184)); k.rect(px - 1, gy - 7, 5, 1, rgb(226, 220, 204)); k.rect(px - 1, gy - 6 - th, 5, 1, rgb(226, 220, 204)); }
      k.rect(cx - tw / 2 - 1, gy - 9 - th, tw + 2, 3, rgb(230, 224, 208)); k.rect(cx - tw / 2 - 1, gy - 9 - th, tw + 2, 1, rgb(250, 246, 236));
      for (int i = 0; i < 9; i++) k.rect(cx - tw / 2 + 2 + i * 5, gy - 8 - th, 2, 1, rgb(170, 160, 140));                                       // frieze
      k.tri(cx, gy - 9 - th, tw / 2, 9, rgb(240, 234, 218)); k.tri(cx, gy - 9 - th, tw / 2 - 5, 5, rgb(196, 170, 140));
      for (int i : {-6, 0, 6}) k.rect(cx + i, gy - 13 - th, 2, 3, rgb(236, 230, 214));                                                        // sculpture
      int ax = k.fx(0.6f);                                                                                                          // aqueduct with arches
      int ah = H / 2 + 4;
      for (int i = 0; i < 5; i++) {
        int bx = ax + i * 15; block(k, bx, gy - ah, 15, ah, rgb(208, 184, 150));
        k.rect(bx + 3, gy - ah + 4, 9, ah - 4, rgb(76, 70, 62)); k.disc(bx + 7, gy - ah + 5, 4, rgb(76, 70, 62)); k.rect(bx + 3, gy - 1, 9, 1, rgb(96, 88, 78));
        for (int q : {4, 9}) k.px(bx + q, gy - ah + 2, rgb(130, 112, 90));
      }
      k.rect(ax, gy - ah - 3, 75, 3, rgb(170, 220, 240)); k.rect(ax, gy - ah - 4, 75, 1, rgb(200, 176, 142));
      for (int i = 0; i < 6; i++) k.px(ax + ((k.t / 100 + i * 12) % 75), gy - ah - 3, rgb(240, 250, 255));                                   // water flowing
      int sx = k.fx(0.47f);                                                                                                         // statue
      k.rect(sx - 3, gy - 6, 6, 6, rgb(226, 220, 206)); k.rect(sx - 1, gy - 14, 3, 8, rgb(244, 240, 230)); k.disc(sx, gy - 15, 2, rgb(244, 240, 230)); k.rect(sx - 4, gy - 12, 1, 4, rgb(236, 232, 220));
      tree(k, k.fx(0.02f), gy, H / 2 + 8, 2); tree(k, k.fx(0.07f), gy, H / 2 + 4, 2); tree(k, k.fx(0.96f), gy, H / 2 + 8, 2); tree(k, k.fx(0.4f), gy, H / 3 + 6, 0);
      sailboat(k, lakeX(k) + 22, gy - 3);
      break;
    }
    case 4: {  // Medieval: castle, timber cottages, market stall, banners, sheep
      critter(k, 0, 0.88f, 8, 0.15f, 7); critter(k, 0, 0.93f, 5, 0.19f, 8); critter(k, 1, 0.5f, 18, 0.3f, 3);
      int cx = k.fx(0.3f); uint16_t st = rgb(156, 156, 166), dk = rgb(112, 112, 124);
      int kh = H / 2 + 2;
      block(k, cx - 20, gy - kh, 40, kh, st); bricks(k, cx - 20, gy - kh, 40, kh, shade(st, 0.8f)); crenels(k, cx - 20, gy - kh, 40, st);
      for (int s : {-1, 1}) {
        int tx = cx + s * 22;
        block(k, tx - 6, gy - H + 3, 12, H - 3, dk); bricks(k, tx - 6, gy - H + 3, 12, H - 3, shade(dk, 0.75f)); crenels(k, tx - 6, gy - H + 3, 12, dk);
        k.tri(tx, gy - H + 1, 7, 7, rgb(150, 50, 50)); k.rect(tx - 1, gy - H + 9, 2, 5, rgb(20, 20, 30)); k.rect(tx - 1, gy - H + 20, 2, 5, rgb(20, 20, 30));
        k.line(tx, gy - H - 6, tx, gy - H - 1, rgb(90, 90, 90));
        for (int i = 0; i < 6; i++) k.rect(tx + 1 + i, gy - H - 6 + static_cast<int>(std::sin(k.ft * 6 + i * 0.8f + s) * 1.3f), 1, 3, s > 0 ? rgb(50, 90, 200) : rgb(200, 40, 40));
      }
      doorway(k, cx, gy, 9, 12, rgb(46, 30, 22), true);
      for (int i = -3; i <= 3; i += 2) k.rect(cx + i, gy - 11, 1, 10, rgb(90, 90, 96));                                                  // portcullis
      k.rect(cx - 4, gy - 4, 9, 4, rgb(60, 80, 130)); k.rect(cx - 4, gy - 3, 9, 1, rgb(86, 104, 150));                                   // moat water
      for (int i : {-12, 12}) k.rect(cx + i, gy - kh + 5, 1, 4, rgb(20, 20, 30));
      house(k, k.fx(0.62f), gy, 20, 11, rgb(236, 226, 200), rgb(140, 70, 50), 9, false, true, 1);
      for (int i : {-8, -2, 4, 8}) k.rect(k.fx(0.62f) + i, gy - 11, 1, 11, rgb(96, 64, 40));                                              // timber frame
      k.rect(k.fx(0.62f) - 10, gy - 6, 20, 1, rgb(96, 64, 40));
      int mx = k.fx(0.8f);                                                                                                          // market stall with striped awning
      k.rect(mx - 8, gy - 8, 1, 8, rgb(100, 70, 46)); k.rect(mx + 8, gy - 8, 1, 8, rgb(100, 70, 46));
      for (int i = 0; i < 9; i++) k.rect(mx - 8 + i * 2, gy - 10, 2, 3, i % 2 ? rgb(240, 236, 224) : rgb(200, 50, 50));
      k.rect(mx - 8, gy - 4, 17, 2, rgb(130, 96, 62)); for (int i = 0; i < 4; i++) k.disc(mx - 5 + i * 4, gy - 5, 1, i % 2 ? rgb(220, 60, 50) : rgb(240, 190, 60));
      k.rect(k.fx(0.95f) - 2, gy - 6, 5, 6, rgb(126, 90, 56)); k.rect(k.fx(0.95f) - 2, gy - 4, 5, 1, rgb(80, 60, 40));                      // barrel
      tree(k, k.fx(0.01f), gy, H / 2 + 8, 1); tree(k, k.fx(0.46f), gy, H / 2 + 2, 0);
      sailboat(k, lakeX(k) + 20, gy - 3);
      break;
    }
    case 5: {  // Renaissance: windmill, domed cathedral, tall townhouses, bridge, fountain, ships
      critter(k, 2, 0.42f, 12, 0.1f, 2);
      int mx = k.fx(0.18f);
      for (int j = 0; j < H - 12; j++) { int hw = 9 - j * 4 / (H - 12); k.rect(mx - hw, gy - j - 1, hw + 1, 1, rgb(222, 204, 168)); k.rect(mx + 1, gy - j - 1, hw, 1, rgb(176, 160, 130)); }
      k.rect(mx - 2, gy - 8, 4, 8, rgb(80, 56, 40)); win(k, mx - 1, gy - 20, 2, 3, rgb(110, 90, 64));
      int hubY = gy - H + 10; k.tri(mx, hubY, 6, 5, rgb(120, 90, 66));
      for (int b = 0; b < 4; b++) {
        float a = k.ft * 0.8f + b * 1.5708f; int ex = mx + static_cast<int>(std::cos(a) * 15), ey = hubY + static_cast<int>(std::sin(a) * 15);
        k.line(mx, hubY, ex, ey, rgb(120, 90, 60));
        float nx = -std::sin(a), ny = std::cos(a);
        for (int s = 4; s < 14; s += 3) { int bx = mx + static_cast<int>(std::cos(a) * s), by = hubY + static_cast<int>(std::sin(a) * s); k.line(bx, by, bx + static_cast<int>(nx * 3), by + static_cast<int>(ny * 3), rgb(236, 230, 214)); }
      }
      k.disc(mx, hubY, 1, rgb(70, 50, 36));
      int cx = k.fx(0.58f), cw = 40, ch = H / 2 + 2;                                                                                 // cathedral
      block(k, cx - cw / 2, gy - ch, cw, ch, rgb(228, 208, 176));
      for (int i = 0; i < 4; i++) { int px = cx - cw / 2 + 4 + i * 10; k.rect(px, gy - ch + 3, 2, ch - 3, rgb(246, 232, 204)); }
      k.rect(cx - cw / 2, gy - ch, cw, 2, rgb(196, 170, 130));
      k.rect(cx - 8, gy - ch - 5, 16, 5, rgb(224, 204, 172)); k.disc(cx, gy - ch - 3, 10, rgb(110, 154, 150)); k.disc(cx - 3, gy - ch - 6, 4, rgb(146, 190, 184));
      k.rect(cx - 10, gy - ch - 3, 20, 3, rgb(224, 204, 172)); k.rect(cx - 1, gy - ch - 17, 2, 6, rgb(240, 214, 100)); k.rect(cx - 2, gy - ch - 15, 4, 1, rgb(240, 214, 100));
      for (int i : {-8, 0, 8}) win(k, cx + i - 1, gy - ch + 5, 3, 5, rgb(120, 96, 68));
      doorway(k, cx, gy, 8, 10, rgb(70, 48, 34), true);
      for (int s : {-1, 1}) { int tx = cx + s * 22; block(k, tx - 3, gy - ch - 8, 6, ch + 8, rgb(218, 198, 166)); k.tri(tx, gy - ch - 8, 4, 6, rgb(110, 154, 150)); }
      house(k, k.fx(0.88f), gy, 16, H / 2 + 6, rgb(226, 160, 120), rgb(150, 66, 50), 8, false, true, 3);
      house(k, k.fx(0.05f) + 14, gy, 14, H / 2 - 2, rgb(206, 190, 150), rgb(96, 110, 150), 7, false, true, 4);
      int fx = k.fx(0.4f);                                                                                                          // fountain
      k.rect(fx - 6, gy - 2, 13, 2, rgb(150, 150, 156)); k.rect(fx - 5, gy - 3, 11, 1, rgb(110, 160, 210)); k.rect(fx - 1, gy - 7, 3, 4, rgb(190, 190, 196));
      for (int i = 0; i < 5; i++) { float ph = std::fmod(k.ft * 1.4f + i * 0.2f, 1.f); k.px(fx + static_cast<int>((i - 2) * ph * 2), gy - 8 - static_cast<int>(std::sin(ph * 3.14f) * 4) + static_cast<int>(ph * 3), rgb(170, 220, 255)); }
      sailboat(k, lakeX(k) + 12, gy - 3); sailboat(k, lakeX(k) + 32, gy - 3);
      tree(k, k.fx(0.97f), gy, H / 2 + 2, 0); tree(k, k.fx(0.5f), gy, H / 2 - 4, 2);
      break;
    }
    case 6: {  // Industrial: factory, row houses, gasometer, water tower, gas lamps, train
      int cx = k.fx(0.3f); uint16_t br = rgb(160, 90, 70);
      int fh = H / 2 + 2;
      block(k, cx - 32, gy - fh, 64, fh, br); bricks(k, cx - 32, gy - fh, 64, fh, shade(br, 0.8f), 4);
      for (int i = 0; i < 4; i++) { int sx = cx - 30 + i * 16; for (int j = 0; j < 7; j++) k.rect(sx, gy - fh - 7 + j, 1 + j * 2 / 1, 1, shade(br, 0.85f)); k.rect(sx + 11, gy - fh - 7, 1, 7, shade(br, 0.7f)); k.rect(sx, gy - fh - 1, 14, 1, shade(br, 0.7f)); }   // sawtooth roof
      windows(k, cx - 32, gy - fh, 64, fh, 6, 6);
      doorway(k, cx, gy, 8, 10, rgb(50, 36, 30), true);
      for (int s : {-1, 1}) { int tx = cx + s * 24; block(k, tx - 3, gy - H + 4, 6, H - 4 - fh + 2, rgb(116, 66, 54)); k.rect(tx - 3, gy - H + 4, 6, 2, rgb(60, 40, 36)); smoke(k, tx, gy - H + 4, 24, rgb(76, 76, 82), 6); }
      int gx = k.fx(0.68f);                                                                                                         // gasometer
      k.rect(gx - 11, gy - H / 2 - 2, 22, H / 2 + 2, rgb(86, 92, 98)); for (int i = 0; i < 22; i += 4) k.rect(gx - 11 + i, gy - H / 2 - 2, 1, H / 2 + 2, rgb(70, 76, 82));
      k.rect(gx - 11, gy - H / 2 - 2, 22, 2, rgb(120, 126, 132)); k.rect(gx - 11, gy - H / 4, 22, 1, rgb(60, 64, 70));
      for (int i = 0; i < 3; i++) { int hx = k.fx(0.84f) + i * 13; uint16_t wall = i == 1 ? rgb(130, 108, 90) : rgb(150, 90, 70);       // terraced houses
        block(k, hx - 6, gy - 14 - (i % 2) * 2, 13, 14 + (i % 2) * 2, wall); roof(k, hx, gy - 14 - (i % 2) * 2, 7, 5, rgb(70, 76, 90), false);
        win(k, hx - 4, gy - 11, 3, 3, rgb(60, 50, 44), i); win(k, hx + 2, gy - 11, 3, 3, rgb(60, 50, 44), i + 5); doorway(k, hx, gy, 3, 5, rgb(40, 30, 24), false);
        k.rect(hx + 3, gy - 20 - (i % 2) * 2, 2, 4, rgb(90, 60, 50)); smoke(k, hx + 4, gy - 20 - (i % 2) * 2, 12, rgb(100, 100, 106), 2); }
      int wt = k.fx(0.5f) + 8;                                                                                                      // water tower
      k.rect(wt - 6, gy - H / 2 - 8, 13, 8, rgb(130, 90, 60)); k.tri(wt, gy - H / 2 - 8, 7, 4, rgb(90, 60, 44));
      for (int s : {-5, 4}) { k.line(wt + s, gy - H / 2, wt + s + (s < 0 ? -1 : 1), gy, rgb(70, 66, 64)); }
      k.line(wt - 5, gy - 6, wt + 5, gy - H / 2 + 2, rgb(70, 66, 64));
      for (float f : {0.14f, 0.5f, 0.96f}) { int lx = k.fx(f); k.rect(lx, gy - 14, 1, 14, rgb(40, 40, 46)); k.rect(lx - 1, gy - 17, 3, 3, k.lit() ? rgb(255, 230, 140) : rgb(150, 156, 150)); light(k, lx, gy - 15, 12, rgb(255, 210, 120), 0.7f); }
      int ty = gy - 1; k.rect(k.x0, ty, k.w, 1, rgb(60, 56, 52)); for (int i = 0; i < k.w; i += 6) k.px(k.x0 + i, ty + 1, rgb(80, 60, 44));
      int span = k.w + 70, tx = k.x0 + static_cast<int>(std::fmod(k.ft * 22.f, static_cast<float>(span))) - 56;
      k.rect(tx, ty - 7, 14, 7, rgb(40, 40, 46)); k.rect(tx + 9, ty - 11, 4, 4, rgb(40, 40, 46)); k.rect(tx + 1, ty - 8, 8, 1, rgb(190, 60, 50)); k.disc(tx + 3, ty, 1, rgb(110, 110, 116)); k.disc(tx + 10, ty, 1, rgb(110, 110, 116));
      smoke(k, tx + 11, ty - 12, 12, rgb(200, 200, 200), 3); if (k.lit()) light(k, tx + 15, ty - 4, 10, rgb(255, 240, 180), 0.8f);
      for (int i = 1; i <= 2; i++) { k.rect(tx - i * 16, ty - 6, 14, 6, i == 1 ? rgb(150, 100, 50) : rgb(90, 110, 140)); k.rect(tx - i * 16, ty - 6, 14, 1, shade(i == 1 ? rgb(150, 100, 50) : rgb(90, 110, 140), 0.7f)); k.disc(tx - i * 16 + 3, ty, 1, rgb(110, 110, 116)); k.disc(tx - i * 16 + 10, ty, 1, rgb(110, 110, 116)); }
      break;
    }
    case 7: {  // Modern: skyscrapers, crane, road traffic, traffic light, lamps, trees
      struct B { float f; int w; float hf; RGB c; } bs[] = {{0.07f, 20, 0.6f, {128, 138, 156}}, {0.26f, 24, 0.97f, {100, 116, 144}}, {0.46f, 18, 0.68f, {146, 150, 164}}, {0.66f, 26, 0.86f, {108, 124, 150}}, {0.88f, 18, 0.52f, {132, 138, 154}}};
      for (auto& b : bs) {
        int bh = static_cast<int>((H - 3) * b.hf), bx = k.fx(b.f) - b.w / 2; uint16_t c = pack(b.c);
        block(k, bx, gy - bh, b.w, bh, c); windows(k, bx, gy - bh, b.w, bh, 4, 4);
        if (bh > H * 0.8f) { k.rect(bx + 3, gy - bh - 3, b.w - 6, 3, shade(c, 0.9f)); k.rect(bx + b.w / 2, gy - bh - 8, 1, 5, rgb(180, 180, 190)); if ((k.t / 700 + bx) % 2) k.px(bx + b.w / 2, gy - bh - 9, rgb(255, 60, 60)); }
        k.rect(bx + 1, gy - 4, b.w - 2, 4, shade(c, 0.6f)); doorway(k, bx + b.w / 2, gy, 4, 4, rgb(190, 220, 240), false);
      }
      int cr = k.fx(0.18f) + 18, crh = static_cast<int>((H - 3) * 0.6f) + 14;                                                        // tower crane
      k.rect(cr, gy - crh, 2, crh - 40 > 0 ? 40 : crh, rgb(236, 190, 50)); k.rect(cr, gy - crh, 2, 10, rgb(236, 190, 50));
      k.rect(cr - 10, gy - crh, 30, 2, rgb(236, 190, 50)); k.rect(cr + 14, gy - crh + 2, 4, 3, rgb(90, 90, 96));
      int hook = 6 + static_cast<int>((std::sin(k.ft * 0.8f) * 0.5f + 0.5f) * 10); k.line(cr - 6, gy - crh + 2, cr - 6, gy - crh + 2 + hook, rgb(60, 60, 66)); k.rect(cr - 8, gy - crh + 2 + hook, 5, 3, rgb(210, 90, 60));
      k.rect(k.x0, gy - 2, k.w, 2, rgb(70, 72, 78));
      for (int lane = 0; lane < 2; lane++) {
        int span = k.w + 40, cxp = lane ? k.x0 + k.w - static_cast<int>(std::fmod(k.ft * 24.f + 60, static_cast<float>(span))) + 10 : k.x0 + static_cast<int>(std::fmod(k.ft * 28.f, static_cast<float>(span))) - 15;
        uint16_t bodyc = lane ? rgb(60, 120, 220) : rgb(220, 60, 50);
        k.rect(cxp, gy - 5, 11, 3, bodyc); k.rect(cxp + 2, gy - 7, 6, 2, rgb(180, 220, 250)); k.rect(cxp, gy - 3, 11, 1, shade(bodyc, 0.7f)); k.px(cxp + 2, gy - 2, rgb(20, 20, 24)); k.px(cxp + 8, gy - 2, rgb(20, 20, 24));
        if (k.lit()) { k.rect(lane ? cxp - 1 : cxp + 11, gy - 4, 2, 1, rgb(255, 240, 160)); light(k, lane ? cxp - 3 : cxp + 13, gy - 4, 8, rgb(255, 240, 180), 0.6f); }
      }
      int bus = k.x0 + static_cast<int>(std::fmod(k.ft * 17.f + 140, static_cast<float>(k.w + 50))) - 30;                              // bus
      k.rect(bus, gy - 8, 22, 6, rgb(236, 190, 50)); for (int i = 0; i < 5; i++) k.rect(bus + 2 + i * 4, gy - 7, 3, 2, rgb(180, 220, 250)); k.rect(bus, gy - 3, 22, 1, rgb(150, 120, 30)); k.px(bus + 4, gy - 2, rgb(20, 20, 24)); k.px(bus + 17, gy - 2, rgb(20, 20, 24));
      int tl = k.fx(0.37f); k.rect(tl, gy - 14, 1, 14, rgb(50, 50, 56)); k.rect(tl - 1, gy - 18, 3, 5, rgb(30, 30, 34));
      int phase = (k.t / 2500) % 3; k.px(tl, gy - 17, phase == 0 ? rgb(255, 60, 50) : rgb(70, 40, 40)); k.px(tl, gy - 16, phase == 1 ? rgb(255, 210, 60) : rgb(70, 64, 40)); k.px(tl, gy - 15, phase == 2 ? rgb(70, 230, 100) : rgb(40, 70, 46));
      for (float f : {0.17f, 0.56f, 0.78f, 0.95f}) { int lx = k.fx(f); k.rect(lx, gy - 13, 1, 13, rgb(60, 62, 68)); k.rect(lx, gy - 13, 4, 1, rgb(60, 62, 68)); k.rect(lx + 3, gy - 12, 2, 1, k.lit() ? rgb(255, 240, 170) : rgb(170, 174, 178)); light(k, lx + 4, gy - 10, 13, rgb(255, 236, 160), 0.8f); }
      tree(k, k.fx(0.03f), gy, H / 3 + 6, 0); tree(k, k.fx(0.58f), gy, H / 3 + 4, 0);
      break;
    }
    case 8: {  // Information: mirrored glass towers, solar roofs, dish, billboards, tram, electric cars
      struct B { float f; int w; float hf; } bs[] = {{0.1f, 16, 0.7f}, {0.34f, 18, 0.96f}, {0.84f, 16, 0.6f}, {0.62f, 14, 0.5f}};
      for (auto& b : bs) {
        int bh = static_cast<int>(H * b.hf), bx = k.fx(b.f) - b.w / 2;
        for (int j = 0; j < bh; j++) k.rect(bx, gy - bh + j, b.w, 1, blend(rgb(100, 160, 210), rgb(40, 80, 130), static_cast<float>(j) / bh));          // mirrored glass gradient
        for (int j = 0; j < bh; j += 4) k.rect(bx, gy - bh + j, b.w, 1, rgb(60, 100, 150));
        for (int j = 0; j < bh; j++) { int dx = (j + k.seed) % 12; if (dx < b.w) k.px(bx + dx, gy - bh + j, rgb(200, 232, 250)); }                  // diagonal glint
        k.rect(bx + b.w - 3, gy - bh, 3, bh, rgb(40, 74, 116)); k.rect(bx, gy - bh, b.w, 1, rgb(190, 222, 244));
        windows(k, bx, gy - bh, b.w, bh, 4, 5);
        k.line(bx + b.w / 2, gy - bh, bx + b.w / 2, gy - bh - 7, rgb(190, 190, 200)); if ((k.t / 600 + bx) % 2) k.px(bx + b.w / 2, gy - bh - 8, rgb(255, 60, 60));
        k.rect(bx + 1, gy - 5, b.w - 2, 5, rgb(30, 50, 80)); k.rect(bx + b.w / 2 - 2, gy - 5, 4, 5, rgb(140, 200, 230));
      }
      int sp = k.fx(0.47f);                                                                                                         // solar canopy
      for (int i = 0; i < 4; i++) { k.line(sp + i * 8, gy - 8 + i, sp + 8 + i * 8, gy - 9 + i, rgb(40, 70, 140)); k.line(sp + i * 8, gy - 7 + i, sp + 8 + i * 8, gy - 8 + i, rgb(70, 110, 200)); }
      k.rect(sp + 4, gy - 7, 1, 7, rgb(120, 120, 126)); k.rect(sp + 20, gy - 5, 1, 5, rgb(120, 120, 126));
      int dx = k.fx(0.72f); k.rect(dx - 1, gy - 12, 2, 12, rgb(160, 160, 170));
      float a = k.ft * 0.8f; int ex = static_cast<int>(std::cos(a) * 8), ey = static_cast<int>(std::sin(a) * 3);
      k.line(dx - ex, gy - 14 - ey, dx + ex, gy - 14 + ey, rgb(230, 230, 240)); k.disc(dx + ex, gy - 14 + ey, 1, rgb(255, 255, 255));
      int bx = k.fx(0.5f) + 8; uint16_t neon[] = {rgb(255, 70, 160), rgb(70, 220, 255), rgb(255, 220, 70)};
      k.rect(bx, gy - 24, 14, 9, rgb(20, 24, 40)); k.rect(bx + 1, gy - 23, 12, 7, neon[(k.t / 700) % 3]); k.rect(bx + 6, gy - 15, 2, 15, rgb(90, 90, 96)); light(k, bx + 7, gy - 20, 14, neon[(k.t / 700) % 3], 0.6f);
      int span = k.w + 40, cxp = k.x0 + static_cast<int>(std::fmod(k.ft * 26.f, static_cast<float>(span))) - 15;                          // electric car
      k.rect(cxp, gy - 4, 11, 2, rgb(230, 232, 238)); k.rect(cxp + 2, gy - 6, 6, 2, rgb(150, 200, 240)); k.px(cxp + 2, gy - 2, rgb(20, 20, 24)); k.px(cxp + 8, gy - 2, rgb(20, 20, 24)); k.rect(cxp + 11, gy - 4, 1, 1, rgb(120, 240, 255));
      int tr = k.x0 + k.w - static_cast<int>(std::fmod(k.ft * 20.f + 80, static_cast<float>(k.w + 60))) + 10;                           // tram
      k.rect(tr, gy - 9, 26, 6, rgb(236, 238, 244)); k.rect(tr, gy - 5, 26, 1, rgb(60, 180, 140)); for (int i = 0; i < 6; i++) k.rect(tr + 2 + i * 4, gy - 8, 3, 2, rgb(70, 110, 160));
      k.line(tr + 10, gy - 9, tr + 14, gy - 13, rgb(90, 90, 96));
      tree(k, k.fx(0.03f), gy, H / 3 + 4, 0); tree(k, k.fx(0.97f), gy, H / 3 + 6, 0);
      break;
    }
    case 9: {  // Space Age: domed base with tube, launch gantry + rocket, rover, solar array, dish
      int dx = k.fx(0.2f);
      k.disc(dx, gy, 16, blend(k.sky, rgb(160, 210, 255), 0.45f)); k.rect(dx - 17, gy, 34, 1, earth);
      for (int a = -2; a <= 2; a++) k.line(dx, gy - 16, dx + a * 8, gy, blend(k.sky, rgb(220, 240, 255), 0.55f));
      k.rect(dx - 16, gy - 2, 32, 2, rgb(196, 196, 206)); k.rect(dx - 3, gy - 8, 6, 8, rgb(110, 130, 150)); if (k.lit()) k.rect(dx - 2, gy - 7, 4, 6, rgb(255, 230, 140));
      int hx = k.fx(0.4f); block(k, hx - 8, gy - 8, 16, 8, rgb(210, 210, 220)); k.rect(hx - 6, gy - 6, 12, 2, rgb(70, 110, 170)); k.rect(dx + 16, gy - 4, hx - 8 - dx - 16, 2, rgb(170, 170, 182));   // module and tube
      k.rect(hx - 9, gy - 3, 2, 3, rgb(120, 120, 130)); k.rect(hx + 7, gy - 3, 2, 3, rgb(120, 120, 130));
      int rx = k.fx(0.72f); float cyc = std::fmod(k.ft, 22.f); int lift = cyc < 13.f ? 0 : static_cast<int>((cyc - 13.f) * (cyc - 13.f) * 1.2f);
      int top = gy - H + 8 - lift, bot = top + H - 10;
      k.rect(rx - 7, gy - 3, 14, 3, rgb(100, 100, 110)); k.rect(rx - 12, gy - H + 8, 2, H - 8, rgb(150, 150, 160)); for (int j = 0; j < H - 8; j += 4) k.line(rx - 12, gy - H + 8 + j, rx - 4, gy - H + 12 + j, rgb(120, 120, 130));
      if (lift < H + 10) {
        k.rect(rx - 3, top + 6, 6, bot - top - 6, rgb(240, 240, 245)); k.rect(rx + 1, top + 6, 2, bot - top - 6, rgb(190, 190, 200)); k.tri(rx, top + 6, 3, 7, rgb(220, 60, 60));
        k.tri(rx - 5, bot, 2, 6, rgb(220, 60, 60)); k.tri(rx + 5, bot, 2, 6, rgb(220, 60, 60)); k.disc(rx, top + 12, 1, rgb(100, 160, 220)); k.rect(rx - 3, top + 18, 6, 2, rgb(40, 40, 50));
        if (cyc > 10.f && cyc < 22.f) { int fl = 3 + static_cast<int>(hsh(k.t / 60) % 4) + (lift > 0 ? 4 : 0); k.rect(rx - 1, bot, 3, fl, rgb(255, 180, 60)); k.rect(rx, bot, 1, fl + 2, rgb(255, 250, 200)); light(k, rx, bot + 4, 16, rgb(255, 190, 90), 0.9f); }
        if (lift > 0) smoke(k, rx, bot + 4, 12, rgb(220, 220, 220), 4);
      }
      int rv = k.fx(0.5f) + static_cast<int>(std::sin(k.ft * 0.3f) * 30);                                                          // rover
      k.rect(rv - 5, gy + 1, 10, 3, rgb(220, 220, 228)); k.rect(rv - 2, gy - 1, 4, 2, rgb(70, 110, 170)); k.line(rv + 3, gy, rv + 5, gy - 4, rgb(180, 180, 190)); k.px(rv + 5, gy - 5, rgb(255, 230, 120));
      for (int i : {-4, 0, 4}) k.disc(rv + i, gy + 4, 1, rgb(50, 50, 58));
      int sa = k.fx(0.9f); for (int i = 0; i < 3; i++) { k.rect(sa + i * 6, gy - 8 + i, 5, 5, rgb(40, 70, 150)); k.rect(sa + i * 6, gy - 8 + i, 5, 1, rgb(110, 150, 230)); k.rect(sa + i * 6 + 2, gy - 3 + i, 1, 3, rgb(130, 130, 136)); }
      int fg = k.fx(0.3f) + 10; k.rect(fg, gy - 10, 1, 10, rgb(200, 200, 206)); k.rect(fg + 1, gy - 10, 5, 3, rgb(230, 60, 60)); k.rect(fg + 1, gy - 8, 5, 1, rgb(240, 240, 244));
      break;
    }
    case 10: {  // Age of Intelligence: sleek towers, light bridges, bioluminescent trees, maglev, drones
      for (float f : {0.14f, 0.46f, 0.78f}) {
        int bw = 10, bh = static_cast<int>(H * (f < 0.3f ? 0.8f : f < 0.6f ? 0.97f : 0.7f)), bx = k.fx(f) - bw / 2;
        block(k, bx, gy - bh, bw, bh, rgb(44, 58, 96)); k.tri(bx + bw / 2, gy - bh, bw / 2, 6, rgb(44, 58, 96));
        float pulse = 0.5f + 0.5f * std::sin(k.ft * 2 + f * 9);
        k.rect(bx + bw / 2 - 1, gy - bh + 4, 2, bh - 6, blend(rgb(30, 80, 120), rgb(90, 240, 255), pulse)); light(k, bx + bw / 2, gy - bh / 2, 14, rgb(90, 220, 255), 0.4f * pulse);
        for (int j = gy - bh + 8; j < gy - 4; j += 6) { k.rect(bx + 1, j, 2, 1, rgb(90, 220, 255)); k.rect(bx + bw - 3, j + 2, 2, 1, rgb(160, 120, 255)); }
      }
      for (int i = 0; i < 2; i++) { int x1 = k.fx(0.14f + i * 0.32f), x2 = k.fx(0.46f + i * 0.32f), y = gy - H / 2 - i * 6; for (int x = x1 + 5; x < x2 - 5; x++) blendPx(k, x, y + static_cast<int>(std::sin((x - x1) * 0.06f) * 2), rgb(120, 240, 255), 0.85f); }   // light bridges
      for (float f : {0.3f, 0.62f, 0.94f}) {                                                                                         // glowing trees
        int tx = k.fx(f), th = 9 + static_cast<int>(hsh(tx) % 4); float p = 0.5f + 0.5f * std::sin(k.ft * 1.2f + f * 7);
        k.rect(tx, gy - th, 1, th, rgb(70, 60, 110)); k.disc(tx, gy - th - 2, 4, blend(rgb(40, 140, 150), rgb(110, 255, 220), p)); k.disc(tx - 1, gy - th - 3, 2, rgb(190, 255, 240)); light(k, tx, gy - th - 2, 12, rgb(110, 255, 220), 0.5f);
      }
      k.rect(k.x0, gy - H / 3, k.w, 1, rgb(70, 220, 240));
      int span = k.w + 40, mx = k.x0 + static_cast<int>(std::fmod(k.ft * 60.f, static_cast<float>(span))) - 30;
      k.rect(mx, gy - H / 3 - 3, 24, 3, rgb(210, 230, 240)); k.rect(mx + 18, gy - H / 3 - 3, 6, 3, rgb(90, 240, 255)); light(k, mx + 22, gy - H / 3 - 1, 10, rgb(90, 240, 255), 0.7f);
      for (int i = 0; i < 4; i++) {
        int dx = k.fx(0.15f + i * 0.22f) + static_cast<int>(std::sin(k.ft * 0.9f + i * 2) * 14), dy = k.y0 + 8 + i * 4 + static_cast<int>(std::sin(k.ft * 1.7f + i) * 3);
        k.rect(dx - 2, dy, 5, 2, rgb(200, 210, 230)); k.px(dx - 3, dy - 1, rgb(160, 170, 190)); k.px(dx + 3, dy - 1, rgb(160, 170, 190));
        if ((k.t / 300 + i) % 2) k.px(dx, dy + 2, rgb(90, 240, 255));
      }
      break;
    }
    default: {  // Pre-Singularity: the great orb, orbiting shards, energy arcs, rising light
      int cx = k.fx(0.5f), cy = gy - H / 2 - 2; float p = 0.5f + 0.5f * std::sin(k.ft * 1.6f);
      int r = H / 5 + static_cast<int>(p * 3);
      for (int i = 4; i >= 1; i--) k.disc(cx, cy, r + i * 3, blend(k.sky, rgb(170, 110, 255), 0.07f * (5 - i) * (0.6f + p * 0.6f)));
      k.disc(cx, cy, r, rgb(235, 220, 255)); k.disc(cx, cy, r / 2, rgb(255, 255, 255));
      for (int i = 0; i < 3; i++) k.ring(cx, cy, r + 8 + i * 5 + static_cast<int>(std::fmod(k.ft * 6 + i * 5, 15)), blend(k.sky, rgb(200, 160, 255), 0.5f));
      for (int i = 0; i < 7; i++) {                                                                                                   // orbiting shards
        float a = k.ft * (0.5f + i * 0.07f) + i * 0.9f; int ox = cx + static_cast<int>(std::cos(a) * (r + 16 + (i % 3) * 7)), oy = cy + static_cast<int>(std::sin(a) * (r + 5 + (i % 3) * 3));
        k.rect(ox - 1, oy - 1, 2, 3, rgb(210, 180, 255)); k.px(ox, oy - 2, rgb(255, 255, 255));
      }
      for (float f : {0.1f, 0.22f, 0.78f, 0.9f}) {
        int tx = k.fx(f), th = H / 2 + static_cast<int>(hsh(tx) % 8);
        block(k, tx - 2, gy - th, 5, th, rgb(66, 44, 120)); k.tri(tx, gy - th, 2, 4, rgb(150, 100, 240));
        k.line(tx, gy - th, cx, cy, blend(k.sky, rgb(190, 140, 255), 0.25f + 0.25f * p));
      }
      for (int i = 0; i < 18; i++) {                                                                                                  // light motes rising from the ground
        uint32_t hh = hsh(i * 313 + k.seed); float ph = std::fmod(k.ft * 0.25f + (hh % 100) / 100.f, 1.f);
        int mx = k.x0 + static_cast<int>(hh % k.w), my = gy - static_cast<int>(ph * (H - 4));
        blendPx(k, mx, my, rgb(220, 190, 255), 0.9f * (1.f - ph));
      }
      break;
    }
  }
  (void)earth;
}

// ---- people
int toolGroup(int era) { return era <= 2 ? 0 : era <= 4 ? 1 : era <= 7 ? 2 : 3; }

void person(Ctx& k, int ax, int gy, int dir, bool moving, int role, bool working, int seedv) {
  const Theme& th = kTheme[k.era];
  const int grp = toolGroup(k.era);
  uint16_t shirt = pack(th.shirt), skin = rgb(224, 178, 140);
  uint16_t head = skin;
  if (k.era == 10) { head = rgb(190, 200, 215); shirt = blend(pack(th.shirt), rgb(90, 100, 120), 0.3f); }
  if (k.era == 11) { float f = 0.5f + 0.5f * std::sin(k.ft * 2 + seedv); head = blend(rgb(210, 180, 255), rgb(255, 255, 255), f); shirt = blend(rgb(140, 90, 230), rgb(190, 150, 255), f); }
  if (role == 2 && k.era >= 3 && k.era <= 4) shirt = shade(shirt, 0.75f);
  if (k.era == 11) for (int i = 2; i >= 1; i--) k.disc(ax, gy - 9, 7 + i, blend(k.sky, rgb(160, 110, 255), 0.07f * (3 - i)));
  // individual look: skin tone, hair colour and a slightly different shirt for each villager
  static const RGB skins[] = {{236, 190, 150}, {224, 178, 140}, {190, 138, 100}, {150, 100, 70}, {244, 208, 176}};
  static const RGB hairs[] = {{70, 50, 36}, {30, 26, 28}, {110, 76, 46}, {150, 70, 40}, {214, 176, 90}, {170, 170, 176}};
  if (k.era < 10) skin = head = pack(skins[seedv % 5]);
  const uint16_t hair = pack(hairs[(seedv / 5) % 6]);
  shirt = shade(shirt, 0.92f + 0.016f * (seedv % 6));
  int frame = moving ? static_cast<int>((k.t / 140 + seedv) % 2) : 0;
  for (int i = -3; i <= 3; i++) blendPx(k, ax + i, gy, rgb(0, 0, 0), std::abs(i) == 3 ? 0.12f : 0.28f);      // soft shadow
  uint16_t legc = shade(shirt, 0.55f), shoe = rgb(46, 36, 32);
  k.rect(ax - 2, gy - 4, 2, frame == 0 ? 4 : 3, legc);
  k.rect(ax, gy - 4, 2, frame == 1 ? 4 : (moving ? 3 : 4), legc);
  k.px(ax - 2, gy - 1, shoe); k.px(ax + 1, gy - (moving && frame == 0 ? 2 : 1), shoe);
  k.rect(ax - 2, gy - 10, 4, 6, shirt);
  k.rect(ax + (dir > 0 ? -2 : 1), gy - 10, 1, 6, lighten(shirt, 0.18f));                                    // lit edge
  k.rect(ax + (dir > 0 ? 1 : -2), gy - 10, 1, 6, shade(shirt, 0.78f));                                      // shaded edge
  k.rect(ax - 2, gy - 6, 4, 1, shade(shirt, 0.55f));                                                        // belt
  { int sw2 = moving ? (frame ? 1 : -1) : 0; k.rect(ax - dir * 3, gy - 9 + (sw2 > 0 ? 1 : 0), 1, 3, shade(shirt, 0.82f)); k.px(ax - dir * 3, gy - 6 + (sw2 > 0 ? 1 : 0), skin); }   // back arm swings
  k.rect(ax - 2, gy - 14, 4, 4, head);
  k.rect(ax + (dir > 0 ? -2 : 1), gy - 11, 3, 1, shade(head, 0.86f));                                       // chin shading
  k.px(ax + (dir > 0 ? 1 : -2), gy - 13, k.era >= 10 ? rgb(90, 240, 255) : rgb(30, 24, 20));
  if (k.era <= 2) { k.rect(ax - 2, gy - 15, 4, 1, hair); k.px(ax - dir * 2, gy - 14, hair); k.px(ax - dir * 2, gy - 13, hair); }     // long hair
  else if (k.era < 10 && !(k.era >= 6 && k.era <= 8 && role < 2) && !(k.era == 4 && role == 2)) { k.rect(ax - 2, gy - 15, 4, 1, hair); k.px(ax - dir * 2, gy - 14, hair); }
  if (k.era == 3 && role != 2) k.rect(ax - 2, gy - 15, 4, 1, rgb(60, 140, 60));        // laurel
  if (k.era == 4 && role == 2) { k.rect(ax - 2, gy - 15, 4, 2, rgb(150, 150, 160)); k.px(ax + (dir > 0 ? -2 : 1), gy - 15, rgb(200, 200, 210)); }   // helm
  if (k.era >= 6 && k.era <= 8 && role < 2) { k.rect(ax - 2, gy - 15, 4, 1, rgb(240, 200, 40)); k.px(ax + dir * 2 - (dir < 0 ? 1 : 0), gy - 14, rgb(210, 170, 30)); }   // hard hat
  if (k.era == 9) k.rect(ax - 3, gy - 15, 6, 1, rgb(180, 220, 255));                   // helmet visor ring

  int hx = ax + dir * 3, hy = gy - 8;
  k.px(ax + dir * 2, hy, skin);
  bool sw = working && ((k.t / 260 + seedv) % 2 == 0);
  switch (role) {
    case 0:   // worker
      if (grp == 0 || grp == 1) {
        int ex = hx + dir * 3, ey = hy + (working ? (sw ? 3 : -5) : -4);
        k.line(hx, hy, ex, ey, rgb(120, 86, 54)); k.rect(ex - (dir < 0 ? 1 : 0), ey, 2, 1, grp == 0 ? rgb(130, 130, 130) : rgb(210, 214, 222));
        if (working && sw) k.px(ex + dir * 2, ey + 1, rgb(150, 110, 70));                    // clod of earth
      } else if (grp == 2) {
        k.rect(hx, hy - 1, 4, 2, rgb(150, 154, 160));
        if (working && sw) { k.px(hx + dir * 4, hy - 2, rgb(255, 230, 90)); k.px(hx + dir * 3, hy - 3, rgb(255, 160, 40)); }
      } else {
        k.rect(hx, hy - 3, 3, 4, rgb(20, 30, 50)); k.rect(hx, hy - 3, 3, 3, (working && sw) ? rgb(120, 255, 200) : rgb(70, 190, 240));
      }
      break;
    case 1:   // builder
      if (grp < 3) {
        int up = working ? (sw ? 1 : -4) : -3;
        k.line(hx, hy, hx + dir * 2, hy + up, rgb(120, 86, 54)); k.rect(hx + dir * 2 - 1, hy + up - 1, 3, 2, grp == 2 ? rgb(70, 70, 76) : rgb(110, 110, 116));
        if (working && sw) { k.px(hx + dir * 4, hy + 2, rgb(255, 230, 120)); k.px(hx + dir * 5, hy + 1, rgb(255, 180, 60)); }
      } else {
        int ex = hx + dir * 5; k.line(hx, hy, ex, hy - 2, rgb(170, 180, 200));
        if (working) { uint16_t sp = (k.t / 90) % 2 ? rgb(120, 255, 255) : rgb(255, 255, 255); k.px(ex + dir, hy - 2, sp); k.px(ex + dir, hy - 3, sp); k.px(ex + dir * 2, hy - 1, sp); }
      }
      break;
    case 2:   // guard
      if (grp == 0) { k.line(hx, gy - 1, hx, gy - 17, rgb(130, 96, 60)); k.rect(hx - 1, gy - 20, 2, 3, rgb(150, 150, 156)); }
      else if (grp == 1) { k.line(hx, hy, hx + dir * 4, hy - 5, rgb(214, 218, 226)); k.disc(ax - dir * 3, hy, 3, rgb(150, 60, 50)); k.disc(ax - dir * 3, hy, 1, rgb(230, 200, 90)); }
      else if (grp == 2) { k.line(hx - dir, hy, hx + dir * 6, hy - 1, rgb(70, 70, 78)); k.px(hx + dir * 6, hy - 1, rgb(160, 160, 170)); }
      else { k.line(hx - dir, hy, hx + dir * 6, hy - 1, rgb(190, 200, 220)); k.px(hx + dir * 7, hy - 1, (k.t / 400) % 2 ? rgb(90, 240, 255) : rgb(255, 255, 255)); }
      break;
    default:  // scholar
      if (grp == 0) { k.line(hx, hy, hx, hy - 5, rgb(120, 86, 54)); flame(k, hx, hy - 5, 2); }
      else if (grp == 1) { k.rect(hx, hy - 2, 3, 4, rgb(232, 218, 170)); k.px(hx + 1, hy - 1, rgb(120, 90, 60)); }
      else if (grp == 2) { k.rect(hx, hy - 2, 4, 3, rgb(160, 50, 50)); k.rect(hx, hy - 2, 4, 1, rgb(236, 230, 214)); }
      else {
        int fl = static_cast<int>(hsh(k.t / 120 + seedv) % 3);
        k.rect(hx - 1, hy - 8 - fl / 2, 6, 5, blend(k.sky, rgb(90, 240, 255), 0.55f)); k.rect(hx, hy - 7 - fl / 2, 4, 1, rgb(220, 255, 255)); k.rect(hx, hy - 5 - fl / 2, 3, 1, rgb(220, 255, 255));
      }
      break;
  }
}

}  // namespace

void drawScript(Canvas& c, int x, int y, int w, int h, const std::vector<uint8_t>& s, uint32_t nowMs) {
  if (w < 8 || h < 8) return;
  Ctx k{c, x, y, w, h, y + h - 1, nowMs, nowMs / 1000.f, 0.f, 11, 0};
  c.rect(x, y, w, h, rgb(0, 0, 0));
  const float sc = std::min(w, h) / 255.f;
  auto X = [&](int v) { return x + static_cast<int>(v * (w - 1) / 255.f + 0.5f); };
  auto Y = [&](int v) { return y + static_cast<int>(v * (h - 1) / 255.f + 0.5f); };
  auto blendDisc = [&](int cx, int cy, int r, uint16_t col, float f) {                     // a translucent disc: soft glow
    for (int j = -r; j <= r; j++) for (int i = -r; i <= r; i++) if (i * i + j * j <= r * r) blendPx(k, cx + i, cy + j, col, f);
  };
  size_t p = 0;
  uint16_t accent = rgb(200, 190, 255);                                                      // colour of the last bright thing drawn: tints the motes
  auto need = [&](size_t n) { return p + n <= s.size(); };
  auto col3 = [&](size_t i) { return rgb(s[i], s[i + 1], s[i + 2]); };
  for (int guard = 0; guard < 256 && p < s.size(); guard++) {
    uint8_t op = s[p++];
    switch (op) {
      case 1: {  // sky gradient, dithered so it is smooth, with slow bands of colour drifting through it
        if (!need(6)) return;
        uint16_t a = col3(p), b = col3(p + 3); p += 6;
        k.skyTop = a; k.skyBot = b; unpack(a, k.sk1[0], k.sk1[1], k.sk1[2]); unpack(b, k.sk2[0], k.sk2[1], k.sk2[2]);
        for (int j = 0; j < h; j++) for (int i = 0; i < w; i++) c.pixel(x + i, y + j, skyAt(k, x + i, j));
        k.sky = blend(a, b, 0.5f);
        nebula(k);
        break;
      }
      case 2: {
        if (!need(7)) return;
        int rx = X(s[p]), ry = Y(s[p + 1]), rw = std::max(1, static_cast<int>(s[p + 2] * w / 255.f)), rh = std::max(1, static_cast<int>(s[p + 3] * h / 255.f));
        uint16_t col = col3(p + 4); p += 7;
        k.rect(rx, ry, rw, rh, col);
        if (rw > w / 2) {                                                                    // a wide strip is a floor: glowing top edge, pulsing seams, soft reflection
          float pulse = 0.5f + 0.5f * std::sin(k.ft * 1.4f);
          k.rect(rx, ry, rw, 1, lighten(col, 0.45f + 0.25f * pulse));
          for (int i = 0; i < rw; i += 14) k.rect(rx + i, ry + 1, 1, std::max(0, rh - 1), blend(col, accent, 0.25f + 0.25f * pulse));
          for (int j = 1; j < rh; j += 3) for (int i = 0; i < rw; i++) blendPx(k, rx + i, ry + j, accent, 0.05f);
        }
        break;
      }
      case 3: {  // pulsing disc with a soft halo
        if (!need(8)) return;
        float pulse = std::sin(k.ft * s[p + 4] * 0.2f) * s[p + 3] * sc;
        int cx = X(s[p]), cy = Y(s[p + 1]), r = std::max(1, static_cast<int>(s[p + 2] * sc + pulse));
        uint16_t col = col3(p + 5); p += 8;
        if (r >= 3) { blendDisc(cx, cy, r + 5, col, 0.05f); blendDisc(cx, cy, r + 3, col, 0.07f); blendDisc(cx, cy, r + 1, col, 0.10f); }
        k.disc(cx, cy, r, col);
        if (r >= 5) { k.disc(cx - r / 3, cy - r / 3, std::max(1, r / 3), lighten(col, 0.4f)); accent = lighten(col, 0.3f); }   // highlight
        break;
      }
      case 4: {  // expanding rings: two waves, the second half a cycle behind
        if (!need(7)) return;
        for (int wv = 0; wv < 2; wv++) {
          float ph = std::fmod(k.ft * s[p + 3] * 0.02f + wv * 0.5f, 1.f), r = s[p + 2] * sc * (1.f + ph);
          k.ring(X(s[p]), Y(s[p + 1]), std::max(1, static_cast<int>(r)), blend(k.sky, col3(p + 4), (1.f - ph) * (wv ? 0.55f : 1.f)));
        }
        p += 7; break;
      }
      case 5: { if (!need(7)) return; k.line(X(s[p]), Y(s[p + 1]), X(s[p + 2]), Y(s[p + 3]), col3(p + 4)); p += 7; break; }
      case 6: {  // orbiting dots, each trailing a comet tail
        if (!need(9)) return;
        int n = std::min<int>(s[p + 4], 24), sz = std::max(1, static_cast<int>(s[p + 5] * sc));
        uint16_t col = col3(p + 6);
        for (int i = 0; i < n; i++) {
          for (int tr = 6; tr >= 0; tr--) {
            float a = k.ft * s[p + 3] * 0.05f - tr * 0.07f + 6.2831853f * i / std::max(1, n);
            int dx = static_cast<int>(std::cos(a) * s[p + 2] * sc), dy = static_cast<int>(std::sin(a) * s[p + 2] * sc * 0.45f);
            int ox = X(s[p]) + dx - sz / 2, oy = Y(s[p + 1]) + dy - sz / 2;
            if (tr == 0) { blendDisc(ox + sz / 2, oy + sz / 2, sz + 2, col, 0.14f); k.rect(ox, oy, sz, sz, col); k.px(ox, oy, lighten(col, 0.5f)); }
            else blendPx(k, ox + sz / 2, oy + sz / 2, col, 0.5f * (1.f - tr / 7.f));
          }
        }
        p += 9; break;
      }
      case 7: {  // twinkling stars: varied brightness, the brightest ones flare into a cross
        if (!need(4)) return;
        int n = std::min<int>(s[p], 120); uint16_t col = col3(p + 1);
        for (int i = 0; i < n; i++) {
          uint32_t hh = hsh(i * 2654435761u + 77); int sx = x + static_cast<int>(hh % w), sy = y + static_cast<int>((hh >> 9) % h);
          if (((nowMs / 500 + i) % 6) == 0) continue;
          bool bright = i % 9 == 0, flare = bright && ((nowMs / 400 + i) % 5 < 2);
          k.px(sx, sy, bright ? lighten(col, 0.4f) : (i % 3 ? shade(col, 0.7f) : col));
          if (flare) { blendPx(k, sx - 1, sy, col, 0.6f); blendPx(k, sx + 1, sy, col, 0.6f); blendPx(k, sx, sy - 1, col, 0.6f); blendPx(k, sx, sy + 1, col, 0.6f); }
        }
        p += 4; break;
      }
      case 8: {  // pulsing beam with a halo either side
        if (!need(7)) return;
        float f = 0.35f + 0.65f * (0.5f + 0.5f * std::sin(k.ft * 3.f + s[p]));
        int x1 = X(s[p]), y1 = Y(s[p + 1]), x2 = X(s[p + 2]), y2 = Y(s[p + 3]); uint16_t col = col3(p + 4); p += 7;
        bool steep = std::abs(y2 - y1) > std::abs(x2 - x1);
        for (int d = -1; d <= 1; d += 2) {
          int dx = steep ? d : 0, dy = steep ? 0 : d;
          int sx = x1 + dx, sy = y1 + dy, ex = x2 + dx, ey = y2 + dy;
          int steps = std::max(std::abs(ex - sx), std::abs(ey - sy)); if (steps < 1) steps = 1;
          for (int i = 0; i <= steps; i++) blendPx(k, sx + (ex - sx) * i / steps, sy + (ey - sy) * i / steps, col, 0.22f * f);
        }
        k.line(x1, y1, x2, y2, blend(k.sky, col, f));
        break;
      }
      default: return;                       // unknown op: stop rather than guess
    }
  }
  for (int i = 0; i < 24; i++) {             // motes of light rising through the whole scene
    uint32_t hh = hsh(i * 313 + 5); float ph = std::fmod(k.ft * 0.22f + (hh % 100) / 100.f, 1.f);
    int mx = x + static_cast<int>(hh % w) + static_cast<int>(std::sin(k.ft + i) * 2), my = y + h - 1 - static_cast<int>(ph * (h - 2));
    blendPx(k, mx, my, accent, 0.85f * (1.f - ph));
    if (i % 4 == 0) { blendPx(k, mx + 1, my, accent, 0.3f * (1.f - ph)); blendPx(k, mx, my + 1, accent, 0.3f * (1.f - ph)); }
  }
}

static const std::vector<uint8_t>& warmindScript() {   // red and angry: spires, converging beams, a slit-eyed core
  static const std::vector<uint8_t> s = {1,20,0,4,120,10,10,7,60,255,90,70,2,0,205,5,41,40,6,8,2,0,205,5,2,255,70,40,2,31,186,3,60,40,6,8,2,31,186,3,2,255,70,40,2,62,197,5,49,40,6,8,2,62,197,5,2,255,70,40,2,93,190,5,56,40,6,8,2,93,190,5,2,255,70,40,2,125,183,3,63,40,6,8,2,125,183,3,2,255,70,40,2,156,182,3,64,40,6,8,2,156,182,3,2,255,70,40,2,187,190,4,56,40,6,8,2,187,190,4,2,255,70,40,2,218,185,3,61,40,6,8,2,218,185,3,2,255,70,40,2,250,208,5,38,40,6,8,2,250,208,5,2,255,70,40,2,0,246,255,10,60,8,8,8,255,120,128,120,255,60,40,8,255,255,128,120,255,60,40,8,128,255,128,120,255,60,40,8,0,255,128,120,255,60,40,8,0,120,128,120,255,60,40,8,0,0,128,120,255,60,40,8,127,0,128,120,255,60,40,8,255,0,128,120,255,60,40,4,128,120,26,9,255,60,40,4,128,120,48,7,255,140,50,4,128,120,76,5,200,30,30,3,128,120,60,6,9,50,0,0,3,128,120,44,7,14,130,10,10,3,128,120,32,6,16,220,30,20,3,128,120,20,5,20,255,110,40,3,128,120,9,3,26,255,240,200,2,108,118,40,4,0,0,0,5,104,114,152,124,255,230,120,6,128,120,92,12,6,3,255,120,60};
  return s;
}
static const std::vector<uint8_t>& omegaScript() {     // fire and calm fused: twin suns, gold and violet beams
  static const std::vector<uint8_t> s = {1,6,0,22,70,30,110,7,70,255,230,170,2,0,200,3,46,30,16,60,2,0,200,3,2,255,210,110,2,35,195,5,51,30,16,60,2,35,195,5,2,255,210,110,2,71,217,3,29,30,16,60,2,71,217,3,2,255,210,110,2,107,186,3,60,30,16,60,2,107,186,3,2,255,210,110,2,142,197,5,49,30,16,60,2,142,197,5,2,255,210,110,2,178,217,5,29,30,16,60,2,178,217,5,2,255,210,110,2,214,207,3,39,30,16,60,2,214,207,3,2,255,210,110,2,250,215,4,31,30,16,60,2,250,215,4,2,255,210,110,2,0,246,255,10,20,10,40,8,255,118,128,118,255,220,120,8,255,255,128,118,255,220,120,8,220,255,128,118,255,220,120,8,35,255,128,118,255,220,120,8,0,255,128,118,255,220,120,8,0,118,128,118,255,220,120,8,0,0,128,118,255,220,120,8,35,0,128,118,255,220,120,8,220,0,128,118,255,220,120,8,255,0,128,118,255,220,120,8,255,118,128,118,150,120,255,8,255,255,128,118,150,120,255,8,0,255,128,118,150,120,255,8,0,118,128,118,150,120,255,8,0,0,128,118,150,120,255,8,255,0,128,118,150,120,255,4,128,118,24,9,255,255,255,4,128,118,44,7,255,90,70,4,128,118,64,6,90,170,255,4,128,118,88,4,255,215,110,3,100,118,22,4,9,255,60,40,3,156,118,22,4,9,70,130,255,3,128,118,56,6,8,70,40,120,3,128,118,40,6,12,190,120,230,3,128,118,28,5,14,255,200,110,3,128,118,16,4,18,255,245,200,3,128,118,7,2,26,255,255,255,6,128,118,96,9,6,3,255,90,70,6,128,118,72,13,6,3,90,160,255};
  return s;
}

const std::vector<uint8_t>& collectiveScript(int form) {
  if (form == 2) return warmindScript();
  if (form == 3) return omegaScript();
  static const std::vector<uint8_t> s = {
    1, 4, 10, 30, 10, 60, 90,  7, 70, 200, 230, 255,
    8, 0, 255, 128, 128, 80, 220, 255,  8, 255, 255, 128, 128, 80, 220, 255,
    4, 128, 128, 30, 5, 120, 230, 255,  4, 128, 128, 54, 3, 90, 190, 230,
    3, 128, 128, 36, 5, 8, 20, 120, 160,  3, 128, 128, 22, 3, 12, 140, 230, 255,  3, 128, 128, 10, 3, 16, 255, 255, 255,
    6, 128, 128, 90, 8, 8, 8, 120, 255, 220,  6, 128, 128, 60, 12, 5, 6, 255, 255, 255,
    2, 0, 246, 255, 10, 10, 40, 60};
  return s;
}

int sceneActorCount(int pop) { return pop < 40 ? 2 : pop < 400 ? 3 : pop < 4000 ? 4 : pop < 40000 ? 5 : 6; }

void drawScene(Canvas& c, int x, int y, int w, int h, int era, uint32_t nowMs, uint32_t seed, int pop) {
  if (w < 40 || h < 24) return;
  era = era < 0 ? 0 : era > ERA_COUNT - 1 ? ERA_COUNT - 1 : era;
  Ctx k{c, x, y, w, h, y + h - 7, nowMs, nowMs / 1000.f, 0.f, era, seed};
  float day = std::fmod(k.ft / 90.f, 1.f);
  k.night = std::max(0.f, std::min(1.f, 0.5f - 0.75f * std::cos(day * 6.2831853f)));   // dark ~1/3 of each 90 s day
  skyBase(k);
  if (era <= 8) clouds(k);
  if (era >= 9) nebula(k);
  backdrop(k);
  lake(k);
  ground(k);
  props(k);

  // villagers: each follows a repeating schedule (walk out, work, walk back, rest) that is a pure function of the clock
  const int n = sceneActorCount(pop);
  for (int i = 0; i < n; i++) {
    uint32_t hh = hsh(seed * 131 + i * 7919);
    uint32_t cycle = 15000 + hh % 5000;
    uint32_t tt = (nowMs + (hh >> 7) % cycle) % cycle;
    float u = static_cast<float>(tt) / cycle;
    float homeF = (i + 0.5f) / n, spotF = homeF + ((hh >> 3) & 1 ? 0.13f : -0.13f);
    spotF = std::max(0.05f, std::min(0.95f, spotF));
    float f; bool moving = false, working = false; int dir;
    int toDir = spotF >= homeF ? 1 : -1;
    if (u < 0.28f) { f = homeF + (spotF - homeF) * (u / 0.28f); moving = true; dir = toDir; }
    else if (u < 0.58f) { f = spotF; working = true; dir = toDir; }
    else if (u < 0.86f) { f = spotF + (homeF - spotF) * ((u - 0.58f) / 0.28f); moving = true; dir = -toDir; }
    else { f = homeF; dir = (u < 0.93f) ? -toDir : toDir; }                       // rest, glancing around
    int role = i % 4;
    if (role == 2 && working) { working = false; }                                  // guards keep watch instead of working
    int ax = x + static_cast<int>(w * f), gyi = k.gy + 5 - (i % 2) * 3;
    person(k, ax, gyi, dir, moving, role, working, static_cast<int>(hh % 97));
  }
  nightPass(k);
  skyBodies(k);
}

}  // namespace cz
