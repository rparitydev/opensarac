// World (game/world.h), refinery towers, outposts, control boxes, cameras, the teleporter and the autopilot.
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

void World::hitRefineryTowers(const Vec3& at, int damage, int hitInst, bool area, bool own) {
  // direct hit on the place object (FUN_00533500 -> +0x124 place, vtable +0x24: tower FUN_00516000, unit FUN_005147f0)
  // or the blast of a lying mine (FUN_00518390: refineries < 15000 cm, vtable +0x3C: tower FUN_00516300 full < 1500 /
  // a third < 2500 cm, unit FUN_00514d00 1000 / 2000 cm)
  for (int ri = 0; ri < int(refineries_.refineries.size()); ++ri) {
    Refinery& r = refineries_.refineries[size_t(ri)];
    if (area && std::hypot(at.x - r.x, at.z - r.z) >= 15000) continue;
    bool changed = false;
    const int levelBefore = r.activeLevel(wallS());
    for (int k = 0; k < int(r.places.size()); ++k) {
      const RefineryPlace& p = r.places[size_t(k)];
      if (p.level == 0) continue;
      const float dy = at.y - groundHeight(float(p.x), float(p.z));
      const float dist = std::sqrt((at.x - p.x) * (at.x - p.x) + dy * dy + (at.z - p.z) * (at.z - p.z));
      // towers (FUN_00516300): 1500 / 2500 cm; units (FUN_00514d00, vtable +0x34 / +0x38): 1000 / 2000 cm
      const float full = p.torpedo ? 1500.0f : 1000.0f, outer = p.torpedo ? 2500.0f : 2000.0f;
      int dmg = 0;
      if (hitInst >= 0 && size_t(ri) < refineryPlaceInst_.size() && size_t(k) < refineryPlaceInst_[size_t(ri)].size() &&
          refineryPlaceInst_[size_t(ri)][size_t(k)] == hitInst)
        dmg = damage;
      else if (area && dist < outer) dmg = dist < full ? damage : damage / 3;
      if (dmg <= 0) continue;
      if (netRefineries_) {  // 0x53 / 0x59 (FUN_004acea0 / FUN_004acff0): own hits to the server, its answer changes it
        if (own) refineryNet_.push_back({2, ri, k, p.level, std::min(dmg, 255)});
        continue;
      } else if (p.torpedo) {
        damageTower(r, k, dmg);
      } else {
        bool lost = false;
        damageBox(r, k, dmg, &lost);
        if (lost) {  // FUN_005148d0: text 557 with the name and the map square (FUN_0054f3a0) via FUN_0041c740
          const std::string sq = mapSquare(float(r.x), float(r.z));
          char buf[256];
          std::snprintf(buf, sizeof buf, catalog_.text(557).c_str(), r.name.c_str(), sq.size() > 0 ? sq[0] : ' ',
                        sq.size() > 1 ? sq[1] - '0' : 0, sq.size() > 2 ? sq[2] - '0' : 0);
          message_ = buf;
          if (player_) {  // FUN_005148d0: Player +0x3C8 += refinery account +0x84
            Player::RefineryState& rs = player_->refinery(ri);
            player_->credits += int(rs.account);
            rs.account = 0;
          }
        }
      }
      changed = true;
    }
    if (changed) {
      noteRefineryLevel(ri);  // FUN_005148d0 -> +0x164 / +0x168
      refreshRefinery(ri);
      if (player_) {
        rememberRefinery(ri);
        // FUN_005148d0 -> FUN_00517ed0: an own refinery falling below level 5 loses its orders (+0x140) and the
        // automatic production (+0x7C)
        if (r.state == 1 && levelBefore >= 5 && r.activeLevel(wallS()) < 5)
          for (Player::RefineryState& rs : player_->refineries)
            if (rs.index == ri) rs.eco.queue.clear();
      }
    }
  }
}

void World::sellRefineryToCity(int refinery, int homeCity) {
  if (refinery < 0 || refinery >= int(refineries_.refineries.size())) return;
  sellToCity(refineries_.refineries[size_t(refinery)], homeCity);
  refreshRefinery(refinery);
  if (player_) rememberRefinery(refinery);
}

void World::noteRefineryLevel(int ri) {  // tail of FUN_00516e90 / FUN_005148d0
  if (ri < 0 || ri >= int(refineries_.refineries.size())) return;
  if (refCheck_.size() < refineries_.refineries.size()) refCheck_.resize(refineries_.refineries.size());
  const Refinery& r = refineries_.refineries[size_t(ri)];
  RefLevelCheck& c = refCheck_[size_t(ri)];
  const long long now = wallS();
  c.on = r.activeLevel(now) != r.level();
  if (c.on) c.s = now;
}

void World::updateSellQuestion() {
  if (sellQuestion_ >= 0 && clockMs_ >= sellQuestionEndMs_) sellQuestion_ = -1;  // expired: callback(4) does nothing
  if (refCheck_.size() < refineries_.refineries.size()) refCheck_.resize(refineries_.refineries.size());
  const long long now = wallS();
  const bool second = now != refCheckS_;
  refCheckS_ = now;
  for (int ri = 0; ri < int(refineries_.refineries.size()); ++ri) {
    const Refinery& r = refineries_.refineries[size_t(ri)];
    RefLevelCheck& c = refCheck_[size_t(ri)];
    // 0x518f57: +0x164 set and FUN_0045adf0 != +0x168 (once per second)
    if (second && c.on && now != c.s) {
      const int cur = r.activeLevel(now), old = r.activeLevel(c.s);  // FUN_00516ce0(1) / FUN_00516de0(+0x168)
      // old < 4, built > 3, FUN_00517bb0, not in the refinery screen (DAT_005dbd40 & 2; the world stands there);
      // FUN_004aeb50 (server notice) has no offline effect
      if (cur != old && old < 4 && r.level() > 3 && canSellToCity(r, homeSelId_, now)) c.ask = true;
      if (cur == r.level()) c.on = false; else c.s = now;
    }
    // 0x51903f: +0x16C and the economy table (FUN_004aeb00: offline always present)
    if (c.ask) {
      c.ask = false;
      if (!canSellToCity(r, homeSelId_, now)) continue;
      char a[192], b[96];
      std::snprintf(a, sizeof a, catalog_.text(346).c_str(), r.name.c_str(), cityNameBySel(homeSelId_).c_str());
      std::snprintf(b, sizeof b, catalog_.text(286).c_str(), long(cityPrice(r, catalog_)));
      // "%s / %s" (0x5da5a4) with 30 "Ja" / 31 "Nein"
      sellQuestionText_ = std::string(a) + "\n" + b + "\n" + catalog_.text(30) + " / " + catalog_.text(31);
      message_ = sellQuestionText_;
      nextMessageMs_ = 10000;
      sellQuestion_ = ri;
      sellQuestionEndMs_ = clockMs_ + 10000;
    }
  }
}

int World::answerSellQuestion(bool yes) {
  const int ri = sellQuestion_;
  sellQuestion_ = -1;
  if (!yes || ri < 0) return -1;  // N / Esc: callback(2) / callback(4) do nothing
  const Refinery& r = refineries_.refineries[size_t(ri)];
  if (!canSellToCity(r, homeSelId_, wallS())) return -1;  // FUN_00512710: FUN_00517bb0 again
  // FUN_00512710 after FUN_00517ce0: "Raffineriename: %s" (272) / "wurden an %s verkauft" (374, home +0x120), 10 s
  char a[160], b[160];
  std::snprintf(a, sizeof a, catalog_.text(272).c_str(), r.name.c_str());
  std::snprintf(b, sizeof b, catalog_.text(374).c_str(), cityNameBySel(homeSelId_).c_str());
  message_ = std::string(a) + "\n" + b;
  nextMessageMs_ = 10000;
  return ri;
}

void World::repairTower(int refinery, int tower) {
  if (refinery < 0 || refinery >= int(refineries_.refineries.size())) return;
  Refinery& r = refineries_.refineries[size_t(refinery)];
  for (int k = 0; k < int(r.places.size()); ++k)
    if (r.places[size_t(k)].torpedo && tower-- == 0) {
      if (netRefineries_) refineryNet_.push_back({3, refinery, k, 1, 0});  // 0x66 FUN_004ad120, echo sets it
      else r.places[size_t(k)].damage = 0;                                  // FUN_005162a0
      break;
    }
  if (player_) rememberRefinery(refinery);
}

void World::repairUnit(int refinery, int level) {
  if (refinery < 0 || refinery >= int(refineries_.refineries.size())) return;
  Refinery& r = refineries_.refineries[size_t(refinery)];
  for (int k = 0; k < int(r.places.size()); ++k)
    if (!r.places[size_t(k)].torpedo && r.places[size_t(k)].level == level) {
      if (netRefineries_) refineryNet_.push_back({3, refinery, k, level, 0});  // 0x64 FUN_004ad0f0, echo sets it
      else r.places[size_t(k)].damage = 0;                                      // FUN_00514ca0
      break;
    }
  if (player_) rememberRefinery(refinery);
}

int World::selectedOutpostPlatform(int* outpost) const {
  // FUN_005381c0 (-> beam +0x64): the outpost platform (FUN_0051cf90 / FUN_0051cb20 over the 12 outposts) whose
  // object contains the beam point (vtable +0x1C)
  Vec3 bp;
  if (!beam_ || !beamPoint(bp)) return -1;
  for (int i = 0; i < int(outposts_.size()) && i < int(outpostPlatformInst_.size()); ++i) {
    const Outpost& o = outposts_[size_t(i)];
    for (int k = 0; k < int(o.platforms.size()) && k < int(outpostPlatformInst_[size_t(i)].size()); ++k)
      if (insideInstance(outpostPlatformInst_[size_t(i)][size_t(k)], bp)) {
        if (outpost) *outpost = i;
        return k;
      }
  }
  return -1;
}

void World::refreshOutpost(int i) {
  if (i < 0 || i >= int(outposts_.size()) || size_t(i) >= outpostPlatformInst_.size()) return;
  const Outpost& o = outposts_[size_t(i)];
  for (size_t k = 0; k < o.platforms.size() && k < outpostPlatformInst_[size_t(i)].size(); ++k) {
    Instance& in = instances_[size_t(outpostPlatformInst_[size_t(i)][k])];
    if (const Model* m = model(o.platforms[k].box ? o.platforms[k].modelBox : o.platforms[k].model)) {
      in.model = m;
      in.pos.y = groundHeight(in.pos.x, in.pos.z) - float(m->ob.minY);
    }
  }
}

std::string World::useControlBox(int city) {
  auto two = [&](int a, int b) { return catalog_.text(a) + "\n" + catalog_.text(b); };
  int ri = -1;
  if (selectedPlatform(&ri) >= 0) {  // a refinery platform is selected (DAT_00643b38): wrong unit
    int oi = -1;
    const int op = selectedOutpostPlatform(&oi);
    const RefineryPlace& rp = refineries_.refineries[size_t(ri)].places[size_t(selectedPlatform(&ri))];
    if (op < 0 || std::hypot(sub_.pos.x - rp.x, sub_.pos.z - rp.z) <
                      std::hypot(sub_.pos.x - outposts_[size_t(oi)].platforms[size_t(op)].x,
                                 sub_.pos.z - outposts_[size_t(oi)].platforms[size_t(op)].z))
      return two(336, 337);  // "Dies ist die falsche Kontrolleinheit für diese Struktur"
  }
  int oi = -1;
  const int place = selectedOutpostPlatform(&oi);
  if (place < 0) return two(236, 217);
  Outpost& o = outposts_[size_t(oi)];
  const int rc = placeControlBox(o, place, city, std::abs(sub_.speed) < 1);
  if (rc == 237) return two(237, 219);
  if (rc == 140) return two(140, 238);
  if (rc != 0) return two(236, 217);
  // FUN_00511f30: the way from 5 m ahead (FUN_005122d0) to the part point must not cross the outpost building
  // (building object vtable +0x18) -> 599/600
  if (size_t(oi) < outpostBuildingInst_.size() &&
      segmentHitsInstance(outpostBuildingInst_[size_t(oi)], launchPoint(), outpostPartPoint(oi, place)))
    return two(599, 600);
  if (netRefineries_) {  // FUN_005121f0: ask the server (0x42); the device fires with its echo (FUN_004a5c00)
    o.platforms[size_t(place)].box = 0;
    if (outpostPending_.outpost >= 0) return "";  // +0xBC: already waiting
    outpostPending_ = {oi, place, city};
    outpostNet_.push_back({0, oi, place, city, weaponDamage() / 10000, launchPoint(), launchHeading()});
    return "";
  }
  return launchControlBox(oi, place, city);
}

std::string World::launchControlBox(int oi, int place, int city) {
  Outpost& o = outposts_[size_t(oi)];
  const int dmg = weaponDamage() / 10000;
  cargo::remove(*player_, weapons::weaponBay(*player_, player_->activeWeapon));
  o.platforms[size_t(place)].box = 0;  // not yet: the box flies there first
  BoxFlight bf;
  bf.pos = launchPoint();  // FUN_005120e0: from FUN_005122d0 (5 m ahead)
  bf.dir = launchHeading();
  bf.damage = dmg;         // +0x210 = device +0x28 / 10000
  bf.outpost = oi;
  bf.place = place;
  bf.city = city;
  if (!boxModel_) boxModel_ = model("object\\remote\\contbox\\box.ob");
  boxFlights_.push_back(bf);
  return "";
}

void World::updateBoxFlights(float dt) {
  for (size_t i = 0; i < boxFlights_.size();) {
    BoxFlight& f = boxFlights_[i];
    Outpost& o = outposts_[size_t(f.outpost)];
    const Vec3 target = outpostPartPoint(f.outpost, f.place);  // FUN_0051d6f0: part +0x24..+0x2C
    if (flightStep(f.pos, target, 500, 299)) { ++i; continue; }  // FUN_0051d6f0: still flying while 299 < distance
    const Vec3 d{float(f.dir[0]), float(f.dir[1]), float(f.dir[2])};  // +0x80 (FUN_0051da00)
    const int oi = f.outpost, place = f.place, city = f.city, fdamage = f.damage;
    const Vec3 fpos = f.pos;
    const bool copy = f.copy;
    boxFlights_.erase(boxFlights_.begin() + long(i));
    if (copy) continue;  // another player's box: his client reports it
    if (netRefineries_) {  // FUN_0051d8c0 online: 0x44, the server sets it (0x44 to all) or it is lost (0x45)
      outpostNet_.push_back({1, oi, place, city, fdamage, fpos, {}});
      continue;
    }
    if (o.platforms[size_t(place)].box != 0) {
      // FUN_0051da00: platform taken meanwhile -> a new CITY_n_CONTROL_BOX (+0x214) with the damage +0x210 * 10000
      // drops 1 m back against the horizontal flight direction (FUN_00521e90, no message)
      dropDevice("CITY_" + std::to_string(city) + "_CONTROL_BOX", fpos, d, 100.0f, 0.0f, 100, fdamage * 10000);
      continue;
    }
    o.platforms[size_t(place)].box = city;  // FUN_0051bc50
    const std::string msg = controlBoxPlaced(oi);
    if (!msg.empty()) { message_ = msg; nextMessageMs_ = 5000; }  // FUN_0051d8c0: FUN_0043a880(1, 5000, ..)
  }
}

std::string World::controlBoxPlaced(int oi) {
  Outpost& o = outposts_[size_t(oi)];
  refreshOutpost(oi);
  if (player_) {  // savegame
    Player::OutpostState st{oi, {}};
    for (const OutpostPart& p : o.platforms) st.boxes.push_back(p.box);
    auto& v = player_->outposts;
    auto it = std::find_if(v.begin(), v.end(), [&](const Player::OutpostState& x) { return x.index == oi; });
    if (it != v.end()) *it = st; else v.push_back(st);
  }
  // FUN_0051d8c0: owner recomputed (FUN_0051cbb0); with an owner "%s %s" (city, text 281 "außen") +
  // kind (FUN_0051cca0: 47 / 282 / 283) "ist aktiviert" (239)
  if (const int own = sarac::outpostOwner(o)) {
    const int kindText = o.kind == Outpost::SupplyShop ? 47 : o.kind == Outpost::Repair ? 282 : 283;
    return cityNameBySel(own) + " " + catalog_.text(281) + " " + catalog_.text(kindText) + " " +
           catalog_.text(239);
  }
  return "";
}

Vec3 World::outpostDockPoint(int i, int k) const {
  return instances_[size_t(outpostBuildingInst_[size_t(i)])].docks[size_t(k)];  // FUN_0051b130 (+0x44)
}

void World::undockOutpost(int i) {
  // FUN_004c0ad0 -> FUN_0051b210(.., 0) like the cities: in front of the gate the SARAC docked at
  if (i < 0 || i >= int(outposts_.size()) || size_t(i) >= outpostBuildingInst_.size()) return;
  const int inst = outpostBuildingInst_[size_t(i)];
  const int gate = dock_.inst == inst && dock_.gate >= 0 ? dock_.gate : 0;
  dock_ = DockRun{};
  leaveGate(inst, gate);
  outpostWarned_ = i;  // no message right after leaving
}

void World::setNavPoint(float x, float z, int heightM) {
  navX_ = x;
  navZ_ = z;
  navHeightM_ = std::clamp(heightM, 1, 999);
  navSet_ = true;  // FUN_004c5830: +0x308 = +0x30C = 1, phase 1, quick stop off
  autopilot_ = true;
  sub_.apPhase = 1;
  // AUTOPILO.DLG: target y = ground height at the point + height (DAT_00643154), FUN_004c5830(x, y, z)
  apEnv_.target[0] = int(x);
  apEnv_.target[1] = int(groundHeight(x, z)) + navHeightM_ * 100;
  apEnv_.target[2] = int(z);
  // FUN_004799a0 after AUTOPILO.DLG: autopilot on during silent running -> FUN_004bdca0 + FUN_004c3ec0(0)
  if (silentBlocks()) autopilotOff(0);
}

bool World::addCamera(const std::string& name) {
  if (!player_ || name.empty()) return false;
  for (const Player::Camera& c : player_->cameras)
    if (c.name == name) return false;  // FUN_004d60b0: existing name -> refresh only (text 389 in the network path)
  // FUN_004b3c70 from the PHOTO handler: position = SARAC +0x74 + (0, 500, 0) in world space (FUN_00407380 /
  // FUN_00407460), rows = the SARAC's forward +0x80, up +0x8C, side +0x98 (with its roll)
  Player::Camera c;
  c.name = name;
  c.x = sub_.pos.x;
  c.y = sub_.pos.y + 500.0f;
  c.z = sub_.pos.z;
  c.yaw = sub_.yaw;
  c.pitch = sub_.pitch;
  for (int k = 0; k < 3; ++k) { c.f[k] = sub_.fwdRow()[k]; c.u[k] = sub_.upRow()[k]; c.s[k] = sub_.sideRow()[k]; }
  player_->cameras.push_back(c);
  if (netRefineries_) cameraNet_.push_back({true, c});
  return true;
}

void World::deleteCamera(int index) {
  if (!player_ || index < 0 || index >= int(player_->cameras.size())) return;
  if (netRefineries_) cameraNet_.push_back({false, player_->cameras[size_t(index)]});
  player_->cameras.erase(player_->cameras.begin() + index);
  if (photoCam_ == index) { photoCam_ = -1; if (view_ == View::Photo) view_ = View::Cockpit; }
}

void World::viewCamera(int index) {
  if (!player_ || index < 0 || index >= int(player_->cameras.size())) return;
  photoCam_ = index;
  view_ = View::Photo;
  resetPhotoView();  // FUN_004d8840: both copies from the stored camera
  updateCamera();
}

void World::resetPhotoView() {
  photoLastMs_ = 0;
  if (!player_ || photoCam_ < 0 || photoCam_ >= int(player_->cameras.size())) return;
  const Player::Camera& c = player_->cameras[size_t(photoCam_)];
  for (int k = 0; k < 3; ++k) { photoF_[k] = c.f[k]; photoU_[k] = c.u[k]; photoS_[k] = c.s[k]; }
}

// FUN_004b4410 (left) / FUN_004b44b0 (right): forward -/+= side * t >> 10, side = n(up x forward), forward = n(side x
// up); FUN_004b4550 (up) / FUN_004b45f0 (down): forward +/-= up * t >> 10, up = n(forward x side), forward = n(side x up)
// (FUN_00553370: dest = n(a x b)); t = DAT_00640e74 - DAT_00642a68 (0 for the first event), then DAT_00642a68 = now
void World::photoKey(PhotoKey k) {
  const int t = photoLastMs_ != 0 ? int(clockMs_ - photoLastMs_) : 0;
  const int* by = (k == PhotoLeft || k == PhotoRight) ? photoS_ : photoU_;
  const int sg = (k == PhotoRight || k == PhotoUp) ? 1 : -1;
  for (int i = 0; i < 3; ++i) photoF_[i] += sg * ((by[i] * t) >> 10);
  if (k == PhotoLeft || k == PhotoRight) fx::cross1024(photoU_, photoF_, photoS_);
  else fx::cross1024(photoF_, photoS_, photoU_);
  fx::cross1024(photoS_, photoU_, photoF_);
  photoLastMs_ = clockMs_ != 0 ? clockMs_ : 1;
  updateCamera();
}

int World::teleportPadEntered() {
  int pad = -1;
  if (!destroyed() && !combat_)  // FUN_004c00e0: not in the combat modes
    for (size_t i = 0; i < teleportPads_.size(); ++i) {
      const Vec3 d = teleportPads_[i] - sub_.pos;
      if (d.x * d.x + d.y * d.y + d.z * d.z < 1000.0f * 1000.0f) { pad = int(i); break; }
    }
  if (pad < 0) { onPad_ = false; return -1; }
  if (onPad_) return -1;
  onPad_ = true;
  if (towing_) {  // +0x394: "Teleporternutzung nicht möglich" / "beim Abschleppen"
    message_ = catalog_.text(113) + "\n" + catalog_.text(114);
    nextMessageMs_ = 3000;
    return -1;
  }
  sub_.resetMotion();  // FUN_004bc9f0
  return pad;
}

void World::teleportTo(float x, float z, int heightM) {
  particlesReset_ = true;  // FUN_004c2e70: DAT_00643c84 = 1 (with particles)
  if (autopilot_) autopilotOff(0);
  // FUN_004c2e70(pos, 1): the target height comes from the chosen point; a target closer than 50000 cm to a city
  // rectangle (DAT_00639700: corner, width, depth) is moved to the nearest side + 50000 (x/z only, y kept)
  const float y = groundHeight(x, z) + float(heightM) * 100.0f;
  for (const City& ci : cities_) {
    const float cx = cellToWorldX(float(ci.cellX)), cz = cellToWorldZ(float(ci.cellZ));
    const float w = float(ci.cellDX) * terrain_->cellSize, d = float(ci.cellDZ) * terrain_->cellSize;
    if (!(cx - 50000 < x && x < cx + w + 50000 && cz - 50000 < z && z < cz + d + 50000)) continue;
    const float dist[4] = {std::fabs(x - cx), std::fabs(x - w - cx), std::fabs(z - cz), std::fabs(z - d - cz)};
    int k = 0;
    for (int i = 1; i < 4; ++i)
      if (dist[i] < dist[k]) k = i;
    if (k == 0) x = cx - 50000;
    else if (k == 1) x = cx + w + 50000;
    else if (k == 2) z = cz - 50000;
    else z = cz + d + 50000;
    break;
  }
  sub_.pos = {x, y, z};
  sub_.resetMotion();
  attackedCities_ = 0;  // FUN_004c2e70 -> FUN_00521e70: the outpost gun flags are cleared
  onPad_ = false;
  message_ = catalog_.text(214);  // "Teleportiere": FUN_0043a880(1, 5000, text 214) - 5 s
  nextMessageMs_ = 5000;
  teleportArrived_ = true;  // +0x3E4: cross-fade and TELEPORT in the frame function (platform)
  if (ffOption_) { ffStopAll(); ffCmd(0x20, 1); }  // FUN_004c4720 + effect 0x20 (stopped at the end of the fade)
  // FUN_004c2e70 also ends the autopilot without message (FUN_004c3ec0(0)) and clears the outpost-gun flags
  // +0x17C..+0x18C (FUN_00521e70; recomputed every tick by FUN_004c39f0, here evaluated per tick anyway)
  updateCamera();
}

void World::toggleAutopilot() {  // FUN_004c3f90(1)
  if (autopilot_) { autopilotOff(1); return; }
  if (!navSet_) { message_ = catalog_.text(277); return; }  // "Navigationspunkt nicht bestimmt"
  if (silentBlocks()) return;  // FUN_004bdca0
  autopilot_ = true;
  sub_.apPhase = 1;
  message_ = catalog_.text(278);  // "Autopilot eingeschaltet"
}

// Player vtable +0x70 FUN_004bac10 (0x4b9247): without smoke (+0x1F8 <= 0) a running effect 4 stops (bit 4 of
// +0x44B). FUN_004bbd50(contact) (0x4b924d, option and device): v = |speed * 36 / 1000| (max 100): 1 below 60 (off at
// 0 or above 60), 2 above 89 (off at 61..89); 0x10 while the tick had contact (not in the dormant mode); hull
// health h = 100 - damage % (FUN_004bfa90): 4 at 25..49, 8 below 25; depth +0x214: 4 at 4000..4500 m, 8 from 4500 m.
void World::ffTick(bool contact, int speed) {
  if (smokeMs_ <= 0 && ffOption_ && (ffFlags_ & 4)) { ffCmd(4, 2); ffFlags_ &= ~4; }
  if (!ffOption_ || !ffDevice_) return;
  int v = std::abs(speed * 0x24 / 1000);
  if (v > 100) v = 100;
  auto start = [&](int b) { ffCmd(uint32_t(b), 1); ffFlags_ |= b; };
  auto stop = [&](int b) { ffCmd(uint32_t(b), 2); ffFlags_ &= ~b; };
  if (!(ffFlags_ & 1) && v < 0x3c) start(1);
  if ((ffFlags_ & 1) && (v == 0 || v > 0x3c)) stop(1);
  if (!(ffFlags_ & 2) && v > 0x59) start(2);
  if ((ffFlags_ & 2) && v < 0x5a && v > 0x3c) stop(2);
  const bool dormant = dormantMs_ >= 0 && dormantState_ != 0;  // DAT_00643be4
  if (!(ffFlags_ & 0x10) && contact && !dormant) start(0x10);
  if ((ffFlags_ & 0x10) && !contact) stop(0x10);
  const int h = lifePercent();  // FUN_004bfa90
  if (!(ffFlags_ & 4) && h > 0x18 && h < 0x32) start(4);
  if ((ffFlags_ & 4) && (h < 0x19 || h > 0x32)) stop(4);
  if (!(ffFlags_ & 8) && h < 0x19) start(8);
  if ((ffFlags_ & 8) && h > 0x18) stop(8);
  const int d = depth();
  if (!(ffFlags_ & 4) && d > 399999 && d < 0x6ddd1) start(4);
  if ((ffFlags_ & 4) && d < 400000) stop(4);
  if (!(ffFlags_ & 8) && d > 449999) start(8);
  if ((ffFlags_ & 8) && d < 450000 && d > 399999) stop(8);
}

void World::dockRefinery() {
  sub_.resetMotion();  // FUN_004bc9f0
  // (the DOCKING sound FUN_00459590(EDX 0xB) of 0x4b780e is cut by the screen change at once; the platform plays
  // DOCKON on entering the refinery as before)
  if (ffOption_) { ffStopAll(); ffCmd(0x40, 1); }
}

// FUN_004624a9 (POV part, per player tick; here per frame - the POV only acts on a change): a new POV angle (not in
// the remote camera view 0xC, no dialog FUN_00430ef0(0x620070)) saves the view at the first press (DAT_00635180)
// and switches with FUN_00458b40: 0 -> 8 up, 90 -> 7 starboard, 180 -> 6 aft, 270 -> 5 port, -1 -> the saved view.
// The axes go to the player tick (Submarine::joyTick); the throttle target only on a change (FUN_00462749).
void World::joystickFrame(const joy::Raw& raw, const joy::Calib& c, const JoyOptions& o, bool dialogOpen) {
  sub_.joy.stick = sub_.joy.rudder = false;
  if (raw.ok) joyRaw_ = raw;  // rudder and throttle read the last polled values (DAT_0063a328 / a2e4)
  const joy::Derived d = joy::derive(c);
  if (o.stick && raw.ok) {  // DAT_00635198 (FUN_0048d7c0 in Movers_Tick FUN_00533d40)
    if (raw.pov != joyPovPrev_ && view_ != View::Photo && !dialogOpen) {
      if (raw.pov >= 0 && joyPovPrev_ == -1) joyPovSaved_ = view_;
      static const View kPov[9] = {View::Cockpit, View::Cockpit, View::Cockpit, View::Cockpit, View::Cockpit,
                                   View::Port, View::Aft, View::Starboard, View::Up};
      const int v = joy::povView(raw.pov);
      if (v < 0) setView(joyPovSaved_);
      else if (v > 0) setView(kPov[v]);
      joyPovPrev_ = raw.pov;
    }
    sub_.joy.stick = true;
    sub_.joy.x = joy::stickAxis(raw.x, c.xC, d.dead, d.sxNeg, d.sxPos);
    sub_.joy.y = joy::stickAxis(raw.y, c.yC, d.dead, d.syNeg, d.syPos);  // the X deadzone a340 (asm 0x4625c8)
  }
  if (o.rudder) {
    sub_.joy.rudder = true;
    sub_.joy.r = joy::rudderAxis(joyRaw_.r, c, d);
  }
  int t = 0;
  if (o.throttle && joy::throttleTarget(joyRaw_.z, c, d, joyThrottleLast_, t)) sub_.joy.throttle = t;
}

void World::autopilotOff(int reason) {  // FUN_004c3ec0
  if (autopilot_) {  // FUN_0043a880(1, 5000, ..) asm 0x4c3f05
    if (reason == 1) message_ = catalog_.text(167);
    else if (reason == 2) message_ = catalog_.text(397);
    if (reason == 1 || reason == 2) nextMessageMs_ = 5000;
  }
  autopilot_ = false;
  sub_.apPhase = 0;
  for (SubAction a : {SubAction::YawLeft, SubAction::YawRight, SubAction::Sink, SubAction::Climb, SubAction::ThrottleUp})
    sub_.setAction(a, false);
}

void World::updateAutopilot() {
  // FUN_004c0fb0 runs in Submarine::tick; when it reached the target (phase 6 at the height, or lifted by the ground)
  // it called FUN_004c3f20(2): text 397 "Autopilot-Navigationspunkt erreicht" for 5000 ms (FUN_004c3ec0 ->
  // FUN_0043a880(1, 5000, ..)), +0x30C / +0x310 = 0 and the point is cleared (+0x308 = 0)
  if (sub_.apEnded == 2 && autopilot_) {
    message_ = catalog_.text(397);
    nextMessageMs_ = 5000;
    autopilot_ = false;
    navSet_ = false;
    sub_.apEnded = 0;
  }
  if (!autopilot_) sub_.apPhase = 0;
}

void World::apObstacleList(std::vector<ApObstacle>& out) const {
  // FUN_0054b580 walks the cells under the three 15000-cm rays: the solid FACETED_OBJECTs (vtable +0x24 != 0) of the
  // cell lists - city / outpost / refinery objects, BigObject ground objects, debris (OBJECT_PIECE type 0,
  // SUBMARINE_PIECE 0x270F in the list DAT_00643bcc) - but not the movers of DAT_006439b8 with type >= 10000
  // (FUN_00533290: MAAT 0x271E, TRANSPORT_SHIP 0x2724, ANIMAL_OBJECT 0x2719). Objects that no ray can reach (plan
  // distance > 15000 + both radii) are left out here; the ray test itself is Submarine::apObstacles
  const Vec3 c = sub_.pos;
  const float reach = 15000.0f + float(sub_.radius());
  auto add = [&](const Instance& in, const int box[6], int radius) {
    const float dx = in.pos.x - c.x, dz = in.pos.z - c.z;
    if (std::sqrt(dx * dx + dz * dz) > reach + float(radius)) return;
    ApObstacle o{};
    o.pos[0] = int(std::lround(in.pos.x));
    o.pos[1] = int(std::lround(in.pos.y));
    o.pos[2] = int(std::lround(in.pos.z));
    const Vec3 sd = in.full ? in.ax : Vec3{in.m00, 0, in.m20};
    const Vec3 up = in.full ? in.ay : Vec3{0, 1, 0};
    const Vec3 fw = in.full ? in.az : Vec3{in.m02, 0, in.m22};
    const Vec3* rows[3] = {&sd, &up, &fw};
    int* dst[3] = {o.side, o.up, o.fwd};
    for (int r = 0; r < 3; ++r) {
      dst[r][0] = int(std::lround(rows[r]->x * 1024));
      dst[r][1] = int(std::lround(rows[r]->y * 1024));
      dst[r][2] = int(std::lround(rows[r]->z * 1024));
    }
    for (int k = 0; k < 6; ++k) o.box[k] = box[k];
    out.push_back(o);
  };
  auto modelBox = [](const ObModel& b, int bx[6]) {
    bx[0] = b.maxX; bx[1] = b.minX; bx[2] = b.maxY; bx[3] = b.minY; bx[4] = b.maxZ; bx[5] = b.minZ;
  };
  int box[6];
  for (const Instance& in : instances_) {
    if (!in.model) continue;
    modelBox(in.model->ob, box);
    add(in, box, in.model->ob.radius);
  }
  if (terrain_) {
    std::vector<Spawn> sp;
    spawnsNear(sp, 15000 / terrain_->cellSize + 2, true, &c);
    for (const Spawn& s : sp) {
      if (!s.item || s.item->placeKind != "BigObject" || !s.model) continue;
      modelBox(s.model->ob, box);
      add(spawnInstance(s), box, s.model->ob.radius);
    }
  }
  for (const Debris& d : debris_) {
    if (d.pts.empty()) continue;
    int b[6] = {INT32_MIN, INT32_MAX, INT32_MIN, INT32_MAX, INT32_MIN, INT32_MAX};
    int r = 0;
    for (const auto& q : d.pts) {
      b[0] = std::max(b[0], q[0]); b[1] = std::min(b[1], q[0]);
      b[2] = std::max(b[2], q[1]); b[3] = std::min(b[3], q[1]);
      b[4] = std::max(b[4], q[2]); b[5] = std::min(b[5], q[2]);
      r = std::max(r, fx::length3(q[0], q[1], q[2]));
    }
    Instance in{nullptr, {float(d.pos[0]), float(d.pos[1]), float(d.pos[2])}, 1, 0, 0, 1};
    in.full = true;
    in.ax = Vec3{float(d.side[0]), float(d.side[1]), float(d.side[2])} * (1.0f / 1024);
    in.ay = Vec3{float(d.up[0]), float(d.up[1]), float(d.up[2])} * (1.0f / 1024);
    in.az = Vec3{float(d.dir[0]), float(d.dir[1]), float(d.dir[2])} * (1.0f / 1024);
    add(in, b, r);
  }
}

}  // namespace sarac
