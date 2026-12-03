#include "ui.h"
#include "version.h"
#include "scene.h"
#include <algorithm>
#include <cmath>

namespace cz {

static const uint16_t kKindCol[] = {col::dim, col::gold, col::accent, col::good, col::bad, col::accent, rgb(255, 240, 200), rgb(255, 60, 60)};
static uint16_t kindColor(EventKind k) { return kKindCol[static_cast<int>(k)]; }

std::string Ui::fmtNum(double v) {
  char b[32];
  if (v < 1000) std::snprintf(b, sizeof b, "%d", static_cast<int>(v));
  else if (v < 1e6) std::snprintf(b, sizeof b, "%.1fk", v / 1e3);
  else if (v < 1e9) std::snprintf(b, sizeof b, "%.1fM", v / 1e6);
  else std::snprintf(b, sizeof b, "%.1fB", v / 1e9);
  return b;
}

std::string Ui::fmtAgo(uint32_t s) {
  char b[24];
  if (s < 10) return "now";
  if (s < 90) std::snprintf(b, sizeof b, "%us", s);
  else if (s < 5400) std::snprintf(b, sizeof b, "%um", s / 60);
  else if (s < 172800) std::snprintf(b, sizeof b, "%uh", s / 3600);
  else std::snprintf(b, sizeof b, "%ud", s / 86400);
  return b;
}

std::vector<std::string> Ui::wrap(const std::string& s, size_t cols) {
  std::vector<std::string> out;
  std::string line, word;
  auto flush = [&]() { if (!line.empty()) out.push_back(line); line.clear(); };
  for (size_t i = 0; i <= s.size(); i++) {
    if (i == s.size() || s[i] == ' ') {
      while (word.size() > cols) { flush(); out.push_back(word.substr(0, cols)); word.erase(0, cols); }
      if (!word.empty()) {
        if (!line.empty() && line.size() + 1 + word.size() > cols) flush();
        line += (line.empty() ? "" : " ") + word;
      }
      word.clear();
    } else word += s[i];
  }
  flush();
  return out;
}

// ------------------------------------------------------------------ input
void Ui::newSuggestion() {
  Rng r(e_.civ.id * 2654435761u + e_.civ.tick * 40503u + (++suggestN_) * 0x9E3779B9u);
  suggestion_ = makeName(r);
}

void Ui::promptName(bool newGame, bool mandatory) {
  mode_ = Mode::Name; nameNewGame_ = newGame; nameMandatory_ = mandatory; nameBuf_.clear(); confirmQuit_ = false;
  newSuggestion();
}

void Ui::commitName() {
  std::string n = cleanName(nameBuf_);
  if (n.empty()) n = suggestion_;
  if (nameNewGame_) e_.resetCivilization(n); else e_.rename(n);
  mode_ = Mode::Normal; nameBuf_.clear(); saveReq_ = true; tab = 0; peerSel_ = 0; logScroll_ = 0; chatSel_ = chatTop_ = 0;
}

void Ui::handleChar(char ch) {
  if (mode_ == Mode::Code) {
    bool ok = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '-';
    if (ok && codeBuf_.size() < 64) { codeBuf_ += static_cast<char>(ch >= 'a' && ch <= 'z' ? ch - 32 : ch); codeMsg_.clear(); }
    return;
  }
  if (mode_ == Mode::Chat) {
    if (ch >= 0x20 && ch <= 0x7E && chatBuf_.size() < Chat::kMaxText && !(ch == ' ' && (chatBuf_.empty() || chatBuf_.back() == ' '))) { chatBuf_ += ch; chatMsg_.clear(); }
    return;
  }
  if (mode_ != Mode::Name || nameBuf_.size() >= kMaxNameLen) return;
  bool ok = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '-' || ch == '\'' || ch == ' ';
  if (!ok) return;
  if (ch == ' ' && (nameBuf_.empty() || nameBuf_.back() == ' ')) return;
  if (ch >= 'a' && ch <= 'z' && (nameBuf_.empty() || nameBuf_.back() == ' ')) ch = static_cast<char>(ch - 32);   // Capitalise words
  nameBuf_ += ch;
}

UiAction Ui::handleNameKey(Key k) {
  switch (k) {
    case Key::Enter: commitName(); break;
    case Key::Backspace: if (!nameBuf_.empty()) nameBuf_.pop_back(); break;
    case Key::Tab: nameBuf_.clear(); newSuggestion(); break;
    case Key::Esc:
      if (nameMandatory_) commitName();                     // first start: Esc just takes the suggested name
      else { mode_ = Mode::Normal; nameBuf_.clear(); }
      break;
    default: break;
  }
  return UiAction::None;
}

UiAction Ui::handleCodeKey(Key k) {
  switch (k) {
    case Key::Enter:
      if (!codeBuf_.empty()) { codeOk_ = e_.redeemCode(codeBuf_, nowS_, codeMsg_); if (codeOk_) saveReq_ = true; codeBuf_.clear(); }
      break;
    case Key::Backspace: if (!codeBuf_.empty()) codeBuf_.pop_back(); break;
    case Key::Esc: mode_ = Mode::Normal; codeBuf_.clear(); codeMsg_.clear(); break;
    default: break;
  }
  return UiAction::None;
}

UiAction Ui::handleKey(Key k) {
  if (k == Key::None) return UiAction::None;
  if (mode_ == Mode::Name) return handleNameKey(k);
  if (mode_ == Mode::Code) return handleCodeKey(k);
  if (mode_ == Mode::Chat) return handleChatKey(k);
  if (mode_ == Mode::Recap) { mode_ = Mode::Normal; recap_.clear(); return UiAction::None; }    // any key closes the summary
  if (mode_ == Mode::ConfirmReset) {
    if (k == Key::Enter) promptName(true); else mode_ = Mode::Normal;
    return UiAction::None;
  }
  if (confirmQuit_) {
    if (k == Key::Enter || k == Key::Q) return UiAction::Quit;
    confirmQuit_ = false;                                   // any other key cancels
    return UiAction::None;
  }
  switch (k) {
    case Key::Esc: case Key::Backspace: case Key::Q: confirmQuit_ = true; break;
    case Key::N: if (tab == PgSettings) promptName(false); break;
    case Key::R: if (tab == PgSettings) mode_ = Mode::ConfirmReset; break;
    case Key::K: if (tab == PgSettings) { mode_ = Mode::Code; codeBuf_.clear(); codeMsg_.clear(); } break;
    case Key::E: if (tab == PgSettings) { settings.eco = !settings.eco; settingsDirty_ = true; } break;
    case Key::B:
      if (tab == PgChat) {
        const auto& m = e_.chat.msgs;
        int idx = static_cast<int>(m.size()) - 1 - chatSel_;
        if (idx >= 0 && idx < static_cast<int>(m.size()) && !m[idx].mine) {
          std::string who = m[idx].name;
          if (e_.chat.block(m[idx].from)) {
            for (size_t i = m.size(); i-- > 0;) if (m[i].from == m[idx].from) { e_.chat.msgs.erase(e_.chat.msgs.begin() + i); }   // hide their old messages too
            chatSel_ = 0; chatTop_ = 0; saveReq_ = true;
            toast(EventKind::Info, "Blocked " + who, nowMs_, 2500);
          }
        }
      }
      break;
    case Key::Left: tab = (tab + kPageCount - 1) % kPageCount; break;
    case Key::Right: case Key::Tab: tab = (tab + 1) % kPageCount; break;
    case Key::N1: tab = PgCiv; break;
    case Key::N2: tab = PgPeers; break;
    case Key::N3: tab = PgChat; break;
    case Key::N4: tab = PgLog; break;
    case Key::N5: tab = PgStats; break;
    case Key::N6: tab = PgSettings; break;
    case Key::M: settings.sound = !settings.sound; settingsDirty_ = true; break;
    case Key::Enter:
      if (tab == PgChat) { mode_ = Mode::Chat; chatBuf_.clear(); chatMsg_.clear(); }
      else if (tab == PgLog) { logView_ = (logView_ + 1) % 3; logScroll_ = 0; }
      else if (tab == PgSettings) { auto rows = settingsRows(); if (setSel_ < static_cast<int>(rows.size())) activateSetting(rows[setSel_].action); }
      break;
    case Key::Up:
      if (tab == PgPeers) peerSel_ = std::max(0, peerSel_ - 1);
      else if (tab == PgChat) chatSel_ = std::min(std::max(0, static_cast<int>(e_.chat.msgs.size()) - 1), chatSel_ + 1);
      else if (tab == PgLog) logScroll_ = std::max(0, logScroll_ - 1);
      else if (tab == PgSettings) setSel_ = std::max(0, setSel_ - 1);
      break;
    case Key::Down:
      if (tab == PgPeers) peerSel_ = std::min(std::max(0, static_cast<int>(e_.dip.peers.size()) - 1), peerSel_ + 1);
      else if (tab == PgChat) chatSel_ = std::max(0, chatSel_ - 1);
      else if (tab == PgLog) logScroll_ = std::min(std::max(0, static_cast<int>(logView_ == 1 ? e_.chronicle.size() : logView_ == 2 ? ERA_COUNT : e_.log.events.size()) - 1), logScroll_ + 1);
      else if (tab == PgSettings) setSel_ = std::min(static_cast<int>(settingsRows().size()) - 1, setSel_ + 1);
      break;
    default: break;
  }
  return UiAction::None;
}

void Ui::toast(EventKind kind, const std::string& text, uint32_t nowMs, uint32_t durationMs) {
  if (kind == EventKind::Awe) { effect_ = kind; effectStartMs_ = nowMs; effectEndMs_ = nowMs + 4500; durationMs = std::max<uint32_t>(durationMs, 7000); }
  if (kind == EventKind::RedDawn) { effect_ = kind; effectStartMs_ = nowMs; effectEndMs_ = nowMs + 20000; durationMs = std::max<uint32_t>(durationMs, 12000); }
  toasts_.push_back({kind, text, nowMs + durationMs});
  if (toasts_.size() > 4) toasts_.pop_front();
}

// ------------------------------------------------------------------ drawing
void Ui::drawHeader(Canvas& c, const RadioInfo& r) {
  c.rect(0, 0, c.w(), 15, col::panel);
  c.hline(0, 15, c.w(), col::line);
  c.text(4, 1, Canvas::fit(e_.civ.name, c.w() / 2 - 10), col::text);
  int xr = c.w() - 4;
  if (r.battery >= 0) {                                   // battery: "87%", "87%+" while charging; red at 15% or less
    char b[12];
    std::snprintf(b, sizeof b, r.charging ? "%d%%+" : "%d%%", std::min(100, r.battery));
    uint16_t bc = r.charging ? col::good : r.battery <= kEcoAutoBattery ? col::bad : r.battery <= 30 ? col::warn : col::text;
    c.textRight(xr, 1, b, bc);
    xr -= c.textWidth(b) + 6;
  }
  if (ecoOn_) { c.textRight(xr, 1, "ECO", col::good); xr -= c.textWidth("ECO") + 6; }
  if (fastOn_) { c.textRight(xr, 1, "x4", col::gold); xr -= c.textWidth("x4") + 6; }
  uint16_t rc = (r.lora || r.ble) ? col::good : col::bad;
  c.textRight(xr, 1, r.status, rc);
}

void Ui::drawTabs(Canvas& c, const RadioInfo&) {
  c.rect(0, c.h() - 14, c.w(), 14, col::panel);
  c.hline(0, c.h() - 14, c.w(), col::line);
  const size_t np = e_.dip.peers.size();
  const uint32_t unread = e_.chat.unread;
  // Three label sets, from roomy to compact. The set is chosen for the worst case (a two-digit peer count and the unread
  // star) so the bar does not change shape while you play.
  static const char* const labels[3][kPageCount] = {{"1 Civ", "2 Peers", "3 Chat", "4 Log", "5 Stats", "6 Settings"},
                                                    {"1 Civ", "2 Peers", "3 Chat", "4 Log", "5 Stats", "6 Set"},
                                                    {"1Civ", "2Peer", "3Chat", "4Log", "5Stat", "6Set"}};
  static const int kPad[3] = {10, 8, 4}, kGap[3] = {4, 3, 2};
  int use = 2;
  for (int s = 0; s < 3; s++) {
    int total = 0;
    for (int i = 0; i < kPageCount; i++) {
      std::string n = labels[s][i];
      if (i == PgPeers) n += "(24)";
      if (i == PgChat) n += "*";
      total += c.textWidth(n) + kPad[s] + kGap[s];
    }
    if (total <= c.w() - 4) { use = s; break; }
  }
  int x = 4;
  for (int i = 0; i < kPageCount; i++) {
    std::string n = labels[use][i];
    if (i == PgPeers && np) n += "(" + std::to_string(np) + ")";
    if (i == PgChat && unread) n += "*";
    int w = c.textWidth(n) + kPad[use];
    if (i == tab) c.rect(x - 3, c.h() - 13, w, 13, col::line);
    c.text(x + kPad[use] / 2 - 1, c.h() - 13, n, i == tab ? col::accent : (i == PgChat && unread) ? col::good : col::dim);
    x += w + kGap[use];
  }
}

void Ui::sceneBlock(Canvas& c, int x, int y, int w, int h, uint32_t nowMs) {
  if (e_.sealedEra.active) drawScript(c, x, y, w, h, e_.sealedEra.script, nowMs);
  else if (e_.member) drawScript(c, x, y, w, h, collectiveScript(e_.form), nowMs);
  else drawScene(c, x, y, w, h, e_.civ.eraIdx(), nowMs, e_.civ.id, e_.civ.pop());
  if (e_.fx.id && nowS_ < e_.fx.untilS) drawSkyFx(c, x, y, w, h, nowMs, e_.fx.id);
  for (int i = 0, n = 0; i < ERA_COUNT; i++)                          // a gold diamond for each wonder raised
    if (e_.wonders & (1u << i)) {
      int px = x + 4 + n * 6, py = y + 4; n++;
      c.pixel(px + 1, py, rgb(60, 40, 0)); c.pixel(px, py + 1, rgb(60, 40, 0)); c.pixel(px + 2, py + 1, rgb(60, 40, 0)); c.pixel(px + 1, py + 2, rgb(60, 40, 0));
      c.pixel(px + 1, py + 1, col::gold);
    }
}

void Ui::drawCiv(Canvas& c, uint32_t nowMs) {
  if (ecoOn_) nowMs &= ~1023u;                              // Eco: the village moves in slow one-second steps
  const Civilization& v = e_.civ;
  const bool tight = c.h() < 150;
  const int st = tight ? 11 : 13;
  const int top = 17, bottom = c.h() - 15;                 // between header and tab bar
  const int stats = st * 5 + 3;                            // techs, pop, resources (2 rows), research
  const int eraRow = tight ? st : 20;
  int y = top;
  char b[64];
  int yr = v.year();
  std::snprintf(b, sizeof b, yr < 0 ? "%d BC" : "%d AD", yr < 0 ? -yr : yr);
  const bool sealed = e_.sealedEra.active, collective = e_.member && !sealed;
  const std::string eraLabel = sealed ? e_.sealedEra.name : collective ? (e_.form == 2 ? "Part of the Warmind" : e_.form == 3 ? "Omega Convergence" : "Part of the Singularity") : eraName(v.eraIdx());
  if (sealed) std::snprintf(b, sizeof b, "%s", e_.sealedEra.year.c_str());
  else if (collective) std::snprintf(b, sizeof b, "%s", e_.form == 2 ? "Age of Wrath" : e_.form == 3 ? "Beyond Ends" : "Beyond Time");
  if (tight) c.text(6, y, eraLabel, sealed || collective ? col::gold : col::accent);
  else c.text(6, y - 1, eraLabel, sealed || collective ? col::gold : col::accent, Font::Big);
  c.textRight(c.w() - 6, y + (tight ? 0 : 3), b, col::dim);
  y += eraRow;
  // the living scene fills whatever height is left
  int sceneH = std::min(64, bottom - y - stats);
  if (sceneH >= 30) { sceneBlock(c, 4, y, c.w() - 8, sceneH, nowMs); c.frame(3, y - 1, c.w() - 6, sceneH + 2, col::line); y += sceneH + 3; }
  const int bx = 78;
  int known = v.techsKnown();
  std::snprintf(b, sizeof b, "Techs %d/%d", known, TECH_COUNT);
  c.text(6, y, b, col::text);
  c.bar(bx + 22, y + 4, c.w() - bx - 22 - 6, 6, static_cast<float>(known) / TECH_COUNT, col::accent);
  y += st;
  std::snprintf(b, sizeof b, "Pop %s", fmtNum(v.popf).c_str());
  c.text(6, y, b, col::text);
  std::string flag = v.atThreshold ? "SINGULARITY!" : v.starving ? "STARVING" : v.droughtLeft ? "drought" : v.personalityLabel();
  uint16_t fc = v.atThreshold ? col::gold : v.starving ? col::bad : v.droughtLeft ? col::warn : col::dim;
  c.textRight(c.w() - 6, y, flag, fc);
  int popBar = c.w() - bx - 22 - 6 - c.textWidth(flag) - 8;
  c.bar(bx + 22, y + 4, std::max(20, popBar), 6, v.popf / std::max(1.f, v.popCap()), v.starving ? col::bad : col::good);
  y += st;
  static const uint16_t rc[] = {col::food, col::wood, col::stone, col::metal, col::know};
  {
    // Resources in two rows of up to three, with their full names (Knowledge shortens to Know if the column is narrow).
    const int colW = (c.w() - 8) / 3, sp = Canvas::charW(Font::Small);
    for (int r = 0; r < RES_COUNT; r++) {
      const std::string num = fmtNum(v.res[r]);
      std::string name = resName(r);
      if (c.textWidth(name) + sp + c.textWidth(num) > colW - 2) name = name.substr(0, 4);
      int x = 6 + (r % 3) * colW, yy = y + (r / 3) * st;
      x = c.text(x, yy, name, rc[r]);
      c.text(x + sp, yy, num, col::text);
    }
    y += st * 2;
  }
  std::string research = sealed ? (e_.sealedEra.lines.size() > 2 ? e_.sealedEra.lines[2] : std::string()) : collective ? std::string(e_.form == 2 ? "You are one with the war." : e_.form == 3 ? "You are beyond all ends." : "You are one with the whole.") : v.targetTech >= 0 ? std::string("Researching ") + techDef(v.targetTech).name : "Choosing next goal...";
  c.text(6, y, Canvas::fit(research, c.w() - 12), col::gold);
}

void Ui::drawPeers(Canvas& c, uint32_t nowS) {
  const auto& peers = e_.dip.peers;
  if (peers.empty()) {
    c.text(10, 40, "No other civilizations met yet.", col::dim);
    c.text(10, 56, "Stay within radio range of another", col::dim);
    c.text(10, 69, "CardputerZero running this app.", col::dim);
    return;
  }
  int sel = std::min(peerSel_, static_cast<int>(peers.size()) - 1);
  const bool tight = c.h() < 150;
  const int rows = (c.h() - 32) / 13, listW = c.w() * 150 / 320;
  int first = std::max(0, std::min(sel - rows / 2, static_cast<int>(peers.size()) - rows));
  for (int i = 0; i < rows && first + i < static_cast<int>(peers.size()); i++) {
    const Peer& p = peers[first + i];
    int y = 18 + i * 13;
    bool on = first + i == sel;
    if (on) c.rect(0, y - 1, listW, 13, col::line);
    bool near = e_.dip.inRange(p, nowS);
    c.rect(4, y + 4, 5, 5, near ? col::good : col::dim);
    c.text(13, y, Canvas::fit(p.name, listW - 30), p.allied ? col::good : col::text);
    uint8_t pf = entityFormOf(p.flags);
    if (e_.dip.isRival(p.id)) c.textRight(listW - (p.allied ? 12 : 3) - (pf ? 9 : 0), y, "R", col::bad);
    if (pf) c.textRight(listW - (p.allied ? 12 : 3), y, pf == 2 ? "W" : pf == 3 ? "O" : "S", pf == 2 ? col::bad : pf == 3 ? col::gold : col::accent);
    if (p.allied) c.textRight(listW - 3, y, "A", col::good);
  }
  c.rect(listW, 17, 1, c.h() - 32, col::line);
  const Peer& p = peers[sel];
  int x = listW + 8, y = 19;
  c.text(x, y, Canvas::fit(p.name, c.w() - x - 4), col::text); y += tight ? 12 : 15;
  {
    uint8_t pf = entityFormOf(p.flags);
    std::string era = pf == 2 ? "Warmind" : pf == 3 ? "Omega" : pf == 1 ? "Singularity" : eraName(p.era);
    c.text(x, y, Canvas::fit(era, c.w() - x - 4), pf == 2 ? col::bad : pf == 3 ? col::gold : col::accent); y += tight ? 12 : 14;
  }
  char b[64];
  const std::pair<const char*, std::string> rowsv[] = {
    {"Pop", fmtNum(p.pop)}, {"Attack", fmtNum(p.atk)}, {"Defense", fmtNum(p.def)},
    {"Met", std::to_string(p.encounters) + "x"},
    {"Heard", e_.dip.inRange(p, nowS) ? std::string("in range") : fmtAgo(nowS - std::min(nowS, p.lastHeardS)) + " ago"},
  };
  for (auto& r : rowsv) { c.text(x, y, r.first, col::dim); c.textRight(c.w() - 6, y, r.second, col::text); y += tight ? 11 : 12; }
  std::snprintf(b, sizeof b, "Relation %+d", p.relation);
  c.text(x, y, b, p.relation > 20 ? col::good : p.relation < -20 ? col::bad : col::dim);
  if (tight) {
    if (e_.dip.isRival(p.id)) c.textRight(c.w() - 6, y, "RIVAL", col::bad);
    else if (p.allied) c.textRight(c.w() - 6, y, "ALLY", col::good);
    else if (p.relation < -50) c.textRight(c.w() - 6, y, "hostile", col::bad);
    return;
  }
  y += 13;
  if (e_.dip.isRival(p.id)) c.text(x, y, "RIVAL", col::bad);
  else if (p.allied) c.text(x, y, "ALLIED", col::good);
  else if (p.relation < -50) c.text(x, y, "hostile", col::bad);
}

void Ui::drawLog(Canvas& c) {
  if (logView_ == 1) { drawChronicle(c); return; }
  if (logView_ == 2) { drawWonders(c); return; }
  const auto& ev = e_.log.events;
  if (ev.empty()) { c.text(10, 40, "Nothing has happened yet.", col::dim); return; }
  int y = 18;
  int idx = static_cast<int>(ev.size()) - 1 - logScroll_;
  const int bottom = c.h() - 16;
  while (idx >= 0 && y < bottom) {
    const Event& e = ev[idx--];
    std::string prefix = e.whileAway ? "~ " : "";
    auto lines = wrap(prefix + e.text, (c.w() - 20) / 6);
    for (size_t i = 0; i < lines.size() && y < bottom - 8; i++) {
      if (i == 0) c.rect(3, y + 3, 4, 7, kindColor(e.kind));
      c.text(11, y, lines[i], e.kind == EventKind::Info ? col::dim : col::text);
      y += 12;
    }
    y += 1;
  }
  if (logScroll_ > 0) c.textRight(c.w() - 4, 18, "^ newer", col::dim);
  c.textRight(c.w() - 4, c.h() - 26, "Enter: more", col::dim);
}

void Ui::drawChronicle(Canvas& c) {
  const auto& ch = e_.chronicle;
  c.text(8, 17, "Chronicle", col::gold);
  c.textRight(c.w() - 4, 17, "Enter: wonders", col::dim);
  int y = 31;
  const int bottom = c.h() - 16;
  int idx = static_cast<int>(ch.size()) - 1 - logScroll_;
  while (idx >= 0 && y < bottom - 8) {
    const auto& e = ch[idx--];
    char b[24]; std::snprintf(b, sizeof b, e.year < 0 ? "%d BC" : "%d AD", e.year < 0 ? -e.year : e.year);
    c.rect(3, y + 3, 4, 7, col::gold);
    c.text(11, y, b, col::dim);
    auto lines = wrap(e.text, (c.w() - 20 - 66) / 6);
    for (size_t i = 0; i < lines.size() && y < bottom - 8; i++) { c.text(11 + 66, y, lines[i], col::text); y += 12; }
    if (lines.empty()) y += 12;
  }
}

void Ui::drawToast(Canvas& c, uint32_t nowMs) {
  while (!toasts_.empty() && nowMs > toasts_.front().untilMs) toasts_.pop_front();
  if (toasts_.empty()) return;
  const Toast& t = toasts_.back();
  uint16_t k = kindColor(t.kind);
  auto lines = wrap(t.text, (c.w() - 20) / 6);
  int h = 6 + 12 * static_cast<int>(std::min<size_t>(lines.size(), 3));
  c.rect(4, 19, c.w() - 8, h, col::panel);
  c.frame(4, 19, c.w() - 8, h, k);
  for (size_t i = 0; i < lines.size() && i < 3; i++) c.text(9, 22 + 12 * static_cast<int>(i), lines[i], col::text);
}

void Ui::drawReset(Canvas& c) {
  const int m = c.w() >= 300 ? 30 : 6, y0 = (c.h() - 82) / 2, x = m + 16;
  c.rect(m, y0, c.w() - 2 * m, 82, col::panel);
  c.frame(m, y0, c.w() - 2 * m, 82, col::bad);
  c.text(x, y0 + 6, "Reset civilization?", col::text, Font::Big);
  c.text(x, y0 + 32, "All progress and peers are lost.", col::dim);
  c.text(x, y0 + 45, "You name the new people next.", col::dim);
  c.text(x, y0 + 64, "Enter = continue  other = cancel", col::warn);
}

void Ui::drawName(Canvas& c, uint32_t nowMs) {
  const int m = c.w() >= 300 ? 30 : 6, y0 = (c.h() - 82) / 2, x = m + 12, bw = c.w() - 2 * m - 24;
  c.rect(m, y0, c.w() - 2 * m, 82, col::panel);
  c.frame(m, y0, c.w() - 2 * m, 82, col::accent);
  c.text(x, y0 + 6, nameNewGame_ ? "Name your people" : "Rename your people", col::text, Font::Big);
  c.rect(x, y0 + 30, bw, 16, col::bg);
  c.frame(x, y0 + 30, bw, 16, col::line);
  if (nameBuf_.empty()) c.text(x + 4, y0 + 32, suggestion_, col::dim);
  else c.text(x + 4, y0 + 32, nameBuf_, col::text);
  if ((nowMs / 500) % 2 == 0) c.rect(x + 4 + c.textWidth(nameBuf_), y0 + 33, 1, 11, col::accent);
  c.text(x, y0 + 50, "Enter = OK    Tab = random name", col::warn);
  c.text(x, y0 + 63, nameMandatory_ ? "Type a name, or just press Enter" : "Esc = cancel", col::dim);
}

void Ui::drawCode(Canvas& c, uint32_t nowMs) {
  const int m = c.w() >= 300 ? 30 : 6, y0 = (c.h() - 82) / 2, x = m + 12, bw = c.w() - 2 * m - 24;
  c.rect(m, y0, c.w() - 2 * m, 82, col::panel);
  c.frame(m, y0, c.w() - 2 * m, 82, col::gold);
  c.text(x, y0 + 6, "Enter a code", col::text, Font::Big);
  c.rect(x, y0 + 30, bw, 16, col::bg);
  c.frame(x, y0 + 30, bw, 16, col::line);
  const int maxc = (bw - 8) / 6;
  std::string shown = codeBuf_.size() > static_cast<size_t>(maxc) ? ".." + codeBuf_.substr(codeBuf_.size() - (maxc - 2)) : codeBuf_;
  c.text(x + 4, y0 + 32, shown, col::text);
  if ((nowMs / 500) % 2 == 0) c.rect(x + 4 + c.textWidth(shown), y0 + 33, 1, 11, col::accent);
  if (!codeMsg_.empty()) c.text(x, y0 + 50, Canvas::fit(codeMsg_, bw), codeOk_ ? col::good : col::bad);
  else c.text(x, y0 + 50, "Type your code, then Enter", col::dim);
  c.text(x, y0 + 63, "Esc = close", col::dim);
}

void Ui::drawQuit(Canvas& c) {
  const int m = c.w() >= 300 ? 30 : 6, y0 = (c.h() - 82) / 2, x = m + 16;
  c.rect(m, y0, c.w() - 2 * m, 82, col::panel);
  c.frame(m, y0, c.w() - 2 * m, 82, col::warn);
  c.text(x, y0 + 6, "Quit Civilization?", col::text, Font::Big);
  c.text(x, y0 + 32, "Your people keep their progress,", col::dim);
  c.text(x, y0 + 45, "but meet no one while closed.", col::dim);
  c.text(x, y0 + 64, "Enter = quit    other key = stay", col::warn);
}

void Ui::render(Canvas& c, uint32_t nowMs, uint32_t nowS, const RadioInfo& radio) {
  nowS_ = nowS; nowMs_ = nowMs; radio_ = radio;
  ecoOn_ = settings.eco || (radio.battery >= 0 && radio.battery <= kEcoAutoBattery && !radio.charging);
  fastOn_ = settings.fastCharge && radio.charging;
  c.clear();
  if (tab == PgChat) e_.chat.markRead();
  switch (tab) {
    case 0: drawCiv(c, nowMs); break;
    case 1: drawPeers(c, nowS); break;
    case 2: drawChat(c); break;
    case 3: drawLog(c); break;
    case 4: drawStats(c); break;
    default: drawSettings(c); break;
  }
  drawHeader(c, radio);
  drawTabs(c, radio);
  if (nowS < e_.dip.dreadUntilS) drawComet(c, nowMs);
  drawEffect(c, nowMs);
  drawToast(c, nowMs);
  if (mode_ == Mode::ConfirmReset) drawReset(c);
  if (mode_ == Mode::Name) drawName(c, nowMs);
  if (mode_ == Mode::Code) drawCode(c, nowMs);
  if (mode_ == Mode::Chat) drawChatBox(c, nowMs);
  if (mode_ == Mode::Recap) drawRecap(c);
  if (confirmQuit_) drawQuit(c);
}


// ------------------------------------------------------------------ full-screen effects
namespace {
inline void tintPx(Canvas& c, int x, int y, uint16_t col, int a) { c.pixel(x, y, mix(c.get(x, y), col, std::max(0, std::min(255, a)))); }
}

// The Red Dawn comet: a red fireball with a long glowing tail crosses the screen every 24 s for as long as the Dread lasts.
void Ui::drawComet(Canvas& c, uint32_t nowMs) {
  const uint32_t cycle = 24000, flight = 7000;
  uint32_t u = nowMs % cycle;
  if (u >= flight) return;
  float t = static_cast<float>(u) / flight;
  const float W = static_cast<float>(c.w()), H = static_cast<float>(c.h());
  auto pos = [&](float tt, float& x, float& y) { x = W * (1.08f - 1.2f * tt); y = 18 + (H - 52) * (0.1f + 0.75f * tt) - 10.f * std::sin(tt * 6.f); };
  float hx, hy; pos(t, hx, hy);
  for (int i = 130; i >= 1; i--) {                                // the tail: older positions, fainter and wider apart
    float x, y; pos(std::max(0.f, t - i * 0.0032f), x, y);
    int a = 200 - i * 3 / 2;
    uint16_t cc = i < 34 ? rgb(255, 160, 70) : rgb(255, 50, 30);
    tintPx(c, static_cast<int>(x), static_cast<int>(y), cc, a);
    if (i < 70) { tintPx(c, static_cast<int>(x), static_cast<int>(y) + 1, cc, a / 2); tintPx(c, static_cast<int>(x) + 1, static_cast<int>(y), cc, a / 3); }
  }
  for (int r = 7; r >= 1; r--)                                   // the head: glow, flame, white-hot core
    for (int dy = -r; dy <= r; dy++) for (int dx = -r; dx <= r; dx++)
      if (dx * dx + dy * dy <= r * r) tintPx(c, static_cast<int>(hx) + dx, static_cast<int>(hy) + dy, r > 4 ? rgb(255, 40, 20) : r > 2 ? rgb(255, 150, 50) : rgb(255, 245, 210), r > 4 ? 40 : r > 2 ? 140 : 235);
}

// Awe: a golden-white flash with rings spreading out. Red Dawn: the whole screen turns blood red and throbs like a drum.
void Ui::drawEffect(Canvas& c, uint32_t nowMs) {
  if (effect_ != EventKind::Awe && effect_ != EventKind::RedDawn) return;
  if (nowMs >= effectEndMs_ || nowMs < effectStartMs_) { effect_ = EventKind::Info; return; }
  const uint32_t el = nowMs - effectStartMs_, total = effectEndMs_ - effectStartMs_;
  const int W = c.w(), H = c.h();
  if (effect_ == EventKind::Awe) {
    float f = 1.f - static_cast<float>(el) / total;
    int a = static_cast<int>(210 * f * f);
    for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) tintPx(c, x, y, rgb(255, 244, 205), a);
    float ph = static_cast<float>(el) / total;
    for (int k = 0; k < 3; k++) {                                // three rings spreading from the centre
      float r = (ph * 1.6f - k * 0.18f) * W * 0.55f;
      if (r < 2) continue;
      for (int i = 0; i < 360; i += 2) { float ang = i * 0.0174533f; tintPx(c, W / 2 + static_cast<int>(std::cos(ang) * r), H / 2 + static_cast<int>(std::sin(ang) * r * 0.55f), rgb(255, 215, 110), static_cast<int>(200 * f)); }
    }
    return;
  }
  float fade = el < 1000 ? el / 1000.f : el > total - 4000 ? (total - el) / 4000.f : 1.f;
  float beat = 0.5f + 0.5f * std::sin(static_cast<float>(el) * 6.2831853f / 1200.f);      // a drum beat every 1.2 s
  beat = beat * beat;
  for (int y = 0; y < H; y++)
    for (int x = 0; x < W; x++) {
      float dx = (x - W * 0.5f) / (W * 0.5f), dy = (y - H * 0.5f) / (H * 0.5f), edge = std::min(1.f, dx * dx * 0.6f + dy * dy * 0.6f);
      int a = static_cast<int>((130 + 70 * beat + 80 * edge) * fade);
      tintPx(c, x, y, rgb(225, 10, 10), a);
    }
  if (el < 7000 && (el / 350) % 4 != 3) {                         // the warning, flickering for the first seconds
    const std::string t1 = "THE WARMIND";
    const std::string t2 = "HAS FOUND YOU";
    int y = H / 2 - 18;
    c.text((W - c.textWidth(t1, Font::Big)) / 2 + 1, y + 1, t1, rgb(40, 0, 0), Font::Big);
    c.text((W - c.textWidth(t1, Font::Big)) / 2, y, t1, rgb(255, 235, 200), Font::Big);
    c.text((W - c.textWidth(t2, Font::Big)) / 2 + 1, y + 21, t2, rgb(40, 0, 0), Font::Big);
    c.text((W - c.textWidth(t2, Font::Big)) / 2, y + 20, t2, rgb(255, 235, 200), Font::Big);
  }
}

void Ui::drawWonders(Canvas& c) {
  c.text(8, 17, "Wonders " + std::to_string(wonderCount(e_.wonders)) + "/" + std::to_string(ERA_COUNT), col::gold);
  c.textRight(c.w() - 4, 17, "Enter: events", col::dim);
  const int top = 30, st = 12, bottom = c.h() - 16, vis = std::max(3, (bottom - top) / st);
  int first = std::max(0, std::min(logScroll_, ERA_COUNT - vis));
  int next = 0; while (next < ERA_COUNT && (e_.wonders & (1u << next))) next++;
  for (int i = 0; i < vis && first + i < ERA_COUNT; i++) {
    int e = first + i, y = top + i * st;
    const WonderDef& w = wonderDef(e);
    const bool built = e_.wonders & (1u << e);
    char b[40]; std::snprintf(b, sizeof b, "+%d%% %s", w.percent, wonderBonusName(w.kind));
    c.rect(4, y + 2, 5, 5, built ? col::gold : col::line);
    c.text(14, y, Canvas::fit(w.name, c.w() * 40 / 100), built ? col::text : col::dim);
    if (built) c.textRight(c.w() - 6, y, b, col::good);
    else c.textRight(c.w() - 6, y, e == next && e <= e_.civ.eraIdx() ? "saving..." : eraName(e), col::dim);
  }
}

// Sky events paint over the scene for a few minutes: meteors, an eclipse, an aurora, a pale comet.
void Ui::drawSkyFx(Canvas& c, int x, int y, int w, int h, uint32_t nowMs, int id) {
  const float t = nowMs / 1000.f;
  if (id == 1) {
    for (int i = 0; i < 9; i++) {
      float ph = std::fmod(t * 0.28f + i * 0.139f, 1.f);
      if (ph > 0.3f) continue;
      float u = ph / 0.3f; uint32_t hh = static_cast<uint32_t>(i * 2654435761u + static_cast<uint32_t>(t * 0.28f + i * 0.139f) * 40503u);
      float sx = x + (hh % w), sy = y + 2 + (hh >> 9) % std::max(1, h / 3);
      for (int k = 0; k < 9; k++) {
        float uu = u - k * 0.03f; if (uu < 0) break;
        tintPx(c, static_cast<int>(sx - uu * 40), static_cast<int>(sy + uu * 26), k == 0 ? rgb(255, 250, 220) : rgb(255, 200, 120), 255 - k * 26);
      }
    }
  } else if (id == 2) {
    for (int j = 0; j < h; j++) for (int i = 0; i < w; i++) tintPx(c, x + i, y + j, rgb(0, 0, 10), 120);
    int cx = x + w / 2, cy = y + h * 28 / 100;
    for (int ang = 0; ang < 360; ang += 6) for (int r = 9; r < 15; r++) {
      float a = (ang + t * 6) * 0.0174533f; tintPx(c, cx + static_cast<int>(std::cos(a) * r), cy + static_cast<int>(std::sin(a) * r), rgb(255, 230, 190), 150 - (r - 9) * 24);
    }
    for (int dy = -8; dy <= 8; dy++) for (int dx = -8; dx <= 8; dx++) if (dx * dx + dy * dy <= 64) c.pixel(cx + dx, cy + dy, rgb(2, 2, 6));
  } else if (id == 3) {
    for (int i = 0; i < w; i++) for (int k = 0; k < 3; k++) {
      int yy = y + h * 12 / 100 + k * (h / 10) + static_cast<int>(std::sin(i * 0.05f + t * 0.5f + k * 1.7f) * h * 0.07f);
      uint16_t cc = k == 0 ? rgb(80, 255, 170) : k == 1 ? rgb(60, 220, 230) : rgb(170, 110, 255);
      for (int d = 0; d < 9; d++) tintPx(c, x + i, yy + d, cc, 70 - d * 7);
    }
  } else if (id == 4) {
    float u = std::fmod(t / 24.f, 1.f); float hx = x + w * (1.05f - 1.1f * u), hy = y + h * (0.12f + 0.3f * u);
    for (int k = 60; k >= 1; k--) tintPx(c, static_cast<int>(hx + k * 1.4f), static_cast<int>(hy - k * 0.45f), k < 20 ? rgb(230, 245, 255) : rgb(120, 190, 255), 200 - k * 3);
    for (int dy = -2; dy <= 2; dy++) for (int dx = -2; dx <= 2; dx++) if (dx * dx + dy * dy <= 5) tintPx(c, static_cast<int>(hx) + dx, static_cast<int>(hy) + dy, rgb(255, 255, 255), 230);
  }
}

void Ui::drawRecap(Canvas& c) {
  const int m = c.w() >= 300 ? 24 : 6, n = static_cast<int>(std::min<size_t>(recap_.size(), 8));
  const int hgt = 46 + 13 * n, y0 = std::max(18, (c.h() - hgt) / 2), x = m + 12;
  c.rect(m, y0, c.w() - 2 * m, hgt, col::panel);
  c.frame(m, y0, c.w() - 2 * m, hgt, col::gold);
  c.text(x, y0 + 5, "While you were away", col::gold, Font::Big);
  for (int i = 0; i < n; i++) c.text(x, y0 + 26 + 13 * i, Canvas::fit(recap_[i], c.w() - 2 * m - 24), i == 0 ? col::dim : col::text);
  c.text(x, y0 + 30 + 13 * n, "Press any key", col::warn);
}

// ------------------------------------------------------------------ share card
void Ui::drawShareCard(Canvas& c, uint32_t nowMs) {
  c.clear(col::bg);
  const Civilization& v = e_.civ; const Stats& s = e_.stats;
  const bool sealed = e_.sealedEra.active, collective = e_.member && !sealed;
  std::string era = sealed ? e_.sealedEra.name : collective ? (e_.form == 2 ? "Part of the Warmind" : e_.form == 3 ? "Omega Convergence" : "Part of the Singularity") : eraName(v.eraIdx());
  c.rect(0, 0, c.w(), 22, col::panel); c.hline(0, 22, c.w(), col::line);
  c.text(8, 3, Canvas::fit(v.name, c.w() - 100, Font::Big), col::gold, Font::Big);
  c.textRight(c.w() - 8, 6, Canvas::fit(era, 110), col::accent);
  const int sceneH = 76;
  sceneBlock(c, 4, 27, c.w() - 8, sceneH, nowMs);
  c.frame(3, 26, c.w() - 6, sceneH + 2, col::line);
  using Row = std::pair<std::string, std::string>;
  const Row a[] = {{"Population", fmtNum(v.popf)}, {"Technologies", std::to_string(v.techsKnown()) + "/" + std::to_string(TECH_COUNT)}, {"Allies", std::to_string(e_.dip.allyCount())}, {"Civs met", std::to_string(s.civsMet)}};
  const Row b[] = {{"Trades", std::to_string(s.trades)}, {"Raids won", std::to_string(s.raidsWon)}, {"Repelled", std::to_string(s.defended)}, {"Converted", std::to_string(s.converted)}};
  int y = 27 + sceneH + 6;
  for (int i = 0; i < 4; i++) {
    c.text(8, y, a[i].first, col::dim); c.textRight(c.w() / 2 - 8, y, a[i].second, col::text);
    c.text(c.w() / 2 + 8, y, b[i].first, col::dim); c.textRight(c.w() - 8, y, b[i].second, col::text);
    y += 11;
  }
  c.textRight(c.w() - 6, c.h() - 10, std::string("Civ Zero ") + kAppVersion + "  -  CardputerZero", col::dim);
}

// ------------------------------------------------------------------ away recap
std::vector<std::string> awayRecap(const AwaySnapshot& a, const AwaySnapshot& b, uint32_t elapsedS, uint32_t turns) {
  std::vector<std::string> o;
  if (elapsedS < 600 || turns == 0) return o;
  o.push_back("Away " + Ui::fmtAgo(elapsedS) + ", " + std::to_string(turns) + " turns passed");
  if (b.era > a.era) o.push_back(std::string("Your people reached the ") + eraName(b.era) + "!");
  if (b.techs > a.techs) o.push_back("+" + std::to_string(b.techs - a.techs) + " technologies");
  if (std::fabs(b.pop - a.pop) >= 1.f) o.push_back("Population " + Ui::fmtNum(a.pop) + " -> " + Ui::fmtNum(b.pop));
  if (b.plundered > a.plundered) o.push_back("Raiders plundered you " + std::to_string(b.plundered - a.plundered) + "x");
  if (b.defended > a.defended) o.push_back("You repelled " + std::to_string(b.defended - a.defended) + " raids");
  if (b.alliances > a.alliances) o.push_back(std::to_string(b.alliances - a.alliances) + " new alliances");
  if (o.size() == 1) return {};                                    // nothing worth interrupting for
  return o;
}

}  // namespace cz
