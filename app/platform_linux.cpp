#include "platform_linux.h"
#include <dirent.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <linux/input.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <algorithm>
#include <fstream>

namespace cz {

namespace {
bool readText(const std::string& path, std::string& out) {
  std::ifstream f(path);
  if (!f) return false;
  std::getline(f, out);
  return true;
}
}  // namespace

BatteryReading readBattery(const std::string& root) {
  BatteryReading best;
  DIR* d = opendir(root.c_str());
  if (!d) return best;
  while (dirent* e = readdir(d)) {
    if (e->d_name[0] == '.') continue;
    std::string base = root + "/" + e->d_name, type, cap, status;
    if (!readText(base + "/type", type) || type != "Battery") continue;
    if (!readText(base + "/capacity", cap) || cap.empty()) continue;
    char* end = nullptr;
    long v = std::strtol(cap.c_str(), &end, 10);
    if (end == cap.c_str() || v < 0 || v > 100) continue;
    best.percent = static_cast<int>(v);
    readText(base + "/status", status);
    best.charging = status == "Charging" || status == "Full";     // on a charger either way
    break;
  }
  closedir(d);
  return best;
}

LedOut::LedOut(const std::string& nameOverride, const std::string& root) {
  if (nameOverride == "off") return;
  auto lower = [](std::string s) { for (char& ch : s) if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch + 32); return s; };
  // Names that are not user LEDs. "5v", "usb", "grove", "ext_" and "default" are power rails / pin functions on the
// CardputerZero (ext_5v_out, grove_5v_out, ext_usb_gpio_fun, grove_fun, default-on): switching those would cut power to
// the LoRa cap or the Grove port, so they are never touched, even with an override.
static const char* skip[] = {"charg", "batt", "mmc", "disk", "cpu", "heartbeat", "wifi", "wlan", "bluetooth", "net", "backlight", "lcd", "screen", "kbd", "mute", "mic",
                               "capslock", "numlock", "scrolllock", "5v", "usb", "grove", "ext_", "default", "fun", "power", "pwr", "fan", "vbus", "rail", "gpio"};
  std::vector<Chan> rgb, any;
  DIR* d = opendir(root.c_str());
  if (!d) return;
  std::vector<std::string> names;
  while (dirent* e = readdir(d)) if (e->d_name[0] != '.') names.push_back(e->d_name);
  closedir(d);
  std::sort(names.begin(), names.end());
  for (const std::string& nm : names) {
    if (!nameOverride.empty() && nm != nameOverride) continue;
    std::string ln = lower(nm), base = root + "/" + nm, m;
    bool skipIt = false;
    for (const char* sk : skip) {
      static const char* const kNever[] = {"5v", "usb", "grove", "ext_", "default", "fun", "power", "pwr", "fan", "vbus", "rail", "gpio"};
      bool never = false;
      for (const char* nv : kNever) if (std::string(sk) == nv) never = true;
      if ((nameOverride.empty() || never) && ln.find(sk) != std::string::npos) skipIt = true;
    }
    if (skipIt || !readText(base + "/max_brightness", m)) continue;
    Chan c; c.path = base + "/brightness"; c.max = std::max(1L, std::strtol(m.c_str(), nullptr, 10));
    std::string cur;
    if (!readText(c.path, cur)) continue;
    // A LED with a hardware trigger (disk activity, heartbeat...) is only used when named explicitly; we then take the
    // trigger over (set it to none) and give it back on exit.
    c.triggerPath = base + "/trigger";
    std::string trig;
    if (readText(c.triggerPath, trig)) {
      size_t a = trig.find('['), b = trig.find(']');
      std::string active = (a != std::string::npos && b != std::string::npos && b > a) ? trig.substr(a + 1, b - a - 1) : std::string();
      if (!active.empty() && active != "none") {
        if (nameOverride.empty() && nm != "ACT") continue;   // ACT is the CardputerZero's red LED by the 1 key: used by default
        c.prevTrigger = active;
      }
    } else c.triggerPath.clear();
    if (ln.find("red") != std::string::npos) { c.color = 0; rgb.push_back(c); }
    else if (ln.find("green") != std::string::npos) { c.color = 1; rgb.push_back(c); }
    else if (ln.find("blue") != std::string::npos) { c.color = 2; rgb.push_back(c); }
    else any.push_back(c);
  }
  if (!rgb.empty()) chan_ = rgb;
  else if (!any.empty()) chan_.push_back(any.front());
  for (Chan& c : chan_) {
    if (!c.prevTrigger.empty()) { std::ofstream t(c.triggerPath); if (t) t << "none\n"; }
    write(c, 0);
  }
  chan_.erase(std::remove_if(chan_.begin(), chan_.end(), [](const Chan& c) { return c.last != 0; }), chan_.end());   // keep only LEDs we could write
}

LedOut::~LedOut() {
  off();
  for (Chan& c : chan_) if (!c.prevTrigger.empty()) { std::ofstream t(c.triggerPath); if (t) t << c.prevTrigger << "\n"; }
}

void LedOut::write(Chan& c, long v) {
  if (v == c.last) return;
  std::ofstream f(c.path);
  if (!f) { c.last = -2; return; }
  f << v << "\n";
  f.flush();
  c.last = f ? v : -2;
}

void LedOut::set(const LedPlayer::State& s) {
  for (Chan& c : chan_) {
    long level = 0;
    if (s.on) {
      int v = c.color == 0 ? s.color.r : c.color == 1 ? s.color.g : c.color == 2 ? s.color.b : 255;
      level = v > 0 ? std::max(1L, c.max * v / 255) : 0;
    }
    write(c, level);
  }
}

void LedOut::off() { for (Chan& c : chan_) write(c, 0); }

Backlight::Backlight(std::string root) {
  DIR* d = opendir(root.c_str());
  if (!d) return;
  while (dirent* e = readdir(d)) {
    if (e->d_name[0] == '.') continue;
    std::string base = root + "/" + e->d_name, m;
    if (!readText(base + "/max_brightness", m)) continue;
    long mx = std::strtol(m.c_str(), nullptr, 10);
    if (mx < 2) continue;
    max_ = mx;
    path_ = base + "/brightness";
    break;
  }
  closedir(d);
}

void Backlight::setEco(bool on) { ecoWanted_ = on; apply(); }
void Backlight::setBlank(bool on) { blanked_ = on; apply(); }
void Backlight::restore() { ecoWanted_ = blanked_ = false; apply(); }

void Backlight::apply() {
  if (path_.empty()) return;
  auto put = [&](long v) { std::ofstream f(path_); if (!f) return false; f << v << "\n"; return true; };
  if (!blanked_ && !ecoWanted_) {                                 // normal: give the player's level back
    if (changed_ && orig_ >= 0) put(orig_);
    changed_ = false;
    return;
  }
  if (!changed_) {                                                // remember the player's level once, before the first change
    std::string cur;
    if (!readText(path_, cur)) return;
    orig_ = std::strtol(cur.c_str(), nullptr, 10);
  }
  const long target = blanked_ ? 0 : std::min(orig_, std::max(1L, max_ / 4));   // Eco never brightens a screen that is already dim
  if (!changed_ && target == orig_) return;
  if (put(target)) changed_ = true;
}

uint32_t monotonicMs() {
  timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
  return static_cast<uint32_t>(ts.tv_sec * 1000ull + ts.tv_nsec / 1000000ull);
}
uint32_t wallSeconds() { return static_cast<uint32_t>(time(nullptr)); }
std::string homeDir() { const char* h = std::getenv("HOME"); return h && *h ? h : "/tmp"; }
bool makeDirs(const std::string& path) {
  std::string cur;
  for (size_t i = 0; i <= path.size(); i++) {
    if (i == path.size() || path[i] == '/') { if (!cur.empty()) { if (::mkdir(cur.c_str(), 0755) != 0 && errno != EEXIST) return false; } }
    if (i < path.size()) cur += path[i];
  }
  return true;
}

// ---------------------------------------------------------------- framebuffer
bool Framebuffer::open(const std::string& path) {
  fd_ = ::open(path.c_str(), O_RDWR | O_CLOEXEC);
  if (fd_ < 0) { err_ = path + ": " + std::strerror(errno); return false; }
  fb_var_screeninfo v; fb_fix_screeninfo f;
  if (::ioctl(fd_, FBIOGET_VSCREENINFO, &v) < 0 || ::ioctl(fd_, FBIOGET_FSCREENINFO, &f) < 0) { err_ = "cannot query framebuffer"; close(); return false; }
  if (v.bits_per_pixel != 16 || v.xres != static_cast<unsigned>(kW) || v.yres != static_cast<unsigned>(kH)) {
    err_ = "unsupported display " + std::to_string(v.xres) + "x" + std::to_string(v.yres) + "@" + std::to_string(v.bits_per_pixel) + " (need 320x170 RGB565)";
    close(); return false;
  }
  stride_ = f.line_length;
  len_ = stride_ * v.yres;
  void* m = ::mmap(nullptr, len_, PROT_READ | PROT_WRITE, MAP_SHARED, fd_, 0);
  if (m == MAP_FAILED) { err_ = std::string("mmap: ") + std::strerror(errno); close(); return false; }
  mem_ = static_cast<uint8_t*>(m);
  return true;
}
void Framebuffer::close() {
  if (mem_) ::munmap(mem_, len_);
  mem_ = nullptr;
  if (fd_ >= 0) ::close(fd_);
  fd_ = -1;
}
void Framebuffer::present(const Canvas& c) {
  if (!mem_) return;
  uint64_t h = 1469598103934665603ull;
  const uint16_t* p = c.data();
  for (int i = 0; i < kW * kH; i++) h = (h ^ p[i]) * 1099511628211ull;
  if (h == lastHash_) return;
  lastHash_ = h;
  for (int y = 0; y < kH; y++) std::memcpy(mem_ + y * stride_, p + y * kW, kW * 2);
}

// ---------------------------------------------------------------- keyboard
Key Keyboard::mapKey(int code) {
  switch (code) {
    case KEY_Z: case KEY_LEFT: return Key::Left;                       // navigation: F up, X down, Z left, C right
    case KEY_C: case KEY_RIGHT: return Key::Right;
    case KEY_F: case KEY_UP: return Key::Up;
    case KEY_X: case KEY_DOWN: return Key::Down;
    case KEY_ENTER: case KEY_KPENTER: case KEY_SPACE: return Key::Enter;
    case KEY_ESC: return Key::Esc;
    case KEY_BACKSPACE: return Key::Backspace;
    case KEY_TAB: return Key::Tab;
    case KEY_1: return Key::N1;
    case KEY_2: return Key::N2;
    case KEY_3: return Key::N3;
    case KEY_4: return Key::N4;
    case KEY_5: return Key::N5;
    case KEY_6: return Key::N6;
    case KEY_B: return Key::B;
    case KEY_M: return Key::M;
    case KEY_Q: return Key::Q;
    case KEY_R: return Key::R;
    case KEY_N: return Key::N;
    case KEY_K: return Key::K;
    case KEY_E: return Key::E;
    default: return Key::None;
  }
}

char Keyboard::mapChar(int code) {
  static const char row1[] = "qwertyuiop", row2[] = "asdfghjkl", row3[] = "zxcvbnm";
  if (code >= 16 && code <= 25) return row1[code - 16];
  if (code >= 30 && code <= 38) return row2[code - 30];
  if (code >= 44 && code <= 50) return row3[code - 44];
  if (code >= 2 && code <= 10) return static_cast<char>('1' + (code - 2));
  switch (code) {
    case KEY_0: return '0';
    case KEY_SPACE: return ' ';
    case KEY_MINUS: return '-';
    case KEY_APOSTROPHE: return '\'';
    default: return 0;
  }
}

bool Keyboard::open() {
  DIR* d = ::opendir("/sys/class/input");
  if (!d) { err_ = "no /sys/class/input"; return false; }
  std::string found;
  while (dirent* e = ::readdir(d)) {
    std::string n = e->d_name;
    if (n.compare(0, 5, "event") != 0) continue;
    std::ifstream f("/sys/class/input/" + n + "/device/name");
    std::string name; std::getline(f, name);
    if (name.find("tca8418") != std::string::npos) { found = "/dev/input/" + n; break; }
  }
  ::closedir(d);
  if (found.empty()) { err_ = "keyboard (tca8418c) not found"; return false; }
  fd_ = ::open(found.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
  if (fd_ < 0) { err_ = found + ": " + std::strerror(errno) + " (user must be in the input group)"; return false; }
  ::ioctl(fd_, EVIOCGRAB, 1);                    // keep the launcher from also reacting to our keys
  return true;
}
void Keyboard::close() {
  if (fd_ >= 0) { ::ioctl(fd_, EVIOCGRAB, 0); ::close(fd_); }
  fd_ = -1;
}
std::vector<KeyEvent> Keyboard::poll() {
  std::vector<KeyEvent> out;
  if (fd_ < 0) return out;
  input_event ev[32];
  for (;;) {
    ssize_t n = ::read(fd_, ev, sizeof ev);
    if (n <= 0) break;
    for (size_t i = 0; i < static_cast<size_t>(n) / sizeof(input_event); i++)
      if (ev[i].type == EV_KEY && (ev[i].value == 1 || ev[i].value == 2)) { KeyEvent e{mapKey(ev[i].code), mapChar(ev[i].code)}; if (e.key != Key::None || e.ch) out.push_back(e); }
  }
  return out;
}

// ---------------------------------------------------------------- speaker
Speaker::Speaker(std::string device) {
  devices_.push_back(std::move(device));
  devices_.push_back("default");
  signal(SIGCHLD, SIG_DFL);
}
Speaker::~Speaker() { if (pid_ > 0) { ::kill(pid_, SIGTERM); ::waitpid(pid_, nullptr, 0); } }

std::string Speaker::path(EventKind kind, int volume) {
  std::string p = "/tmp/civ-zero-tone-" + std::to_string(static_cast<int>(kind)) + "-" + std::to_string(volume) + ".wav";
  struct stat st;
  if (::stat(p.c_str(), &st) != 0) {
    auto w = wavFile(makeTone(kind, volume));
    FILE* f = std::fopen(p.c_str(), "wb");
    if (!f) return "";
    std::fwrite(w.data(), 1, w.size(), f);
    std::fclose(f);
  }
  return p;
}
void Speaker::reap() {
  if (pid_ <= 0) return;
  int st = 0;
  pid_t r = ::waitpid(pid_, &st, WNOHANG);
  if (r == pid_) {
    pid_ = 0;
    if (!(WIFEXITED(st) && WEXITSTATUS(st) == 0) && devIdx_ + 1 < devices_.size()) devIdx_++;   // device failed: try the default one next time
  }
}
void Speaker::play(EventKind kind, int volume) {
  reap();
  if (pid_ > 0) { if (kind != EventKind::Danger && kind != EventKind::RedDawn && kind != EventKind::Awe) return; ::kill(pid_, SIGTERM); ::waitpid(pid_, nullptr, 0); pid_ = 0; }
  std::string file = path(kind, volume);
  if (file.empty()) return;
  pid_t p = ::fork();
  if (p == 0) {
    int dn = ::open("/dev/null", O_RDWR);
    if (dn >= 0) { ::dup2(dn, 0); ::dup2(dn, 1); ::dup2(dn, 2); }
    ::execlp("aplay", "aplay", "-q", "-D", devices_[devIdx_].c_str(), file.c_str(), static_cast<char*>(nullptr));
    ::_exit(127);
  }
  pid_ = p > 0 ? p : 0;
}

}  // namespace cz
