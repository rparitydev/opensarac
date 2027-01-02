// World (game/world.h), server events: refineries, animals, terrain, weapon effects and city gates.
#include "game/world.h"
#include "game/world_internal.h"

#include "core/own_texts.h"
#include "game/weapon_rules.h"
#include "game/sensor_rules.h"

#include "core/fixmath.h"

#include "game/weapons.h"
#include "game/animal_chase.h"
#include "game/city_news.h"
#include "game/cargo.h"
#include "game/cheats.h"
#include "game/refineries.h"

#include <algorithm>
#include <limits>
#include <chrono>
#include <unordered_map>
#include <set>
#include <cmath>
#include <map>
#include <tuple>
#include <cctype>
#include "core/textfile.h"
#include <cstdio>
#include <cstring>

#include "core/vfs.h"

namespace sarac {
using namespace world_detail;

void World::applyRefinery(int ri, int state, int city, const std::string& ownerName, const std::vector<NetPlace>& places,
                          long account, bool autoTransport) {
  if (ri < 0 || ri >= int(refineries_.refineries.size())) return;
  Refinery& r = refineries_.refineries[size_t(ri)];
  const int before = r.state;
  // FUN_004a62d0: FUN_00517430(0) free / FUN_005173b0 own / FUN_005172e0 other player / FUN_00517490 city
  r.state = state;
  r.ownerCity = city;
  r.ownerName = state == 2 ? ownerName : std::string();
  const long long now = wallS();
  for (size_t k = 0; k < r.places.size() && k < places.size(); ++k) {  // FUN_00516f10 per unit
    RefineryPlace& p = r.places[k];
    p.level = places[k].level;
    p.damage = places[k].damage;
    p.placedS = p.level ? now - places[k].ageS : 0;
  }
  noteRefineryLevel(ri);
  refreshRefinery(ri);
  for (size_t i = 0; i < towerAwait_.size(); ++i)  // FUN_004a70b0: own tower set -> FUN_0043a880(1, 3000, 301, 239)
    if (towerAwait_[i].first == ri && towerAwait_[i].second < int(r.places.size()) &&
        r.places[size_t(towerAwait_[i].second)].level > 0) {
      msg_.text = catalog_.text(301) + "\n" + catalog_.text(239);
      msg_.nextMs = 3000;
      towerAwait_.erase(towerAwait_.begin() + long(i));
      break;
    }
  if (!player_) return;
  if (state == 1 && before != 1) {  // FUN_0051a110: 10 s message 233 / 234
    msg_.text = catalog_.text(233) + "\n" + catalog_.text(234);
    msg_.nextMs = 10000;
  } else if (before == 1 && state != 1 && state != 3) {  // FUN_005148d0: text 557 (a sale to the city: no loss)
    const std::string sq = mapSquare(float(r.x), float(r.z));
    char buf[256];
    std::snprintf(buf, sizeof buf, catalog_.text(557).c_str(), r.name.c_str(), sq.size() > 0 ? sq[0] : ' ',
                  sq.size() > 1 ? sq[1] - '0' : 0, sq.size() > 2 ? sq[2] - '0' : 0);
    msg_.text = buf;
  }
  if (state == 1 || before == 1) rememberRefinery(ri);
  if (state == 1) {
    player_->refinery(ri).account = account;  // the server's account (0x48 / 0x5E)
    player_->refinery(ri).autoTransport = autoTransport;  // +0x5C (0x7D)
  } else if (before == 1) {  // FUN_005148d0: the lost refinery's account goes to the credits (server: A253)
    Player::RefineryState& rs = player_->refinery(ri);
    player_->credits += int(rs.account);
    rs.account = 0;
  }
}

void World::refineryBoxRefused(int ri, int place, int level) {
  if (ri < 0 || ri >= int(refineries_.refineries.size()) || place < 0 ||
      place >= int(refineries_.refineries[size_t(ri)].places.size()))
    return;
  // the unit is lost for the server; on the client it falls into the sea at its place (FUN_00519e70)
  for (size_t i = 0; i < flights_.units.size(); ++i)
    if (flights_.units[i].refinery == ri && flights_.units[i].place == place) {
      flights_.units.erase(flights_.units.begin() + long(i));
      break;
    }
  const Vec3 at = placePoint(ri, place);
  if (refineries_.refineries[size_t(ri)].places[size_t(place)].torpedo) {  // 0x56 / 0x58: the tower device (A254)
    std::erase_if(flights_.towers, [&](const TowerFlight& f) { return f.refinery == ri && f.place == place; });
    std::erase_if(towerAwait_, [&](const std::pair<int, int>& a) { return a.first == ri && a.second == place; });
    dropDevice("WEAPON_TORPEDO_TOWER", {at.x, at.y + 300.0f, at.z}, {0, 0, 1}, 100.0f, 0.0f, 200, 0);
    return;
  }
  dropDevice("REFINERY_BOX_" + std::to_string(level), {at.x, at.y + 300.0f, at.z}, {0, 0, 1}, 300.0f, 100.0f, 100, 0);
}

void World::refineryAttacked(int r) {
  if (r < 0 || r >= int(refineries_.refineries.size())) return;
  if (refineryLinks_.attackedMs.size() < refineries_.refineries.size()) refineryLinks_.attackedMs.resize(refineries_.refineries.size(), 0);
  refineryLinks_.attackedMs[size_t(r)] = std::max<int64_t>(int64_t(clockMs_), 1);  // +0x160 = now (0 means never)
  radio_.refreshNews();  // Radio_RefreshNews FUN_0041f9f0
}

}  // namespace sarac


namespace sarac {

bool World::animalTargetPos(uint16_t station, int out[3]) const {
  if (station == 0) {
    out[0] = int(sub_.pos.x); out[1] = int(sub_.pos.y); out[2] = int(sub_.pos.z);
    return true;
  }
  for (const RemoteSubs::View& v : remote_)
    if (v.station == station && !v.capsule) {
      out[0] = int(v.pos.x); out[1] = int(v.pos.y); out[2] = int(v.pos.z);
      return true;
    }
  return false;
}

void World::applyAnimalAttack(AnimalAttackKind kind, int animal, uint16_t station, int startAgeMs) {
  if (animal < 0 || animal >= int(animals_.animals().size())) return;
  Animal& an = animals_.animals()[size_t(animal)];
  if (an.dead || !animals_.types()[size_t(an.type)].attack) return;
  const uint32_t t = uint32_t(clockMs_);
  const bool own = station == ownStation_;
  int q[3];
  switch (kind) {
    // FUN_004a4090: own -> vtable +0x48(now, 0, 0); a known foreign SARAC -> +0x48(now, proxy, 0)
    case AnimalAttackKind::Granted:
      if (own) {
        startAttack(animal, t, 0);
        // A283: the start of the chase for the server's referee (the animal went on along its path while
        // the answer was under way)
        if (an.state == 1)
          animalNet_.push_back({AnimalNetKind::ChaseStarted, animal, 0, 0,
                                {float(an.pos[0]), float(an.pos[1]), float(an.pos[2])},
                                {float(an.dir[0]), float(an.dir[1]), float(an.dir[2])}, {}, false});
      }
      else if (animalTargetPos(station, q)) startAttack(animal, t, 0, station);
      break;
    case AnimalAttackKind::Refused:  // FUN_004a4140: own -> vtable +0x50(0, 1): state 0, +0x9E = 1
      if (own) {
        an.state = 0;
        an.noAttack = true;
      }
      break;
    case AnimalAttackKind::Ended:  // FUN_004a4210: a foreign station, the animal attacking -> +0x4C(now, 0)
      if (!own && an.state == 1 && an.target == station) endAttack(an, t);
      // A283: the server ended an attack on the own SARAC (its referee found the collision) - no own 0x14
      if (own && an.state == 1 && an.target == 0) {
        animalEndQuiet_ = true;
        endAttack(an, t);
        animalEndQuiet_ = false;
      }
      break;
    case AnimalAttackKind::Secondary:  // FUN_004a8a20: a foreign station -> +0x48(start, proxy, now)
      if (!own && animalTargetPos(station, q))
        startAttack(animal, t, t - uint32_t(std::clamp(startAgeMs, 0, 150000)), station);
      break;
    default:
      break;
  }
}

void World::applyAnimalKilled(int animal, bool shredded, int ageMs) {
  (void)ageMs;
  if (animal < 0 || animal >= int(animals_.animals().size())) return;
  Animal& an = animals_.animals()[size_t(animal)];
  if (an.dead) return;
  // FUN_00481970: vtable +0x30(time) - dead; the carcass of FUN_004810a0 on every client (not shredded)
  an.damage = std::max(an.hp, an.damage);
  an.dead = true;
  an.shredded = shredded;
  an.state = 0;
  an.target = 0;
  const AnimalType& ty = animals_.types()[size_t(an.type)];
  if (!shredded && ty.trupIndex > 0)
    if (const CatalogItem* it = catalog_.find(ty.trupIndex)) dropPieces(animal, *it);
}

void World::applyAnimalEvent(AnimalEventKind kind, int animal, uint16_t station, int value, int ageMs) {
  if (animal < 0 || animal >= int(animals_.animals().size()) || station == ownStation_) return;
  Animal& an = animals_.animals()[size_t(animal)];
  if (an.dead) return;
  const uint32_t t = uint32_t(clockMs_) - uint32_t(std::clamp(ageMs, 0, 100000));
  const AnimalType& ty = animals_.types()[size_t(an.type)];
  if (kind == AnimalEventKind::Bleed) {  // FUN_00481830(id, 0, 0, point): bleeding from now
    const Model* am = animalModels_[size_t(an.type)];
    if (am && bleedPointValid(value, animalPoints(animal, *am).size()))  // A322: a point of the model only
      bleeds_.push_back(startBleedAt(animal, uint32_t(clockMs_), 0, value));
  } else if (kind == AnimalEventKind::Net) {  // FUN_004a50a0: a school (vtable +0x2C == 1) in that station's net
    // only with the station's net copy (class 0x4E2B, +0x20E = station; none -> nothing, asm 0x4a50ff), the
    // members placed from their real positions relative to it (FUN_00405360 -> FUN_00405810)
    Vec3 np, nd;
    int R = 0;
    if (ty.group && an.state != 7 && netFrame(station, np, nd, R)) {
      an.state = 7;
      an.t46 = t;
      NettedSchool ns;
      ns.animal = animal;
      ns.station = station;
      ns.since = clockMs_;
      ns.local = membersInNet(animal, station);
      netted_.push_back(ns);
    }
  } else if (!ty.attack && !ty.group) {  // Flee - FUN_004aa710: vtable +0x44(time, 0)
    an.state = 8;
    an.t46 = t;
  }
}

void World::applyAnimalSquare(int first, const uint16_t* ages, int n) {
  // FUN_004a5a50: entry != 0 -> vtable +0x30(time - s * 1000) and FUN_00401b50(1) (no carcass)
  for (int i = 0; i < n; ++i) {
    const int id = first + i;
    if (ages[i] == 0 || id < 0 || id >= int(animals_.animals().size())) continue;
    Animal& an = animals_.animals()[size_t(id)];
    an.damage = std::max(an.hp, an.damage);
    an.dead = true;
    an.state = 0;
    an.target = 0;
  }
}

}  // namespace sarac

namespace sarac {

void World::applyTerrainCells(bool area, int cx, int cz, int radius, const std::vector<long long>& keys) {
  if (area && terrain_) {  // FUN_004a4280: the changes of the area; what is not listed any more has grown again
    const long long w = terrain_->width;
    for (auto it = netTaken_.begin(); it != netTaken_.end();) {
      const long long cell = *it / (256 * 64);
      const int kx = int(cell % w), kz = int(cell / w);
      if (std::abs(kx - cx) + std::abs(kz - cz) <= radius) it = netTaken_.erase(it);
      else ++it;
    }
  }
  for (long long k : keys)
    if (k >= 0) netTaken_.insert(k);
}

bool World::takeTerrainAsk(Vec3& pos) {
  if (!netRefineries_ || !terrain_) return false;
  const long long cell = (long long)std::floor(worldToCellZ(sub_.pos.z)) * terrain_->width +
                         (long long)std::floor(worldToCellX(sub_.pos.x));
  if (cell == terrainAskedCell_ || clockMs_ - terrainAskedMs_ < kTerrainAskMs) return false;
  terrainAskedCell_ = cell;
  terrainAskedMs_ = clockMs_;
  pos = sub_.pos;
  return true;
}

void World::applyWeaponEffect(int kind, uint16_t station, int value) {
  if (station == ownStation_) return;
  const RemoteSubs::View* v = nullptr;
  for (const RemoteSubs::View& r : remote_)
    if (r.station == station) v = &r;
  if (!v) return;  // DAT_00641808[station - 1] == 0
  if (kind == 0) {  // FUN_004a8150: rising expl.bi (lowexpl.bi without the option) at the proxy + 300: 400 ms, 1000, 200
    // a BURST_OBJECT like the own one (FUN_0052c3c0 + FUN_005330c0 registers it as a mover), then
    // FUN_00533800(proxy, burst, chance) (asm 0x4a8230..0x4a8241, 0x533816..0x53383d): every guided torpedo (0x2717)
    // of this client whose target (+0x224) is that SARAC switches to the burst when FUN_0047b280(chance) (rand % 100 <
    // chance); at its end they lose the target (FUN_005330f0)
    Burst bu;
    bu.id = nextBurstId_++;
    bu.pos = v->pos + Vec3{0, 300, 0};
    bursts_.push_back(bu);
    if (!burstModel_) burstModel_ = model("object\\tools\\box\\box.ob");
    const size_t before = sprites_.list.size();
    spawnEffect("OBJECT\\EXPL\\EXPL.BI", bu.pos, {.frameMs = 400, .sizeCm = 200});
    if (sprites_.list.size() > before) {
      Effect& e = sprites_.list.back();
      const int frames = std::max(1, int(e.anim->frames.size()));
      e.speed = 500;
      e.maxSpeed = 1000;
      e.inc = (500 * 20) / (frames * 400);
      e.burst = bu.id;
    } else {
      bursts_.pop_back();  // no sprite: nothing to follow (the original's object ends with its sprite)
      return;
    }
    for (Torpedo& t : torpedoes_)
      if (t.police < 0 && !t.towerGuided && t.burst == -1 && t.target == kSaracTarget + int(station) &&
          debrisRng_.range(0, 99) < value)
        t.burst = bu.id;
  } else if (kind == 1) {  // FUN_004a8820 -> FUN_00533850(R): smoke within R of the proxy, not the own SARAC
    const int P[3] = {int(v->pos.x), int(v->pos.y), int(v->pos.z)};
    for (const AnimalPos& ap : animalsNear(v->pos, float(value) + 30000.0f)) {
      const Model* am = animalModels_[size_t(animals_.animals()[size_t(ap.index)].type)];
      if (fx::length3(int(ap.pos.x) - P[0], int(ap.pos.y) - P[1], int(ap.pos.z) - P[2]) - (am ? am->ob.radius : 0) <= value)
        trails_.smokeAnimal(ap.index);
    }
    for (size_t k = 0; k < police_.boats().size(); ++k) {
      const PoliceBoat& b = police_.boats()[k];
      if (b.active && fx::length3(int(b.pos.x) - P[0], int(b.pos.y) - P[1], int(b.pos.z) - P[2]) - int(policeRadius_) <= value)
        trails_.smokeBoat(int(k));
    }
  } else {  // FUN_004a9160: not in the city (DAT_005dbd44), the own SARAC within the range -> FUN_00418be0(1) + sparks
    const Vec3 d = v->pos - sub_.pos;
    if (destroyed() || std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z) >= float(value)) return;
    playOwn(Sfx::Thumper, 1.0f);  // FUN_00459590
    bool gone = false;
    if (player_)
      for (int b = 0; b < int(player_->cargo.size()); ++b) {
        if (cargo::anchorOf(*player_, b) != b || b >= int(player_->cargoState.size()) || player_->cargoState[size_t(b)] != 2)
          continue;
        const CatalogItem* it = catalog_.find(player_->cargo[size_t(b)]);
        if (!it || it->artifact == CatalogItem::Artifact::None) continue;
        cargo::remove(*player_, b);
        gone = true;
      }
    if (gone) msg_.text = catalog_.text(591);
    trails_.startSparks();  // FUN_00535790
  }
}

void World::applyDockFlight(int inst, int gate) {  // FUN_005349b0 -> the gate's vtable +0x14 (Gate_StartAnim)
  if (inst < 0 || size_t(inst) >= instances_.size() || gate < 0 || size_t(gate) >= instances_[size_t(inst)].gates.size())
    return;
  Instance::Gate& g = instances_[size_t(inst)].gates[size_t(gate)];
  if (g.mode == 1 || g.mode == 2) return;
  g.mode = 1;
  g.start = clockMs_;
  if (mixer_) playAt(Sfx::Shluse, g.centre, 0.8f);
}

}  // namespace sarac

namespace sarac {

std::vector<std::pair<int, int>> World::cityGates(int c) const {  // FUN_00422270 / FUN_004222b0: the city's gates
  std::vector<std::pair<int, int>> v;
  for (size_t i = 0; i < instances_.size(); ++i) {
    const Instance& in = instances_[i];
    if (in.city != c || !in.hasDock || in.id < 1 || in.id > 10) continue;
    for (size_t g = 0; g < in.gates.size(); ++g) v.push_back({int(i), int(g)});
  }
  return v;
}

Vec3 World::gateExitPoint(int inst, int gate, float dockingReach) const {
  const Instance::Gate& g = instances_[size_t(inst)].gates[size_t(gate)];
  const float dz = dockingReach - 800.0f;  // Player +0xC8 = DockingCoord.z
  return g.centre + g.normal * (dz + 1300.0f);
}

std::vector<std::pair<int, int>> World::exitGateChoices(int c, const std::vector<Vec3>& saracs, float radius,
                                                        float dockingReach) const {
  const auto gates = cityGates(c);
  const float reach = 3.0f * radius;  // FUN_004c0ca0: FUN_00575e72(gate - SARAC) < radius * 3 (3D, asm 0x4c0da4)
  std::vector<std::pair<int, int>> free;
  for (const auto& [inst, gate] : gates) {
    const Vec3 g = gateExitPoint(inst, gate, dockingReach);  // FUN_00422320 -> FUN_00420b60, asm 0x4c0d76
    bool busy = false;
    for (const Vec3& p : saracs) {
      const Vec3 d = p - g;
      busy = busy || std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z) < reach;
    }
    if (!busy) free.push_back({inst, gate});
  }
  return free.empty() ? gates : free;  // FUN_004c0e10: none free -> FUN_0047b1f0 over all
}

bool World::chooseExitGate(int c, const std::vector<Vec3>& saracs) {
  const auto from = exitGateChoices(c, saracs, subRadius(), sub_.shipClass().dockingReach);
  if (from.empty()) return false;
  const auto pick = from[size_t(debrisRng_.range(0, int(from.size()) - 1))];
  dock_ = DockRun{};
  dock_.inst = pick.first;
  dock_.gate = pick.second;
  return true;
}

bool World::setExitGate(int c, int inst, int gate) {
  const auto gates = cityGates(c);
  if (std::find(gates.begin(), gates.end(), std::pair<int, int>{inst, gate}) == gates.end()) return false;
  dock_ = DockRun{};
  dock_.inst = inst;
  dock_.gate = gate;
  return true;
}

float World::classRadius(int cls) {
  if (cls < 0 || cls >= int(classes_.size())) return 500.0f;
  const ShipClass& sc = classes_[size_t(cls)];
  const Model* m = model(sc.model.empty() ? "object\\sarac\\yellow\\sarac.ob" : sc.model);
  return m ? float(m->ob.radius) : 500.0f;  // subRadius without a model
}

int World::cityIndexOfSel(int sel) {
  static const int kWorld[] = {-1, 3, 0, 1, 2, 4, 5};  // SEL_CITY -> world order (cityRectBySel)
  return sel >= 1 && sel <= 6 ? kWorld[sel] : -1;
}

}  // namespace sarac
