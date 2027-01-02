// The server: animals, seabed objects, weapon effects, docking flights, city gates, launchers.
#include "opensarac_version.h"
#include "game/animal_bleeds.h"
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

// ---- A264: animals ----

bool Server::animalNear(const int32_t pos[3], int id) const {
  const Animals* animalData = game_.animals();
  if (!animalData || id < 0 || size_t(id) >= animalData->animals().size()) return false;
  const Animal& an = animalData->animals()[size_t(id)];
  const int64_t dx = wrapDelta(net::wrapWorld(an.cx), pos[0]), dz = wrapDelta(net::wrapWorld(an.cz), pos[2]);
  return std::abs(dx) + std::abs(dz) <= animalRules_.reach;
}

void Server::saveAnimalBoard(int64_t nowMs) {
  if (animals_.changes() == animalsSaved_) return;
  store("animals", Retry::NoRetry, [this, nowMs] {  // not saved: the counter stays behind, saved again later
    saveAnimals(db_, animals_, nowMs, int64_t{animalRules_.forgetSeconds} * 1000);
    animalsSaved_ = animals_.changes();
  });
}

// 0x12: station <= 299; the animal busy (an attacker, or its last attack / kill younger than 255 s)
// -> 0x22 to the asker; else time, station, 0x12 back to him and to all. 0x14: station 0, to
// all. 0x95: not killed -> time, to all. Own (A264): the station is the sender, he is
// near the animal, it attacks at all (Attack); the end only from the attacked one; the secondary attack only from him,
// its start time within SecondaryWindowSeconds; a refused ask is answered with 0x22 so the client stops waiting
void Server::onAnimalAttack(Session& sender, const std::vector<uint8_t>& data, int64_t nowMs) {
  auto msg = decodeAnimalAttack(data);
  if (!msg) return reject(sender, static_cast<int>(RejectReason::BadMessage), "malformed animal attack");
  sender.animalMs = nowMs;  // an animal stops a SARAC too (no crash verdict for a while)
  const int64_t forget = int64_t{animalRules_.forgetSeconds} * 1000;
  const Animals* animalData = game_.animals();
  const bool ok = !cfg_.combat() && animalData && sender.hasState && msg->station == sender.station &&
                  animals_.valid(msg->animal) && animalNear(sender.state.pos, msg->animal) &&
                  animalData->types()[size_t(animalData->animals()[msg->animal].type)].attack;
  AnimalAttack out = *msg;
  out.time = nowMs;
  switch (msg->kind) {
    case AnimalAttackKind::Ask: {
      // A283: the reported start of the chase near the asker (the server follows it from there)
      const bool start = ok && chaseStartOk(sender, msg->animal, msg->pos);
      if (start && animals_.request(msg->animal, sender.station, nowMs, forget)) {
        out.kind = AnimalAttackKind::Granted;
        out.pos[0] = out.pos[1] = out.pos[2] = 0;
        out.dir[0] = out.dir[1] = out.dir[2] = 0;
        startChase(sender, msg->animal, msg->pos, msg->dir, nowMs);
        sendToAll(encode(out));  // the asker included (the original server)
      } else {
        if (!start) ++refusedAnimals_;
        out.kind = AnimalAttackKind::Refused;
        t_.send(sender.conn, encode(out), Delivery::Reliable);
      }
      break;
    }
    case AnimalAttackKind::Ended: {
      // A283: the end of an attack on the sender. With the collision (reason 1) the server deals the damage;
      // without, only with a reason the server sees (FUN_00403cd0 case 1: time, return distance, refinery / outpost
      // near, capsule; the animal's damage: an own shot during the attack) - else it follows the chase on (a contact
      // then is a forced hit) and the others hear the end when it ends
      auto it = std::find_if(chases_.begin(), chases_.end(), [&](const AnimalChase& chase) {
        return chase.animal == msg->animal && chase.station == sender.station;
      });
      if (!ok || animals_.at(msg->animal).station != sender.station) {
        ++refusedAnimals_;
        break;
      }
      if (it != chases_.end()) {
        if (msg->reason == 1) chaseHit(*it, sender, false, nowMs);
        else if (it->contactMs >= 0) chaseHit(*it, sender, true, nowMs);
        else if (!chaseEndOk(*it, sender, nowMs)) {
          ++refusedAnimalEnds_;
          break;
        }
        chases_.erase(it);
      }
      animals_.done(msg->animal, sender.station);
      out.pos[0] = out.pos[1] = out.pos[2] = 0;
      out.dir[0] = out.dir[1] = out.dir[2] = 0;
      out.reason = 0;
      sendToAll(encode(out));
      break;
    }
    case AnimalAttackKind::Secondary:
      if (!ok || msg->time > nowMs || nowMs - msg->time > int64_t{animalRules_.secondaryWindowSeconds} * 1000 ||
          !animals_.secondary(msg->animal, sender.station, nowMs)) {
        ++refusedAnimals_;
        break;
      }
      out.time = msg->time;  // the attack start for FUN_00404740
      // A283: a resumed attack is followed again (from the reported pose, near the asker)
      if (std::none_of(chases_.begin(), chases_.end(),
                       [&](const AnimalChase& chase) { return chase.animal == msg->animal; }) &&
          chaseStartOk(sender, msg->animal, msg->pos))
        startChase(sender, msg->animal, msg->pos, msg->dir, nowMs);
      out.pos[0] = out.pos[1] = out.pos[2] = 0;
      out.dir[0] = out.dir[1] = out.dir[2] = 0;
      sendToAll(encode(out));
      break;
    case AnimalAttackKind::ChaseStarted: {
      // A283: the attacked client's chase started (after the grant, the animal went on along its path):
      // the referee restarts from that pose and time - once, near the asked pose, not before the grant
      auto it = std::find_if(chases_.begin(), chases_.end(), [&](const AnimalChase& chase) {
        return chase.animal == msg->animal && chase.station == sender.station;
      });
      const bool fine = ok && it != chases_.end() && !it->started && msg->time >= it->startMs && msg->time <= nowMs &&
                        std::abs(double(wrapDelta(it->ref[0], msg->pos[0]))) +
                                std::abs(double(msg->pos[1] - it->askY)) +
                                std::abs(double(wrapDelta(it->ref[2], msg->pos[2]))) <=
                            double(animalRules_.chaseStartSlackCm);
      if (!fine) {
        ++refusedAnimals_;
        break;
      }
      const int relPos[3] = {wrapDelta(it->ref[0], msg->pos[0]), msg->pos[1], wrapDelta(it->ref[2], msg->pos[2])};
      int chaseDir[3] = {msg->dir[0], msg->dir[1], msg->dir[2]};
      if (fx::length3(chaseDir[0], chaseDir[1], chaseDir[2]) < 256)
        chaseDir[0] = 0, chaseDir[1] = 0, chaseDir[2] = 1024;
      for (int k = 0; k < 3; ++k) {
        it->an.pos[k] = it->an.fp[k] = it->an.ret[k] = relPos[k];
        it->an.dir[k] = chaseDir[k];
        it->an.fp[3 + k] = chaseDir[k];
      }
      it->simMs = msg->time;
      it->contactMs = -1;
      it->started = true;
      break;
    }
    default:  // 1 / 2 come from the server only
      ++refusedAnimals_;
      break;
  }
  saveAnimalBoard(nowMs);
}

// ---- A283: referee of the animal collisions ----
// The clients move the animals (docs/gameplay/08_animals.md); the attacked client reports the collision (0x14 with reason 1)
// and online leaves the damage to the server. The server follows every attack it granted with the shared chase code
// (chase::step, FUN_00403660 state 1) from the pose the asker reported, the target = the attacked station's reports
// (extrapolated with its speed). A contact the client keeps silent about (the followed animal's centre in the ship
// box for ContactGraceMs) is dealt as a forced hit; an end without a visible reason is refused. **assumption** A283:
// the report extrapolated with its speed instead of the client's path, "an own shot" for the animal's damage.
bool Server::chaseStartOk(const Session& asker, int animal, const int32_t pos[3]) const {
  const Animals* animalData = game_.animals();
  if (!animalData || !asker.hasState || !animals_.valid(animal)) return false;
  const AnimalType& ty = animalData->types()[size_t(animalData->animals()[size_t(animal)].type)];
  const double dx = wrapDelta(asker.state.pos[0], pos[0]), dy = double(pos[1]) - asker.state.pos[1],
               dz = wrapDelta(asker.state.pos[2], pos[2]);
  return std::sqrt(dx * dx + dy * dy + dz * dz) < double(ty.attackDistance + animalRules_.chaseStartSlackCm) &&
         animalNear(pos, animal);
}

void Server::startChase(const Session& asker, int animal, const int32_t pos[3], const int16_t dir[3], int64_t nowMs) {
  const Animals* animalData = game_.animals();
  if (!animalData) return;
  std::erase_if(chases_, [&](const AnimalChase& chase) { return chase.animal == animal; });
  AnimalChase chase;
  chase.animal = animal;
  chase.station = asker.station;
  chase.an = animalData->animals()[size_t(animal)];
  chase.ref[0] = pos[0];
  chase.ref[2] = pos[2];
  chase.askY = pos[1];
  int chaseDir[3] = {dir[0], dir[1], dir[2]};
  if (fx::length3(chaseDir[0], chaseDir[1], chaseDir[2]) < 256)
    chaseDir[0] = 0, chaseDir[1] = 0, chaseDir[2] = 1024;  // no usable direction
  const int startPos[3] = {0, pos[1], 0};
  for (int k = 0; k < 3; ++k) {
    chase.an.pos[k] = startPos[k];
    chase.an.dir[k] = chaseDir[k];
    chase.an.fp[k] = startPos[k];
    chase.an.fp[3 + k] = chaseDir[k];
    chase.an.ret[k] = startPos[k];
  }
  chase.an.state = 1;
  chase.an.target = 0;
  chase.startMs = chase.simMs = nowMs;
  chases_.push_back(chase);
}

bool Server::chaseContact(const AnimalChase& chase, const Session& victim, int* face) const {
  const ShipInfo* si = mines_.ship(victim.state.shipType);
  const ObModel* ob = game_.animalOb(chase.an.type);
  if (!si || !victim.hasState || !ob) return false;
  return chaseInAnimal(victim.state, *si, chase.ref, chase.simMs, chase.an.pos, chase.an.dir, *ob,
                       animalRules_.contactMarginCm, face);
}

void Server::chaseHit(AnimalChase& chase, Session& victim, bool forced, int64_t nowMs) {
  const Animals* animalData = game_.animals();
  if (!animalData) return;
  const AnimalType& ty = animalData->types()[size_t(chase.an.type)];
  int face = 0;
  chaseContact(chase, victim, &face);  // the face where the followed animal is (none known: 0, FUN_00520650 inside)
  if (ty.damagePts > 0)
    deliverHits(victim, 0,
                {{DamageKind::Animal, 0, uint8_t(std::clamp(face, 0, 31)), uint8_t(std::clamp(ty.damagePts, 0, 255))}},
                nowMs);
  ++animalHits_;
  if (forced) ++forcedAnimalHits_;
}

bool Server::chaseEndOk(const AnimalChase& chase, const Session& victim, int64_t nowMs) const {
  // FUN_00403cd0 case 1 for the own player: capsule / destroyed, the animal's damage (an own shot during the attack),
  // refinery (20000) / outpost (25000) near, 150000 ms, 20000 cm from the return point - with the report slack
  const int slack = animalRules_.chaseStartSlackCm;
  if (!victim.hasState || victim.destroyed || (victim.state.flags & SubState::Capsule) ||
      victim.lastShotMs >= chase.startMs)
    return true;
  if (nowMs - chase.startMs + animalRules_.contactGraceMs >= animalRules_.attackMaxMs) return true;
  if (fx::length3(chase.an.pos[0] - chase.an.ret[0], chase.an.pos[1] - chase.an.ret[1],
                  chase.an.pos[2] - chase.an.ret[2]) +
          slack >=
      animalRules_.attackReturnCm)
    return true;
  auto near2 = [&](int x, int z, int radiusCm) {
    return fx::length2(wrapDelta(net::wrapWorld(float(x)), victim.state.pos[0]),
                       wrapDelta(net::wrapWorld(float(z)), victim.state.pos[2])) < radiusCm + slack;
  };
  for (const Refinery& refinery : game_.refineries().refineries)
    if (near2(refinery.x, refinery.z, 20000)) return true;
  for (const Outpost& outpost : game_.outposts())
    if (near2(outpost.x, outpost.z, 25000)) return true;
  return false;
}

void Server::animalTick(int64_t nowMs) {
  if (chases_.empty()) return;
  const Animals* animalData = game_.animals();
  const auto ground = [this](float x, float z) { return game_.groundHeight(x, z); };
  for (size_t i = 0; i < chases_.size();) {
    AnimalChase& chase = chases_[i];
    Session* victim = sessionOf(chase.station);
    bool drop = !animalData || !victim || !victim->hasState || victim->destroyed || victim->inCity ||
                animals_.at(chase.animal).station != chase.station || animals_.at(chase.animal).killed;
    // the shared chase in 20-ms ticks up to now (at most 2 s per server tick)
    for (int n = 0; !drop && chase.simMs + 20 <= nowMs && n < 100; ++n) {
      chase.simMs += 20;
      int targetPos[3];
      chaseTarget(victim->state, chase.ref, chase.simMs, targetPos);
      const auto groundAt = [&](float x, float z) {
        return ground(float(net::wrapWorld(float(chase.ref[0]) + x)), float(net::wrapWorld(float(chase.ref[2]) + z)));
      };
      chase::step(chase.an, targetPos, groundAt);
      if (chase.contactMs < 0 && chaseContact(chase, *victim, nullptr)) chase.contactMs = chase.simMs;
    }
    if (!drop && chase.contactMs >= 0 && nowMs - chase.contactMs > animalRules_.contactGraceMs) {
      // the client kept the collision quiet: the server's hit, the attack ends for all (0x14 of the station)
      chaseHit(chase, *victim, true, nowMs);
      animals_.done(chase.animal, chase.station);
      AnimalAttack out{AnimalAttackKind::Ended, uint16_t(chase.animal), chase.station, nowMs};
      sendToAll(encode(out));
      drop = true;
    }
    // the original's own end of the attack (time, return distance): the client's 0x14 follows; the chase is over
    if (!drop && (nowMs - chase.startMs > animalRules_.attackMaxMs + animalRules_.contactGraceMs ||
                  fx::length3(chase.an.pos[0] - chase.an.ret[0], chase.an.pos[1] - chase.an.ret[1],
                              chase.an.pos[2] - chase.an.ret[2]) >=
                      animalRules_.attackReturnCm + animalRules_.chaseStartSlackCm))
      drop = true;
    if (drop) chases_.erase(chases_.begin() + std::ptrdiff_t(i));
    else ++i;
  }
  saveAnimalBoard(nowMs);
}

// 0x13: station 0, time, killed, to all. Own (A264): the sender's station, near, an own shot not
// long ago, the animal mortal (MaxDamageLevel > 0, no school) and not dead already, the position near the animal; the
// time is the server's. AnimalKill (0x90 event 0x1F of FUN_00402870) is worth nothing online: the original server's
// the original server ends at 0x1E
void Server::onAnimalKilled(Session& sender, const std::vector<uint8_t>& data, int64_t nowMs) {
  auto msg = decodeAnimalKilled(data);
  if (!msg) return reject(sender, static_cast<int>(RejectReason::BadMessage), "malformed animal kill");
  const int64_t forget = int64_t{animalRules_.forgetSeconds} * 1000;
  const Animals* animalData = game_.animals();
  if (cfg_.combat() || !animalData || !sender.hasState || msg->station != sender.station ||
      !animals_.valid(msg->animal) || !animalNear(sender.state.pos, msg->animal) ||
      !animalNear(msg->pos, msg->animal) ||
      nowMs - sender.lastShotMs > int64_t{animalRules_.killAfterShotSeconds} * 1000) {
    ++refusedAnimals_;
    return;
  }
  const AnimalType& ty = animalData->types()[size_t(animalData->animals()[msg->animal].type)];
  if (ty.group) {  // A268: a school caught in the own net (0x2C reported before, NetHoldSeconds)
    auto it = sender.netted.find(msg->animal);
    if (it == sender.netted.end() || nowMs - it->second > int64_t{animalRules_.netHoldSeconds} * 1000 ||
        !animals_.kill(msg->animal, nowMs, forget)) {
      ++refusedAnimals_;
      return;
    }
    sender.netted.erase(it);
    // FUN_004105f0: count x TrupIndex into the cargo - granted by the server (goods with kCaughtGoodsFill)
    if (const CatalogItem* it2 = game_.catalog().find(ty.trupIndex)) {
      const bool goods = it2->refill == Refill::Goods;
      for (int k = 0; k < animalData->animals()[msg->animal].count; ++k)
        grant(sender, {0, it2->id, 0, goods ? cargo::kCaughtGoodsFill : -1, -1, 0, 0, 0});
    }
    AnimalKilled out = *msg;
    out.time = nowMs;
    sendToAll(encode(out));
    saveAnimalBoard(nowMs);
    return;
  }
  if (ty.maxDamageLevel <= 0 || !animals_.kill(msg->animal, nowMs, forget)) {
    ++refusedAnimals_;
    return;
  }
  // A271: every client drops the meat itself (not shredded: FUN_005491d0 -> FUN_00543750, count
  // range(place[2], place[3]) from a cell seed) - the server keeps the upper bound near the reported place
  if (!msg->shredded && ty.trupIndex > 0)
    if (const CatalogItem* meat = game_.catalog().find(ty.trupIndex)) {
      Deposits::Pool pool;
      pool.kind = 1;
      pool.item = meat->id;
      pool.count = std::max(meat->place[2], meat->place[3]);
      std::copy(msg->pos, msg->pos + 3, pool.pos.begin());
      pool.atS = lastWallS_;
      deposits_.addPool(pool);
    }
  AnimalKilled out = *msg;
  out.time = nowMs;
  sendToAll(encode(out));  // no points: the original server ends at 0x1E (AnimalKill 0x1F counts 0 online)
  saveAnimalBoard(nowMs);
}

// 0x35 / 0x2C / 0xBB: passed on to all by the original. Own (A264): the sender's station, near the animal, alive; 0x2C
// only for a school, 0xBB only for a simple animal (no attacker, no school); a bleed point of the model (A322); the
// time is the server's
void Server::onAnimalEvent(Session& sender, const std::vector<uint8_t>& data, int64_t nowMs) {
  auto msg = decodeAnimalEvent(data);
  if (!msg) return reject(sender, static_cast<int>(RejectReason::BadMessage), "malformed animal event");
  const Animals* animalData = game_.animals();
  const int64_t forget = int64_t{animalRules_.forgetSeconds} * 1000;
  if (cfg_.combat() || !animalData || !sender.hasState || msg->station != sender.station ||
      !animals_.valid(msg->animal) || !animalNear(sender.state.pos, msg->animal) ||
      animals_.dead(msg->animal, nowMs, forget)) {
    ++refusedAnimals_;
    return;
  }
  const AnimalType& ty = animalData->types()[size_t(animalData->animals()[msg->animal].type)];
  if ((msg->kind == AnimalEventKind::Net && !ty.group) ||
      (msg->kind == AnimalEventKind::Flee && (ty.group || ty.attack))) {
    ++refusedAnimals_;
    return;
  }
  if (msg->kind == AnimalEventKind::Bleed) {  // A322: the bleed point must be one of the animal model's points
    const ObModel* ob = game_.animalOb(animalData->animals()[msg->animal].type);
    if (!ob || !bleedPointValid(msg->value, ob->points.size())) {
      ++refusedAnimals_;
      return;
    }
  }
  if (msg->kind == AnimalEventKind::Net) {  // A268: only with the own net out (stepInfo 0x0F), once per school
    const bool net = std::any_of(sender.state.weapons.begin(), sender.state.weapons.end(),
                                 [](const auto& weapon) { return weapon.type == WeaponType::Net; });
    if (!net || sender.netted.count(msg->animal)) {
      ++refusedAnimals_;
      return;
    }
    std::erase_if(sender.netted,
                  [&](const auto& held) { return nowMs - held.second > int64_t{animalRules_.netHoldSeconds} * 1000; });
    for (auto& [conn, other] : sessions_)  // one net per school
      if (&other != &sender && other.netted.count(msg->animal)) {
        ++refusedAnimals_;
        return;
      }
    sender.netted[msg->animal] = nowMs;
  }
  AnimalEvent out = *msg;
  out.time = nowMs;
  sendToAll(encode(out));
}

// 0x37: 0x38 with the server time and per animal first..first+29 the seconds since its
// kill (0 = alive); entries older than 255 s are reset
void Server::onAnimalSquare(Session& sender, const std::vector<uint8_t>& data, int64_t nowMs) {
  auto msg = decodeAnimalSquare(data);
  if (!msg) return reject(sender, static_cast<int>(RejectReason::BadMessage), "malformed animal square");
  if (cfg_.combat() || !animals_.valid(msg->first)) {
    ++refusedAnimals_;
    return;
  }
  AnimalSquareInfo out;
  out.first = msg->first;
  out.time = nowMs;
  const auto ages = animals_.ages(msg->first, kAnimalsPerSquare, nowMs, int64_t{animalRules_.forgetSeconds} * 1000);
  std::copy(ages.begin(), ages.end(), out.ages.begin());
  t_.send(sender.conn, encode(out), Delivery::Reliable);
  saveAnimalBoard(nowMs);
}

// ---- A265: seabed objects, weapon effects, docking flights ----

int64_t Server::restoreSeconds(int itemId) const {
  if (itemId < 0 || itemId > 255 || !economy_.loaded()) return 0;
  return int64_t{economy_.resource(itemId).restore} * terrainRules_.restoreUnitSeconds;
}

void Server::saveTakenObjects() {
  if (taken_.changes() == takenSaved_) return;
  store("taken objects", Retry::NoRetry, [this] {  // not saved: the counter stays behind, saved again later
    saveTaken(db_, taken_);
    takenSaved_ = taken_.changes();
  });
}

// 0x36: the changes of the 61 cells around the position as 0x19 (and every 2.5 s with the coordinates).
// Own (A265): the position near the asker's report, at most one answer per RequestMinMs; the keys still taken
void Server::onTerrainCells(Session& sender, const std::vector<uint8_t>& data, int64_t nowMs, int64_t wallSeconds) {
  auto msg = decodeTerrainCellsRequest(data);
  if (!msg) return reject(sender, static_cast<int>(RejectReason::BadMessage), "malformed terrain request");
  int cx = 0, cz = 0;
  const float wx = float(msg->pos[0]) >= float(kWorldSize / 2) ? float(msg->pos[0] - kWorldSize) : float(msg->pos[0]);
  const float wz = float(msg->pos[2]) >= float(kWorldSize / 2) ? float(msg->pos[2] - kWorldSize) : float(msg->pos[2]);
  if (cfg_.combat() || !sender.hasState || sumDistance(msg->pos, sender.state.pos) > terrainRules_.requestReach ||
      nowMs - sender.terrainAskMs < terrainRules_.requestMinMs || !game_.cellOf(wx, wz, cx, cz)) {
    ++refusedTerrain_;
    return;
  }
  sender.terrainAskMs = nowMs;
  const int cellRadius = terrainRules_.cellRadius;
  TerrainCells out;
  out.area = true;
  out.cx = cx;
  out.cz = cz;
  out.radius = uint8_t(cellRadius);
  for (long long cellKey : taken_.keys([&](long long key) {
         int kx = 0, kz = 0;
         return game_.cellOfKey(key, kx, kz) && std::abs(kx - cx) + std::abs(kz - cz) <= cellRadius;
       })) {
    int id = -1;
    float spawnPos[3];
    if (game_.spawn(cellKey, id, spawnPos) && taken_.taken(cellKey, wallSeconds, restoreSeconds(id)))
      out.keys.push_back(cellKey);
  }
  t_.send(sender.conn, encode(out), Delivery::Reliable);
  sendDepositsNear(sender, msg->pos);  // the deposits around (0x19 carries the +1 cell objects)
}

// 0x81 / 0x8A / 0xB0 are passed on to all by the original. Own (A265): the sender has the device in the server's
// inventory (BURST_EMITTER with shots / SONIC_RESONATOR / ANTI_ARTIFACT_WEAPON, installed), one per EffectMinMs; the
// value comes from the server (FUN_005592e0 chance, FUN_00558fb0 R, FUN_00559ee0 range with the device's damage);
// the anti-artefact weapon destroys the installed artefacts of the SARACs within the range in the server's
// inventories too (FUN_004a9160 -> FUN_00418be0 at each, the sender's own at FUN_00559f30)
void Server::onWeaponEffect(Session& sender, const std::vector<uint8_t>& data, int64_t nowMs) {
  auto msg = decodeWeaponEffect(data);
  if (!msg) return reject(sender, static_cast<int>(RejectReason::BadMessage), "malformed weapon effect");
  static const char* kKey[3] = {"BURST_EMITTER", "SONIC_RESONATOR", "ANTI_ARTIFACT_WEAPON"};
  const Catalog& cat = game_.catalog();
  auto it = std::find_if(sender.items.begin(), sender.items.end(), [&](const inv::Item& item) {
    const CatalogItem* catalogItem = cat.find(item.id);
    return catalogItem && catalogItem->keyword == kKey[msg->kind] && item.state == 2 &&
           (msg->kind != 0 || item.fill != 0);
  });
  if (cfg_.combat() || !sender.hasState || msg->station != sender.station || it == sender.items.end() ||
      nowMs - sender.effectMs[msg->kind] < terrainRules_.effectMinMs) {
    ++refusedTerrain_;
    return;
  }
  const CatalogItem* catalogItem = cat.find(it->id);
  const int dmax = catalogItem && catalogItem->numbers.size() > 1 ? catalogItem->numbers[1] * 10000 : 0;
  const int damagePercent = dmax > 0 ? int(int64_t{it->damage} * 100 / dmax) : 0;
  int value = 0;
  if (msg->kind == 0) {  // FUN_00559400
    const double eff = damagePercent >= 80  ? 0.0
                       : damagePercent > 75 ? 0.4
                       : damagePercent > 50 ? 0.6
                       : damagePercent < 26 ? 1.0
                                            : 0.8;
    value = int(eff * 100.0);
  } else if (msg->kind == 1) {
    value = int(sarac::weapons::accuracy(damagePercent, true) * 7500);
  } else {
    value = damagePercent > 50 ? (125 - damagePercent) * 200 : 15000;  // FUN_00559ee0
  }
  if (value <= 0) {
    ++refusedTerrain_;
    return;
  }
  sender.effectMs[msg->kind] = nowMs;
  WeaponEffect out{msg->kind, sender.station, uint16_t(std::clamp(value, 0, 65535))};
  if (msg->kind == 2) {
    auto strip = [&](Session& holder) {
      const size_t countBefore = holder.items.size();
      std::erase_if(holder.items, [&](const inv::Item& item) {
        const CatalogItem* itemType = cat.find(item.id);
        return itemType && itemType->artifact != CatalogItem::Artifact::None && item.state == 2;
      });
      if (holder.items.size() != countBefore) saveCargo(holder);
    };
    strip(sender);
    for (auto& [cn, other] : sessions_)
      if (&other != &sender && other.loggedIn && other.hasState && !other.destroyed) {
        const int64_t dx = wrapDelta(sender.state.pos[0], other.state.pos[0]),
                      dz = wrapDelta(sender.state.pos[2], other.state.pos[2]);
        const int64_t dy = int64_t{other.state.pos[1]} - sender.state.pos[1];
        if (dx * dx + dy * dy + dz * dz < int64_t{value} * value) strip(other);
      }
  }
  const auto encoded = encode(out);
  for (auto& [cn, other] : sessions_)
    if (other.loggedIn && &other != &sender) t_.send(cn, encoded, Delivery::Reliable);
}

// 0x21: passed on to all (FUN_004a4950 opens the gate). Own (A265): an existing gate, the sender near it, one report
// per DockMinMs
void Server::onDockFlight(Session& sender, const std::vector<uint8_t>& data, int64_t nowMs) {
  auto msg = decodeDockFlight(data);
  if (!msg) return reject(sender, static_cast<int>(RejectReason::BadMessage), "malformed dock flight");
  float gatePos[3];
  if (!sender.hasState || msg->station != sender.station || !game_.gateCentre(msg->inst, msg->gate, gatePos) ||
      nowMs - sender.dockFlightMs < terrainRules_.dockMinMs) {
    ++refusedTerrain_;
    return;
  }
  const int32_t gp[3] = {wrapWorld(gatePos[0]), int32_t(gatePos[1]), wrapWorld(gatePos[2])};
  if (sumDistance(gp, sender.state.pos) > terrainRules_.dockReach) {
    ++refusedTerrain_;
    return;
  }
  sender.dockFlightMs = nowMs;
  const auto encoded = encode(*msg);
  for (auto& [cn, other] : sessions_)
    if (other.loggedIn && &other != &sender) t_.send(cn, encoded, Delivery::Reliable);
}

// 0x3D (A266): every other SARAC (not destroyed) inside the city's area, 35 per
// 0x3E, then 0x3F with the count. Own: a known city, the asker at that city (nearCityAt), one answer per
// CitySaracsMinMs; the area with the docking-gate margin of nearCityAt (the gates lie at its edge)
void Server::onCitySaracs(Session& sender, const std::vector<uint8_t>& data, int64_t nowMs) {
  auto msg = decodeCitySaracsRequest(data);
  if (!msg) return reject(sender, static_cast<int>(RejectReason::BadMessage), "malformed city request");
  sender.exitSel = 0;  // a new exit: the earlier choice is void
  int ax = 0, az = 0, aw = 0, ad = 0;
  if (cfg_.combat() || !game_.cityArea(msg->city, ax, az, aw, ad) || !nearCity(sender, msg->city) ||
      nowMs - sender.citySaracsMs < terrainRules_.citySaracsMinMs) {
    ++refusedTerrain_;
    return;
  }
  sender.citySaracsMs = nowMs;
  CitySaracs part;
  part.city = msg->city;
  uint16_t total = 0;
  for (const auto& [conn, other] : sessions_) {
    // the original server: only stations whose current city is 0 (at sea; A276)
    if (&other == &sender || !other.loggedIn || !other.hasState || other.destroyed || other.inCity ||
        !nearCityAt(other.state.pos, msg->city))
      continue;
    part.pos.push_back({other.state.pos[0], other.state.pos[1], other.state.pos[2]});
    ++total;
    if (part.pos.size() == kMaxCitySaracs) {
      t_.send(sender.conn, encode(part), Delivery::Reliable);
      part.pos.clear();
    }
  }
  part.last = true;
  part.total = total;
  // **own addition** A307: the server draws the gate with the client's rule (World::exitGateChoices) and checks the exit there
  std::vector<Vec3> others;
  for (const auto& [conn, other] : sessions_)
    if (&other != &sender && other.loggedIn && other.hasState && !other.destroyed && !other.inCity &&
        nearCityAt(other.state.pos, msg->city))
      others.push_back(worldOfNet(other.state.pos));
  const auto gates = game_.exitGates(sender.player.saracType, msg->city, others);
  sender.exitSel = 0;
  if (!gates.empty()) {
    exitDraw_ = exitDraw_ * 0x343FDu + 0x269EC3u;  // MsRand step (game/debris.h)
    const GameData::ExitGate& gate = gates[(exitDraw_ >> 16) % gates.size()];
    sender.exitSel = msg->city;
    sender.exitInst = gate.inst;
    sender.exitGate = gate.gate;
    sender.exitAt[0] = wrapWorld(gate.at.x);
    sender.exitAt[1] = int32_t(std::lround(gate.at.y));
    sender.exitAt[2] = wrapWorld(gate.at.z);
    part.inst = uint16_t(gate.inst);
    part.gate = uint8_t(gate.gate);
  }
  t_.send(sender.conn, encode(part), Delivery::Reliable);
}

// 0xAE: the original server passes it on to all (FUN_004a9040 makes the copy). Own (A267): the shooter is at sea, the
// torpedo starts at its SARAC, an installed launcher of the type with the guidance upgrade 4 is in the server's
// inventory and fired at most once per LauncherReloadMs, the target is another SARAC at sea within LauncherLockReach;
// the shot goes to the stations within sight of the shooter
void Server::onLauncherShot(Session& sender, const std::vector<uint8_t>& data, int64_t nowMs) {
  auto msg = decodeLauncherShot(data);
  if (!msg) return reject(sender, static_cast<int>(RejectReason::BadMessage), "malformed launcher shot");
  const Catalog& cat = game_.catalog();
  int guided = 0;
  for (const inv::Item& item : sender.items) {
    const CatalogItem* catalogItem = cat.find(item.id);
    if (!catalogItem || !catalogItem->launcher || item.state != 2 || !(item.upgrades >> 4 & 1)) continue;
    const WeaponType type = catalogItem->keyword.rfind("HEAVY_", 0) == 0    ? WeaponType::HeavyTorpedo
                            : catalogItem->keyword.rfind("HARPOON", 0) == 0 ? WeaponType::Harpoon
                                                                            : WeaponType::LightTorpedo;
    if (type == msg->type) ++guided;
  }
  std::erase_if(sender.launcherShots, [&](int64_t shotMs) { return nowMs - shotMs >= terrainRules_.launcherReloadMs; });
  const Session* target = station(msg->target);
  const auto dist = [](const int32_t* from, const int32_t* to) {
    return std::abs(wrapDelta(from[0], to[0])) + std::abs(int64_t{to[1]} - from[1]) +
           std::abs(wrapDelta(from[2], to[2]));
  };
  const bool launcherType = msg->type == WeaponType::LightTorpedo || msg->type == WeaponType::HeavyTorpedo ||
                            msg->type == WeaponType::Harpoon;
  if (!sender.hasState || sender.destroyed || !launcherType || guided == 0 ||
      int(sender.launcherShots.size()) >= guided ||
      dist(msg->pos.data(), sender.state.pos) > terrainRules_.launcherShotReach || !target || target == &sender ||
      !target->hasState || target->destroyed ||
      dist(target->state.pos, sender.state.pos) > terrainRules_.launcherLockReach) {
    ++refusedLauncherShots_;
    return;
  }
  sender.launcherShots.push_back(nowMs);
  sender.lastShotMs = nowMs;
  msg->station = sender.station;
  const auto out = encode(*msg);
  for (ConnId conn : stations_) {
    if (!conn || conn == sender.conn) continue;
    auto it = sessions_.find(conn);
    if (it != sessions_.end() && it->second.loggedIn && it->second.hasState &&
        sumDistance(sender.state.pos, it->second.state.pos) <= kSightRange)
      t_.send(conn, out, Delivery::Reliable);
  }
}

}  // namespace sarac::server
