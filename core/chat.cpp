#include "chat.h"
#include <algorithm>

namespace cz {

std::string Chat::clean(const std::string& raw) {
  std::string o;
  for (unsigned char ch : raw) {
    if (ch < 0x20 || ch > 0x7E) continue;
    if (ch == ' ' && (o.empty() || o.back() == ' ')) continue;
    o += static_cast<char>(ch);
  }
  while (!o.empty() && o.back() == ' ') o.pop_back();
  if (o.size() > kMaxText) { o.resize(kMaxText); while (!o.empty() && o.back() == ' ') o.pop_back(); }
  return o;
}

bool Chat::isBlocked(uint32_t id) const { return std::find(blocked.begin(), blocked.end(), id) != blocked.end(); }

bool Chat::block(uint32_t id) {
  if (!id || isBlocked(id) || blocked.size() >= kMaxBlocked) return false;
  blocked.push_back(id);
  return true;
}

bool Chat::post(const std::string& text, uint32_t nowS) {
  std::string t = clean(text);
  if (t.empty() || !send || !selfId) return false;
  if (sentAny_ && nowS - lastSendS_ < kSendGapS && nowS >= lastSendS_) return false;
  ByteWriter w;
  w.u16(nextId_++); w.u8(static_cast<uint8_t>(t.size()));
  for (char ch : t) w.u8(static_cast<uint8_t>(ch));
  send(PKT_CHAT, 0, w.buf);
  lastSendS_ = nowS; sentAny_ = true;
  ChatMsg m; m.from = selfId(); m.name = "You"; m.text = t; m.atS = nowS; m.mine = true;
  msgs.push_back(m);
  while (msgs.size() > kKeep) msgs.pop_front();
  if (stats) stats->msgsSent++;
  return true;
}

void Chat::onPacket(const Frame& f, uint32_t nowS) {
  if (isBlocked(f.src)) return;                                    // silently dropped
  ByteReader r(f.payload.data(), f.payload.size());
  uint16_t id = r.u16(); size_t len = r.u8();
  if (!r.ok() || len == 0 || len > kMaxText || r.remaining() < len) return;
  std::string raw;
  for (size_t i = 0; i < len; i++) raw += static_cast<char>(r.u8());
  std::string text = clean(raw);
  if (text.empty()) return;

  // the same frame can arrive over both radios (and be repeated): drop it
  for (const Seen& s : seen_) if (s.src == f.src && s.id == id && nowS - s.atS < 120) return;
  seen_.push_back({f.src, id, nowS});
  while (seen_.size() > 32) seen_.pop_front();

  // per-sender and overall rate limits
  for (Last& l : lastFrom_) if (l.src == f.src) {
    if (nowS >= l.atS && nowS - l.atS < kRecvGapS) return;
    l.atS = nowS; goto sender_ok;
  }
  lastFrom_.push_back({f.src, nowS});
  if (lastFrom_.size() > 24) lastFrom_.erase(lastFrom_.begin());
sender_ok:
  while (!recent_.empty() && nowS - recent_.front() >= 60) recent_.pop_front();
  if (recent_.size() >= kMaxPerMinute) return;
  recent_.push_back(nowS);

  ChatMsg m; m.from = f.src; m.text = text; m.atS = nowS;
  m.name = nameOf ? nameOf(f.src) : std::string();
  if (m.name.empty()) m.name = "Unknown";
  msgs.push_back(m);
  while (msgs.size() > kKeep) msgs.pop_front();
  unread++;
  if (stats) stats->msgsRecv++;
  if (log) log->notifyOnly(EventKind::Message, m.name + ": " + m.text);   // sound / LED / banner; not stored in the event log
}

void Chat::write(ByteWriter& w) const {
  w.u8(static_cast<uint8_t>(blocked.size()));
  for (uint32_t b : blocked) w.u32(b);
}

bool Chat::read(ByteReader& r) {
  std::vector<uint32_t> b;
  for (size_t i = 0, n = r.u8(); i < n && r.ok(); i++) { uint32_t v = r.u32(); if (b.size() < kMaxBlocked) b.push_back(v); }
  if (!r.ok()) return false;
  blocked = b;
  return true;
}

}  // namespace cz
