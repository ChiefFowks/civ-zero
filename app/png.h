// Minimal PNG writer (no compression: stored deflate blocks), used for the shareable civilization card.
#pragma once
#include <cstdint>
#include <string>
#include <vector>
#include "gfx.h"

namespace cz {

inline uint32_t pngCrc(const uint8_t* d, size_t n, uint32_t crc = 0) {
  static uint32_t table[256]; static bool init = false;
  if (!init) { for (uint32_t i = 0; i < 256; i++) { uint32_t c = i; for (int k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1; table[i] = c; } init = true; }
  crc = ~crc;
  for (size_t i = 0; i < n; i++) crc = table[(crc ^ d[i]) & 0xFF] ^ (crc >> 8);
  return ~crc;
}

// Encode the canvas as an RGB PNG, each pixel enlarged `scale` times (nearest neighbour).
inline std::vector<uint8_t> encodePng(const Canvas& cv, int scale = 2) {
  if (scale < 1) scale = 1;
  const int W = cv.w() * scale, H = cv.h() * scale;
  std::vector<uint8_t> raw; raw.reserve(static_cast<size_t>(H) * (1 + 3 * W));
  for (int y = 0; y < H; y++) {
    raw.push_back(0);                                         // filter: none
    for (int x = 0; x < W; x++) { int r, g, b; unpack(cv.get(x / scale, y / scale), r, g, b); raw.push_back(static_cast<uint8_t>(r)); raw.push_back(static_cast<uint8_t>(g)); raw.push_back(static_cast<uint8_t>(b)); }
  }
  std::vector<uint8_t> z = {0x78, 0x01};                      // zlib header, then stored blocks
  for (size_t p = 0; p < raw.size() || p == 0;) {
    size_t n = std::min<size_t>(65535, raw.size() - p); bool last = p + n >= raw.size();
    z.push_back(last ? 1 : 0); z.push_back(n & 0xFF); z.push_back(n >> 8); z.push_back(~n & 0xFF); z.push_back((~n >> 8) & 0xFF);
    z.insert(z.end(), raw.begin() + p, raw.begin() + p + n); p += n;
    if (last) break;
  }
  uint32_t a = 1, b = 0; for (uint8_t v : raw) { a = (a + v) % 65521; b = (b + a) % 65521; }
  uint32_t ad = (b << 16) | a; for (int i = 3; i >= 0; i--) z.push_back(static_cast<uint8_t>(ad >> (8 * i)));
  std::vector<uint8_t> out = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
  auto chunk = [&](const char* type, const std::vector<uint8_t>& data) {
    for (int i = 3; i >= 0; i--) out.push_back(static_cast<uint8_t>(data.size() >> (8 * i)));
    std::vector<uint8_t> body(type, type + 4); body.insert(body.end(), data.begin(), data.end());
    out.insert(out.end(), body.begin(), body.end());
    uint32_t c = pngCrc(body.data(), body.size()); for (int i = 3; i >= 0; i--) out.push_back(static_cast<uint8_t>(c >> (8 * i)));
  };
  std::vector<uint8_t> ihdr;
  for (int i = 3; i >= 0; i--) ihdr.push_back(static_cast<uint8_t>(W >> (8 * i)));
  for (int i = 3; i >= 0; i--) ihdr.push_back(static_cast<uint8_t>(H >> (8 * i)));
  ihdr.insert(ihdr.end(), {8, 2, 0, 0, 0});
  chunk("IHDR", ihdr); chunk("IDAT", z); chunk("IEND", {});
  return out;
}

}  // namespace cz
