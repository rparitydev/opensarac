// World (game/world.h), the net, mines and animals.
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

Vec3 World::frontPoint() const {  // FUN_00555790: pos + dir (+0x80) * 500 - up (+0x8C) * 100 (with the roll)
  double r[3], u[3], f[3];
  sub_.frame(r, u, f);
  return sub_.pos + Vec3{float(f[0]), float(f[1]), float(f[2])} * 500.0f - Vec3{float(u[0]), float(u[1]), float(u[2])} * 100.0f;
}

namespace {
// net rings 1..8 (FUN_00523b00 / FUN_00523c00): folded radial offset and unfold / fold time (ms)
constexpr int kNetFold[8] = {60, 120, 180, 260, 340, 420, 500, 580};
constexpr int kNetOpen[8] = {500, 500, 1000, 1500, 2000, 2500, 3000, 3500};
}  // namespace

void World::updateNet() {
  if (!net_) return;
  Net& n = *net_;
  // Projectile_Dtor FUN_00523190: the package (0x0E) and the net (0x0F) end with 0x0F as well
  const auto gone = [&](uint8_t type) { if (n.netId) weaponsGone_.push_back({0, type, n.netId, n.pos}); };
  if (destroyed()) { gone(n.phase < 0 ? 0x0E : 0x0F); net_.reset(); return; }  // Player+0x190
  if (n.phase == -1) {  // FUN_00523630: +40 per tick up to 2000, attached to the sub
    if (n.dist >= n.range) {  // -> net object (FUN_00523b00): max speed 1000, speed 0
      gone(0x0E);
      n.phase = 0;
      n.t = 0;
      n.speed = 0;
      n.maxSpeed = 1000;
      // FUN_00523b00: rings 1..8 folded at once (radial -60 .. -580)
      netMoves_ = newMoves(netModel_);
      if (netMoves_)
        for (int k = 0; k < 8; ++k) netMoves_->set(netModel_->ob, k + 1, -kNetFold[k], 0, 0, uint32_t(clockMs_));
    } else {
      if (n.speed < n.maxSpeed) n.speed += 40;
      n.dist += n.speed * 20 / 1000;
    }
  } else if (n.phase == 0) {  // unfold after 500 ms
    if (n.t == 500) {  // FUN_00523c00 state 0: unfold, ring k in kNetOpen[k] ms
      n.phase = 1;
      n.t = 0;
      if (netMoves_)
        for (int k = 0; k < 8; ++k) netMoves_->set(netModel_->ob, k + 1, 0, 0, kNetOpen[k], uint32_t(clockMs_));
    }
    else n.t += 20;
  } else if (n.phase == 1) {  // open for 4 s
    n.t += 20;
    if (n.t > 4000) n.phase = 2;
  } else if (n.phase == 2) {  // reel in
    if (n.speed < n.maxSpeed) n.speed += 40;
    n.dist -= n.speed * 20 / 1000;
    if (n.dist < 301) { n.dist = 300; n.t = 0; n.phase = 3; }
  } else if (n.phase == 3) {  // fold up (parts 8..1 every 500 ms)
    if (n.t == 3500) { gone(0x0F); net_.reset(); return; }
    // state 3: ring 8 at once, then every 500 ms the next one inwards; rings 2 and 1 together at 3000
    if (netMoves_ && n.t % 500 == 0 && n.t <= 3000) {
      const int k = 7 - n.t / 500;  // 0 -> ring 8 (index 7) .. 3000 -> ring 2 (index 1)
      netMoves_->set(netModel_->ob, k + 1, -kNetFold[k], 0, kNetOpen[k], uint32_t(clockMs_));
      if (k == 1) netMoves_->set(netModel_->ob, 1, -kNetFold[0], 0, kNetOpen[0], uint32_t(clockMs_));
    }
    n.t += 20;
  }
  n.pos = frontPoint() + n.dir * float(n.dist);
  if (n.phase < 0) {
    if (packMoves_) packMoves_->set(packModel_->ob, 1, -n.dist, 0, 0, uint32_t(clockMs_));  // FUN_00523630
  } else if (netMoves_) {  // FUN_00523c00: the rope (thing 9) to the distance, while the net is in front of the SARAC
    const float cp = std::cos(sub_.pitch);
    const Vec3 f{std::sin(sub_.yaw) * cp, std::sin(sub_.pitch), std::cos(sub_.yaw) * cp};
    const Vec3 d = n.pos - frontPoint();
    if (f.x * d.x + f.y * d.y + f.z * d.z >= 0) netMoves_->set(netModel_->ob, 9, n.dist, 0, 0, uint32_t(clockMs_));
  }
  // FUN_00523c00 (asm 0x524029): hits on other moving objects (not the own SARAC DAT_00642d94, not the towed +0x394),
  // type 0xE package / 0xF net, once per object (+0x228): animals and police boats ignore both types (FUN_00402870 /
  // FUN_0046d790); a transport ship in flight would take +0x210 (A78)
}

int World::netRadius(int phase, int t) {
  constexpr int D = 600;  // DAT_005dadcc
  if (phase == 1) {
    if (t < 1000) return t * D / 8 / 500;
    if (t < 1500) return (t - 1000) * D / 8 / 500 + D / 4;
    if (t < 2000) return (t - 1500) * D / 8 / 500 + D * 3 / 8;
    if (t < 2500) return (t - 2000) * D / 8 / 500 + D / 2;
    if (t < 3000) return (t - 2500) * D / 8 / 500 + D * 5 / 8;
    if (t < 3500) return (t - 3000) * D / 8 / 500 + D * 3 / 4;
    return (t - 3500) * D / 8 / 500 + D * 7 / 8;
  }
  if (phase == 2) return D;
  if (phase != 3) return 0;
  if (t < 500) return D - t * D / 8 / 500;
  if (t < 1000) return D * 7 / 8 - (t - 500) * D / 8 / 500;
  if (t < 1500) return D * 3 / 4 - (t - 1000) * D / 8 / 500;
  if (t < 2000) return D * 5 / 8 - (t - 1500) * D / 8 / 500;
  if (t < 2500) return D / 2 - (t - 2000) * D / 8 / 500;
  if (t < 3000) return D * 3 / 8 - (t - 2500) * D / 8 / 500;
  return D / 4 - (t - 3000) * D / 4 / 500;
}

int World::debugNetCopyRadius(uint16_t station) const {
  Vec3 p, d;
  int r = 0;
  return station != 0 && netFrame(station, p, d, r) ? r : -1;
}

bool World::debugTowFollow(Vec3& pos, float& yaw, float& pitch, float& roll, int a[3], const Vec3& tpos, float tyaw,
                           float tpitch, float troll, int ms, int steps) {
  TowFollow f = towFollowOfRows(pos, yaw, pitch, roll);
  bool hooked = false;
  for (int i = 0; i < steps; ++i) hooked = towFollowStep(f, tpos, tyaw, tpitch, troll, ms) || hooked;
  pos = f.pos;
  yaw = f.yaw;
  pitch = f.pitch;
  roll = f.roll;
  a[0] = f.a1;
  a[1] = f.a2;
  a[2] = f.a3;
  return hooked;
}

bool World::netFrame(uint16_t station, Vec3& pos, Vec3& dir, int& radius) const {
  if (station == 0) {
    if (!net_ || net_->phase < 0) return false;
    pos = net_->pos;
    dir = net_->dir;
    radius = netRadius(net_->phase, net_->t);
    return true;
  }
  for (const WeaponCopy& c : weaponCopies_)  // the station's net (0x0F, proxy class 0x4E2B)
    if (c.station == station && c.type == 0x0F) {
      pos = c.pos;
      dir = c.dir;
      radius = netRadius(c.netPhase, c.netT);  // FUN_0052ad30 of the copy (its own phase, FUN_0052a550)
      return true;
    }
  return false;
}

std::vector<std::array<float, 2>> World::membersInNet(int animal, uint16_t station) const {
  std::vector<std::array<float, 2>> v;
  Vec3 np, nd, nside, nup;
  int R = 0;
  if (!netFrame(station, np, nd, R)) return v;
  netAxes(nd, nside, nup);
  for (const Vec3& m : animalMembers(animal)) {
    const Vec3 d = m - np;
    float a = d.x * nside.x + d.y * nside.y + d.z * nside.z, b = d.x * nup.x + d.y * nup.y + d.z * nup.z;
    const float r = std::hypot(a, b);
    if (r > float(R)) {  // asm 0x4057ea: radius > net radius -> stored radius = net radius
      const float f = r > 0 ? float(R) / r : 0.0f;
      a *= f;
      b *= f;
    }
    v.push_back({a, b});
  }
  return v;
}

bool World::schoolInNet(const AnimalPos& ap, const AnimalType& ty) const {
  if (!net_) return false;
  const int R = netRadius(net_->phase, net_->t);
  if (R <= 0) return false;
  const Vec3 side = ap.side(), up = ap.up(), dir = ap.dir;
  std::array<Vec3, 9> pts;
  int k = 0;
  for (int sx : {-1, 1})
    for (int sy : {-1, 1})
      for (int sz : {-1, 1})
        pts[size_t(k++)] = ap.pos + side * (0.5f * float(sx * ty.distRight)) + up * (0.5f * float(sy * ty.distUp)) +
                           dir * (0.5f * float(sz * ty.distDir));
  pts[8] = ap.pos;
  Vec3 nside, nup;
  netAxes(net_->dir, nside, nup);
  for (const Vec3& p : pts) {
    const Vec3 d = p - net_->pos;
    const float a = d.x * nside.x + d.y * nside.y + d.z * nside.z, b = d.x * nup.x + d.y * nup.y + d.z * nup.z;
    const float n = d.x * net_->dir.x + d.y * net_->dir.y + d.z * net_->dir.z;
    if (std::hypot(a, b) < float(R) && std::fabs(n) < 200.0f) return true;
  }
  return false;
}

void World::netSchools() {
  // foreign nets: the school stays while the station's net copy exists (FUN_00406670(0) releases it)
  std::erase_if(netted_, [&](const NettedSchool& s) {
    if (s.station == 0) return false;
    Vec3 p, d;
    int r;
    Animal& an = animals_.animals()[size_t(s.animal)];
    if (an.dead || (!netFrame(s.station, p, d, r) && clockMs_ - s.since > double(kNetCatchMs))) {
      if (an.state == 7) an.state = 0;
      return true;
    }
    return false;
  });
  if (net_ && net_->phase >= 0 && !destroyed()) {  // DAT_00643988: a net exists
    for (const AnimalPos& ap : animalsNear(net_->pos, 20000)) {
      Animal& an = animals_.animals()[size_t(ap.index)];
      const AnimalType& ty = animals_.types()[size_t(an.type)];
      if (!ty.group || an.state != 0 || an.dead) continue;
      if (ap.dir.x == 0 && ap.dir.y == 0 && ap.dir.z == 0) continue;  // +0x32 == 0
      if (!schoolInNet(ap, ty)) continue;
      NettedSchool ns;
      ns.animal = ap.index;
      ns.since = clockMs_;
      ns.local = membersInNet(ap.index, 0);  // FUN_00405360 -> FUN_004056a0: polar in the net plane
      netted_.push_back(ns);
      an.state = 7;
      if (netRefineries_) animalNet_.push_back({9, ap.index, 0, 0, ap.pos, {}, {}, false});  // 0x2C FUN_004ac890
      if (player_ && !netRefineries_) awardPoints(player_->points, prizes_, kPtFishInNet, an.count);
    }
    return;
  }
  // the own net is gone: the schools in it are caught
  for (auto it = netted_.begin(); it != netted_.end();) {
    if (it->station != 0) { ++it; continue; }
    Animal& an = animals_.animals()[size_t(it->animal)];
    const AnimalType& ty = animals_.types()[size_t(an.type)];
    an.state = 0;
    an.dead = true;  // vtable +0x30(0)
    an.damage = std::max(an.hp, an.damage);
    if (netRefineries_) {  // 0x13 FUN_004ac1d0 with the place (no carcass: the members were in the net)
      Vec3 p;
      animalPos(it->animal, p);
      animalNet_.push_back({5, it->animal, 0, 0, p, {0, 0, 1}, {0, 1, 0}, true});
    }
    if (!destroyed() && !inCapsule() && player_)
      if (const CatalogItem* item = catalog_.find(ty.trupIndex)) {
        bool any = false;
        for (int k = 0; k < an.count; ++k) {  // FUN_004105f0: until one does not fit
          if (cargo::addCaught(*player_, catalog_, *item) < 0) break;
          any = true;
        }
        message_ = any ? catalog_.text(399) + "\n" + catalog_.text(400) : catalog_.text(547) + "\n" + catalog_.text(548);
        nextMessageMs_ = 5000;
      }
    it = netted_.erase(it);
  }
}

void World::explodeMine(size_t i) {
  const Mine m = mines_[i];
  mines_.erase(mines_.begin() + long(i));
  if (mixer_) playAt(Sfx::Blow, m.pos, 1.0f);
  spawnEffect("OBJECT\\EXPL\\EXPL.BI", m.pos);  // FUN_005223e0 / FUN_005226e0 / FUN_00522a90
  // FUN_00533420 / FUN_00542d20: object radii +0x88 (SARAC 4000) full, +0x8C (8000) a third
  // damage type (EDX): lying mine FUN_005494d0 4; moving ones FUN_00533420 with their object number +0x214 (combat
  // mine 127 FUN_005223e0, floating mine 0x84 FUN_005226e0, depth charge 0x80 FUN_00522a90)
  const int type = mineDamageType(m);
  const Vec3 d = sub_.pos - m.pos;
  const int dmg = mineBlast(m.damage, std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z));
  if (dmg > 0 && ship_ && !destroyed()) damageShip(dmg, 0, type);
  // transport ships: radii FUN_00552f40 = 4000 / FUN_00552f50 = 8000 (third); moving mines FUN_00533420: all callers pass
  // param_4 = 1, so the phase filter vtable +0x74 (FUN_005528c0: not phases 0..3) is skipped; lying mines
  // FUN_005494d0 apply it
  for (size_t k = transports_.size(); k-- > 0;) {
    if (m.fixed && transportPhase(transports_[k]) < 4) continue;  // FUN_005494d0 filters with vtable +0x74
    const Vec3 e = transports_[k].pos - m.pos;
    const float de = std::sqrt(e.x * e.x + e.y * e.y + e.z * e.z);
    if (de < 4000) damageTransport(k, m.damage);
    else if (de < 8000) damageTransport(k, m.damage / 3);
  }
  if (m.fixed) {  // a lying (terrain) mine, object 127 / 132 (+0x124 > 100 -> damage +0x12C): FUN_00519850 / FUN_0051d3a0
    hitOutposts(m.pos, m.damage, -1, true);
    hitRefineryTowers(m.pos, m.damage, -1, true);
  }
}

void World::updateMines() {
  if (netMines_) return;  // multiplayer: the server moves and checks the mines (A216); saved ones wait offline
  for (size_t i = 0; i < mines_.size();) {
    Mine& m = mines_[i];
    if (m.fuse) {  // +0x190 set by a blast (FUN_0051f080): goes off in its next tick
      explodeMine(i);
      continue;
    }
    const Vec3 d = sub_.pos - m.pos;
    const int dist = fx::length3(int(d.x), int(d.y), int(d.z));
    // proximity (vtable +0x84 of the SARAC = 2000): lying (terrain) mines from the player update FUN_004b66a0 ->
    // FUN_005494d0: |d| <= SARAC radius +0x18 + 2000; armed depth charges FUN_00522a90: |d| < mine radius +0x18 + 2000;
    // then the gap to the SARAC box (Submarine::mineGap: inside, or |p - E| < 2000); mines without a city tag (+0x128
    // & 7, no "Smart") hit everybody, Smart: the own SARAC is a friend
    const int pre = m.fixed ? sub_.radius() + 2000 : (mineModel_ ? mineModel_->ob.radius : 0) + 1999;
    const int gap = dist <= pre ? sub_.mineGap(m.pos) : -1;
    if ((m.fixed || (m.kind == 2 && m.timer <= 0)) && gap >= 0 && gap < 2000 && !m.smart) {
      explodeMine(i);
      continue;
    }
    if (m.fixed && !m.smart) {
      // FUN_00533d40 (asm 0x534482): every other mover with vtable +0x74 (transport ships from phase 4) ->
      // FUN_005494d0(ship, +0x84 = FUN_00552f30 = 2000, friend check 1); offline the cities are never at war (+0x168
      // only set in mode 0x83), so a Smart mine spares them like the own SARAC
      const int tpre = (transportModel_ ? transportModel_->ob.radius : 0) + 2000;
      bool hitT = false;
      for (const Transport& tr : transports_) {
        if (transportPhase(tr) < 4) continue;
        const Vec3 e = tr.pos - m.pos;
        if (fx::length3(int(e.x), int(e.y), int(e.z)) > tpre) continue;
        const int g = transportMineGap(tr, m.pos);
        if (g >= 0 && g < 2000) { hitT = true; break; }
      }
      if (hitT) { explodeMine(i); continue; }
    }
    if (m.fixed) { ++i; continue; }
    if (mineMoveTick(m, [this](float x, float z) { return groundHeight(x, z); })) {
      // FUN_0054a240; only objects with +0x10 (buildings) make it go off (FUN_005223e0: +0x244 = 1, return 0)
      if (int hit = -1; insideObject(m.pos, mineModel_ ? mineModel_->ob.radius : 0, -1, &hit) && hit >= 0 &&
                        instances_[size_t(hit)].building) {
        explodeMine(i);
        continue;
      }
    }
    ++i;
  }
}

bool World::targetPos(int target, Vec3& p) const {
  if (target >= kSaracTarget && target < kTransportTarget) {  // a foreign SARAC
    for (const RemoteSubs::View& v : remote_)
      if (kSaracTarget + v.station == target && v.fresh && !v.capsule) { p = v.pos; return true; }
    return false;
  }
  if (target >= kTransportTarget) {
    for (const Transport& t : transports_)
      if (kTransportTarget + t.id == target) { p = t.pos; return true; }
    return false;
  }
  return animalPos(target, p) && !animals_.animals()[size_t(target)].dead;
}

bool World::animalPos(int i, Vec3& p) const {
  if (i < 0 || i >= int(animals_.animals().size())) return false;
  float yaw;
  animals_.position(animals_.animals()[size_t(i)], clockMs_, [this](float x, float z) { return groundHeight(x, z); },
                    p.x, p.y, p.z, yaw);
  return true;
}

namespace {
using AI3 = std::array<int, 3>;
int div1024a(int v) { return (v + ((v >> 31) & 0x3FF)) >> 10; }
void norm3a(int v[3]) {  // FUN_00553290(10)
  const int l = fx::length3(v[0], v[1], v[2]);
  if (l != 0) for (int k = 0; k < 3; ++k) v[k] = fx::shiftDiv(v[k], 10, l);
}
bool crossA(const int a[3], const int b[3], int out[3]) {  // FUN_00553370: n(a x b) (false = zero, out (1024, 0, 0))
  const int c[3] = {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - b[0] * a[1]};
  const int l = fx::length3(c[0], c[1], c[2]);
  if (l == 0) { out[0] = 0x400; out[1] = 0; out[2] = 0; return false; }
  for (int k = 0; k < 3; ++k) out[k] = fx::shiftDiv(c[k], 10, l);
  return true;
}
bool eq3(const int a[3], const int b[3]) { return a[0] == b[0] && a[1] == b[1] && a[2] == b[2]; }
// FUN_00403420 (ECX animal; target T, time t, start t0, start direction S): turn +0x32 from S towards T with 100 / 1024
// turns per second; acos1024 of the clamped (T . S) >> 10 = whole angle; perpendicular p2 = n(n(S x T) x S) ((dir.z,
// 0, -dir.x) when +0x32 == -T); dir = sin(a) p2 + cos(a) S, FUN_00553290(10)
void turnTowards(int dir[3], const int T[3], uint32_t t, uint32_t t0, const int S[3]) {
  if (eq3(dir, T)) return;
  int c = div1024a(T[0] * S[0] + T[1] * S[1] + T[2] * S[2]);
  if (std::abs(c) > 0x400) c = c >= 0 ? 0x400 : -0x400;
  const uint32_t a = (t * 100u - t0 * 100u) / 1000u;
  if (uint32_t(fx::acos1024(c)) <= a) { dir[0] = T[0]; dir[1] = T[1]; dir[2] = T[2]; return; }
  int nT[3] = {-T[0], -T[1], -T[2]}, p1[3] = {0, 0, 0}, p2[3];
  if (eq3(dir, nT)) { p1[0] = dir[2]; p1[1] = 0; p1[2] = -dir[0]; }
  else crossA(S, T, p1);
  if ((p1[0] == 0 && p1[1] == 0 && p1[2] == 0) || !crossA(p1, S, p2)) { dir[0] = T[0]; dir[1] = T[1]; dir[2] = T[2]; return; }
  const int ai = int(a & 0x3FF), sn = fx::sin1024(ai), cs = fx::cos1024(ai);
  for (int k = 0; k < 3; ++k) dir[k] = sn * p2[k] + cs * S[k];
  norm3a(dir);
}
}  // namespace

bool World::nearRefineryOrOutpost() const {
  // FUN_00404c30: the SARAC (x, z) within 20000 of a refinery (DAT_0064372c, +0x10 / +0x14) or 25000 of an outpost
  // (DAT_00643964, 12 entries)
  const int px = int(sub_.pos.x), pz = int(sub_.pos.z);
  for (const Refinery& r : refineries_.refineries)
    if (fx::length2(px - r.x, pz - r.z) < 20000) return true;
  for (const Outpost& o : outposts_)
    if (fx::length2(px - o.x, pz - o.z) < 25000) return true;
  return false;
}

void World::startAttack(int index, uint32_t t, uint32_t resume, uint16_t target) {
  // vtable +0x48 = FUN_00404740(t, target 0, resume): not with the capsule (+0x388); state 1 (FpCoor from +0x26 / +0x32,
  // FUN_00404a90); new attack: +0x96 = +0x52 = t, return point +0x5A = position, +0x66 = direction; resumed (secondary
  // attack, resume = +0x52): +0x52 stays, +0x96 = t, return point / direction = the path at +0x52
  Animal& an = animals_.animals()[size_t(index)];
  if (target == 0 && inCapsule()) return;
  an.state = 1;
  an.target = target;
  for (int k = 0; k < 3; ++k) { an.fp[k] = an.pos[k]; an.fp[3 + k] = an.dir[k]; }
  if (resume == 0) {
    an.t96 = an.t52 = t;
    for (int k = 0; k < 3; ++k) { an.ret[k] = an.pos[k]; an.pathDir[k] = an.dir[k]; }
  } else {
    an.t52 = resume;
    an.t96 = t;
    animals_.pathPose(an, double(resume) + an.phase, [this](float x, float z) { return groundHeight(x, z); }, an.ret,
                      an.pathDir);
  }
}

void World::endAttack(Animal& an, uint32_t t) {
  // vtable +0x4C = FUN_00404810: +0x96 = t, +0x7E = return point - position; zero -> 3 (turn to the path direction,
  // +0x8A = direction); else FUN_00553290(10), +0x72 = position, +0x8A = direction, state 5. Online the end of an
  // attack on the own player goes to the server (0x14 FUN_004ac1a0, +0xA6 == 0; the receivers call it with 0)
  if (netRefineries_ && an.target == 0 && an.state == 1 && !animalEndQuiet_)  // value = 1: the collision
    animalNet_.push_back({3, int(&an - animals_.animals().data()), animalEndCollision_ ? 1 : 0, 0, {}, {}, {}, false});
  an.target = 0;
  an.t96 = t;
  for (int k = 0; k < 3; ++k) an.back[k] = an.ret[k] - an.pos[k];
  for (int k = 0; k < 3; ++k) an.turnFrom[k] = an.dir[k];
  if (an.back[0] == 0 && an.back[1] == 0 && an.back[2] == 0) { an.state = 3; return; }
  norm3a(an.back);
  for (int k = 0; k < 3; ++k) an.from[k] = an.pos[k];
  an.state = 5;
}

void World::updateAnimals() {
  if (animalSquares_.empty() || !terrain_) return;
  const float half = float(terrain_->width) * float(terrain_->cellSize) / 2;
  const int sx = int((sub_.pos.x + half) / 131072.0f), sz = int((sub_.pos.z + half) / 131072.0f);
  const uint32_t t = uint32_t(clockMs_);
  const int P[3] = {int(sub_.pos.x), int(sub_.pos.y), int(sub_.pos.z)};
  // player +0x190 destroyed, +0x388 capsule; +0x404 (cloak) does not exist here (A128)
  const bool playerGone = destroyed() || inCapsule();
  auto ground = [this](float a, float b) { return groundHeight(a, b); };
  auto len3 = [](const int a[3], const int b[3]) { return fx::length3(a[0] - b[0], a[1] - b[1], a[2] - b[2]); };
  const bool online = netRefineries_;
  if (online && sx >= 0 && sz >= 0 && sx < 32 && sz < 32 && animalSquareAsked_ != sx * 32 + sz) {
    // FUN_004b9230: the player's square changed -> 0x37 with its first animal (FUN_00483290)
    animalSquareAsked_ = sx * 32 + sz;
    if (!animalSquares_[size_t(sx * 32 + sz)].empty())
      animalNet_.push_back({8, animalSquares_[size_t(sx * 32 + sz)].front(), 0, 0, {}, {}, {}, false});
  }
  for (int ddx = -1; ddx <= 1; ++ddx)
    for (int ddz = -1; ddz <= 1; ++ddz) {
      const int x = sx + ddx, z = sz + ddz;
      if (x < 0 || z < 0 || x > 31 || z > 31) continue;
      for (int i : animalSquares_[size_t(x * 32 + z)]) {
        Animal& an = animals_.animals()[size_t(i)];
        const AnimalType& ty = animals_.types()[size_t(an.type)];
        if (an.dead || !ty.attack) continue;
        const int dmgPerc = an.hp ? int((long long)an.damage * 100 / an.hp) : 0;  // +0x4E * 100 / +0x4A
        int T[3] = {P[0], P[1], P[2]};  // the attacked SARAC (+0xA6): own player or a foreign one
        const bool remoteTarget = an.state == 1 && an.target != 0;
        const bool targetGone = remoteTarget && !animalTargetPos(an.target, T);
        // ---- transitions (vtable +0x24, 0x403CD0) ----
        switch (an.state) {
          case 0:  // 0x403CED
            if (an.state == 0 && !an.noAttack && dmgPerc < ty.maxAttackDamagePerc && !playerGone &&
                len3(an.pos, P) < ty.attackDistance && !nearRefineryOrOutpost()) {
              // (AttackOnlyOnce bit +0x24 & 0x40 is only set in the network game)
              if (!online) {
                startAttack(i, t, 0);
                break;
              }
              // 0x403DF0..0x403E34: another SARAC (0x4E22) within AttackDistance + 2000 -> +0x9E = 1; else 0x12
              // (FUN_004ac170) and state 6 until the server answers (vtable +0x50(6, 0))
              bool other = false;
              for (const RemoteSubs::View& v : remote_) {
                const int q[3] = {int(v.pos.x), int(v.pos.y), int(v.pos.z)};
                if (!v.capsule && len3(an.pos, q) < ty.attackDistance + 2000) other = true;
              }
              if (other) {
                an.noAttack = true;
                break;
              }
              // A283: with the animal's pose on this screen now (the start of the chase the server
              // referees): the path at t - +0x26 is still the last tick's (the movement follows the transitions),
              // after a change of the square much older
              int q[3], qd[3] = {an.dir[0], an.dir[1], an.dir[2]};
              animals_.pathPose(an, animals_.pathTime(an, t), ground, q, qd);
              animalNet_.push_back({0, i, 0, 0, {float(q[0]), float(q[1]), float(q[2])},
                                    {float(qd[0]), float(qd[1]), float(qd[2])}, {}, false});
              an.state = 6;
            }
            break;
          case 1:  // 0x403EA2 (a foreign target: its proxy gone, time and return distance; the end comes as 0x14)
            if (remoteTarget ? targetGone || t - an.t52 >= 150000u || len3(an.ret, an.pos) >= 20000
                             : playerGone || dmgPerc >= ty.maxAttackDamagePerc || nearRefineryOrOutpost() ||
                                   t - an.t52 >= 150000u || len3(an.ret, an.pos) >= 20000)
              endAttack(an, t);
            break;
          case 5:  // 0x403FFD: turned -> 2, +0x96 = t, +0x9A = t + distance * 1000 / 400
            if (eq3(an.dir, an.back)) {
              an.state = 2;
              an.t96 = t;
              an.t9a = t + uint32_t(len3(an.ret, an.pos) * 1000 / 400);
            }
            break;
          case 2:  // 0x404094
            if (eq3(an.ret, an.pos)) {
              an.state = 3;
              for (int k = 0; k < 3; ++k) an.turnFrom[k] = an.dir[k];
              an.t96 = t;
            } else if (ty.attackSecondary && !playerGone && t - an.t96 > uint32_t(ty.timeSecondary ? ty.timeSecondary : 3000) &&
                       t - an.t52 <= 120000u && len3(an.pos, P) < ty.attackDistance && len3(an.ret, P) < ty.attackDistance &&
                       !nearRefineryOrOutpost()) {
              startAttack(i, t, an.t52);  // FUN_00404740(+0x52, 0, clock)
              if (online && an.state == 1)  // 0x95 FUN_004ada90 with +0x52 (and the animal's pose)
                animalNet_.push_back({4, i, 0, int(t - an.t52), {float(an.pos[0]), float(an.pos[1]), float(an.pos[2])},
                                      {float(an.dir[0]), float(an.dir[1]), float(an.dir[2])}, {}, false});
            }
            break;
          case 3:  // 0x404216: aligned with the path direction -> 4, +0x56 = t
            if (eq3(an.dir, an.pathDir)) { an.state = 4; an.t56 = t; }
            break;
          case 4:  // 0x404255: the double path time has caught up -> 0
            if (t - an.t56 > an.t56 - an.t52) an.state = 0;
            break;
          default: break;
        }
        // ---- movement (vtable +0x18, FUN_00403660) ----
        int pathD[3] = {an.dir[0], an.dir[1], an.dir[2]};
        if (an.state == 0 || an.state == 6 || an.state == 4) {
          animals_.pathPose(an, animals_.pathTime(an, t), ground, an.pos, pathD);  // FUN_00401ba0 (position only)
        } else if (an.state == 1) {
          chase::step(an, T, ground);  // FUN_00403660 state 1 (shared with the server's referee)
          an.t96 = t;
        } else if (an.state == 2) {  // straight back at 400 cm/s from +0x72, y >= ground + 100
          if (t < an.t9a) {
            const int e = int(t - an.t96);
            for (int k = 0; k < 3; ++k) an.pos[k] = an.from[k] + div1024a(((an.dir[k] * e) / 1000) * 400);
            const int g = int(groundHeight(float(an.pos[0]), float(an.pos[2])));
            if (an.pos[1] < g + 100) an.pos[1] = g + 100;
          } else {
            for (int k = 0; k < 3; ++k) an.pos[k] = an.ret[k];
          }
        }
        // ---- FUN_004810a0 after the movement: (x, z) distance to the SARAC; >= 100000: state 0 (vtable +0x50(0, 0)),
        // +0x9E = 0, inactive; >= 25000: simplified (+0x6C, +0x9E = 0, no direction); else full (+0x68) and the direction
        // +0x1C(t, 1) (0x403C00): path direction FUN_00401f50 in 0 / 4 / 6, FUN_00403420 turns in 3 / 5 ----
        const int d2 = fx::length2(P[0] - an.pos[0], P[2] - an.pos[2]);
        if (d2 >= 100000) {
          an.state = 0;
          an.noAttack = false;
        } else if (d2 >= 25000) {
          an.noAttack = false;
        } else if (an.state == 0 || an.state == 4 || an.state == 6) {
          for (int k = 0; k < 3; ++k) an.dir[k] = pathD[k];
        } else if (an.state == 3) {
          turnTowards(an.dir, an.pathDir, t, an.t96, an.turnFrom);
        } else if (an.state == 5) {
          turnTowards(an.dir, an.back, t, an.t96, an.turnFrom);
        }
      }
    }
}

const std::vector<std::array<int, 3>>& World::animalPoints(int animal, const Model& am) const {
  // object +0x118: the deformed copy of the drawn points (FUN_004a0540, MoveState::shown), else the point list
  // (current positions of the move groups, MoveState::verts; the base points without moves)
  if (const auto it = animalMoves_.find(animal); it != animalMoves_.end() && it->second) {
    if (it->second->shown.size() == am.ob.points.size()) return it->second->shown;
    if (it->second->verts.size() == am.ob.points.size()) return it->second->verts;
  }
  return am.ob.points;
}

void World::startBleed(int animal, int delayMs, const Vec3& at) {
  // FUN_00402940: projection of the hit onto the forward row (+0x80, >> 10), nearest model point by z (first minimum;
  // the deformed copy +0x118 when present, else the point list)
  if (animal < 0 || animal >= int(animals_.animals().size())) return;
  const Model* am = animalModels_[size_t(animals_.animals()[size_t(animal)].type)];
  if (!am || am->ob.points.empty()) return;
  const auto& pts = animalPoints(animal, *am);
  for (const AnimalPos& ap : animalsNear(25000)) {
    if (ap.index != animal) continue;
    const Vec3 d = at - ap.pos;
    const int proj = (int(std::lround(ap.dir.x * 1024)) * int(d.x) + int(std::lround(ap.dir.y * 1024)) * int(d.y) +
                      int(std::lround(ap.dir.z * 1024)) * int(d.z)) >> 10;
    int best = -1, bestD = 0x7fffffff;
    for (size_t k = 0; k < pts.size(); ++k)
      if (const int dz = std::abs(proj - pts[k][2]); dz < bestD) { bestD = dz; best = int(k); }
    // FUN_0047fc40(id, delay, 900000, object, point): +0x10 = clock + delay, +0x14 = clock + 900000
    bleeds_.push_back({animal, uint32_t(clockMs_) + uint32_t(delayMs), uint32_t(clockMs_) + 900000u, best});
    if (netRefineries_ && best >= 0) animalNet_.push_back({6, animal, best, 0, {}, {}, {}, false});  // 0x35 FUN_004acb80
    return;
  }
}

World::AnimalPos World::animalFrame(const AnimalPos& ap, const AnimalType& ty) const {
  AnimalPos fr = ap;
  if (ty.group && ty.faceOrientation) {  // FUN_004068f0: +0x80 = (+0x74 - camera) with y 0, normalised
    const float dx = ap.pos.x - cam_.pos.x, dz = ap.pos.z - cam_.pos.z;
    const float l = std::sqrt(dx * dx + dz * dz);
    if (l > 0) fr.dir = {dx / l, 0, dz / l};
  }
  return fr;
}

void World::updateBleeds() {  // FUN_0047fc80 per entry; 0 -> removed (FUN_00425720)
  if (bleeds_.empty()) return;
  const std::vector<AnimalPos> near = animalsNear(25000);
  const uint32_t now = uint32_t(clockMs_);
  for (size_t i = 0; i < bleeds_.size();) {
    Bleed& b = bleeds_[i];
    const AnimalPos* ap = nullptr;
    for (const AnimalPos& a : near)
      if (a.index == b.animal) ap = &a;
    const Animal& an = animals_.animals()[size_t(b.animal)];
    // object +0x18 / its record +0x20c with the same id, not dead (+0x24 & 2, FUN_00402c50), +0x14 not passed
    if (!ap || an.dead || now > b.end) { bleeds_.erase(bleeds_.begin() + long(i)); continue; }
    if (b.next < now) {
      const Model* am = animalModels_[size_t(an.type)];
      const auto& p = animalPoints(b.animal, *am)[size_t(b.point)];  // +0x118 or the point list
      // point x / y / z on the side (+0x98) / up (+0x8C) / forward (+0x80) rows: blood.bi 200 ms, direction 0,
      // +0xAC 2000, +0xB0 0, size object +0x18 / 10 + 50, darken (asm 0x47ff81)
      // the display object's frame: for a school its place and rows (FUN_00406f10 restores +0x74 after drawing the
      // members; FaceOrientation rows from FUN_004068f0)
      const AnimalPos fr = animalFrame(*ap, animals_.types()[size_t(an.type)]);
      const Vec3 at = fr.pos + fr.side() * float(p[0]) + fr.up() * float(p[1]) + fr.dir * float(p[2]);
      if (const BiAnim* bl = anim("OBJECT\\BLOOD\\BLOOD.BI")) {
        Effect e{bl, at, 200, am->ob.radius / 10 + 50, 0};
        e.rise = 2000;
        e.op = 2;
        e.emit = Effect::Emit::None;
        effects_.push_back(e);
      }
      b.next += uint32_t(debrisRng_.range(300, 400));
    }
    ++i;
  }
}

void World::hitAnimal(int index, int amount, const Vec3& at) {
  Animal& an = animals_.animals()[size_t(index)];
  const bool died = animals_.damage(an, amount);
  // no blood on the hit itself: the clouds come from the falling pieces (FUN_00543460)
  // FUN_00402e50: survived a hit with damage -> vtable +0x40 (FUN_004032c0: +0x3C = !+0x38, alive, state 0) -> +0x44
  // (FUN_00402ef0: +0x46 = clock, state 8 = fleeing along the path). SMALL_ATTACK_ANIMAL +0x38 = 1: no reaction.
  if (!died && !an.dead && amount != 0 && !animals_.types()[size_t(an.type)].attack && !animals_.types()[size_t(an.type)].group &&
      (an.state == 0 || (an.state == 8 && uint32_t(clockMs_) - an.t46 > 100000u))) {  // 8 ends after 100 s (FUN_004030a0)
    an.state = 8;
    an.t46 = uint32_t(clockMs_);
    if (netRefineries_) animalNet_.push_back({7, index, 0, 0, {}, {}, {}, false});  // 0xBB FUN_004ae600
  }
  if (!died) return;
  const AnimalType& ty = animals_.types()[size_t(an.type)];
  if (netRefineries_) {  // 0x13 FUN_004ac1d0 (asm 0x4028c0..): the drawn object's position and rows, shredded (+0x70)
    AnimalNet k{5, index, 0, 0, at, {0, 0, 1}, {0, 1, 0}, an.shredded};
    Vec3 p;
    if (animalPos(index, p)) k.pos = p;
    for (const AnimalPos& ap : animalsNear(k.pos, 100))
      if (ap.index == index) { k.dir = ap.dir; k.up = ap.up(); }
    animalNet_.push_back(k);
  }
  // FUN_00402870: points AnimalKill[TrupIndex - 60] (the range check 0x40291a is always true, A126); online the server
  // answers event 0x1F with 0 (the original server ends at 0x1E, A264)
  if (player_ && !netRefineries_) awardPoints(player_->points, prizes_, kPtAnimalKill, ty.trupIndex - 60);
  if (an.shredded) {  // asm 0x481123: FUN_0052ba40(pos, 200 ms, light 1, size radius / 2, op 0, sound 1)
    // vtable 0x5957fc: draw = ret -> an invisible expl.bi that only lights (FUN_0052b5c0) for its 21 frames
    const Model* am = size_t(an.type) < animalModels_.size() ? animalModels_[size_t(an.type)] : nullptr;
    if (Effect* e = spawnEffect("OBJECT\\EXPL\\EXPL.BI", at, 200, am ? am->ob.radius / 2 : 0, true)) {
      e->op = 0;
      e->visible = false;
      e->emit = Effect::Emit::Bleed;
    }
  }
  if (an.shredded || ty.trupIndex <= 0) return;
  if (const CatalogItem* it = catalog_.find(ty.trupIndex)) dropPieces(index, *it);  // FUN_005491d0 -> FUN_00543750
}

void World::areaDamageAnimals(const Vec3& at, int damage, int exclude) {
  for (const AnimalPos& ap : animalsNear(at, 2000)) {  // FUN_00533320 on the animal objects (radius +0x18)
    if (ap.index == exclude) continue;  // the direct target (param_4)
    const Vec3 d = ap.pos - at;
    const float dist = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z) -
                       animalRadius_[size_t(animals_.animals()[size_t(ap.index)].type)];
    const int dmg = dist <= 0 ? damage : dist <= 500 ? damage / 4 : dist <= 1000 ? damage / 8 : 0;
    if (dmg > 0) hitAnimal(ap.index, dmg, ap.pos);
  }
}

void World::explode(const Vec3& at, int damage, bool skipSub, const Vec3* projDir, bool byPlayer, int skipRemote, int type) {
  if (mixer_) playAt(Sfx::Blow, at, 1.0f);
  // FUN_00542d20: OBJECT\EXPL\EXPL.BI (graphics option DAT_0060f29e = 1; 0 = LOWEXPL.BI), 100 ms per frame
  spawnEffect("OBJECT\\EXPL\\EXPL.BI", at);
  // FUN_00533320: every moving object (the own SARAC too) by FUN_00575e72(distance) minus its radius (+0x18 = model
  // radius): < 1 full, <= R/2 a quarter, <= R an eighth (R = 1000, towards zero); part = vtable +0x44(projectile)
  // (FUN_00520650 face of the SARAC box towards the projectile; 0 without a projectile)
  const int dist = fx::length3(int(std::lround(sub_.pos.x - at.x)), int(std::lround(sub_.pos.y - at.y)),
                               int(std::lround(sub_.pos.z - at.z))) - int(subRadius());
  int dmg = dist < 1 ? damage : dist <= 500 ? damage / 4 : dist <= 1000 ? damage / 8 : 0;
  if (skipSub) dmg = 0;  // the direct target is excluded (FUN_00533320)
  if (dmg > 0 && ship_ && !destroyed())
    damageShip(dmg, projDir ? sub_.hitFace(at, *projDir, int(subRadius())) : 0, type);  // Player vtable +0x48
  // foreign SARACs (proxy objects) get the same bands; forwarded only for the player's own projectiles (A211)
  if (byPlayer)
    for (size_t i = 0; i < remote_.size(); ++i) {
      if (int(i) == skipRemote || !remote_[i].fresh) continue;
      auto it = remoteModels_.find(remote_[i].shipClass);
      const int r = it != remoteModels_.end() && it->second ? it->second->ob.radius : 500;
      const Vec3 d = remote_[i].pos - at;
      const int dd = fx::length3(int(std::lround(d.x)), int(std::lround(d.y)), int(std::lround(d.z))) - r;
      const int rd = dd < 1 ? damage : dd <= 500 ? damage / 4 : dd <= 1000 ? damage / 8 : 0;
      if (rd > 0) hitRemote(i, rd, type, 1, projDir ? remoteFace(i, at, *projDir) : 0);
    }
}

}  // namespace sarac
