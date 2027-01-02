// World (game/world.h), transports, gates, tower flights and salvage.
#include "game/tick.h"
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

bool World::cityRectBySel(int sel, int& x, int& z, int& width, int& depth) const {
  return ctx_.cityRect(sel, x, z, width, depth);
}

bool World::startTransport(int refinery, const std::string& cityName, std::vector<std::pair<int, int>> goods) {
  // FUN_00552960 -> FUN_00550740(refinery, city, start time, owner 1 = own ship, name, .., 0)
  if (refinery < 0 || refinery >= int(refineries_.refineries.size()) || !terrain_) return false;
  const Refinery& refineryInfo = refineries_.refineries[size_t(refinery)];
  Transport transport;
  transport.refinery = refinery;
  transport.goods = std::move(goods);  // FUN_00517ac0 -> FUN_00552650: +0x2DC = copy of the contents +0x114
  transport.city = cityName;  // +0x2B8 (vtable +0x80 FUN_00552f20; info line text 258)
  if (!transports_.planRoute(transport, refineryInfo)) return false;  // city, gate and route (game/transports.cpp)
  if (!transports_.model) {
    transports_.model = model("object\\refinery\\transpor\\transp.ob");
    // FUN_00550470: FUN_00521890(0x1F, "object\\lights\\coneo.ob", (0, 0xDD, 0x37B), (0, 0, 0x400)), +0x150 = 0x1F
    transportCones_ = makeCones(0x1F, "object\\lights\\coneo.ob", {0, 221, 891}, {0, 0, 1024});
  }
  transport.id = nextTransportId_++;
  transports_.ships.push_back(transport);
  return true;
}

bool World::startTransportNet(uint16_t id, int refinery, int citySel, uint32_t ageMs, bool own) {
  // FUN_004a76e0 / FUN_004a7660 -> FUN_00552960(refinery, city, start, owner kind, name, .., ident, 0)
  if (transportKnown(id) || citySel < 1 || citySel > 6) return false;
  if (!startTransport(refinery, cityNameBySel(citySel))) return false;
  Transport& transport = transports_.ships.back();
  transport.id = id;
  transport.net = true;
  transport.own = own;
  transport.elapsedMs = float(ageMs);  // the phases follow the elapsed time
  return true;
}

void World::transportAttacked(uint16_t id) {
  // FUN_004a8d60: +0x2D0 = now, Radio_RefreshNews; the own ship: text 556 "Transportschiff bei (%c%i%i) wird
  // angegriffen" for 3000 ms (FUN_0043a880)
  bool known = false;
  for (Transport& transport : transports_.ships)
    if (transport.id == id) {
      transport.attackedMs = std::max<int64_t>(int64_t(clockMs_), 1);  // +0x2D0 = DAT_00640e74 (0 means never)
      known = true;
    }
  if (known) radio_.refreshNews();  // FUN_0041f9f0: the city news 990..993 (text 556 for 120 s)
  for (const Transport& transport : transports_.ships)
    if (transport.id == id && transport.own) {
      const std::string sq = mapSquare(transport.pos.x, transport.pos.z);
      char buf[256];
      std::snprintf(buf, sizeof buf, catalog_.text(556).c_str(), sq.size() > 0 ? sq[0] : ' ',
                    sq.size() > 1 ? sq[1] - '0' : 0, sq.size() > 2 ? sq[2] - '0' : 0);
      msg_.text = buf;
      msg_.nextMs = 3000;
    }
}

bool World::transportDestroyedNet(uint16_t id, std::vector<std::pair<int, int>> cargo) {
  const int index = transportIndexOf(id);
  if (index < 0) return false;
  transports_.ships[size_t(index)].goods = std::move(cargo);  // 0x78: the list into a contents copy (FUN_00510490)
  destroyTransport(size_t(index));
  return true;
}

void World::netTransportMines(size_t index) {
  // FUN_00533d40 for a ship from phase 4 and the lying mines (server mines with the terrain flag): prefilter
  // radius + 2000, box gap < 2000 (FUN_005494d0) -> 0x99 FUN_004adbe0 (once per mine; the server sets it off)
  Transport& transport = transports_.ships[index];
  const int tpre = lyingMineReach(transports_.model ? transports_.model->ob.radius : 0);
  for (const auto& [mid, mine] : serverMines_) {
    if (!mine.fixed ||
        std::find(transport.minesReported.begin(), transport.minesReported.end(), mid) != transport.minesReported.end())
      continue;
    const Vec3 delta = transport.pos - mine.pos;
    if (fx::length3(int(delta.x), int(delta.y), int(delta.z)) > tpre) continue;
    const int gap = transportMineGap(transport, mine.pos);
    if (!mineTouches(gap)) continue;
    transport.minesReported.push_back(mid);
    transports_.out.push_back({TransportReportKind::Mine, uint16_t(transport.id), 0, mid});
  }
}

void World::updateGates() {
  // FUN_00534aa0 (every tick) for the gates in DAT_00643bc0: once the flick reached its last frame (FUN_004495e0,
  // 200 ms per frame): the player's docking gate DAT_00603bfc stays open (handled by the docking run); a closing gate
  // (+0x74 = 0) stops at frame 0 and leaves the list; an opening one turns at once: +0x74 = 0, from the last frame
  // back, sound FUN_00459590 at the gate centre (mean of its facet points)
  for (int ii = 0; ii < int(instances_.size()); ++ii) {
    Instance& in = instances_[size_t(ii)];
    for (int gi = 0; gi < int(in.gates.size()); ++gi) {
      Instance::Gate& gate = in.gates[size_t(gi)];
      if (gate.mode != 1 && gate.mode != 3) continue;
      if (gate.mode == 1 && dock_.inst == ii && dock_.gate == gi) continue;
      const int frames = gate.facet >= 0 && size_t(gate.facet) < in.model->facetFlick.size()
                             ? std::max<int>(1, int(in.model->facetFlick[size_t(gate.facet)].frames.size()))
                             : 1;
      const double run = double(frames - 1) * 200.0;
      if (clockMs_ - gate.start < run) continue;
      if (gate.mode == 3) {
        gate.mode = 0;
        continue;
      }
      gate.mode = 3;
      gate.start += run;
      if (mixer_) playAt(Sfx::Shluse, gate.centre, 0.8f);
    }
  }
}

void World::updateTransports(float dt) {
  std::function<void(size_t)> mines;
  if (netMines_) mines = [this](size_t index) { netTransportMines(index); };
  transports_.update(dt, refineries_.refineries, mines);
}

void World::advanceTransports(int ms) {
  if (ms <= 0 || transports_.ships.empty()) return;
  transports_.away = true;
  updateTransports(float(ms) / 1000.0f);
  transports_.away = false;
  if (player_) syncTransports();
}

void World::updateTowerFlights(float dt) {
  // FUN_0051a670: straight towards the platform (+0x20C) at +0x154 cm/s, arrived within 800 cm; FUN_0051a8b0:
  // FUN_005154a0 + message 301 239 ("Torpedoturm ist aktiviert"), else FUN_0051aa20 (device back into the sea)
  for (size_t i = 0; i < flights_.towers.size();) {
    TowerFlight& flight = flights_.towers[i];
    Refinery& refineryInfo = refineries_.refineries[size_t(flight.refinery)];
    const RefineryPlace& place = refineryInfo.places[size_t(flight.place)];
    const Model* pm =
        refineryLinks_.placeInst.empty()
            ? nullptr
            : instances_[size_t(refineryLinks_.placeInst[size_t(flight.refinery)][size_t(flight.place)])].model;
    // FUN_0051a670: place point (+0x28, ground) + platform object +0xC0 (top) - tower +0xC4 (bottom): the tower's
    // bottom on the platform top (+0xC0/+0xC4 = upper/lower y bound relative to the origin, FUN_0054a240/FUN_00540190);
    // our platform origin is ground - minY, so its top is ground + maxY - minY
    const float towerMinY = flights_.towerModel ? float(flights_.towerModel->ob.minY) : 0.0f;
    const Vec3 target{
        float(place.x),
        groundHeight(float(place.x), float(place.z)) + (pm ? float(pm->ob.maxY - pm->ob.minY) : 0.0f) - towerMinY,
        float(place.z)};
    if (flightStep(flight.pos, target, 500, 799)) {
      ++i;
      continue;
    }  // FUN_0051a670: 799 < distance -> flying
    const Vec3 dir{float(flight.dir[0]), float(flight.dir[1]), float(flight.dir[2])};  // +0x80 (FUN_0051aa20)
    if (netRefineries_) {  // 0x57 FUN_004acfa0: the server sets it (echo to all, FUN_004a70b0) or refuses (0x58)
      refineryLinks_.out.push_back({1, flight.refinery, flight.place, 1, flight.damage});
      towerAwait_.push_back({flight.refinery, flight.place});
      flights_.towers.erase(flights_.towers.begin() + long(i));
      continue;
    }
    if (towerArrived(refineryInfo, flight.place, flight.damage)) {
      msg_.text = catalog_.text(301) + "\n" + catalog_.text(239);
      refreshRefinery(flight.refinery);
      rememberRefinery(flight.refinery);
    } else {
      msg_.text = catalog_.text(301);
      // FUN_0051aa20: 1 m back, +0x28 = (vtable +0x1B0(10000) * +0x210 / 150) * 10000
      dropDevice("WEAPON_TORPEDO_TOWER", flight.pos, dir, 100.0f, 0.0f, 200, (150 * flight.damage / 150) * 10000);
    }
    flights_.towers.erase(flights_.towers.begin() + long(i));
  }
}

Vec3 World::launchPoint() const {
  const float cp = std::cos(sub_.pitch);
  return sub_.pos + Vec3{std::sin(sub_.yaw) * cp, std::sin(sub_.pitch), std::cos(sub_.yaw) * cp} * 500.0f;
}

Vec3 World::placePoint(int refinery, int place) const {
  // FUN_005127f0: place object +0x28..+0x30 = (refinery + offset, terrain height there (vtable +0x6C), ..)
  const RefineryPlace& slot = refineries_.refineries[size_t(refinery)].places[size_t(place)];
  return {float(slot.x), groundHeight(float(slot.x), float(slot.z)), float(slot.z)};
}

bool World::wayBlocked(int refinery, int place) const {
  return size_t(refinery) < refineryLinks_.mainInst.size() &&
         segmentHitsBuilding(refineryLinks_.mainInst[size_t(refinery)], launchPoint(), placePoint(refinery, place));
}

void World::dropDevice(const std::string& keyword, const Vec3& at, const Vec3& dir, float back, float up, int speed,
                       int damage) {
  const CatalogItem* it = nullptr;
  for (const CatalogItem& item : catalog_.items)
    if (item.keyword == keyword) it = &item;
  if (!it) return;
  const float horizontal = std::hypot(dir.x, dir.z), len = std::sqrt(horizontal * horizontal + dir.y * dir.y);
  // +0x84 < 0x3FC (not nearly vertical): -(dir.x, 0, dir.z) normalised, else (0, 0, 1)
  Vec3 backDir{0, 0, 1};
  if (len > 0 && dir.y / len < 1020.0f / 1024.0f && horizontal > 0)
    backDir = Vec3{-dir.x / horizontal, 0, -dir.z / horizontal};
  const Vec3 pos{at.x + backDir.x * back, at.y + up, at.z + backDir.z * back};
  const Model* carcassModel = model(it->model);
  Carcass carcass{it, carcassModel, pos, std::atan2(backDir.x, backDir.z), nextCarcassKey_--};
  carcass.damage = damage;
  // FUN_00521e90 with the direction b and +0x154 = speed (box / unit 100, tower 200), no drift, +0x238 = 0
  dropSalvage(carcass, pos, {int(std::lround(backDir.x * 1024)), 0, int(std::lround(backDir.z * 1024))}, speed);
}

bool World::cellVisible(const Vec3& pos) const {
  if (!terrain_) return true;
  const int ccx = int(worldToCellX(cam_.pos.x)), ccz = int(worldToCellZ(cam_.pos.z));
  return std::abs(int(worldToCellX(pos.x)) - ccx) <= viewRadius_ &&
         std::abs(int(worldToCellZ(pos.z)) - ccz) <= viewRadius_;
}

void World::dropSalvage(Carcass carcass, const Vec3& pos, const std::array<int, 3>& dir, int speed) {
  carcass.pos = pos;
  carcass.falling = true;
  carcass.fdir = dir;
  carcass.hs = speed;
  carcasses_.push_back(carcass);
  syncCarcasses();
}

// FUN_005221c0 (every 20 ms): speeds +0x154 / +0x234 -5 while > 0; forward FUN_004b07d0(+0x154 * 20 / 1000) along
// +0x80, drift (+0x228.. * (+0x234 * 20 / 1000)) >> 10; +0x238 -5 down to -500, y += +0x238 * 20 / 1000; an object
// with +0x10 hit (FUN_0054a240) -> removed; y + lowest model y (+0xC4) <= ground -> y = ground + 1 - lowest y and
// +0x23C = 1 (next tick: terrain object FUN_0054cc10)
void World::updateSalvage() {
  bool changed = false;
  for (Carcass& carcass : carcasses_) {
    if (!carcass.falling || collected_.count(carcass.key)) continue;
    if (carcass.hs > 0) carcass.hs -= 5;
    if (carcass.ds > 0) carcass.ds -= 5;
    const int fallStep = perTick(carcass.hs), driftStep = perTick(carcass.ds);
    carcass.pos.x += float((carcass.fdir[0] * fallStep) >> 10) + float((carcass.ddir[0] * driftStep) >> 10);
    carcass.pos.y += float((carcass.fdir[1] * fallStep) >> 10) + float((carcass.ddir[1] * driftStep) >> 10);
    carcass.pos.z += float((carcass.fdir[2] * fallStep) >> 10) + float((carcass.ddir[2] * driftStep) >> 10);
    if (carcass.vs > -500) carcass.vs -= 5;
    carcass.pos.y += float(perTick(carcass.vs));
    if (int hit = -1; insideObject(carcass.pos, carcass.model ? carcass.model->ob.radius : 0, -1, &hit) && hit >= 0 &&
                      instances_[size_t(hit)].building) {
      collected_.insert(carcass.key);  // return 0: unlinked and deleted (asm 0x533f73)
      changed = true;
      continue;
    }
    const float minY = carcass.model ? float(carcass.model->ob.minY) : 0.0f;
    const float gr = groundHeight(carcass.pos.x, carcass.pos.z);
    if (carcass.pos.y + minY <= gr) {
      carcass.pos.y = gr + 1 - minY;
      carcass.falling = false;
      changed = true;
    }
  }
  if (changed) syncCarcasses();
}

// FUN_004223b0: own city (+0x3C1) blue, expelled (+0x3CF bit, FUN_004bfcb0) or war (FUN_004c3760, none in the single
// player) red, otherwise green
uint16_t World::cityColour565(int sel) const {
  if (sel != 0) {
    if (homeSelId_ == sel) return 0x001F;
    if (player_ && sel >= 1 && sel <= 4 && ((player_->banned >> (sel - 1)) & 1)) return 0xF800;
    if (atWar(homeSelId_, sel)) return 0xF800;  // FUN_004c3760
  }
  return 0x07E0;
}

Vec3 World::outpostPartPoint(int outpost, int platform) const {
  const OutpostPart& part = outposts_[size_t(outpost)].platforms[size_t(platform)];
  const Model* partModel = const_cast<World*>(this)->model(part.model);
  return {float(part.x), groundHeight(float(part.x), float(part.z)) - (partModel ? float(partModel->ob.minY) : 0.0f),
          float(part.z)};
}

std::string World::mapSquare(float x, float z) const { return ctx_.mapSquare(x, z); }  // FUN_0054f3a0

}  // namespace sarac
