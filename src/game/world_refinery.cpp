// World (game/world.h), player setup, the docking device, refineries and the torpedo tower.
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

void World::setPlayer(Player* p) {
  player_ = p;
  if (!p) return;
  mines_.clear();  // saved mines (A138)
  for (const Player::SavedMine& sm : p->mines) {
    Mine m;
    m.kind = sm.kind;
    m.pos = {sm.x, sm.y, sm.z};
    m.dir = {sm.dx, 0, sm.dz};
    m.hspeed = sm.hspeed;
    m.vspeed = sm.vspeed;
    m.timer = sm.timer;
    m.damage = sm.damage;
    m.settled = sm.settled;
    m.fixed = sm.fixed;
    m.manual = sm.manual;
    m.smart = sm.smart;
    m.tag = sm.tag >= -1 ? sm.tag : homeSelId_;  // older saves without the tag: the home city now
    mines_.push_back(m);
  }
  transports_.clear();  // saved transport ships (A97): route rebuilt, elapsed time and damage restored
  for (const Player::SavedTransport& st : p->transports)
    if (startTransport(st.refinery, st.city, st.goods)) {
      transports_.back().t = float(st.t);
      transports_.back().damage = st.damage;
      updateTransports(0.0f);
    }
  carcasses_.clear();  // saved carcasses / beacons
  for (const Player::SavedCarcass& sc : p->carcasses)
    if (const CatalogItem* it = catalog_.find(sc.itemId)) {
      Carcass c{it, model(it->model), {sc.x, sc.y, sc.z}, sc.yaw, nextCarcassKey_--};
      if (sc.variant > 0) {
        const std::vector<const Model*> vars = itemVariants(*it);
        if (size_t(sc.variant) < vars.size() && vars[size_t(sc.variant)]) c.model = vars[size_t(sc.variant)];
        c.variant = sc.variant;
      }
      if (sc.full) {
        c.full = true;
        c.up = {sc.ux, sc.uy, sc.uz};
        c.dir = {sc.dx, sc.dy, sc.dz};
        c.side = {c.up.y * c.dir.z - c.up.z * c.dir.y, c.up.z * c.dir.x - c.up.x * c.dir.z, c.up.x * c.dir.y - c.up.y * c.dir.x};
      }
      c.beaconPoints = sc.bPoints;
      c.damage = sc.damage;
      // a salvage object saved while sinking goes on sinking from rest (speeds are not saved, own savegame A138)
      if (!sc.full && c.model && c.pos.y + float(c.model->ob.minY) > groundHeight(c.pos.x, c.pos.z) + 2) c.falling = true;
      c.beaconHome = sc.bHome;
      c.beaconBanned = sc.bBanned;
      carcasses_.push_back(c);
    }
  for (const Player::RefineryState& rs : p->refineries) {
    if (rs.index < 0 || rs.index >= int(refineries_.refineries.size())) continue;
    Refinery& r = refineries_.refineries[size_t(rs.index)];
    r.state = rs.state;
    if (rs.state == 3 && rs.ownerCity > 0) r.ownerCity = rs.ownerCity;
    for (size_t k = 0; k < r.places.size() && k < rs.levels.size(); ++k) r.places[k].level = rs.levels[k];
    for (size_t k = 0; k < r.places.size() && k < rs.placed.size(); ++k) r.places[k].placedS = rs.placed[k];
    for (size_t k = 0; k < r.places.size() && k < rs.damages.size(); ++k) r.places[k].damage = rs.damages[k];
    refreshRefinery(rs.index);
  }
  for (const Player::OutpostState& os : p->outposts) {
    if (os.index < 0 || os.index >= int(outposts_.size())) continue;
    Outpost& o = outposts_[size_t(os.index)];
    for (size_t k = 0; k < o.platforms.size() && k < os.boxes.size(); ++k) o.platforms[k].box = os.boxes[k];
    refreshOutpost(os.index);
  }
}

bool World::toggleDockingDevice(bool key) {
  // FUN_00460270 (key D, key table 0x5B5540, text 438) -> FUN_004bef40(1, 1): not in a combat mode, not destroyed
  // (+0x190), not in the capsule (+0x388); switching on only 2000 ms after the last switch-off (+0x2A4)
  // (key path: FUN_004bdca0 refuses during silent running +0x270)
  if (destroyed() || inCapsule() || combat_) return false;
  if (key && silentBlocks()) return false;
  if ((towedBy_ || towing_) && !dockDevice_) {  // +0x1BC / +0x394: texts 543 / 544, 3000 ms
    message_ = catalog_.text(543) + "\n" + catalog_.text(544);
    nextMessageMs_ = 3000;
    return false;
  }
  if (!dockDevice_) {
    if (dormantMs_ >= 0) return false;  // DAT_00643be4 != 0: no switching on in the dormant mode
    if (kingpin_.on) return false;      // DAT_00643990: a kingpin out
    if (clockMs_ - dockToggleMs_ < 2000.0) return false;
  } else {
    dockToggleMs_ = clockMs_;
  }
  dockDevice_ = !dockDevice_;
  if (dockDevice_ && winch_) toggleWinch();  // FUN_00534cc0
  if (!dockDevice_) priv_.leaveTrade(pdPartner_);  // asm 0x4bf0bf: kind 7 to +0x294, case 7 locally
  if (!dockDevice_) playerUndock();          // FUN_004bef40: switching off -> FUN_004c06e0
  // parts to the class angles (DockingOn) or back to 0: in 3000 ms in the outside views (DAT_00634450 3/10/11/12),
  // else at once
  const bool outside = view_ == View::External || view_ == View::Seraphim || view_ == View::Photo;
  moveDockingDevice(dockDevice_, outside ? 3000 : 0);
  playOwn(Sfx::DockOn, 0.6f);  // FUN_00459590(ECX = player, EDX = 0xC = DOCKON) at the player
  return true;
}

void World::setDockingDevice(bool on) {
  dockDevice_ = on;
  moveDockingDevice(on, 0);
}

void World::moveDockingDevice(bool on, int duration) {
  if (!subModel_ || !subMoves_) return;
  const auto& t = sub_.shipClass().dockingOn;
  for (int k = 0; k < 4 && t[size_t(k)] != 0; ++k)  // FUN_004a0270(k + 1, target, 0, duration)
    subMoves_->set(subModel_->ob, k + 1, on ? t[size_t(k)] : 0, 0, duration, uint32_t(clockMs_));
}

std::shared_ptr<MoveState> World::newMoves(const Model* m) {
  if (!m || !m->ob.animated()) return nullptr;
  auto st = std::make_shared<MoveState>();
  st->init(m->ob, uint32_t(clockMs_));
  return st;
}

void World::placePlatformLegs(Instance& in, float x, float z, int dx, int dz) {
  // FUN_00514e50: ground (terrain vtable +0x6C) at the centre and the corners (+-334, +-334) rotated like the
  // refinery (x' = (dz*lx + dx*lz) >> 10, z' = (dz*lz - dx*lx) >> 10, towards zero); the object stands at the
  // highest of them + 600 (DAT_005d98f8), the legs (MovedThings 4..7, FUN_00515130) reach down to their corner:
  // (ground_k - highest - 600) + 244
  static const int kx[5] = {0, 334, 334, -334, -334}, kz[5] = {0, -334, 334, -334, 334};
  int y[5];
  for (int k = 0; k < 5; ++k) {
    const int wx = int(x) + (dz * kx[k] + dx * kz[k]) / 1024, wz = int(z) + (dz * kz[k] - dx * kx[k]) / 1024;
    y[k] = int(std::lround(groundHeight(float(wx), float(wz))));
  }
  int hi = 0;
  for (int k = 1; k < 5; ++k)
    if (y[hi] < y[k]) hi = k;
  const int top = y[hi];
  in.pos.y = float(top + 600);
  in.moves = newMoves(in.model);
  if (in.moves)
    for (int k = 0; k < 4; ++k) in.moves->set(in.model->ob, 4 + k, y[k + 1] - top - 600 + 244, 0, 0, uint32_t(clockMs_));
}

void World::updateRefineryLifts() {
  for (int ri = 0; ri < int(refineryLift_.size()); ++ri) {  // FUN_00516e90 / FUN_005148d0: raised with a unit
    const bool want = refineries_.refineries[size_t(ri)].level() != 0;
    if (want != refineryLift_[size_t(ri)].raised) setRefineryRaised(ri, want, true);
    if (refineryLift_[size_t(ri)].anim) applyRefineryLift(ri, true);
  }
}

void World::setRefineryRaised(int i, bool raised, bool animate) {
  // FUN_00514300(raised, animate, now): restarts / reverses the 10000 ms animation (+0x7C) or sets it at once
  RefineryLift& l = refineryLift_[size_t(i)];
  if (l.raised == raised) return;
  l.raised = raised;
  if (!animate) { applyRefineryLift(i, false); return; }
  if (!l.anim) { l.anim = true; l.start = clockMs_; }
  else if (l.start < clockMs_) l.start = l.start - 10000.0 + clockMs_;  // as in the original (unsigned arithmetic)
  else l.start = clockMs_;
}

void World::applyRefineryLift(int i, bool animate) {
  // FUN_00513b80(animate, now): +0x2C between +0x44 (lowered) and +0x40 (raised), the object follows (+0x74..+0x7C)
  RefineryLift& l = refineryLift_[size_t(i)];
  if (size_t(i) >= refineryMainInst_.size()) return;
  Instance& in = instances_[size_t(refineryMainInst_[size_t(i)])];
  const int lo = l.top + 1000, hi = l.top + 2000;
  if (animate && l.anim) {
    const double u = clockMs_ - l.start;
    if (u <= 10000.0) {
      const int a = l.raised ? lo : hi, b = l.raised ? hi : lo;
      in.pos.y = float(int((b - a) * u / 10000.0) + a);
      return;
    }
    l.anim = false;
  }
  in.pos.y = float(l.raised ? hi : lo);
}

int World::dockableRefinery() const {
  if (!dockDevice_ || destroyed()) return -1;  // FUN_004c4160: only with the docking device (+0x28C)
  const float reach = sub_.shipClass().dockingReach;
  const float cp = std::cos(sub_.pitch);
  const Vec3 probe = sub_.pos + Vec3{std::sin(sub_.yaw) * cp, std::sin(sub_.pitch), std::cos(sub_.yaw) * cp} * reach;
  for (int i = 0; i < int(refineries_.refineries.size()); ++i) {
    const Refinery& r = refineries_.refineries[size_t(i)];
    if (r.state == 0) continue;  // FUN_00516fd0 / FUN_00516ce0(1): only refineries with an owner
    if (std::abs(probe.x - r.x) + std::abs(probe.z - r.z) + std::abs(probe.y - refineryGates_[size_t(i)][0].y) >= 5001)
      continue;
    for (const Vec3& g : refineryGates_[size_t(i)]) {
      const Vec3 d = g - probe;
      if (d.x * d.x + d.y * d.y + d.z * d.z < 300.0f * 300.0f) return i;
    }
  }
  return -1;
}

void World::undockRefinery(int i) {
  if (i < 0 || i >= int(refineries_.refineries.size())) return;
  const Refinery& r = refineries_.refineries[size_t(i)];
  // FUN_004788b0: position -= forward row (+0x80, 1024 long) / 10, i.e. about 1 m back, same heading; a extended
  // docking device is retracted (FUN_004bef40(1, 0), so the gate does not catch it again), +0x3E8 = 0, back to the sea
  // (FUN_00533a50). Speed and engines stay (A168 resolved: neither the docking FUN_004c4340 / FUN_004bc090 nor the
  // leaving touch +0x154)
  int sd[3], up[3], fw[3];
  sub_.axes(sd, up, fw);
  sub_.pos = Vec3{float(int(sub_.pos.x) - fw[0] / 10), float(int(sub_.pos.y) - fw[1] / 10), float(int(sub_.pos.z) - fw[2] / 10)};
  if (dockDevice_) toggleDockingDevice(false);
  updateCamera();
  // FUN_004788b0: a refinery without owner (+0x54 == 0) -> FUN_0043a880(1, 7000, text 249 "Raffinerie", 255 "ist
  // deaktiviert")
  if (r.state == 0) {
    message_ = catalog_.text(249) + "\n" + catalog_.text(255);
    nextMessageMs_ = 7000;
  }
}

void World::refreshRefinery(int i) {
  if (i < 0 || i >= int(refineries_.refineries.size())) return;
  const Refinery& r = refineries_.refineries[size_t(i)];
  for (size_t k = 0; k < r.places.size(); ++k) {
    Instance& in = instances_[size_t(refineryPlaceInst_[size_t(i)][k])];
    const std::string& name = r.places[k].torpedo
                                  ? (r.places[k].level > 0 ? refineries_.towerObject : refineries_.platformObject)
                                  : (r.places[k].level > 0 ? refineries_.boxLargeObject : refineries_.boxLevel0Object);
    if (const Model* m = model(name)) {
      if (in.model == m) continue;  // unchanged (keeps its move state)
      in.model = m;
      in.pos.y = groundHeight(in.pos.x, in.pos.z) - float(m->ob.minY);
      in.moves = newMoves(m);
      if (r.places[k].torpedo) placePlatformLegs(in, float(r.places[k].x), float(r.places[k].z), r.dirX, r.dirZ);
    }
  }
}

int World::selectedPlatform(int* refinery, bool torpedo) const {
  // FUN_005380c0 (box place, place object type 1 -> beam +0x58) / FUN_005382d0 (torpedo place, type 2 -> +0x5C):
  // the static objects of the terrain cell under the beam point; the place whose object contains the beam point
  // (vtable +0x1C). Only while the beam point exists (cabin views, FUN_00536850). Box places test the beam point
  // itself (asm 0x5380e8 lea [ebx + 0x24]); torpedo places (on legs, 600 above the highest corner) the point with the
  // y of the place object (asm 0x5383a6: +0x78), i.e. only x / z
  Vec3 bp;
  if (!beam_ || !beamPoint(bp)) return -1;
  for (int i = 0; i < int(refineries_.refineries.size()) && i < int(refineryPlaceInst_.size()); ++i) {
    const Refinery& r = refineries_.refineries[size_t(i)];
    for (int k = 0; k < int(r.places.size()) && k < int(refineryPlaceInst_[size_t(i)].size()); ++k) {
      const int inst = refineryPlaceInst_[size_t(i)][size_t(k)];
      Vec3 q = bp;
      if (torpedo && inst >= 0 && inst < int(instances_.size())) q.y = instances_[size_t(inst)].pos.y;
      if (r.places[size_t(k)].torpedo == torpedo && insideInstance(inst, q)) {
        if (refinery) *refinery = i;
        return k;
      }
    }
  }
  return -1;
}

std::string World::useRefineryBox(const CatalogItem& box) {
  // REFINERY_BOX_n in the active weapon slot, fired with the beam on (FUN_00511590)
  const int level = box.keyword.back() - '0';
  int ri = -1;
  const int place = selectedPlatform(&ri);
  auto two = [&](int t) { return catalog_.text(t) + "\n" + catalog_.text(t + 1); };
  // FUN_00511590: an outpost platform under the beam -> 336/337 "Dies ist die falsche Kontrolleinheit ..."
  if (selectedOutpostPlatform(nullptr) >= 0) return catalog_.text(336) + "\n" + catalog_.text(337);
  if (place < 0) return two(216);  // "Plattform für eine Raffinerieeinheit mit dem Traktorstrahl auswählen"
  // FUN_00511590: the checks (on a copy - the unit is only set on arrival, FUN_0051a110)
  Refinery trial = refineries_.refineries[size_t(ri)];
  const int rc = placeRefineryBox(trial, place, level, std::abs(sub_.speed) < 1, nullptr);
  if (rc == 140) return catalog_.text(140) + "\n" + catalog_.text(220);
  if (rc == 227) return catalog_.text(227);
  if (rc != 0) return two(rc);
  // FUN_00518550 -> FUN_00512d40: the way must not cross the building (599/600 "Umfahre die Einrichtung, ...")
  if (wayBlocked(ri, place)) return two(599);
  for (const UnitFlight& f : unitFlights_)  // a unit already flies to this place: nothing happens
    if (f.refinery == ri && f.place == place) return "";
  // FUN_005118a0: the unit leaves the weapon bay (in_ECX[0x2D] = 1) and flies; no message now; +0x210 =
  // DAT_005d98e0[level] (250) * +0x28 / vtable +0x1B0(10000) (durability 250, FUN_00511cf0 / FUN_005114b0)
  UnitFlight uf;
  uf.damage = 250 * weaponDamage() / 250;
  if (netRefineries_) refineryNet_.push_back({0, ri, place, level, uf.damage});  // 0x4F before the cargo report
  cargo::remove(*player_, weapons::weaponBay(*player_, player_->activeWeapon));
  uf.pos = launchPoint();
  uf.dir = launchHeading();
  uf.refinery = ri;
  uf.place = place;
  uf.level = level;
  if (!unitModel_) unitModel_ = model("object\\refinery\\refinbox\\commbox.ob");
  unitFlights_.push_back(uf);
  return "";
}

void World::updateUnitFlights(float dt) {
  for (size_t i = 0; i < unitFlights_.size();) {
    UnitFlight& f = unitFlights_[i];
    Refinery& r = refineries_.refineries[size_t(f.refinery)];
    // target: the place object's point (+0x20C, +0x28..: the ground point at the place, FUN_005127f0)
    const Vec3 target = placePoint(f.refinery, f.place);
    if (flightStep(f.pos, target, 500, 299)) { ++i; continue; }  // FUN_00519ca0: 299 < distance -> still flying
    const Vec3 d{float(f.dir[0]), float(f.dir[1]), float(f.dir[2])};  // +0x80 (FUN_00519e70)
    if (netRefineries_) {  // 0x51: the server sets it (or refuses: refineryBoxRefused)
      refineryNet_.push_back({1, f.refinery, f.place, f.level, f.damage});
      unitFlights_.erase(unitFlights_.begin() + long(i));
      continue;
    }
    // FUN_0051a110: set it (the place must still be free, FUN_00517a50); level 1 claims the refinery (FUN_005173b0)
    // with the 10 s message 233 / 234
    bool claimed = false;
    const int rc = placeRefineryBox(r, f.place, f.level, true, &claimed, wallS());
    if (rc == 0) {
      r.places[size_t(f.place)].damage = f.damage;  // FUN_0051a110: place +0x38 = +0x210
      if (f.level == 1) { message_ = catalog_.text(233) + "\n" + catalog_.text(234); nextMessageMs_ = 10000; }  // FUN_0043a880(1, 10000, ..)
      noteRefineryLevel(f.refinery);  // FUN_00516e90 -> +0x164 / +0x168
      refreshRefinery(f.refinery);
      rememberRefinery(f.refinery);
    } else {  // FUN_00519e70: a new unit of this level, 3 m back and 1 m up, into the sea
      dropDevice("REFINERY_BOX_" + std::to_string(f.level), f.pos, d, 300.0f, 100.0f, 100,
                 250 * f.damage / 250);  // +0x28 = vtable +0x1B0(10000) * +0x210 / DAT_005d98e0[level]
    }
    unitFlights_.erase(unitFlights_.begin() + long(i));
  }
}

int World::weaponDamage() const {
  if (!player_) return 0;
  const int a = cargo::anchorOf(*player_, weapons::weaponBay(*player_, player_->activeWeapon));
  return a >= 0 && a < int(player_->cargoDamage.size()) ? player_->cargoDamage[size_t(a)] : 0;
}

std::string World::useTorpedoTower() {
  int ri = -1;
  const int place = selectedPlatform(&ri, true);
  auto two = [&](int a, int b) { return catalog_.text(a) + "\n" + catalog_.text(b); };
  if (place < 0) return two(240, 217);  // "Du mußt einen Torpedoturm auswählen" "mit dem Traktorstrahl auswählen"
  const int rc = placeTorpedoTower(refineries_.refineries[size_t(ri)], place, std::abs(sub_.speed) < 1);
  if (rc == 241) return two(241, 219);
  if (rc == 140) return two(140, 242);
  if (rc == 602) return two(602, 604);
  if (rc == 227) return catalog_.text(227);
  if (rc != 0) return two(240, 217);
  if (wayBlocked(ri, place)) return two(599, 601);  // FUN_00559990 -> FUN_00518550: "... um den Torpedoturm zu plazieren."
  // FUN_00559b80: tower weapon object (object\refinery\tower\weapon.ob, FUN_0051a350, +0x154 = 500 cm/s) starts 5 m
  // before the SARAC (FUN_00559da0); +0x210 = (+0x28 / 10000) * 150 (DAT_005d991c) / vtable +0x1B0(10000)
  // (FUN_00407b90: +0x24 / 10000 = durability 150, FUN_005598b0) = the damage points
  TowerFlight tf;
  tf.damage = (weaponDamage() / 10000) * 150 / 150;
  if (netRefineries_) refineryNet_.push_back({0, ri, place, 1, tf.damage});  // 0x55 FUN_004acf40
  cargo::remove(*player_, weapons::weaponBay(*player_, player_->activeWeapon));  // in_ECX[0x2c] = 1: used up
  tf.pos = launchPoint();
  tf.dir = launchHeading();
  tf.refinery = ri;
  tf.place = place;
  if (!towerModel_) towerModel_ = model("object\\refinery\\tower\\weapon.ob");
  towerFlights_.push_back(tf);
  return "";
}

}  // namespace sarac
