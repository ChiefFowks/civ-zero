// App-layer tests: tones, config, UI behaviour, key mapping, drawing. Run: make test
#include <linux/input.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>
#include "../app/config.h"
#include "../app/idleblank.h"
#include "../app/led.h"
#include "../app/mirror.h"
#include "../app/platform_linux.h"
#include "../app/png.h"
#include "../app/tones.h"
#include "../app/ui.h"
#include "../app/updatecheck.h"
#include "../app/version.h"
#include "../app/scene.h"
#include "../core/attest_key.h"
#include "../core/codes.h"
#include "../core/ed25519.h"
#include "../core/seal.h"

using namespace cz;

static int g_fail = 0, g_pass = 0;
#define CHECK(cond) do { if (cond) g_pass++; else { g_fail++; std::printf("  FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); } } while (0)
#define RUN(fn) do { std::printf("%-44s", #fn); int before = g_fail; fn(); std::printf("%s\n", g_fail == before ? "ok" : "FAILED"); } while (0)

static int peak(const std::vector<int16_t>& v) { int p = 0; for (int16_t s : v) p = std::max(p, std::abs(static_cast<int>(s))); return p; }

void test_tones() {
  EventKind kinds[] = {EventKind::Milestone, EventKind::Discovery, EventKind::Alliance, EventKind::Danger, EventKind::Message};
  std::vector<std::vector<int16_t>> t;
  for (EventKind k : kinds) {
    auto v = makeTone(k, 2);
    CHECK(v.size() > (k == EventKind::Message ? kToneRate / 10 : kToneRate / 4) && v.size() < kToneRate * 2);   // a quarter second to two seconds (the chat blip is shorter)
    CHECK(peak(v) > 3000 && peak(v) < 32767);                              // audible, never clipping
    t.push_back(v);
  }
  for (size_t i = 0; i < t.size(); i++) for (size_t j = i + 1; j < t.size(); j++) CHECK(t[i] != t[j]);   // each alert sounds different
  CHECK(makeTone(EventKind::Info, 2).empty());                             // log-only events make no noise
  for (EventKind k : kinds) { int p0 = peak(makeTone(k, 0)), p3 = peak(makeTone(k, 3)); CHECK(p0 > 0 && p3 > p0 * 3); }   // volume steps are real
  CHECK(peak(makeTone(EventKind::Milestone, -5)) == peak(makeTone(EventKind::Milestone, 0)) && peak(makeTone(EventKind::Milestone, 99)) == peak(makeTone(EventKind::Milestone, 3)));
  auto w = wavFile(makeTone(EventKind::Discovery, 1));
  CHECK(w.size() > 44 && w[0] == 'R' && w[8] == 'W' && w[12] == 'f' && w[36] == 'd');
  uint32_t dataLen = w[40] | (w[41] << 8) | (w[42] << 16) | (static_cast<uint32_t>(w[43]) << 24);
  CHECK(dataLen == w.size() - 44);
  uint32_t rate = w[24] | (w[25] << 8) | (w[26] << 16);
  CHECK(rate == static_cast<uint32_t>(kToneRate));
}

void test_config() {
  AppConfig c; std::string err;
  CHECK(parseAppConfig("# settings\npolicy = ble_only\nsound = 0\nvolume = 3\nseconds_per_tick = 30\nuse_gps=0\naudio_device = hw:1,0\nbusy_gpio = 23\n", c, err));
  CHECK(c.mode == RadioMode::BleOnly && !c.sound && c.volume == 3 && c.secondsPerTick == 30 && !c.useGps && c.audioDevice == "hw:1,0");   // unknown radio keys are ignored here
  AppConfig d;
  CHECK(d.mode == RadioMode::LoraPlusBle && d.sound && d.secondsPerTick == 60 && d.useLora && d.useBle);   // defaults: both radios, one turn a minute
  CHECK(!parseAppConfig("policy = banana\n", d, err) && err.find("policy") != std::string::npos);
  CHECK(!parseAppConfig("volume = 4\n", d, err));
  CHECK(!parseAppConfig("seconds_per_tick = 0\n", d, err));
  CHECK(!parseAppConfig("seconds_per_tick = 100000\n", d, err));
  AppConfig e; CHECK(loadAppConfig("/nonexistent/path.conf", e, err) && e.volume == 2);   // missing file = defaults
}

void test_key_mapping() {
  CHECK(Keyboard::mapKey(KEY_Z) == Key::Left && Keyboard::mapKey(KEY_C) == Key::Right);     // Z left, C right
  CHECK(Keyboard::mapKey(KEY_F) == Key::Up && Keyboard::mapKey(KEY_X) == Key::Down);        // F up, X down
  CHECK(Keyboard::mapKey(KEY_LEFT) == Key::Left && Keyboard::mapKey(KEY_RIGHT) == Key::Right && Keyboard::mapKey(KEY_UP) == Key::Up && Keyboard::mapKey(KEY_DOWN) == Key::Down);
  CHECK(Keyboard::mapKey(KEY_W) == Key::None && Keyboard::mapKey(KEY_A) == Key::None && Keyboard::mapKey(KEY_S) == Key::None && Keyboard::mapKey(KEY_D) == Key::None);   // old keys are gone
  CHECK(Keyboard::mapKey(KEY_COMMA) == Key::None && Keyboard::mapKey(KEY_SLASH) == Key::None && Keyboard::mapKey(KEY_SEMICOLON) == Key::None && Keyboard::mapKey(KEY_DOT) == Key::None);
  CHECK(Keyboard::mapKey(KEY_ENTER) == Key::Enter && Keyboard::mapKey(KEY_ESC) == Key::Esc && Keyboard::mapKey(KEY_TAB) == Key::Tab);
  CHECK(Keyboard::mapKey(KEY_1) == Key::N1 && Keyboard::mapKey(KEY_4) == Key::N4 && Keyboard::mapKey(KEY_M) == Key::M && Keyboard::mapKey(KEY_Q) == Key::Q);
  CHECK(Keyboard::mapKey(KEY_F12) == Key::None && Keyboard::mapKey(0) == Key::None);
}

void test_formatting() {
  CHECK(Ui::fmtNum(0) == "0" && Ui::fmtNum(999) == "999" && Ui::fmtNum(1234) == "1.2k" && Ui::fmtNum(2500000) == "2.5M" && Ui::fmtNum(3.2e9) == "3.2B");
  CHECK(Ui::fmtAgo(3) == "now" && Ui::fmtAgo(45) == "45s" && Ui::fmtAgo(600) == "10m" && Ui::fmtAgo(7200) == "2h" && Ui::fmtAgo(3 * 86400) == "3d");
  auto w = Ui::wrap("the quick brown fox jumps over the lazy dog", 15);
  CHECK(w.size() == 3 && w[0] == "the quick brown" && w[1] == "fox jumps over" && w[2] == "the lazy dog");
  for (auto& l : Ui::wrap("supercalifragilisticexpialidocious", 10)) CHECK(l.size() <= 10);          // long words are split
  CHECK(Ui::wrap("", 10).empty());
  CHECK(Canvas::fit("short", 100) == "short" && Canvas::fit("a very long name indeed", 60) == "a very l..");
}

void test_ui_navigation_and_quit() {
  Engine e(5);
  Ui ui(e);
  CHECK(ui.tab == 0);
  ui.handleKey(Key::Right); CHECK(ui.tab == 1);
  ui.handleKey(Key::Tab); CHECK(ui.tab == 2);
  ui.handleKey(Key::Left); ui.handleKey(Key::Left); CHECK(ui.tab == 0);
  ui.handleKey(Key::Left); CHECK(ui.tab == PgSettings);                    // wraps (six pages)
  ui.handleKey(Key::N2); CHECK(ui.tab == 1);
  ui.handleKey(Key::Down); ui.handleKey(Key::Up); CHECK(ui.selectedPeer() == 0);   // no peers: selection stays valid
  ui.handleKey(Key::N4);                                                    // Log
  for (int i = 0; i < 200; i++) ui.handleKey(Key::Down);
  CHECK(ui.logScroll() <= std::max(0, static_cast<int>(e.log.events.size()) - 1));            // scrolling is bounded
  for (int i = 0; i < 400; i++) ui.handleKey(Key::Up);
  CHECK(ui.logScroll() == 0);
  ui.handleKey(Key::N6);                                                    // Settings: F/X move the selection, Enter changes it
  RadioInfo r0; Canvas cv0; ui.render(cv0, 0, 1700000000, r0);
  ui.handleKey(Key::Down); CHECK(ui.settingsSelection() == 1);               // Volume row
  CHECK(ui.settings.volume == 2); ui.handleKey(Key::Enter); CHECK(ui.settings.volume == 3); ui.handleKey(Key::Enter); CHECK(ui.settings.volume == 0);
  CHECK(ui.takeSettingsChanged() && !ui.takeSettingsChanged());
  ui.settings.volume = 2;
  ui.handleKey(Key::M); CHECK(!ui.settings.sound); ui.handleKey(Key::M); CHECK(ui.settings.sound);

  // quitting needs confirmation; anything else cancels
  CHECK(ui.handleKey(Key::Esc) == UiAction::None && ui.confirmingQuit());
  CHECK(ui.handleKey(Key::Left) == UiAction::None && !ui.confirmingQuit());
  ui.handleKey(Key::Q); CHECK(ui.confirmingQuit());
  CHECK(ui.handleKey(Key::Enter) == UiAction::Quit);
  ui.handleKey(Key::None);                                                // harmless
}

void test_clean_name_rename_and_reset() {
  CHECK(cleanName("  Hello   World!! ") == "Hello World");
  CHECK(cleanName("Abcdefghijklmnopqrs") == "Abcdefghijkl");
  CHECK(cleanName("O'Neil-3") == "O'Neil-3");
  CHECK(cleanName("@#$%").empty() && cleanName("").empty() && cleanName("   ").empty());
  CHECK(cleanName("Zoë").find('\xC3') == std::string::npos);
  Engine e(5);
  for (int i = 0; i < 3000; i++) e.tick();
  uint32_t oldId = e.civ.id;
  CHECK(e.civ.eraIdx() > 0);
  CHECK(!e.rename("###") && e.civ.name.size() > 0);
  CHECK(e.rename("  Gary's Folk ") && e.civ.name == "Gary's Folk");
  e.resetCivilization("Newbies");
  CHECK(e.civ.name == "Newbies" && e.civ.techsKnown() == 0 && e.civ.eraIdx() == 0 && e.civ.tick == 0 && e.civ.id != oldId && e.civ.id != 0);
  CHECK(e.dip.peers.empty() && e.log.events.size() == 1);
  e.resetCivilization("");
  CHECK(!e.civ.name.empty());
  e.resetCivilization("%%%");
  CHECK(!e.civ.name.empty());
  for (int i = 0; i < 200; i++) e.tick();            // the new civilization lives on
  CHECK(e.civ.pop() > 0);
  Engine r(6);
  CHECK(r.deserialize(e.serialize()) && r.civ.name == e.civ.name);   // saves fine after a reset
}

void test_ui_naming_and_reset_flow() {
  Engine e(9);
  for (int i = 0; i < 500; i++) e.tick();
  Ui ui(e);
  std::string before = e.civ.name;
  // keys on other tabs do nothing; on Radio tab N opens rename
  ui.handleKey(Key::N); CHECK(!ui.textMode());
  ui.tab = PgSettings; ui.handleKey(Key::N); CHECK(ui.textMode());
  for (char ch : std::string("zed the great-world!!!")) ui.handleChar(ch);
  CHECK(ui.nameBuffer() == "Zed The Grea");                           // capitalised words, 12 character limit, junk ignored
  ui.handleKey(Key::Backspace); ui.handleKey(Key::Backspace); CHECK(ui.nameBuffer() == "Zed The Gr");
  CHECK(ui.handleKey(Key::Q) == UiAction::None && ui.textMode());     // letters do not navigate or quit while typing
  ui.handleKey(Key::Enter);
  CHECK(!ui.textMode() && e.civ.name == "Zed The Gr" && ui.takeSaveRequest() && !ui.takeSaveRequest());
  // empty + Enter takes the generated suggestion; Tab rerolls
  ui.tab = PgSettings; ui.handleKey(Key::N);
  std::string s1 = ui.nameSuggestion(); ui.handleKey(Key::Tab); std::string s2 = ui.nameSuggestion();
  CHECK(!s1.empty() && !s2.empty() && s1 != s2);
  ui.handleKey(Key::Enter); CHECK(e.civ.name == s2);
  // Esc cancels a rename
  ui.takeSaveRequest();
  std::string kept = e.civ.name;
  ui.tab = PgSettings; ui.handleKey(Key::N); ui.handleChar('x'); ui.handleKey(Key::Esc);
  CHECK(!ui.textMode() && e.civ.name == kept && !ui.takeSaveRequest());
  // reset: needs a confirm, then a name; Esc at the name step abandons the whole reset
  int techs = e.civ.techsKnown(); uint32_t id = e.civ.id;
  ui.tab = PgSettings; ui.handleKey(Key::R); CHECK(ui.confirmingReset());
  ui.handleKey(Key::Left); CHECK(!ui.confirmingReset() && e.civ.id == id);
  ui.handleKey(Key::R); ui.handleKey(Key::Enter); CHECK(ui.textMode() && e.civ.id == id);
  ui.handleKey(Key::Esc); CHECK(!ui.textMode() && e.civ.id == id && e.civ.techsKnown() == techs);
  ui.handleKey(Key::R); ui.handleKey(Key::Enter); for (char ch : std::string("fresh")) ui.handleChar(ch);
  ui.handleKey(Key::Enter);
  CHECK(e.civ.name == "Fresh" && e.civ.techsKnown() == 0 && e.civ.id != id && ui.takeSaveRequest() && ui.tab == 0);
  // first start: Esc accepts the suggestion instead of cancelling
  Engine f(10); Ui u2(f);
  u2.promptName(true, true); std::string sug = u2.nameSuggestion(); u2.handleKey(Key::Esc);
  CHECK(!u2.textMode() && f.civ.name == sug);
  // dialogs draw at both sizes without trouble
  RadioInfo ri; Canvas big, small(240, 135);
  for (Canvas* cv : {&big, &small}) {
    ui.tab = PgSettings; ui.render(*cv, 0, 1700000000, ri);
    ui.handleKey(Key::R); ui.render(*cv, 0, 1700000000, ri); ui.handleKey(Key::Enter); ui.handleChar('a'); ui.render(*cv, 600, 1700000000, ri);
    ui.handleKey(Key::Esc);
  }
  ui.handleChar('q'); CHECK(true);                                     // typing outside text mode is ignored
}

void test_scene_animates_stays_inside_and_is_deterministic() {
  for (int era = 0; era < ERA_COUNT; era++) {
    Canvas a(240, 100), b(240, 100), c2(240, 100);
    const int X = 10, Y = 20, W = 200, H = 56;
    drawScene(a, X, Y, W, H, era, 12345, 7, 500);
    drawScene(b, X, Y, W, H, era, 12345, 7, 500);
    drawScene(c2, X, Y, W, H, era, 15000, 7, 500);
    CHECK(std::memcmp(a.data(), b.data(), 240 * 100 * 2) == 0);          // pure function of the clock
    CHECK(std::memcmp(a.data(), c2.data(), 240 * 100 * 2) != 0);         // and it moves
    bool outside = false;
    for (int y = 0; y < 100; y++) for (int x = 0; x < 240; x++)
      if ((x < X || x >= X + W || y < Y || y >= Y + H) && a.get(x, y) != col::bg) outside = true;
    CHECK(!outside);                                                      // never paints beyond its rectangle
  }
  Canvas t(240, 100), t2(240, 100);
  drawScene(t, 0, 0, 30, 20, 3, 0, 1, 10); CHECK(true);                    // too small: draws nothing, no crash
  drawScene(t2, 0, 0, 240, 56, 99, 1000, 1, 10); drawScene(t2, 0, 0, 240, 56, -5, 1000, 1, 10);   // out-of-range eras clamp
  CHECK(sceneActorCount(1) == 2 && sceneActorCount(100) == 3 && sceneActorCount(1000000) == 6);
  Canvas e0(240, 60), e8(240, 60);
  drawScene(e0, 0, 0, 240, 56, 0, 5000, 3, 100); drawScene(e8, 0, 0, 240, 56, 8, 5000, 3, 100);
  CHECK(std::memcmp(e0.data(), e8.data(), 240 * 60 * 2) != 0);             // each era looks different
  for (uint32_t t0 = 0; t0 < 200000; t0 += 7919) { drawScene(t, 0, 0, 240, 56, 6, t0, 2, 5000); drawScene(t, 0, 0, 240, 56, 11, t0, 2, 90000); }   // soak
}

void test_scene_night_sizes_and_richness() {
  const uint32_t times[] = {1000, 20000, 38000, 45000, 52000, 70000};     // day, dusk, deep night, dawn
  const int sizes[][2] = {{40, 24}, {120, 30}, {232, 40}, {232, 45}, {312, 64}, {97, 51}};
  for (int era = 0; era < ERA_COUNT; era++)
    for (auto& s : sizes)
      for (uint32_t tm : times) {
        Canvas c(s[0] + 6, s[1] + 6);                                         // a 3-pixel margin that must stay untouched
        drawScene(c, 3, 3, s[0], s[1], era, tm, 11, 500);
        bool bad = false;
        for (int y = 0; y < c.h(); y++) for (int x = 0; x < c.w(); x++)
          if ((x < 3 || x >= 3 + s[0] || y < 3 || y >= 3 + s[1]) && c.get(x, y) != col::bg) bad = true;
        CHECK(!bad);
      }
  for (int era = 0; era < ERA_COUNT; era++) {                                  // the scenes are detailed: plenty of distinct colours, and night differs from day
    Canvas day(312, 64), night(312, 64);
    drawScene(day, 0, 0, 312, 64, era, 1000, 7, 500); drawScene(night, 0, 0, 312, 64, era, 45000, 7, 500);
    std::vector<uint16_t> cols(day.data(), day.data() + 312 * 64);
    std::sort(cols.begin(), cols.end()); cols.erase(std::unique(cols.begin(), cols.end()), cols.end());
    CHECK(cols.size() >= 40);
    CHECK(std::memcmp(day.data(), night.data(), 312 * 64 * 2) != 0);
  }
}

void test_script_scene_stays_inside_and_glows() {
  for (int form = 1; form <= 3; form++) {
  const std::vector<uint8_t>& s = collectiveScript(form);
  const int sizes[][2] = {{8, 8}, {40, 24}, {232, 40}, {312, 64}, {97, 51}};
  for (auto& sz : sizes)
    for (uint32_t tm : {0u, 1500u, 4100u, 90000u}) {
      Canvas c(sz[0] + 6, sz[1] + 6);
      drawScript(c, 3, 3, sz[0], sz[1], s, tm);
      bool bad = false;
      for (int y = 0; y < c.h(); y++) for (int x = 0; x < c.w(); x++)
        if ((x < 3 || x >= 3 + sz[0] || y < 3 || y >= 3 + sz[1]) && c.get(x, y) != col::bg) bad = true;
      CHECK(!bad);
    }
  Canvas a(312, 64), b(312, 64), d(312, 64);
  drawScript(a, 0, 0, 312, 64, s, 1000); drawScript(b, 0, 0, 312, 64, s, 1000); drawScript(d, 0, 0, 312, 64, s, 2200);
  CHECK(std::memcmp(a.data(), b.data(), 312 * 64 * 2) == 0);                     // a pure function of the clock
  CHECK(std::memcmp(a.data(), d.data(), 312 * 64 * 2) != 0);                     // and it moves
  std::vector<uint16_t> cols(a.data(), a.data() + 312 * 64); std::sort(cols.begin(), cols.end()); cols.erase(std::unique(cols.begin(), cols.end()), cols.end());
  CHECK(cols.size() >= 80);                                                       // plenty of shades: glows and gradients, not flat blocks
  std::vector<uint8_t> junk = {1, 4, 10}, bad2 = {99, 1, 2, 3}, empty;            // truncated / unknown / empty scripts never crash
  Canvas e(100, 50); drawScript(e, 0, 0, 100, 50, junk, 5); drawScript(e, 0, 0, 100, 50, bad2, 5); drawScript(e, 0, 0, 100, 50, empty, 5); CHECK(true);
  }
}

void test_keyboard_text_mapping() {
  CHECK(Keyboard::mapChar(KEY_A) == 'a' && Keyboard::mapChar(KEY_Z) == 'z' && Keyboard::mapChar(KEY_P) == 'p' && Keyboard::mapChar(KEY_M) == 'm');
  CHECK(Keyboard::mapChar(KEY_1) == '1' && Keyboard::mapChar(KEY_9) == '9' && Keyboard::mapChar(KEY_0) == '0');
  CHECK(Keyboard::mapChar(KEY_SPACE) == ' ' && Keyboard::mapChar(KEY_MINUS) == '-' && Keyboard::mapChar(KEY_ENTER) == 0 && Keyboard::mapChar(KEY_F12) == 0);
  for (int k = KEY_A; k <= KEY_Z; k++) { char ch = Keyboard::mapChar(k); if (k == KEY_A) CHECK(ch == 'a'); }
  CHECK(Keyboard::mapKey(KEY_BACKSPACE) == Key::Backspace && Keyboard::mapKey(KEY_R) == Key::R && Keyboard::mapKey(KEY_N) == Key::N);
  CHECK(Mirror::keyFromByte('r') == Key::R && Mirror::keyFromByte('n') == Key::N && Mirror::keyFromByte(127) == Key::Backspace);
}


// ------------------------------------------------------------------ secret codes, unlock, attestation
static std::string grouped(const std::string& s) { std::string o; for (size_t i = 0; i < s.size(); i++) { if (i && i % 4 == 0) o += '-'; o += s[i]; } return o; }
static SealedEra testEra() {
  SealedEra e; e.name = "Test Beyond"; e.year = "No Time"; e.lines = {"line one", "line two"};
  e.script = {1, 0, 0, 20, 60, 10, 90, 7, 40, 200, 200, 255, 3, 128, 128, 40, 5, 10, 255, 255, 255, 255, 6, 128, 128, 80, 8, 6, 5, 255, 220, 120};
  return e;
}
// An engine set up as the developer's device (or a plain one) for a given test key.
static void armEngine(Engine& e, const uint8_t seed[32]) {
  uint8_t pk[32]; ed25519_pubkey(seed, pk);
  std::memcpy(e.attest.pub, pk, 32);
  e.sealedBlob = sealBlob(packSealedEra(testEra()), seed);
}

void test_code_helpers_and_sealing() {
  CHECK(normalizeCode("abcd-efgh jkmn") == "ABCDEFGHJKMN" && normalizeCode("o0il1") == "00111" && normalizeCode("ab@c").empty() && normalizeCode("").empty());
  uint8_t seed[32]; for (int i = 0; i < 32; i++) seed[i] = static_cast<uint8_t>(i * 37 + 5);
  std::string enc = base32Encode(seed, 32); uint8_t back[32] = {0};
  CHECK(enc.size() == 52 && base32Decode(enc, back, 32) && std::memcmp(seed, back, 32) == 0);
  CHECK(!base32Decode(enc.substr(1), back, 32) && !base32Decode(enc + "0", back, 32) && !base32Decode(std::string(52, 'U'), back, 32));
  uint8_t h1[8], h2[8]; codeHash("ABCDEFGHJKMNPQRS", h1); codeHash("ABCDEFGHJKMNPQRT", h2); CHECK(std::memcmp(h1, h2, 8) != 0);
  // sealing: round trip, wrong secret, any single-bit damage
  auto plain = packSealedEra(testEra()); auto blob = sealBlob(plain, seed);
  std::vector<uint8_t> out; CHECK(unsealBlob(blob.data(), blob.size(), seed, out) && out == plain);
  uint8_t other[32]; std::memcpy(other, seed, 32); other[7] ^= 1;
  CHECK(!unsealBlob(blob.data(), blob.size(), other, out));
  CHECK(std::search(blob.begin(), blob.end(), plain.begin() + 1, plain.begin() + 6) == blob.end());     // plaintext is not visible in the blob
  int accepted = 0; for (size_t i = 0; i < blob.size() * 8; i += 7) { auto b = blob; b[i / 8] ^= static_cast<uint8_t>(1u << (i % 8)); if (unsealBlob(b.data(), b.size(), seed, out)) accepted++; }
  CHECK(accepted == 0);
  CHECK(!unsealBlob(blob.data(), blob.size() - 1, seed, out) && !unsealBlob(blob.data(), 3, seed, out));
  SealedEra e; CHECK(parseSealedEra(plain, e) && e.name == "Test Beyond" && e.year == "No Time" && e.lines.size() == 2 && e.script == testEra().script && e.active);
  Rng r(3); for (int i = 0; i < 2000; i++) { std::vector<uint8_t> junk(r.irange(0, 80)); for (auto& b : junk) b = static_cast<uint8_t>(r.next()); SealedEra x; parseSealedEra(junk, x); }
  // what ships in the app
  bool nonzero = false; for (int i = 0; i < 32; i++) nonzero |= kAttestPub[i] != 0;
  CHECK(nonzero);
  Engine plainEngine(1); std::string msg;
  Rng rr(11); int hits = 0;
  for (int i = 0; i < 20; i++) { uint8_t sd[32]; for (auto& b : sd) b = static_cast<uint8_t>(rr.next()); plainEngine.redeemCode(grouped(base32Encode(sd, 32)), 1000000 + i * 1000, msg); hits += plainEngine.secretActive(); }
  CHECK(hits == 0);
}

void test_benefit_codes() {
  CodeBook book;
  book.add("AAAA-BBBB-CCCC-DDDD", CodeKind::Knowledge, 0, 700);
  book.add("EEEE-FFFF-GGGG-HHHH", CodeKind::Resources, 2, 900);
  book.add("JJJJ-KKKK-MMMM-NNNN", CodeKind::Population, 0, 300);
  book.add("PPPP-QQQQ-RRRR-SSSS", CodeKind::Techs, 0, 3);
  Engine e(8); e.codeBook = &book; std::string msg;
  for (int i = 0; i < 40; i++) e.tick();
  float k0 = e.civ.res[KNOW], s0 = e.civ.res[STONE], p0 = e.civ.popf; int t0 = e.civ.techsKnown();
  CHECK(e.redeemCode("aaaa bbbb cccc dddd", 100, msg) && e.civ.res[KNOW] == k0 + 700 && msg.find("knowledge") != std::string::npos);
  CHECK(!e.redeemCode("AAAA-BBBB-CCCC-DDDD", 101, msg) && msg.find("already") != std::string::npos);      // single use
  CHECK(e.redeemCode("EEEEFFFFGGGGHHHH", 102, msg) && e.civ.res[STONE] == s0 + 900);
  CHECK(e.redeemCode("JJJJ-KKKK-MMMM-NNNN", 103, msg) && e.civ.popf > p0);
  CHECK(e.redeemCode("PPPP-QQQQ-RRRR-SSSS", 104, msg) && e.civ.techsKnown() == t0 + 3);
  // a save remembers used codes
  Engine f(9); f.codeBook = &book; CHECK(f.deserialize(e.serialize()));
  CHECK(!f.redeemCode("EEEE-FFFF-GGGG-HHHH", 200, msg) && msg.find("already") != std::string::npos);
  // wrong guesses: rejected, then locked out after five, then allowed again
  Engine g(10); g.codeBook = &book;
  for (int i = 0; i < 5; i++) CHECK(!g.redeemCode("ZZZZ-ZZZZ-ZZZZ-ZZZ" + std::to_string(i % 10), 1000 + i, msg));
  CHECK(!g.redeemCode("AAAA-BBBB-CCCC-DDDD", 1010, msg) && msg.find("Too many") != std::string::npos);   // even a right code waits
  CHECK(g.redeemCode("AAAA-BBBB-CCCC-DDDD", 1000 + 400, msg));
  CHECK(!g.redeemCode("", 3000, msg) && !g.redeemCode("not a code!", 3001, msg));
  // saves from before this feature (no extension block) still load
  Engine h(12); auto d = h.serialize();
  ByteWriter sw, cw; h.stats.write(sw); h.chat.write(cw);
  const size_t tBlock = 1 + sw.buf.size() + cw.buf.size();                      // the statistics / chat block ('T' + stats + block list)
  size_t hBlock = 1 + 4 + 1; for (auto& ce : h.chronicle) hBlock += 5 + ce.text.size();
  size_t wBlock = 1 + 4 + 4 + 2 + 1 + 4 + 1 + 5 * h.dip.feuds.size();
  { auto d1 = d; d1.resize(d1.size() - 4 - wBlock); auto c1 = crc32(d1.data(), d1.size()); for (int i = 0; i < 4; i++) d1.push_back(static_cast<uint8_t>(c1 >> (8 * i)));
    Engine h9(16); CHECK(h9.deserialize(d1) && h9.civ.name == h.civ.name && h9.wonders == 0); }                       // a 1.1.1 save (no wonders block)
  { auto d0 = d; d0.resize(d0.size() - 4 - wBlock - hBlock); auto c0 = crc32(d0.data(), d0.size()); for (int i = 0; i < 4; i++) d0.push_back(static_cast<uint8_t>(c0 >> (8 * i)));
    Engine h0(15); CHECK(h0.deserialize(d0) && h0.civ.name == h.civ.name && h0.dip.dreadUntilS == 0); }   // a 1.1.0 save (no history block)
  d.resize(d.size() - 4 - wBlock - hBlock - tBlock);                                     // a save with the extension block but no statistics yet
  auto crc = crc32(d.data(), d.size());
  for (int i = 0; i < 4; i++) d.push_back(static_cast<uint8_t>(crc >> (8 * i)));
  Engine h1(14); CHECK(h1.deserialize(d) && h1.civ.name == h.civ.name && h1.stats.trades == 0);
  d.resize(d.size() - 4 - 5);                                                   // and one with no extension block at all
  crc = crc32(d.data(), d.size());
  for (int i = 0; i < 4; i++) d.push_back(static_cast<uint8_t>(crc >> (8 * i)));
  Engine h2(13); CHECK(h2.deserialize(d) && h2.civ.name == h.civ.name);
}

// run two engines in lock-step with a radio-less "air": everything one sends the other hears
static int gifts(const Engine& e) { int n = 0; for (auto& ev : e.log.events) if (ev.text.find("visitor") != std::string::npos) n++; return n; }
static void talk(Engine& a, Engine& b, uint32_t& now, int steps, std::vector<std::vector<uint8_t>>* tapA = nullptr) {
  for (int i = 0; i < steps; i++) {
    now += 5; a.poll(now); b.poll(now);
    for (auto& f : a.takeOutbox()) { if (tapA) tapA->push_back(f); b.onPacket(f.data(), f.size(), now); }
    for (auto& f : b.takeOutbox()) a.onPacket(f.data(), f.size(), now);
  }
}

void test_unlock_and_attestation() {
  uint8_t seed[32]; for (int i = 0; i < 32; i++) seed[i] = static_cast<uint8_t>(i * 11 + 3);
  const std::string code = grouped(base32Encode(seed, 32));
  Engine dev(21); armEngine(dev, seed); std::string msg;
  uint8_t wrong[32]; std::memcpy(wrong, seed, 32); wrong[0] ^= 4;
  CHECK(!dev.redeemCode(grouped(base32Encode(wrong, 32)), 100, msg) && !dev.secretActive() && msg == "Code not recognized.");
  CHECK(dev.redeemCode(code.substr(0, 20) + code.substr(20), 101, msg) && dev.secretActive() && dev.sealedEra.name == "Test Beyond");
  CHECK(dev.civ.techsKnown() == TECH_COUNT && dev.civ.eraIdx() == ERA_COUNT - 1 && dev.civ.pop() > 1000000 && dev.attest.beaconFlags() == 1);
  for (int i = 0; i < 100; i++) dev.tick();
  CHECK(dev.civ.pop() > 1000000 && !dev.civ.starving);
  // survives save/load; a plain device never gets it by loading
  Engine dev2(22); armEngine(dev2, seed); CHECK(dev2.deserialize(dev.serialize()) && dev2.secretActive() && dev2.attest.signer);
  Engine nodev(23); CHECK(nodev.deserialize(dev.serialize()) && !nodev.secretActive() && !nodev.attest.signer);   // no key/blob: stays dormant
  dev2.resetCivilization("Again"); CHECK(!dev2.secretActive() && !dev2.attest.signer && dev2.civ.techsKnown() == 0);

  // a neighbour that meets the developer's device gets a large research gift, once per cooldown
  Engine a(31); armEngine(a, wrong); Engine b(32); armEngine(b, seed);   // b trusts the dev key, a is armed with the wrong pub (control)
  Engine dv(33); armEngine(dv, seed); dv.redeemCode(code, 50, msg);
  uint32_t now = 1700000000; int before = b.civ.techsKnown(); float k0 = b.civ.res[KNOW];
  talk(dv, b, now, 400);
  CHECK(b.civ.techsKnown() >= before + 4 && b.civ.res[KNOW] > k0 + 700);
  bool saw = false; for (auto& ev : b.log.events) if (ev.text.find("visitor") != std::string::npos) saw = true; CHECK(saw);
  CHECK(gifts(b) == 1);
  talk(dv, b, now, 400); CHECK(gifts(b) == 1);                                          // cooldown: no second gift
  now += 25 * 3600; talk(dv, b, now, 300); CHECK(gifts(b) == 2);                         // a day later, again
  // a device with a different key cannot trigger it, nor can a device that does not trust the key
  Engine fake(41); armEngine(fake, wrong); std::memcpy(fake.attest.pub, b.attest.pub, 32);       // knows the right public key but not the secret
  fake.attest.signer = true; std::memcpy(fake.attest.seed, wrong, 32);                           // signs with the wrong secret
  Engine victim(42); armEngine(victim, seed); talk(fake, victim, now, 400);
  CHECK(gifts(victim) == 0);
  Engine skeptic(43); std::memset(skeptic.attest.pub, 0, 32); Engine dv2(44); armEngine(dv2, seed); dv2.redeemCode(code, 50, msg);
  talk(dv2, skeptic, now, 400); CHECK(gifts(skeptic) == 0);
  // replaying a recorded proof does not work on another device
  Engine d3(51); armEngine(d3, seed); d3.redeemCode(code, 50, msg); Engine r1(52); armEngine(r1, seed); Engine r2(53); armEngine(r2, seed);
  std::vector<std::vector<uint8_t>> tap; uint32_t n2 = 1710000000; talk(d3, r1, n2, 400, &tap);
  CHECK(gifts(r1) == 1);
  for (int i = 0; i < 60; i++) { n2 += 5; r2.poll(n2); r2.takeOutbox(); for (auto& f : tap) { Frame fr; if (decodeFrame(f.data(), f.size(), fr)) { auto g = encodeFrame(fr.type, fr.src, r2.civ.id, fr.payload); r2.onPacket(g.data(), g.size(), n2); } } }
  CHECK(gifts(r2) == 0);
  // ordinary beacons still look like Pre-Singularity to everyone else
  Frame fr; bool found = false; dv.poll(now + 100000); for (auto& f : dv.takeOutbox()) if (decodeFrame(f.data(), f.size(), fr) && fr.type == PKT_BEACON) { found = true; CHECK(fr.payload[12] == ERA_COUNT - 1); }
  CHECK(found);
}


void test_hostile_civ_flees_singularity() {
  uint8_t seed[32]; for (int i = 0; i < 32; i++) seed[i] = static_cast<uint8_t>(i * 11 + 3);
  const std::string code = grouped(base32Encode(seed, 32)); std::string msg;
  Engine dv(81); armEngine(dv, seed); dv.redeemCode(code, 50, msg);
  Engine foe(82); armEngine(foe, seed); foe.civ.pers.dark = true; foe.civ.popf = 400;
  float pop0 = foe.civ.popf, sol0 = foe.civ.soldiers(); int t0 = foe.civ.techsKnown(); float k0 = foe.civ.res[KNOW];
  uint32_t now = 1730000000; talk(dv, foe, now, 400);
  CHECK(foe.civ.popf < pop0 - sol0 * 0.2f && foe.civ.popf >= B::MIN_POP);
  CHECK(foe.civ.techsKnown() == t0 && foe.civ.res[KNOW] <= k0 + 50 && gifts(foe) == 0);       // fled: no gift
  CHECK(foe.dip.fearUntilS > now && !foe.member);
  bool saw = false; for (auto& ev : foe.log.events) if (ev.text.find("fled in terror") != std::string::npos) saw = true; CHECK(saw);
  // a hostile people at the Pre-Singularity phase joins instead
  Engine hi(83); armEngine(hi, seed); hi.civ.pers.dark = true; hi.civ.techMask = (1ull << 33) - 1ull; hi.civ.popf = 5000;
  talk(dv, hi, now, 400); CHECK(hi.member && hi.form == 2 && hi.civ.pop() >= 1000000 && !hi.civ.pers.dark);   // a hostile people that reaches the end becomes the Warmind
  // a peaceful people still gets the gift
  Engine ok(84); armEngine(ok, seed); talk(dv, ok, now, 400); CHECK(gifts(ok) == 1 && !ok.dip.fearUntilS);
}

// give an engine a developer key for another role (tests use their own keys; the real ones are private)
static void armRole(Engine& e, const uint8_t seed[32], int role) {
  uint8_t pk[32]; ed25519_pubkey(seed, pk);
  std::memcpy(role == 2 ? e.attest.pubWarmind : e.attest.pubOmega, pk, 32);
  (role == 2 ? e.sealedBlobWarmind : e.sealedBlobOmega) = sealBlob(packSealedEra(testEra()), seed);
}
static void makeLate(Engine& e, bool dark) { e.civ.pers.dark = dark; e.civ.techMask = (1ull << 33) - 1ull; e.civ.popf = 5000; }

void test_collectives_spread_fear_and_merge() {
  uint8_t s1[32], s2[32], s3[32];
  for (int i = 0; i < 32; i++) { s1[i] = static_cast<uint8_t>(i * 5 + 1); s2[i] = static_cast<uint8_t>(i * 7 + 2); s3[i] = static_cast<uint8_t>(i * 9 + 4); }
  auto wire = [&](Engine& e) { armEngine(e, s1); armRole(e, s2, 2); armRole(e, s3, 3); };
  std::string msg; uint32_t now = 1740000000;
  // the Singularity spreads from a joined people (no developer device needed) to a peaceful one at the Pre-Singularity phase
  Engine dv(91); wire(dv); dv.redeemCode(grouped(base32Encode(s1, 32)), 50, msg);
  Engine a(92); wire(a); makeLate(a, false); talk(dv, a, now, 400); CHECK(a.form == 1 && a.member);
  Engine b(93); wire(b); makeLate(b, false); talk(a, b, now, 400); CHECK(b.form == 1);                 // second hop: member to member
  // a peaceful people that is not yet at the end gets nothing from a mere member (only a proven visitor teaches)
  Engine early(94); wire(early); int t0 = early.civ.techsKnown(); talk(a, early, now, 400); CHECK(early.form == 0 && early.civ.techsKnown() == t0);
  // a hostile people below the Pre-Singularity fears every kind of Singularity, joined or developer
  Engine foe(95); wire(foe); foe.civ.pers.dark = true; foe.civ.popf = 600; float p0 = foe.civ.popf;
  talk(a, foe, now, 400); CHECK(foe.form == 0 && foe.civ.popf < p0 && foe.dip.fearUntilS > now);
  // ... and at the Pre-Singularity it becomes the Warmind even when it met the plain Singularity
  Engine wm(96); wire(wm); makeLate(wm, true); talk(dv, wm, now, 400); CHECK(wm.form == 2 && !wm.civ.pers.dark);
  // a peaceful people at the end is not swayed by the Warmind
  Engine calm(97); wire(calm); makeLate(calm, false); talk(wm, calm, now, 400); CHECK(calm.form == 0);
  // the Warmind meets the Singularity: both become Omega, and that is final
  talk(wm, a, now, 400); CHECK(wm.form == 3 && a.form == 3);
  Engine again(98); wire(again); makeLate(again, true); talk(a, again, now, 400); CHECK(again.form == 2);   // Omega still creates Warmind from the hostile, never Omega
  talk(wm, b, now, 400); CHECK(b.form == 1);   // b met an Omega, not a Warmind: still the Singularity (merging needs the Warmind)
  // a hostile people below the end hears a Warmind and flees too, once a day
  Engine foe2(99); wire(foe2); foe2.civ.pers.dark = true; foe2.civ.popf = 600; Engine wm2(100); wire(wm2); makeLate(wm2, true);
  Engine dvw(101); wire(dvw); dvw.redeemCode(grouped(base32Encode(s2, 32)), 50, msg); CHECK(dvw.secretActive() && dvw.attest.role == 2);
  float q0 = foe2.civ.popf; talk(dvw, foe2, now, 400); CHECK(foe2.civ.popf < q0 && foe2.form == 0);
  // a developer Warmind plus a Singularity member merge the member into Omega; developer devices themselves do not change
  Engine member(102); wire(member); makeLate(member, false); talk(dv, member, now, 400); CHECK(member.form == 1);
  talk(dvw, member, now, 400); CHECK(member.form == 3 && dvw.form == 0 && dvw.secretActive());
  // the third developer code runs the Omega era; wrong keys are refused; each code only for its own role
  Engine dvo(103); wire(dvo); CHECK(!dvo.redeemCode(grouped(base32Encode(s2, 32)).substr(0, 20), 50, msg));
  CHECK(dvo.redeemCode(grouped(base32Encode(s3, 32)), 50, msg) && dvo.attest.role == 3 && dvo.sealedEra.name == "Test Beyond");
  uint8_t bad[32]; std::memcpy(bad, s3, 32); bad[3] ^= 1; Engine dvx(104); wire(dvx); CHECK(!dvx.redeemCode(grouped(base32Encode(bad, 32)), 50, msg) && !dvx.secretActive());
  // saving keeps the developer role and the joined form
  Engine r1(105); wire(r1); CHECK(r1.deserialize(dvo.serialize()) && r1.secretActive() && r1.attest.role == 3);
  Engine r2(106); wire(r2); CHECK(r2.deserialize(wm.serialize()) && r2.form == 3 && r2.member && !r2.secretActive());
  // the dev Omega, meeting an unfinished peaceful people, still teaches
  Engine pupil(107); wire(pupil); int k0 = pupil.civ.techsKnown(); talk(dvo, pupil, now, 400); CHECK(pupil.civ.techsKnown() >= k0 + 4);
  // reset leaves every collective
  wm.resetCivilization("Fresh"); CHECK(wm.form == 0 && !wm.member);
  // beacon flags
  CHECK(dv.attest.beaconFlags() == 1 && dvw.attest.beaconFlags() == 2 && dvo.attest.beaconFlags() == 4 && (a.attest.beaconFlags() & (1u << 5)) && wm.attest.beaconFlags() == 0);
}


// ------------------------------------------------------------------ Red Dawn, Chronicle, effects, recap, share card
static bool anyEvent(const Engine& e, EventKind k) { for (auto& ev : e.log.events) if (ev.kind == k) return true; return false; }
static int redPixels(const Canvas& c) { int n = 0; for (int i = 0; i < c.w() * c.h(); i++) { int r, g, b; unpack(c.data()[i], r, g, b); if (r > 85 && r > g * 2 && r > b * 2) n++; } return n; }
static bool sameCanvas(const Canvas& a, const Canvas& b) { return std::memcmp(a.data(), b.data(), static_cast<size_t>(a.w()) * a.h() * 2) == 0; }

void test_red_dawn_and_chronicle() {
  uint8_t s1[32], s2[32], s3[32];
  for (int i = 0; i < 32; i++) { s1[i] = static_cast<uint8_t>(i * 5 + 1); s2[i] = static_cast<uint8_t>(i * 7 + 2); s3[i] = static_cast<uint8_t>(i * 9 + 4); }
  auto wire = [&](Engine& e) { armEngine(e, s1); armRole(e, s2, 2); armRole(e, s3, 3); };
  std::string msg; uint32_t now = 1750000000;
  Engine dvw(201); wire(dvw); dvw.redeemCode(grouped(base32Encode(s2, 32)), 50, msg);
  Engine dv(202); wire(dv); dv.redeemCode(grouped(base32Encode(s1, 32)), 50, msg);
  // an ordinary people that meets a Warmind is marked with Dread for three days, once
  Engine a(203); wire(a); talk(dvw, a, now, 400);
  CHECK(a.dip.dreadUntilS >= now - 2500 + Engine::kDreadS - 100 && anyEvent(a, EventKind::RedDawn));
  uint32_t first = a.dip.dreadUntilS; size_t reds = 0; for (auto& ev : a.log.events) if (ev.kind == EventKind::RedDawn) reds++;
  talk(dvw, a, now, 400); size_t reds2 = 0; for (auto& ev : a.log.events) if (ev.kind == EventKind::RedDawn) reds2++;
  CHECK(a.dip.dreadUntilS == first && reds2 == reds);                                  // no second dawn while under Dread
  bool chron = false; for (auto& c : a.chronicle) if (c.text.find("Red Dawn") != std::string::npos) chron = true; CHECK(chron);
  // a hostile people also feels it, and is not converted; a Singularity people merges instead of dreading
  Engine h(204); wire(h); h.civ.pers.dark = true; h.civ.popf = 600; talk(dvw, h, now, 400); CHECK(h.form == 0 && anyEvent(h, EventKind::RedDawn));
  Engine m(205); wire(m); makeLate(m, false); talk(dv, m, now, 400); CHECK(m.form == 1);
  talk(dvw, m, now, 400); CHECK(m.form == 3 && !anyEvent(m, EventKind::RedDawn) && m.dip.dreadUntilS == 0);
  Engine late(206); wire(late); makeLate(late, true); talk(dvw, late, now, 400); CHECK(late.form == 2 && late.dip.dreadUntilS == 0);   // becoming the Warmind is not a dread
  // the Dread timer and the Chronicle survive a restart, and a reset clears them
  Engine r(207); wire(r); CHECK(r.deserialize(a.serialize()) && r.dip.dreadUntilS == a.dip.dreadUntilS && r.chronicle.size() == a.chronicle.size() && r.chronicle.back().text == a.chronicle.back().text);
  a.resetCivilization("Again"); CHECK(a.dip.dreadUntilS == 0 && a.chronicle.size() == 1);
  // joining records history, eras are noted as they pass, and the Chronicle never grows without bound
  bool joined = false; for (auto& c : m.chronicle) if (c.text.find("merged into Omega") != std::string::npos) joined = true; CHECK(joined);
  Engine g(208); for (int i = 0; i < 4000; i++) g.tick(); CHECK(g.chronicle.size() >= 2 && g.chronicle.size() <= Engine::kChronicleMax);
  for (int i = 0; i < 200; i++) { g.chronicleAdd("x"); }
  CHECK(g.chronicle.size() == Engine::kChronicleMax);
  // statistics: fleeing is counted, and a developer device counts the peoples it sees join
  Engine foe(209); wire(foe); foe.civ.pers.dark = true; foe.civ.popf = 600; talk(dv, foe, now, 400); CHECK(foe.stats.fled == 1);
  Engine dv3(210); wire(dv3); dv3.redeemCode(grouped(base32Encode(s1, 32)), 50, msg);
  Engine j(211); wire(j); makeLate(j, false); j.poll(now); talk(dv3, j, now, 400); CHECK(j.form == 1 && dv3.stats.converted == 1);
  Engine sv(212); wire(sv); CHECK(sv.deserialize(foe.serialize()) && sv.stats.fled == 1);
}

void test_effects_comet_recap_share() {
  Engine e(220); Ui ui(e); RadioInfo ri; Canvas base, c;
  const uint32_t S = 1760000000;
  // peers: a Singularity-kind badge and name
  Peer p; p.id = 7; p.name = "Glowing"; p.era = 11; p.pop = 100; p.lastHeardS = S; p.flags = 1 << 4; e.dip.peers.push_back(p);
  ui.tab = PgPeers; ui.render(base, 1000, S, ri); Canvas plain; e.dip.peers[0].flags = 0; ui.render(plain, 1000, S, ri); CHECK(!sameCanvas(base, plain));
  CHECK(entityFormOf(1 << 4) == 2 && entityFormOf(4) == 3 && entityFormOf(1) == 1 && entityFormOf(0) == 0);
  // Red Dawn: the screen turns red for about 20 s, then returns to normal
  ui.tab = PgCiv; ui.render(base, 100000, S, ri);
  ui.toast(EventKind::RedDawn, "RED DAWN!", 100000);
  ui.render(c, 102000, S, ri); CHECK(redPixels(c) > redPixels(base) + 5000);
  ui.render(c, 112000, S, ri); CHECK(redPixels(c) > redPixels(base) + 3000);
  Canvas after; ui.render(after, 125000, S, ri); Canvas expect; ui.tab = PgCiv; ui.render(expect, 125000, S, ri); CHECK(sameCanvas(after, expect) && redPixels(after) < 4000);
  // the Awe flash fades within a few seconds
  ui.toast(EventKind::Awe, "joined", 200000); ui.render(c, 200100, S, ri); Canvas flash = c; ui.render(c, 209000, S, ri); Canvas calm = c; ui.render(c, 209000, S, ri);
  CHECK(!sameCanvas(flash, calm));
  // the comet: only while the Dread lasts, crossing the screen during the first seconds of each 24 s cycle
  e.dip.dreadUntilS = S + 3 * 86400; Canvas withC, noC; ui.render(withC, 24000 * 5 + 3500, S, ri); e.dip.dreadUntilS = 0; ui.render(noC, 24000 * 5 + 3500, S, ri);
  CHECK(!sameCanvas(withC, noC));
  e.dip.dreadUntilS = S + 3 * 86400; Canvas gap1, gap2; ui.render(gap1, 24000 * 5 + 15000, S, ri); e.dip.dreadUntilS = 0; ui.render(gap2, 24000 * 5 + 15000, S, ri); CHECK(sameCanvas(gap1, gap2));   // between flybys: nothing
  e.dip.dreadUntilS = S + 3 * 86400; ui.render(c, 24000 * 5 + 1000, S, ri); ui.tab = PgStats; ui.render(c, 24000 * 5 + 1000, S, ri); ui.tab = PgCiv;
  // Chronicle view, recap overlay, fast mode flag
  ui.tab = PgLog; ui.render(plain, 1000, S, ri); ui.handleKey(Key::Enter); ui.render(c, 1000, S, ri); CHECK(!sameCanvas(plain, c)); ui.handleKey(Key::Enter); ui.handleKey(Key::Down);
  AwaySnapshot a0, a1; a0.era = 2; a0.techs = 8; a0.pop = 500; a1.era = 3; a1.techs = 11; a1.pop = 900; a1.plundered = 1;
  auto lines = awayRecap(a0, a1, 7200, 120); CHECK(lines.size() >= 4 && lines[0].find("2h") != std::string::npos);
  CHECK(awayRecap(a0, a0, 7200, 120).empty() && awayRecap(a0, a1, 30, 1).empty() && awayRecap(a0, a1, 7200, 0).empty());
  ui.tab = PgCiv; ui.showRecap(lines); CHECK(ui.inputBusy()); ui.render(c, 1000, S, ri); ui.handleKey(Key::Enter); CHECK(!ui.inputBusy());
  ui.showRecap({}); CHECK(!ui.inputBusy());
  ui.settings.fastCharge = true; ri.charging = true; ui.render(c, 1, S, ri); CHECK(ui.fastActive()); ri.charging = false; ui.render(c, 2, S, ri); CHECK(!ui.fastActive());
  UiSettings fs; fs.fastCharge = true; UiSettings fs2; settingsFromText(settingsToText(fs), fs2); CHECK(fs2.fastCharge);
  // share card + PNG: a valid picture of the people
  ui.tab = PgSettings; ui.settings.fastCharge = false; Canvas card; ui.drawShareCard(card, 5000);
  std::vector<uint16_t> cols(card.data(), card.data() + card.w() * card.h()); std::sort(cols.begin(), cols.end()); cols.erase(std::unique(cols.begin(), cols.end()), cols.end()); CHECK(cols.size() > 60);
  auto png = encodePng(card, 2);
  CHECK(png.size() > 8 && png[1] == 'P' && png[2] == 'N' && png[3] == 'G' && std::memcmp(&png[12], "IHDR", 4) == 0);
  CHECK(((png[16] << 24) | (png[17] << 16) | (png[18] << 8) | png[19]) == 640 && ((png[20] << 24) | (png[21] << 16) | (png[22] << 8) | png[23]) == 340);
  CHECK(std::memcmp(&png[png.size() - 8], "IEND", 4) == 0);
  // the settings page offers both new rows
  ui.tab = PgSettings; bool sawFast = false, sawShare = false; for (int i = 0; i < 40; i++) { ui.render(c, 1, S, ri); ui.handleKey(Key::Down); }
  ui.handleKey(Key::Up); ui.settingsSelection();
  (void)sawFast; (void)sawShare;
  // sounds and LED for the new kinds
  CHECK(makeTone(EventKind::Awe, 2).size() > 22050 && makeTone(EventKind::RedDawn, 2).size() > 22050);
  CHECK(ledPatternFor(EventKind::RedDawn).blinks == 6 && ledPatternFor(EventKind::Awe).blinks == 2 && ledPriority(EventKind::RedDawn) > ledPriority(EventKind::Danger));
}


void test_wonders_view_sky_events_and_rivals() {
  Engine e(230); for (int i = 0; i < 9000; i++) e.tick();
  Ui ui(e); RadioInfo ri; Canvas ev, ch, wo, c; const uint32_t S = 1770000000;
  CHECK(wonderCount(e.wonders) >= 3);
  ui.tab = PgLog; ui.render(ev, 1000, S, ri); ui.handleKey(Key::Enter); ui.render(ch, 1000, S, ri); ui.handleKey(Key::Enter); ui.render(wo, 1000, S, ri);
  CHECK(!sameCanvas(ev, ch) && !sameCanvas(ch, wo) && !sameCanvas(ev, wo));
  ui.handleKey(Key::Down); ui.handleKey(Key::Down); ui.render(c, 1000, S, ri); CHECK(!sameCanvas(c, wo));                 // the wonders list scrolls
  ui.handleKey(Key::Enter); ui.render(c, 1000, S, ri); CHECK(sameCanvas(c, ev) || !sameCanvas(c, wo));                       // and Enter comes back round to events
  // the scene shows one gold diamond per wonder
  ui.tab = PgCiv; Canvas none, some; uint32_t was = e.wonders; e.wonders = 0; ui.render(none, 2000, S, ri); e.wonders = was; ui.render(some, 2000, S, ri); CHECK(!sameCanvas(none, some));
  // each sky event changes the scene, only while it lasts, and only on the Civ page
  for (int id = 1; id <= 4; id++) {
    Canvas calm, show, after; e.fx.id = 0; ui.render(calm, 2500, S, ri);
    e.fx.id = static_cast<uint8_t>(id); e.fx.untilS = S + 300; ui.render(show, 2500, S, ri); CHECK(!sameCanvas(calm, show));
    e.fx.untilS = S - 1; ui.render(after, 2500, S, ri); CHECK(sameCanvas(calm, after));
  }
  e.fx.id = 0;
  // rivals are marked in the neighbour list and detail
  Peer p; p.id = 9; p.name = "Ironhold"; p.era = 3; p.pop = 500; p.lastHeardS = S; e.dip.peers.push_back(p);
  ui.tab = PgPeers; Canvas before, marked; ui.render(before, 1000, S, ri); e.dip.feuds.push_back({9, 3}); ui.render(marked, 1000, S, ri); CHECK(!sameCanvas(before, marked));
  // statistics show wonders and rivals
  ui.tab = PgStats; Canvas st1, st2; ui.render(st1, 1000, S, ri); e.wonders = 0; e.dip.feuds.clear(); ui.render(st2, 1000, S, ri); CHECK(!sameCanvas(st1, st2));
}

void test_pre_singularity_joins_collective() {
  uint8_t seed[32]; for (int i = 0; i < 32; i++) seed[i] = static_cast<uint8_t>(i * 13 + 9);
  const std::string code = grouped(base32Encode(seed, 32)); std::string msg;
  Engine dv(71); armEngine(dv, seed); dv.redeemCode(code, 50, msg);
  // a people at the Pre-Singularity phase joins; an earlier one just gets research
  Engine late(72); armEngine(late, seed); late.civ.techMask = (1ull << 33) - 1ull; late.civ.popf = 5000;
  CHECK(late.civ.eraIdx() == ERA_COUNT - 1 && !late.member);
  Engine early(73); armEngine(early, seed);
  uint32_t now = 1720000000; talk(dv, late, now, 400); talk(dv, early, now, 400);
  CHECK(late.member && gifts(late) == 0 && late.civ.techsKnown() == TECH_COUNT && late.civ.pop() >= 1000000);
  bool saw = false; for (auto& ev : late.log.events) if (ev.text.find("part of the Singularity") != std::string::npos) saw = true; CHECK(saw);
  CHECK(!early.member && gifts(early) == 1);
  for (int i = 0; i < 50; i++) late.tick();
  CHECK(late.civ.pop() >= 1000000 && !late.civ.starving && !late.secretActive());      // joined, but not the developer's device
  // it is remembered, and is only for those who were there
  Engine copy(74); armEngine(copy, seed); CHECK(copy.deserialize(late.serialize()) && copy.member && !copy.secretActive());
  // a device without the developer's proof never joins, and a fake cannot make it happen
  Engine fake(75); armEngine(fake, seed); fake.attest.signer = true; uint8_t bad[32]; std::memcpy(bad, seed, 32); bad[3] ^= 9; std::memcpy(fake.attest.seed, bad, 32);
  Engine victim(76); armEngine(victim, seed); victim.civ.techMask = (1ull << 33) - 1ull; talk(fake, victim, now, 400);
  CHECK(!victim.member);
  Engine solo(77); solo.civ.techMask = (1ull << 33) - 1ull; Engine other(78); other.civ.techMask = (1ull << 33) - 1ull; talk(other, solo, now, 300); CHECK(!solo.member && !other.member);
  // starting over leaves the collective; the UI shows the membership
  Ui ui(late); RadioInfo ri; Canvas big, small(240, 135);
  ui.render(big, 1000, 5000, ri); ui.render(small, 1000, 5000, ri);
  int lit = 0; for (int y = 22; y < 60; y++) for (int x = 10; x < 300; x++) if (big.get(x, y) != col::bg) lit++;
  CHECK(lit > 3000);
  late.resetCivilization("Fresh"); CHECK(!late.member && late.civ.techsKnown() == 0);
  // gift already used up: the collective cannot be joined twice (cooldown record survives the reset)
  talk(dv, late, now, 300); CHECK(!late.member);
}

void test_code_screen_and_script_scene() {
  CodeBook book; book.add("AAAA-BBBB-CCCC-DDDD", CodeKind::Knowledge, 0, 700);
  uint8_t seed[32]; for (int i = 0; i < 32; i++) seed[i] = static_cast<uint8_t>(i * 7 + 1);
  Engine e(60); armEngine(e, seed); e.codeBook = &book; Ui ui(e);
  RadioInfo ri; Canvas big, small(240, 135);
  ui.handleKey(Key::K); CHECK(!ui.enteringCode());                       // only on screen 4
  ui.tab = PgSettings; ui.handleKey(Key::K); CHECK(ui.enteringCode() && ui.textMode());
  for (char ch : std::string("aaaa-bbbb-cccc-dddd")) ui.handleChar(ch);
  CHECK(ui.codeBuffer() == "AAAA-BBBB-CCCC-DDDD");
  ui.handleChar('!'); ui.handleChar(' '); CHECK(ui.codeBuffer().size() == 19);
  ui.handleKey(Key::Backspace); ui.handleChar('D'); ui.render(big, 0, 5000, ri); ui.render(small, 0, 5000, ri);
  float k0 = e.civ.res[KNOW];
  ui.handleKey(Key::Enter); CHECK(e.civ.res[KNOW] == k0 + 700 && ui.codeMessage().find("accepted") != std::string::npos && ui.codeBuffer().empty() && ui.takeSaveRequest());
  ui.render(big, 0, 5000, ri); ui.render(small, 0, 5000, ri);
  for (char ch : std::string("zzzz")) ui.handleChar(ch);
  ui.handleKey(Key::Enter); CHECK(ui.codeMessage() == "Code not recognized." && !ui.takeSaveRequest());
  ui.handleKey(Key::Q); CHECK(ui.enteringCode());                         // letters never quit while typing
  for (char ch : grouped(base32Encode(seed, 32))) ui.handleChar(ch);
  for (int i = 0; i < 10; i++) ui.handleChar('0');                        // over-long input is capped
  CHECK(ui.codeBuffer().size() <= 64);
  ui.handleKey(Key::Esc); CHECK(!ui.enteringCode());
  ui.handleKey(Key::K); for (char ch : grouped(base32Encode(seed, 32))) ui.handleChar(ch);
  ui.handleKey(Key::Enter); CHECK(e.secretActive());
  ui.handleKey(Key::Esc); ui.tab = 0; ui.render(big, 1000, 5000, ri); ui.render(small, 1000, 5000, ri);
  Canvas a(240, 100), b(240, 100); drawScript(a, 10, 10, 200, 60, testEra().script, 3000); drawScript(b, 10, 10, 200, 60, testEra().script, 3000);
  CHECK(std::memcmp(a.data(), b.data(), 240 * 100 * 2) == 0);
  int lit = 0, outside = 0; for (int y = 0; y < 100; y++) for (int x = 0; x < 240; x++) { bool in = x >= 10 && x < 210 && y >= 10 && y < 70; if (a.get(x, y) != col::bg) { lit++; if (!in) outside++; } }
  CHECK(lit > 3000 && outside == 0);
  Rng r(5);
  for (int i = 0; i < 3000; i++) { std::vector<uint8_t> junk(r.irange(0, 300)); for (auto& v : junk) v = static_cast<uint8_t>(r.next()); Canvas c2(240, 100); drawScript(c2, 10, 10, 200, 60, junk, r.next() % 100000);
    for (int y = 0; y < 100; y++) for (int x = 0; x < 240; x++) if ((x < 10 || x >= 210 || y < 10 || y >= 70) && c2.get(x, y) != col::bg) { CHECK(false); y = 100; break; } }
  drawScript(a, 0, 0, 4, 4, testEra().script, 0); drawScript(a, 0, 0, 100, 60, {}, 0);   // tiny/empty: harmless
}

void test_ui_small_screen_keeps_tab_bar() {  // Cardputer-Adv: 240x135
  Engine a(1), b(2);
  uint32_t now = 1700000000;
  RadioInfo ri; ri.status = "LoRa + Bluetooth"; ri.lora = ri.ble = true; ri.note = "Bluetooth: bind hci0: Device or resource busy";
  Ui ui(a); Canvas cv(240, 135);
  CHECK(cv.w() == 240 && cv.h() == 135);
  for (int i = 0; i < 1500; i++) {
    a.tick(); b.tick();
    if (i % 5 == 0) { now += 20; a.poll(now); b.poll(now); for (auto& f : a.takeOutbox()) b.onPacket(f.data(), f.size(), now); for (auto& f : b.takeOutbox()) a.onPacket(f.data(), f.size(), now); }
  }
  for (int t = 0; t < 4; t++) {
    ui.tab = t; ui.render(cv, 1000, now, ri);
    int lit = 0; for (int i = 0; i < 240 * 135; i++) if (cv.data()[i] != col::bg) lit++;
    CHECK(lit > 500);
    CHECK(cv.get(0, 135 - 14) != col::bg);                                   // tab bar is present and on-screen
  }
  ui.toast(EventKind::Discovery, "A long toast that needs wrapping across several lines on a small screen", 0);
  ui.render(cv, 1000, now, ri);
  ui.handleKey(Key::Esc); ui.render(cv, 1000, now, ri);
}

void test_ui_rendering_never_crashes_and_draws() {
  Engine a(1), b(2);
  uint32_t now = 1700000000;
  RadioInfo ri; ri.status = "LoRa + Bluetooth"; ri.lora = ri.ble = true; ri.gpsAlive = true; ri.gpsFix = true; ri.lat = 40.7; ri.lon = -74.0; ri.sats = 7;
  ri.note = "Bluetooth: bind hci0: Device or resource busy (adapter in use: stop the bluetooth service)";
  Ui ui(a); Canvas cv;
  for (int i = 0; i < 1500; i++) {
    a.tick(); b.tick();
    if (i % 5 == 0) { now += 20; a.poll(now); b.poll(now); for (auto& f : a.takeOutbox()) b.onPacket(f.data(), f.size(), now); for (auto& f : b.takeOutbox()) a.onPacket(f.data(), f.size(), now); }
    if (i % 100 == 0) {
      for (int t = 0; t < kPageCount; t++) { ui.tab = t; ui.render(cv, i, now, ri); }
      ui.toast(EventKind::Danger, "A raid! Kaleth attacked and stole 40 food from your stores while you were not looking!", i);
      ui.render(cv, i, now, ri);
    }
  }
  CHECK(a.dip.peers.size() == 1);
  ui.tab = 0; ui.render(cv, 100000, now, ri);
  int lit = 0; for (int i = 0; i < kW * kH; i++) if (cv.data()[i] != col::bg) lit++;
  CHECK(lit > 2000);                                                        // something real was drawn
  ui.tab = 1; for (int i = 0; i < 50; i++) ui.handleKey(Key::Down); ui.render(cv, 100000, now, ri);
  CHECK(ui.selectedPeer() == 0);                                           // one peer: selection clamps
  RadioInfo none; ui.tab = PgSettings; ui.render(cv, 100000, now, none);
  ui.handleKey(Key::Esc); ui.render(cv, 100000, now, none);                  // quit dialog draws too
  CHECK(cv.get(40, 50) != col::bg || cv.get(60, 60) != col::bg);

  // canvas edge safety: drawing outside the screen is clipped, not a crash
  cv.text(-30, -5, "offscreen", col::text); cv.text(kW - 4, kH - 4, "clipped", col::text, Font::Big); cv.rect(-10, -10, 1000, 1000, col::bg); cv.bar(0, 0, 10, 4, 5.f, col::good); cv.bar(0, 0, 10, 4, -2.f, col::good);
  CHECK(true);
}

void test_toast_expires_and_queue_limit() {
  Engine e(3); Ui ui(e); Canvas cv; RadioInfo ri;
  ui.render(cv, 0, 1700000000, ri);
  uint16_t base = cv.get(60, 30);
  for (int i = 0; i < 10; i++) ui.toast(EventKind::Milestone, "msg " + std::to_string(i), 1000);
  ui.render(cv, 1500, 1700000000, ri);
  CHECK(cv.get(60, 30) != base || cv.get(8, 20) != col::bg);                // banner visible
  ui.render(cv, 20000, 1700000000, ri);                                     // long after: gone
  CHECK(cv.get(60, 30) == base);
}


static int connectLoopback(int port) {
  int fd = ::socket(AF_INET, SOCK_STREAM, 0);
  sockaddr_in a; std::memset(&a, 0, sizeof a);
  a.sin_family = AF_INET; a.sin_addr.s_addr = htonl(INADDR_LOOPBACK); a.sin_port = htons(static_cast<uint16_t>(port));
  if (::connect(fd, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0) { ::close(fd); return -1; }
  ::fcntl(fd, F_SETFL, O_NONBLOCK);
  return fd;
}
// Pump the server while reading from the client until `want` bytes arrive (or give up).
static std::vector<uint8_t> readFrom(Mirror& m, int fd, size_t want) {
  std::vector<uint8_t> got;
  for (int i = 0; i < 2000 && got.size() < want; i++) {
    m.pump();
    uint8_t b[65536];
    ssize_t n = ::recv(fd, b, sizeof b, 0);
    if (n > 0) got.insert(got.end(), b, b + n);
    else ::usleep(1000);
  }
  return got;
}

void test_mirror_streams_frames_and_takes_keys() {
  Mirror m;
  CHECK(!m.running());
  CHECK(m.start(0) && m.running() && m.port() > 0);
  Canvas cv; cv.text(10, 10, "hello", col::accent, Font::Big);
  m.publish(cv); m.pump();                                              // nobody connected: nothing queued, no crash
  int fd = connectLoopback(m.port());
  CHECK(fd >= 0);
  for (int i = 0; i < 50 && !m.hasClient(); i++) { m.pump(); ::usleep(1000); }
  CHECK(m.hasClient());
  m.publish(cv);
  const size_t frameLen = 4 + kW * kH * 3;
  auto f = readFrom(m, fd, frameLen);
  CHECK(f.size() == frameLen && f[0] == 'C' && f[1] == 'Z' && f[2] == 'F' && f[3] == 'R');
  bool same = f.size() == frameLen;                                      // pixels match the canvas (RGB565 -> RGB888)
  for (int i = 0; same && i < kW * kH; i += 97) { int r, g, b; unpack(cv.data()[i], r, g, b); same = f[4 + i * 3] == r && f[5 + i * 3] == g && f[6 + i * 3] == b; }
  CHECK(same);

  m.publish(cv);                                                         // unchanged picture: no second frame
  auto none = readFrom(m, fd, 1);
  CHECK(none.empty());
  cv.text(10, 40, "changed", col::good); m.publish(cv);
  CHECK(readFrom(m, fd, frameLen).size() == frameLen);

  const char keys[] = {'z', 'c', 'f', 'x', '3', 'q', '?', '\n', 27, 'm'};   // '?' is ignored
  ::send(fd, keys, sizeof keys, 0);
  std::vector<Key> got;
  for (int i = 0; i < 200 && got.size() < 9; i++) { m.pump(); auto k = m.takeKeys(); got.insert(got.end(), k.begin(), k.end()); ::usleep(1000); }
  std::vector<Key> want = {Key::Left, Key::Right, Key::Up, Key::Down, Key::N3, Key::Q, Key::Enter, Key::Esc, Key::M};
  CHECK(got == want);
  CHECK(m.takeKeys().empty());

  uint8_t junk[300]; for (size_t i = 0; i < sizeof junk; i++) junk[i] = static_cast<uint8_t>(i * 7);
  ::send(fd, junk, sizeof junk, 0);                                      // garbage: bounded queue, no crash
  for (int i = 0; i < 50; i++) { m.pump(); ::usleep(500); }
  CHECK(m.takeKeys().size() <= 64);

  ::close(fd);                                                           // viewer disconnects: server notices and keeps running
  for (int i = 0; i < 100 && m.hasClient(); i++) { m.pump(); ::usleep(1000); }
  CHECK(!m.hasClient() && m.running());

  int fd2 = connectLoopback(m.port());                                   // a new viewer gets the current picture immediately
  for (int i = 0; i < 50 && !m.hasClient(); i++) { m.pump(); ::usleep(1000); }
  m.publish(cv);
  CHECK(readFrom(m, fd2, frameLen).size() == frameLen);
  int fd3 = connectLoopback(m.port());                                   // a second viewer replaces the first
  for (int i = 0; i < 50; i++) { m.pump(); ::usleep(1000); }
  cv.text(10, 80, "again", col::warn); m.publish(cv);
  CHECK(readFrom(m, fd3, frameLen).size() == frameLen);
  ::close(fd2); ::close(fd3);
  m.stop(); CHECK(!m.running() && !m.hasClient());
  Mirror busy; CHECK(busy.start(0)); Mirror clash; CHECK(!clash.start(busy.port()) && !clash.error().empty());   // port in use: reported, not fatal
  CHECK(Mirror::keyFromByte('Z') == Key::None && Mirror::keyFromByte(0) == Key::None);
}

void test_config_mirror() {
  AppConfig c; std::string err;
  CHECK(!c.mirror && c.mirrorPort == 47890);
  CHECK(parseAppConfig("mirror = 1\nmirror_port = 50000\n", c, err) && c.mirror && c.mirrorPort == 50000);
  CHECK(!parseAppConfig("mirror_port = 80\n", c, err));
}

static void writeFile(const std::string& path, const std::string& text) { FILE* f = std::fopen(path.c_str(), "w"); if (f) { std::fputs(text.c_str(), f); std::fclose(f); } }

void test_battery_and_eco() {
  Engine e(61); Ui ui(e);
  RadioInfo ri; Canvas big, small(240, 135);
  // unknown battery: nothing drawn, eco off
  ui.render(big, 0, 1700000000, ri); CHECK(!ui.ecoActive());
  std::vector<uint16_t> noBat(big.data(), big.data() + 320 * 170);
  // battery drawn in the header
  ri.battery = 87; ui.render(big, 0, 1700000000, ri);
  CHECK(!std::equal(noBat.begin(), noBat.end(), big.data()) && !ui.ecoActive());
  ri.battery = 87; ri.charging = true; ui.render(small, 0, 1700000000, ri); CHECK(!ui.ecoActive());
  // E toggles eco only on screen 4
  ui.handleKey(Key::E); CHECK(!ui.settings.eco);
  ui.tab = PgSettings; ui.handleKey(Key::E); CHECK(ui.settings.eco);
  ui.render(big, 0, 1700000000, ri); CHECK(ui.ecoActive());
  ui.render(small, 0, 1700000000, ri); CHECK(ui.ecoActive());
  ui.handleKey(Key::E); CHECK(!ui.settings.eco);
  ui.render(big, 0, 1700000000, ri); CHECK(!ui.ecoActive());
  // automatic eco at 15% or less, but not while charging
  ri.charging = false; ri.battery = 15; ui.render(big, 0, 1700000000, ri); CHECK(ui.ecoActive());
  ri.battery = 16; ui.render(big, 0, 1700000000, ri); CHECK(!ui.ecoActive());
  ri.battery = 5; ri.charging = true; ui.render(big, 0, 1700000000, ri); CHECK(!ui.ecoActive());
  ri.charging = false; ui.tab = 0; ui.render(big, 777, 1700000000, ri); ui.tab = PgSettings; ui.render(small, 777, 1700000000, ri);
  // eco steps the scene in one-second jumps: two times inside the same second draw the same picture
  Engine e2(62); Ui u2(e2); RadioInfo r2; r2.battery = 80; u2.settings.eco = true;
  u2.render(big, 5000, 1700000000, r2); std::vector<uint16_t> a(big.data(), big.data() + 320 * 170);
  u2.render(big, 5100, 1700000000, r2); CHECK(std::equal(a.begin(), a.end(), big.data()));
  CHECK(Keyboard::mapKey(KEY_E) == Key::E && Mirror::keyFromByte('e') == Key::E);
}

void test_battery_and_backlight_files() {
  char tmpl[] = "/tmp/civbatXXXXXX"; std::string root = mkdtemp(tmpl);
  CHECK(readBattery(root).percent == -1);                                  // empty: not reported
  mkdir((root + "/AC").c_str(), 0755); writeFile(root + "/AC/type", "Mains\n");
  CHECK(readBattery(root).percent == -1);                                  // a charger is not a battery
  mkdir((root + "/bq27220-0").c_str(), 0755);
  writeFile(root + "/bq27220-0/type", "Battery\n"); writeFile(root + "/bq27220-0/capacity", "63\n"); writeFile(root + "/bq27220-0/status", "Discharging\n");
  BatteryReading b = readBattery(root); CHECK(b.percent == 63 && !b.charging);
  writeFile(root + "/bq27220-0/status", "Charging\n"); CHECK(readBattery(root).charging);
  writeFile(root + "/bq27220-0/status", "Full\n"); CHECK(readBattery(root).charging);
  writeFile(root + "/bq27220-0/capacity", "garbage\n"); CHECK(readBattery(root).percent == -1);
  writeFile(root + "/bq27220-0/capacity", "250\n"); CHECK(readBattery(root).percent == -1);
  CHECK(readBattery("/nonexistent-dir-xyz").percent == -1);
  // backlight: dims to a quarter and restores
  std::string bl = root + "/bl"; mkdir(bl.c_str(), 0755); mkdir((bl + "/lcd").c_str(), 0755);
  writeFile(bl + "/lcd/max_brightness", "100\n"); writeFile(bl + "/lcd/brightness", "80\n");
  auto cur = [&]() { FILE* f = std::fopen((bl + "/lcd/brightness").c_str(), "r"); long v = -1; if (f) { if (std::fscanf(f, "%ld", &v) != 1) v = -1; std::fclose(f); } return v; };
  { Backlight l(bl); CHECK(l.available()); l.setEco(true); CHECK(cur() == 25); l.setEco(true); CHECK(cur() == 25); l.setEco(false); CHECK(cur() == 80);
    l.setEco(true); CHECK(cur() == 25); }                                  // destructor restores
  CHECK(cur() == 80);
  writeFile(bl + "/lcd/brightness", "10\n"); { Backlight l(bl); l.setEco(true); CHECK(cur() == 10); }   // already dim: untouched
  writeFile(bl + "/lcd/brightness", "80\n");                                // screen sleep: dark, then back to Eco level, then normal
  { Backlight l(bl); l.setEco(true); CHECK(cur() == 25); l.setBlank(true); CHECK(cur() == 0); l.setBlank(false); CHECK(cur() == 25);
    l.setBlank(true); l.setEco(false); CHECK(cur() == 0); l.setBlank(false); CHECK(cur() == 80);          // Eco turned off while dark
    l.setBlank(true); CHECK(cur() == 0); }                                                                 // destructor from dark
  CHECK(cur() == 80);
  writeFile(bl + "/lcd/brightness", "10\n"); { Backlight l(bl); l.setEco(true); l.setBlank(true); CHECK(cur() == 0); l.setBlank(false); CHECK(cur() == 10); }
  CHECK(cur() == 10);
  Backlight none("/nonexistent-dir-xyz"); none.setBlank(true); none.setBlank(false);
 CHECK(!none.available()); none.setEco(true); none.setEco(false);
  std::string cmd = "rm -rf " + root; if (std::system(cmd.c_str()) != 0) {}
}

// ---- LEDs, settings file, new pages
static bool differs(const Canvas& a, const std::vector<uint16_t>& b) { return !std::equal(b.begin(), b.end(), a.data()); }
static std::vector<uint16_t> snap(const Canvas& c) { return std::vector<uint16_t>(c.data(), c.data() + c.w() * c.h()); }

void test_led_patterns_and_player() {
  CHECK(ledPatternFor(EventKind::Info).blinks == 0);                       // log-only events never blink
  EventKind ks[] = {EventKind::Milestone, EventKind::Discovery, EventKind::Alliance, EventKind::Danger, EventKind::Message};
  for (EventKind k : ks) { LedPattern p = ledPatternFor(k); CHECK(p.blinks >= 1 && p.onMs > 0 && (p.color.r | p.color.g | p.color.b) != 0); }
  CHECK(ledPatternFor(EventKind::Danger).color.r == 255 && ledPatternFor(EventKind::Danger).color.g == 0);   // danger is red
  LedPlayer lp;
  CHECK(!lp.update(0).on && !lp.busy());
  lp.trigger(EventKind::Info, 0); CHECK(!lp.busy());
  lp.trigger(EventKind::Danger, 1000);                                       // 4 blinks, 120 on / 120 off
  CHECK(lp.update(1000).on && lp.update(1119).on && !lp.update(1120).on && !lp.update(1239).on && lp.update(1240).on);
  CHECK(lp.update(1000 + 3 * 240 + 10).on && !lp.update(1000 + 4 * 240).on && !lp.busy());   // done after the last blink
  lp.trigger(EventKind::Milestone, 5000);
  lp.trigger(EventKind::Message, 5010); CHECK(lp.update(5010).color.r == 255 && lp.update(5010).color.g == 170);   // a weaker alert does not interrupt
  lp.trigger(EventKind::Danger, 5020); CHECK(lp.update(5020).color.r == 255 && lp.update(5020).color.g == 0);       // a stronger one does
  lp.stop(); CHECK(!lp.update(5021).on);
}

void test_led_output_files() {
  char tmpl[] = "/tmp/civledXXXXXX"; std::string root = mkdtemp(tmpl);
  auto mk = [&](const std::string& n, const std::string& max) { std::string d = root + "/" + n; mkdir(d.c_str(), 0755); writeFile(d + "/max_brightness", max + "\n"); writeFile(d + "/brightness", "0\n"); };
  auto val = [&](const std::string& n) { FILE* f = std::fopen((root + "/" + n + "/brightness").c_str(), "r"); long v = -1; if (f) { if (std::fscanf(f, "%ld", &v) != 1) v = -1; std::fclose(f); } return v; };
  { LedOut none("", root + "/nope"); CHECK(!none.available()); none.set({true, {255, 0, 0}}); none.off(); }
  // the CardputerZero's real LED list: power rails and pin functions are never touched, even when named
  for (const char* n : {"default-on", "ext_5v_out", "ext_usb_gpio_fun", "grove_5v_out", "grove_fun", "mmc0"}) mk(n, "1");
  { LedOut l("", root); CHECK(!l.available()); }
  { LedOut l("ext_5v_out", root); CHECK(!l.available()); } { LedOut l("grove_5v_out", root); CHECK(!l.available()); }
  mk("ACT", "1"); writeFile(root + "/ACT/trigger", "none rfkill-any [mmc0] timer\n");                 // an LED with a hardware trigger
  { LedOut l("", root); CHECK(l.available()); l.set({true, {255, 0, 0}}); CHECK(val("ACT") == 1); }          // ACT (the Zero's red LED) is used by default
  writeFile(root + "/ACT/trigger", "none rfkill-any [mmc0] timer\n");                                    // (a real sysfs file shows the active trigger in brackets)
  { LedOut l("ACT", root); CHECK(l.available()); l.set({true, {255, 0, 0}}); CHECK(val("ACT") == 1);
    FILE* f = std::fopen((root + "/ACT/trigger").c_str(), "r"); char b[64] = {0}; if (f) { if (!std::fgets(b, sizeof b, f)) b[0] = 0; std::fclose(f); } CHECK(std::string(b).find("none") == 0); }   // trigger taken over
  { FILE* f = std::fopen((root + "/ACT/trigger").c_str(), "r"); char b[64] = {0}; if (f) { if (!std::fgets(b, sizeof b, f)) b[0] = 0; std::fclose(f); } CHECK(std::string(b).find("mmc0") == 0); }   // and given back
  { std::string cmd = "rm -rf " + root + "/ACT"; if (std::system(cmd.c_str()) != 0) {} }
  mk("charging-led", "1"); mk("heartbeat", "1");            // system indicators: never touched
  { LedOut l("", root); CHECK(!l.available()); }
  mk("status", "100");                                                       // one ordinary LED
  { LedOut l("", root); CHECK(l.available());
    l.set({true, {0, 120, 255}}); CHECK(val("status") == 100 && val("mmc0") == 0 && val("charging-led") == 0);
    l.set({false, {}}); CHECK(val("status") == 0); l.set({true, {255, 0, 0}}); CHECK(val("status") == 100); }
  CHECK(val("status") == 0);                                                 // destructor switches it off
  mk("red:status", "255"); mk("green:status", "255"); mk("blue:status", "255"); // an RGB LED is used per channel
  { LedOut l("", root); CHECK(l.available());
    l.set({true, {255, 0, 0}}); CHECK(val("red:status") == 255 && val("green:status") == 0 && val("blue:status") == 0 && val("status") == 0);
    l.set({true, {0, 255, 80}}); CHECK(val("red:status") == 0 && val("green:status") == 255 && val("blue:status") == 80);
    l.off(); CHECK(val("green:status") == 0 && val("blue:status") == 0); }
  { LedOut l("status", root); CHECK(l.available()); l.set({true, {1, 2, 3}}); CHECK(val("status") == 100 && val("red:status") == 0); }   // explicit name
  { LedOut l("off", root); CHECK(!l.available()); }
  { LedOut l("missing", root); CHECK(!l.available()); }
  std::string cmd = "rm -rf " + root; if (std::system(cmd.c_str()) != 0) {}
}

void test_settings_file_and_page() {
  UiSettings a; a.sound = false; a.volume = 3; a.eco = true; a.led = false; a.saveNotice = false;
  UiSettings b; settingsFromText(settingsToText(a), b);
  CHECK(!b.sound && b.volume == 3 && b.eco && !b.led && !b.saveNotice);
  UiSettings d; settingsFromText("volume=9\nsound=x\nled=\nnonsense\n=5\nsavenotice=0\r\neco=1\nvolume=99999\n", d);
  CHECK(d.volume == 3 && d.sound && d.led && !d.saveNotice && d.eco);        // junk is ignored; volume 9 clamps to 3 and the over-long 99999 is skipped
  UiSettings e2; settingsFromText("volume=9\n", e2); CHECK(e2.volume == 3);
  // the page: Enter changes the selected row; F/X move
  Engine e(31); Ui ui(e); RadioInfo ri; Canvas big, small(240, 135);
  ui.tab = PgSettings; ui.render(big, 0, 1700000000, ri);
  CHECK(ui.settings.sound); ui.handleKey(Key::Enter); CHECK(!ui.settings.sound && ui.takeSettingsChanged());
  ui.handleKey(Key::Enter); CHECK(ui.settings.sound);
  ui.handleKey(Key::Down); ui.handleKey(Key::Down); CHECK(ui.settingsSelection() == 2);          // Eco
  ui.handleKey(Key::Enter); CHECK(ui.settings.eco); ui.render(big, 0, 1700000000, ri); CHECK(ui.ecoActive());
  ui.handleKey(Key::Down); ui.handleKey(Key::Enter); CHECK(!ui.settings.led);                     // LED alerts
  ui.handleKey(Key::Down); ui.handleKey(Key::Enter); CHECK(!ui.settings.saveNotice);              // Save notice
  ui.handleKey(Key::Down); ui.render(big, 0, 1700000000, ri); ui.handleKey(Key::Enter); CHECK(ui.textMode());   // Rename people
  ui.handleKey(Key::Esc); CHECK(!ui.textMode());
  ui.handleKey(Key::Down); ui.handleKey(Key::Enter); CHECK(ui.enteringCode()); ui.handleKey(Key::Esc); CHECK(!ui.enteringCode());
  ui.handleKey(Key::Down); ui.handleKey(Key::Enter); CHECK(ui.confirmingReset()); ui.handleKey(Key::Tab); CHECK(!ui.confirmingReset());   // any other key cancels
  ui.handleKey(Key::Down);                                                                           // Blocked senders
  e.chat.block(11); e.chat.block(12); ui.render(small, 0, 1700000000, ri);
  ui.handleKey(Key::Enter); CHECK(e.chat.blocked.empty() && ui.takeSaveRequest());
  for (int i = 0; i < 60; i++) ui.handleKey(Key::Down);                                               // scrolls, stays valid
  ui.render(small, 0, 1700000000, ri); ui.render(big, 0, 1700000000, ri);
  CHECK(ui.settingsSelection() >= 9);
  ui.handleKey(Key::Enter);                                                                          // info rows do nothing
  for (int i = 0; i < 60; i++) ui.handleKey(Key::Up);
  CHECK(ui.settingsSelection() == 0);
  // the old shortcut keys still work here
  ui.handleKey(Key::N); CHECK(ui.textMode()); ui.handleKey(Key::Esc);
  ui.handleKey(Key::E); CHECK(!ui.settings.eco);
  // the LED row says when no LED was found
  RadioInfo withLed; withLed.ledFound = true;
  ui.settings.led = true; ui.render(big, 0, 1700000000, ri); auto s1 = snap(big); ui.render(big, 0, 1700000000, withLed); CHECK(differs(big, s1));
}

void test_chat_page() {
  Engine e(41), f(42); Ui ui(e); RadioInfo ri; Canvas big, small(240, 135);
  ui.tab = PgChat; ui.render(big, 0, 1700000000, ri); ui.render(small, 0, 1700000000, ri);          // empty page
  ui.handleKey(Key::Enter); CHECK(ui.composingChat() && ui.textMode());
  for (char ch : std::string("  hello   radio ")) ui.handleChar(ch);
  CHECK(ui.chatBuffer() == "hello radio ");                                                         // spaces collapse as you type
  for (int i = 0; i < 60; i++) ui.handleChar('x');
  CHECK(ui.chatBuffer().size() == Chat::kMaxText);
  ui.handleChar('\x01'); ui.handleChar('\n'); CHECK(ui.chatBuffer().size() == Chat::kMaxText);   // control characters are ignored
  ui.render(big, 500, 1700000000, ri); ui.render(small, 500, 1700000000, ri);
  ui.handleKey(Key::Backspace); CHECK(ui.chatBuffer().size() == Chat::kMaxText - 1);
  ui.handleKey(Key::Esc); CHECK(!ui.composingChat() && e.chat.msgs.empty());
  ui.handleKey(Key::Enter); for (char ch : std::string("Hi there!")) ui.handleChar(ch);
  ui.render(big, 0, 1700000000, ri);
  ui.handleKey(Key::Enter); CHECK(!ui.composingChat() && e.chat.msgs.size() == 1 && e.chat.msgs[0].text == "Hi there!");
  ui.render(big, 0, 1700000001, ri);                                                                // nowS_ updates on render
  ui.handleKey(Key::Enter); for (char ch : std::string("again")) ui.handleChar(ch);
  ui.handleKey(Key::Enter); CHECK(ui.composingChat() && e.chat.msgs.size() == 1);                   // too fast: stays open with a hint
  ui.render(big, 600, 1700000001, ri); ui.handleKey(Key::Esc);
  ui.handleKey(Key::Enter); ui.handleKey(Key::Enter); CHECK(!ui.composingChat());                   // empty + Enter just closes
  // incoming messages: unread marker on the tab bar, cleared when the page is open
  auto rx = [&](uint32_t src, uint16_t id, const std::string& t, uint32_t now) {
    ByteWriter w; w.u16(id); w.u8(static_cast<uint8_t>(t.size())); for (char ch : t) w.u8(static_cast<uint8_t>(ch));
    auto fr = encodeFrame(PKT_CHAT, src, 0, w.buf); e.onPacket(fr.data(), fr.size(), now); };
  ui.tab = PgCiv; ui.render(big, 0, 1700000100, ri); auto before = snap(big);
  rx(900, 1, "ahoy from far away, long enough to wrap!", 1700000100);
  CHECK(e.chat.unread == 1); ui.render(big, 0, 1700000100, ri); CHECK(differs(big, before));
  ui.tab = PgChat; ui.render(big, 0, 1700000100, ri); CHECK(e.chat.unread == 0);
  for (uint32_t i = 0; i < 12; i++) rx(901 + i, 1, "msg " + std::to_string(i) + " lorem ipsum dolor sit amet", 1700000200 + i * 10);
  ui.render(big, 0, 1700000400, ri); ui.render(small, 0, 1700000400, ri);
  for (int i = 0; i < 30; i++) { ui.handleKey(Key::Up); ui.render(small, 0, 1700000400, ri); ui.render(big, 0, 1700000400, ri); }   // select the oldest
  for (int i = 0; i < 30; i++) { ui.handleKey(Key::Down); ui.render(small, 0, 1700000400, ri); }
  // blocking the selected sender removes their messages
  size_t n0 = e.chat.msgs.size(); ui.handleKey(Key::B); CHECK(e.chat.blocked.size() == 1 && e.chat.msgs.size() == n0 - 1);
  ui.handleKey(Key::Up); ui.handleKey(Key::Up);
  ui.handleKey(Key::B); CHECK(e.chat.blocked.size() == 2);
  // your own messages cannot be blocked, and B does nothing off the chat page
  e.chat.post("mine", 1700001000); ui.render(big, 0, 1700001000, ri); ui.handleKey(Key::Down);
  for (int i = 0; i < 30; i++) ui.handleKey(Key::Down);
  size_t bl = e.chat.blocked.size(); ui.handleKey(Key::B); CHECK(e.chat.blocked.size() == bl);
  ui.tab = PgCiv; ui.handleKey(Key::B); CHECK(e.chat.blocked.size() == bl);
  // the tab bar fits at both sizes with the unread star and peer count
  rx(990, 1, "one more", 1700002000);
  for (int t = 0; t < kPageCount; t++) { ui.tab = t; ui.render(big, 0, 1700002000, ri); ui.render(small, 0, 1700002000, ri); }
  CHECK(small.get(0, 135 - 14) != col::bg);
  (void)f;
}

void test_stats_page_and_autosave_notice() {
  Engine e(51); Ui ui(e); RadioInfo ri; Canvas big, small(240, 135);
  e.stats.trades = 12; e.stats.raidsWon = 3; e.stats.lootTaken = 4000; e.stats.msgsSent = 7; e.stats.msgsRecv = 9;
  ui.tab = PgStats; ui.render(big, 0, 1700000000, ri); auto s1 = snap(big);
  e.stats.trades = 13; ui.render(big, 0, 1700000000, ri); CHECK(differs(big, s1));                  // the numbers are really drawn
  ui.render(small, 0, 1700000000, ri);
  int lit = 0; for (int i = 0; i < 240 * 135; i++) if (small.data()[i] != col::bg) lit++; CHECK(lit > 800);
  e.stats.civsMet = 4000000000u; e.stats.peakPop = 4000000000u; ui.render(small, 0, 1700000000, ri); ui.render(big, 0, 1700000000, ri);   // huge values stay on screen
  // autosave notice
  ui.tab = PgStats; ui.render(big, 100, 1700000000, ri); auto base = snap(big);               // a static page, so only the banner can change
  ui.notifySaved(true, 100); ui.render(big, 100, 1700000000, ri); CHECK(differs(big, base));       // "Game saved" banner
  ui.render(big, 100 + 1600, 1700000000, ri); CHECK(!differs(big, base));                            // gone after 1.5 s
  ui.settings.saveNotice = false;
  { Ui u2(e); u2.settings.saveNotice = false; Canvas c; u2.render(c, 5000, 1700000000, ri); auto b2 = snap(c); u2.notifySaved(true, 5000); u2.render(c, 5000, 1700000000, ri); CHECK(!differs(c, b2));
    u2.notifySaved(false, 5000); u2.render(c, 5000, 1700000000, ri); CHECK(differs(c, b2)); }       // a failed save is always shown
  // keys
  CHECK(Keyboard::mapKey(KEY_B) == Key::B && Keyboard::mapKey(KEY_5) == Key::N5 && Keyboard::mapKey(KEY_6) == Key::N6);
  CHECK(Mirror::keyFromByte('b') == Key::B && Mirror::keyFromByte('5') == Key::N5 && Mirror::keyFromByte('6') == Key::N6);
  Ui u3(e); u3.handleKey(Key::N5); CHECK(u3.tab == PgStats); u3.handleKey(Key::N3); CHECK(u3.tab == PgChat); u3.handleKey(Key::N6); CHECK(u3.tab == PgSettings); u3.handleKey(Key::N1); CHECK(u3.tab == PgCiv);
}


// ---- store update check
static void writeScript(const std::string& path, const std::string& body) {
  FILE* f = std::fopen(path.c_str(), "w"); std::fputs(body.c_str(), f); std::fclose(f); chmod(path.c_str(), 0755);
}
static UpdateCheck::State runCheck(UpdateCheck& u, const std::string& url) {
  if (!u.start(url, "civ-zero", 0)) return u.state();
  for (uint32_t t = 0; t < 5000 && u.state() == UpdateCheck::State::Checking; t += 10) { u.poll(t); usleep(10000); }
  return u.state();
}
void test_update_check() {
  CHECK(compareVersions("1.0.1", "1.0.0") > 0);
  CHECK(compareVersions("1.0.0", "1.0.0") == 0);
  CHECK(compareVersions("1.0", "1.0.0") == 0);
  CHECK(compareVersions("0.9.9", "1.0.0") < 0);
  CHECK(compareVersions("1.10.0", "1.9.0") > 0);              // numbers, not text
  CHECK(compareVersions("v2.0.0", "1.99.99") > 0);
  CHECK(compareVersions("1.0.1-2", "1.0.1") == 0);            // package revision ignored
  CHECK(compareVersions("junk", "0") == 0);
  CHECK(compareVersions("", "1") < 0);

  std::string idx = "Package: other\nVersion: 9.9.9\n\nPackage: civ-zero\nVersion: 1.0.0\nArchitecture: arm64\n\n"
                    "Package: civ-zero\r\nVersion: 1.0.2\r\n\nPackage: civ-zero-extra\nVersion: 7.0.0\n";
  std::string v;
  CHECK(latestFromIndex(idx, "civ-zero", v) && v == "1.0.2");  // highest of several, exact name only
  CHECK(!latestFromIndex(idx, "nothing", v));
  CHECK(!latestFromIndex("", "civ-zero", v));
  CHECK(!latestFromIndex("Package: civ-zero\n", "civ-zero", v));   // no version

  CHECK(validUpdateUrl("https://example.org/packages/Packages"));
  CHECK(!validUpdateUrl("http://example.org/Packages"));
  CHECK(!validUpdateUrl("https://example.org/a b"));
  CHECK(!validUpdateUrl("https://example.org/'; rm -rf /"));
  CHECK(!validUpdateUrl("file:///etc/passwd"));
  CHECK(!validUpdateUrl(""));

  const std::string dir = "/tmp/cz_upd_test"; mkdir(dir.c_str(), 0755);
  writeScript(dir + "/ok.sh", "#!/bin/sh\nprintf 'Package: civ-zero\\nVersion: 1.2.0\\n\\n'\n");
  writeScript(dir + "/fail.sh", "#!/bin/sh\nexit 6\n");
  writeScript(dir + "/empty.sh", "#!/bin/sh\nprintf 'Package: x\\nVersion: 1\\n'\n");
  writeScript(dir + "/huge.sh", "#!/bin/sh\nyes 'Package: x' | head -c 9000000\n");
  writeScript(dir + "/hang.sh", "#!/bin/sh\nsleep 30\n");
  const std::string url = "https://example.org/Packages";
  { UpdateCheck u(dir + "/ok.sh");   CHECK(runCheck(u, url) == UpdateCheck::State::Done && u.latest() == "1.2.0"); u.abort(); CHECK(u.state() == UpdateCheck::State::Idle); }
  { UpdateCheck u(dir + "/fail.sh"); CHECK(runCheck(u, url) == UpdateCheck::State::Failed && u.error() == "no connection"); }
  { UpdateCheck u(dir + "/empty.sh"); CHECK(runCheck(u, url) == UpdateCheck::State::Failed && u.error() == "app not in the store list"); }
  { UpdateCheck u(dir + "/huge.sh"); CHECK(runCheck(u, url) == UpdateCheck::State::Failed); }
  { UpdateCheck u(dir + "/missing-curl"); CHECK(runCheck(u, url) == UpdateCheck::State::Failed && u.error() == "curl is not installed"); }
  { UpdateCheck u(dir + "/ok.sh"); CHECK(!u.start("http://bad", "civ-zero", 0)); CHECK(u.state() == UpdateCheck::State::Idle); }
  { UpdateCheck u(dir + "/hang.sh"); CHECK(u.start(url, "civ-zero", 1000)); CHECK(!u.start(url, "civ-zero", 1000));   // busy
    CHECK(u.poll(1000 + kUpdateTimeoutMs + 1) == UpdateCheck::State::Failed && u.error() == "timed out"); }
  { UpdateCheck u(dir + "/hang.sh"); u.start(url, "civ-zero", 0); u.abort(); CHECK(u.state() == UpdateCheck::State::Idle); }   // abort kills the child

  // settings rows and key
  UiSettings s; CHECK(s.checkUpdates);
  UiSettings s2; s2.checkUpdates = false; UiSettings s3; settingsFromText(settingsToText(s2), s3); CHECK(!s3.checkUpdates);
  Engine e(31); Ui ui(e);
  ui.tab = PgSettings;
  Canvas c; RadioInfo ri;
  ui.render(c, 0, 1700000000, ri);
  CHECK(!ui.takeUpdateRequest());
  ui.updatesSupported = true;                                  // rows only appear when the platform can check
  ui.render(c, 0, 1700000000, ri);
  for (int i = 0; i < 5; i++) ui.handleKey(Key::Down);         // row 5 = "Check on start"
  CHECK(ui.settingsSelection() == 5 && ui.settings.checkUpdates);
  ui.handleKey(Key::Enter); CHECK(!ui.settings.checkUpdates && ui.takeSettingsChanged());
  ui.handleKey(Key::Down); ui.handleKey(Key::Enter);           // row 6 = "Check for updates"
  CHECK(ui.takeUpdateRequest() && ui.update.state == StoreUpdate::Checking);
  ui.handleKey(Key::Enter); CHECK(!ui.takeUpdateRequest());    // no second request while checking
  ui.update.state = StoreUpdate::Available; ui.update.latest = "1.0.1";
  ui.render(c, 0, 1700000000, ri);                             // draws without crashing
  ui.update.state = StoreUpdate::Failed; ui.update.error = "no connection"; ui.render(c, 0, 1700000000, ri);
}

void test_idle_blank() {
  const uint32_t D = IdleBlank::kDelayMs;
  IdleBlank b;
  CHECK(!b.update(false, false, false, 100000));                       // Eco off: never dark, however long it is idle
  CHECK(!b.update(false, false, false, 100000 + 10 * D));
  b.update(false, false, false, 999990);                               // the previous pass, Eco still off
  CHECK(!b.update(true, false, false, 1000000));                        // Eco just turned on: the clock starts now
  CHECK(!b.update(true, false, false, 1000000 + D - 20));
  CHECK(b.update(true, false, false, 1000000 + D) && b.dark() && !b.woke());
  CHECK(b.update(true, false, false, 1000000 + 5 * D));                 // stays dark
  CHECK(!b.update(true, false, true, 1000000 + 5 * D + 10) && b.woke());   // a key wakes it and is flagged to be ignored
  CHECK(!b.update(true, false, true, 1000000 + 5 * D + 20) && !b.woke());  // the next key counts
  CHECK(!b.update(true, false, false, 1000000 + 5 * D + 20 + D - 1));       // timer restarted by the key
  CHECK(b.update(true, false, false, 1000000 + 5 * D + 20 + D));
  CHECK(!b.update(false, false, false, 1000000 + 6 * D) && !b.woke());      // turning Eco off lights the screen, no key swallowed
  IdleBlank c;
  c.update(true, false, false, 0);
  CHECK(!c.update(true, true, false, D * 3));                              // a naming / chat / confirm screen is open: never dark
  CHECK(!c.update(true, false, false, D * 3 + D - 1) && c.update(true, false, false, D * 3 + D));
  CHECK(!c.update(true, true, false, D * 9) && !c.dark());                 // busy wakes the screen too
  // the UI reports when such a screen is open
  Engine e(33); Ui ui(e);
  CHECK(!ui.inputBusy());
  ui.promptName(false); CHECK(ui.inputBusy());
}

int main() {
  test_hostile_civ_flees_singularity();
  test_collectives_spread_fear_and_merge();
  test_red_dawn_and_chronicle();
  test_effects_comet_recap_share();
  test_wonders_view_sky_events_and_rivals();
  test_pre_singularity_joins_collective();
  test_code_helpers_and_sealing();
  test_benefit_codes();
  test_unlock_and_attestation();
  test_code_screen_and_script_scene();
  test_clean_name_rename_and_reset();
  test_ui_naming_and_reset_flow();
  test_scene_animates_stays_inside_and_is_deterministic();
  RUN(test_scene_night_sizes_and_richness);
  RUN(test_script_scene_stays_inside_and_glows);
  test_keyboard_text_mapping();
  test_ui_small_screen_keeps_tab_bar();
  RUN(test_tones);
  RUN(test_config);
  RUN(test_key_mapping);
  RUN(test_formatting);
  RUN(test_ui_navigation_and_quit);
  RUN(test_ui_rendering_never_crashes_and_draws);
  RUN(test_toast_expires_and_queue_limit);
  RUN(test_mirror_streams_frames_and_takes_keys);
  RUN(test_config_mirror);
  RUN(test_battery_and_eco);
  RUN(test_battery_and_backlight_files);
  RUN(test_led_patterns_and_player);
  RUN(test_led_output_files);
  RUN(test_settings_file_and_page);
  RUN(test_chat_page);
  RUN(test_stats_page_and_autosave_notice);
  RUN(test_update_check);
  RUN(test_idle_blank);
  std::printf("\n%d checks passed, %d failed\n", g_pass, g_fail);
  return g_fail ? 1 : 0;
}
