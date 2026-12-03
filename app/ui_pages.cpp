// The Chat, Stats and Settings pages, the chat compose box, and the settings file format.
#include "ui.h"
#include "version.h"
#include <algorithm>
#include <cstdlib>
#include <sstream>

namespace cz {

// ------------------------------------------------------------------ settings file
std::string settingsToText(const UiSettings& s) {
  std::ostringstream o;
  o << "sound=" << (s.sound ? 1 : 0) << "\nvolume=" << s.volume << "\neco=" << (s.eco ? 1 : 0)
    << "\nled=" << (s.led ? 1 : 0) << "\nsavenotice=" << (s.saveNotice ? 1 : 0)
    << "\nupdatecheck=" << (s.checkUpdates ? 1 : 0) << "\nfastcharge=" << (s.fastCharge ? 1 : 0) << "\n";
  return o.str();
}

void settingsFromText(const std::string& text, UiSettings& s) {
  std::istringstream in(text);
  std::string line;
  while (std::getline(in, line)) {
    size_t eq = line.find('=');
    if (eq == std::string::npos) continue;
    std::string k = line.substr(0, eq), v = line.substr(eq + 1);
    while (!v.empty() && (v.back() == '\r' || v.back() == ' ')) v.pop_back();
    if (v.empty() || v.size() > 3) continue;
    bool digits = true;
    for (char ch : v) if (ch < '0' || ch > '9') digits = false;
    if (!digits) continue;
    int n = std::atoi(v.c_str());
    if (k == "sound") s.sound = n != 0;
    else if (k == "fastcharge") s.fastCharge = n != 0;
    else if (k == "volume") s.volume = std::max(0, std::min(3, n));
    else if (k == "eco") s.eco = n != 0;
    else if (k == "led") s.led = n != 0;
    else if (k == "savenotice") s.saveNotice = n != 0;
    else if (k == "updatecheck") s.checkUpdates = n != 0;
  }
}

void Ui::notifySaved(bool ok, uint32_t nowMs) {
  if (!ok) toast(EventKind::Danger, "Could not save your game!", nowMs, 6000);
  else if (settings.saveNotice) toast(EventKind::Info, "Game saved", nowMs, 1500);
}

// ------------------------------------------------------------------ chat
UiAction Ui::handleChatKey(Key k) {
  switch (k) {
    case Key::Enter:
      if (chatBuf_.empty()) { mode_ = Mode::Normal; break; }
      if (e_.chat.post(chatBuf_, nowS_)) { mode_ = Mode::Normal; chatBuf_.clear(); chatSel_ = chatTop_ = 0; }
      else chatMsg_ = "Wait a few seconds";
      break;
    case Key::Backspace: if (!chatBuf_.empty()) { chatBuf_.pop_back(); chatMsg_.clear(); } break;
    case Key::Esc: mode_ = Mode::Normal; chatBuf_.clear(); chatMsg_.clear(); break;
    default: break;
  }
  return UiAction::None;
}

void Ui::drawChat(Canvas& c) {
  const bool tight = c.h() < 150;
  const auto& msgs = e_.chat.msgs;
  const int top = 18, bottom = c.h() - 28;                  // list area; a hint line sits just above the tab bar
  c.text(8, c.h() - 26, tight ? "Enter write  B block  F/X pick" : "Enter write    B block sender    F/X pick", col::dim);
  if (msgs.empty()) {
    c.text(10, 38, "No messages yet.", col::dim);
    c.text(10, 54, "Press Enter to write one.", col::dim);
    c.text(10, 70, "Everyone in radio range can read", col::dim);
    c.text(10, 83, "it. Keep it short and kind.", col::dim);
    return;
  }
  const int n = static_cast<int>(msgs.size());
  chatSel_ = std::max(0, std::min(chatSel_, n - 1));
  const int cols = std::max(10, (c.w() - 16) / 6);
  auto linesOf = [&](int fromNewest) {
    const ChatMsg& m = msgs[n - 1 - fromNewest];
    return wrap(m.name + ": " + m.text, static_cast<size_t>(cols));
  };
  // Window: messages [chatTop_, chatTop_ + count) counted from the newest, drawn newest at the bottom.
  auto fits = [&](int first, int sel) {                     // does `sel` fit when the window starts at `first`?
    int y = bottom;
    for (int i = first; i < n; i++) {
      int h = static_cast<int>(linesOf(i).size()) * 12 + 1;
      if (y - h < top) return false;
      y -= h;
      if (i == sel) return true;
    }
    return false;
  };
  chatTop_ = std::max(0, std::min(chatTop_, n - 1));
  if (chatSel_ < chatTop_) chatTop_ = chatSel_;
  while (chatTop_ < chatSel_ && !fits(chatTop_, chatSel_)) chatTop_++;
  int y = bottom;
  for (int i = chatTop_; i < n; i++) {
    const ChatMsg& m = msgs[n - 1 - i];
    auto lines = linesOf(i);
    int h = static_cast<int>(lines.size()) * 12 + 1;
    if (y - h < top) break;
    y -= h;
    if (i == chatSel_) c.rect(0, y, c.w(), h, col::line);
    uint16_t nc = m.mine ? col::accent : col::gold;
    for (size_t l = 0; l < lines.size(); l++) {
      int ly = y + static_cast<int>(l) * 12;
      if (l == 0) {
        const std::string pre = m.name + ": ";
        int x = c.text(8, ly, pre, nc);
        c.text(x, ly, lines[0].size() > pre.size() ? lines[0].substr(pre.size()) : std::string(), col::text);
      } else {
        c.text(8, ly, lines[l], col::text);
      }
    }
  }
  if (chatTop_ > 0) c.textRight(c.w() - 4, 18, "v newer", col::dim);
}

void Ui::drawChatBox(Canvas& c, uint32_t nowMs) {
  const int m = c.w() >= 300 ? 20 : 4, y0 = (c.h() - 82) / 2, x = m + 12, bw = c.w() - 2 * m - 24;
  c.rect(m, y0, c.w() - 2 * m, 82, col::panel);
  c.frame(m, y0, c.w() - 2 * m, 82, col::accent);
  c.text(x, y0 + 6, "Message", col::text, Font::Big);
  c.textRight(c.w() - m - 12, y0 + 9, std::to_string(chatBuf_.size()) + "/" + std::to_string(Chat::kMaxText), col::dim);
  c.rect(x, y0 + 30, bw, 16, col::bg);
  c.frame(x, y0 + 30, bw, 16, col::line);
  const int maxc = (bw - 8) / 6;
  std::string shown = chatBuf_.size() > static_cast<size_t>(maxc) ? ".." + chatBuf_.substr(chatBuf_.size() - (maxc - 2)) : chatBuf_;
  c.text(x + 4, y0 + 32, shown, col::text);
  if ((nowMs / 500) % 2 == 0) c.rect(x + 4 + c.textWidth(shown), y0 + 33, 1, 11, col::accent);
  if (!chatMsg_.empty()) c.text(x, y0 + 50, chatMsg_, col::warn);
  else c.text(x, y0 + 50, "Public: anyone in range sees it", col::dim);
  c.text(x, y0 + 63, "Enter = send    Esc = cancel", col::dim);
}

// ------------------------------------------------------------------ statistics
void Ui::drawStats(Canvas& c) {
  const bool tight = c.h() < 150;
  const int st = tight ? 11 : 13, colW = c.w() / 2;
  const Stats& s = e_.stats;
  const Civilization& v = e_.civ;
  int allies = e_.dip.allyCount();
  using Row = std::pair<const char*, std::string>;
  const Row left[] = {
      {"Era", std::string(eraName(v.eraIdx()))},
      {"Turns", fmtNum(v.tick)},
      {"Techs", std::to_string(v.techsKnown()) + "/" + std::to_string(TECH_COUNT)},
      {"Pop", fmtNum(v.popf)},
      {"Peak pop", fmtNum(s.peakPop)},
      {"Allies", std::to_string(allies) + " (" + std::to_string(s.alliances) + " made)"},
      {"Msgs", std::to_string(s.msgsSent) + " out " + std::to_string(s.msgsRecv) + " in"},
      {"Converted", std::to_string(s.converted)},
      {"Dread", nowS_ < e_.dip.dreadUntilS ? fmtAgo(e_.dip.dreadUntilS - nowS_) + " left" : std::string("none")},
  };
  const Row right[] = {
      {"Civs met", std::to_string(s.civsMet)},
      {"Meetings", std::to_string(s.meetings)},
      {"Trades", std::to_string(s.trades)},
      {"Raids won", std::to_string(s.raidsWon)},
      {"Raids lost", std::to_string(s.raidsLost)},
      {"Repelled", std::to_string(s.defended)},
      {"Plundered", std::to_string(s.plundered)},
      {"Fled", std::to_string(s.fled) + "x"},
      {"Wonders", std::to_string(wonderCount(e_.wonders)) + "/" + std::to_string(ERA_COUNT)},
      {"Rivals", std::to_string(std::count_if(e_.dip.feuds.begin(), e_.dip.feuds.end(), [](const Diplomacy::Feud& f) { return f.raids >= Diplomacy::kFeudAt; }))},
  };
  c.text(6, 18, "Your people", col::accent);
  c.text(colW + 6, 18, "Dealings", col::accent);
  c.rect(colW, 17, 1, c.h() - 32, col::line);
  int y = 18 + st + 1;
  const int limit = c.h() - 16;
  for (const Row& r : left) {
    if (y + 9 > limit) break;
    c.text(6, y, r.first, col::dim);
    c.textRight(colW - 6, y, Canvas::fit(r.second, colW - 12 - c.textWidth(r.first) - 6), col::text);
    y += st;
  }
  y = 18 + st + 1;
  for (const Row& r : right) {
    if (y + 9 > limit) break;
    c.text(colW + 6, y, r.first, col::dim);
    c.textRight(c.w() - 6, y, r.second, col::text);
    y += st;
  }
  if (!tight && y + 2 + 9 <= limit) {                        // loot totals fit on the taller screen only
    c.text(colW + 6, y + 2, "Loot won", col::dim);   c.textRight(c.w() - 6, y + 2, fmtNum(s.lootTaken), col::good);
  }
}

// ------------------------------------------------------------------ settings
namespace {
enum SetAct { ASound, AVolume, AEco, AFast, AShare, ALed, ASaveNote, ACheckStart, ACheckNow, ARename, ACode, AReset, ABlocked, AInfo };
}

std::vector<Ui::SettingRow> Ui::settingsRows() const {
  const RadioInfo& r = radio_;
  std::vector<SettingRow> o;
  o.push_back({"Sound", settings.sound ? "on" : "muted", settings.sound ? col::good : col::dim, ASound});
  o.push_back({"Volume", std::to_string(settings.volume) + " / 3", settings.sound ? col::text : col::dim, AVolume});
  o.push_back({"Eco mode", settings.eco ? "on" : (ecoOn_ ? "off (auto: low battery)" : "off"), settings.eco || ecoOn_ ? col::good : col::dim, AEco});
  o.push_back({"LED alerts", !settings.led ? "off" : r.ledFound ? "on" : "on (no LED found)", settings.led && r.ledFound ? col::good : col::dim, ALed});
  o.push_back({"Save notice", settings.saveNotice ? "on" : "off", settings.saveNotice ? col::good : col::dim, ASaveNote});
  if (updatesSupported) {
    o.push_back({"Check on start", settings.checkUpdates ? "on" : "off", settings.checkUpdates ? col::good : col::dim, ACheckStart});
    std::string v; uint16_t vc = col::accent;
    switch (update.state) {
      case StoreUpdate::Checking: v = "checking..."; vc = col::warn; break;
      case StoreUpdate::UpToDate: v = "up to date (v" + update.latest + ")"; vc = col::good; break;
      case StoreUpdate::Available: v = "v" + update.latest + " available!"; vc = col::good; break;
      case StoreUpdate::Failed: v = "failed: " + update.error; vc = col::bad; break;
      default: v = "> Enter"; break;
    }
    o.push_back({"Check for updates", v, vc, ACheckNow});
  }
  o.push_back({"Rename people", ">", col::accent, ARename});
  o.push_back({"Enter a code", ">", col::accent, ACode});
  o.push_back({"Reset game", ">", col::bad, AReset});
  o.push_back({"Blocked senders", std::to_string(e_.chat.blocked.size()) + (e_.chat.blocked.empty() ? "" : "  (Enter clears)"), e_.chat.blocked.empty() ? col::dim : col::warn, ABlocked});
  o.push_back({"Fast when charging", settings.fastCharge ? (r.charging ? "on (x4 now)" : "on") : "off", settings.fastCharge ? col::good : col::dim, AFast});
  o.push_back({"Save share card", "> Enter", col::accent, AShare});
  o.push_back({"Radio", r.status, (r.lora || r.ble) ? col::good : col::bad, AInfo});
  o.push_back({"LoRa", r.lora ? "active" : "not available", r.lora ? col::good : col::dim, AInfo});
  o.push_back({"Bluetooth", r.ble ? "active" : "not available", r.ble ? col::good : col::dim, AInfo});
  char b[64];
  if (r.gpsFix) std::snprintf(b, sizeof b, "%.4f, %.4f (%d)", r.lat, r.lon, r.sats);
  else if (r.gpsAlive) std::snprintf(b, sizeof b, "searching, %d sats", r.sats);
  else std::snprintf(b, sizeof b, "no data");
  o.push_back({"GPS", b, r.gpsFix ? col::good : r.gpsAlive ? col::warn : col::dim, AInfo});
  o.push_back({"Dropped", std::to_string(r.droppedFrames) + " frames", col::text, AInfo});
  o.push_back({"Battery", r.battery < 0 ? std::string("not reported") : std::to_string(std::min(100, r.battery)) + "%" + (r.charging ? " charging" : ""),
               r.battery >= 0 && r.battery <= kEcoAutoBattery && !r.charging ? col::bad : col::text, AInfo});
  o.push_back({"Version", std::string("v") + kAppVersion + (update.state == StoreUpdate::Available ? "  (update: v" + update.latest + ")" : ""), col::text, AInfo});
  o.push_back({"Discord", "discord.gg/FWJcjj6DQK", col::accent, AInfo});
  if (e_.upd.version) o.push_back({"Balance pack", "v" + std::to_string(e_.upd.version), col::text, AInfo});
  if (!r.note.empty()) o.push_back({"Note", r.note, col::warn, AInfo});
  return o;
}

void Ui::activateSetting(int action) {
  switch (action) {
    case ASound: settings.sound = !settings.sound; settingsDirty_ = true; break;
    case AVolume: settings.volume = (settings.volume + 1) % 4; settingsDirty_ = true; break;
    case AEco: settings.eco = !settings.eco; settingsDirty_ = true; break;
    case AFast: settings.fastCharge = !settings.fastCharge; settingsDirty_ = true; break;
    case AShare: shareReq_ = true; break;
    case ALed: settings.led = !settings.led; settingsDirty_ = true; break;
    case ASaveNote: settings.saveNotice = !settings.saveNotice; settingsDirty_ = true; break;
    case ACheckStart: settings.checkUpdates = !settings.checkUpdates; settingsDirty_ = true; break;
    case ACheckNow: if (update.state != StoreUpdate::Checking) { updateReq_ = true; update.state = StoreUpdate::Checking; } break;
    case ARename: promptName(false); break;
    case ACode: mode_ = Mode::Code; codeBuf_.clear(); codeMsg_.clear(); break;
    case AReset: mode_ = Mode::ConfirmReset; break;
    case ABlocked: if (!e_.chat.blocked.empty()) { e_.chat.unblockAll(); saveReq_ = true; } break;
    default: break;
  }
}

void Ui::drawSettings(Canvas& c) {
  const bool tight = c.h() < 150;
  const int st = tight ? 11 : 13, top = 18, hintY = c.h() - 26;
  auto rows = settingsRows();
  const int n = static_cast<int>(rows.size());
  setSel_ = std::max(0, std::min(setSel_, n - 1));
  const int vis = std::max(3, (hintY - top) / st);
  if (setSel_ < setTop_) setTop_ = setSel_;
  if (setSel_ >= setTop_ + vis) setTop_ = setSel_ - vis + 1;
  setTop_ = std::max(0, std::min(setTop_, std::max(0, n - vis)));
  const int labelW = c.w() * 45 / 100;
  for (int i = 0; i < vis && setTop_ + i < n; i++) {
    const SettingRow& r = rows[setTop_ + i];
    int y = top + i * st;
    const bool on = setTop_ + i == setSel_;
    if (on) c.rect(0, y - 1, c.w(), st, col::line);
    c.text(6, y, Canvas::fit(r.label, labelW - 8), on ? col::text : col::dim);
    c.text(labelW, y, Canvas::fit(r.value, c.w() - labelW - 8), r.vcol);
  }
  if (setTop_ > 0) c.textRight(c.w() - 4, top - 1, "^", col::dim);
  if (setTop_ + vis < n) c.textRight(c.w() - 4, hintY - 10, "v", col::dim);
  const int act = rows[setSel_].action;
  const char* hint = act == AInfo ? "F/X move" : act == AShare || act == ABlocked || act == ACheckNow || act == ARename || act == ACode || act == AReset ? "Enter select    F/X move" : "Enter change    F/X move";
  c.text(8, hintY, hint, col::dim);
}

}  // namespace cz
