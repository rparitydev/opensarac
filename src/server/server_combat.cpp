// The server: mines, missions, team scores, hits, life support, artifacts, noise, destructions.
#include "opensarac_version.h"
#include "game/animal_chase.h"
#include "game/ram_sim.h"
#include "server/server.h"

#include "game/move_rules.h"
#include "game/police.h"
#include "game/weapons.h"

#include "game/cargo.h"
#include "game/radio.h"
#include "game/drydock.h"
#include "game/refinery_ui.h"
#include "game/teleport.h"

#include <algorithm>
#include <functional>
#include <limits>
#include <cmath>

#include "net/game_bridge.h"
#include "net/protocol.h"
#include "server/ram_check.h"
#include "server/db/schema.h"
#include "server/economy_store.h"
#include "server/mine_store.h"
#include "server/refinery_store.h"
#include "server/visibility.h"

#include "server/server_internal.h"

namespace sarac::server {

using namespace sarac::net;

// Own (decision **assumption** A216): the server owns the mines. A launch is accepted at the sender's submarine (within
// 3000 cm of its last state), at most one per 2000 ms (the launcher cool-down DAT_0061fe08); the friend tag is the
// player's city on the server, not a value of the client.
void Server::onMineLay(Session& s, const std::vector<uint8_t>& data, int64_t nowMs) {
  auto m = decodeMineLay(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed mine");
  if (!s.hasState || !mines_.ready() || nowMs - s.lastMineMs < 2000 || m->damage == 0 ||
      sumDistance(m->pos, s.state.pos) > 3000) {
    ++refusedMines_;
    return;
  }
  s.lastMineMs = nowMs;
  s.lastShotMs = nowMs;  // a launch is a shot
  MineSim ms;
  ms.kind = m->kind;
  ms.pos = {float(m->pos[0]), float(m->pos[1]), float(m->pos[2])};
  const float yaw = unpackAngle(m->yaw);
  ms.dir = {std::sin(yaw), 0, std::cos(yaw)};
  ms.hspeed = std::min<int>(m->hspeed, cfg_.maxSpeedCmPerS);
  ms.damage = m->damage;
  ms.timer = m->kind == 2 ? 8000 : 10000;
  ms.manual = (m->flags & MineManual) != 0;
  ms.smart = (m->flags & MineSmart) != 0;
  ms.stealth = m->kind == 2 && (m->flags & MineStealth) != 0;
  ms.tag = s.player.city;
  mines_.lay(s.station, s.player.city, ms, s.player.index);
}

void Server::mineTick(int64_t nowMs, int64_t wallSeconds) {
  if (!mines_.ready()) return;
  if (mineClockMs_ < 0) mineClockMs_ = nowMs;
  std::vector<MineField::Ship> ships;
  for (ConnId c : stations_) {
    if (!c) continue;
    const Session& o = sessions_.at(c);
    if (!o.hasState || nowMs - o.lastAcceptMs >= 4000) continue;  // "fresh" like the proxies (4000 ms)
    ships.push_back({o.station, {float(o.state.pos[0]), float(o.state.pos[1]), float(o.state.pos[2])},
                     unpackAngle(o.state.yaw), unpackAngle(o.state.pitch), unpackAngle(o.state.roll), o.state.shipType,
                     o.player.city});
  }
  const auto war = [this](int a, int b) { return cityWar(a, b); };
  const auto atWar = [&](int owner, int a, int b) { return mineLayerAtWar(cfg_.gameMode, owner, a, b, war); };
  for (int k = 0; mineClockMs_ + 20 <= nowMs && k < 50; ++k) {  // 20 ms steps, at most 1 s per call
    mineClockMs_ += 20;
    mines_.step(ships, atWar);
  }
  if (mineClockMs_ + 20 <= nowMs) mineClockMs_ = nowMs;
  // damage like a relayed 0x06 batch from the layer; the victim applies it (Net_RecvDamage)
  for (const MineField::Hit& h : mines_.takeHits())
    if (const Session* v = station(h.victim))
      deliverHits(sessions_.at(v->conn), h.owner, {{uint8_t(h.type), uint8_t(h.origin), 0, uint8_t(h.amount)}}, nowMs);
  std::erase_if(blasts_, [&](const Blast& b) { return nowMs - b.ms > int64_t{policeRules_.blastSeconds} * 1000; });
  for (const MineField::Gone& g : mines_.takeGone()) {
    if (g.exploded)  // a 0x98 report of a police boat refers to it
      blasts_.push_back({g.id, {int32_t(std::lround(g.pos.x)), int32_t(std::lround(g.pos.y)), int32_t(std::lround(g.pos.z))},
                         g.damage, nowMs});
    const MineGone mg{g.id, {int32_t(std::lround(g.pos.x)), int32_t(std::lround(g.pos.y)), int32_t(std::lround(g.pos.z))},
                      g.exploded};
    // A259: mine damage at units (0xA0) and towers (0xA1) - the
    // original takes the damage a client reports for a mine at a unit or tower; the server owns the mines, so it deals
    // the blast itself (mineBlast at the distance to the unit on the ground, at most MaxHitDamage per blast)
    if (g.exploded && !cfg_.combat())
      for (int r = 0; r < refineries_.count(); ++r)
        for (int k = 0; k < int(refineries_.refinery(r).places.size()); ++k) {
          const RefineryPlace& p = refineries_.refinery(r).places[size_t(k)];
          if (p.level <= 0) continue;
          const double dx = wrapDelta(wrapWorld(float(p.x)), mg.pos[0]), dz = wrapDelta(wrapWorld(float(p.z)), mg.pos[2]);
          const double dy = double(mines_.groundAt(float(p.x), float(p.z))) - g.pos.y;
          const int dmg = std::min(mineBlast(g.damage, float(std::sqrt(dx * dx + dy * dy + dz * dz))), refRules_.maxHitDamage);
          if (dmg <= 0) continue;
          ++refineryMineHits_;
          applyRefineryDamage(r, k, dmg, nowMs, wallSeconds);
        }
    // A262: the original server (0xA2) the same way: the box within 2500 cm of the blast
    // (full below 1500, else a third, FUN_0051bd60; the platform's ground as its height), at most MaxHitDamage
    if (g.exploded && !cfg_.combat())
      for (int i = 0; i < outposts_.count(); ++i)
        for (int k = 0; k < int(outposts_.state(i).slots.size()); ++k) {
          if (!outposts_.state(i).slots[size_t(k)].box) continue;
          const OutpostPart& p = outposts_.layout(i).platforms[size_t(k)];
          const double dx = wrapDelta(wrapWorld(float(p.x)), mg.pos[0]), dz = wrapDelta(wrapWorld(float(p.z)), mg.pos[2]);
          const double dy = double(mines_.groundAt(float(p.x), float(p.z))) - g.pos.y;
          const int dmg = std::min(outpostBoxBlast(g.damage, float(std::sqrt(dx * dx + dy * dy + dz * dz))),
                                   outpostRules_.maxHitDamage);
          if (dmg <= 0) continue;
          ++outpostMineHits_;
          applyOutpostDamage(i, k, dmg, nullptr, nowMs);
        }
    // to everybody who knows the mine, and for the explosion picture to everybody within sight of it
    for (auto& [c, o] : sessions_) {
      const bool knew = o.minesKnown.erase(g.id) > 0;
      if (o.loggedIn && (knew || (g.exploded && o.hasState && sumDistance(mg.pos, o.state.pos) <= kSightRange)))
        t_.send(c, encode(mg), Delivery::Reliable);
    }
  }
}

// mines within sight of the station that are new to it or changed since (at most kMaxMineInfos per answer)
void Server::sendMines(Session& s) {
  MineList out;
  for (const MineField::Entry& e : mines_.mines()) {
    const int32_t p[3] = {int32_t(std::lround(e.m.pos.x)), int32_t(std::lround(e.m.pos.y)), int32_t(std::lround(e.m.pos.z))};
    if (sumDistance(p, s.state.pos) > kSightRange) continue;
    auto it = s.minesKnown.find(e.id);
    if (it != s.minesKnown.end() && it->second == e.version) continue;
    if (out.mines.size() >= kMaxMineInfos) break;
    uint8_t f = 0;
    if (e.m.manual) f |= MineManual;
    if (e.m.smart) f |= MineSmart;
    if (e.m.stealth) f |= MineStealth;
    if (e.m.fixed) f |= MineFixed;
    if (e.m.settled) f |= MineSettled;
    if (mineArmed(e.m)) f |= MineArmed;
    out.mines.push_back({e.id, e.owner, uint8_t(e.m.kind), {p[0], p[1], p[2]}, f});
    s.minesKnown[e.id] = e.version;
  }
  if (!out.mines.empty()) t_.send(s.conn, encode(out), Delivery::Reliable);
}

// A280: every mission message also goes into the receiver's copy of its list (Session::missions), with the
// client's rule (0x72 FUN_0047f140 / 0x74 FUN_0047f210)
static void noteMission(std::vector<sarac::CityMission>& list, int city, int ware, bool done, int32_t rest,
                        int32_t price) {
  if (done) sarac::removeMission(list, city, ware);
  else sarac::setMission(list, {city, ware, price, rest});
}

void Server::sendMissionEvents() {
  for (const MissionEvent& e : economy_.takeEvents())
    if (!cfg_.combat()) {  // the original server send only in the full game (+8 bit 7 clear)
      sendToAll(net::encode(net::CityMission{uint8_t(e.city), e.ware, uint8_t(e.done), e.rest, e.price}));
      for (ConnId c : stations_)
        if (auto it = sessions_.find(c); c && it != sessions_.end())
          noteMission(it->second.missions, e.city, e.ware, e.done, e.rest, e.price);
    }
}

void Server::sendMissions(Session& s) {
  if (cfg_.combat() || !economy_.loaded()) return;
  for (int c = 1; c <= CityEconomy::kMissionCities; ++c)
    for (const CityMissionState& m : economy_.city(c).missions)
      if (m.ware != 0) {
        t_.send(s.conn, net::encode(net::CityMission{uint8_t(c), m.ware, 0, m.rest, m.price}), Delivery::Reliable);
        noteMission(s.missions, c, m.ware, false, m.rest, m.price);
      }
}

void Server::sendToAll(const std::vector<uint8_t>& m) {
  for (ConnId c : stations_)
    if (c) t_.send(c, m, Delivery::Reliable);
}

net::TeamScores Server::teamScores() const {
  net::TeamScores t = teams_;
  for (auto& tm : t.team) tm.members = 0;
  // **assumption** A210: members = players of the team logged in now (original: +1 at each login up to a maximum)
  for (ConnId c : stations_) {
    if (!c) continue;
    auto it = sessions_.find(c);
    if (it != sessions_.end() && it->second.player.city >= 1 && it->second.player.city <= 4)
      ++t.team[it->second.player.city - 1].members;
  }
  return t;
}

// A215: the original 0x01 (FUN_004a33c0) sets = 0 on every copy of the leaving station; the next
// tick of a torpedo copy (FUN_00529840) explodes it where it flies (FUN_00549140(.., 1)). The mines are the server's
// (A216): those near the torpedoes of his last accepted report that have not ended go off once, at the place the copy
// has reached (reported place + direction * speed * time since the report, at most kWeaponLeftMs; **approximation**:
// the receivers tick their copies with the mean speed up to the maximum) - only within sight of his submarine.
void Server::ownerGoneWeapons(Session& s, int64_t nowMs) {
  if (!s.hasState || s.inCity) return;
  for (const WeaponEntry& e : s.state.weapons) {
    if (e.type != 1 && e.type != 2 && e.type != 0x13) continue;
    const auto seen = s.weaponsSeen.find(uint16_t(e.type << 8 | e.id));
    if (seen == s.weaponsSeen.end()) continue;  // ended (0x0F) since
    const auto w = net::toStep(e);
    const float t = float(std::clamp<int64_t>(nowMs - seen->second.atMs, 0, kWeaponLeftMs)) / 1000.0f;
    const float v = float(e.speed) * t;
    const int32_t at[3] = {int32_t(w.pos.x + w.dir.x * v), int32_t(w.pos.y + w.dir.y * v), int32_t(w.pos.z + w.dir.z * v)};
    if (sumDistance(at, s.state.pos) > kSightRange) continue;
    mines_.triggerNear({float(at[0]), float(at[1]), float(at[2])}, 500);
    ++goneWeaponBlasts_;
  }
  s.weaponsSeen.clear();
}

// Original 0x06: the server relays damage batches without deciding. Own (A210): both must be at sea and
// within sight of each other, else the batch is dropped.
void Server::onHits(Session& s, const std::vector<uint8_t>& data, int64_t nowMs) {
  auto m = decodeHits(data, false);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed hits");
  const Session* target = station(m->station);
  if (!target || target == &s || !s.hasState || !target->hasState ||
      sumDistance(s.state.pos, target->state.pos) > kSightRange) {
    ++refusedHits_;
    return;
  }
  // own (A220): ramming (type 10) checked with the client's rules (game/ram_sim.h) on the last reports -
  // contact, the 3000-ms lock per pair, the damage the speeds allow (FUN_004bf6b0 with the face the
  // server finds), the face as the zone
  const ShipInfo* ri = mines_.ship(s.state.shipType);
  const ShipInfo* vi = mines_.ship(target->state.shipType);
  std::vector<HitEntry> entries;
  bool ramOpen = false, ramSeen = false;
  int ramLeft = 0, ramFaceZone = 0, ramGiven = 0;
  for (const HitEntry& e : m->entries) {
    // A215: the damage type of a torpedo is its - heavy 2, shock 0x13 (drains the target's energy,
    // FUN_004bf7b0 case 0x13); such an entry needs that launcher installed in the server's inventory of the shooter
    if ((e.kind == 2 || e.kind == 0x13) && !inv::launcherInstalled(s.items, game_.catalog(), inv::launcherAmmoFor(e.kind))) {
      ++refusedHits_;
      continue;
    }
    // A215: the harpoon ( = 3) hurts a SARAC only as the guided one (upgrade 4, FUN_00524860 -> the
    // guided torpedo tick); the plain harpoon (FUN_005231f0) damages animals only - so a type 3 entry needs a harpoon
    // launcher with upgrade 4 installed
    if (e.kind == 3 && !inv::launcherInstalled(s.items, game_.catalog(), inv::launcherAmmoFor(3), 4)) {
      ++refusedHits_;
      continue;
    }
    if (e.kind != 10) {
      entries.push_back(e);
      continue;
    }
    if (!ramSeen) {
      ramSeen = true;
      if (ri && vi) {
        // A288: the reports moved on to the hit's arrival, the highest speeds and the closest approach of
        // the reports within RamSpeedWindowMs (measured with real clients: selftest ramHonest)
        const RamTolerance tol{cfg_.ramContactSlackCm, cfg_.ramContactSpeedPercent, cfg_.ramImpactSlackCm,
                               cfg_.ramImpactSpeedPercent, cfg_.ramExtrapolateMs, cfg_.ramSpeedWindowMs};
        const std::vector<RamTrace> ha = ramTraces(s), hb = ramTraces(*target);
        const RamVerdict v = ramVerdict(s.state, *ri, target->state, *vi, nowMs, tol, &ha, &hb);
        const bool locked = s.ramLast == target->station && nowMs - s.ramLastMs < 3000;
        // the client sends nothing for a contact without damage, so the lock starts with an accepted entry
        ramOpen = v.contact && !locked && v.limit > 0;
        ramLeft = v.limit;
        ramFaceZone = v.face;
        if (ramOpen) {
          s.ramLast = target->station;
          s.ramLastMs = nowMs;
        }
      }
    }
    if (!ramOpen || ramLeft <= 0) {
      ++refusedHits_;
      continue;
    }
    HitEntry r = e;
    r.amount = static_cast<uint8_t>(std::min<int>(e.amount, ramLeft));
    r.value = static_cast<uint8_t>(ramFaceZone);
    if (r.amount < e.amount) ++refusedHits_;
    ramLeft -= r.amount;
    ramGiven += r.amount;
    entries.push_back(r);
  }
  // A292: the rammer's own damage (FUN_004b66a0 0x4b7552..: FUN_004bf6b0(impact, 1 / 2 by its point))
  // from the same impact: the damage to the victim's face (1 = front / 200, else / 50) gives impact >= 750 + that;
  // own >= (impact - 750) / 200. Towing, the own damage of the low points goes to the towed SARAC instead.
  if (ramGiven > 0 && cfg_.checkCrashes && !s.towing) {
    const int own = ramFaceZone == 1 ? ramGiven : ramGiven / 4;
    if (own > 0) expectEnv(s, 3, target->station & 0xFF, 1, own, nowMs);
  }
  if (entries.empty()) return;
  deliverHits(sessions_.at(target->conn), s.station, entries, nowMs);
}

// A281: every hit the server delivers is booked on its copy of the victim's ship and cargo (damage book):
// numbered (HitsTaken::seq), booked when the victim's cargo report confirms it (hitsApplied) or after hitAckMs. Only
// for a SARAC at sea (the client ignores hits off the sea / in the capsule: World::applyRemoteHit, main.cpp atSea).
void Server::deliverHits(Session& target, uint16_t from, const std::vector<HitEntry>& entries, int64_t nowMs) {
  Hits out{from, entries, target.hitSeq};
  if (target.hasState && !target.inCity && !target.destroyed && target.killDueMs < 0) {
    out.seq = ++target.hitSeq;
    for (const HitEntry& e : entries)
      target.pendingHits.push_back({out.seq, from, e.kind, e.value, e.amount, nowMs});
  }
  t_.send(target.conn, encode(out, true), Delivery::Reliable);
}

// books the pending hits up to seq upTo on the server's copy with the client's damage function (inv::applyDamage,
// World::damageShip) - with hitKlpPad extra KLP shares a lower bound of what the client must hold. A booked damage that
// destroys the SARAC (ShipSystems::destroyed, FUN_004bf7b0) expects its Destroyed within hitKillGraceMs.
bool Server::bookHits(Session& s, uint32_t upTo, int64_t nowMs) {
  if (s.pendingHits.empty() || s.pendingHits.front().seq > upTo) return false;
  Player p;
  const bool ok = game_.playerOf(s.player.saracType, s.items, s.ship, p);
  uint16_t last = 0;
  while (!s.pendingHits.empty() && s.pendingHits.front().seq <= upTo) {
    const Session::PendingHit h = s.pendingHits.front();
    s.pendingHits.erase(s.pendingHits.begin());
    if (!ok) continue;
    inv::applyDamage(p, game_.catalog(), h.amount, h.zone, h.kind, cfg_.hitKlpPad + int(s.granted.size()));
    last = h.from;
  }
  if (!ok) return false;
  s.items = inv::itemsOf(p);
  if (s.shipKnown) s.ship = inv::shipOf(p);
  if (p.ship.destroyed() && s.killDueMs < 0) {
    s.killDueMs = nowMs + cfg_.hitKillGraceMs;
    s.killShooter = last;
    s.lifeKill = false;
    s.pendingHits.clear();  // destroyed: later hits do not count (the client ignores them, World::applyRemoteHit)
  }
  return true;
}

// hits not confirmed within hitAckMs: booked by the server, its copy goes to the client; a SARAC the booked damage
// destroyed without its own Destroyed within hitKillGraceMs: destroyed by the server (KillNotice, the client follows)
void Server::hitTick(int64_t nowMs) {
  for (auto& [c, s] : sessions_) {
    if (!s.loggedIn || s.closing) continue;
    if (!s.pendingHits.empty() && nowMs - s.pendingHits.front().ms >= cfg_.hitAckMs) {
      uint32_t upTo = 0;
      for (const Session::PendingHit& h : s.pendingHits)
        if (nowMs - h.ms >= cfg_.hitAckMs) upTo = h.seq;
      if (bookHits(s, upTo, nowMs)) {
        ++refusedHitAcks_;
        saveCargo(s);
        sendCargo(s);
      }
    }
    if (s.killDueMs >= 0 && nowMs >= s.killDueMs) {
      s.killDueMs = -1;
      if (!s.hasState || s.destroyed) continue;
      ++forcedKills_;
      // out of oxygen = Net_SendDestroyed with damage type 0xB and no shooter (destroyedReport: 0x0E)
      net::Destroyed d = s.lifeKill ? destroyedReport(0, 0xB) : net::Destroyed{};
      if (s.lifeKill) ++oxygenKills_;
      else {
        d.shooter = s.killShooter;
        d.cause = CauseKilled;
      }
      s.lifeKill = false;
      bookDestroyed(s, d);
      s.forcedDestroyed = true;
    }
  }
}

// A285: oxygen and energy units of one kind (0 oxygen, 1 energy; ShipSystems::Tank) in the ship's tanks and
// the cargo's (a cargo tank with fill -1 is full)
static int lifeUnits(const Catalog& cat, const inv::Items& items, const inv::Ship* ship, int kind) {
  int u = 0;
  auto kindOf = [&](int id) {
    const CatalogItem* it = cat.find(id);
    return it ? ShipSystems::tankFromItem(*it).kind : -1;
  };
  if (ship)
    for (const inv::ShipPart& p : *ship)
      if (p.kind == 2 && kindOf(p.id) == kind) u += std::max(0, p.fill);
  for (const inv::Item& e : items)
    if (kindOf(e.id) == kind)
      if (const CatalogItem* it = cat.find(e.id)) u += e.fill < 0 ? it->fillMax : std::min(e.fill, it->fillMax);
  return u;
}

// A285: life support of the server's copy (CARGO_SPACE FUN_00415f30 every 20-ms tick of the player update,
// World::update -> LifeSupport::update) - the time since the last report at sea with that report's inputs, a lower
// bound of the client's consumption: the engine without its throttle share, no light, the installed artifacts, a
// running jammer (FUN_0041f3e0). Not in combat games (World: no life support), not in a city, not destroyed / in the
// capsule. Without energy (FUN_004077d0: == 0) the jammer, the artifact effects and the engine are off - the
// server drops those bits.
void Server::lifeReport(Session& s, SubState& m, bool fromCity, int64_t nowMs) {
  const bool suspect = cfg_.checkLife && throttleSuspect(s, m, nowMs);
  s.throttleBad = suspect;
  if (!cfg_.checkLife || cfg_.combat() || !s.started || !s.shipKnown || s.destroyed || (m.flags & SubState::Capsule) ||
      s.player.saracType < 0 || s.player.saracType >= game_.shipClasses()) {
    s.lifeMs = -1;
    s.lifePendingMs = 0;
    s.energyOut = false;
    return;
  }
  if (s.lifeMs >= 0 && !fromCity) s.lifePendingMs += std::clamp<int64_t>(nowMs - s.lifeMs, 0, cfg_.lifeGapMs);
  s.lifeMs = nowMs;
  if (suspect && !fromCity) {  // the time since the last report at full throttle with the engines on
    ++correctedThrottle_;
    s.lifeIn.engines = true;
    s.lifeIn.throttlePct = 100;
    lifeFlush(s, nowMs);
  }
  LifeSupport::Input in;
  in.engines = (m.flags & SubState::Engine) != 0;
  in.throttlePct = m.throttlePct;  // v47
  in.lightMode = m.light;
  in.docked = m.towedBy != 0;
  for (const inv::Item& e : s.items)
    if (const CatalogItem* it = e.state == 2 ? game_.catalog().find(e.id) : nullptr;
        it && it->artifact != CatalogItem::Artifact::None)
      ++in.artifacts;
  in.extraPerMin = (m.flags & SubState::Jammer) ? LifeSupport::kJammerPerMin : 0;
  // the time so far ran with the inputs of the last report; booked when they change or every second
  const bool same = in.engines == s.lifeIn.engines && in.docked == s.lifeIn.docked &&
                    in.throttlePct == s.lifeIn.throttlePct && in.lightMode == s.lifeIn.lightMode &&
                    in.artifacts == s.lifeIn.artifacts && in.extraPerMin == s.lifeIn.extraPerMin;
  if (!same || s.lifePendingMs >= 1000) lifeFlush(s, nowMs);
  s.lifeIn = in;
  constexpr uint32_t kPowered = SubState::Jammer | SubState::kArtifactFlags | SubState::Engine;
  if (s.energyOut && (m.flags & kPowered)) {
    m.flags &= ~kPowered;
    ++energyBits_;
  }
}

// A287: the used time of every installed artifact (World::updateArtifacts FUN_00407840: +20 ms per tick at
// sea while the SARAC has energy and is not destroyed - all kinds, also in combat games) - the time since the last
// report at sea (at most LifeGapMs, not over a city stay), without energy of the server's copy none. An
// artifact used up beyond ArtifactSlackMs goes (FUN_0040eaa0; the client removes it at its lifetime). Saved at most
// every ArtifactSaveMs.
void Server::artifactTick(Session& s, const net::SubState& m, bool fromCity, int64_t nowMs) {
  if (s.destroyed || (m.flags & SubState::Capsule)) {
    s.artMs = -1;
    return;
  }
  const int64_t dt = s.artMs >= 0 && !fromCity ? std::clamp<int64_t>(nowMs - s.artMs, 0, cfg_.lifeGapMs) : 0;
  s.artMs = nowMs;
  if (dt <= 0 || s.energyOut) return;
  const bool any = std::any_of(s.items.begin(), s.items.end(), [&](const inv::Item& e) {
    const CatalogItem* it = e.state == 2 ? game_.catalog().find(e.id) : nullptr;
    return it && it->artifact != CatalogItem::Artifact::None;
  });
  if (!any) return;
  s.artDirty = true;
  if (inv::useArtifacts(s.items, game_.catalog(), int(dt), cfg_.artifactSlackMs)) {
    ++artifactsExpired_;
    s.artDirty = false;
    s.artSavedMs = nowMs;
    saveCargo(s);
    return sendCargo(s);
  }
  if (nowMs - s.artSavedMs >= cfg_.artifactSaveMs) {
    s.artDirty = false;
    s.artSavedMs = nowMs;
    saveCargo(s);
  }
}

// A288: the noise (status byte, Player) the others' sonar hears, computed by the server with the
// client's rule (game/sensor_rules.h, FUN_004bfab0 / FUN_00415a10) from the reported throttle, silent running and
// relief sonar and its own copy of the ducts. Silent running (stopControls: throttle 0, engines off) only standing
// still on the throttle; the relief sonar not when silent, in the capsule or without energy (FUN_004be720); a throttle
// the way contradicts (throttleSuspect) counts as full. Without the game data: the class's range (A220).
void Server::noiseCheck(Session& s, net::SubState& m, int64_t nowMs) {
  const int cls = m.shipType;
  if (!cfg_.checkNoise || !game_.ready() || cls < 0 || cls >= int(game_.classes().size())) {
    if (const ShipInfo* si = mines_.ship(m.shipType)) {
      const auto [lo, hi] = noiseBounds(*si);
      const int n = std::clamp<int>(m.noise, lo, hi);
      if (n != m.noise) {
        m.noise = static_cast<uint8_t>(n);
        ++correctedStates_;
      }
    }
    return;
  }
  if ((m.flags & SubState::Silent) &&
      (m.throttlePct != 0 || (m.flags & (SubState::Engine | SubState::Capsule)) || s.throttleBad)) {
    m.flags &= ~SubState::Silent;
    ++correctedStates_;
  }
  if ((m.flags & SubState::Relief) && ((m.flags & (SubState::Silent | SubState::Capsule)) || s.energyOut)) {
    m.flags &= ~SubState::Relief;
    ++correctedStates_;
  }
  moveLimits(s, cls, nowMs);
  const int thr = s.throttleBad ? 100 : m.throttlePct;
  const SensorValues v = sensorValuesOf(game_.classes()[size_t(cls)], (m.flags & SubState::Silent) != 0, thr,
                                        (m.flags & SubState::Relief) != 0, &s.limitsPlayer.ship);
  const int n = std::clamp(v.noise, 0, 255);
  if (n != m.noise) {
    m.noise = static_cast<uint8_t>(n);
    ++correctedNoise_;
  }
}

// books the pending time on the server's copy (LifeSupport::update on a player built from it); out of oxygen
// (Player, the capsule FUN_004bb400) the station must report its destruction within HitKillGraceMs, else the
// server destroys it (hitTick, as a destroying hit)
void Server::lifeFlush(Session& s, int64_t nowMs) {
  if (s.lifePendingMs <= 0) return;
  const int64_t ms = s.lifePendingMs;
  s.lifePendingMs = 0;
  Player p;
  if (!game_.playerOf(s.player.saracType, s.items, s.ship, p)) return;
  const ShipClass& cls = game_.classes()[size_t(s.player.saracType)];
  const int o0 = s.life.oxygenUnits(p.ship), e0 = s.life.energyUnits(p.ship);
  for (int64_t left = ms; left > 0; left -= 1000) s.life.update(p.ship, cls, s.lifeIn, float(std::min<int64_t>(left, 1000)) / 1000.0f);
  if (s.life.oxygenUnits(p.ship) != o0 || s.life.energyUnits(p.ship) != e0) {
    s.ship = inv::shipOf(p);
    saveCargo(s);
  }
  s.energyOut = s.life.outOfEnergy(p.ship);
  if (s.life.outOfOxygen(p.ship) && s.killDueMs < 0 && s.hasState && !s.destroyed) {
    s.killDueMs = nowMs + cfg_.hitKillGraceMs;
    s.killShooter = 0;
    s.lifeKill = true;
  }
}

// a cargo report against the server's model: per kind at most the units of the server's copy plus its grants. More
// within LifeSlackUnits (the two models' accumulators started at different times - the server's unit went first):
// the tanks of that kind take the server's fills (lifeSynced, nothing goes back; the client follows with its own
// unit), or, moved meanwhile, -> 1 (the server's copy goes back); beyond -> 2 (refused). Fewer (the client used a unit
// the lower bound does not know yet: throttle, light, leaks, the satellite) -> taken, the server's accumulator of that
// kind starts again there.
int Server::lifeCheck(Session& s, inv::Items& items, inv::Ship& ship, bool hasShip, int64_t nowMs) {
  if (!cfg_.checkLife || cfg_.combat() || !s.started || !s.shipKnown) return 0;
  lifeFlush(s, nowMs);
  const Catalog& cat = game_.catalog();
  auto kindOf = [&](int id) {
    const CatalogItem* it = cat.find(id);
    return it ? ShipSystems::tankFromItem(*it).kind : -1;
  };
  int verdict = 0;
  for (int kind : {0, 1}) {
    const int have = lifeUnits(cat, s.items, &s.ship, kind) + lifeUnits(cat, s.granted, nullptr, kind);
    const int now = lifeUnits(cat, items, hasShip ? &ship : &s.ship, kind);
    if (now > have + cfg_.lifeSlackUnits) {
      verdict = 2;
    } else if (now > have) {
      if (hasShip)
        for (inv::ShipPart& p : ship)
          if (p.kind == 2 && kindOf(p.id) == kind)
            for (const inv::ShipPart& q : s.ship)
              if (q.kind == 2 && q.slot == p.slot && q.id == p.id) p.fill = std::min(p.fill, q.fill);
      for (inv::Item& e : items)
        if (kindOf(e.id) == kind)
          for (const inv::Item& q : s.items)
            if (q.bay == e.bay && q.id == e.id && q.fill >= 0) e.fill = e.fill < 0 ? q.fill : std::min(e.fill, q.fill);
      if (lifeUnits(cat, items, hasShip ? &ship : &s.ship, kind) > have) verdict = std::max(verdict, 1);
      else ++lifeSynced_;
    } else if (now < have) {
      kind == 0 ? s.life.restartOxygen() : s.life.restartEnergy();
    }
  }
  return verdict;
}

// Original 0x0F (FUN_004ac130): relayed to all. Own (A215): only to the stations within sight of the
// sender, with the sender's station filled in.
// Original 0x0F ProcessWeaponEnded: relayed to all others unchecked; the receivers' copies end (FUN_004a3290), a torpedo
// copy explodes and triggers the mines near it (FUN_00529840 -> FUN_00549140(.., 1)). Own (A215): only for a
// weapon of the sender the server saw in his reports (key type/id) within its possible flight since that report, or for
// an unreported one (ended between two reports) near his submarine; once per weapon. The mines go off here once (the
// server owns them, A216); relayed to the stations in sight and to those that got entries of this weapon.
void Server::onWeaponEnded(Session& s, const std::vector<uint8_t>& data, int64_t nowMs) {
  auto m = decodeWeaponEnded(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed weapon end");
  if (!s.hasState) return;
  m->station = s.station;
  const uint16_t key = uint16_t(m->type << 8 | m->id);
  // package and net share the running number (FUN_005235d0 -> FUN_00523b00)
  auto seen = s.weaponsSeen.find(key);
  if (seen == s.weaponsSeen.end() && m->type == 0x0E) seen = s.weaponsSeen.find(uint16_t(0x0F << 8 | m->id));
  const int vmax = std::max(sarac::weapons::kProjectileSpeedUpgraded, cfg_.maxSpeedCmPerS);
  bool ok = false;
  if (seen != s.weaponsSeen.end()) {
    const int v = std::max(std::min<int>(seen->second.maxSpeed, sarac::weapons::kProjectileSpeedUpgraded),
                           cfg_.maxSpeedCmPerS);
    const int64_t dt = std::clamp<int64_t>(nowMs - seen->second.atMs + kStatusGapMs, 0, kWeaponSeenMs);
    ok = sumDistance(m->pos, seen->second.pos.data()) <= 2 * v * dt / 1000 + kWeaponEndSlack;
    if (ok && m->type != 0x0E) s.weaponsSeen.erase(seen);
  } else {
    const int64_t dt = std::clamp<int64_t>(nowMs - s.lastAcceptMs + kStatusGapMs, 0, 2 * kStatusGapMs);
    ok = sumDistance(m->pos, s.state.pos) <= 2 * vmax * dt / 1000 + kWeaponEndSlack;
  }
  if (!ok) {
    ++refusedWeaponEnds_;
    return;
  }
  // FUN_00549140 (500): a mine at the end point goes off; package, harpoon and net copies end without an explosion
  const bool torpedo = m->type == 1 || m->type == 2 || m->type == 0x13;
  if (torpedo && sumDistance(m->pos, s.state.pos) <= kSightRange)
    mines_.triggerNear({float(m->pos[0]), float(m->pos[1]), float(m->pos[2])}, 500);
  const auto out = encode(*m);
  const uint32_t shown = uint32_t(s.station) << 16 | uint32_t(m->type) << 8 | m->id;
  for (ConnId c : stations_) {
    if (!c || c == s.conn) continue;
    auto it = sessions_.find(c);
    if (it == sessions_.end() || !it->second.hasState) continue;
    const bool had = it->second.weaponsShown.erase(shown) > 0;
    if (had || sumDistance(s.state.pos, it->second.state.pos) <= kSightRange) t_.send(c, out, Delivery::Reliable);
  }
}

// Original 0x07 -> the original server: statistics per cause, notice to all. Own (A210): a shooter
// who is not logged in or not within sight of the victim gets no credit (counted as without shooter).
void Server::onDestroyed(Session& s, const std::vector<uint8_t>& data) {
  auto m = decodeDestroyed(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed exit code");
  // A281: the server already destroyed this SARAC (damage book) - its own late report is not booked again
  if (s.forcedDestroyed && m->cause >= CauseCrash) return;
  bookDestroyed(s, *m);
}

void Server::bookDestroyed(Session& s, const net::Destroyed& md) {
  const net::Destroyed* m = &md;
  Session* shooter = nullptr;
  if (m->shooter && m->shooter != s.station) {
    if (const Session* o = station(m->shooter))
      if (o->hasState && s.hasState && sumDistance(s.state.pos, o->state.pos) <= kSightRange)
        shooter = &sessions_.at(o->conn);
  }
  if (m->cause == CauseLeaveCity) s.player.city = 0;  // original: city membership cleared / set
  if (m->cause == CauseJoinCity && m->city >= 1 && m->city <= 4) {
    // a new agent's first city brings the start capital of State_SelectCityDone FUN_00476db0, computed here
    // from the server's member counts (the original client computed it from 0x0E and reported it with 0x04)
    if (cfg_.gameMode != kTeamCombat && cfg_.gameMode != kFreeForAll && s.player.city == 0 && s.player.account == 0 &&
        !s.started) {
      const CityInfo ci = cityInfo();
      s.player.account = startCapital(ci.members, m->city);
      s.started = true;
      s.player.city = m->city;
      // A259: the start equipment is the server's as well (FrontEnd::newAgent -> Cargo_AddDevToFixCargoNum
      // FUN_004188f0 with the rank of the server's points); from here on items appear only through the server
      Player p = game_.emptyPlayer(s.player.saracType);
      cargo::startEquipment(p, game_.catalog(), game_.vfs(), false, true,
                            rankFor(game_.ranks(), std::max<long long>(s.player.score, 0)) == 0);
      s.items = inv::itemsOf(p);
      s.ship = inv::shipOf(p);
      s.shipKnown = true;
      s.granted.clear();
      saveCargo(s);
      sendCargo(s);
    }
    s.player.city = m->city;
  }
  if (m->cause == CauseLeaveCity || m->cause == CauseJoinCity) {
    sendToAll(encode(playerInfo(s)));
    outpostPlayerChanged(s);  // the original server: 0x7B for his boxes
    try {
      players_.update(s.player);  // the member counts read the records
    } catch (const db::Error&) {
    }
    sendToAll(encode(cityInfo()));
  }
  // without a (valid) shooter the original counts the reporter as both stations; OpenSARAC (A210) books a kill or a
  // mutual destruction without a shooter as "downed" only, so nobody credits himself with a kill
  uint8_t cause = m->cause;
  if (!shooter && (cause == CauseKilled || cause == CauseMutual)) cause = CauseDowned;
  Session& first = shooter ? *shooter : s;
  Stats a{first.player.kills, first.player.downed, first.player.crashes}, b{s.player.kills, s.player.downed, s.player.crashes};
  applyExitCause(cause, a, shooter ? &b : nullptr, first.player.city - 1, s.player.city - 1,
                 cfg_.gameMode == kTeamCombat, teams_);
  auto store = [&](Session& x, const Stats& st) {
    x.player.kills = st.kills;
    x.player.downed = st.downed;
    x.player.crashes = st.crashes;
    try {
      players_.update(x.player);
    } catch (const db::Error&) {
      // kept in memory, saved again at logout
    }
  };
  store(first, a);
  if (shooter) store(s, b);
  // A275: FUN_004be760(1) - the beacon takes the points before the penalty of the destruction (the client
  // sets it free before the server's 0x91 arrives) and the last position
  if (m->cause >= CauseCrash) dropBeacon(s);
  if (m->cause >= CauseCrash) killScores(s, shooter);
  if (m->cause >= CauseCrash) {
    freePolice(s, lastNowMs_);
    animals_.freeStation(s.station);  // own (A264): his animals give up
    s.destroyedMs = lastNowMs_;  // a tower kill (0x8D) needs this
    s.destroyedCause = m->cause;
    s.hasState = false;  // destroyed: the next report starts anew (respawn)
    s.destroyed = true;  // the escape capsule may be reported (A220)
    s.pendingHits.clear();  // a destroyed SARAC takes no further damage
    s.killDueMs = -1;
    s.lifeKill = false;
    s.lifeMs = -1;  // no life support until the next report at sea
    s.lifePendingMs = 0;
    if (s.dockedWith) undockPair(s);
    endTow(s);  // Player_Destroyed FUN_004be760: FUN_004c3340 / vtable
  }
  KillNotice n{m->cause, s.station, shooter ? shooter->station : uint16_t(0), m->city, s.player.name,
               shooter ? shooter->player.name : std::string()};
  sendToAll(encode(n));
}

}  // namespace sarac::server
