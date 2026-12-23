// World (game/world.h), online: own reports, weapon copies, rams, docking, hits and other submarines.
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

RemoteReport World::ownReport() const {
  RemoteReport r;
  r.pos = sub_.pos;
  r.vel = sub_.velocity();
  r.yaw = sub_.yaw;
  r.pitch = sub_.pitch;
  r.roll = sub_.roll;
  r.shipClass = shipClass_;
  r.noise = sensorValues().noise;  // Net_BuildOwnStatus: +0x178
  r.quiet = artFlags_.sonar;       // byte +0x12 bit 0: +0x400 (sonar artifact)
  r.jammer = jamming_;             // byte +0x14 bit 7: DAT_00603b60 != 0
  r.dockDevice = dockDevice_;      // bit 6: +0x28C
  r.capsule = inCapsule();         // bit 7: +0x388
  r.throttle = sub_.throttlePercent() != 0;  // byte +0x10 bits 0..6: +0x15C + 10
  r.throttlePct = sub_.throttlePercent();    // v47: the value itself, as the original sends it
  r.light = lightMode_;                      // +0x210 (energy 0.1 / 0.05 / 0 per minute)
  r.silent = silentRunning_;                 // v48: the server computes the noise (sensor_rules.h)
  r.relief = reliefActive();
  r.autopilot = autopilot_;                  // v50: the server's crash check
  r.towedBy = towedBy_;            // byte +0x10 bit 7 and +0x1D: the tower's station (+0x1BC +0x20E)
  // the other artifact bits (+0x404..+0x41C), the damper (+7 bit 28) and the engines (+0x19C)
  r.sight = artFlags_.sight;
  r.copy = artFlags_.copy;
  r.shield = artFlags_.shield;
  r.blind = artFlags_.blind;
  r.chaff = artFlags_.chaff;
  r.damper = artFlags_.damper;
  r.engine = sub_.engines;
  r.turning = sub_.turning;  // Player +0x1A8 (FUN_004bda90) -> proxy +0x1A8: turning sound code 4 at the others
  r.guns = gunCities();  // byte +0x13 bits 4..7: +0x17C..+0x188 (FUN_004c39f0), +0x18C is set by the receiver
  // Movers_Tick -> vtable +0x5C Weapon_NetStepInfo FUN_00521820: every own moving weapon with a type number, at most
  // 12 (FUN_004ab140 refuses the rest: "Too many weapons in stepInfo packet")
  const auto add = [&](uint8_t type, uint8_t id, const Vec3& p, const Vec3& d, int sp, int mx, float roll = 0) {
    if (r.weapons.size() < kMaxWeaponSteps) r.weapons.push_back({type, id, p, d, sp, mx, roll});
  };
  // the entry carries the rows +0x80 / +0x98 (FUN_00576097); the side row as its turn about the direction
  for (const Torpedo& t : torpedoes_)
    if (t.netId && t.police < 0)
      add(t.netType, t.netId, t.pos, t.dir, t.speed, t.maxSpeed,
          t.rows ? rollOfRows(t.dir, Vec3{float(t.sI[0]), float(t.sI[1]), float(t.sI[2])} * (1.0f / 1024)) : 0.0f);
  if (net_ && net_->netId)  // package 0x0E (FUN_005235d0) in flight, then the net 0x0F (FUN_00523b00); **assumption** A215
    add(net_->phase < 0 ? 0x0E : 0x0F, net_->netId, net_->pos, net_->dir, net_->phase < 0 ? net_->speed : 0,
        net_->phase < 0 ? net_->maxSpeed : 0);
  // the kingpin (vtable +0x5C FUN_00525a50 -> Net_StatusAddKingpin, entry 0xFF): the tow target DAT_00643994 +0x20E
  if (kingpin_.on && kingpin_.netId) {
    KingpinStep k;
    k.id = kingpin_.netId;
    k.target = towTarget_;
    k.speed = kingpin_.speed;
    k.dist = kingpin_.dist;
    for (int i = 0; i < 3; ++i) {
      k.fwd[i] = kingpin_.dir[i];
      k.side[i] = kingpin_.side[i];
    }
    r.kingpin = k;
  }
  return r;
}

// Copies of foreign weapons (FUN_004a28a0 loop over the stepInfo entries): found by station, type and running number
// (FUN_00533b60) or created (FUN_00534fa0); position and direction from the entry, the time since the report is caught
// up with the copy's own ticks (Movers_Tick: now - report time, at most 3000 ms), +0xBC(0) shows it again. A copy missing
// from a newer report keeps flying (FUN_004a28a0 removes none) until 0x0F (remoteWeaponEnded) or its owner is gone (0x01;
// OpenSARAC: the owner no longer reports). Own (A215): kCopyLostMs without an entry ends it as well.
void World::ownerLeft(uint16_t station) {
  std::erase_if(weaponCopies_, [&](const WeaponCopy& c) {
    if (c.station != station) return false;
    explodeCopy(c, c.pos);
    return true;
  });
  std::erase_if(kingpinCopies_, [&](const KingpinCopy& c) { return c.station == station; });
  weaponNet_.erase(station);
}

void World::clearRemoteWeapons() {
  weaponCopies_.clear();
  kingpinCopies_.clear();
  weaponNet_.clear();
}

void World::syncRemoteWeapons(const std::vector<RemoteWeapons>& reports) {
  // A215: an owner who only stopped reporting (out of sight, 4000 ms without a report - A209) is no 0x01:
  // his copies fly on until their 0x0F (relayed to every receiver of their entries), and one without entries for
  // kCopyLostMs ends silently; the explosion belongs to ownerLeft
  std::erase_if(weaponCopies_, [&](const WeaponCopy& c) { return clockMs_ - c.seenMs > kCopyLostMs; });
  std::erase_if(kingpinCopies_, [&](const KingpinCopy& c) {
    return std::none_of(reports.begin(), reports.end(), [&](const RemoteWeapons& r) { return r.station == c.station; });
  });
  for (auto it = weaponNet_.begin(); it != weaponNet_.end();)
    it = std::any_of(reports.begin(), reports.end(), [&](const RemoteWeapons& r) { return r.station == it->first; })
             ? std::next(it)
             : weaponNet_.erase(it);
  for (const RemoteWeapons& r : reports) {
    auto [nt, fresh] = weaponNet_.try_emplace(r.station, r.netTime);
    if (!fresh && r.netTime <= nt->second) continue;
    nt->second = r.netTime;
    for (const WeaponStep& s : r.steps) {
      auto c = std::find_if(weaponCopies_.begin(), weaponCopies_.end(), [&](const WeaponCopy& w) {
        return w.station == r.station && w.type == s.type && w.id == s.id;
      });
      if (c == weaponCopies_.end()) {
        WeaponCopy w;
        w.station = r.station;
        w.type = s.type;
        w.id = s.id;
        // FUN_00534fa0: torpedo.ob (1, 0x13), heavy.ob (2), harpoon.ob (3), packnet.ob (0x0E), net.ob (0x0F)
        w.model = model(s.type == 2 ? "object\\weapon\\heavtorp\\heavy.ob"
                        : s.type == 3 ? "object\\weapon\\harpoon\\harpoon.ob"
                        : s.type == 0x0E ? "object\\weapon\\net\\packnet.ob"
                        : s.type == 0x0F ? "object\\weapon\\net\\net.ob"
                                         : "object\\weapon\\torpedo\\torpedo.ob");
        for (const LaunchMark& lm : launchMarks_)
          if (lm.station == w.station && lm.type == w.type && lm.id == w.id) {
            w.launched = true;
            w.aimed = lm.aimed;
            w.stealth = lm.stealth;
          }
        // A215: the package copy FUN_0052a0e0 starts with +0x154 = 0 (FUN_00525b40) and +0x158 = 2000;
        // FUN_004a28a0 never sets its speed, so the reported values do not reach it
        if (w.type == 0x0E) {
          w.speed = 0;
          w.maxSpeed = kPackageCopyMaxSpeed;
        }
        weaponCopies_.push_back(w);
        c = weaponCopies_.end() - 1;
      }
      c->pos = s.pos;
      c->dir = s.dir;
      c->roll = s.roll;  // the side row +0x98 of the entry (FUN_004a28a0)
      if (c->type != 0x0E) {
        c->speed = s.speed;
        c->maxSpeed = s.maxSpeed;
      }
      c->hidden = false;
      c->seenMs = clockMs_;
      bool alive = true;
      for (int ms = std::min(r.ageMs, 3000); alive && ms >= 20; ms -= 20) alive = weaponCopyTick(*c);
      if (!alive) weaponCopies_.erase(c);
    }
    // entry 0xFF (FUN_004a28a0 at 0x4a2a28): the copy of the owner's kingpin found (FUN_00533b60(0x4E29)) or made
    // (FUN_00529030 with the distance); speed, distance, rows +0x80 / +0x98 (+0x8C = their cross product, FUN_00553370),
    // tow target +0x230, then placed (FUN_005290e0)
    auto kc = std::find_if(kingpinCopies_.begin(), kingpinCopies_.end(),
                           [&](const KingpinCopy& k) { return k.station == r.station; });
    if (!r.kingpin) {
      if (kc != kingpinCopies_.end()) kingpinCopies_.erase(kc);
      continue;
    }
    if (kc == kingpinCopies_.end() || kc->id != r.kingpin->id) {
      if (kc != kingpinCopies_.end()) kingpinCopies_.erase(kc);
      if (!kingpinModel_) kingpinModel_ = model("object\\weapon\\kingpin\\kingpin.ob");
      KingpinCopy k;
      k.station = r.station;
      k.moves = newMoves(kingpinModel_);
      kingpinCopies_.push_back(k);
      kc = kingpinCopies_.end() - 1;
    }
    const KingpinStep& ks = *r.kingpin;
    kc->id = ks.id;
    kc->target = ks.target;
    kc->speed = ks.speed;
    kc->dist = ks.dist;
    for (int i = 0; i < 3; ++i) {
      kc->fwd[i] = ks.fwd[i];
      kc->side[i] = ks.side[i];
    }
    crossNormalized(kc->fwd, kc->side, kc->up);
    for (int ms = std::min(r.ageMs, 3000); ms >= 20; ms -= 20) kingpinCopyTick(*kc);
    kingpinCopyPlace(*kc);
  }
}

// FUN_00553370: n(a x b), 1024 long
void World::crossNormalized(const int a[3], const int b[3], int out[3]) {
  const double c[3] = {double(a[1]) * b[2] - double(a[2]) * b[1], double(a[2]) * b[0] - double(a[0]) * b[2],
                       double(a[0]) * b[1] - double(a[1]) * b[0]};
  const double l = std::sqrt(c[0] * c[0] + c[1] * c[1] + c[2] * c[2]);
  for (int i = 0; i < 3; ++i) out[i] = l > 0 ? int(std::lround(c[i] * 1024 / l)) : 0;
}

// FUN_00529330 without a tow target: speed +-5 (DAT_005daddc) up to +-1000 (+0x158, the sign kept), distance += mean
// speed * 20 / 1000, then placed. The original never removes a copy here (the owner's report does).
void World::kingpinCopyTick(KingpinCopy& k) {
  if (k.target) return;  // hanging at the tow target: placed only
  const int v = k.speed;
  if (v > 0 && v < 1000) k.speed = std::min(1000, v + 5);
  else if (v < 0 && v > -1000) k.speed = std::max(-1000, v - 5);
  k.dist += ((k.speed + v) / 2) * 20 / 1000;
}

// FUN_005290e0: position = owner - up * distance >> 10. With a tow target (FUN_00529330): on top of the target (its up
// row * (box top +0xC0 + 50 + kingpin +0xC4) >> 10), the rows turned towards the owner (+0x8C = n(owner - kingpin),
// FUN_00553370 for the others), distance = |owner - kingpin|; the own SARAC as the target only while the speed is 0.
// The cable: MovedThing 1 to distance - box top - 200.
void World::kingpinCopyPlace(KingpinCopy& k) {
  const RemoteSubs::View* owner = nullptr;
  for (const RemoteSubs::View& v : remote_)
    if (v.station == k.station) owner = &v;
  k.shown = owner != nullptr;
  if (!owner) return;
  const int o[3] = {int(owner->pos.x), int(owner->pos.y), int(owner->pos.z)};
  bool hanging = false;
  if (k.target) {
    int tp[3], tup[3], top = 0;
    bool found = false;
    if (k.target == ownStation_ && k.speed == 0) {
      const int* u = sub_.upRow();
      for (int i = 0; i < 3; ++i) { tp[i] = int((&sub_.pos.x)[i]); tup[i] = u[i]; }
      if (const Model* m = remoteModel(shipClass_)) top = m->ob.maxY;
      found = true;
    } else if (k.target != ownStation_) {
      for (const RemoteSubs::View& v : remote_)
        if (v.station == k.target) {
          int sd[3], fw[3];
          subAxesRad(v.yaw, v.pitch, v.roll, sd, tup, fw);
          for (int i = 0; i < 3; ++i) tp[i] = int((&v.pos.x)[i]);
          if (const Model* m = remoteModel(v.shipClass)) top = m->ob.maxY;
          found = true;
        }
    }
    if (found) {
      const int h = top + 50 + (kingpinModel_ ? kingpinModel_->ob.minY : 0);
      for (int i = 0; i < 3; ++i) (&k.pos.x)[i] = float(tp[i] + ((tup[i] * h) >> 10));
      const double d[3] = {o[0] - double(k.pos.x), o[1] - double(k.pos.y), o[2] - double(k.pos.z)};
      const double l = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
      if (l > 0) {
        for (int i = 0; i < 3; ++i) k.up[i] = int(std::lround(d[i] * 1024 / l));
        crossNormalized(k.up, k.fwd, k.side);
        crossNormalized(k.side, k.up, k.fwd);
      }
      k.dist = int(l);
      hanging = true;
    }
  }
  if (!hanging)
    for (int i = 0; i < 3; ++i) (&k.pos.x)[i] = float(o[i] - ((k.up[i] * k.dist) >> 10));
  if (k.moves && kingpinModel_)
    k.moves->set(kingpinModel_->ob, 1, k.dist - kingpinModel_->ob.maxY - 200, 0, 0, uint32_t(clockMs_));
}

// FUN_0052a550 (20 ms, asm checked with the decompile): without the owner's proxy (DAT_00641808[station - 1]) nothing;
// first tick: +0x234 = |net - (owner + forward * 500 >> 10 - up * 100 >> 10)|; phase 0: 500 ms, then the rings unfold
// (phase 1, t = 0); phase 1: t += 20, after 4000 ms phase 2; phase 2: speed += 40 up to 1000, distance -= speed * 20 /
// 1000, below 301 -> 300 and phase 3 (t = 0); phase 3: folding, at 3500 ms phase 4 (radius 0). The same numbers as the
// own net (updateNet); the copy only shows the net, its place still comes from the owner's reports.
void World::netCopyPhase(WeaponCopy& c) const {
  const RemoteSubs::View* o = nullptr;
  for (const RemoteSubs::View& v : remote_)
    if (v.station == c.station) o = &v;
  if (!o) return;
  if (c.netDist == 0) {
    int sd[3], up[3], fw[3];
    subAxesRad(o->yaw, o->pitch, o->roll, sd, up, fw);
    const double f[3] = {double(int(o->pos.x) + ((fw[0] * 500) >> 10) - ((up[0] * 100) >> 10)),
                         double(int(o->pos.y) + ((fw[1] * 500) >> 10) - ((up[1] * 100) >> 10)),
                         double(int(o->pos.z) + ((fw[2] * 500) >> 10) - ((up[2] * 100) >> 10))};
    c.netDist = int(std::sqrt((c.pos.x - f[0]) * (c.pos.x - f[0]) + (c.pos.y - f[1]) * (c.pos.y - f[1]) +
                              (c.pos.z - f[2]) * (c.pos.z - f[2])));
  }
  switch (c.netPhase) {
    case 0:
      if (c.netT == 500) {
        c.netT = 0;
        c.netPhase = 1;
      } else {
        c.netT += 20;
      }
      break;
    case 1:
      c.netT += 20;
      if (c.netT > 4000) c.netPhase = 2;
      break;
    case 2:
      if (c.netSpeed < 1000) c.netSpeed += 40;  // +0x158 = 1000 (FUN_0052a4a0)
      c.netDist += -c.netSpeed * 20 / 1000;
      if (c.netDist < 301) {
        c.netDist = 300;
        c.netT = 0;
        c.netPhase = 3;
      }
      break;
    case 3:
      if (c.netT == 3500) c.netPhase = 4;
      c.netT += 20;
      break;
    default:
      break;
  }
}

// FUN_00529840 (torpedoes 1/2/0x13) and the harpoon FUN_00528e70: speed +10 (harpoon +40, 0x28) per 20 ms tick up to
// the maximum, moved by the mean speed along +0x80. A contact (Object_CollideObjects FUN_0054a240) with an object other
// than the owner's proxy (DAT_00641808[station - 1]; +0x228 = 1 from FUN_00528d20) hides it (+0x224 = 1, vtable +0xBC
// FUN_0052cf80) until the next entry. The ground is no object: the copy flies on until 0x0F. its ten box
// points (weaponCopyTouches). The torpedo copy's bubble trail (FUN_00529840 after
// the collision: +0x22C += 20, from 100 ms and not hidden a cloud.bi at pos + dir * (box minZ +0xCC - 100) >> 10, the
// same FUN_0052c120(.., 200 ms, light 0, rise 500, size 70) as the own torpedo). The package copy FUN_0052a140 has no
// movement of its own: without the owner's proxy it is gone (return 0); else speed +40 while below +0x158 (no clamp),
// +0x22C += speed * 20 / 1000 and its place = the owner's front point (pos + forward * 500 >> 10 - up * 100 >> 10) +
// its direction * +0x22C >> 10 - every tick overwrites the reported place (FUN_004a28a0 sets only +0x74 / the rows).
bool World::weaponCopyTick(WeaponCopy& c) {
  if (c.type == 0x0E) {
    const RemoteSubs::View* o = nullptr;
    for (const RemoteSubs::View& v : remote_)
      if (v.station == c.station) o = &v;
    if (!o) return false;
    if (c.speed < c.maxSpeed) c.speed += 40;
    c.pkgDist += c.speed * 20 / 1000;
    int sd[3], up[3], fw[3];
    subAxesRad(o->yaw, o->pitch, o->roll, sd, up, fw);
    const int d[3] = {int(std::lround(c.dir.x * 1024)), int(std::lround(c.dir.y * 1024)),
                      int(std::lround(c.dir.z * 1024))};
    const float op[3] = {o->pos.x, o->pos.y, o->pos.z};
    float q[3];
    for (int k = 0; k < 3; ++k)
      q[k] = float(int(op[k]) + ((fw[k] * 500) >> 10) - ((up[k] * 100) >> 10) + ((d[k] * c.pkgDist) >> 10));
    c.pos = {q[0], q[1], q[2]};
    return true;
  }
  if (c.type == 0x0F) netCopyPhase(c);
  int v = c.speed;
  if (c.speed < c.maxSpeed) {
    c.speed = std::min(c.maxSpeed, c.speed + (c.type == 3 ? 40 : 10));
    v = (c.speed + v) / 2;
  }
  c.pos = c.pos + c.dir * float(v * 20 / 1000);
  if (!c.hidden && weaponCopyTouches(c)) c.hidden = true;
  if ((c.type == 1 || c.type == 2 || c.type == 0x13) && (c.bubbleMs += 20) > 99) {
    if (!c.hidden) {
      const int back = (c.model ? c.model->ob.minZ : 0) - 100;
      const int d[3] = {int(std::lround(c.dir.x * 1024)), int(std::lround(c.dir.y * 1024)),
                        int(std::lround(c.dir.z * 1024))};
      const Vec3 at{float(int(c.pos.x) + ((d[0] * back) >> 10)), float(int(c.pos.y) + ((d[1] * back) >> 10)),
                    float(int(c.pos.z) + ((d[2] * back) >> 10))};
      if (Effect* e = spawnEffect("OBJECT\\CLOUD\\CLOUD.BI", at, 200, 70)) {
        e->maxSpeed = 500;
        e->inc = (500 * 20) / std::max(1, int(e->anim->frames.size()) * 200);
      }
      ++copyBubbles_;
    }
    c.bubbleMs = 0;
  }
  return true;
}

// FUN_00529840 with +0x146 = 0 (0x0F FUN_004a3290 or the owner's 0x01 FUN_004a33c0): expl.bi, blexpl.bi for the shock
// torpedo (+0x230); harpoon, package and net copies end without one
void World::explodeCopy(const WeaponCopy& c, const Vec3& at) {
  if (c.type == 1 || c.type == 2 || c.type == 0x13) {
    spawnEffect(c.type == 0x13 ? "OBJECT\\EXPL\\BLEXPL.BI" : "OBJECT\\EXPL\\EXPL.BI", at);
    ++copyExplosions_;
  }
}

// FUN_0054a240 for a copy: the solid objects (statics, ground objects, debris, police boats, transport ships - as for
// the own torpedoes, insideObject), animals, the own SARAC and every foreign SARAC except the owner's proxy.
// A215: a copy is a mover of type 4 (vtable +0xC = FUN_00403240 returns 4), so FUN_00529840 tests its ten box points
// as for a SARAC (asm 0x54a30a..: the corners of the box +0xB8..+0xCC along the rows +0x98 / +0x8C / +0x80, the nose
// +0xC8 and the position); the rows of a copy are those it is drawn with (dir and the horizontal side, A215)
void World::rowsFromRoll(const Vec3& f, float roll, Vec3& side, Vec3& up) {
  const float sl = std::sqrt(f.z * f.z + f.x * f.x);
  const Vec3 hs = sl > 0 ? Vec3{f.z / sl, 0, -f.x / sl} : Vec3{1, 0, 0};  // horizontal side
  const Vec3 hu{f.y * hs.z - f.z * hs.y, f.z * hs.x - f.x * hs.z, f.x * hs.y - f.y * hs.x};
  const float c = std::cos(roll), s = std::sin(roll);
  side = hs * c + hu * s;
  up = Vec3{f.y * side.z - f.z * side.y, f.z * side.x - f.x * side.z, f.x * side.y - f.y * side.x};
}

float World::rollOfRows(const Vec3& f, const Vec3& side) {
  Vec3 hs, hu;
  rowsFromRoll(f, 0, hs, hu);
  return std::atan2(side.x * hu.x + side.y * hu.y + side.z * hu.z, side.x * hs.x + side.y * hs.y + side.z * hs.z);
}

int World::moverBoxPoints(const Model* m, const Vec3& pos, const Vec3& f, const Vec3& sd, const Vec3& up, Vec3 out[10]) {
  if (!m) return torpedo_sim::boxPoints(nullptr, pos, f, sd, up, out);
  const ObModel& b = m->ob;
  const int box[6] = {int(b.maxX), int(b.minX), int(b.maxY), int(b.minY), int(b.maxZ), int(b.minZ)};
  return torpedo_sim::boxPoints(box, pos, f, sd, up, out);  // shared
}

bool World::weaponCopyTouches(const WeaponCopy& c) {
  Vec3 pt[10], sd, up;
  rowsFromRoll(c.dir, c.roll, sd, up);  // the side row of the entry (+0x98, FUN_004a28a0)
  const int n = moverBoxPoints(c.model, c.pos, c.dir, sd, up, pt);
  const int radius = c.model ? c.model->ob.radius : 0;
  for (int k = 0; k < n; ++k) {
    const Vec3& p = pt[k];
    if (!destroyed() && sub_.insideBox(p)) return true;
    if (insideObject(p, radius) || insideAnimal(p)) return true;
    for (const RemoteSubs::View& v : remote_) {
      if (v.station == c.station) continue;
      const Model* m = remoteModel(v.shipClass);
      if (!m) continue;
      const ObModel& ob = m->ob;
      const Vec3 d = p - v.pos;
      if (std::fabs(d.x) + std::fabs(d.y) + std::fabs(d.z) > float(ob.radius * 2)) continue;
      const RamBody body = remoteBody(v);
      const int pi[3] = {int(p.x), int(p.y), int(p.z)};
      int l[3];
      body.local(pi, l);
      if (ramBoxTest(body, l, !ob.boxes.empty(), ob.boxes.empty() || ob.inBoxList(l[0], l[1], l[2]))) return true;
    }
  }
  return false;
}

uint8_t World::launcherNetType(int ammoType) {
  switch (ammoType) {
    case 2: return 0x13;
    case 4: return 2;
    case 6: return 3;
    default: return 1;
  }
}

void World::updateWeaponCopies() {
  std::erase_if(weaponCopies_, [&](WeaponCopy& c) { return !weaponCopyTick(c); });
  for (KingpinCopy& k : kingpinCopies_) {
    kingpinCopyTick(k);
    kingpinCopyPlace(k);
  }
}

// FUN_004a3290: copy found (or made) by type and number, removed, and with +0x146 = 0 its next tick shows the
// explosion at the reported place: expl.bi (lowexpl.bi without the graphics option), the second torpedo kind blexpl.bi
// 0xAE received (FUN_004a9040): the shooter's torpedo copy (FUN_00529b90) warns (+0x98) and, aimed at the own station
// (+0x244), raises the guided-torpedo warning (+0x9C). The copy is not guided at the receiver either (A267):
// vtable 0x595564 +0x14 FUN_00529de0 holds it at the shooter's proxy for DAT_005dadd0 = 1000 ms (+0x24C), then
// FUN_00529840 runs it straight on (+10 per tick up to +0x158, FUN_004b07d0) - new places only from the shooter's
// stepInfo entries, as weaponCopyTick. Own: the copy itself comes from SubState.weapons; a mark waits up to 3000 ms.
void World::launcherShotFrom(uint16_t station, uint8_t type, uint8_t id, bool atMe, bool stealth) {
  std::erase_if(launchMarks_, [&](const LaunchMark& m) { return clockMs_ - m.ms > 3000.0; });
  bool found = false;
  for (WeaponCopy& c : weaponCopies_)
    if (c.station == station && c.type == type && c.id == id) {
      c.launched = true;
      c.aimed = atMe;
      c.stealth = stealth;
      found = true;
    }
  if (!found) launchMarks_.push_back({station, type, id, atMe, stealth, clockMs_});
}

void World::applyDeposit(int kind, uint32_t id, int itemId, const Vec3& pos, int beaconPoints, int beaconHome) {
  if (kind == 1) {
    for (const Carcass& c : carcasses_)
      if (c.deposit == id && !collected_.count(c.key)) {
        collected_.insert(c.key);
        return;
      }
    const Carcass* best = nullptr;
    float bestD = kDepositMatch;
    for (const Carcass& c : carcasses_) {
      if (c.deposit != 0 || collected_.count(c.key) || !c.item || c.item->id != itemId) continue;
      const float d = std::hypot(c.pos.x - pos.x, c.pos.z - pos.z);
      if (d <= bestD) { bestD = d; best = &c; }
    }
    if (best) collected_.insert(best->key);
    return;
  }
  for (const Carcass& c : carcasses_)
    if (c.deposit == id) return;
  const CatalogItem* it = catalog_.find(itemId);
  if (!it) return;
  Carcass c{it, model(it->model), pos, 0.0f, nextCarcassKey_--};
  c.deposit = id;
  if (cargo::isBeacon(*it) && beaconPoints >= 0) {  // caught, its data go into the cargo (collect)
    c.beaconPoints = beaconPoints;
    c.beaconHome = beaconHome & 0xFF;
    c.beaconBanned = beaconHome >> 8;
  }
  dropFrom(c, {pos.x, pos.y + 100, pos.z}, {0, 0, 1024}, 0, 0, 0, 0, true);
}

// only the torpedo copies (FUN_00529840: +0x146 = 0 -> FUN_00549140(this, 1), explosion) explode; harpoon
// (FUN_00528e70), package (FUN_0052a140) and net copies end silently (return 0). The mines near the end point are the
// server's (A216): it triggers them once when it accepts the end.
void World::remoteWeaponEnded(uint16_t station, uint8_t type, uint8_t id, const Vec3& pos) {
  std::erase_if(weaponCopies_, [&](const WeaponCopy& c) { return c.station == station && c.type == type && c.id == id; });
  WeaponCopy c;
  c.type = type;
  explodeCopy(c, pos);
}

void World::applyServerMines(const std::vector<ServerMine>& list) {
  for (const ServerMine& m : list) serverMines_[m.id] = m;
}

// the server's 0x0F counterpart for mines (FUN_004a3290 mine branch): explosion picture and sound, mine removed
void World::serverMineGone(uint32_t id, const Vec3& pos, bool exploded) {
  serverMines_.erase(id);
  if (!exploded) return;
  // FUN_0046d790 type 4 with the mine (DAT_0064ea9c): 0x98 per boat in reach (FUN_00533320 bands)
  if (netRefineries_)
    for (const PoliceBoat& b : police_.boats()) {
      if (!b.active || b.state == 4) continue;
      const Vec3 d = b.pos - pos;
      const float dist = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z) - policeRadius_;
      if (dist > 1000) continue;
      policeNet_.push_back({5, b.city + 1, b.n, 0, 0, dist <= 0 ? 0 : dist <= 500 ? 1 : 2, id, b.pos, b.dir});
    }
  if (mixer_) playAt(Sfx::Blow, pos, 1.0f);
  spawnEffect("OBJECT\\EXPL\\EXPL.BI", pos);
}

void World::drawWeaponCopies() {
  if (kingpinModel_)
    for (const KingpinCopy& k : kingpinCopies_) {  // the foreign kingpin with its cable, as the own one
      if (!k.shown) continue;
      Instance in{kingpinModel_, k.pos, 1, 0, 0, 1};
      in.full = true;
      in.ax = Vec3{float(k.side[0]), float(k.side[1]), float(k.side[2])} * (1.0f / 1024);
      in.ay = Vec3{float(k.up[0]), float(k.up[1]), float(k.up[2])} * (1.0f / 1024);
      in.az = Vec3{float(k.fwd[0]), float(k.fwd[1]), float(k.fwd[2])} * (1.0f / 1024);
      in.moves = k.moves;
      drawInstance(in);
    }
  for (const WeaponCopy& c : weaponCopies_) {
    if (c.hidden || !c.model) continue;
    const Vec3 d = c.type == 0x0F ? c.dir * -1.0f : c.dir;  // the open net points back
    Instance in{c.model, c.pos, 1, 0, 0, 1};
    in.full = true;
    in.az = d;
    rowsFromRoll(d, c.roll, in.ax, in.ay);  // rows of the entry
    drawInstance(in);
  }
}

const World::Model* World::remoteModel(int shipClass) {
  auto [it, isNew] = remoteModels_.try_emplace(shipClass, nullptr);
  if (isNew) {
    const std::string file = shipClass >= 0 && size_t(shipClass) < classes_.size() &&
                                     !classes_[size_t(shipClass)].model.empty()
                                 ? classes_[size_t(shipClass)].model
                                 : "object\\sarac\\yellow\\sarac.ob";
    it->second = model(file);
  }
  return it->second;
}

// a foreign SARAC as a collision body (game/ram_sim.h): reported position, rows from the angles, model box and radius,
// its docking device (+0x274) and the DockingCoord.z of its class
RamBody World::remoteBody(const RemoteSubs::View& v) {
  RamBody b;
  b.pos[0] = int(v.pos.x);
  b.pos[1] = int(v.pos.y);
  b.pos[2] = int(v.pos.z);
  subAxesRad(v.yaw, v.pitch, v.roll, b.side, b.up, b.fwd);
  if (const Model* m = remoteModel(v.shipClass)) {
    b.box = {m->ob.maxX, m->ob.minX, m->ob.maxY, m->ob.minY, m->ob.maxZ, m->ob.minZ};
    b.radius = m->ob.radius;
  }
  b.dockOut = v.dockDevice;
  b.dockZ = v.shipClass >= 0 && size_t(v.shipClass) < classes_.size() ? classes_[size_t(v.shipClass)].dockingCoord[2]
                                                                      : sub_.shipClass().dockingCoord[2];
  return b;
}

// FUN_0054a240 -> proxy vtable +0x1C NetSub_BoxTest FUN_00526e60: Manhattan pre-test (FUN_0054a240), then the point in
// the proxy's frame (rows +0x98 / +0x8C / +0x80) inside the model box - with the docking device out reaching to
// DockingCoord.z - and its box list (FUN_004b1550), else the nose box (ram_sim.h ramBoxTest)
int World::remoteSolidAt(const Vec3& p) {
  for (size_t i = 0; i < remote_.size(); ++i) {
    const RemoteSubs::View& v = remote_[i];
    // **assumption** A223: the towed SARAC and the tower are not obstacles of each other (it hangs 400 below)
    if (v.station && (v.station == towing_ || v.station == towedBy_)) continue;
    const Model* m = remoteModel(v.shipClass);
    if (!m) continue;
    const ObModel& ob = m->ob;
    const Vec3 d = p - v.pos;
    if (std::fabs(d.x) + std::fabs(d.y) + std::fabs(d.z) > float((ob.radius + sub_.radius()) * 2)) continue;
    const RamBody b = remoteBody(v);
    const int pi[3] = {int(p.x), int(p.y), int(p.z)};
    int l[3];
    b.local(pi, l);
    if (ramBoxTest(b, l, !ob.boxes.empty(), ob.boxes.empty() || ob.inBoxList(l[0], l[1], l[2]))) return int(i);
  }
  return -1;
}

World::RamContact World::ramContact(int idx, int point) const {
  RamContact c;
  c.idx = idx;
  c.point = point;
  c.speed = int(sub_.speed);
  c.pos[0] = int(sub_.pos.x);
  c.pos[1] = int(sub_.pos.y);
  c.pos[2] = int(sub_.pos.z);
  for (int k = 0; k < 3; ++k) c.fwd[k] = sub_.fwdRow()[k];
  return c;
}

// own damage like the hit loop: FUN_004bf7b0 -> FUN_00410f60 (type 10), the shooter (a rammed station) is reported when
// it destroys the SARAC
void World::ownHit(int amount, int part, bool ground, uint16_t shooter) {
  const bool was = destroyed();
  lastRemoteHit_ = shooter;
  // A292: online the collision damage goes to the server's damage book too - source 2 object, 3 own ram
  // damage (ref = the rammed station), 4 ground
  if (ship_ && netDepth_ && !was && !inCapsule() && !invulnerable_ && amount > 0)
    envHits_.push_back({ground ? 4 : shooter ? 3 : 2, shooter & 0xFF, 10, part, amount});
  if (ship_) damageShip(amount, part);
  char buf[128];
  std::snprintf(buf, sizeof buf, "%s: Schaden %d - H\xFCllenschaden %d%%", ground ? "Grundber\xFChrung" : "Kollision",
                amount, ship_ ? ship_->hullPercent() : 0);
  message_ = buf;
  if (!was && destroyed()) startCapsule(false);
  lastRemoteHit_ = 0;
}

// FUN_004b66a0 0x4b7552..0x4b7a46 with a foreign SARAC (type 0x4E22, a mover) as the hit object:
//  - impact = |own speed * own forward - its speed * its forward| >> 10 (its speed = |reported velocity|), its face
//    (proxy vtable +0x44 NetSub_HitFace) and its damage FUN_004bf6b0(impact, face);
//  - the same station again within 3000 ms (+0x45C / +0x460): no damage on either side;
//  - test points 1/3/5/7/8/9 (DAT_006449e0): no damage for it, its front face, both docking devices out and not docked
//    (+0x290 == 0) -> docking to it (FUN_004c0330) instead of the own damage; otherwise own damage FUN_004bf6b0(impact,
//    1) with it as the shooter (vtable +0x48(station, 10, ..)); points 0/2/4/6 the same with mode 2;
//  - its damage through proxy vtable +0x48 (NetSub_TakeDamage -> Net_QueueDamage, type 10, the face as the zone).
//  - towing with the SARAC hooked (+0x394 / +0x398): the own damage of the points 0 / 1 / 4 / 5 goes to the towed one.
void World::processRams() {
  std::vector<RamContact> list;
  list.swap(ramContacts_);
  for (const RamContact& c : list) {
    if (c.idx < 0 || size_t(c.idx) >= remote_.size()) continue;
    const RemoteSubs::View& v = remote_[size_t(c.idx)];
    const RamBody b = remoteBody(v);
    const int vel[3] = {int(v.vel.x), int(v.vel.y), int(v.vel.z)};
    const int impact = ramImpact(c.speed, c.fwd, netSpeed(vel), b.fwd);
    const int face = ramFace(b, c.pos, c.fwd);
    const int other = impactDamage(impact, face);
    bool open = true;  // iStack_320
    if (v.station == lastRamStation_ && clockMs_ - lastRamMs_ < 3000) {
      open = false;
    } else {
      lastRamStation_ = v.station;
      lastRamMs_ = clockMs_;
    }
    const bool even = c.point < 8 && c.point % 2 == 0;
    bool dock = false;
    if (!even && other == 0 && face == 1 && dockDevice_ && pdState_ == 0 && v.dockDevice) {
      dock = true;
    } else {
      const int own = impactDamage(impact, even ? 2 : 1);
      const int towed = towRedirect(c.point);
      if (own > 0 && open && towed >= 0) hitRemote(size_t(towed), own, 10, 0, even ? 2 : 1);
      else if (own > 0 && open) ownHit(own, even ? 2 : 1, false, v.station);
    }
    if (other > 0 && open) hitRemote(size_t(c.idx), other, 10, 0, face);
    if (dock && !destroyed()) playerDockStart(size_t(c.idx));
  }
}

// FUN_004c0330 (Player_DockToPlayer): only while its docking device is out (+0x274); engines stopped (FUN_004bc9f0),
// +0x290 = 1, +0x298 = 3000, then 0x1C to it with its pose nose to nose (ram_sim.h dockPose)
void World::playerDockStart(size_t idx) {
  if (idx >= remote_.size() || !remote_[idx].dockDevice) return;
  const RemoteSubs::View& v = remote_[idx];
  sub_.halt();
  pdState_ = 1;
  pdWaitMs_ = 3000;
  const int pos[3] = {int(sub_.pos.x), int(sub_.pos.y), int(sub_.pos.z)};
  const std::array<int, 3> otherDc = v.shipClass >= 0 && size_t(v.shipClass) < classes_.size()
                                         ? classes_[size_t(v.shipClass)].dockingCoord
                                         : sub_.shipClass().dockingCoord;
  DockMessage m;
  m.kind = 0;
  m.station = v.station;
  m.pose = dockPose(pos, sub_.sideRow(), sub_.upRow(), sub_.fwdRow(), sub_.shipClass().dockingCoord, otherDc);
  dockOut_.push_back(m);
}

// FUN_004c06e0: undocked - the open dialog closes, 0xB8 to the partner while its proxy exists, +0x290 / +0x294 = 0
void World::playerUndock() {
  if (pdPartner_) {
    for (const RemoteSubs::View& v : remote_)
      if (v.station == pdPartner_) {
        dockOut_.push_back({2, pdPartner_, {}});
        break;
      }
  }
  pdState_ = 0;
  pdPartner_ = 0;
  trade_.close();  // event 0x15: the trade dialog closes with the undocking (FUN_004c06e0)
}

// the integer frame (forward, up) as the Submarine's angles (as dockTick): side = n(up x forward) (FUN_00553370)
void World::setSubFrame(const int fwd[3], const int up[3]) {
  const double fxv = fwd[0], fyv = fwd[1], fzv = fwd[2];
  const double yaw = std::atan2(fxv, fzv), pitch = std::atan2(fyv, std::hypot(fxv, fzv));
  const double cy = std::cos(yaw), sy = std::sin(yaw), cp = std::cos(pitch), sp = std::sin(pitch);
  const double r0[3] = {cy, 0, -sy}, u0[3] = {-sy * sp, cp, -cy * sp};
  const double ur = up[0] * r0[0] + up[1] * r0[1] + up[2] * r0[2];
  const double uu = up[0] * u0[0] + up[1] * u0[1] + up[2] * u0[2];
  sub_.setAngles(float(yaw), float(pitch), float(std::atan2(ur, uu)));
}

// FUN_004c0130 (0x1C received): own docking device out, not destroyed, no screen open; +0x290 0, or 1 and the asking
// station above the own one (both asked at once), or 2 with the same partner (answer again); its proxy with the
// device out -> engines stopped, position and rows from the message, +0x290 = 2, +0x294 = it, 0x1D back, text 123
// "Andocken erfolgreich" (3000 ms)
void World::dockRequestFrom(uint16_t station, const DockPose& pose) {
  if (!dockDevice_ || destroyed() || inCapsule() || docking()) return;
  if (pdState_ == 2) {
    if (pdPartner_ == station) dockOut_.push_back({1, station, {}});
    return;
  }
  if (pdState_ == 1 && station <= ownStation_) return;
  bool device = false;
  for (const RemoteSubs::View& v : remote_)
    if (v.station == station) device = v.dockDevice;
  if (!device) return;
  sub_.halt();
  sub_.pos = {float(pose.pos[0]), float(pose.pos[1]), float(pose.pos[2])};
  setSubFrame(pose.fwd, pose.up);
  pdPartner_ = station;
  pdState_ = 2;
  pdWaitMs_ = 0;
  dockOut_.push_back({1, station, {}});
  // asm 0x4c0294: FUN_0041ebb0(ECX = partner, DL = 6, room 0) -> the trade room is asked for (0x17 kind 6)
  if (netChat_) priv_.receive(station, 6, 0, {}, 0, false, false, true, false);
  if (netChat_) trade_.open(station);  // DAT_005dbd40 |= 0x4002: the trade dialog with the partner
  message_ = catalog_.text(123);
  nextMessageMs_ = 3000;
}

// FUN_004c0610 (0x1D received): not already docked; the device out if it is not (FUN_004bef40(1, 0)); +0x290 = 2 with
// the sender, text 123
void World::dockAcceptFrom(uint16_t station) {
  if (pdState_ == 2) return;
  if (!dockDevice_) setDockingDevice(true);
  pdState_ = 2;
  pdPartner_ = station;
  pdWaitMs_ = 0;
  if (netChat_) trade_.open(station);
  message_ = catalog_.text(123);
  nextMessageMs_ = 3000;
}

void World::dockReleaseFrom(uint16_t station) {  // FUN_004aa570
  if (station == pdPartner_ && station != 0) playerUndock();
}

// FUN_004b66a0 0x4b6e22..0x4b6ff0, before the movement: +0x290 == 2 -> destroyed or the partner's proxy gone ->
// undocked; the tick ends (no movement). +0x290 == 1 -> +0x298 -= 20 per tick, the tick ends while > 0; at 0 back to
// +0x290 = 0 and 300 / 1024 of the forward row backwards
void World::playerDockTick(float dt) {
  if (pdState_ == 2) {
    bool present = false;
    for (const RemoteSubs::View& v : remote_)
      if (v.station == pdPartner_) {
        present = true;
        // proxy FUN_00526d70: its docking device goes in while docked with it -> FUN_004c06e0
        if (!v.dockDevice) present = false;
      }
    if (destroyed() || !present) playerUndock();
  } else if (pdState_ == 1) {
    pdWaitMs_ -= dt * 1000.0f;
    if (pdWaitMs_ <= 0) {
      pdState_ = 0;
      pdWaitMs_ = 0;
      const int* f = sub_.fwdRow();
      sub_.pos.x -= float((f[0] * 300) >> 10);
      sub_.pos.y -= float((f[1] * 300) >> 10);
      sub_.pos.z -= float((f[2] * 300) >> 10);
    }
  }
}

// FUN_00526c50 (proxy vtable +0x4C): free for all (0x83) red; its BeaconFlags bit of the own city (+0x2BD) blue;
// pirates (city > 4), own ban by its city (+0x3CF) or war with it red; same main city blue; its CityFlags bit of the own
// city (+0x2BE) red; otherwise green
uint16_t World::remoteSonarColour(const RemoteSubs::View& v) const {
  const uint16_t red = 0xF800, blue = 0x001F, green = 0x07E0;  // RGB565 (FUN_0045c450)
  if (combatFfa_) return red;
  const int own = homeSelId_;
  auto bit = [](int flags, int city) { return city >= 1 && city <= 4 && ((flags >> (city - 1)) & 1); };
  if (bit(v.beaconFlags, own)) return blue;
  if (v.city > 4) return red;
  if (player_ && v.city >= 1 && ((player_->banned >> (v.city - 1)) & 1)) return red;
  if (atWar(own, v.city)) return red;
  if (own >= 1 && own <= 4) {
    if (own == v.city) return blue;
    if (bit(v.cityFlags, own)) return red;
  }
  return green;
}

int World::remoteHitBy(const Vec3& p, int radius) const {
  for (size_t i = 0; i < remote_.size(); ++i) {
    if (!remote_[i].fresh) continue;  // Net_QueueDamage: only with a report younger than 4000 ms
    auto it = remoteModels_.find(remote_[i].shipClass);
    const float r = float((it != remoteModels_.end() && it->second ? it->second->ob.radius : 500) + radius);
    const Vec3 d = remote_[i].pos - p;
    if (d.x * d.x + d.y * d.y + d.z * d.z < r * r) return int(i);
  }
  return -1;
}

// FUN_00520650 for the foreign SARAC: exit face of the segment from the centre through the projectile point (moved back
// by 2 radii against its direction) in the model box (1 front, 2 back, 3 top, 4 bottom, 5 left, 6 right; 0 inside)
int World::remoteFace(size_t i, const Vec3& at, const Vec3& dir) const {
  const RemoteSubs::View& v = remote_[i];
  auto it = remoteModels_.find(v.shipClass);
  if (it == remoteModels_.end() || !it->second) return 0;
  const auto& ob = it->second->ob;
  int sd[3], up[3], fw[3];
  subAxesRad(v.yaw, v.pitch, v.roll, sd, up, fw);
  const double q[3] = {at.x - dir.x * 2 * ob.radius - v.pos.x, at.y - dir.y * 2 * ob.radius - v.pos.y,
                       at.z - dir.z * 2 * ob.radius - v.pos.z};
  const double l[3] = {(q[0] * sd[0] + q[1] * sd[1] + q[2] * sd[2]) / 1024.0,
                       (q[0] * up[0] + q[1] * up[1] + q[2] * up[2]) / 1024.0,
                       (q[0] * fw[0] + q[1] * fw[1] + q[2] * fw[2]) / 1024.0};
  const double lo[3] = {double(ob.minX), double(ob.minY), double(ob.minZ)}, hi[3] = {double(ob.maxX), double(ob.maxY), double(ob.maxZ)};
  const int fLo[3] = {5, 4, 2}, fHi[3] = {6, 3, 1};
  double best = 2;
  int face = 0;
  for (int k = 0; k < 3; ++k) {
    if (l[k] > hi[k] && l[k] > 0) { const double t = hi[k] / l[k]; if (t < best) { best = t; face = fHi[k]; } }
    else if (l[k] < lo[k] && l[k] < 0) { const double t = lo[k] / l[k]; if (t < best) { best = t; face = fLo[k]; } }
  }
  return face;
}

// Original entries carry the amount in one byte: larger amounts are split.
void World::hitRemote(size_t i, int amount, int kind, int origin, int zone) {
  if (i >= remote_.size() || amount <= 0) return;
  while (amount > 0) {
    const int a = std::min(amount, 255);
    remoteHits_.push_back({remote_[i].station, kind, origin, zone, a});
    amount -= a;
  }
}

void World::applyRemoteHit(uint16_t from, const std::string& name, int kind, int zone, int amount) {
  if (!ship_ || destroyed() || inCapsule()) return;
  damageShip(amount, zone, kind);
  if (from == 0 && kind == 10 && zone == 0) {  // A282: the server's pressure damage (FUN_004bf650): TOODEEP
    if (mixer_) mixer_->play(Sfx::TooDeep, 0.8f);
  } else if (from == 0 && kind == 10) {  // A292: a collision damage the server proved - no text
  } else if (from == 0 && kind == kPoliceTorpedoType) {  // A293: the server's police hit - no text
  } else if (from == 0 && kind == 0xC) {  // A283: the server's animal collision - no text (animalCollision)
  } else if (from == 0 && kind == 0x11) {  // A291: the server's tower hit nobody reported - no text
  } else {
    showNetMessage((name.empty() ? "?" : name) + " " + catalog_.text(39));  // "hat Dich getroffen"
  }
  if (destroyed()) {  // FUN_004bf7b0 -> Net_SendDestroyed(shooter of this hit)
    lastRemoteHit_ = from;
    startCapsule(false);
    lastRemoteHit_ = 0;
  }
}

void World::serverDestroyed() {
  if (!ship_ || inCapsule()) return;
  lastRemoteHit_ = 0;
  startCapsule(false);
  destroyedPending_ = false;
}

bool World::takeDestroyedReport(uint16_t& shooter) {
  int type = 0;
  return takeDestroyedReport(shooter, type);
}

bool World::takeDestroyedReport(uint16_t& shooter, int& damageType) {
  if (!destroyedPending_) return false;
  destroyedPending_ = false;
  shooter = destroyedBy_;
  damageType = destroyedType_;
  // FUN_004ab7e0 case 0x11: the refinery of +0x3F0 belongs to another player (+0x54 == 2) -> 0x8D first
  if (damageType == 0x11 && towerHit_ >= 0 && size_t(towerHit_) < refineries_.refineries.size() &&
      refineries_.refineries[size_t(towerHit_)].state == 2) {
    towerKillPending_ = true;
    towerKillRefinery_ = towerHit_;
  }
  towerHit_ = -1;
  return true;
}

// FUN_005494d0 (asm 0x54968f..0x549737) / FUN_00522a90 for a ship that is not the own SARAC (no ban / beacon test):
// t = (+0x128 & 7) - 1 = city of the mine layer (Smart: Mine +0x21C = home city + 1), here tag = t or -1 without a
// tag; c = city of the ship (vtable +0x80). No tag: goes off. t 1..4: not for its own city, else at war
// (City_AtWar(ECX = c, EDX = t)) or c a pirate city (> 4). t 0 (layer without a city): only pirates. t >= 5: everybody.

bool World::mineHostile(int tag, int city) const {
  return sarac::mineHostile(tag, city, [this](int a, int b) { return atWar(a, b); });
}

std::string World::text(int id) const { return catalog_.text(id); }

void World::debugFireTorpedo(const Vec3& from, const Vec3& dir, int damage, uint8_t netType) {
  Torpedo t;
  t.pos = from;
  t.dir = dir;
  t.dI[0] = int(dir.x * 1024);
  t.dI[1] = int(dir.y * 1024);
  t.dI[2] = int(dir.z * 1024);
  t.range = 35000;
  t.maxSpeed = 6000;
  t.speed = 3000;
  t.damage = damage;
  t.netType = netType;
  t.model = model(netType == 3 ? "object\\weapon\\harpoon\\harpoon.ob" : "object\\weapon\\torpedo\\torpedo.ob");
  t.netId = nextWeaponId();
  torpedoes_.push_back(t);
}

bool World::towerFire(int refinery, int place, int upgrades) {
  if (refinery < 0 || size_t(refinery) >= refineryPlaceInst_.size() || place < 0 ||
      size_t(place) >= refineryPlaceInst_[size_t(refinery)].size() || destroyed() || inCapsule())
    return false;
  Torpedo t;
  if (!towerLaunch(refinery, place, upgrades, sub_.pos, t, t.damage)) return false;
  t.model = model("object\\weapon\\torpedo\\torpedo.ob");
  t.manual = (upgrades & 4) != 0;                // +0x148 = +0x50 & 4 (Alt+Space FUN_005332e0 sets it off)
  t.tower = refinery;
  t.towerGuided = (upgrades & 0x10) != 0;        // FUN_005251f0 with the player as target
  t.netId = nextWeaponId();                      // the others see it through the stepInfo (Net_StatusAddWeapon)
  torpedoes_.push_back(t);
  return true;
}

// the launch of a tower torpedo (FUN_004a7340 / FUN_00515a70) at target - shared with the server, which
// flies the tower torpedoes itself (server/tower_check.h)
bool World::towerLaunch(int refinery, int place, int upgrades, const Vec3& target, torpedo_sim::Flight& t,
                        int& damage) const {
  if (refinery < 0 || size_t(refinery) >= refineryPlaceInst_.size() || place < 0 ||
      size_t(place) >= refineryPlaceInst_[size_t(refinery)].size())
    return false;
  const int inst = refineryPlaceInst_[size_t(refinery)][size_t(place)];
  if (inst < 0 || size_t(inst) >= instances_.size()) return false;
  const Vec3 at = instances_[size_t(inst)].pos;
  // FUN_004a7340: aim = player - platform (+0x74.. - +0x28.., y - 0x9E), FUN_00553290(10) -> 1024 long
  int d[3] = {int(target.x - at.x), int(target.y - at.y) - 0x9E, int(target.z - at.z)};
  fx::norm1024(d);
  t = torpedo_sim::Flight{};
  // FUN_00515a70: start = platform + dir * 0xF5 / 1024 + dir * 1000 / 1024 (y + 0x9E)
  t.pos = Vec3{at.x + float((d[0] * 0xF5 >> 10) + (d[0] * 1000 >> 10)), at.y + 0x9E + float((d[1] * 0xF5 >> 10) + (d[1] * 1000 >> 10)),
               at.z + float((d[2] * 0xF5 >> 10) + (d[2] * 1000 >> 10))};
  t.dir = Vec3{float(d[0]), float(d[1]), float(d[2])} * (1.0f / 1024);
  for (int k = 0; k < 3; ++k) t.dI[k] = d[k];
  t.yaw = std::atan2(t.dir.x, t.dir.z);
  damage = (upgrades & 0x20) ? 45 : 30;          // (-((+0x50 & 0x20) != 0) & 0xF) + 0x1E
  t.range = (upgrades & 4) ? 40000 : 25000;      // (-((+0x50 & 4) != 0) & 15000) + 25000
  t.maxSpeed = (upgrades & 4) ? 9000 : 6000;     // (-((+0x50 & 4) != 0) & 3000) + 6000
  t.speed = t.maxSpeed / 2;                      // +0x154 = +0x158 / 2
  return true;
}

// the probe of a torpedo tick for the server's flight (FUN_0054a240, updateTorpedoes): its ten box points
// (torpedo.ob) and for each whether it touches a static object; ground = at or below the seabed
int World::torpedoProbe(const torpedo_sim::Flight& t, Vec3 pts[10], bool objectAt[10], bool& ground) {
  const Model* m = model("object\\weapon\\torpedo\\torpedo.ob");
  ground = t.pos.y <= groundHeight(t.pos.x, t.pos.z);
  Vec3 sd, up;
  if (t.rows) {
    sd = Vec3{float(t.sI[0]), float(t.sI[1]), float(t.sI[2])} * (1.0f / 1024);
    up = Vec3{float(t.uI[0]), float(t.uI[1]), float(t.uI[2])} * (1.0f / 1024);
  } else {
    rowsFromRoll(t.dir, 0, sd, up);
  }
  const int n = moverBoxPoints(m, t.pos, t.dir, sd, up, pts);
  for (int k = 0; k < n; ++k) objectAt[k] = insideObject(pts[k], m ? m->ob.radius : 0, -1, nullptr);
  return n;
}

int World::ownRefineryNear() const {
  const int px = int(sub_.pos.x), pz = int(sub_.pos.z);
  for (int i = 0; i < int(refineries_.refineries.size()); ++i) {
    const Refinery& r = refineries_.refineries[size_t(i)];
    if (r.state == 1 && fx::length2(px - r.x, pz - r.z) < 20000) return i;
  }
  return -1;
}

bool World::takeTowerKill(int& refinery) {
  if (!towerKillPending_) return false;
  towerKillPending_ = false;
  refinery = towerKillRefinery_;
  return true;
}

void World::setRefineryName(int ri, const std::string& name) {
  if (ri < 0 || ri >= int(refineries_.refineries.size())) return;
  if (refineryFileNames_.size() != refineries_.refineries.size()) {
    refineryFileNames_.clear();
    for (const Refinery& r : refineries_.refineries) refineryFileNames_.push_back(r.name);
  }
  refineries_.refineries[size_t(ri)].name = name.empty() ? refineryFileNames_[size_t(ri)] : name;  // FUN_00517b50
}

// Foreign submarines with the model of their ship class (TRN\PLAYER.GXT) and the orientation rows of Submarine::axes.
void World::setRemoteSubs(const std::vector<RemoteSubs::View>& views) {
  remote_ = views;
  updateCopyGhosts();
  if (!terrain_) return;
  for (RemoteSubs::View& v : remote_)
    if (!v.stepped) v.pos = remoteGroundStep(v.shipClass, v.yaw, v.pitch, v.roll, v.pos);
}

// FUN_00526660 after a step: vtable +0x38 FUN_00527050 lifts the proxy above the ground (10 hull points from the box of
// its class model), only without a lift the ceiling sea + 30000 - y < 500 -> y = sea + 0x733C (asm 0x5267cb..0x5267f9)
Vec3 World::remoteGroundStep(int shipClass, float yaw, float pitch, float roll, Vec3 pos) {
  if (!terrain_) return pos;
  int lift = 0;
  if (const Model* rm = remoteModel(shipClass)) {
    // FUN_00527050: the test points as Submarine::testPoints (box +0xB8..+0xCC = the model's bounds, rows
    // +0x98 / +0x8C / +0x80 from the reported angles)
    const ObModel& b = rm->ob;
    int sd[3], up[3], fw[3];
    subAxesRad(yaw, pitch, roll, sd, up, fw);
    auto at = [&](int sx, int uy, int fz) {
      return Vec3{pos.x + float(sd[0] * sx + up[0] * uy + fw[0] * fz) / 1024.0f,
                  pos.y + float(sd[1] * sx + up[1] * uy + fw[1] * fz) / 1024.0f,
                  pos.z + float(sd[2] * sx + up[2] * uy + fw[2] * fz) / 1024.0f};
    };
    Vec3 pt[10];
    int n = 0;
    for (int sx : {int(b.minX), int(b.maxX)})
      for (int uy : {int(b.minY), int(b.maxY)})
        for (int fz : {int(b.minZ), int(b.maxZ)}) pt[n++] = at(sx, uy, fz);
    pt[8] = at(0, 0, b.maxZ);
    pt[9] = pos;
    for (const Vec3& q : pt) {
      const int h = int(groundHeight(q.x, q.z)), y = int(q.y);
      if (lift <= h - y) lift = h + 1 - y;
    }
  }
  const float ceiling = seaLevel() + float(kRemoteCeiling);
  if (lift != 0) pos.y += float(lift);
  else if (pos.y > ceiling) pos.y = ceiling;  // sea + 30000 - y < 500 -> y = sea + 0x733C
  return pos;
}

void World::drawRemoteSubs() {
  remoteDrawn_ = 0;
  for (const RemoteSubs::View& v : remote_) {
    // NetSub_Draw FUN_005269a0: nothing at all (neither model FUN_0051e7d0 nor label FUN_0048cf30) while the sight
    // bit (+0x27C) is set; LightCone_Visible FUN_0051e340 hides its cones too (no proxy cones here). The sonar is
    // not affected (FUN_00528af0 reads +0x270 / +0x278 / +0x178 only)
    if (v.sight) continue;
    const Model* rm = remoteModel(v.shipClass);
    if (!rm) continue;
    int sd[3], up[3], fw[3];
    subAxesRad(v.yaw, v.pitch, v.roll, sd, up, fw);
    Instance in{rm, v.pos, 1, 0, 0, 1};
    in.full = true;
    in.ax = Vec3{float(sd[0]), float(sd[1]), float(sd[2])} * (1.0f / 1024);
    in.ay = Vec3{float(up[0]), float(up[1]), float(up[2])} * (1.0f / 1024);
    in.az = Vec3{float(fw[0]), float(fw[1]), float(fw[2])} * (1.0f / 1024);
    // FUN_005269a0: the shield bit (+0x284) brackets the model draw with DAT_006201d0 = 1 / 0 (all facets lit,
    // mode 3) - like the own shield (FUN_004b6610)
    in.allLight = v.shield;
    drawInstance(in);
    ++remoteDrawn_;
  }
}

}  // namespace sarac
