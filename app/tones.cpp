#include "tones.h"
#include <cmath>

namespace cz {
namespace {
const double kPi = 3.14159265358979323846;
const float kAmp[4] = {0.15f, 0.35f, 0.6f, 0.9f};

void note(std::vector<int16_t>& out, double f0, double f1, double ms, float amp, int harmonics = 2, double gapMs = 0) {
  int n = static_cast<int>(ms * kToneRate / 1000.0);
  double phase = 0;
  for (int i = 0; i < n; i++) {
    double t = static_cast<double>(i) / n;
    double f = f0 + (f1 - f0) * t;
    phase += 2 * kPi * f / kToneRate;
    double env = std::min(1.0, i / (0.01 * kToneRate)) * std::min(1.0, (n - i) / (0.03 * kToneRate)) * (0.6 + 0.4 * (1.0 - t));
    double v = 0;
    for (int h = 1; h <= harmonics; h++) v += std::sin(phase * h) / h;
    out.push_back(static_cast<int16_t>(32000.0 * amp * env * v / 1.5));
  }
  out.insert(out.end(), static_cast<size_t>(gapMs * kToneRate / 1000.0), 0);
}
void chord(std::vector<int16_t>& out, const double* f, int nf, double ms, float amp) {
  int n = static_cast<int>(ms * kToneRate / 1000.0);
  for (int i = 0; i < n; i++) {
    double t = static_cast<double>(i) / n;
    double env = std::min(1.0, i / (0.02 * kToneRate)) * std::pow(1.0 - t, 1.5);
    double v = 0;
    for (int k = 0; k < nf; k++) v += std::sin(2 * kPi * f[k] * i / kToneRate);
    out.push_back(static_cast<int16_t>(32000.0 * amp * env * v / nf));
  }
}
}  // namespace

std::vector<int16_t> makeTone(EventKind kind, int volume) {
  float a = kAmp[volume < 0 ? 0 : volume > 3 ? 3 : volume];
  std::vector<int16_t> o;
  switch (kind) {
    case EventKind::Milestone:
      for (double f : {523.25, 659.25, 783.99, 1046.5}) note(o, f, f, 110, a, 2, 15);
      break;
    case EventKind::Discovery:
      note(o, 880, 880, 120, a, 1, 60); note(o, 1318.5, 1318.5, 200, a, 1);
      break;
    case EventKind::Alliance: {
      const double c[] = {523.25, 659.25, 783.99};
      chord(o, c, 3, 600, a);
      break;
    }
    case EventKind::Danger:
      note(o, 330, 196, 260, a, 5, 40); note(o, 330, 196, 260, a, 5);
      break;
    case EventKind::Message:
      note(o, 1174.7, 1174.7, 60, a, 1, 30); note(o, 1568, 1568, 90, a, 1);     // a short, soft two-note blip
      break;
    case EventKind::Awe: {                                   // a grand rising chord that blooms, then shimmers
      const double c1[] = {261.63, 392.0}, c2[] = {329.63, 493.88, 659.25}, c3[] = {392.0, 523.25, 783.99, 1046.5};
      chord(o, c1, 2, 260, a); chord(o, c2, 3, 260, a); chord(o, c3, 4, 1100, a);
      for (double f : {1568.0, 2093.0, 2637.0}) note(o, f, f, 70, a * 0.5f, 1, 20);
      break;
    }
    case EventKind::RedDawn: {                               // slow war drums, then a low menacing brass chord
      for (int i = 0; i < 6; i++) { note(o, 90, 40, 220, a, 2, 160); if (i % 2) note(o, 70, 35, 180, a, 2, 120); }
      const double brass[] = {98.0, 146.83, 155.56};
      chord(o, brass, 3, 1300, a);
      break;
    }
    default: break;
  }
  return o;
}

std::vector<uint8_t> wavFile(const std::vector<int16_t>& pcm, int rate) {
  std::vector<uint8_t> w;
  auto u32 = [&](uint32_t v) { for (int i = 0; i < 4; i++) w.push_back(static_cast<uint8_t>(v >> (8 * i))); };
  auto u16 = [&](uint16_t v) { w.push_back(static_cast<uint8_t>(v)); w.push_back(static_cast<uint8_t>(v >> 8)); };
  auto tag = [&](const char* t) { for (int i = 0; i < 4; i++) w.push_back(static_cast<uint8_t>(t[i])); };
  uint32_t bytes = static_cast<uint32_t>(pcm.size() * 2);
  tag("RIFF"); u32(36 + bytes); tag("WAVE");
  tag("fmt "); u32(16); u16(1); u16(1); u32(static_cast<uint32_t>(rate)); u32(static_cast<uint32_t>(rate) * 2); u16(2); u16(16);
  tag("data"); u32(bytes);
  for (int16_t s : pcm) u16(static_cast<uint16_t>(s));
  return w;
}

}  // namespace cz
