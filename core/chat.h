// Short public messages over the radios (LoRa and Bluetooth carry the same frame). Anyone in range can read them, so
// the module is defensive: text is sanitised, duplicates (the same frame arriving by both radios) are dropped, senders
// are rate-limited, and the player can block a sender. Frames are plain text, not encrypted.
#pragma once
#include <deque>
#include <functional>
#include <string>
#include <vector>
#include "bytes.h"
#include "protocol.h"
#include "stats.h"
#include "types.h"

namespace cz {

struct ChatMsg {
  uint32_t from = 0;
  std::string name;       // sender's civilization name (or "Unknown" if no beacon was heard yet)
  std::string text;
  uint32_t atS = 0;
  bool mine = false;
};

class Chat {
 public:
  static constexpr size_t kMaxText = 40;        // characters per message (a radio frame is 64 bytes)
  static constexpr size_t kKeep = 24;           // messages kept
  static constexpr size_t kMaxBlocked = 16;
  static constexpr uint32_t kSendGapS = 5;      // minimum time between our own messages
  static constexpr uint32_t kRecvGapS = 3;      // minimum time between messages from one sender
  static constexpr size_t kMaxPerMinute = 12;   // accepted messages per minute in total

  std::deque<ChatMsg> msgs;
  std::vector<uint32_t> blocked;
  uint32_t unread = 0;

  // wiring (set by the Engine)
  std::function<void(uint8_t, uint32_t, const std::vector<uint8_t>&)> send;
  std::function<uint32_t()> selfId;
  std::function<std::string(uint32_t)> nameOf;  // "" if the sender is not a known peer
  Stats* stats = nullptr;
  EventLog* log = nullptr;

  // Printable ASCII only, spaces collapsed, trimmed, cut to kMaxText. "" if nothing is left.
  static std::string clean(const std::string& raw);

  // Send a public message. Returns false (nothing sent) if it is empty or we are sending too fast.
  bool post(const std::string& text, uint32_t nowS);
  void onPacket(const Frame& f, uint32_t nowS);

  bool isBlocked(uint32_t id) const;
  bool block(uint32_t id);                      // false if already blocked or the list is full
  void unblockAll() { blocked.clear(); }
  void markRead() { unread = 0; }
  void clearMessages() { msgs.clear(); unread = 0; seen_.clear(); lastFrom_.clear(); recent_.clear(); }

  void write(ByteWriter& w) const;              // block list only: messages are not saved
  bool read(ByteReader& r);

 private:
  struct Seen { uint32_t src; uint16_t id; uint32_t atS; };
  struct Last { uint32_t src; uint32_t atS; };
  std::deque<Seen> seen_;
  std::vector<Last> lastFrom_;
  std::deque<uint32_t> recent_;                 // arrival times of accepted messages
  uint16_t nextId_ = 1;
  uint32_t lastSendS_ = 0;
  bool sentAny_ = false;
};

}  // namespace cz
