// Developer attestation. A device that holds the developer's secret can prove it to a neighbour, and a neighbour that
// verifies the proof receives a research gift. The proof is an Ed25519 signature over a fresh challenge from the
// RECEIVER (so recordings cannot be replayed) bound to both device ids. Only the PUBLIC key is in the app, so reading
// the code cannot help anyone forge a proof; only the holder of the secret key can answer a challenge.
#pragma once
#include <cstdint>
#include <functional>
#include <vector>
#include "protocol.h"
#include "rng.h"
#include "types.h"

namespace cz {

class Attestation {
 public:
  Attestation(Rng& rng, EventLog& log) : rng_(rng), log_(log) {}

  // wiring (set by Engine)
  std::function<void(uint8_t type, uint32_t dst, const std::vector<uint8_t>& payload)> send;
  std::function<uint32_t()> selfId;
  std::function<void(uint32_t fromId, uint8_t role, uint32_t nowS)> onGift;   // a proof for `role` checked out
  std::function<bool(uint8_t role)> canReceive;                    // false if meeting that role could change nothing for this device
  std::function<void(uint32_t fromId, uint8_t form, uint32_t nowS)> onMember;   // a neighbour CLAIMS to belong to a collective (unproven)
  std::function<uint8_t()> formBits;                               // beacon bits 3..5 for the collective(s) this device announces

  // One public key per developer role: 1 = Singularity, 2 = Warmind, 3 = Omega (enabled when not all zero).
  uint8_t pub[32] = {0};                // role 1
  uint8_t pubWarmind[32] = {0};         // role 2
  uint8_t pubOmega[32] = {0};           // role 3
  const uint8_t* pubFor(int role) const { return role == 2 ? pubWarmind : role == 3 ? pubOmega : pub; }
  bool signer = false;                  // this device holds a secret and answers challenges
  uint8_t role = 1;                     // which role's secret it holds
  uint8_t seed[32] = {0};

  struct Seen { uint32_t id; uint32_t lastS; };
  std::vector<Seen> seen;               // gifts already received (persisted), one per giver per cooldown
  uint32_t giftCooldownS = 24 * 3600;

  // Beacon flag bits: 0..2 = developer signer of role 1..3 (proved by challenge); 3..5 = member of collective 1..3 (a claim).
  uint8_t beaconFlags() const {
    uint8_t f = signer ? static_cast<uint8_t>(1u << (role - 1)) : 0;
    if (formBits) f |= formBits();
    return f;
  }
  bool enabled() const;                 // any role
  bool enabled(int role) const;
  void onBeaconFlags(uint32_t src, uint8_t flags, uint32_t nowS);
  void onPacket(const Frame& f, uint32_t nowS);
  void clearSecret();

 private:
  struct Pending { uint32_t id = 0; uint8_t role = 1; uint8_t nonce[8] = {0}; uint8_t part[2][32] = {{0}}; uint8_t mask = 0; uint32_t startS = 0; };
  struct Rate { uint32_t id; uint32_t lastS; };
  std::vector<Pending> pend_;
  std::vector<Rate> rate_;
  static void message(const uint8_t nonce[8], uint32_t giver, uint32_t receiver, uint8_t role, uint8_t out[20]);
  Rng& rng_;
  EventLog& log_;
};

}  // namespace cz
