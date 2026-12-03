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
  uint32_t converted = 0;       // peoples we saw join a Singularity while we were next to them
  uint32_t fled = 0;            // times our warriors fled in terror

  void write(ByteWriter& w) const {
    w.u8(2);                                                   // stats block version (2 adds converted, fled)
    for (uint32_t v : {trades, raidsWon, raidsLost, defended, plundered, alliances, civsMet, meetings, msgsSent, msgsRecv, peakPop, lootTaken, lootLost, converted, fled}) w.u32(v);
  }
  bool read(ByteReader& r) {
    uint8_t ver = r.u8();
    if (ver != 1 && ver != 2) return false;
    uint32_t* f[] = {&trades, &raidsWon, &raidsLost, &defended, &plundered, &alliances, &civsMet, &meetings, &msgsSent, &msgsRecv, &peakPop, &lootTaken, &lootLost};
    for (uint32_t* p : f) *p = r.u32();
    if (ver == 2) { converted = r.u32(); fled = r.u32(); }
    return r.ok();
  }
};

}  // namespace cz
