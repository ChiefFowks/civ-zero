// Civilization for the M5Stack CardputerZero: an autonomous civilization that grows from the Stone Age,
// meets other devices over LoRa (Cap LoRa-1262) and Bluetooth LE, trades, allies and defends.
#include <signal.h>
#include <unistd.h>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <memory>
#include "../radio/ble_hci.h"
#include "../radio/gps.h"
#include "../radio/radio_manager.h"
#include "../radio/serial_port.h"
#include "../radio/sx1262.h"
#include "../radio/sx1262_linux.h"
#include "config.h"
#include "idleblank.h"
#include "updatecheck.h"
#include "version.h"
#include "mirror.h"
#include "png.h"
#include "platform_linux.h"
#include "ui.h"

using namespace cz;

static volatile sig_atomic_t g_stop = 0;
static void onSignal(int) { g_stop = 1; }

struct AlertQueue : IAlertSink {
  std::vector<Event> q;
  void notify(const Event& e) override { q.push_back(e); }
};

struct Args {
  std::string config, data, ppm;
  bool mirror = false;
  bool noFb = false, noKeys = false, noRadio = false, noGps = false, noSound = false;
  int seconds = 0;                 // >0: run this long then exit (testing)
  int tickSeconds = 0;             // override
};

static bool parseArgs(int argc, char** argv, Args& a) {
  for (int i = 1; i < argc; i++) {
    std::string s = argv[i];
    auto next = [&](std::string& out) { if (i + 1 >= argc) return false; out = argv[++i]; return true; };
    std::string v;
    if (s == "--config" && next(v)) a.config = v;
    else if (s == "--data" && next(v)) a.data = v;
    else if (s == "--ppm" && next(v)) a.ppm = v;
    else if (s == "--seconds" && next(v)) a.seconds = std::atoi(v.c_str());
    else if (s == "--tick-seconds" && next(v)) a.tickSeconds = std::atoi(v.c_str());
    else if (s == "--mirror") a.mirror = true;
    else if (s == "--no-fb") a.noFb = true;
    else if (s == "--no-keys") a.noKeys = true;
    else if (s == "--no-radio") a.noRadio = true;
    else if (s == "--no-gps") a.noGps = true;
    else if (s == "--no-sound") a.noSound = true;
    else if (s == "--version") { std::printf("civ-zero %s\n", kAppVersion); std::exit(0); }
    else {
      std::fprintf(stderr, "usage: civ-zero [--config F] [--data DIR] [--tick-seconds N] [--no-radio] [--no-gps] [--no-sound]\n"
                           "                [--mirror] [--no-fb] [--no-keys] [--seconds N] [--ppm FILE] [--version]\n");
      return false;
    }
  }
  return true;
}

static uint32_t randomSeed() {
  uint32_t s = 0;
  FILE* f = std::fopen("/dev/urandom", "rb");
  if (f) { if (std::fread(&s, 1, sizeof s, f) != sizeof s) s = 0; std::fclose(f); }
  return s ? s : (wallSeconds() ^ (static_cast<uint32_t>(::getpid()) << 16) ^ 0x9E3779B9u);
}

static uint32_t readLastRun(const std::string& path) {
  std::ifstream f(path);
  unsigned long v = 0;
  f >> v;
  return static_cast<uint32_t>(v);
}
static void writeLastRun(const std::string& path, uint32_t t) {
  std::ofstream f(path, std::ios::trunc);
  f << t << "\n";
}

int main(int argc, char** argv) {
  Args args;
  if (!parseArgs(argc, argv, args)) return 2;

  // ---- settings
  std::string home = homeDir();
  AppConfig cfg;
  std::string cfgPath = args.config.empty() ? home + "/.config/civ-zero/civ-zero.conf" : args.config, err;
  if (!loadAppConfig(cfgPath, cfg, err)) { std::fprintf(stderr, "config %s: %s\n", cfgPath.c_str(), err.c_str()); return 2; }
  Sx1262Pins pins; Sx1262Config sx;
  if (!loadPinConfig(cfgPath, pins, sx, err, false)) { std::fprintf(stderr, "config %s: %s\n", cfgPath.c_str(), err.c_str()); return 2; }
  if (args.tickSeconds > 0) cfg.secondsPerTick = static_cast<uint32_t>(args.tickSeconds);
  if (args.noSound) cfg.sound = false;
  std::string dataDir = !args.data.empty() ? args.data : !cfg.dataDir.empty() ? cfg.dataDir : home + "/.local/share/civ-zero";
  if (!makeDirs(dataDir)) { std::fprintf(stderr, "cannot create %s\n", dataDir.c_str()); return 2; }
  const std::string settingsPath = dataDir + "/settings.cfg", savePath = dataDir + "/save.bin", lastRunPath = dataDir + "/lastrun", updatePath = dataDir + "/update.czpack";

  // ---- game state
  Engine eng(randomSeed());
  AlertQueue alerts;
  bool loaded = eng.loadFile(savePath);
  eng.log.sink = &alerts;
  UpdateResult ur = eng.loadStoredUpdate(updatePath);
  (void)ur;
  uint32_t wall = wallSeconds(), lastRun = readLastRun(lastRunPath);
  std::vector<std::string> recap;
  if (loaded && lastRun && wall > lastRun) {
    auto snap = [&]() { AwaySnapshot a; a.era = eng.civ.eraIdx(); a.techs = eng.civ.techsKnown(); a.pop = eng.civ.popf; a.plundered = eng.stats.plundered; a.defended = eng.stats.defended; a.alliances = eng.stats.alliances; return a; };
    AwaySnapshot before = snap();
    uint32_t turns = eng.catchUp(wall - lastRun, cfg.secondsPerTick);
    recap = awayRecap(before, snap(), wall - lastRun, turns);
  }
  if (!loaded) eng.log.emitf(EventKind::Info, "A new people awaken in the Stone Age: %s", eng.civ.name.c_str());
  alerts.q.clear();                                   // nothing from start-up should beep
  const bool firstRun = !loaded;

  // ---- radios
  RadioPolicy policy; policy.mode = cfg.mode;
  RadioManager mgr(policy);
  LinuxSx1262Bus bus(pins);
  Sx1262Radio lora(bus, sx);
  HciSocketTransport hciT(0);
  BleRadio ble(hciT);
  if (!args.noRadio) { if (cfg.useLora) mgr.add(&lora); if (cfg.useBle) mgr.add(&ble); }
  PosixSerialPort gpsPort(cfg.gpsDevice, 115200);
  NmeaParser gps;
  bool gpsOn = !args.noGps && cfg.useGps && gpsPort.exists() && gpsPort.open();
  uint32_t gpsLastByteMs = 0;

  // ---- device I/O
  Framebuffer fb; Keyboard kb;
  std::string ioNote;
  if (!args.noFb && !fb.open()) { std::fprintf(stderr, "display: %s\n", fb.error().c_str()); return 1; }
  if (!args.noKeys && !kb.open()) ioNote = kb.error();
  Speaker spk(cfg.audioDevice);

  Mirror mirror;
  if (args.mirror || cfg.mirror) { if (!mirror.start(cfg.mirrorPort)) ioNote += (ioNote.empty() ? "" : "  ") + mirror.error(); }

  signal(SIGINT, onSignal); signal(SIGTERM, onSignal); signal(SIGHUP, onSignal);

  Ui ui(eng);
  ui.settings.sound = cfg.sound;
  ui.settings.volume = cfg.volume;
  { std::ifstream sf(settingsPath); if (sf) { std::string txt((std::istreambuf_iterator<char>(sf)), std::istreambuf_iterator<char>()); settingsFromText(txt, ui.settings); } }
  if (args.noSound) ui.settings.sound = false;
  LedOut led(cfg.ledDevice);
  LedPlayer ledPlayer;
  LedPlayer::State ledShown;
  if (!recap.empty() && !firstRun) ui.showRecap(recap);
  if (firstRun && !args.noKeys && (kb.isOpen() || args.mirror || cfg.mirror)) ui.promptName(true, true);   // new game: choose a name
  UpdateCheck updater;
  ui.updatesSupported = cfg.updateUrl != "off" && validUpdateUrl(cfg.updateUrl);
  bool startupCheckDone = false;
  Canvas canvas;
  Backlight backlight;
  BatteryReading battery = readBattery();
  uint32_t lastBattery = monotonicMs();
  bool ecoPrev = false;
  IdleBlank blank;
  bool darkShown = false;

  const uint32_t tickMs = cfg.secondsPerTick * 1000u;
  uint32_t start = monotonicMs(), lastMs = start, tickAcc = 0, lastPoll = 0, lastDraw = 0, lastSave = start;
  bool quit = false;

  while (!quit && !g_stop) {
    uint32_t now = monotonicMs();
    wall = wallSeconds();
    const uint32_t stepMs = (ui.settings.fastCharge && battery.charging) ? std::max<uint32_t>(1, tickMs / 4) : tickMs;   // x4 while charging, if switched on
    tickAcc += now - lastMs; lastMs = now;
    for (int i = 0; tickAcc >= stepMs && i < 10; i++) { eng.tick(); tickAcc -= stepMs; }
    if (tickAcc > 10 * stepMs) tickAcc = 0;

    // radios <-> game
    mgr.service(now);
    for (auto& f : mgr.takeReceived()) eng.onPacket(f.data(), f.size(), wall);
    if (now - lastPoll >= 1000) { eng.poll(wall); lastPoll = now; }
    for (auto& f : eng.takeOutbox()) mgr.send(f, now);

    if (gpsOn) {
      uint8_t b[256]; int n;
      while ((n = gpsPort.read(b, sizeof b)) > 0) { gps.feed(b, static_cast<size_t>(n), now); gpsLastByteMs = now; }
      if (n < 0) gpsOn = false;
    }

    // alerts: sound + banner (vibration was removed by design)
    for (const Event& e : alerts.q) {
      ui.toast(e.kind, e.text, now);
      if (ui.settings.sound) spk.play(e.kind, ui.settings.volume);
      if (ui.settings.led) ledPlayer.trigger(e.kind, now);
    }
    alerts.q.clear();
    spk.reap();

    mirror.pump();
    auto feed = [&](const KeyEvent& ev) {
      if (ui.textMode() && ev.ch) ui.handleChar(ev.ch);
      else if (ui.handleKey(ev.key) == UiAction::Quit) quit = true;
    };
    std::vector<KeyEvent> evs = kb.poll();
    for (const KeyEvent& ev : mirror.takeEvents()) evs.push_back(ev);
    bool keyed = !evs.empty();
    const bool dark = blank.update(ui.ecoActive(), ui.inputBusy(), keyed, now);   // Eco: the screen sleeps after 30 s idle
    if (!blank.woke()) { for (const KeyEvent& ev : evs) feed(ev); }                 // the key that wakes the screen is ignored
    if (dark != darkShown) { backlight.setBlank(dark); darkShown = dark; lastDraw = 0; }
    if (now - lastBattery >= 15000) { battery = readBattery(); lastBattery = now; }
    const bool eco = ui.ecoActive();                    // Eco: about one screen update a second, a longer nap per loop, dimmer backlight
    if (eco != ecoPrev) { backlight.setEco(eco); ecoPrev = eco; lastDraw = 0; }
    if (ui.updatesSupported) {                           // store update check: on start (if allowed) and when asked in Settings
      if (!startupCheckDone && now - start > 8000) { startupCheckDone = true; if (ui.settings.checkUpdates) { ui.update.state = StoreUpdate::Checking; updater.start(cfg.updateUrl, "civ-zero", now); } }
      if (ui.takeUpdateRequest()) { startupCheckDone = true; if (!updater.start(cfg.updateUrl, "civ-zero", now)) { ui.update.state = StoreUpdate::Failed; ui.update.error = updater.error().empty() ? "busy" : updater.error(); } }
      if (updater.state() == UpdateCheck::State::Checking) updater.poll(now);
      if (updater.state() == UpdateCheck::State::Done) {
        ui.update.latest = updater.latest();
        bool newer = compareVersions(updater.latest(), kAppVersion) > 0;
        ui.update.state = newer ? StoreUpdate::Available : StoreUpdate::UpToDate;
        if (newer) { ui.toast(EventKind::Info, "Update v" + updater.latest() + " is in the store", now, 8000); if (ui.settings.sound) spk.play(EventKind::Discovery, ui.settings.volume); }
        else if (ui.tab == PgSettings) ui.toast(EventKind::Info, "You have the latest version", now, 3000);
        updater.abort(); startupCheckDone = true;
      } else if (updater.state() == UpdateCheck::State::Failed) {
        ui.update.state = StoreUpdate::Failed; ui.update.error = updater.error();
        updater.abort();
      }
    }
    if (ui.takeShareRequest()) {                          // a picture of this civilization, saved where the player can fetch it
      Canvas card; ui.drawShareCard(card, now);
      std::string dir = dataDir + "/share"; std::string nm;
      for (char ch : eng.civ.name) nm += std::isalnum(static_cast<unsigned char>(ch)) ? ch : '-';
      std::string file = dir + "/" + (nm.empty() ? std::string("civ") : nm) + "-" + std::to_string(wall) + ".png";
      bool ok = makeDirs(dir);
      if (ok) { auto png = encodePng(card, 2); FILE* f = std::fopen(file.c_str(), "wb"); ok = f && std::fwrite(png.data(), 1, png.size(), f) == png.size(); if (f) std::fclose(f); }
      ui.toast(ok ? EventKind::Info : EventKind::Danger, ok ? "Saved " + file : std::string("Could not save the share card"), now, 8000);
    }
    if (ui.takeSaveRequest()) { bool ok = eng.saveFile(savePath); writeLastRun(lastRunPath, wall); alerts.q.clear(); if (!ok) ui.notifySaved(false, now); }
    if (ui.takeSettingsChanged()) { std::ofstream sf(settingsPath, std::ios::trunc); if (sf) sf << settingsToText(ui.settings); }
    {                                                    // LED: follow the pattern; switch it off at once if the player turned LEDs off
      if (!ui.settings.led) ledPlayer.stop();
      LedPlayer::State st = ledPlayer.update(now);
      if (st.on != ledShown.on || st.color.r != ledShown.color.r || st.color.g != ledShown.color.g || st.color.b != ledShown.color.b) { led.set(st); ledShown = st; }
    }

    if (!dark && (keyed || now - lastDraw >= (eco ? 1000u : 100u))) {   // nothing is drawn while the screen sleeps
      lastDraw = now;
      RadioInfo ri;
      ri.status = mgr.status(); ri.lora = mgr.active(RadioKind::Lora); ri.ble = mgr.active(RadioKind::Ble);
      ri.droppedFrames = mgr.dropped();
      ri.battery = battery.percent; ri.charging = battery.charging; ri.ledFound = led.available();
      ri.gpsAlive = gpsOn && now - gpsLastByteMs < 5000;
      ri.gpsFix = ri.gpsAlive && gps.fix().valid; ri.lat = gps.fix().lat; ri.lon = gps.fix().lon; ri.sats = gps.fix().sats;
      if (!args.noRadio) {
        if (cfg.useBle && !ri.ble && !hciT.error().empty()) ri.note = "Bluetooth: " + hciT.error();
        else if (cfg.useLora && !ri.lora && !lora.lastError().empty()) ri.note = "LoRa: " + lora.lastError();
      }
      if (!ioNote.empty()) ri.note += (ri.note.empty() ? "" : "  ") + ioNote;
      ui.render(canvas, now, wall, ri);
      fb.present(canvas);
      mirror.publish(canvas);
    }

    if (now - lastSave >= 60000) { bool ok = eng.saveFile(savePath); writeLastRun(lastRunPath, wall); lastSave = now; ui.notifySaved(ok, now); lastDraw = 0; }
    if (args.seconds > 0 && now - start >= static_cast<uint32_t>(args.seconds) * 1000u) break;
    ::usleep(dark ? 150000 : eco ? 80000 : 25000);
  }

  // ---- shutdown
  if (!args.ppm.empty()) canvas.savePpm(args.ppm);
  eng.saveFile(savePath);
  writeLastRun(lastRunPath, wallSeconds());
  lora.close(); ble.close(); bus.powerOff();
  kb.close();
  return 0;
}
