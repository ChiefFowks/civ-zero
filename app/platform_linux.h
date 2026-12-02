// Linux device glue for the CardputerZero: LCD framebuffer, keyboard (evdev) and speaker (aplay).
#pragma once
#include <string>
#include <vector>
#include "led.h"
#include "gfx.h"
#include "tones.h"
#include "ui.h"

namespace cz {

class Framebuffer {
 public:
  ~Framebuffer() { close(); }
  bool open(const std::string& path = "/dev/fb0");
  void close();
  bool isOpen() const { return mem_ != nullptr; }
  void present(const Canvas& c);               // copies only when the picture changed
  const std::string& error() const { return err_; }
 private:
  int fd_ = -1;
  uint8_t* mem_ = nullptr;
  size_t len_ = 0, stride_ = 0;
  uint64_t lastHash_ = 0;
  std::string err_;
};

class Keyboard {
 public:
  ~Keyboard() { close(); }
  bool open();                                  // finds the "tca8418c" input device, grabs it exclusively
  void close();
  bool isOpen() const { return fd_ >= 0; }
  std::vector<KeyEvent> poll();                 // non-blocking
  const std::string& error() const { return err_; }
  static Key mapKey(int linuxCode);             // exposed for tests
  static char mapChar(int linuxCode);           // typed character for the naming screen (0 = none)
 private:
  int fd_ = -1;
  std::string err_;
};

class Speaker {
 public:
  Speaker(std::string device);
  ~Speaker();
  void play(EventKind kind, int volume);        // fire and forget; skips if a sound is still playing (except danger)
  void reap();                                  // call regularly; notices aplay failures and falls back to "default"
 private:
  std::string path(EventKind kind, int volume);
  std::vector<std::string> devices_;
  size_t devIdx_ = 0;
  int pid_ = 0;
};

// Battery from the kernel's power-supply class (the CardputerZero has a BQ27220 fuel gauge). percent -1 = not reported.
struct BatteryReading { int percent = -1; bool charging = false; };
BatteryReading readBattery(const std::string& root = "/sys/class/power_supply");

// An LED driven through /sys/class/leds for event blink patterns (see led.h). Detects a usable LED by itself: LEDs that
// look like system indicators (charging, disk, CPU, network...) are skipped, and red/green/blue channels of an RGB LED
// are used together. `nameOverride` (config key led_device) picks one entry explicitly; "off" disables it.
// Best effort: if nothing can be written, available() is false and set() does nothing.
class LedOut {
 public:
  explicit LedOut(const std::string& nameOverride = "", const std::string& root = "/sys/class/leds");
  ~LedOut();
  bool available() const { return !chan_.empty(); }
  void set(const LedPlayer::State& s);
  void off();
 private:
  struct Chan { std::string path, triggerPath, prevTrigger; long max = 1; int color = -1; long last = -1; };   // color: 0 red, 1 green, 2 blue, -1 any
  std::vector<Chan> chan_;
  void write(Chan& c, long v);
};

// Screen backlight through /sys/class/backlight, used only by Eco mode. Does nothing if there is no backlight
// device or it cannot be written; restores the brightness it found when Eco ends or the app exits.
class Backlight {
 public:
  explicit Backlight(std::string root = "/sys/class/backlight");
  ~Backlight() { restore(); }
  bool available() const { return !path_.empty(); }
  void setEco(bool on);                         // dims to about a quarter (never fully off) / restores
  void setBlank(bool on);                       // fully dark (Eco screen sleep) / back to the Eco or normal level
  void restore();                               // back to the level the player had
 private:
  void apply();
  std::string path_;                            // .../brightness
  long orig_ = -1, max_ = 0;
  bool ecoWanted_ = false, blanked_ = false, changed_ = false;
};

uint32_t monotonicMs();
uint32_t wallSeconds();
std::string homeDir();
bool makeDirs(const std::string& path);

}  // namespace cz
