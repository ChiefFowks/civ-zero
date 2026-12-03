// Self-contained tests (no framework). Run: make test
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <array>
#include <string>
#include "../core/ed25519.h"
#include "../core/engine.h"
#include "../core/tunables.h"
#include "ed25519_vectors.h"

using namespace cz;

static int g_fail = 0, g_pass = 0;
#define CHECK(cond) do { if (cond) g_pass++; else { g_fail++; std::printf("  FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); } } while (0)
#define RUN(fn) do { std::printf("%-34s", #fn); int before = g_fail; fn(); std::printf("%s\n", g_fail == before ? "ok" : "FAILED"); } while (0)

// Move every queued frame from one engine to the other.
static void deliver(Engine& from, Engine& to, uint32_t now) {
  for (auto& f : from.takeOutbox()) to.onPacket(f.data(), f.size(), now);
}
// One "second" of radio time between two engines in range.
static void exchange(Engine& a, Engine& b, uint32_t now) {
  a.poll(now); b.poll(now);
  for (int i = 0; i < 4; i++) { deliver(a, b, now); deliver(b, a, now); }
}
static float totalRes(const Engine& e, int r) {
  float tmp[RES_COUNT] = {0}; e.dip.escrow(tmp);
  return e.civ.res[r] + tmp[r];
}
static void peaceful(Engine& e) { e.civ.pers = {0.05f, 0.f, false}; }
static void imbalance(Engine& a, Engine& b) {  // A has food, wants wood; B the reverse
  a.civ.popf = b.civ.popf = 20; a.civ.targetTech = b.civ.targetTech = -1;
  a.civ.res[FOOD] = 500; a.civ.res[WOOD] = 0;  a.civ.res[STONE] = 40;
  b.civ.res[FOOD] = 10;  b.civ.res[WOOD] = 400; b.civ.res[STONE] = 40;
}
struct CountSink : IAlertSink {
  int n = 0; int byKind[8] = {0};
  void notify(const Event& e) override { n++; byKind[static_cast<int>(e.kind)]++; }
};

// ------------------------------------------------------------------------
void test_determinism() {
  Engine a(42), b(42), c(43);
  for (int i = 0; i < 3000; i++) { a.tick(); b.tick(); c.tick(); }
  CHECK(a.serialize() == b.serialize());
  CHECK(a.serialize() != c.serialize());
  CHECK(a.civ.name == b.civ.name && a.civ.name != c.civ.name);
}

void test_progression_and_sanity() {
  for (uint32_t seed = 1; seed <= 12; seed++) {
    Engine e(seed);
    peaceful(e);
    int i = 0;
    for (; i < 100000 && !e.civ.atThreshold; i++) {
      e.tick();
      Civilization& c = e.civ;
      bool sane = std::isfinite(c.popf) && c.popf >= B::MIN_POP - 0.001f;
      for (int r = 0; r < RES_COUNT; r++) sane = sane && std::isfinite(c.res[r]) && c.res[r] >= -0.01f;
      float js = 0; for (int j = 0; j < J_COUNT; j++) js += c.job[j];
      sane = sane && std::fabs(js - 1.f) < 0.01f;
      if (!sane) { CHECK(sane); return; }
    }
    CHECK(e.civ.atThreshold);
    CHECK(i > 20000 && i < 100000);  // takes weeks, not hours, at 60 s/tick
  }
}

void test_wisdom() {
  Civilization c;
  CHECK(std::fabs(c.wisdom() - B::BASE_WISDOM) < 1e-4f);
  c.techMask = (1ull << TECH_COUNT) - 1;
  CHECK(std::fabs(c.wisdom() - 1.f) < 1e-4f);
  Civilization d; d.techMask = 0xFF;
  CHECK(d.wisdom() > B::BASE_WISDOM && d.wisdom() < 1.f);
}

// Same situation, same stockpiles: a primitive tribe's job split should be erratic,
// an advanced civilization's should be consistent (low noise => better choices).
void test_better_choices_with_wisdom() {
  auto cv = [](uint64_t techMask, int job) {
    Civilization base;
    base.pers = {0.05f, 0, false};
    base.techMask = techMask; base.popf = 100;
    base.res[FOOD] = 800; base.res[WOOD] = 100; base.res[STONE] = 100; base.res[METAL] = 50;
    double sum = 0, sq = 0; int n = 300;
    for (int k = 0; k < n; k++) {
      Rng rng(1000 + k); EventLog log;
      Civilization c = base; c.tick = 6 * 50;   // next tick is a decision tick
      c.step(rng, log, 0, false);
      sum += c.job[job]; sq += c.job[job] * c.job[job];
    }
    double mean = sum / n, var = sq / n - mean * mean;
    return std::sqrt(std::max(0.0, var)) / std::max(1e-6, mean);
  };
  const uint64_t all = (1ull << TECH_COUNT) - 1;
  double dumb = cv(0, J_SCHOLAR), smart = cv(all, J_SCHOLAR);
  std::printf("[scholar-share noise: primitive %.2f vs advanced %.2f] ", dumb, smart);
  CHECK(dumb > smart * 3.0);
  CHECK(cv(0, J_FARM) > cv(all, J_FARM));
}

void test_save_load() {
  Engine a(7);
  for (int i = 0; i < 2000; i++) a.tick();
  std::vector<uint8_t> blob = a.serialize();
  Engine b(999);
  CHECK(b.deserialize(blob));
  CHECK(a.serialize() == b.serialize());
  for (int i = 0; i < 1500; i++) { a.tick(); b.tick(); }
  CHECK(a.serialize() == b.serialize());  // identical future after reload

  std::vector<uint8_t> bad = blob; bad[20] ^= 0x40;
  Engine c(5);
  CHECK(!c.deserialize(bad));
  CHECK(!c.deserialize(std::vector<uint8_t>(blob.begin(), blob.begin() + 30)));

  const char* path = "/tmp/cz_test_save.bin";
  CHECK(a.saveFile(path));
  Engine d(1);
  CHECK(d.loadFile(path));
  CHECK(a.serialize() == d.serialize());
  CHECK(!d.loadFile("/tmp/definitely_missing_file.bin"));
  std::remove(path);
}

void test_protocol() {
  std::vector<uint8_t> payload = {1, 2, 3, 4};
  std::vector<uint8_t> frame = encodeFrame(PKT_BEACON, 0xABCD1234u, 0, payload);
  Frame f;
  CHECK(decodeFrame(frame.data(), frame.size(), f));
  CHECK(f.type == PKT_BEACON && f.src == 0xABCD1234u && f.dst == 0 && f.payload == payload);
  std::vector<uint8_t> bad = frame; bad[frame.size() / 2] ^= 1;
  CHECK(!decodeFrame(bad.data(), bad.size(), f));
  bad = frame; bad[0] = 0x00;
  CHECK(!decodeFrame(bad.data(), bad.size(), f));
  CHECK(!decodeFrame(frame.data(), 5, f));
  std::vector<uint8_t> big(100, 7);
  CHECK(!decodeFrame(big.data(), big.size(), f));
  Engine e(3); e.poll(1000);
  for (auto& fr : e.takeOutbox()) CHECK(fr.size() <= PROTO_MAX_FRAME);
}

void test_fuzz_does_not_crash() {
  Engine e(11); peaceful(e);
  Rng r(99);
  for (int i = 0; i < 30000; i++) {
    uint8_t buf[64]; size_t n = r.irange(0, 64);
    for (size_t k = 0; k < n; k++) buf[k] = static_cast<uint8_t>(r.next());
    if (n >= 3 && r.chance(0.5f)) { buf[0] = PROTO_MAGIC; buf[1] = PROTO_VERSION; buf[2] = static_cast<uint8_t>(r.irange(1, 9)); }
    e.onPacket(buf, n, 5000 + i);
  }
  // valid frames with garbage payloads (CRC fixed up) should also be harmless
  for (int i = 0; i < 20000; i++) {
    std::vector<uint8_t> pl(r.irange(0, 40));
    for (auto& b : pl) b = static_cast<uint8_t>(r.next());
    auto fr = encodeFrame(static_cast<uint8_t>(r.irange(1, 9)), r.next() | 1u, r.chance(0.5f) ? 0 : e.civ.id, pl);
    e.onPacket(fr.data(), fr.size(), 9000 + i);
  }
  CHECK(e.dip.peers.size() <= 24);
  CHECK(std::isfinite(e.civ.popf) && e.civ.popf >= B::MIN_POP);
  for (int i = 0; i < 50; i++) e.tick();
}

void test_discovery_and_alerts() {
  Engine a(1), b(2);
  CountSink sa; a.log.sink = &sa;
  exchange(a, b, 1000);
  CHECK(a.dip.peers.size() == 1 && b.dip.peers.size() == 1);
  CHECK(a.dip.peers[0].name == b.civ.name);
  CHECK(sa.byKind[static_cast<int>(EventKind::Discovery)] == 1);
  bool found = false;
  for (auto& ev : a.log.events) if (ev.kind == EventKind::Discovery && ev.text.find(b.civ.name) != std::string::npos) found = true;
  CHECK(found);
  int before = sa.n;
  exchange(a, b, 1030);   // same civ again must not re-announce a discovery
  CHECK(sa.byKind[static_cast<int>(EventKind::Discovery)] == 1);
  CHECK(sa.n == before);
  CHECK(sa.byKind[static_cast<int>(EventKind::Info)] == 0);   // info never makes noise
}

void test_trade_conserves_resources() {
  Engine a(1), b(2); peaceful(a); peaceful(b); imbalance(a, b);
  float fa = totalRes(a, FOOD) + totalRes(b, FOOD), wa = totalRes(a, WOOD) + totalRes(b, WOOD);
  float a0food = a.civ.res[FOOD], a0wood = a.civ.res[WOOD];
  for (uint32_t s = 0; s < 120; s++) {
    exchange(a, b, 2000 + s);
    CHECK(std::fabs(totalRes(a, FOOD) + totalRes(b, FOOD) - fa) < 0.01f);
    CHECK(std::fabs(totalRes(a, WOOD) + totalRes(b, WOOD) - wa) < 0.01f);
  }
  CHECK(a.civ.res[FOOD] < a0food);   // A gave food
  CHECK(a.civ.res[WOOD] > a0wood);   // and received wood
  CHECK(a.dip.peers[0].relation > 10 && b.dip.peers[0].relation > 10);
}

void test_trade_timeout_refunds() {
  Engine a(1), b(2); peaceful(a); peaceful(b); imbalance(a, b);
  b.dip.t.tradeEveryS = 1000000;            // B stays passive so only A makes an offer
  a.poll(100); deliver(a, b, 100);          // B hears A's beacon
  b.poll(100); deliver(b, a, 100);          // A hears B's beacon
  float before = a.civ.res[FOOD];
  a.poll(101);                              // A makes an offer...
  a.takeOutbox();                           // ...which is lost over the air
  CHECK(a.dip.peers[0].pendTradeId != 0);
  CHECK(a.civ.res[FOOD] < before);          // escrowed out of the stockpile
  CHECK(std::fabs(totalRes(a, FOOD) - before) < 0.01f);  // but still counted (and saved) as ours
  a.poll(101 + a.dip.t.tradeTimeoutS + 5);
  CHECK(a.dip.peers[0].pendTradeId == 0);
  CHECK(std::fabs(a.civ.res[FOOD] - before) < 0.01f);    // refunded in full
}

void test_alliance_forms_with_repeated_meetings() {
  Engine a(1), b(2); peaceful(a); peaceful(b);
  for (int m = 0; m < 4; m++) {
    uint32_t base = 10000 + m * 5000;
    imbalance(a, b);
    for (uint32_t s = 0; s < 200; s += 2) exchange(a, b, base + s);
  }
  CHECK(a.dip.peers[0].encounters >= 4);
  CHECK(a.dip.peers[0].allied && b.dip.peers[0].allied);
  CHECK(a.dip.allyCount() == 1);
}

void test_no_alliance_after_single_meeting() {
  Engine a(1), b(2); peaceful(a); peaceful(b);
  imbalance(a, b);
  for (uint32_t s = 0; s < 300; s += 2) exchange(a, b, 1000 + s);
  CHECK(!a.dip.peers[0].allied && !b.dip.peers[0].allied);
}

void test_alliance_speeds_progress() {
  // Same two worlds; one has an ally in range sharing techs.
  Engine solo(5), withAlly(5), friend_(6);
  peaceful(solo); peaceful(withAlly); peaceful(friend_);
  friend_.civ.techMask = 0x7;  // knows Fire, Stone Tools, Agriculture
  withAlly.civ.res[KNOW] = 200;
  exchange(withAlly, friend_, 100);
  withAlly.dip.peers[0].allied = true; friend_.dip.peers[0].allied = true;
  withAlly.civ.pers.dark = false;
  for (uint32_t s = 0; s < 200; s += 2) exchange(withAlly, friend_, 200 + s);
  CHECK(withAlly.civ.techsKnown() >= 1);
  CHECK(withAlly.civ.techsKnown() > solo.civ.techsKnown());
  // allies also give a research bonus
  Civilization c1 = withAlly.civ, c2 = withAlly.civ;
  Rng r1(1), r2(1); EventLog l1, l2;
  c1.job[J_SCHOLAR] = c2.job[J_SCHOLAR] = 0.3f;
  float k1 = c1.res[KNOW], k2 = c2.res[KNOW];
  c1.step(r1, l1, 0, false); c2.step(r2, l2, 3, false);
  CHECK((c2.res[KNOW] - k2) > (c1.res[KNOW] - k1) * 1.2f);
}

static void setupRaid(Engine& a, Engine& d) {
  a.civ.pers = {0.9f, 0.9f, true};
  a.civ.popf = 100; a.civ.job[J_SOLDIER] = 0.5f;
  d.civ.popf = 30;  d.civ.job[J_SOLDIER] = 0.05f; peaceful(d);
  d.civ.res[FOOD] = 400; d.civ.res[WOOD] = 300; d.civ.res[STONE] = 200; d.civ.res[METAL] = 0;
  a.civ.res[FOOD] = 50; a.civ.res[WOOD] = 10; a.civ.res[STONE] = 10;
}

void test_dark_civ_raids_and_resources_are_conserved() {
  Engine a(1), d(2); setupRaid(a, d);
  float before[4]; for (int r = 0; r < 4; r++) before[r] = totalRes(a, r) + totalRes(d, r);
  float dFood0 = d.civ.res[FOOD];
  for (uint32_t s = 0; s < 200 && d.dip.shieldUntilS == 0; s++) exchange(a, d, 5000 + s);
  CHECK(d.dip.shieldUntilS > 0);                 // a raid happened
  for (int r = 0; r < 4; r++) CHECK(std::fabs(totalRes(a, r) + totalRes(d, r) - before[r]) < 0.01f);
  CHECK(d.dip.peers[0].relation == -100);        // defender will remember
  CHECK(d.civ.res[FOOD] <= dFood0);
  // loot is bounded by 12% of stock and by what the soldiers can carry
  float carry = a.civ.soldiers() * B::LOOT_PER_SOLDIER * 1;
  float gained = (a.civ.res[FOOD] - 50) + (a.civ.res[WOOD] - 10) + (a.civ.res[STONE] - 10);
  CHECK(gained <= carry + 1.f);
  CHECK(gained <= 0.12f * (400 + 300 + 200) + 1.f);
  CHECK(d.civ.pop() >= 3);
}

void test_raid_shield_blocks_repeat_raids() {
  Engine a(1), d(2); setupRaid(a, d);
  a.dip.t.raidCooldownS = 0;   // attacker is eager
  uint32_t s = 5000;
  for (; s < 5200 && d.dip.shieldUntilS == 0; s++) exchange(a, d, s);
  CHECK(d.dip.shieldUntilS > 0);
  float snapshot[4]; for (int r = 0; r < 4; r++) snapshot[r] = d.civ.res[r];
  for (int k = 0; k < 400; k++, s++) exchange(a, d, s);     // many more attempts inside the shield window
  for (int r = 0; r < 4; r++) CHECK(std::fabs(d.civ.res[r] - snapshot[r]) < 0.01f);
}

void test_forged_raid_claim_is_clamped() {
  Engine a(1), d(2); setupRaid(a, d);
  exchange(a, d, 100);                      // meet; beacons advertise A's true strength
  a.takeOutbox(); d.takeOutbox();
  ByteWriter w; w.u16(7); w.u16(60000); w.u16(60000);   // claims absurd strength & soldiers
  auto fr = encodeFrame(PKT_RAID, a.civ.id, d.civ.id, w.buf);
  float before = totalRes(d, FOOD) + totalRes(d, WOOD) + totalRes(d, STONE);
  d.onPacket(fr.data(), fr.size(), 101);
  float lost = before - (totalRes(d, FOOD) + totalRes(d, WOOD) + totalRes(d, STONE));
  CHECK(lost <= 0.12f * before + 3.f);                              // never more than the loot fraction
  CHECK(lost <= a.civ.popf * B::LOOT_PER_SOLDIER + 1.f);            // soldiers clamped to its real population
}

void test_peaceful_civs_never_raid() {
  Engine a(1), b(2); peaceful(a); peaceful(b);
  a.civ.job[J_SOLDIER] = 0.4f; a.civ.popf = 200;
  for (uint32_t s = 0; s < 500; s++) exchange(a, b, 100 + s);
  CHECK(b.dip.shieldUntilS == 0 && a.dip.lastRaidSentS == 0);
}

void test_ally_who_raids_breaks_alliance() {
  Engine a(1), d(2); setupRaid(a, d);
  exchange(a, d, 100);
  d.dip.peers[0].allied = true;
  for (uint32_t s = 0; s < 300 && d.dip.shieldUntilS == 0; s++) exchange(a, d, 200 + s);
  CHECK(d.dip.shieldUntilS > 0);
  CHECK(!d.dip.peers[0].allied);
}

void test_dark_rate_is_rare() {
  int dark = 0, n = 20000;
  for (int i = 1; i <= n; i++) { Rng r(i * 7919u); if (Civilization::create(r).pers.dark) dark++; }
  float rate = static_cast<float>(dark) / n;
  std::printf("[dark rate %.1f%%] ", rate * 100);
  CHECK(rate > 0.02f && rate < 0.06f);
}

void test_catch_up_is_silent_but_logged() {
  Engine e(3); CountSink s; e.log.sink = &s;
  uint32_t n = e.catchUp(3 * 86400, 60);      // 3 days away => capped at 1440 turns
  CHECK(n == 1440);
  CHECK(s.n == 0);
  CHECK(!e.log.events.empty());
  CHECK(e.civ.tick == 1440);
  e.log.muteAlerts = false;
  for (int i = 0; i < 2000; i++) e.tick();
  CHECK(s.n > 0);                              // normal alerts resume
}

void test_famine_and_rebirth() {
  Engine e(8); peaceful(e);
  e.civ.res[FOOD] = 0; e.civ.popf = 50; e.civ.job[J_FARM] = 0; 
  // starve it hard: no farmers, decisions disabled for a few ticks by phase trick
  int minPop = 1000;
  for (int i = 0; i < 40; i++) { e.civ.res[FOOD] = 0; e.civ.step(e.rng, e.log, 0, false); e.civ.job[J_FARM] = 0; minPop = std::min(minPop, e.civ.pop()); }
  CHECK(minPop >= 3);
  CHECK(e.civ.starving || e.civ.rebirths > 0);
}

void test_endgame_tree() {
  CHECK(TECH_COUNT == 36 && ERA_COUNT == 12);
  CHECK(std::string(eraName(ERA_COUNT - 1)) == "Pre-Singularity");
  uint64_t mask = 0;
  int learned = 0;
  for (int guard = 0; guard < 100; guard++) {
    int pick = -1;
    for (int i = 0; i < TECH_COUNT; i++) if (techAvailable(mask, i)) { pick = i; break; }
    if (pick < 0) break;
    mask |= (1ull << pick); learned++;
  }
  CHECK(learned == TECH_COUNT);                      // every tech is reachable, in a legal order
  CHECK(eraFromMask(mask) == ERA_COUNT - 1);
  for (int i = 1; i < TECH_COUNT; i++) CHECK(techCost(i) > techCost(i - 1) && std::isfinite(techCost(i)));
  Materials m = techMaterials(TECH_COUNT - 1);
  CHECK(std::isfinite(m.wood) && m.wood > 0 && m.wood < techCost(TECH_COUNT - 1));
}

void test_big_stats_survive_beacon() {
  Engine a(1), b(2);
  a.civ.popf = 500000; a.civ.techMask = (1ull << TECH_COUNT) - 1; a.civ.job[J_SOLDIER] = 0.2f;
  exchange(a, b, 1000);
  CHECK(b.dip.peers.size() == 1);
  const Peer& p = b.dip.peers[0];
  CHECK(std::fabs(static_cast<double>(p.pop) - 500000.0) / 500000.0 < 0.001);
  CHECK(p.techMask == a.civ.techMask);
  CHECK(p.era == ERA_COUNT - 1);
  double atk = a.civ.attack();
  CHECK(atk > 65535 && std::fabs(p.atk - atk) / atk < 0.001);   // no 16-bit saturation
  Engine c(3);
  CHECK(c.deserialize(a.serialize()) && c.civ.techMask == a.civ.techMask);   // 64-bit mask survives a save
}

void test_singularity_threshold_alert() {
  Engine e(4); CountSink s; e.log.sink = &s;
  e.civ.techMask = ((1ull << TECH_COUNT) - 1) & ~(1ull << (TECH_COUNT - 1));
  CHECK(e.civ.learnTech(TECH_COUNT - 1, e.log, false));
  CHECK(e.civ.atThreshold);
  bool found = false;
  for (auto& ev : e.log.events) if (ev.text.find("Singularity") != std::string::npos) found = true;
  CHECK(found);
  CHECK(s.byKind[static_cast<int>(EventKind::Milestone)] >= 2);   // the tech itself + the threshold
}


// ============================================================ update packs / signatures
static std::vector<uint8_t> unhexv(const char* h) {
  std::vector<uint8_t> v;
  for (size_t i = 0; h[i] && h[i + 1]; i += 2) v.push_back(static_cast<uint8_t>(std::strtol(std::string(h + i, 2).c_str(), nullptr, 16)));
  return v;
}
static std::string hexs(const uint8_t* d, size_t n) { std::string s; char b[3]; for (size_t i = 0; i < n; i++) { std::snprintf(b, 3, "%02x", d[i]); s += b; } return s; }

struct Owner { std::vector<uint8_t> seed; uint8_t pk[32]; };
static Owner ownerFromVector(int k) { Owner o; o.seed = unhexv(vec::kSig[k].seed); ed25519_pubkey(o.seed.data(), o.pk); return o; }

static std::vector<uint8_t> buildPack(const Owner& o, uint32_t version, const std::vector<std::pair<uint8_t, float>>& ent, const std::string& msg) {
  ByteWriter w;
  w.u8('C'); w.u8('Z'); w.u8('U'); w.u8('P'); w.u8(kPackFormat); w.u32(version); w.u8(static_cast<uint8_t>(ent.size()));
  for (auto& e : ent) { w.u8(e.first); w.f32(e.second); }
  w.u8(static_cast<uint8_t>(msg.size()));
  for (char c : msg) w.u8(static_cast<uint8_t>(c));
  std::string ctx = kPackContext;
  std::vector<uint8_t> m(ctx.begin(), ctx.end());
  m.insert(m.end(), w.buf.begin(), w.buf.end());
  uint8_t sig[64];
  ed25519_sign(sig, m.data(), m.size(), o.seed.data());
  w.buf.insert(w.buf.end(), sig, sig + 64);
  return w.buf;
}

struct KnobGuard { ~KnobGuard() { resetTunables(); } };
static std::vector<float> knobs() { std::vector<float> v; for (const Tunable& t : kTunables) v.push_back(*t.ptr); return v; }
static const uint8_t ID_SCI = 7, ID_COST = 9, ID_LOOT = 21;

void test_sha512_and_ed25519_against_independent_implementations() {
  for (auto& t : vec::kSha) {
    std::vector<uint8_t> m(t.len);
    for (unsigned i = 0; i < t.len; i++) m[i] = static_cast<uint8_t>((i * 7 + t.salt * 13 + t.len) & 0xFF);
    uint8_t d[64]; sha512(m.data(), m.size(), d);
    CHECK(hexs(d, 64) == t.digest);
  }
  for (size_t k = 0; k < sizeof(vec::kSig) / sizeof(vec::kSig[0]); k++) {
    auto& t = vec::kSig[k];
    auto seed = unhexv(t.seed), pk = unhexv(t.pk), msg = unhexv(t.msg), sig = unhexv(t.sig);
    uint8_t pk2[32], s2[64];
    ed25519_pubkey(seed.data(), pk2);
    ed25519_sign(s2, msg.data(), msg.size(), seed.data());
    CHECK(hexs(pk2, 32) == t.pk);                       // same public key as Python
    CHECK(hexs(s2, 64) == t.sig);                       // byte-identical signature (Ed25519 is deterministic)
    CHECK(ed25519_verify(sig.data(), msg.data(), msg.size(), pk.data()));
    auto m2 = msg; m2.push_back(1);
    CHECK(!ed25519_verify(sig.data(), m2.data(), m2.size(), pk.data()));
    for (int bit : {0, 100, 255, 256, 300, 511}) { auto s3 = sig; s3[bit / 8] ^= (1 << (bit % 8)); CHECK(!ed25519_verify(s3.data(), msg.data(), msg.size(), pk.data())); }
    if (k) { auto other = unhexv(vec::kSig[k - 1].pk); CHECK(!ed25519_verify(sig.data(), msg.data(), msg.size(), other.data())); }
  }
}

void test_tunable_defaults_within_bounds() {
  for (const Tunable& t : kTunables) { CHECK(t.def >= t.lo && t.def <= t.hi); CHECK(*t.ptr == t.def); }
  for (size_t i = 0; i < kTunableCount; i++) for (size_t j = i + 1; j < kTunableCount; j++) CHECK(kTunables[i].id != kTunables[j].id);
  CHECK(!setTunable(ID_SCI, 99.f) && !setTunable(ID_SCI, NAN) && !setTunable(250, 1.f));
}

void test_update_disabled_without_owner_key() {
  KnobGuard g;
  Owner o = ownerFromVector(1);
  Engine e(1);                                    // shipped key is all zeros => disabled
  CHECK(!e.upd.enabled());
  auto before = knobs();
  CHECK(e.applyUpdatePack(buildPack(o, 1, {{ID_SCI, 0.02f}}, "x")) == UpdateResult::Disabled);
  CHECK(knobs() == before && e.upd.version == 0);
}

void test_owner_signed_update_applies() {
  KnobGuard g;
  Owner o = ownerFromVector(1);
  Engine e(1); e.upd.setPublicKey(o.pk);
  CHECK(e.upd.enabled());
  CHECK(e.applyUpdatePack(buildPack(o, 1, {{ID_SCI, 0.02f}, {ID_COST, 8.f}}, "Slower research, bigger rewards")) == UpdateResult::Ok);
  CHECK(B::SCI_RATE == 0.02f && B::TECH_COST_BASE == 8.f);
  CHECK(techCost(0) == 8.f);                       // the simulation really uses the new value
  CHECK(e.upd.version == 1 && e.lastUpdate.applied == 2 && e.lastUpdate.message == "Slower research, bigger rewards");
  bool logged = false; for (auto& ev : e.log.events) if (ev.text.find("Update 1 installed") != std::string::npos) logged = true;
  CHECK(logged);
}

void test_update_rejects_wrong_signer_and_tampering() {
  KnobGuard g;
  Owner owner = ownerFromVector(1), attacker = ownerFromVector(2);
  Engine e(1); e.upd.setPublicKey(owner.pk);
  auto before = knobs();
  CHECK(e.applyUpdatePack(buildPack(attacker, 99, {{ID_LOOT, 0.3f}}, "free loot")) == UpdateResult::BadSignature);
  CHECK(knobs() == before && e.upd.version == 0);

  auto good = buildPack(owner, 1, {{ID_SCI, 0.02f}, {ID_COST, 8.f}}, "ok");
  for (size_t i = 0; i < good.size(); i++) {      // flip one bit in every byte position, one at a time
    auto bad = good; bad[i] ^= static_cast<uint8_t>(1u << (i % 8));
    CHECK(e.applyUpdatePack(bad) != UpdateResult::Ok);
    CHECK(knobs() == before);
  }
  CHECK(e.upd.version == 0);
  CHECK(e.applyUpdatePack(good) == UpdateResult::Ok);   // the untouched original still works
}

void test_update_anti_rollback() {
  KnobGuard g;
  Owner o = ownerFromVector(1);
  Engine e(1); e.upd.setPublicKey(o.pk);
  CHECK(e.applyUpdatePack(buildPack(o, 5, {{ID_SCI, 0.02f}}, "v5")) == UpdateResult::Ok);
  CHECK(e.applyUpdatePack(buildPack(o, 4, {{ID_SCI, 0.03f}}, "old")) == UpdateResult::Rollback);
  CHECK(e.applyUpdatePack(buildPack(o, 5, {{ID_SCI, 0.03f}}, "replay")) == UpdateResult::Rollback);
  CHECK(B::SCI_RATE == 0.02f && e.upd.version == 5);
  CHECK(e.applyUpdatePack(buildPack(o, 6, {{ID_SCI, 0.03f}}, "v6")) == UpdateResult::Ok && B::SCI_RATE == 0.03f);

  Engine f(2); f.upd.setPublicKey(o.pk);          // the counter survives save/load, so a restart can't be used to replay
  CHECK(f.deserialize(e.serialize()) && f.upd.version == 6);
  CHECK(f.applyUpdatePack(buildPack(o, 5, {{ID_SCI, 0.01f}}, "replay after restart")) == UpdateResult::Rollback);
}

void test_update_rejects_bad_values_atomically() {
  KnobGuard g;
  Owner o = ownerFromVector(1);
  Engine e(1); e.upd.setPublicKey(o.pk);
  auto before = knobs();
  CHECK(e.applyUpdatePack(buildPack(o, 1, {{ID_COST, 8.f}, {ID_SCI, 5.f}}, "one bad value")) == UpdateResult::BadValue);
  CHECK(knobs() == before);                        // the valid first entry was NOT applied
  CHECK(e.applyUpdatePack(buildPack(o, 2, {{ID_SCI, NAN}}, "nan")) == UpdateResult::BadValue);
  CHECK(e.applyUpdatePack(buildPack(o, 3, {{ID_SCI, INFINITY}}, "inf")) == UpdateResult::BadValue);
  CHECK(e.applyUpdatePack(buildPack(o, 4, {{ID_LOOT, -1.f}}, "neg")) == UpdateResult::BadValue);
  CHECK(knobs() == before && e.upd.version == 0);
  CHECK(e.applyUpdatePack(buildPack(o, 1, {{ID_COST, 8.f}}, "fixed")) == UpdateResult::Ok);   // version not burned by rejects
}

void test_update_snapshot_and_unknown_ids() {
  KnobGuard g;
  Owner o = ownerFromVector(1);
  Engine e(1); e.upd.setPublicKey(o.pk);
  CHECK(e.applyUpdatePack(buildPack(o, 1, {{ID_SCI, 0.02f}, {200, 1.f}}, "unknown id is skipped")) == UpdateResult::Ok);
  CHECK(e.lastUpdate.applied == 1 && e.lastUpdate.ignored == 1 && B::SCI_RATE == 0.02f);
  CHECK(e.applyUpdatePack(buildPack(o, 2, {{ID_LOOT, 0.2f}}, "complete snapshot")) == UpdateResult::Ok);
  CHECK(B::LOOT_FRACTION == 0.2f);
  for (const Tunable& t : kTunables) if (t.id != ID_LOOT) CHECK(*t.ptr == t.def);   // SCI_RATE went back to default
}

void test_update_malformed_inputs_never_apply() {
  KnobGuard g;
  Owner o = ownerFromVector(1);
  Engine e(1); e.upd.setPublicKey(o.pk);
  auto before = knobs();
  auto good = buildPack(o, 1, {{ID_SCI, 0.02f}}, "m");
  CHECK(e.applyUpdatePack({}) == UpdateResult::Malformed);
  CHECK(e.applyUpdatePack(std::vector<uint8_t>(good.begin(), good.begin() + 40)) == UpdateResult::Malformed);
  auto trailing = good; trailing.push_back(0);
  CHECK(e.applyUpdatePack(trailing) != UpdateResult::Ok);
  CHECK(e.applyUpdatePack(std::vector<uint8_t>(600, 0x41)) == UpdateResult::Malformed);
  Rng r(77);
  for (int i = 0; i < 300; i++) {
    std::vector<uint8_t> junk(r.irange(75, 200));
    for (auto& b : junk) b = static_cast<uint8_t>(r.next());
    junk[0] = 'C'; junk[1] = 'Z'; junk[2] = 'U'; junk[3] = 'P';
    CHECK(e.applyUpdatePack(junk) != UpdateResult::Ok);
  }
  CHECK(knobs() == before && e.upd.version == 0);
  // a correctly SIGNED but structurally bad pack (non-printable message) is also refused
  auto weird = buildPack(o, 1, {{ID_SCI, 0.02f}}, std::string("a\x01" "b"));
  CHECK(e.applyUpdatePack(weird) == UpdateResult::Malformed && knobs() == before);
}

void test_update_files_persist_across_restart() {
  KnobGuard g;
  Owner o = ownerFromVector(1), attacker = ownerFromVector(2);
  const std::string inbox = "/tmp/cz_test_inbox.czpack", store = "/tmp/cz_test_store.czpack";
  std::remove(store.c_str());
  auto writeFile = [](const std::string& path, const std::vector<uint8_t>& d) { FILE* f = std::fopen(path.c_str(), "wb"); std::fwrite(d.data(), 1, d.size(), f); std::fclose(f); };

  Engine e(1); e.upd.setPublicKey(o.pk);
  writeFile(inbox, buildPack(attacker, 1, {{ID_SCI, 0.03f}}, "forged"));
  CHECK(e.installUpdateFile(inbox, store) == UpdateResult::BadSignature);
  CHECK(!e.loadFile(store));                       // a rejected pack leaves nothing behind
  FILE* probe = std::fopen(store.c_str(), "rb"); CHECK(probe == nullptr); if (probe) std::fclose(probe);

  writeFile(inbox, buildPack(o, 3, {{ID_SCI, 0.02f}}, "real"));
  CHECK(e.installUpdateFile(inbox, store) == UpdateResult::Ok && B::SCI_RATE == 0.02f);

  resetTunables();                                 // simulate a reboot: fresh process, defaults restored
  Engine e2(1); e2.upd.setPublicKey(o.pk);
  CHECK(e2.loadStoredUpdate(store) == UpdateResult::Ok);
  CHECK(B::SCI_RATE == 0.02f && e2.upd.version == 3);
  CHECK(e2.loadStoredUpdate("/tmp/cz_missing_pack.czpack") == UpdateResult::Ok);   // nothing stored is fine

  Engine e3(1); e3.upd.setPublicKey(o.pk); e3.upd.version = 9;   // a save that already saw a newer pack
  CHECK(e3.loadStoredUpdate(store) == UpdateResult::Rollback);   // stored pack older than recorded => refused
  std::remove(inbox.c_str()); std::remove(store.c_str());
}

void test_updated_balance_changes_pacing() {
  KnobGuard g;
  Owner o = ownerFromVector(1);
  auto daysToModern = [](uint32_t seed) {
    Engine e(seed); e.civ.pers = {0.05f, 0.f, false};
    int i = 0;
    for (; i < 60000 && e.civ.eraIdx() < 7; i++) e.tick();
    return i;
  };
  int base = daysToModern(3);
  Engine e(1); e.upd.setPublicKey(o.pk);
  CHECK(e.applyUpdatePack(buildPack(o, 1, {{ID_SCI, 0.024f}}, "double research speed")) == UpdateResult::Ok);
  int fast = daysToModern(3);
  std::printf("[ticks to Modern Age: default %d vs doubled research %d] ", base, fast);
  CHECK(fast < base * 0.75);
}

// ---- chat and statistics
static std::vector<uint8_t> chatFrame(uint32_t src, uint16_t id, const std::string& text, uint32_t dst = 0) {
  ByteWriter w; w.u16(id); w.u8(static_cast<uint8_t>(text.size())); for (char ch : text) w.u8(static_cast<uint8_t>(ch));
  return encodeFrame(PKT_CHAT, src, dst, w.buf);
}

void test_chat_clean_send_receive() {
  CHECK(Chat::clean("  hi   there \x01\x7f\xc3\xa9 ") == "hi there");
  CHECK(Chat::clean("").empty() && Chat::clean("   ").empty() && Chat::clean("\x01\x02").empty());
  CHECK(Chat::clean(std::string(100, 'a')).size() == Chat::kMaxText);
  Engine a(1), b(2);
  CountSink sb; b.log.sink = &sb;
  exchange(a, b, 1000);                                        // they meet, so names are known
  CHECK(a.chat.post("  hello   world ", 1001));
  CHECK(a.chat.msgs.size() == 1 && a.chat.msgs[0].text == "hello world" && a.chat.msgs[0].mine);
  CHECK(!a.chat.post("again", 1002));                          // too fast
  CHECK(!a.chat.post("   ", 2000));                            // nothing to say
  deliver(a, b, 1001);
  CHECK(b.chat.msgs.size() == 1 && b.chat.msgs[0].text == "hello world" && b.chat.msgs[0].name == a.civ.name && b.chat.unread == 1);
  CHECK(sb.byKind[static_cast<int>(EventKind::Message)] == 1);
  for (auto& ev : b.log.events) CHECK(ev.text.find("hello world") == std::string::npos);   // never stored in the event log
  CHECK(a.stats.msgsSent == 1 && b.stats.msgsRecv == 1);
  b.chat.markRead(); CHECK(b.chat.unread == 0);
  CHECK(a.chat.post("later", 1010));                           // gap respected
}

void test_chat_defences() {
  Engine b(2); CountSink sb; b.log.sink = &sb;
  auto rx = [&](uint32_t src, uint16_t id, const std::string& t, uint32_t now) { auto f = chatFrame(src, id, t); b.onPacket(f.data(), f.size(), now); };
  rx(77, 1, "hello", 100);
  rx(77, 1, "hello", 100);                                     // same frame via the second radio
  rx(77, 1, "hello", 101);
  CHECK(b.chat.msgs.size() == 1);
  CHECK(b.chat.msgs[0].name == "Unknown");                     // sender not a known peer yet
  rx(77, 2, "too soon", 101);                                  // per-sender rate limit
  CHECK(b.chat.msgs.size() == 1);
  rx(77, 3, "ok now", 104);
  CHECK(b.chat.msgs.size() == 2);
  rx(78, 1, "\x01\x02", 110); rx(78, 2, "", 111);             // nothing printable / empty: ignored
  CHECK(b.chat.msgs.size() == 2);
  { ByteWriter w; w.u16(5); w.u8(200); w.u8('x'); auto f = encodeFrame(PKT_CHAT, 79, 0, w.buf); b.onPacket(f.data(), f.size(), 120); }   // length lies
  { ByteWriter w; w.u16(6); w.u8(41); for (int i = 0; i < 41; i++) w.u8('y'); auto f = encodeFrame(PKT_CHAT, 79, 0, w.buf); b.onPacket(f.data(), f.size(), 121); }   // too long
  CHECK(b.chat.msgs.size() == 2);
  rx(b.civ.id, 9, "echo of myself", 130);                      // our own frame coming back
  CHECK(b.chat.msgs.size() == 2);
  { auto f = chatFrame(80, 1, "private", b.civ.id + 1); b.onPacket(f.data(), f.size(), 140); }   // addressed to someone else
  CHECK(b.chat.msgs.size() == 2);
  // blocking
  CHECK(b.chat.block(77) && !b.chat.block(77) && b.chat.isBlocked(77));
  int before = sb.n; rx(77, 10, "spam", 200); CHECK(b.chat.msgs.size() == 2 && sb.n == before);
  b.chat.unblockAll(); rx(77, 11, "back", 300); CHECK(b.chat.msgs.size() == 3);
  // a flood from many senders is capped per minute and the history is bounded
  for (uint32_t i = 0; i < 100; i++) rx(1000 + i, 1, "flood", 400 + i / 10);
  CHECK(b.chat.msgs.size() <= Chat::kKeep);
  for (uint32_t i = 0; i < Chat::kMaxBlocked + 5; i++) b.chat.block(5000 + i);
  CHECK(b.chat.blocked.size() <= Chat::kMaxBlocked);
  // garbage chat frames are harmless
  Rng r(5);
  for (int i = 0; i < 5000; i++) {
    std::vector<uint8_t> pl(r.irange(0, 50)); for (auto& x : pl) x = static_cast<uint8_t>(r.next());
    auto f = encodeFrame(PKT_CHAT, r.next() | 1u, 0, pl); b.onPacket(f.data(), f.size(), 1000 + i);
  }
  CHECK(b.chat.msgs.size() <= Chat::kKeep);
}

void test_stats_count_and_save() {
  Engine a(1), b(2); peaceful(a); peaceful(b);
  imbalance(a, b);
  for (uint32_t s = 0; s < 200; s += 2) exchange(a, b, 1000 + s);
  CHECK(a.stats.civsMet == 1 && b.stats.civsMet == 1);
  CHECK(a.stats.trades > 0 && a.stats.trades == b.stats.trades);
  CHECK(a.stats.peakPop == 0);                                   // no tick yet
  for (int i = 0; i < 20; i++) a.tick();
  CHECK(a.stats.peakPop >= static_cast<uint32_t>(a.civ.pop()) && a.stats.peakPop > 0);
  a.stats.raidsWon = 3; a.stats.lootTaken = 250; a.stats.msgsSent = 7;
  a.chat.block(1234);
  Engine c(9); CHECK(c.deserialize(a.serialize()));
  CHECK(c.stats.trades == a.stats.trades && c.stats.raidsWon == 3 && c.stats.lootTaken == 250 && c.stats.msgsSent == 7 && c.stats.peakPop == a.stats.peakPop);
  CHECK(c.chat.isBlocked(1234) && c.chat.msgs.empty());
  c.resetCivilization("Fresh");
  CHECK(c.stats.trades == 0 && c.stats.peakPop == 0 && c.stats.msgsSent == 0 && c.chat.isBlocked(1234));   // new numbers; block list stays
  // an old save without the statistics block still loads (stats start at zero)
  auto d = a.serialize();
  size_t hBlock = 1 + 4 + 1; for (auto& ce : a.chronicle) hBlock += 5 + ce.text.size();     // the 'H' history block comes last
  size_t wBlock = 1 + 4 + 4 + 2 + 1 + 4 + 1 + 5 * a.dip.feuds.size();                        // the 'W' block (wonders, milestones, feuds) is last of all
  size_t cut = d.size() - 4 - wBlock - hBlock;                            // strip crc and the history block, then strip the 'T' block
  ByteWriter probe; a.stats.write(probe); ByteWriter cw; a.chat.write(cw);
  std::vector<uint8_t> old(d.begin(), d.begin() + (cut - 1 - probe.buf.size() - cw.buf.size()));
  uint32_t crc = crc32(old.data(), old.size()); for (int i = 0; i < 4; i++) old.push_back(static_cast<uint8_t>(crc >> (8 * i)));
  Engine o(3); CHECK(o.deserialize(old) && o.stats.trades == 0 && o.civ.name == a.civ.name);
}


// ------------------------------------------------------------------ 2.0: wonders, sky events, milestones, aid, feuds
void test_wonders_events_milestones_and_saves() {
  Engine e(3); e.log.muteAlerts = true;
  e.poll(1760000000);                                                // so sky events can be timed
  bool sawFx = false, sawGolden = false; int fxIds[5] = {0};
  for (int t = 0; t < 12000; t++) { e.tick(); if (e.fx.id) { sawFx = true; fxIds[e.fx.id]++; } if (e.goldenLeft) sawGolden = true; }
  CHECK(wonderCount(e.wonders) >= 5 && sawFx);                       // wonders get raised as eras pass; the sky puts on a show
  CHECK(e.wonders == ((1u << wonderCount(e.wonders)) - 1u));         // always in order, earliest first
  bool chron = false; for (auto& c : e.chronicle) if (c.text.find("Raised the") != std::string::npos) chron = true; CHECK(chron);
  WonderTotals t0 = wonderTotals(0), t1 = wonderTotals(e.wonders), tAll = wonderTotals((1u << ERA_COUNT) - 1u);
  CHECK(t0.science == 1.f && t1.science + t1.output + t1.capacity + t1.defense > 4.f && tAll.science < 1.3f && tAll.output < 1.2f && tAll.capacity < 1.2f && tAll.defense < 1.15f);   // modest bonuses
  CHECK(e.civ.boostSci == wonderTotals(e.wonders).science || e.civ.boostSci > 1.f);
  (void)sawGolden;
  // milestones: one reward each, never twice
  Engine m(4); m.log.muteAlerts = true; m.stats.civsMet = 10; float k0 = m.civ.res[KNOW];
  m.tick(); uint32_t got = m.milestones; CHECK((got & 7u) == 7u && m.civ.res[KNOW] > k0 + 500);
  float k1 = m.civ.res[KNOW]; m.tick(); CHECK(m.milestones == got && m.civ.res[KNOW] < k1 + 200);
  bool mc = false; for (auto& c : m.chronicle) if (c.text.find("Met 10 peoples") != std::string::npos) mc = true; CHECK(mc);
  // everything persists
  e.dip.feuds.push_back({77, 4}); e.goldenLeft = 55; e.fx.id = 3; e.fx.untilS = 12345;
  Engine r(5); CHECK(r.deserialize(e.serialize()) && r.wonders == e.wonders && r.milestones == e.milestones && r.goldenLeft == 55 && r.fx.id == 3 && r.fx.untilS == 12345 && r.dip.isRival(77) && !r.dip.isRival(78));
  // a save from before 2.0 does not pay out every milestone it already deserves
  Engine old(6); old.stats.civsMet = 30; old.stats.trades = 60; auto d = old.serialize();
  size_t wBlock = 1 + 4 + 4 + 2 + 1 + 4 + 1 + 5 * old.dip.feuds.size(); d.resize(d.size() - 4 - wBlock);
  uint32_t crc = crc32(d.data(), d.size()); for (int i = 0; i < 4; i++) d.push_back(static_cast<uint8_t>(crc >> (8 * i)));
  Engine o(7); float ko = o.civ.res[KNOW]; CHECK(o.deserialize(d)); o.log.muteAlerts = true; o.tick(); CHECK(o.milestones != 0 && o.civ.res[KNOW] < ko + 300);
  e.resetCivilization("Fresh"); CHECK(e.wonders == 0 && e.milestones == 0 && e.fx.id == 0 && e.goldenLeft == 0 && e.dip.feuds.empty());
  // joined peoples own every wonder
  Engine j(8); j.civ.techMask = (1ull << 33) - 1ull; j.civ.popf = 6000; j.tick(); CHECK(wonderCount(j.wonders) < ERA_COUNT);
}

// Three engines on one radio channel: every frame reaches the other two (frames for someone else are ignored by the receiver).
static void mesh(Engine& a, Engine& b, Engine& c, uint32_t now) {
  Engine* all[3] = {&a, &b, &c};
  for (Engine* e : all) e->poll(now);
  for (int round = 0; round < 4; round++)
    for (Engine* from : all) for (auto& f : from->takeOutbox()) for (Engine* to : all) if (to != from) to->onPacket(f.data(), f.size(), now);
}

void test_allies_send_aid_and_rivals_form() {
  Engine a(1), d(2), f(3); setupRaid(a, d); peaceful(f);
  f.civ.popf = 200; for (int r = 0; r < 4; r++) f.civ.res[r] = 90000;
  exchange(d, f, 4000); d.dip.peers[0].allied = true; f.dip.peers[0].allied = true;
  float wood0 = d.civ.res[WOOD];
  for (uint32_t s = 0; s < 400 && d.stats.plundered == 0; s++) mesh(a, d, f, 5000 + s);
  CHECK(d.stats.plundered >= 1);
  for (uint32_t s = 0; s < 40; s++) mesh(a, d, f, 5500 + s);
  bool sent = false, got = false;
  for (auto& ev : f.log.events) if (ev.text.find("sent aid to your ally") != std::string::npos) sent = true;
  for (auto& ev : d.log.events) if (ev.text.find("sent aid!") != std::string::npos) got = true;
  CHECK(sent && got);
  CHECK(d.civ.res[WOOD] > wood0 - 200);                                   // the ally's gift offsets part of the loss
  // aid is bounded and rationed: a second call inside the cooldown brings nothing
  float k = f.civ.res[FOOD]; d.dip.lastHelpSentS = 0; for (uint32_t s = 0; s < 40; s++) exchange(d, f, 5600 + s); CHECK(f.civ.res[FOOD] >= k - 1.f);
  // repeated raids between the same two make a rivalry, recorded in the Chronicle, and the rival is known
  Engine a2(11), d2(12); setupRaid(a2, d2);
  for (int round = 0; round < 6; round++) {
    a2.dip.lastRaidSentS = 0; d2.dip.shieldUntilS = 0; d2.dip.peers.empty() ? void() : void(d2.dip.peers[0].lastRaidFromS = 0);
    a2.civ.popf = 100; d2.civ.res[FOOD] = 400; d2.civ.res[WOOD] = 300; d2.civ.res[STONE] = 200; a2.civ.res[FOOD] = 50;
    uint32_t base = 20000 + round * 100000;
    for (uint32_t s = 0; s < 300 && d2.dip.shieldUntilS == 0; s++) exchange(a2, d2, base + s);
  }
  CHECK(d2.dip.isRival(a2.civ.id) && a2.dip.isRival(d2.civ.id));
  bool rc = false; for (auto& c : d2.chronicle) if (c.text.find("rivalry") != std::string::npos) rc = true; CHECK(rc);
  // a forged help call from a stranger changes nothing
  Engine v(21), s2(22); peaceful(v); peaceful(s2); for (int r = 0; r < 4; r++) v.civ.res[r] = 90000;
  exchange(v, s2, 30000); float before = v.civ.res[FOOD];
  Frame fr; fr.type = PKT_HELP; fr.src = s2.civ.id; fr.dst = v.civ.id; ByteWriter w; w.u32(999); fr.payload = w.buf;
  auto raw = encodeFrame(fr.type, fr.src, fr.dst, fr.payload); v.onPacket(raw.data(), raw.size(), 30001); CHECK(v.civ.res[FOOD] == before && v.takeOutbox().empty());
}

int main() {
  RUN(test_determinism);
  RUN(test_progression_and_sanity);
  RUN(test_wisdom);
  RUN(test_better_choices_with_wisdom);
  RUN(test_save_load);
  RUN(test_protocol);
  RUN(test_wonders_events_milestones_and_saves);
  RUN(test_allies_send_aid_and_rivals_form);
  RUN(test_fuzz_does_not_crash);
  RUN(test_discovery_and_alerts);
  RUN(test_trade_conserves_resources);
  RUN(test_trade_timeout_refunds);
  RUN(test_alliance_forms_with_repeated_meetings);
  RUN(test_no_alliance_after_single_meeting);
  RUN(test_alliance_speeds_progress);
  RUN(test_dark_civ_raids_and_resources_are_conserved);
  RUN(test_raid_shield_blocks_repeat_raids);
  RUN(test_forged_raid_claim_is_clamped);
  RUN(test_peaceful_civs_never_raid);
  RUN(test_ally_who_raids_breaks_alliance);
  RUN(test_dark_rate_is_rare);
  RUN(test_catch_up_is_silent_but_logged);
  RUN(test_chat_clean_send_receive);
  RUN(test_chat_defences);
  RUN(test_stats_count_and_save);
  RUN(test_famine_and_rebirth);
  RUN(test_endgame_tree);
  RUN(test_big_stats_survive_beacon);
  RUN(test_singularity_threshold_alert);
  RUN(test_sha512_and_ed25519_against_independent_implementations);
  RUN(test_tunable_defaults_within_bounds);
  RUN(test_update_disabled_without_owner_key);
  RUN(test_owner_signed_update_applies);
  RUN(test_update_rejects_wrong_signer_and_tampering);
  RUN(test_update_anti_rollback);
  RUN(test_update_rejects_bad_values_atomically);
  RUN(test_update_snapshot_and_unknown_ids);
  RUN(test_update_malformed_inputs_never_apply);
  RUN(test_update_files_persist_across_restart);
  RUN(test_updated_balance_changes_pacing);
  std::printf("\n%d checks passed, %d failed\n", g_pass, g_fail);
  return g_fail ? 1 : 0;
}
