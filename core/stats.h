// Lifetime statistics for the current civilization. Plain counters; saved in the save file's extension block.
#pragma once
#include <cstdint>
#include "bytes.h"

namespace cz {

struct Stats {
  uint32_t trades = 0;          // trades completed
  uint32_t raidsWon = 0;        // our raids that succeeded
  uint32_t raidsLost = 0;       // our raids that were repelled
  uint32_t defended = 0;        // raids on us that we repelled
  uint32_t plundered = 0;       // raids on us that got through
  uint32_t alliances = 0;       // alliances formed
  uint32_t civsMet = 0;         // different civilizations discovered
  uint32_t meetings = 0;        // repeat meetings with known civilizations
  uint32_t msgsSent = 0, msgsRecv = 0;
  uint32_t peakPop = 0;
  uint32_t lootTaken = 0, lootLost = 0;   // resources gained by our raids / lost to raids on us

  void write(ByteWriter& w) const {
    w.u8(1);                                                   // stats block version
    for (uint32_t v : {trades, raidsWon, raidsLost, defended, plundered, alliances, civsMet, meetings, msgsSent, msgsRecv, peakPop, lootTaken, lootLost}) w.u32(v);
  }
  bool read(ByteReader& r) {
    if (r.u8() != 1) return false;
    uint32_t* f[] = {&trades, &raidsWon, &raidsLost, &defended, &plundered, &alliances, &civsMet, &meetings, &msgsSent, &msgsRecv, &peakPop, &lootTaken, &lootLost};
    for (uint32_t* p : f) *p = r.u32();
    return r.ok();
  }
};

}  // namespace cz
