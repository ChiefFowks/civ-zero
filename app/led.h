// LED blink patterns for events. Pure logic (no hardware): a platform asks LedPlayer what the LED should show right now
// and writes that to its LED (sysfs on the Zero, the RGB pixel on the Adv).
#pragma once
#include <cstdint>
#include "../core/types.h"

namespace cz {

struct LedColor { uint8_t r = 0, g = 0, b = 0; };
struct LedPattern { LedColor color; uint8_t blinks = 0; uint16_t onMs = 0, offMs = 0; };

inline LedPattern ledPatternFor(EventKind k) {
  switch (k) {
    case EventKind::Danger:    return {{255, 0, 0}, 4, 120, 120};       // raid, famine: four fast red blinks
    case EventKind::Milestone: return {{255, 170, 0}, 2, 250, 200};     // era / tech: two amber blinks
    case EventKind::Alliance:  return {{0, 255, 80}, 3, 180, 150};      // alliance: three green blinks
    case EventKind::Discovery: return {{0, 120, 255}, 1, 700, 0};       // new civilization: one long blue glow
    case EventKind::Message:   return {{0, 220, 220}, 1, 150, 0};       // chat: one short cyan blink
    case EventKind::Awe:       return {{255, 240, 200}, 2, 500, 250};   // joining the Singularity: two long golden-white glows
    case EventKind::RedDawn:   return {{255, 0, 0}, 6, 300, 300};      // the Warmind: six slow red pulses
    default:                   return {};
  }
}
inline int ledPriority(EventKind k) {
  switch (k) {
    case EventKind::RedDawn: return 7;
    case EventKind::Awe: return 6;
    case EventKind::Danger: return 5;
    case EventKind::Milestone: return 4;
    case EventKind::Alliance: return 3;
    case EventKind::Discovery: return 2;
    case EventKind::Message: return 1;
    default: return 0;
  }
}

class LedPlayer {
 public:
  struct State { bool on = false; LedColor color; };

  // Start a pattern. A pattern already playing is only replaced by one of equal or higher priority.
  void trigger(EventKind k, uint32_t nowMs) {
    LedPattern p = ledPatternFor(k);
    if (p.blinks == 0) return;
    if (playing_ && nowMs - start_ < total(pat_) && ledPriority(k) < ledPriority(kind_)) return;
    pat_ = p; kind_ = k; start_ = nowMs; playing_ = true;
  }
  State update(uint32_t nowMs) {
    State s;
    if (!playing_) return s;
    uint32_t t = nowMs - start_;
    if (t >= total(pat_)) { playing_ = false; return s; }
    uint32_t cycle = pat_.onMs + pat_.offMs;
    s.on = (t % cycle) < pat_.onMs;
    s.color = pat_.color;
    return s;
  }
  bool busy() const { return playing_; }
  void stop() { playing_ = false; }

 private:
  static uint32_t total(const LedPattern& p) { return static_cast<uint32_t>(p.blinks) * (p.onMs + p.offMs); }
  LedPattern pat_;
  EventKind kind_ = EventKind::Info;
  uint32_t start_ = 0;
  bool playing_ = false;
};

}  // namespace cz
