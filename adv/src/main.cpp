// Civilization for the M5Stack Cardputer-Adv (ESP32-S3).
// Same game core, UI, radio manager and SX1262 driver as the CardputerZero build; only the glue differs:
//   screen  -> M5GFX (240x135)      keys -> Cardputer keyboard      sound -> M5 speaker
//   LoRa    -> Cap LoRa-1262 via AdvSx1262Bus      Bluetooth -> NimBLE      saves -> LittleFS
#include <Arduino.h>
#include <LittleFS.h>
#include <M5Cardputer.h>
#include <time.h>
#include <memory>
#include "../../app/idleblank.h"
#include "../../app/led.h"
#include "../../app/tones.h"
#include "../../app/ui.h"
#include "../../radio/gps.h"
#include "../../radio/radio_manager.h"
#include "../../radio/sx1262.h"
#include "adv_ble.h"
#include "adv_bus.h"

using namespace cz;

namespace {
constexpr int kScreenW = 240, kScreenH = 135;
constexpr uint32_t kSecondsPerTick = 60;                 // same game speed as the Zero
constexpr const char* kSavePath = "/littlefs/save.bin";
constexpr const char* kClockPath = "/littlefs/lastrun";
constexpr const char* kUpdatePath = "/littlefs/update.czpack";
constexpr const char* kSettingsPath = "/littlefs/settings.cfg";
constexpr int kLedPin = 21;                              // the Cardputer's RGB LED (WS2812 on G21); if nothing lights, check M5Stack's pin list
constexpr int kGpsRx = 15, kGpsTx = 13;                  // Cap LoRa-1262 GPS UART (M5Stack's page lists G15/G13; if no data, swap these two)

struct AlertQueue : IAlertSink {
  std::vector<Event> q;
  void notify(const Event& e) override { q.push_back(e); }
};

// ---- wall clock: the Adv's RTC if it has a sane time, otherwise "last known time + uptime" (no offline catch-up then).
uint32_t g_clockBase = 0, g_clockBaseMs = 0;
uint32_t wallSeconds() {
  if (M5.Rtc.isEnabled()) {
    auto dt = M5.Rtc.getDateTime();
    if (dt.date.year >= 2024) {
      struct tm t = {};
      t.tm_year = dt.date.year - 1900; t.tm_mon = dt.date.month - 1; t.tm_mday = dt.date.date;
      t.tm_hour = dt.time.hours; t.tm_min = dt.time.minutes; t.tm_sec = dt.time.seconds;
      return static_cast<uint32_t>(mktime(&t));
    }
  }
  return g_clockBase + (millis() - g_clockBaseMs) / 1000;
}
uint32_t readU32(const char* path) {
  FILE* f = fopen(path, "r"); if (!f) return 0;
  unsigned long v = 0; if (fscanf(f, "%lu", &v) != 1) v = 0; fclose(f); return static_cast<uint32_t>(v);
}
void writeU32(const char* path, uint32_t v) { FILE* f = fopen(path, "w"); if (!f) return; fprintf(f, "%lu\n", static_cast<unsigned long>(v)); fclose(f); }

// ---- keyboard: F up, X down, Z left, C right (same as the Zero); also the printed arrow keys ; . , /
// Every press becomes a KeyEvent: the key for navigation, plus the typed character for the naming screen.
void collectKeys(std::vector<KeyEvent>& out, bool typing) {
  M5Cardputer.update();
  if (!M5Cardputer.Keyboard.isChange() || !M5Cardputer.Keyboard.isPressed()) return;
  auto st = M5Cardputer.Keyboard.keysState();
  if (typing) {                                      // naming: letters are text, not navigation
    for (char c : st.word) out.push_back({Key::None, c});
    if (st.enter) out.push_back({Key::Enter, 0});
    if (st.del) out.push_back({Key::Backspace, 0});
    if (st.tab) out.push_back({Key::Tab, 0});
    for (char c : st.word) if (c == '`') out.push_back({Key::Esc, 0});   // ` is the Esc key
    return;
  }
  std::vector<Key> keys;
  for (char c : st.word) {
    switch (c) {
      case 'z': case 'Z': case ',': keys.push_back(Key::Left); break;
      case 'c': case 'C': case '/': keys.push_back(Key::Right); break;
      case 'f': case 'F': case ';': keys.push_back(Key::Up); break;
      case 'x': case 'X': case '.': keys.push_back(Key::Down); break;
      case ' ': keys.push_back(Key::Enter); break;
      case '`': keys.push_back(Key::Esc); break;
      case '1': keys.push_back(Key::N1); break;
      case '2': keys.push_back(Key::N2); break;
      case '3': keys.push_back(Key::N3); break;
      case '4': keys.push_back(Key::N4); break;
      case '5': keys.push_back(Key::N5); break;
      case '6': keys.push_back(Key::N6); break;
      case 'b': case 'B': keys.push_back(Key::B); break;
      case 'm': case 'M': keys.push_back(Key::M); break;
      case 'q': case 'Q': keys.push_back(Key::Q); break;
      case 'r': case 'R': keys.push_back(Key::R); break;
      case 'n': case 'N': keys.push_back(Key::N); break;
      case 'k': case 'K': keys.push_back(Key::K); break;
      case 'e': case 'E': keys.push_back(Key::E); break;
      default: break;
    }
  }
  if (st.enter) keys.push_back(Key::Enter);
  if (st.del) keys.push_back(Key::Esc);
  if (st.tab) keys.push_back(Key::Tab);
  for (Key k : keys) out.push_back({k, 0});
}

// ---- sound: synthesized tones, double-buffered because the speaker reads the buffer after playRaw returns
std::vector<int16_t> g_tone[2];
int g_toneIdx = 0;
void playAlert(EventKind kind, int volume) {
  if (kind != EventKind::Danger && kind != EventKind::RedDawn && M5Cardputer.Speaker.isPlaying()) return;
  g_toneIdx ^= 1;
  g_tone[g_toneIdx] = makeTone(kind, volume);
  M5Cardputer.Speaker.setVolume(80 + volume * 50);
  M5Cardputer.Speaker.playRaw(g_tone[g_toneIdx].data(), g_tone[g_toneIdx].size(), kToneRate, false, 1, -1, kind == EventKind::Danger || kind == EventKind::RedDawn);
}

uint32_t randomSeed() { return esp_random() ^ (static_cast<uint32_t>(micros()) << 7); }

// ---- display: push only when the picture changed
uint64_t g_lastHash = 0;
void present(const Canvas& c) {
  const uint16_t* p = c.data();
  uint64_t h = 1469598103934665603ull;
  for (int i = 0; i < c.w() * c.h(); i++) h = (h ^ p[i]) * 1099511628211ull;
  if (h == g_lastHash) return;
  g_lastHash = h;
  M5Cardputer.Display.pushImage(0, 0, c.w(), c.h(), p);
}
}  // namespace

static AlertQueue g_alerts;
static std::unique_ptr<Engine> g_eng;
static std::unique_ptr<Ui> g_ui;
static std::unique_ptr<Canvas> g_canvas;
static std::unique_ptr<AdvSx1262Bus> g_bus;
static std::unique_ptr<Sx1262Radio> g_lora;
static std::unique_ptr<NimBleRadio> g_ble;
static std::unique_ptr<RadioManager> g_mgr;
static NmeaParser g_gps;
static uint32_t g_gpsLastByte = 0;
static uint32_t g_tickAcc = 0, g_lastMs = 0, g_lastPoll = 0, g_lastDraw = 0, g_lastSave = 0;
static bool g_fsOk = false;
static std::string g_note;
static int g_battery = -1; static bool g_charging = false;
static uint32_t g_lastBattery = 0;
static bool g_ecoPrev = false;
static IdleBlank g_blank;
static bool g_darkShown = false;
static LedPlayer g_led;
static LedPlayer::State g_ledShown;
static uint8_t g_origBrightness = 0;

void setup() {
  auto cfg = M5.config();
  M5Cardputer.begin(cfg, true);
  Serial.begin(115200);
  M5Cardputer.Display.setRotation(1);
  M5Cardputer.Display.fillScreen(0);
  M5Cardputer.Display.setTextColor(0xFFFF);
  M5Cardputer.Display.drawString("Civilization", 8, 8);
  g_canvas.reset(new Canvas(kScreenW, kScreenH));

  g_fsOk = LittleFS.begin(true);
  if (!g_fsOk) g_note = "Storage unavailable: progress will not be saved";
  g_clockBase = g_fsOk ? readU32(kClockPath) : 0;
  g_clockBaseMs = millis();

  g_eng.reset(new Engine(randomSeed()));
  bool loaded = g_fsOk && g_eng->loadFile(kSavePath);
  g_eng->log.sink = &g_alerts;
  if (g_fsOk) g_eng->loadStoredUpdate(kUpdatePath);
  uint32_t wall = wallSeconds(), last = g_fsOk ? readU32(kClockPath) : 0;
  if (loaded && last && wall > last && M5.Rtc.isEnabled()) g_eng->catchUp(wall - last, kSecondsPerTick);
  if (!loaded) g_eng->log.emitf(EventKind::Info, "A new people awaken in the Stone Age: %s", g_eng->civ.name.c_str());
  g_alerts.q.clear();

  // Same radio policy as the Zero: Bluetooth always, LoRa added when the Cap is detected.
  RadioPolicy policy; policy.mode = RadioMode::LoraPlusBle;
  g_mgr.reset(new RadioManager(policy));
  g_bus.reset(new AdvSx1262Bus());
  g_lora.reset(new Sx1262Radio(*g_bus, Sx1262Config()));     // defaults: 915 MHz, SF8, 125 kHz, CR4/5 - identical on the Zero
  g_ble.reset(new NimBleRadio());
  g_mgr->add(g_lora.get());
  g_mgr->add(g_ble.get());
  Serial2.begin(115200, SERIAL_8N1, kGpsRx, kGpsTx);

  g_ui.reset(new Ui(*g_eng));
  g_ui->settings.sound = true;
  g_ui->settings.volume = 2;
  if (g_fsOk) {                                            // saved settings (sound, volume, eco, led, save notice)
    FILE* sf = fopen(kSettingsPath, "r");
    if (sf) { std::string txt; char buf[128]; size_t n; while ((n = fread(buf, 1, sizeof buf, sf)) > 0 && txt.size() < 1024) txt.append(buf, n); fclose(sf); settingsFromText(txt, g_ui->settings); }
  }
  if (!loaded) g_ui->promptName(true, true);              // new game: choose a name (Esc / Enter on empty = generated)
  g_origBrightness = M5Cardputer.Display.getBrightness();
  g_lastMs = g_lastSave = millis();
}

void loop() {
  uint32_t now = millis(), wall = wallSeconds();
  const uint32_t tickMs = kSecondsPerTick * 1000u;
  g_tickAcc += now - g_lastMs; g_lastMs = now;
  for (int i = 0; g_tickAcc >= tickMs && i < 10; i++) { g_eng->tick(); g_tickAcc -= tickMs; }
  if (g_tickAcc > 10 * tickMs) g_tickAcc = 0;

  g_mgr->service(now);
  for (auto& f : g_mgr->takeReceived()) g_eng->onPacket(f.data(), f.size(), wall);
  if (now - g_lastPoll >= 1000) { g_eng->poll(wall); g_lastPoll = now; }
  for (auto& f : g_eng->takeOutbox()) g_mgr->send(f, now);

  uint8_t gb[128];
  while (Serial2.available()) {
    int n = Serial2.readBytes(gb, sizeof gb);
    if (n <= 0) break;
    g_gps.feed(gb, static_cast<size_t>(n), now);
    g_gpsLastByte = now;
  }

  for (const Event& e : g_alerts.q) {
    g_ui->toast(e.kind, e.text, now);
    if (g_ui->settings.sound) playAlert(e.kind, g_ui->settings.volume);
    if (g_ui->settings.led) g_led.trigger(e.kind, now);
  }
  g_alerts.q.clear();

  std::vector<KeyEvent> keys;
  collectKeys(keys, g_ui->textMode());
  bool quit = false;
  const bool dark = g_blank.update(g_ui->ecoActive(), g_ui->inputBusy(), !keys.empty(), now);   // Eco: screen sleeps after 30 s idle
  if (g_blank.woke()) keys.clear();                          // the key that wakes the screen is ignored
  for (const KeyEvent& ev : keys) {
    if (g_ui->textMode() && ev.ch) g_ui->handleChar(ev.ch);
    else if (g_ui->handleKey(ev.key) == UiAction::Quit) quit = true;
  }
  if (g_ui->takeSaveRequest() && g_fsOk) { bool ok = g_eng->saveFile(kSavePath); writeU32(kClockPath, wallSeconds()); g_alerts.q.clear(); if (!ok) g_ui->notifySaved(false, now); }
  if (g_ui->takeSettingsChanged() && g_fsOk) { FILE* sf = fopen(kSettingsPath, "w"); if (sf) { std::string t = settingsToText(g_ui->settings); fwrite(t.data(), 1, t.size(), sf); fclose(sf); } }
  {                                                        // LED (kept dim: the pixel is very bright at full power)
    if (!g_ui->settings.led) g_led.stop();
    LedPlayer::State st = g_led.update(now);
    if (st.on != g_ledShown.on || st.color.r != g_ledShown.color.r || st.color.g != g_ledShown.color.g || st.color.b != g_ledShown.color.b) {
      neopixelWrite(kLedPin, st.on ? st.color.r / 4 : 0, st.on ? st.color.g / 4 : 0, st.on ? st.color.b / 4 : 0);
      g_ledShown = st;
    }
  }
  if (quit) {                                              // there is no "exit" on a microcontroller: save, blank, and sleep until a key
    if (g_fsOk) { g_eng->saveFile(kSavePath); writeU32(kClockPath, wallSeconds()); }
    M5Cardputer.Display.fillScreen(0);
    M5Cardputer.Display.drawString("Saved. Press any key.", 8, 8);
    while (true) { M5Cardputer.update(); if (M5Cardputer.Keyboard.isPressed()) break; delay(50); }
    g_lastHash = 0;
  }

  // Battery (percent; unreliable readings of 0 or below are treated as unknown) and Eco mode.
  if (g_lastBattery == 0 || now - g_lastBattery >= 15000) {
    g_lastBattery = now ? now : 1;
    int lvl = M5Cardputer.Power.getBatteryLevel();
    g_battery = (lvl > 0 && lvl <= 100) ? lvl : -1;
    g_charging = M5Cardputer.Power.isCharging() == M5Cardputer.Power.is_charging;
  }
  const bool eco = g_ui->ecoActive();                      // Eco: ~1 screen update a second, longer naps, dimmer screen
  if (eco != g_ecoPrev) {
    g_ecoPrev = eco;
    M5Cardputer.Display.setBrightness(eco ? static_cast<uint8_t>(g_origBrightness / 4 > 8 ? g_origBrightness / 4 : 8) : g_origBrightness);
    g_lastDraw = 0;
  }
  if (dark != g_darkShown) {
    g_darkShown = dark;
    M5Cardputer.Display.setBrightness(dark ? 0 : (eco ? static_cast<uint8_t>(g_origBrightness / 4 > 8 ? g_origBrightness / 4 : 8) : g_origBrightness));
    g_lastDraw = 0;
  }
  if (!dark && (!keys.empty() || now - g_lastDraw >= (eco ? 1000u : 100u))) {
    g_lastDraw = now;
    RadioInfo ri;
    ri.status = g_mgr->status(); ri.lora = g_mgr->active(RadioKind::Lora); ri.ble = g_mgr->active(RadioKind::Ble);
    ri.droppedFrames = g_mgr->dropped();
    ri.battery = g_battery; ri.charging = g_charging; ri.ledFound = true;
    ri.gpsAlive = now - g_gpsLastByte < 5000 && g_gpsLastByte != 0;
    ri.gpsFix = ri.gpsAlive && g_gps.fix().valid; ri.lat = g_gps.fix().lat; ri.lon = g_gps.fix().lon; ri.sats = g_gps.fix().sats;
    if (!ri.ble && !g_ble->lastError().empty()) ri.note = "Bluetooth: " + g_ble->lastError();
    else if (!ri.lora && !g_lora->lastError().empty()) ri.note = "LoRa: " + g_lora->lastError();
    if (!g_note.empty()) ri.note += (ri.note.empty() ? "" : "  ") + g_note;
    g_ui->render(*g_canvas, now, wall, ri);
    present(*g_canvas);
  }

  if (now - g_lastSave >= 60000 && g_fsOk) { bool ok = g_eng->saveFile(kSavePath); writeU32(kClockPath, wall); g_lastSave = now; g_ui->notifySaved(ok, now); g_lastDraw = 0; }
  delay(dark ? 150 : g_ecoPrev ? 80 : 10);
}
