// Wonders: one great work for every era. A people raises the next one by itself once it has reached the era and saved enough
// stone, wood and metal; each gives a small, permanent bonus. Pure data, no state.
#pragma once
#include <cstdint>
#include "types.h"

namespace cz {

enum WonderBonus : uint8_t { WB_SCIENCE, WB_OUTPUT, WB_CAPACITY, WB_DEFENSE };

struct WonderDef { const char* name; WonderBonus kind; int percent; };

inline const WonderDef& wonderDef(int era) {
  static const WonderDef w[ERA_COUNT] = {
    {"Standing Stones", WB_SCIENCE, 2},     {"Great Ziggurat", WB_CAPACITY, 3},     {"Iron Colossus", WB_DEFENSE, 4},
    {"Grand Library", WB_SCIENCE, 3},       {"Cathedral of Light", WB_CAPACITY, 3}, {"Star Observatory", WB_SCIENCE, 3},
    {"Great Exhibition", WB_OUTPUT, 3},     {"Skyline Tower", WB_CAPACITY, 4},      {"Global Network", WB_SCIENCE, 4},
    {"Space Elevator", WB_OUTPUT, 4},       {"Mind Lattice", WB_SCIENCE, 4},        {"Singularity Spire", WB_DEFENSE, 6}};
  return w[era < 0 ? 0 : era >= ERA_COUNT ? ERA_COUNT - 1 : era];
}
inline const char* wonderBonusName(WonderBonus k) {
  static const char* n[] = {"research", "output", "room to grow", "defense"};
  return n[k];
}

// Sum of the bonuses (as multipliers) of every wonder whose bit is set in `mask`.
struct WonderTotals { float science = 1.f, output = 1.f, capacity = 1.f, defense = 1.f; };
inline WonderTotals wonderTotals(uint32_t mask) {
  WonderTotals t; float s[4] = {0, 0, 0, 0};
  for (int e = 0; e < ERA_COUNT; e++) if (mask & (1u << e)) s[wonderDef(e).kind] += wonderDef(e).percent / 100.f;
  t.science = 1.f + s[WB_SCIENCE]; t.output = 1.f + s[WB_OUTPUT]; t.capacity = 1.f + s[WB_CAPACITY]; t.defense = 1.f + s[WB_DEFENSE];
  return t;
}
inline int wonderCount(uint32_t mask) { int n = 0; for (int e = 0; e < ERA_COUNT; e++) if (mask & (1u << e)) n++; return n; }

}  // namespace cz
