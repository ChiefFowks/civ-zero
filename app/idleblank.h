// Eco mode screen sleep: in Eco mode the screen goes fully dark after a short time without a key press and any key
// wakes it. The game and the radios keep running. The key that wakes the screen is swallowed so a blind press
// cannot change anything. Alerts still make sound and blink the LED while the screen is dark.
#pragma once
#include <cstdint>

namespace cz {

class IdleBlank {
 public:
  static constexpr uint32_t kDelayMs = 30000;
  // Call once per loop pass. eco: Eco mode in effect. busy: a naming / code / chat / confirm screen is open (never
  // blank then). keyed: a key arrived this pass. Returns true while the screen should be dark.
  bool update(bool eco, bool busy, bool keyed, uint32_t nowMs) {
    woke_ = false;
    if (!eco || busy) { dark_ = false; last_ = nowMs; return false; }
    if (dark_) {
      if (keyed) { dark_ = false; woke_ = true; last_ = nowMs; }
    } else if (keyed) {
      last_ = nowMs;
    } else if (nowMs - last_ >= kDelayMs) {
      dark_ = true;
    }
    return dark_;
  }
  bool dark() const { return dark_; }
  bool woke() const { return woke_; }    // true for the pass where a key woke the screen: ignore that key
 private:
  bool dark_ = false, woke_ = false;
  uint32_t last_ = 0;
};

}  // namespace cz
