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
void Server::onMineLay(Session& sender, const std::vector<uint8_t>& data, int64_t nowMs) {
  auto msg = decodeMineLay(data);
  if (!msg) return reject(sender, static_cast<int>(RejectReason::BadMessage), "malformed mine");
  if (!sender.hasState || !mines_.ready() || nowMs - sender.lastMineMs < 2000 || msg->damage == 0 ||
      sumDistance(msg->pos, sender.state.pos) > 3000) {
    ++refusedMines_;
    return;
  }
  sender.lastMineMs = nowMs;
  sender.lastShotMs = nowMs;  // a launch is a shot
  MineSim ms;
  ms.kind = msg->kind;
  ms.pos = {float(msg->pos[0]), float(msg->pos[1]), float(msg->pos[2])};
  const float yaw = unpackAngle(msg->yaw);
  ms.dir = {std::sin(yaw), 0, std::cos(yaw)};
  ms.hspeed = std::min<int>(msg->hspeed, cfg_.maxSpeedCmPerS);
  ms.damage = msg->damage;
  ms.timer = msg->kind == 2 ? 8000 : 10000;
  ms.manual = (msg->flags & MineManual) != 0;
  ms.smart = (msg->flags & MineSmart) != 0;
  ms.stealth = msg->kind == 2 && (msg->flags & MineStealth) != 0;
  ms.tag = sender.player.city;
  mines_.lay(sender.station, sender.player.city, ms, sender.player.index);
}

void Server::mineTick(int64_t nowMs, int64_t wallSeconds) {
  if (!mines_.ready()) return;
  if (mineClockMs_ < 0) mineClockMs_ = nowMs;
  std::vector<MineField::Ship> ships;
  for (ConnId conn : stations_) {
    if (!conn) continue;
    const Session& session = sessions_.at(conn);
    if (!session.hasState || nowMs - session.lastAcceptMs >= 4000) continue;  // "fresh" like the proxies (4000 ms)
    const SubState& state = session.state;
    ships.push_back({session.station, {float(state.pos[0]), float(state.pos[1]), float(state.pos[2])},
                     unpackAngle(state.yaw), unpackAngle(state.pitch), unpackAngle(state.roll), state.shipType,
                     session.player.city});
  }
  const auto war = [this](int fromCity, int toCity) { return cityWar(fromCity, toCity); };
  const auto atWar = [&](int owner, int fromCity, int toCity) {
    return mineLayerAtWar(cfg_.gameMode, owner, fromCity, toCity, war);
  };
  for (int k = 0; mineClockMs_ + 20 <= nowMs && k < 50; ++k) {  // 20 ms steps, at most 1 s per call
    mineClockMs_ += 20;
    mines_.step(ships, atWar);
  }
  if (mineClockMs_ + 20 <= nowMs) mineClockMs_ = nowMs;
  // damage like a relayed 0x06 batch from the layer; the victim applies it (Net_RecvDamage)
  for (const MineField::Hit& hit : mines_.takeHits())
    if (const Session* victim = station(hit.victim))
      deliverHits(sessions_.at(victim->conn), hit.owner, {{hit.kind, uint8_t(hit.origin), 0, uint8_t(hit.amount)}},
                  nowMs);
  std::erase_if(blasts_,
                [&](const Blast& blast) { return nowMs - blast.ms > int64_t{policeRules_.blastSeconds} * 1000; });
  for (const MineField::Gone& gone : mines_.takeGone()) {
    const int32_t goneX = int32_t(std::lround(gone.pos.x)), goneY = int32_t(std::lround(gone.pos.y)),
                  goneZ = int32_t(std::lround(gone.pos.z));
    if (gone.exploded)  // a 0x98 report of a police boat refers to it
      blasts_.push_back({gone.id, {goneX, goneY, goneZ}, gone.damage, nowMs});
    const MineGone mg{gone.id, {goneX, goneY, goneZ}, gone.exploded};
    // A259: mine damage at units (0xA0) and towers (0xA1) - the
    // original takes the damage a client reports for a mine at a unit or tower; the server owns the mines, so it deals
    // the blast itself (mineBlast at the distance to the unit on the ground, at most MaxHitDamage per blast)
    if (gone.exploded && !cfg_.combat())
      for (int r = 0; r < refineries_.count(); ++r)
        for (int k = 0; k < int(refineries_.refinery(r).places.size()); ++k) {
          const RefineryPlace& placeState = refineries_.refinery(r).places[size_t(k)];
          if (placeState.level <= 0) continue;
          const double dx = wrapDelta(wrapWorld(float(placeState.x)), mg.pos[0]),
                       dz = wrapDelta(wrapWorld(float(placeState.z)), mg.pos[2]);
          const double dy = double(mines_.groundAt(float(placeState.x), float(placeState.z))) - gone.pos.y;
          const int dmg =
              std::min(mineBlast(gone.damage, float(std::sqrt(dx * dx + dy * dy + dz * dz))), refRules_.maxHitDamage);
          if (dmg <= 0) continue;
          ++refineryMineHits_;
          applyRefineryDamage(r, k, dmg, nowMs, wallSeconds);
        }
    // A262: the original server (0xA2) the same way: the box within 2500 cm of the blast
    // (full below 1500, else a third, FUN_0051bd60; the platform's ground as its height), at most MaxHitDamage
    if (gone.exploded && !cfg_.combat())
      for (int i = 0; i < outposts_.count(); ++i)
        for (int k = 0; k < int(outposts_.state(i).slots.size()); ++k) {
          if (!outposts_.state(i).slots[size_t(k)].box) continue;
          const OutpostPart& platform = outposts_.layout(i).platforms[size_t(k)];
          const double dx = wrapDelta(wrapWorld(float(platform.x)), mg.pos[0]),
                       dz = wrapDelta(wrapWorld(float(platform.z)), mg.pos[2]);
          const double dy = double(mines_.groundAt(float(platform.x), float(platform.z))) - gone.pos.y;
          const int dmg = std::min(outpostBoxBlast(gone.damage, float(std::sqrt(dx * dx + dy * dy + dz * dz))),
                                   outpostRules_.maxHitDamage);
          if (dmg <= 0) continue;
          ++outpostMineHits_;
          applyOutpostDamage(i, k, dmg, nullptr, nowMs);
        }
    // to everybody who knows the mine, and for the explosion picture to everybody within sight of it
    for (auto& [conn, session] : sessions_) {
      const bool knew = session.minesKnown.erase(gone.id) > 0;
      if (session.loggedIn &&
          (knew || (gone.exploded && session.hasState && sumDistance(mg.pos, session.state.pos) <= kSightRange)))
        t_.send(conn, encode(mg), Delivery::Reliable);
    }
  }
}

// mines within sight of the station that are new to it or changed since (at most kMaxMineInfos per answer)
void Server::sendMines(Session& session) {
  MineList out;
  for (const MineField::Entry& mine : mines_.mines()) {
    const int32_t minePos[3] = {int32_t(std::lround(mine.m.pos.x)), int32_t(std::lround(mine.m.pos.y)),
                                int32_t(std::lround(mine.m.pos.z))};
    if (sumDistance(minePos, session.state.pos) > kSightRange) continue;
    auto it = session.minesKnown.find(mine.id);
    if (it != session.minesKnown.end() && it->second == mine.version) continue;
    if (out.mines.size() >= kMaxMineInfos) break;
    uint8_t flags = 0;
    if (mine.m.manual) flags |= MineManual;
    if (mine.m.smart) flags |= MineSmart;
    if (mine.m.stealth) flags |= MineStealth;
    if (mine.m.fixed) flags |= MineFixed;
    if (mine.m.settled) flags |= MineSettled;
    if (mineArmed(mine.m)) flags |= MineArmed;
    out.mines.push_back({mine.id, mine.owner, uint8_t(mine.m.kind), {minePos[0], minePos[1], minePos[2]}, flags});
    session.minesKnown[mine.id] = mine.version;
  }
  if (!out.mines.empty()) t_.send(session.conn, encode(out), Delivery::Reliable);
}

// A280: every mission message also goes into the receiver's copy of its list (Session::missions), with the
// client's rule (0x72 FUN_0047f140 / 0x74 FUN_0047f210)
static void noteMission(std::vector<sarac::CityMission>& list, int city, int ware, bool done, int32_t rest,
                        int32_t price) {
  if (done) sarac::removeMission(list, city, ware);
  else sarac::setMission(list, {city, ware, price, rest});
}

void Server::sendMissionEvents() {
  for (const MissionEvent& event : economy_.takeEvents())
    if (!cfg_.combat()) {  // the original server send only in the full game (+8 bit 7 clear)
      sendToAll(
          net::encode(net::CityMission{uint8_t(event.city), event.ware, uint8_t(event.done), event.rest, event.price}));
      for (ConnId conn : stations_)
        if (auto it = sessions_.find(conn); conn && it != sessions_.end())
          noteMission(it->second.missions, event.city, event.ware, event.done, event.rest, event.price);
    }
}

void Server::sendMissions(Session& session) {
  if (cfg_.combat() || !economy_.loaded()) return;
  for (int c = 1; c <= CityEconomy::kMissionCities; ++c)
    for (const CityMissionState& mission : economy_.city(c).missions)
      if (mission.ware != 0) {
        t_.send(session.conn, net::encode(net::CityMission{uint8_t(c), mission.ware, 0, mission.rest, mission.price}),
                Delivery::Reliable);
        noteMission(session.missions, c, mission.ware, false, mission.rest, mission.price);
      }
}

void Server::sendToAll(const std::vector<uint8_t>& bytes) {
  for (ConnId conn : stations_)
    if (conn) t_.send(conn, bytes, Delivery::Reliable);
}

net::TeamScores Server::teamScores() const {
  net::TeamScores scores = teams_;
  for (auto& tm : scores.team) tm.members = 0;
  // **assumption** A210: members = players of the team logged in now (original: +1 at each login up to a maximum)
  for (ConnId conn : stations_) {
    if (!conn) continue;
    auto it = sessions_.find(conn);
    if (it != sessions_.end() && it->second.player.city >= 1 && it->second.player.city <= 4)
      ++scores.team[it->second.player.city - 1].members;
  }
  return scores;
}

// A215: the original 0x01 (FUN_004a33c0) sets = 0 on every copy of the leaving station; the next
// tick of a torpedo copy (FUN_00529840) explodes it where it flies (FUN_00549140(.., 1)). The mines are the server's
// (A216): those near the torpedoes of his last accepted report that have not ended go off once, at the place the copy
// has reached (reported place + direction * speed * time since the report, at most kWeaponLeftMs; **approximation**:
// the receivers tick their copies with the mean speed up to the maximum) - only within sight of his submarine.
void Server::ownerGoneWeapons(Session& session, int64_t nowMs) {
  if (!session.hasState || session.inCity) return;
  for (const WeaponEntry& weapon : session.state.weapons) {
    if (!isTorpedo(weapon.type)) continue;
    const auto seen = session.weaponsSeen.find(uint16_t(toByte(weapon.type) << 8 | weapon.id));
    if (seen == session.weaponsSeen.end()) continue;  // ended (0x0F) since
    const auto step = net::toStep(weapon);
    const float ageS = float(std::clamp<int64_t>(nowMs - seen->second.atMs, 0, kWeaponLeftMs)) / 1000.0f;
    const float travelCm = float(weapon.speed) * ageS;
    const int32_t at[3] = {int32_t(step.pos.x + step.dir.x * travelCm), int32_t(step.pos.y + step.dir.y * travelCm),
                           int32_t(step.pos.z + step.dir.z * travelCm)};
    if (sumDistance(at, session.state.pos) > kSightRange) continue;
    mines_.triggerNear({float(at[0]), float(at[1]), float(at[2])}, 500);
    ++goneWeaponBlasts_;
  }
  session.weaponsSeen.clear();
}

// Original 0x06: the server relays damage batches without deciding. Own (A210): both must be at sea and
// within sight of each other, else the batch is dropped.
void Server::onHits(Session& sender, const std::vector<uint8_t>& data, int64_t nowMs) {
  auto msg = decodeHits(data, false);
  if (!msg) return reject(sender, static_cast<int>(RejectReason::BadMessage), "malformed hits");
  const Session* target = station(msg->station);
  if (!target || target == &sender || !sender.hasState || !target->hasState ||
      sumDistance(sender.state.pos, target->state.pos) > kSightRange) {
    ++refusedHits_;
    return;
  }
  // own (A220): ramming (type 10) checked with the client's rules (game/ram_sim.h) on the last reports -
  // contact, the 3000-ms lock per pair, the damage the speeds allow (FUN_004bf6b0 with the face the
  // server finds), the face as the zone
  const ShipInfo* ri = mines_.ship(sender.state.shipType);
  const ShipInfo* vi = mines_.ship(target->state.shipType);
  std::vector<HitEntry> entries;
  bool ramOpen = false, ramSeen = false;
  int ramLeft = 0, ramFaceZone = 0, ramGiven = 0;
  for (const HitEntry& entry : msg->entries) {
    // A215: the damage type of a torpedo is its kind - heavy 2, shock 0x13 (drains the target's energy,
    // FUN_004bf7b0 case 0x13); such an entry needs that launcher installed in the server's inventory of the shooter
    const bool needsLauncher = entry.kind == DamageKind::HeavyTorpedo || entry.kind == DamageKind::ShockTorpedo;
    const WeaponType torpedo =
        entry.kind == DamageKind::HeavyTorpedo ? WeaponType::HeavyTorpedo : WeaponType::ShockTorpedo;
    if (needsLauncher && !inv::launcherInstalled(sender.items, game_.catalog(), inv::launcherAmmoFor(torpedo))) {
      ++refusedHits_;
      continue;
    }
    // A215: the harpoon (kind 3) hurts a SARAC only as the guided one (upgrade 4, FUN_00524860 -> the
    // guided torpedo tick); the plain harpoon (FUN_005231f0) damages animals only - so a type 3 entry needs a harpoon
    // launcher with upgrade 4 installed
    if (entry.kind == DamageKind::Harpoon &&
        !inv::launcherInstalled(sender.items, game_.catalog(), inv::launcherAmmoFor(WeaponType::Harpoon), 4)) {
      ++refusedHits_;
      continue;
    }
    if (entry.kind != DamageKind::Collision) {
      entries.push_back(entry);
      continue;
    }
    if (!ramSeen) {
      ramSeen = true;
      if (ri && vi) {
        // A288: the reports moved on to the hit's arrival, the highest speeds and the closest approach of
        // the reports within RamSpeedWindowMs (measured with real clients: selftest ramHonest)
        const RamTolerance tol{cfg_.ramContactSlackCm, cfg_.ramContactSpeedPercent, cfg_.ramImpactSlackCm,
                               cfg_.ramImpactSpeedPercent, cfg_.ramExtrapolateMs, cfg_.ramSpeedWindowMs};
        const std::vector<RamTrace> ha = ramTraces(sender), hb = ramTraces(*target);
        const RamVerdict verdict = ramVerdict(sender.state, *ri, target->state, *vi, nowMs, tol, &ha, &hb);
        const bool locked = sender.ramLast == target->station && nowMs - sender.ramLastMs < 3000;
        // the client sends nothing for a contact without damage, so the lock starts with an accepted entry
        ramOpen = verdict.contact && !locked && verdict.limit > 0;
        ramLeft = verdict.limit;
        ramFaceZone = verdict.face;
        if (ramOpen) {
          sender.ramLast = target->station;
          sender.ramLastMs = nowMs;
        }
      }
    }
    if (!ramOpen || ramLeft <= 0) {
      ++refusedHits_;
      continue;
    }
    HitEntry kept = entry;
    kept.amount = static_cast<uint8_t>(std::min<int>(entry.amount, ramLeft));
    kept.value = static_cast<uint8_t>(ramFaceZone);
    if (kept.amount < entry.amount) ++refusedHits_;
    ramLeft -= kept.amount;
    ramGiven += kept.amount;
    entries.push_back(kept);
  }
  // A292: the rammer's own damage (FUN_004b66a0 0x4b7552..: FUN_004bf6b0(impact, 1 / 2 by its point))
  // from the same impact: the damage to the victim's face (1 = front / 200, else / 50) gives impact >= 750 + that;
  // own >= (impact - 750) / 200. Towing, the own damage of the low points goes to the towed SARAC instead.
  if (ramGiven > 0 && cfg_.checkCrashes && !sender.towing) {
    const int own = ramFaceZone == 1 ? ramGiven : ramGiven / 4;
    if (own > 0) expectEnv(sender, 3, target->station & 0xFF, 1, own, nowMs);
  }
  if (entries.empty()) return;
  deliverHits(sessions_.at(target->conn), sender.station, entries, nowMs);
}

// A281: every hit the server delivers is booked on its copy of the victim's ship and cargo (damage book):
// numbered (HitsTaken::seq), booked when the victim's cargo report confirms it (hitsApplied) or after hitAckMs. Only
// for a SARAC at sea (the client ignores hits off the sea / in the capsule: World::applyRemoteHit, main.cpp atSea).
void Server::deliverHits(Session& target, uint16_t from, const std::vector<HitEntry>& entries, int64_t nowMs) {
  Hits out{from, entries, target.hitSeq};
  if (target.hasState && !target.inCity && !target.destroyed && target.killDueMs < 0) {
    out.seq = ++target.hitSeq;
    for (const HitEntry& entry : entries)
      target.pendingHits.push_back({out.seq, from, entry.kind, entry.value, entry.amount, nowMs});
  }
  t_.send(target.conn, encode(out, true), Delivery::Reliable);
}

// books the pending hits up to seq upTo on the server's copy with the client's damage function (inv::applyDamage,
// World::damageShip) - with hitKlpPad extra KLP shares a lower bound of what the client must hold. A booked damage that
// destroys the SARAC (ShipSystems::destroyed, FUN_004bf7b0) expects its Destroyed within hitKillGraceMs.
bool Server::bookHits(Session& session, uint32_t upTo, int64_t nowMs) {
  if (session.pendingHits.empty() || session.pendingHits.front().seq > upTo) return false;
  Player player;
  const bool ok = game_.playerOf(session.player.saracType, session.items, session.ship, player);
  uint16_t last = 0;
  while (!session.pendingHits.empty() && session.pendingHits.front().seq <= upTo) {
    const Session::PendingHit hit = session.pendingHits.front();
    session.pendingHits.erase(session.pendingHits.begin());
    if (!ok) continue;
    inv::applyDamage(player, game_.catalog(), hit.amount, hit.zone, hit.kind,
                     cfg_.hitKlpPad + int(session.granted.size()));
    last = hit.from;
  }
  if (!ok) return false;
  session.items = inv::itemsOf(player);
  if (session.shipKnown) session.ship = inv::shipOf(player);
  if (player.ship.destroyed() && session.killDueMs < 0) {
    session.killDueMs = nowMs + cfg_.hitKillGraceMs;
    session.killShooter = last;
    session.lifeKill = false;
    session.pendingHits.clear();  // destroyed: later hits do not count (the client ignores them, World::applyRemoteHit)
  }
  return true;
}

// hits not confirmed within hitAckMs: booked by the server, its copy goes to the client; a SARAC the booked damage
// destroyed without its own Destroyed within hitKillGraceMs: destroyed by the server (KillNotice, the client follows)
void Server::hitTick(int64_t nowMs) {
  for (auto& [conn, session] : sessions_) {
    if (!session.loggedIn || session.closing) continue;
    if (!session.pendingHits.empty() && nowMs - session.pendingHits.front().ms >= cfg_.hitAckMs) {
      uint32_t upTo = 0;
      for (const Session::PendingHit& hit : session.pendingHits)
        if (nowMs - hit.ms >= cfg_.hitAckMs) upTo = hit.seq;
      if (bookHits(session, upTo, nowMs)) {
        ++refusedHitAcks_;
        saveCargo(session);
        sendCargo(session);
      }
    }
    if (session.killDueMs >= 0 && nowMs >= session.killDueMs) {
      session.killDueMs = -1;
      if (!session.hasState || session.destroyed) continue;
      ++forcedKills_;
      // out of oxygen = Net_SendDestroyed with damage type 0xB and no shooter (destroyedReport: 0x0E)
      net::Destroyed report = session.lifeKill ? destroyedReport(0, DamageKind::Oxygen) : net::Destroyed{};
      if (session.lifeKill) ++oxygenKills_;
      else {
        report.shooter = session.killShooter;
        report.cause = CauseKilled;
      }
      session.lifeKill = false;
      bookDestroyed(session, report);
      session.forcedDestroyed = true;
    }
  }
}

// A285: oxygen and energy units of one kind (0 oxygen, 1 energy; ShipSystems::Tank) in the ship's tanks and
// the cargo's (a cargo tank with fill -1 is full)
static int lifeUnits(const Catalog& cat, const inv::Items& items, const inv::Ship* ship, int kind) {
  int units = 0;
  auto kindOf = [&](int id) {
    const CatalogItem* it = cat.find(id);
    return it ? ShipSystems::tankFromItem(*it).kind : -1;
  };
  if (ship)
    for (const inv::ShipPart& part : *ship)
      if (part.kind == 2 && kindOf(part.id) == kind) units += std::max(0, part.fill);
  for (const inv::Item& item : items)
    if (kindOf(item.id) == kind)
      if (const CatalogItem* it = cat.find(item.id))
        units += item.fill < 0 ? it->fillMax : std::min(item.fill, it->fillMax);
  return units;
}

// A285: life support of the server's copy (CARGO_SPACE FUN_00415f30 every 20-ms tick of the player update,
// World::update -> LifeSupport::update) - the time since the last report at sea with that report's inputs, a lower
// bound of the client's consumption: the engine without its throttle share, no light, the installed artifacts, a
// running jammer (FUN_0041f3e0). Not in combat games (World: no life support), not in a city, not destroyed / in the
// capsule. Without energy (FUN_004077d0: == 0) the jammer, the artifact effects and the engine are off - the
// server drops those bits.
void Server::lifeReport(Session& session, SubState& state, bool fromCity, int64_t nowMs) {
  const bool suspect = cfg_.checkLife && throttleSuspect(session, state, nowMs);
  session.throttleBad = suspect;
  if (!cfg_.checkLife || cfg_.combat() || !session.started || !session.shipKnown || session.destroyed ||
      (state.flags & SubState::Capsule) || session.player.saracType < 0 ||
      session.player.saracType >= game_.shipClasses()) {
    session.lifeMs = -1;
    session.lifePendingMs = 0;
    session.energyOut = false;
    return;
  }
  if (session.lifeMs >= 0 && !fromCity)
    session.lifePendingMs += std::clamp<int64_t>(nowMs - session.lifeMs, 0, cfg_.lifeGapMs);
  session.lifeMs = nowMs;
  if (suspect && !fromCity) {  // the time since the last report at full throttle with the engines on
    ++correctedThrottle_;
    session.lifeIn.engines = true;
    session.lifeIn.throttlePct = 100;
    lifeFlush(session, nowMs);
  }
  LifeSupport::Input in;
  in.engines = (state.flags & SubState::Engine) != 0;
  in.throttlePct = state.throttlePct;  // v47
  in.lightMode = state.light;
  in.docked = state.towedBy != 0;
  for (const inv::Item& item : session.items)
    if (const CatalogItem* it = item.state == 2 ? game_.catalog().find(item.id) : nullptr;
        it && it->artifact != CatalogItem::Artifact::None)
      ++in.artifacts;
  in.extraPerMin = (state.flags & SubState::Jammer) ? LifeSupport::kJammerPerMin : 0;
  // the time so far ran with the inputs of the last report; booked when they change or every second
  const bool same = in.engines == session.lifeIn.engines && in.docked == session.lifeIn.docked &&
                    in.throttlePct == session.lifeIn.throttlePct && in.lightMode == session.lifeIn.lightMode &&
                    in.artifacts == session.lifeIn.artifacts && in.extraPerMin == session.lifeIn.extraPerMin;
  if (!same || session.lifePendingMs >= 1000) lifeFlush(session, nowMs);
  session.lifeIn = in;
  constexpr uint32_t kPowered = SubState::Jammer | SubState::kArtifactFlags | SubState::Engine;
  if (session.energyOut && (state.flags & kPowered)) {
    state.flags &= ~kPowered;
    ++energyBits_;
  }
}

// A287: the used time of every installed artifact (World::updateArtifacts FUN_00407840: +20 ms per tick at
// sea while the SARAC has energy and is not destroyed - all kinds, also in combat games) - the time since the last
// report at sea (at most LifeGapMs, not over a city stay), without energy of the server's copy none. An
// artifact used up beyond ArtifactSlackMs goes (FUN_0040eaa0; the client removes it at its lifetime). Saved at most
// every ArtifactSaveMs.
void Server::artifactTick(Session& session, const net::SubState& state, bool fromCity, int64_t nowMs) {
  if (session.destroyed || (state.flags & SubState::Capsule)) {
    session.artMs = -1;
    return;
  }
  const int64_t dt =
      session.artMs >= 0 && !fromCity ? std::clamp<int64_t>(nowMs - session.artMs, 0, cfg_.lifeGapMs) : 0;
  session.artMs = nowMs;
  if (dt <= 0 || session.energyOut) return;
  const bool any = std::any_of(session.items.begin(), session.items.end(), [&](const inv::Item& item) {
    const CatalogItem* it = item.state == 2 ? game_.catalog().find(item.id) : nullptr;
    return it && it->artifact != CatalogItem::Artifact::None;
  });
  if (!any) return;
  session.artDirty = true;
  if (inv::useArtifacts(session.items, game_.catalog(), int(dt), cfg_.artifactSlackMs)) {
    ++artifactsExpired_;
    session.artDirty = false;
    session.artSavedMs = nowMs;
    saveCargo(session);
    return sendCargo(session);
  }
  if (nowMs - session.artSavedMs >= cfg_.artifactSaveMs) {
    session.artDirty = false;
    session.artSavedMs = nowMs;
    saveCargo(session);
  }
}

// A288: the noise (status byte, Player) the others' sonar hears, computed by the server with the
// client's rule (game/sensor_rules.h, FUN_004bfab0 / FUN_00415a10) from the reported throttle, silent running and
// relief sonar and its own copy of the ducts. Silent running (stopControls: throttle 0, engines off) only standing
// still on the throttle; the relief sonar not when silent, in the capsule or without energy (FUN_004be720); a throttle
// the way contradicts (throttleSuspect) counts as full. Without the game data: the class's range (A220).
void Server::noiseCheck(Session& session, net::SubState& state, int64_t nowMs) {
  const int cls = state.shipType;
  if (!cfg_.checkNoise || !game_.ready() || cls < 0 || cls >= int(game_.classes().size())) {
    if (const ShipInfo* si = mines_.ship(state.shipType)) {
      const auto [lo, hi] = noiseBounds(*si);
      const int noise = std::clamp<int>(state.noise, lo, hi);
      if (noise != state.noise) {
        state.noise = static_cast<uint8_t>(noise);
        ++correctedStates_;
      }
    }
    return;
  }
  if ((state.flags & SubState::Silent) &&
      (state.throttlePct != 0 || (state.flags & (SubState::Engine | SubState::Capsule)) || session.throttleBad)) {
    state.flags &= ~SubState::Silent;
    ++correctedStates_;
  }
  if ((state.flags & SubState::Relief) &&
      ((state.flags & (SubState::Silent | SubState::Capsule)) || session.energyOut)) {
    state.flags &= ~SubState::Relief;
    ++correctedStates_;
  }
  moveLimits(session, cls, nowMs);
  const int thr = session.throttleBad ? 100 : state.throttlePct;
  const SensorValues values = sensorValuesOf(game_.classes()[size_t(cls)], (state.flags & SubState::Silent) != 0, thr,
                                             (state.flags & SubState::Relief) != 0, &session.limitsPlayer.ship);
  const int noise = std::clamp(values.noise, 0, 255);
  if (noise != state.noise) {
    state.noise = static_cast<uint8_t>(noise);
    ++correctedNoise_;
  }
}

// books the pending time on the server's copy (LifeSupport::update on a player built from it); out of oxygen
// (Player, the capsule FUN_004bb400) the station must report its destruction within HitKillGraceMs, else the
// server destroys it (hitTick, as a destroying hit)
void Server::lifeFlush(Session& session, int64_t nowMs) {
  if (session.lifePendingMs <= 0) return;
  const int64_t ms = session.lifePendingMs;
  session.lifePendingMs = 0;
  Player player;
  if (!game_.playerOf(session.player.saracType, session.items, session.ship, player)) return;
  const ShipClass& cls = game_.classes()[size_t(session.player.saracType)];
  const int o0 = session.life.oxygenUnits(player.ship), e0 = session.life.energyUnits(player.ship);
  for (int64_t left = ms; left > 0; left -= 1000)
    session.life.update(player.ship, cls, session.lifeIn, float(std::min<int64_t>(left, 1000)) / 1000.0f);
  if (session.life.oxygenUnits(player.ship) != o0 || session.life.energyUnits(player.ship) != e0) {
    session.ship = inv::shipOf(player);
    saveCargo(session);
  }
  session.energyOut = session.life.outOfEnergy(player.ship);
  if (session.life.outOfOxygen(player.ship) && session.killDueMs < 0 && session.hasState && !session.destroyed) {
    session.killDueMs = nowMs + cfg_.hitKillGraceMs;
    session.killShooter = 0;
    session.lifeKill = true;
  }
}

// a cargo report against the server's model: per kind at most the units of the server's copy plus its grants. More
// within LifeSlackUnits (the two models' accumulators started at different times - the server's unit went first):
// the tanks of that kind take the server's fills (lifeSynced, nothing goes back; the client follows with its own
// unit), or, moved meanwhile, -> 1 (the server's copy goes back); beyond -> 2 (refused). Fewer (the client used a unit
// the lower bound does not know yet: throttle, light, leaks, the satellite) -> taken, the server's accumulator of that
// kind starts again there.
int Server::lifeCheck(Session& session, inv::Items& items, inv::Ship& ship, bool hasShip, int64_t nowMs) {
  if (!cfg_.checkLife || cfg_.combat() || !session.started || !session.shipKnown) return 0;
  lifeFlush(session, nowMs);
  const Catalog& cat = game_.catalog();
  auto kindOf = [&](int id) {
    const CatalogItem* it = cat.find(id);
    return it ? ShipSystems::tankFromItem(*it).kind : -1;
  };
  int verdict = 0;
  for (int kind : {0, 1}) {
    const int have =
        lifeUnits(cat, session.items, &session.ship, kind) + lifeUnits(cat, session.granted, nullptr, kind);
    const int now = lifeUnits(cat, items, hasShip ? &ship : &session.ship, kind);
    if (now > have + cfg_.lifeSlackUnits) {
      verdict = 2;
    } else if (now > have) {
      if (hasShip)
        for (inv::ShipPart& part : ship)
          if (part.kind == 2 && kindOf(part.id) == kind)
            for (const inv::ShipPart& knownPart : session.ship)
              if (knownPart.kind == 2 && knownPart.slot == part.slot && knownPart.id == part.id)
                part.fill = std::min(part.fill, knownPart.fill);
      for (inv::Item& item : items)
        if (kindOf(item.id) == kind)
          for (const inv::Item& knownItem : session.items)
            if (knownItem.bay == item.bay && knownItem.id == item.id && knownItem.fill >= 0)
              item.fill = item.fill < 0 ? knownItem.fill : std::min(item.fill, knownItem.fill);
      if (lifeUnits(cat, items, hasShip ? &ship : &session.ship, kind) > have) verdict = std::max(verdict, 1);
      else ++lifeSynced_;
    } else if (now < have) {
      kind == 0 ? session.life.restartOxygen() : session.life.restartEnergy();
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
void Server::onWeaponEnded(Session& sender, const std::vector<uint8_t>& data, int64_t nowMs) {
  auto msg = decodeWeaponEnded(data);
  if (!msg) return reject(sender, static_cast<int>(RejectReason::BadMessage), "malformed weapon end");
  if (!sender.hasState) return;
  msg->station = sender.station;
  const uint16_t key = uint16_t(toByte(msg->type) << 8 | msg->id);
  // package and net share the running number (FUN_005235d0 -> FUN_00523b00)
  auto seen = sender.weaponsSeen.find(key);
  if (seen == sender.weaponsSeen.end() && msg->type == WeaponType::NetPackage)
    seen = sender.weaponsSeen.find(uint16_t(toByte(WeaponType::Net) << 8 | msg->id));
  const int vmax = std::max(sarac::weapons::kProjectileSpeedUpgraded, cfg_.maxSpeedCmPerS);
  bool ok = false;
  if (seen != sender.weaponsSeen.end()) {
    const int speedLimit =
        std::max(std::min<int>(seen->second.maxSpeed, sarac::weapons::kProjectileSpeedUpgraded), cfg_.maxSpeedCmPerS);
    const int64_t dt = std::clamp<int64_t>(nowMs - seen->second.atMs + kStatusGapMs, 0, kWeaponSeenMs);
    ok = sumDistance(msg->pos, seen->second.pos.data()) <= 2 * speedLimit * dt / 1000 + kWeaponEndSlack;
    if (ok && msg->type != WeaponType::NetPackage) sender.weaponsSeen.erase(seen);
  } else {
    const int64_t dt = std::clamp<int64_t>(nowMs - sender.lastAcceptMs + kStatusGapMs, 0, 2 * kStatusGapMs);
    ok = sumDistance(msg->pos, sender.state.pos) <= 2 * vmax * dt / 1000 + kWeaponEndSlack;
  }
  if (!ok) {
    ++refusedWeaponEnds_;
    return;
  }
  // FUN_00549140 (500): a mine at the end point goes off; package, harpoon and net copies end without an explosion
  const bool torpedo = isTorpedo(msg->type);
  if (torpedo && sumDistance(msg->pos, sender.state.pos) <= kSightRange)
    mines_.triggerNear({float(msg->pos[0]), float(msg->pos[1]), float(msg->pos[2])}, 500);
  const auto out = encode(*msg);
  const uint32_t shown = uint32_t(sender.station) << 16 | uint32_t(toByte(msg->type)) << 8 | msg->id;
  for (ConnId conn : stations_) {
    if (!conn || conn == sender.conn) continue;
    auto it = sessions_.find(conn);
    if (it == sessions_.end() || !it->second.hasState) continue;
    const bool had = it->second.weaponsShown.erase(shown) > 0;
    if (had || sumDistance(sender.state.pos, it->second.state.pos) <= kSightRange)
      t_.send(conn, out, Delivery::Reliable);
  }
}

// Original 0x07 -> the original server: statistics per cause, notice to all. Own (A210): a shooter
// who is not logged in or not within sight of the victim gets no credit (counted as without shooter).
void Server::onDestroyed(Session& sender, const std::vector<uint8_t>& data) {
  auto msg = decodeDestroyed(data);
  if (!msg) return reject(sender, static_cast<int>(RejectReason::BadMessage), "malformed exit code");
  // A281: the server already destroyed this SARAC (damage book) - its own late report is not booked again
  if (sender.forcedDestroyed && msg->cause >= CauseCrash) return;
  bookDestroyed(sender, *msg);
}

void Server::bookDestroyed(Session& session, const net::Destroyed& md) {
  const net::Destroyed* msg = &md;
  Session* shooter = nullptr;
  if (msg->shooter && msg->shooter != session.station) {
    if (const Session* reported = station(msg->shooter))
      if (reported->hasState && session.hasState && sumDistance(session.state.pos, reported->state.pos) <= kSightRange)
        shooter = &sessions_.at(reported->conn);
  }
  if (msg->cause == CauseLeaveCity) session.player.city = 0;  // original: city membership cleared / set
  if (msg->cause == CauseJoinCity && msg->city >= 1 && msg->city <= 4) {
    // a new agent's first city brings the start capital of State_SelectCityDone FUN_00476db0, computed here
    // from the server's member counts (the original client computed it from 0x0E and reported it with 0x04)
    if (cfg_.gameMode != kTeamCombat && cfg_.gameMode != kFreeForAll && session.player.city == 0 &&
        session.player.account == 0 && !session.started) {
      const CityInfo ci = cityInfo();
      session.player.account = startCapital(ci.members, msg->city);
      session.started = true;
      session.player.city = msg->city;
      // A259: the start equipment is the server's as well (FrontEnd::newAgent -> Cargo_AddDevToFixCargoNum
      // FUN_004188f0 with the rank of the server's points); from here on items appear only through the server
      Player player = game_.emptyPlayer(session.player.saracType);
      cargo::startEquipment(player, game_.catalog(), game_.vfs(), false, true,
                            rankFor(game_.ranks(), std::max<long long>(session.player.score, 0)) == 0);
      session.items = inv::itemsOf(player);
      session.ship = inv::shipOf(player);
      session.shipKnown = true;
      session.granted.clear();
      saveCargo(session);
      sendCargo(session);
    }
    session.player.city = msg->city;
  }
  if (msg->cause == CauseLeaveCity || msg->cause == CauseJoinCity) {
    sendToAll(encode(playerInfo(session)));
    outpostPlayerChanged(session);  // the original server: 0x7B for his boxes
    savePlayerNow(session.player.index);  // the member counts read the records
    sendToAll(encode(cityInfo()));
  }
  // without a (valid) shooter the original counts the reporter as both stations; OpenSARAC (A210) books a kill or a
  // mutual destruction without a shooter as "downed" only, so nobody credits himself with a kill
  uint8_t cause = msg->cause;
  if (!shooter && (cause == CauseKilled || cause == CauseMutual)) cause = CauseDowned;
  Session& first = shooter ? *shooter : session;
  Stats firstStats{first.player.kills, first.player.downed, first.player.crashes},
      secondStats{session.player.kills, session.player.downed, session.player.crashes};
  applyExitCause(cause, firstStats, shooter ? &secondStats : nullptr, first.player.city - 1, session.player.city - 1,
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
  store(first, firstStats);
  if (shooter) store(session, secondStats);
  // A275: FUN_004be760(1) - the beacon takes the points before the penalty of the destruction (the client
  // sets it free before the server's 0x91 arrives) and the last position
  if (msg->cause >= CauseCrash) dropBeacon(session);
  if (msg->cause >= CauseCrash) killScores(session, shooter);
  if (msg->cause >= CauseCrash) {
    freePolice(session, lastNowMs_);
    animals_.freeStation(session.station);  // own (A264): his animals give up
    session.destroyedMs = lastNowMs_;  // a tower kill (0x8D) needs this
    session.destroyedCause = msg->cause;
    session.hasState = false;  // destroyed: the next report starts anew (respawn)
    session.destroyed = true;  // the escape capsule may be reported (A220)
    session.pendingHits.clear();  // a destroyed SARAC takes no further damage
    session.killDueMs = -1;
    session.lifeKill = false;
    session.lifeMs = -1;  // no life support until the next report at sea
    session.lifePendingMs = 0;
    if (session.dockedWith) undockPair(session);
    endTow(session);  // Player_Destroyed FUN_004be760: FUN_004c3340 / vtable
  }
  KillNotice notice{msg->cause, session.station,     shooter ? shooter->station : uint16_t(0),
                    msg->city,  session.player.name, shooter ? shooter->player.name : std::string()};
  sendToAll(encode(notice));
}

}  // namespace sarac::server
