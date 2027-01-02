// Copies of the weapons of other players (game/weapon_copies.h).
#include "game/weapon_copies.h"

#include <algorithm>
#include <cmath>
#include "game/sub.h"
#include "game/tick.h"

namespace sarac {

// Copies of foreign weapons (FUN_004a28a0 loop over the stepInfo entries): found by station, type and running number
// (FUN_00533b60) or created (FUN_00534fa0); position and direction from the entry, the time since the report is caught
// up with the copy's own ticks (Movers_Tick: now - report time, at most 3000 ms), +0xBC(0) shows it again. A copy missing
// from a newer report keeps flying (FUN_004a28a0 removes none) until 0x0F (remoteWeaponEnded) or its owner is gone (0x01;
// OpenSARAC: the owner no longer reports). Own (A215): kLostMs without an entry ends it as well.
void WeaponCopies::ownerLeft(uint16_t station) {
  std::erase_if(list, [&](const WeaponCopy& c) {
    if (c.station != station) return false;
    explode(c, c.pos);
    return true;
  });
  std::erase_if(kingpins, [&](const KingpinCopy& c) { return c.station == station; });
  lastNet.erase(station);
}

void WeaponCopies::clear() {
  list.clear();
  kingpins.clear();
  lastNet.clear();
}

void WeaponCopies::sync(const std::vector<RemoteWeapons>& reports) {
  // A215: an owner who only stopped reporting (out of sight, 4000 ms without a report - A209) is no 0x01:
  // his copies fly on until their 0x0F (relayed to every receiver of their entries), and one without entries for
  // kLostMs ends silently; the explosion belongs to ownerLeft
  std::erase_if(list, [&](const WeaponCopy& c) { return ctx_.clockMs - c.seenMs > kLostMs; });
  std::erase_if(kingpins, [&](const KingpinCopy& c) {
    return std::none_of(reports.begin(), reports.end(), [&](const RemoteWeapons& r) { return r.station == c.station; });
  });
  for (auto it = lastNet.begin(); it != lastNet.end();)
    it = std::any_of(reports.begin(), reports.end(), [&](const RemoteWeapons& r) { return r.station == it->first; })
             ? std::next(it)
             : lastNet.erase(it);
  for (const RemoteWeapons& r : reports) {
    auto [nt, fresh] = lastNet.try_emplace(r.station, r.netTime);
    if (!fresh && r.netTime <= nt->second) continue;
    nt->second = r.netTime;
    for (const WeaponStep& s : r.steps) {
      auto c = std::find_if(list.begin(), list.end(), [&](const WeaponCopy& w) {
        return w.station == r.station && w.type == s.type && w.id == s.id;
      });
      if (c == list.end()) {
        WeaponCopy w;
        w.station = r.station;
        w.type = s.type;
        w.id = s.id;
        // FUN_00534fa0: torpedo.ob (1, 0x13), heavy.ob (2), harpoon.ob (3), packnet.ob (0x0E), net.ob (0x0F)
        w.model = hooks_.model(s.type == WeaponType::HeavyTorpedo ? "object\\weapon\\heavtorp\\heavy.ob"
                               : s.type == WeaponType::Harpoon    ? "object\\weapon\\harpoon\\harpoon.ob"
                               : s.type == WeaponType::NetPackage ? "object\\weapon\\net\\packnet.ob"
                               : s.type == WeaponType::Net        ? "object\\weapon\\net\\net.ob"
                                                                  : "object\\weapon\\torpedo\\torpedo.ob");
        for (const LaunchMark& lm : marks)
          if (lm.station == w.station && lm.type == w.type && lm.id == w.id) {
            w.launched = true;
            w.aimed = lm.aimed;
            w.stealth = lm.stealth;
          }
        // A215: the package copy FUN_0052a0e0 starts with +0x154 = 0 (FUN_00525b40) and +0x158 = 2000;
        // FUN_004a28a0 never sets its speed, so the reported values do not reach it
        if (w.type == WeaponType::NetPackage) {
          w.speed = 0;
          w.maxSpeed = kPackageMaxSpeed;
        }
        list.push_back(w);
        c = list.end() - 1;
      }
      c->pos = s.pos;
      c->dir = s.dir;
      c->roll = s.roll;  // the side row +0x98 of the entry (FUN_004a28a0)
      if (c->type != WeaponType::NetPackage) {
        c->speed = s.speed;
        c->maxSpeed = s.maxSpeed;
      }
      c->hidden = false;
      c->seenMs = ctx_.clockMs;
      bool alive = true;
      for (int ms = std::min(r.ageMs, 3000); alive && ms >= kTickMs; ms -= kTickMs) alive = tick(*c);
      if (!alive) list.erase(c);
    }
    // entry 0xFF (FUN_004a28a0 at 0x4a2a28): the copy of the owner's kingpin found (FUN_00533b60(0x4E29)) or made
    // (FUN_00529030 with the distance); speed, distance, rows +0x80 / +0x98 (+0x8C = their cross product, FUN_00553370),
    // tow target +0x230, then placed (FUN_005290e0)
    auto kc = std::find_if(kingpins.begin(), kingpins.end(),
                           [&](const KingpinCopy& k) { return k.station == r.station; });
    if (!r.kingpin) {
      if (kc != kingpins.end()) kingpins.erase(kc);
      continue;
    }
    if (kc == kingpins.end() || kc->id != r.kingpin->id) {
      if (kc != kingpins.end()) kingpins.erase(kc);
      KingpinCopy k;
      k.station = r.station;
      k.moves = hooks_.kingpinMoves();  // loads object\\weapon\\kingpin\\kingpin.ob on first use
      kingpins.push_back(k);
      kc = kingpins.end() - 1;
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
    for (int ms = std::min(r.ageMs, 3000); ms >= kTickMs; ms -= kTickMs) kingpinTick(*kc);
    hooks_.placeKingpin(*kc);
  }
}

// FUN_00553370: n(a x b), 1024 long
void WeaponCopies::crossNormalized(const int a[3], const int b[3], int out[3]) {
  const double c[3] = {double(a[1]) * b[2] - double(a[2]) * b[1], double(a[2]) * b[0] - double(a[0]) * b[2],
                       double(a[0]) * b[1] - double(a[1]) * b[0]};
  const double l = std::sqrt(c[0] * c[0] + c[1] * c[1] + c[2] * c[2]);
  for (int i = 0; i < 3; ++i) out[i] = l > 0 ? int(std::lround(c[i] * 1024 / l)) : 0;
}

// FUN_00529330 without a tow target: speed +-5 (DAT_005daddc) up to +-1000 (+0x158, the sign kept), distance += mean
// speed * 20 / 1000, then placed. The original never removes a copy here (the owner's report does).
void WeaponCopies::kingpinTick(KingpinCopy& k) {
  if (k.target) return;  // hanging at the tow target: placed only
  const int v = k.speed;
  if (v > 0 && v < 1000) k.speed = std::min(1000, v + 5);
  else if (v < 0 && v > -1000) k.speed = std::max(-1000, v - 5);
  k.dist += perTick(((k.speed + v) / 2));
}

// FUN_0052a550 (20 ms, asm checked with the decompile): without the owner's proxy (DAT_00641808[station - 1]) nothing;
// first tick: +0x234 = |net - (owner + forward * 500 >> 10 - up * 100 >> 10)|; phase 0: 500 ms, then the rings unfold
// (phase 1, t = 0); phase 1: t += 20, after 4000 ms phase 2; phase 2: speed += 40 up to 1000, distance -= speed * 20 /
// 1000, below 301 -> 300 and phase 3 (t = 0); phase 3: folding, at 3500 ms phase 4 (radius 0). The same numbers as the
// own net (updateNet); the copy only shows the net, its place still comes from the owner's reports.
void WeaponCopies::netPhase(WeaponCopy& c) const {
  const RemoteSubs::View* o = nullptr;
  for (const RemoteSubs::View& v : ctx_.remote)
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
        c.netT += kTickMs;
      }
      break;
    case 1:
      c.netT += kTickMs;
      if (c.netT > 4000) c.netPhase = 2;
      break;
    case 2:
      if (c.netSpeed < 1000) c.netSpeed += 40;  // +0x158 = 1000 (FUN_0052a4a0)
      c.netDist += perTick(-c.netSpeed);
      if (c.netDist < 301) {
        c.netDist = 300;
        c.netT = 0;
        c.netPhase = 3;
      }
      break;
    case 3:
      if (c.netT == 3500) c.netPhase = 4;
      c.netT += kTickMs;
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
bool WeaponCopies::tick(WeaponCopy& c) {
  if (c.type == WeaponType::NetPackage) {
    const RemoteSubs::View* o = nullptr;
    for (const RemoteSubs::View& v : ctx_.remote)
      if (v.station == c.station) o = &v;
    if (!o) return false;
    if (c.speed < c.maxSpeed) c.speed += 40;
    c.pkgDist += perTick(c.speed);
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
  if (c.type == WeaponType::Net) netPhase(c);
  int v = c.speed;
  if (c.speed < c.maxSpeed) {
    c.speed = std::min(c.maxSpeed, c.speed + (c.type == WeaponType::Harpoon ? 40 : 10));
    v = (c.speed + v) / 2;
  }
  c.pos = c.pos + c.dir * float(perTick(v));
  if (!c.hidden && hooks_.touches(c)) c.hidden = true;
  if (isTorpedo(c.type) && (c.bubbleMs += kTickMs) > 99) {
    if (!c.hidden) {
      const int back = (c.model ? c.model->ob.minZ : 0) - 100;
      const int d[3] = {int(std::lround(c.dir.x * 1024)), int(std::lround(c.dir.y * 1024)),
                        int(std::lround(c.dir.z * 1024))};
      const Vec3 at{float(int(c.pos.x) + ((d[0] * back) >> 10)), float(int(c.pos.y) + ((d[1] * back) >> 10)),
                    float(int(c.pos.z) + ((d[2] * back) >> 10))};
      hooks_.bubble(at);  // cloud.bi, 200 ms, size 70, rise 500
      ++bubbles;
    }
    c.bubbleMs = 0;
  }
  return true;
}

// FUN_00529840 with +0x146 = 0 (0x0F FUN_004a3290 or the owner's 0x01 FUN_004a33c0): expl.bi, blexpl.bi for the shock
// torpedo (+0x230); harpoon, package and net copies end without one
void WeaponCopies::explode(const WeaponCopy& c, const Vec3& at) {
  if (isTorpedo(c.type)) {
    hooks_.explosion(c.type, at);  // blexpl.bi for the shock torpedo, else expl.bi
    ++explosions;
  }
}

WeaponType WeaponCopies::launcherNetType(int ammoType) {
  switch (ammoType) {
    case 2: return WeaponType::ShockTorpedo;
    case 4: return WeaponType::HeavyTorpedo;
    case 6: return WeaponType::Harpoon;
    default: return WeaponType::LightTorpedo;
  }
}

void WeaponCopies::update() {
  std::erase_if(list, [&](WeaponCopy& c) { return !tick(c); });
  for (KingpinCopy& k : kingpins) {
    kingpinTick(k);
    hooks_.placeKingpin(k);
  }
}

// FUN_004a3290: copy found (or made) by type and number, removed, and with +0x146 = 0 its next tick shows the
// explosion at the reported place: expl.bi (lowexpl.bi without the graphics option), the second torpedo kind blexpl.bi
// 0xAE received (FUN_004a9040): the shooter's torpedo copy (FUN_00529b90) warns (+0x98) and, aimed at the own station
// (+0x244), raises the guided-torpedo warning (+0x9C). The copy is not guided at the receiver either (A267):
// vtable 0x595564 +0x14 FUN_00529de0 holds it at the shooter's proxy for DAT_005dadd0 = 1000 ms (+0x24C), then
// FUN_00529840 runs it straight on (+10 per tick up to +0x158, FUN_004b07d0) - new places only from the shooter's
// stepInfo entries, as weaponCopyTick. Own: the copy itself comes from SubState.weapons; a mark waits up to 3000 ms.
void WeaponCopies::launcherShotFrom(uint16_t station, WeaponType type, uint8_t id, bool atMe, bool stealth) {
  std::erase_if(marks, [&](const LaunchMark& m) { return ctx_.clockMs - m.ms > 3000.0; });
  bool found = false;
  for (WeaponCopy& c : list)
    if (c.station == station && c.type == type && c.id == id) {
      c.launched = true;
      c.aimed = atMe;
      c.stealth = stealth;
      found = true;
    }
  if (!found) marks.push_back({station, type, id, atMe, stealth, ctx_.clockMs});
}

// only the torpedo copies (FUN_00529840: +0x146 = 0 -> FUN_00549140(this, 1), explosion) explode; harpoon
// (FUN_00528e70), package (FUN_0052a140) and net copies end silently (return 0). The mines near the end point are the
// server's (A216): it triggers them once when it accepts the end.
void WeaponCopies::ended(uint16_t station, WeaponType type, uint8_t id, const Vec3& pos) {
  std::erase_if(list, [&](const WeaponCopy& c) { return c.station == station && c.type == type && c.id == id; });
  WeaponCopy c;
  c.type = type;
  explode(c, pos);
}

}  // namespace sarac
