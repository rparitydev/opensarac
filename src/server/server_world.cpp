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
  const Animals* a = game_.animals();
  if (!a || id < 0 || size_t(id) >= a->animals().size()) return false;
  const Animal& an = a->animals()[size_t(id)];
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
void Server::onAnimalAttack(Session& s, const std::vector<uint8_t>& data, int64_t nowMs) {
  auto m = decodeAnimalAttack(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed animal attack");
  s.animalMs = nowMs;  // an animal stops a SARAC too (no crash verdict for a while)
  const int64_t forget = int64_t{animalRules_.forgetSeconds} * 1000;
  const Animals* a = game_.animals();
  const bool ok = !cfg_.combat() && a && s.hasState && m->station == s.station && animals_.valid(m->animal) &&
                  animalNear(s.state.pos, m->animal) &&
                  a->types()[size_t(a->animals()[m->animal].type)].attack;
  AnimalAttack out = *m;
  out.time = nowMs;
  switch (m->kind) {
    case 0: {
      // A283: the reported start of the chase near the asker (the server follows it from there)
      const bool start = ok && chaseStartOk(s, m->animal, m->pos);
      if (start && animals_.request(m->animal, s.station, nowMs, forget)) {
        out.kind = 1;
        out.pos[0] = out.pos[1] = out.pos[2] = 0;
        out.dir[0] = out.dir[1] = out.dir[2] = 0;
        startChase(s, m->animal, m->pos, m->dir, nowMs);
        sendToAll(encode(out));  // the asker included (the original server)
      } else {
        if (!start) ++refusedAnimals_;
        out.kind = 2;
        t_.send(s.conn, encode(out), Delivery::Reliable);
      }
      break;
    }
    case 3: {
      // A283: the end of an attack on the sender. With the collision (reason 1) the server deals the damage;
      // without, only with a reason the server sees (FUN_00403cd0 case 1: time, return distance, refinery / outpost
      // near, capsule; the animal's damage: an own shot during the attack) - else it follows the chase on (a contact
      // then is a forced hit) and the others hear the end when it ends
      auto it = std::find_if(chases_.begin(), chases_.end(), [&](const AnimalChase& c) {
        return c.animal == m->animal && c.station == s.station;
      });
      if (!ok || animals_.at(m->animal).station != s.station) {
        ++refusedAnimals_;
        break;
      }
      if (it != chases_.end()) {
        if (m->reason == 1) chaseHit(*it, s, false, nowMs);
        else if (it->contactMs >= 0) chaseHit(*it, s, true, nowMs);
        else if (!chaseEndOk(*it, s, nowMs)) {
          ++refusedAnimalEnds_;
          break;
        }
        chases_.erase(it);
      }
      animals_.done(m->animal, s.station);
      out.pos[0] = out.pos[1] = out.pos[2] = 0;
      out.dir[0] = out.dir[1] = out.dir[2] = 0;
      out.reason = 0;
      sendToAll(encode(out));
      break;
    }
    case 4:
      if (!ok || m->time > nowMs || nowMs - m->time > int64_t{animalRules_.secondaryWindowSeconds} * 1000 ||
          !animals_.secondary(m->animal, s.station, nowMs)) {
        ++refusedAnimals_;
        break;
      }
      out.time = m->time;  // the attack start for FUN_00404740
      // A283: a resumed attack is followed again (from the reported pose, near the asker)
      if (std::none_of(chases_.begin(), chases_.end(), [&](const AnimalChase& c) { return c.animal == m->animal; }) &&
          chaseStartOk(s, m->animal, m->pos))
        startChase(s, m->animal, m->pos, m->dir, nowMs);
      out.pos[0] = out.pos[1] = out.pos[2] = 0;
      out.dir[0] = out.dir[1] = out.dir[2] = 0;
      sendToAll(encode(out));
      break;
    case 5: {
      // A283: the attacked client's chase started (after the grant, the animal went on along its path):
      // the referee restarts from that pose and time - once, near the asked pose, not before the grant
      auto it = std::find_if(chases_.begin(), chases_.end(), [&](const AnimalChase& c) {
        return c.animal == m->animal && c.station == s.station;
      });
      const bool fine = ok && it != chases_.end() && !it->started && m->time >= it->startMs && m->time <= nowMs &&
                        std::abs(double(wrapDelta(it->ref[0], m->pos[0]))) + std::abs(double(m->pos[1] - it->askY)) +
                                std::abs(double(wrapDelta(it->ref[2], m->pos[2]))) <=
                            double(animalRules_.chaseStartSlackCm);
      if (!fine) {
        ++refusedAnimals_;
        break;
      }
      const int p[3] = {wrapDelta(it->ref[0], m->pos[0]), m->pos[1], wrapDelta(it->ref[2], m->pos[2])};
      int d[3] = {m->dir[0], m->dir[1], m->dir[2]};
      if (fx::length3(d[0], d[1], d[2]) < 256) d[0] = 0, d[1] = 0, d[2] = 1024;
      for (int k = 0; k < 3; ++k) {
        it->an.pos[k] = it->an.fp[k] = it->an.ret[k] = p[k];
        it->an.dir[k] = d[k];
        it->an.fp[3 + k] = d[k];
      }
      it->simMs = m->time;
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
bool Server::chaseStartOk(const Session& s, int animal, const int32_t pos[3]) const {
  const Animals* a = game_.animals();
  if (!a || !s.hasState || !animals_.valid(animal)) return false;
  const AnimalType& ty = a->types()[size_t(a->animals()[size_t(animal)].type)];
  const double dx = wrapDelta(s.state.pos[0], pos[0]), dy = double(pos[1]) - s.state.pos[1],
               dz = wrapDelta(s.state.pos[2], pos[2]);
  return std::sqrt(dx * dx + dy * dy + dz * dz) < double(ty.attackDistance + animalRules_.chaseStartSlackCm) &&
         animalNear(pos, animal);
}

void Server::startChase(const Session& s, int animal, const int32_t pos[3], const int16_t dir[3], int64_t nowMs) {
  const Animals* a = game_.animals();
  if (!a) return;
  std::erase_if(chases_, [&](const AnimalChase& c) { return c.animal == animal; });
  AnimalChase c;
  c.animal = animal;
  c.station = s.station;
  c.an = a->animals()[size_t(animal)];
  c.ref[0] = pos[0];
  c.ref[2] = pos[2];
  c.askY = pos[1];
  int d[3] = {dir[0], dir[1], dir[2]};
  if (fx::length3(d[0], d[1], d[2]) < 256) d[0] = 0, d[1] = 0, d[2] = 1024;  // no usable direction
  const int p[3] = {0, pos[1], 0};
  for (int k = 0; k < 3; ++k) {
    c.an.pos[k] = p[k];
    c.an.dir[k] = d[k];
    c.an.fp[k] = p[k];
    c.an.fp[3 + k] = d[k];
    c.an.ret[k] = p[k];
  }
  c.an.state = 1;
  c.an.target = 0;
  c.startMs = c.simMs = nowMs;
  chases_.push_back(c);
}

bool Server::chaseContact(const AnimalChase& c, const Session& v, int* face) const {
  const ShipInfo* si = mines_.ship(v.state.shipType);
  const ObModel* ob = game_.animalOb(c.an.type);
  if (!si || !v.hasState || !ob) return false;
  return chaseInAnimal(v.state, *si, c.ref, c.simMs, c.an.pos, c.an.dir, *ob, animalRules_.contactMarginCm, face);
}

void Server::chaseHit(AnimalChase& c, Session& v, bool forced, int64_t nowMs) {
  const Animals* a = game_.animals();
  if (!a) return;
  const AnimalType& ty = a->types()[size_t(c.an.type)];
  int face = 0;
  chaseContact(c, v, &face);  // the face where the followed animal is (none known: 0, FUN_00520650 inside)
  if (ty.damagePts > 0)
    deliverHits(v, 0, {{0xC, 0, uint8_t(std::clamp(face, 0, 31)), uint8_t(std::clamp(ty.damagePts, 0, 255))}}, nowMs);
  ++animalHits_;
  if (forced) ++forcedAnimalHits_;
}

bool Server::chaseEndOk(const AnimalChase& c, const Session& s, int64_t nowMs) const {
  // FUN_00403cd0 case 1 for the own player: capsule / destroyed, the animal's damage (an own shot during the attack),
  // refinery (20000) / outpost (25000) near, 150000 ms, 20000 cm from the return point - with the report slack
  const int slack = animalRules_.chaseStartSlackCm;
  if (!s.hasState || s.destroyed || (s.state.flags & SubState::Capsule) || s.lastShotMs >= c.startMs) return true;
  if (nowMs - c.startMs + animalRules_.contactGraceMs >= animalRules_.attackMaxMs) return true;
  if (fx::length3(c.an.pos[0] - c.an.ret[0], c.an.pos[1] - c.an.ret[1], c.an.pos[2] - c.an.ret[2]) + slack >=
      animalRules_.attackReturnCm)
    return true;
  auto near2 = [&](int x, int z, int r) {
    return fx::length2(wrapDelta(net::wrapWorld(float(x)), s.state.pos[0]),
                       wrapDelta(net::wrapWorld(float(z)), s.state.pos[2])) < r + slack;
  };
  for (const Refinery& r : game_.refineries().refineries)
    if (near2(r.x, r.z, 20000)) return true;
  for (const Outpost& o : game_.outposts())
    if (near2(o.x, o.z, 25000)) return true;
  return false;
}

void Server::animalTick(int64_t nowMs) {
  if (chases_.empty()) return;
  const Animals* a = game_.animals();
  const auto ground = [this](float x, float z) { return game_.groundHeight(x, z); };
  for (size_t i = 0; i < chases_.size();) {
    AnimalChase& c = chases_[i];
    Session* v = sessionOf(c.station);
    bool drop = !a || !v || !v->hasState || v->destroyed || v->inCity ||
                animals_.at(c.animal).station != c.station || animals_.at(c.animal).killed;
    // the shared chase in 20-ms ticks up to now (at most 2 s per server tick)
    for (int n = 0; !drop && c.simMs + 20 <= nowMs && n < 100; ++n) {
      c.simMs += 20;
      int T[3];
      chaseTarget(v->state, c.ref, c.simMs, T);
      const auto g = [&](float x, float z) { return ground(float(net::wrapWorld(float(c.ref[0]) + x)), float(net::wrapWorld(float(c.ref[2]) + z))); };
      chase::step(c.an, T, g);
      if (c.contactMs < 0 && chaseContact(c, *v, nullptr)) c.contactMs = c.simMs;
    }
    if (!drop && c.contactMs >= 0 && nowMs - c.contactMs > animalRules_.contactGraceMs) {
      // the client kept the collision quiet: the server's hit, the attack ends for all (0x14 of the station)
      chaseHit(c, *v, true, nowMs);
      animals_.done(c.animal, c.station);
      AnimalAttack out{3, uint16_t(c.animal), c.station, nowMs};
      sendToAll(encode(out));
      drop = true;
    }
    // the original's own end of the attack (time, return distance): the client's 0x14 follows; the chase is over
    if (!drop && (nowMs - c.startMs > animalRules_.attackMaxMs + animalRules_.contactGraceMs ||
                  fx::length3(c.an.pos[0] - c.an.ret[0], c.an.pos[1] - c.an.ret[1], c.an.pos[2] - c.an.ret[2]) >=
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
void Server::onAnimalKilled(Session& s, const std::vector<uint8_t>& data, int64_t nowMs) {
  auto m = decodeAnimalKilled(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed animal kill");
  const int64_t forget = int64_t{animalRules_.forgetSeconds} * 1000;
  const Animals* a = game_.animals();
  if (cfg_.combat() || !a || !s.hasState || m->station != s.station || !animals_.valid(m->animal) ||
      !animalNear(s.state.pos, m->animal) || !animalNear(m->pos, m->animal) ||
      nowMs - s.lastShotMs > int64_t{animalRules_.killAfterShotSeconds} * 1000) {
    ++refusedAnimals_;
    return;
  }
  const AnimalType& ty = a->types()[size_t(a->animals()[m->animal].type)];
  if (ty.group) {  // A268: a school caught in the own net (0x2C reported before, NetHoldSeconds)
    auto it = s.netted.find(m->animal);
    if (it == s.netted.end() || nowMs - it->second > int64_t{animalRules_.netHoldSeconds} * 1000 ||
        !animals_.kill(m->animal, nowMs, forget)) {
      ++refusedAnimals_;
      return;
    }
    s.netted.erase(it);
    // FUN_004105f0: count x TrupIndex into the cargo - granted by the server (goods with kCaughtGoodsFill)
    if (const CatalogItem* it2 = game_.catalog().find(ty.trupIndex)) {
      const bool goods = it2->refill == Refill::Goods;
      for (int k = 0; k < a->animals()[m->animal].count; ++k)
        grant(s, {0, it2->id, 0, goods ? cargo::kCaughtGoodsFill : -1, -1, 0, 0, 0});
    }
    AnimalKilled out = *m;
    out.time = nowMs;
    sendToAll(encode(out));
    saveAnimalBoard(nowMs);
    return;
  }
  if (ty.maxDamageLevel <= 0 || !animals_.kill(m->animal, nowMs, forget)) {
    ++refusedAnimals_;
    return;
  }
  // A271: every client drops the meat itself (not shredded: FUN_005491d0 -> FUN_00543750, count
  // range(place[2], place[3]) from a cell seed) - the server keeps the upper bound near the reported place
  if (!m->shredded && ty.trupIndex > 0)
    if (const CatalogItem* meat = game_.catalog().find(ty.trupIndex)) {
      Deposits::Pool p;
      p.kind = 1;
      p.item = meat->id;
      p.count = std::max(meat->place[2], meat->place[3]);
      std::copy(m->pos, m->pos + 3, p.pos.begin());
      p.atS = lastWallS_;
      deposits_.addPool(p);
    }
  AnimalKilled out = *m;
  out.time = nowMs;
  sendToAll(encode(out));  // no points: the original server ends at 0x1E (AnimalKill 0x1F counts 0 online)
  saveAnimalBoard(nowMs);
}

// 0x35 / 0x2C / 0xBB: passed on to all by the original. Own (A264): the sender's station, near the animal, alive; 0x2C
// only for a school, 0xBB only for a simple animal (no attacker, no school); a bleed point of the model (A322); the
// time is the server's
void Server::onAnimalEvent(Session& s, const std::vector<uint8_t>& data, int64_t nowMs) {
  auto m = decodeAnimalEvent(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed animal event");
  const Animals* a = game_.animals();
  const int64_t forget = int64_t{animalRules_.forgetSeconds} * 1000;
  if (cfg_.combat() || !a || !s.hasState || m->station != s.station || !animals_.valid(m->animal) ||
      !animalNear(s.state.pos, m->animal) || animals_.dead(m->animal, nowMs, forget)) {
    ++refusedAnimals_;
    return;
  }
  const AnimalType& ty = a->types()[size_t(a->animals()[m->animal].type)];
  if ((m->kind == 1 && !ty.group) || (m->kind == 2 && (ty.group || ty.attack))) {
    ++refusedAnimals_;
    return;
  }
  if (m->kind == 0) {  // A322: the bleed point must be one of the animal model's points
    const ObModel* ob = game_.animalOb(a->animals()[m->animal].type);
    if (!ob || !bleedPointValid(m->value, ob->points.size())) {
      ++refusedAnimals_;
      return;
    }
  }
  if (m->kind == 1) {  // A268: only with the own net out (stepInfo 0x0F), once per school
    const bool net = std::any_of(s.state.weapons.begin(), s.state.weapons.end(),
                                 [](const auto& w) { return w.type == 0x0F; });
    if (!net || s.netted.count(m->animal)) {
      ++refusedAnimals_;
      return;
    }
    std::erase_if(s.netted, [&](const auto& e) { return nowMs - e.second > int64_t{animalRules_.netHoldSeconds} * 1000; });
    for (auto& [c, o] : sessions_)  // one net per school
      if (&o != &s && o.netted.count(m->animal)) {
        ++refusedAnimals_;
        return;
      }
    s.netted[m->animal] = nowMs;
  }
  AnimalEvent out = *m;
  out.time = nowMs;
  sendToAll(encode(out));
}

// 0x37: 0x38 with the server time and per animal first..first+29 the seconds since its
// kill (0 = alive); entries older than 255 s are reset
void Server::onAnimalSquare(Session& s, const std::vector<uint8_t>& data, int64_t nowMs) {
  auto m = decodeAnimalSquare(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed animal square");
  if (cfg_.combat() || !animals_.valid(m->first)) {
    ++refusedAnimals_;
    return;
  }
  AnimalSquareInfo out;
  out.first = m->first;
  out.time = nowMs;
  const auto v = animals_.ages(m->first, kAnimalsPerSquare, nowMs, int64_t{animalRules_.forgetSeconds} * 1000);
  std::copy(v.begin(), v.end(), out.ages.begin());
  t_.send(s.conn, encode(out), Delivery::Reliable);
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
void Server::onTerrainCells(Session& s, const std::vector<uint8_t>& data, int64_t nowMs, int64_t wallSeconds) {
  auto m = decodeTerrainCellsRequest(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed terrain request");
  int cx = 0, cz = 0;
  const float wx = float(m->pos[0]) >= float(kWorldSize / 2) ? float(m->pos[0] - kWorldSize) : float(m->pos[0]);
  const float wz = float(m->pos[2]) >= float(kWorldSize / 2) ? float(m->pos[2] - kWorldSize) : float(m->pos[2]);
  if (cfg_.combat() || !s.hasState || sumDistance(m->pos, s.state.pos) > terrainRules_.requestReach ||
      nowMs - s.terrainAskMs < terrainRules_.requestMinMs || !game_.cellOf(wx, wz, cx, cz)) {
    ++refusedTerrain_;
    return;
  }
  s.terrainAskMs = nowMs;
  const int R = terrainRules_.cellRadius;
  TerrainCells out;
  out.area = true;
  out.cx = cx;
  out.cz = cz;
  out.radius = uint8_t(R);
  for (long long k : taken_.keys([&](long long key) {
         int kx = 0, kz = 0;
         return game_.cellOfKey(key, kx, kz) && std::abs(kx - cx) + std::abs(kz - cz) <= R;
       })) {
    int id = -1;
    float p[3];
    if (game_.spawn(k, id, p) && taken_.taken(k, wallSeconds, restoreSeconds(id))) out.keys.push_back(k);
  }
  t_.send(s.conn, encode(out), Delivery::Reliable);
  sendDepositsNear(s, m->pos);  // the deposits around (0x19 carries the +1 cell objects)
}

// 0x81 / 0x8A / 0xB0 are passed on to all by the original. Own (A265): the sender has the device in the server's
// inventory (BURST_EMITTER with shots / SONIC_RESONATOR / ANTI_ARTIFACT_WEAPON, installed), one per EffectMinMs; the
// value comes from the server (FUN_005592e0 chance, FUN_00558fb0 R, FUN_00559ee0 range with the device's damage);
// the anti-artefact weapon destroys the installed artefacts of the SARACs within the range in the server's
// inventories too (FUN_004a9160 -> FUN_00418be0 at each, the sender's own at FUN_00559f30)
void Server::onWeaponEffect(Session& s, const std::vector<uint8_t>& data, int64_t nowMs) {
  auto m = decodeWeaponEffect(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed weapon effect");
  static const char* kKey[3] = {"BURST_EMITTER", "SONIC_RESONATOR", "ANTI_ARTIFACT_WEAPON"};
  const Catalog& cat = game_.catalog();
  auto it = std::find_if(s.items.begin(), s.items.end(), [&](const inv::Item& e) {
    const CatalogItem* c = cat.find(e.id);
    return c && c->keyword == kKey[m->kind] && e.state == 2 && (m->kind != 0 || e.fill != 0);
  });
  if (cfg_.combat() || !s.hasState || m->station != s.station || it == s.items.end() ||
      nowMs - s.effectMs[m->kind] < terrainRules_.effectMinMs) {
    ++refusedTerrain_;
    return;
  }
  const CatalogItem* c = cat.find(it->id);
  const int dmax = c && c->numbers.size() > 1 ? c->numbers[1] * 10000 : 0;
  const int d = dmax > 0 ? int(int64_t{it->damage} * 100 / dmax) : 0;
  int value = 0;
  if (m->kind == 0) {  // FUN_00559400
    const double eff = d >= 80 ? 0.0 : d > 75 ? 0.4 : d > 50 ? 0.6 : d < 26 ? 1.0 : 0.8;
    value = int(eff * 100.0);
  } else if (m->kind == 1) {
    value = int(sarac::weapons::accuracy(d, true) * 7500);
  } else {
    value = d > 50 ? (125 - d) * 200 : 15000;  // FUN_00559ee0
  }
  if (value <= 0) {
    ++refusedTerrain_;
    return;
  }
  s.effectMs[m->kind] = nowMs;
  WeaponEffect out{m->kind, s.station, uint16_t(std::clamp(value, 0, 65535))};
  if (m->kind == 2) {
    auto strip = [&](Session& v) {
      const size_t n = v.items.size();
      std::erase_if(v.items, [&](const inv::Item& e) {
        const CatalogItem* a = cat.find(e.id);
        return a && a->artifact != CatalogItem::Artifact::None && e.state == 2;
      });
      if (v.items.size() != n) saveCargo(v);
    };
    strip(s);
    for (auto& [cn, o] : sessions_)
      if (&o != &s && o.loggedIn && o.hasState && !o.destroyed) {
        const int64_t dx = wrapDelta(s.state.pos[0], o.state.pos[0]), dz = wrapDelta(s.state.pos[2], o.state.pos[2]);
        const int64_t dy = int64_t{o.state.pos[1]} - s.state.pos[1];
        if (dx * dx + dy * dy + dz * dz < int64_t{value} * value) strip(o);
      }
  }
  const auto msg = encode(out);
  for (auto& [cn, o] : sessions_)
    if (o.loggedIn && &o != &s) t_.send(cn, msg, Delivery::Reliable);
}

// 0x21: passed on to all (FUN_004a4950 opens the gate). Own (A265): an existing gate, the sender near it, one report
// per DockMinMs
void Server::onDockFlight(Session& s, const std::vector<uint8_t>& data, int64_t nowMs) {
  auto m = decodeDockFlight(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed dock flight");
  float g[3];
  if (!s.hasState || m->station != s.station || !game_.gateCentre(m->inst, m->gate, g) ||
      nowMs - s.dockFlightMs < terrainRules_.dockMinMs) {
    ++refusedTerrain_;
    return;
  }
  const int32_t gp[3] = {wrapWorld(g[0]), int32_t(g[1]), wrapWorld(g[2])};
  if (sumDistance(gp, s.state.pos) > terrainRules_.dockReach) {
    ++refusedTerrain_;
    return;
  }
  s.dockFlightMs = nowMs;
  const auto msg = encode(*m);
  for (auto& [cn, o] : sessions_)
    if (o.loggedIn && &o != &s) t_.send(cn, msg, Delivery::Reliable);
}



// 0x3D (A266): every other SARAC (not destroyed) inside the city's area, 35 per
// 0x3E, then 0x3F with the count. Own: a known city, the asker at that city (nearCityAt), one answer per
// CitySaracsMinMs; the area with the docking-gate margin of nearCityAt (the gates lie at its edge)
void Server::onCitySaracs(Session& s, const std::vector<uint8_t>& data, int64_t nowMs) {
  auto m = decodeCitySaracsRequest(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed city request");
  s.exitSel = 0;  // a new exit: the earlier choice is void
  int ax = 0, az = 0, aw = 0, ad = 0;
  if (cfg_.combat() || !game_.cityArea(m->city, ax, az, aw, ad) || !nearCity(s, m->city) ||
      nowMs - s.citySaracsMs < terrainRules_.citySaracsMinMs) {
    ++refusedTerrain_;
    return;
  }
  s.citySaracsMs = nowMs;
  CitySaracs part;
  part.city = m->city;
  uint16_t total = 0;
  for (const auto& [c, o] : sessions_) {
    // the original server: only stations whose current city is 0 (at sea; A276)
    if (&o == &s || !o.loggedIn || !o.hasState || o.destroyed || o.inCity || !nearCityAt(o.state.pos, m->city)) continue;
    part.pos.push_back({o.state.pos[0], o.state.pos[1], o.state.pos[2]});
    ++total;
    if (part.pos.size() == kMaxCitySaracs) {
      t_.send(s.conn, encode(part), Delivery::Reliable);
      part.pos.clear();
    }
  }
  part.last = true;
  part.total = total;
  // **own addition** A307: the server draws the gate with the client's rule (World::exitGateChoices) and checks the exit there
  std::vector<Vec3> others;
  for (const auto& [c, o] : sessions_)
    if (&o != &s && o.loggedIn && o.hasState && !o.destroyed && !o.inCity && nearCityAt(o.state.pos, m->city))
      others.push_back(worldOfNet(o.state.pos));
  const auto gates = game_.exitGates(s.player.saracType, m->city, others);
  s.exitSel = 0;
  if (!gates.empty()) {
    exitDraw_ = exitDraw_ * 0x343FDu + 0x269EC3u;  // MsRand step (game/debris.h)
    const GameData::ExitGate& g = gates[(exitDraw_ >> 16) % gates.size()];
    s.exitSel = m->city;
    s.exitInst = g.inst;
    s.exitGate = g.gate;
    s.exitAt[0] = wrapWorld(g.at.x);
    s.exitAt[1] = int32_t(std::lround(g.at.y));
    s.exitAt[2] = wrapWorld(g.at.z);
    part.inst = uint16_t(g.inst);
    part.gate = uint8_t(g.gate);
  }
  t_.send(s.conn, encode(part), Delivery::Reliable);
}


// 0xAE: the original server passes it on to all (FUN_004a9040 makes the copy). Own (A267): the shooter is at sea, the
// torpedo starts at its SARAC, an installed launcher of the type with the guidance upgrade 4 is in the server's
// inventory and fired at most once per LauncherReloadMs, the target is another SARAC at sea within LauncherLockReach;
// the shot goes to the stations within sight of the shooter
void Server::onLauncherShot(Session& s, const std::vector<uint8_t>& data, int64_t nowMs) {
  auto m = decodeLauncherShot(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed launcher shot");
  const Catalog& cat = game_.catalog();
  int guided = 0;
  for (const inv::Item& e : s.items) {
    const CatalogItem* c = cat.find(e.id);
    if (!c || !c->launcher || e.state != 2 || !(e.upgrades >> 4 & 1)) continue;
    const int type = c->keyword.rfind("HEAVY_", 0) == 0 ? 2 : c->keyword.rfind("HARPOON", 0) == 0 ? 3 : 1;
    if (type == m->type) ++guided;
  }
  std::erase_if(s.launcherShots, [&](int64_t t) { return nowMs - t >= terrainRules_.launcherReloadMs; });
  const Session* target = station(m->target);
  const auto dist = [](const int32_t* a, const int32_t* b) {
    return std::abs(wrapDelta(a[0], b[0])) + std::abs(int64_t{b[1]} - a[1]) + std::abs(wrapDelta(a[2], b[2]));
  };
  if (!s.hasState || s.destroyed || m->type < 1 || m->type > 3 || guided == 0 ||
      int(s.launcherShots.size()) >= guided || dist(m->pos.data(), s.state.pos) > terrainRules_.launcherShotReach ||
      !target || target == &s || !target->hasState || target->destroyed ||
      dist(target->state.pos, s.state.pos) > terrainRules_.launcherLockReach) {
    ++refusedLauncherShots_;
    return;
  }
  s.launcherShots.push_back(nowMs);
  s.lastShotMs = nowMs;
  m->station = s.station;
  const auto out = encode(*m);
  for (ConnId c : stations_) {
    if (!c || c == s.conn) continue;
    auto it = sessions_.find(c);
    if (it != sessions_.end() && it->second.loggedIn && it->second.hasState &&
        sumDistance(s.state.pos, it->second.state.pos) <= kSightRange)
      t_.send(c, out, Delivery::Reliable);
  }
}

}  // namespace sarac::server
