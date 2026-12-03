// Screens and key handling for the CardputerZero (320x170). Pure logic + drawing into a Canvas:
// no framebuffer, no evdev, no sound here, so it is fully testable on any machine.
#pragma once
#include <deque>
#include <string>
#include <vector>
#include "../core/engine.h"
#include "gfx.h"

namespace cz {

enum class Key : uint8_t { None, Left, Right, Up, Down, Enter, Esc, Tab, N1, N2, N3, N4, N5, N6, M, Q, Backspace, R, N, K, E, B };
// One key press from any platform: `key` drives navigation, `ch` is the printable character typed (0 if none), used while naming.
struct KeyEvent { Key key = Key::None; char ch = 0; };
enum class UiAction : uint8_t { None, Quit };

struct RadioInfo {
  std::string status = "No radio";   // from RadioManager::status()
  bool lora = false, ble = false;
  uint32_t droppedFrames = 0;
  bool gpsAlive = false;             // any NMEA text received recently
  bool gpsFix = false;
  double lat = 0, lon = 0;
  int sats = 0;
  std::string note;                  // e.g. "LoRa: no unit detected"
  int battery = -1;                  // percent 0..100, -1 = unknown (not shown)
  bool charging = false;
  bool ledFound = false;             // an LED the app can drive was found
};

struct UiSettings {
  bool sound = true;
  int volume = 2;                    // 0..3
  bool eco = false;                  // Eco mode switched on by the player
  bool led = true;                   // blink the LED for events
  bool saveNotice = true;            // show "Game saved" after an automatic save
  bool checkUpdates = true;          // look for a newer version in the store when the app starts
  bool fastCharge = false;           // run the world 4x faster while the device is charging
};

// Result of the store check, filled in by the platform (only on devices that can check).
struct StoreUpdate {
  enum State : uint8_t { Idle, Checking, UpToDate, Available, Failed };
  State state = Idle;
  std::string latest;                // newest version in the store (Available / UpToDate)
  std::string error;                 // short reason (Failed)
};
// Settings are kept in a small text file (sound/volume/eco/led/savenotice/updatecheck, one key=value per line).
std::string settingsToText(const UiSettings& s);
void settingsFromText(const std::string& text, UiSettings& s);   // unknown / bad lines are ignored
// A short summary of what happened while the app was closed.
struct AwaySnapshot { int era = 0, techs = 0; float pop = 0; uint32_t plundered = 0, defended = 0, alliances = 0; };
std::vector<std::string> awayRecap(const AwaySnapshot& before, const AwaySnapshot& after, uint32_t elapsedS, uint32_t turns);   // empty = nothing worth showing
enum Page : int { PgCiv = 0, PgPeers, PgChat, PgLog, PgStats, PgSettings, kPageCount };
constexpr int kEcoAutoBattery = 15;  // Eco turns itself on at or below this percent (unless charging)

class Ui {
 public:
  explicit Ui(Engine& e) : e_(e) {}
  UiSettings settings;
  bool updatesSupported = false;     // the platform can check the store; shows the update rows in Settings
  StoreUpdate update;
  bool takeUpdateRequest() { bool r = updateReq_; updateReq_ = false; return r; }   // true once after "Check for updates" was chosen
  int tab = 0;                       // a Page: Civ, Peers, Chat, Log, Stats, Settings

  UiAction handleKey(Key k);
  // Text entry (naming). While textMode() is true the platform should send typed characters through handleChar()
  // instead of mapping letters to navigation keys; Enter / Esc / Backspace / Tab still arrive through handleKey().
  void handleChar(char ch);
  bool textMode() const { return mode_ == Mode::Name || mode_ == Mode::Code || mode_ == Mode::Chat; }
  void promptName(bool newGame, bool mandatory = false);   // open the naming screen. newGame = start over with that name
  bool takeSaveRequest() { bool r = saveReq_; saveReq_ = false; return r; }   // true once after a rename/reset: save now
  const std::string& nameBuffer() const { return nameBuf_; }
  const std::string& nameSuggestion() const { return suggestion_; }
  bool confirmingReset() const { return mode_ == Mode::ConfirmReset; }
  bool enteringCode() const { return mode_ == Mode::Code; }
  const std::string& codeBuffer() const { return codeBuf_; }
  const std::string& codeMessage() const { return codeMsg_; }
  void toast(EventKind kind, const std::string& text, uint32_t nowMs, uint32_t durationMs = 5000);   // banner for an alert
  // Call after every automatic save. Shows "Game saved" (if the player wants it); a failed save is always shown.
  void notifySaved(bool ok, uint32_t nowMs);
  bool takeSettingsChanged() { bool r = settingsDirty_; settingsDirty_ = false; return r; }   // true once after a change: write the settings file
  // Overlays and requests
  void showRecap(const std::vector<std::string>& lines) { if (!lines.empty()) { recap_ = lines; mode_ = Mode::Recap; } }
  bool takeShareRequest() { bool r = shareReq_; shareReq_ = false; return r; }       // true once after "Save share card" was chosen
  void drawShareCard(Canvas& c, uint32_t nowMs);                                      // a 320x170 picture of this civilization
  bool fastActive() const { return fastOn_; }                                         // 4x speed in effect (charging + switched on); valid after render()
  bool dreadActive() const { return nowS_ < e_.dip.dreadUntilS; }
  bool composingChat() const { return mode_ == Mode::Chat; }
  const std::string& chatBuffer() const { return chatBuf_; }
  int settingsSelection() const { return setSel_; }
  void render(Canvas& c, uint32_t nowMs, uint32_t nowS, const RadioInfo& radio);
  // True while Eco mode is in effect (switched on, or battery low and not charging). Valid after render().
  // Platforms use it to slow the frame rate and dim the backlight.
  bool ecoActive() const { return ecoOn_; }
  bool inputBusy() const { return mode_ != Mode::Normal || confirmQuit_; }   // naming / code / chat / confirm screen open
  bool confirmingQuit() const { return confirmQuit_; }
  int selectedPeer() const { return peerSel_; }
  int logScroll() const { return logScroll_; }

  static std::string fmtNum(double v);                 // 1234 -> "1.2k", 2500000 -> "2.5M"
  static std::string fmtAgo(uint32_t seconds);         // "now", "5m", "3h", "2d"
  static std::vector<std::string> wrap(const std::string& s, size_t cols);

 private:
  struct Toast { EventKind kind; std::string text; uint32_t untilMs; };
  void drawHeader(Canvas& c, const RadioInfo& r);
  void drawTabs(Canvas& c, const RadioInfo& r);
  void drawCiv(Canvas& c, uint32_t nowMs);
  void drawPeers(Canvas& c, uint32_t nowS);
  void drawLog(Canvas& c);
  void drawChat(Canvas& c);
  void drawStats(Canvas& c);
  void drawSettings(Canvas& c);
  void drawChronicle(Canvas& c);
  void drawWonders(Canvas& c);
  void drawSkyFx(Canvas& c, int x, int y, int w, int h, uint32_t nowMs, int id);
  void drawComet(Canvas& c, uint32_t nowMs);
  void drawEffect(Canvas& c, uint32_t nowMs);
  void drawRecap(Canvas& c);
  void sceneBlock(Canvas& c, int x, int y, int w, int h, uint32_t nowMs);
  void drawChatBox(Canvas& c, uint32_t nowMs);
  struct SettingRow { std::string label, value; uint16_t vcol; int action; };
  std::vector<SettingRow> settingsRows() const;
  void activateSetting(int action);
  UiAction handleChatKey(Key k);
  void drawToast(Canvas& c, uint32_t nowMs);
  void drawQuit(Canvas& c);
  void drawReset(Canvas& c);
  void drawName(Canvas& c, uint32_t nowMs);
  void drawCode(Canvas& c, uint32_t nowMs);
  UiAction handleCodeKey(Key k);
  void newSuggestion();
  UiAction handleNameKey(Key k);
  void commitName();

  Engine& e_;
  std::deque<Toast> toasts_;
  enum class Mode : uint8_t { Normal, ConfirmReset, Name, Code, Chat, Recap };
  Mode mode_ = Mode::Normal;
  std::string nameBuf_, suggestion_, codeBuf_, codeMsg_;
  bool codeOk_ = false;
  uint32_t nowS_ = 0;
  bool nameNewGame_ = false, nameMandatory_ = false, saveReq_ = false;
  uint32_t suggestN_ = 0;
  bool confirmQuit_ = false;
  int peerSel_ = 0, logScroll_ = 0;
  bool ecoOn_ = false, updateReq_ = false, shareReq_ = false, fastOn_ = false;
  int logView_ = 0;                                   // Log page: 0 events, 1 Chronicle, 2 Wonders
  std::vector<std::string> recap_;
  EventKind effect_ = EventKind::Info;                // Awe / RedDawn while a full-screen effect plays
  uint32_t effectStartMs_ = 0, effectEndMs_ = 0;
  std::string chatBuf_, chatMsg_;
  int chatSel_ = 0, chatTop_ = 0;          // selected message counted from the newest; first visible one
  int setSel_ = 0, setTop_ = 0;
  bool settingsDirty_ = false;
  uint32_t nowMs_ = 0;
  RadioInfo radio_;                        // last radio info passed to render()
};

}  // namespace cz
