// World (game/world.h), outpost guns, life support, capsules, bubbles, particles, depth and artifacts.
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

void World::hitOutposts(const Vec3& at, int damage, int hitInst, bool area) {
  // direct hit (FUN_00533500 on a platform / gun object): Player+0x178+city*4 = 1 and box damage (FUN_0051bce0);
  // explosions (FUN_0051ccd0 -> FUN_0051bd60, only lying mines): boxes within 2500 cm, full damage < 1500, else a third
  // (no attacker flag). Direct hit = the hit object (hitInst) is the platform / gun (FUN_00533500); explosions only
  // for outposts whose corner +0x10/+0x14 lies within 20000 cm in the plane (FUN_00576028), distance in 3D to the
  // part point +0x24..+0x2C (FUN_00575e72, outpostPartPoint)
  auto remember = [&](int oi) {
    if (!player_) return;
    Player::OutpostState st{oi, {}};
    for (const OutpostPart& p : outposts_[size_t(oi)].platforms) st.boxes.push_back(p.box);
    auto& v = player_->outposts;
    auto it = std::find_if(v.begin(), v.end(), [&](const Player::OutpostState& x) { return x.index == oi; });
    if (it != v.end()) *it = st; else v.push_back(st);
  };
  for (int oi = 0; oi < int(outposts_.size()); ++oi) {
    Outpost& o = outposts_[size_t(oi)];
    if (area && std::hypot(at.x - float(o.x), at.z - float(o.z)) >= 20000) continue;
    const int ownerBefore = sarac::outpostOwner(o);
    bool changed = false;
    auto dist = [&](int k) {
      const Vec3 q = outpostPartPoint(oi, k);
      return std::sqrt((at.x - q.x) * (at.x - q.x) + (at.y - q.y) * (at.y - q.y) + (at.z - q.z) * (at.z - q.z));
    };
    int hitPlatform = -1;  // FUN_0051cf90: the platform whose object was hit
    for (int k = 0; hitInst >= 0 && k < int(o.platforms.size()) && k < int(outpostLinks_.platformInst[size_t(oi)].size()); ++k)
      if (outpostLinks_.platformInst[size_t(oi)][size_t(k)] == hitInst) hitPlatform = k;
    for (int gi = 0; hitInst >= 0 && gi < int(o.guns.size()) && gi < int(outpostLinks_.gunInst[size_t(oi)].size()); ++gi) {
      const OutpostPart& g = o.guns[size_t(gi)];
      if (outpostLinks_.gunInst[size_t(oi)][size_t(gi)] == hitInst && o.platforms[size_t(g.platform)].box)
        attackedCities_ |= 1u << o.platforms[size_t(g.platform)].box;  // FUN_0051cfd0 -> FUN_0051c210
    }
    if (hitPlatform < 0 && !area) continue;
    if (netRefineries_) {  // FUN_0051bce0 / FUN_0051bd60 online: own direct hits go to the server (0x46), blasts are
      if (hitPlatform >= 0 && o.platforms[size_t(hitPlatform)].box) {  // the server's (0xA2)
        attackedCities_ |= 1u << o.platforms[size_t(hitPlatform)].box;
        outpostLinks_.out.push_back({2, oi, hitPlatform, o.platforms[size_t(hitPlatform)].box, std::min(damage, 255), {}, {}});
      }
      continue;
    }
    for (int k = 0; k < int(o.platforms.size()); ++k) {
      OutpostPart& p = o.platforms[size_t(k)];
      if (!p.box) continue;
      int dmg = 0;
      if (k == hitPlatform) {
        attackedCities_ |= 1u << p.box;
        dmg = damage;
      } else if (area) {
        dmg = outpostBoxBlast(damage, dist(k));
      }
      if (dmg > 0 && damageControlBox(o, k, dmg)) changed = true;
    }
    if (changed) {
      refreshOutpost(oi);
      remember(oi);
      if (ownerBefore != 0 && sarac::outpostOwner(o) == 0) {  // FUN_0051cbf0: "%s %s" + kind + 255 "ist deaktiviert"
        const int kindText = o.kind == Outpost::SupplyShop ? 47 : o.kind == Outpost::Repair ? 282 : 283;
        msg_.text = cityNameBySel(ownerBefore) + " " + catalog_.text(281) + " " +
                   catalog_.text(kindText) + " " + catalog_.text(255);
        msg_.nextMs = 5000;  // FUN_0043a880(1, 5000, ..) asm 0x51cc61
      }
    }
  }
}

// FUN_004c39f0 (Player_OutpostGunFlags, end of FUN_004b66a0 / FUN_004bb610): with the outpost manager, not in the
// capsule (+0x388) and in the zone of any outpost (FUN_0051d0d0) the cities at war / that banned the player without
// his beacon get their flag (sticky: the attack flags of FUN_0051c210 / FUN_0051bcfd stay too) and +0x18C is set;
// otherwise all five are cleared (asm 0x4c3a62)
void World::updateGunFlags() {
  bool zone = false;
  if (!inCapsule())
    for (const Outpost& o : outposts_)
      if (sarac::inOutpostGunZone(o, sub_.pos.x, sub_.pos.z)) {
        zone = true;
        break;
      }
  if (!zone) {
    attackedCities_ = 0;
    return;
  }
  int war = 0;
  for (int c = 1; c <= 4; ++c)
    if (atWar(homeSelId_, c)) war |= 1 << (c - 1);
  const int banned = player_ ? player_->banned & 0xF : 0;
  const int beacons = player_ ? cargo::beaconCityMask(*player_, catalog_) : 0;
  attackedCities_ |= unsigned(sarac::outpostGunCities(war, banned, beacons)) << 1 | 1u << 5;
}

void World::updateOutpostGuns() {
  const float tick = kTickSeconds;
  for (size_t i = 0; i < lasers_.size();) {  // lasers (game/outpost_lasers.h)
    Laser& l = lasers_[i];
    bool end = laserStep(l, tick);
    end = end || l.pos.y <= groundHeight(l.pos.x, l.pos.z);
    if (!end && sub_.insideBox(l.pos)) {  // collision with the SARAC box (FUN_0054a240 / vtable +0x1C)
      end = true;
      // a laser at a proxy does no damage here (A272: the target's own client fires its own lasers at it)
      if (!l.visual && ship_ && !destroyed()) damageShip(kLaserDamage, sub_.hitFace(l.pos, l.dir, int(subRadius())));
    }
    if (!end && l.visual && remoteHitBy(l.pos, 0) >= 0) end = true;  // ends at the proxy (its client applies hits)
    if (end) lasers_.erase(lasers_.begin() + long(i));
    else ++i;
  }
  // FUN_0051bff0 walks every mover with the flag [+0x178 + city * 4] (own SARAC and proxies; the receiver of 0x0A sets
  // a proxy's +0x17C..+0x188 from status +0x13 bits 4..7 and +0x18C = 1 always), round robin after the last target
  // (+0x44). **approximation** (own rule, A272): the own SARAC keeps its own 2000 ms clock and alone takes damage here;
  // the proxies get a second round robin on another 2000 ms clock whose lasers are only seen (they end at the proxy
  // without damage) - the target's client fires at it itself, so every SARAC is still shot at once per 2000 ms and gun
  // as in the original, without double hits
  bool anyProxy = false;
  for (const RemoteSubs::View& v : remote_) anyProxy |= v.fresh;
  if (attackedCities_ == 0 && !anyProxy) return;  // nobody to shoot at (only movers with the city flag are targets)
  for (size_t oi = 0; oi < outposts_.size(); ++oi) {
    Outpost& o = outposts_[oi];
    const float dp = std::hypot(sub_.pos.x - o.building.x, sub_.pos.z - o.building.z);
    o.gunsActive = gunsActiveAfter(o.gunsActive, dp);
    if (!o.gunsActive) continue;
    for (size_t gi = 0; gi < o.guns.size(); ++gi) {
      OutpostPart& g = o.guns[gi];
      int city = o.platforms[size_t(g.platform)].box;
      if (city == 0) city = 5;
      // FUN_0051bfc0 (once at the set-up, FUN_0051c9b0): gun object position +0x74.. (ground - smallest y, FUN_0054c8c0)
      // with y + 0x21C
      Vec3 muzzle{float(g.x), groundHeight(float(g.x), float(g.z)) + 0x21c, float(g.z)};
      if (oi < outpostLinks_.gunInst.size() && gi < outpostLinks_.gunInst[oi].size())
        muzzle = instances_[size_t(outpostLinks_.gunInst[oi][gi])].pos + Vec3{0, float(0x21c), 0};
      // one shot at a target (the velocity +0x160.. for the lead)
      const auto shoot = [&](const Vec3& tpos, const Vec3& vel, bool visual) {
        Vec3 dir;
        if (!laserAim(muzzle, float(o.building.x), float(o.building.z), tpos, vel, dir)) return false;
        if (!laserModel_) laserModel_ = model("object\\weapon\\laser\\laser.ob");
        Laser ls{muzzle, dir, 0};
        ls.visual = visual;
        lasers_.push_back(ls);
        return true;
      };
      if (clockMs_ - g.lastShotMs >= kGunIntervalMs && (attackedCities_ & (1u << city)) &&
          shoot(sub_.pos, sub_.velocity(), false))
        g.lastShotMs = clockMs_;
      if (clockMs_ - g.remoteShotMs < kGunIntervalMs) continue;
      const RemoteSubs::View* next = nextLaserTarget(remote_, city, g.remoteLast);
      if (!next) continue;
      g.remoteLast = next->station;
      if (shoot(next->pos, next->vel, true)) g.remoteShotMs = clockMs_;
    }
  }
}

void World::rememberRefinery(int ri) {
  {  // remember for the savegame
    const Refinery& r = refineries_.refineries[size_t(ri)];
    Player::RefineryState rs{ri, r.state, {}};
    rs.ownerCity = r.ownerCity;
    for (const RefineryPlace& pl : r.places) {
      rs.levels.push_back(pl.level);
      rs.damages.push_back(pl.damage);
      rs.placed.push_back(pl.placedS);
    }
    auto& v = player_->refineries;
    auto it = std::find_if(v.begin(), v.end(), [&](const Player::RefineryState& x) { return x.index == ri; });
    if (it != v.end()) {
      rs.eco = std::move(it->eco);
      rs.autoTransport = it->autoTransport;
      rs.account = it->account;
      *it = std::move(rs);
    } else {
      v.push_back(std::move(rs));
    }
  }
}

LifeSupport::Input World::lifeInput() const {
  LifeSupport::Input in;
  in.engines = sub_.engines;
  in.throttlePct = sub_.throttlePercent();
  in.lightMode = lightMode_;  // 1 full (0.1 per minute), 2 half (0.05), 3 marker only (0)
  in.docked = tow_.towedBy != 0;  // Player +0x1BC (towed): no base load, no engine energy
  if (player_)
    for (int b = 0; b < int(player_->cargo.size()); ++b)
      if (cargo::anchorOf(*player_, b) == b && b < int(player_->cargoState.size()) && player_->cargoState[size_t(b)] == 2)
        if (const CatalogItem* it = catalog_.find(player_->cargo[size_t(b)]); it && it->artifact != CatalogItem::Artifact::None)
          ++in.artifacts;
  return in;
}

void World::startCapsule(bool oxygen) {
  if (capsuleTimer_ >= 0) return;
  // Multiplayer: FUN_004bf7b0 -> Net_SendDestroyed with the shooter of the destroying hit (0 = none)
  destroyedPending_ = true;
  destroyedBy_ = lastRemoteHit_;
  destroyedType_ = oxygen ? DamageKind::Oxygen : lastDamageType_;  // FUN_004b66a0 (asm 0x4b681d): suffocation 0xB
  if (ffOption_) { ffStopAll(); ffCmd(0x80, 1); }  // FUN_004be760: FUN_004c4720 + effect 0x80
  capsuleTimer_ = 0;
  wreckPos_ = sub_.pos;  // FUN_004be760 copies position + matrix into the wreck; FUN_004bb330 the capsule
  ambient_.reset = true;  // FUN_004be760 -> FUN_00458b40 (view of the capsule)
  spawnEffect("OBJECT\\EXPL\\EXPL.BI", sub_.pos);  // FUN_004be760 -> FUN_0052b1f0(expl.bi, pos, 100)
  {  // FUN_004bb330: the capsule at the player position, direction = forward row +0x80 with y = 0, normalised
    // (|(x, z)| < 10 -> (0, 0, 1024)), up (0, 1024, 0); state 1 after FUN_004bb400 has no motion case in FUN_004bb610
    const int* f = sub_.fwdRow();
    const int l = fx::length2(f[0], f[2]);
    capsuleDir_ = l < 10 ? Vec3{0, 0, 1} : Vec3{float(f[0]) / float(l), 0, float(f[2]) / float(l)};
  }
  {  // FUN_004be760: wreck object (vtable 0x5928F4, the ship model, matrix of the player) -> FUN_00534540
    double r[3], u[3], f[3];
    sub_.frame(r, u, f);
    spawnDebris(subModel_, sub_.pos, {float(r[0]), float(r[1]), float(r[2])}, {float(u[0]), float(u[1]), float(u[2])},
                {float(f[0]), float(f[1]), float(f[2])});
  }
  if (!capsuleModel_) capsuleModel_ = model("object\\escape\\escape.ob");
  if (autopilot_) autopilotOff(0);
  if (mixer_) {  // FUN_004be760: TOESCAPE (FUN_00459790); the expl.bi sprite (FUN_0052b1f0) plays BLOW22
    mixer_->play(Sfx::ToEscape, 1.0f);
    playAt(Sfx::Blow, sub_.pos, 1.0f);
  }
  // FUN_004bb400: 201 "Fluchtkapsel aktiviert" + [202 "wegen Sauerstoffmangels"] + 175 "Bereitmachen zur Rückkehr" +
  // 176 "nach" + home city name
  msg_.text = catalog_.text(201) + (oxygen ? " " + catalog_.text(202) : "") + " - " + catalog_.text(175) + " " +
             catalog_.text(176) + " " + homeCity_;
  lightMode_ = 3;  // FUN_004beb10(3) in capsule mode
  // FUN_004be760(1) (destroyed, not the capsule release Alt+P) in the full game: a BEACON (FUN_005596c0) with the
  // points (+0xA8), home city (+0xAC) and expulsion bits (+0xB0) of the player is set free 100 cm below the SARAC
  // (FUN_00521ab0 -> FUN_00521e90, a salvage object the tractor beam can catch)
  if (!selfDestruct_ && player_)
    for (const CatalogItem& it : catalog_.items)
      if (it.keyword == "BEACON") {
        const Model* bm = model(it.model);
        Carcass c{&it, bm, sub_.pos, sub_.yaw, nextCarcassKey_--};
        c.beaconPoints = int(player_->points);
        c.beaconHome = homeSelId_;
        c.beaconBanned = player_->banned;
        dropFromSub(c);
        break;
      }
}

void World::dropOverboard(int itemId, int count, int damage) {
  const CatalogItem* it = catalog_.find(itemId);
  if (!it) return;
  for (int i = 0; i < count; ++i) {
    Carcass c{it, model(it->model), sub_.pos, sub_.yaw, nextCarcassKey_--};
    c.damage = damage;
    dropFromSub(c);
  }
}

void World::dropFromSub(Carcass c) {
  // FUN_00521ab0 with ECX = the player: direction = horizontal heading (+0x84 < 0x3FC, else (0, 0, 1024)), +0x154 =
  // the player's speed, +0x238 = 0, FUN_00522110(1000, 0)
  std::array<int, 3> d{0, 0, 1024};
  if (std::abs(std::sin(sub_.pitch)) * 1024.0f < float(0x3FC))
    d = {int(std::lround(std::sin(sub_.yaw) * 1024)), 0, int(std::lround(std::cos(sub_.yaw) * 1024))};
  dropFrom(c, sub_.pos, d, int(std::lround(sub_.speed)), 0, 1000, 0, true);
}

void World::dropFrom(Carcass c, const Vec3& p, const std::array<int, 3>& d, int speed, int vs, int hi, int lo,
                     bool visible) {
  // FUN_00521ab0: 100 cm below the object; param 7 = 0 -> CARGO_UNVISIBLE_OBJECT (vtable 0x592e98); +0x238 = vs;
  // FUN_00522110(hi, lo): drift direction FUN_0047b1f0(0, 0x3FF) -> (sin, 0, cos) (FUN_0047b0e0 / FUN_0047b060),
  // drift speed FUN_0047b1f0(lo, hi) (own rand state)
  auto rnd = [this](int a, int b) { return pieceRand_.range(a, b); };
  const int a = rnd(0, 0x3FF);
  c.ddir = {fx::sin1024(a), 0, fx::cos1024(a)};
  c.ds = rnd(lo, hi);
  c.vs = vs;
  c.unseen = !visible;
  dropSalvage(c, {p.x, p.y - 100, p.z}, d, speed);
}

void World::updateOrbit(float dt) {
  if (view_ != View::External) return;  // the handlers act only in view mode 3 (DAT_00634450 == 3)
  orbit_.step(int(dt * 1000.0f), int(subRadius()));
}

void World::startDormant() {  // FUN_004c07a0: state 1 (3 for a capsule +0x388 - no dormant there here)
  if (destroyed()) return;
  // again while running (Esc reopens the screen): back to state 1, whose ticks set +0x29C = 20 (countdown restarts)
  const bool first = dormantMs_ < 0;
  if (autopilot_) autopilotOff(0);
  dormantMs_ = 20;  // +0x29C = 0x14 in state 1
  dormantState_ = 1;
  dormantMsgMs_ = 0;
  if (first && mixer_) mixer_->play(Sfx::Warning, 0.8f);  // first tick (+0x29C == 0): FUN_00459790(0x12) = WARNING
}

void World::updateBubbles() { ambient_.updateBubbles(gfx_.visualEffects, cam_.pos, frameMs_); }  // FUN_00535b20

void World::drawParticles(uint16_t* fb) {
  ambient_.drawn = 0;
  if (!gfx_.visualEffects) { ambient_.particles.clear(); return; }  // FUN_00532ef0 frees them when switched off
  // FUN_00531580: only when the player is deeper than 10000 (+0x214; remote camera: sea level - camera y + 30000)
  const int d = view_ == View::Photo ? int(seaLevel() - cam_.pos.y) + 30000 : depth();
  if (d <= 10000) return;
  constexpr int kSize = 0x1000;  // DAT_00643bf8
  auto range = [&](int a, int b) { return ambient_.range(a, b); };  // FUN_0047b1f0
  const int cx = int(cam_.pos.x), cy = int(cam_.pos.y), cz = int(cam_.pos.z);
  // re-scattered only on DAT_00643c84 (view FUN_00458b40, teleport FUN_004c2e70 / FUN_004db770, return to the sea
  // FUN_005321a0 -> FUN_00532e50, debug jumps FUN_00460a20 / FUN_00460a40); otherwise far particles wrap back by
  // 2 * 0x1000 per axis and frame (FUN_00536050)
  ambient_.scatter(cx, cy, cz);
  const int step = std::max(1, int(frameMs_) >> 5);  // DAT_00640e70 >> 5
  // FUN_0044fd80: level = depth / 256 + DAT_006202a4 / 16 (+ headlight mask byte / 16; the original table is stored
  // column by column: [(x & ~1) * 0x80 + (y + DAT_006202c8) >> 1]); > 15 -> not drawn; colour RGB(50,150,250) fogged
  const int dark = int(cam_.fogBias * 256.0f);
  const uint16_t base = uint16_t((50 >> 3) << 11 | (150 >> 2) << 5 | (250 >> 3));
  const float f = rast_.focal();
  const int c0[3] = {cx, cy, cz};
  // A314: other screen sizes - offsets by H / 480, dots of u x u pixels, the side limit by the wider view
  const int W = scrW_, H = scrH_, u = std::max(1, (H + 240) / 480);
  const float side = std::max(1.0f, float(W) * 480.0f / (float(H) * 640.0f));
  auto put = [&](int x, int y, int w, uint16_t c) {
    for (int dy = 0; dy < u; ++dy)
      for (int k = 0; k < w * u; ++k)
        if (x + k >= 0 && x + k < W && y + dy >= 0 && y + dy < H) fb[size_t(y + dy) * W + x + k] = c;
  };
  for (Particle& q : ambient_.particles) {  // FUN_00536050
    bool wrapped = false;
    for (int a = 0; a < 3 && !wrapped; ++a) {  // one axis per frame, then nothing else
      if (q.p[a] < c0[a] - kSize) { q.p[a] += 2 * kSize; wrapped = true; }
      else if (q.p[a] > c0[a] + kSize) { q.p[a] -= 2 * kSize; wrapped = true; }
    }
    if (wrapped) continue;
    const int px = q.p[0], py = q.p[1], pz = q.p[2];
    q.p[0] += step;  // the drift in x (always)
    const Vec3 c = rast_.toCamera({float(px), float(py), float(pz)});
    if (c.z <= 0 || c.z > kSize) continue;
    const int size = 3 - int(c.z * 1024.0f) / (1 << 20);  // 3 - (d << 10 >> (DAT_00643bf0 - 2)), DAT_00643bf0 = 22
    if (size < 1) continue;
    if (std::fabs(c.y) > c.z / 2 || std::fabs(c.x) > c.z * side) continue;
    const int sx = int(rast_.centerX()) + int(c.x * f / c.z), sy = int(rast_.centerY()) - int(c.y * f / c.z);
    if (sx < 2 || sx >= W - 2 || sy < 0 || sy >= H) continue;
    auto colourAt = [&](int x, int y) -> int {
      int level = int(c.z) / 256 + (dark >> 4);
      if (const int mi = headlightMaskImage(); mi >= 0 && !maskTable_.empty()) {
        const int mx = std::clamp((x - maskX0_) >> 1, 0, maskW_ - 1), my = (y + maskOff_) >> 1;  // A314: edge columns
        if (my < maskH_) level += maskTable_[size_t(my) * maskW_ + mx] >> 4;
      }
      if (level > 15) return -1;
      return int(rast_.fogMix(base, float(level) / 16.0f));
    };
    const int col = colourAt(sx, sy);
    if (col < 0) continue;
    const int scale = (kSize << 10 << 4) / std::max(1, int(c.z * 1024.0f));  // (DAT_006439b4 << 4) / d
    const int w = size, x0 = size == 3 ? -u : 0;
    put(sx + x0, sy, w, uint16_t(col));
    for (int k = 0; k < 8; ++k) {
      const int x = sx + ((q.ox[k] * scale) >> 4) * H / 480, y = sy + ((q.oy[k] * scale) >> 4) * H / 480;
      if (x < 2 || x >= W - 2 || y < 0 || y >= H) continue;
      const int ck = colourAt(x, y);
      if (ck >= 0) put(x + x0, y, w, uint16_t(ck));
    }
    ++ambient_.drawn;
    const int r = range(-step, step);  // drift after drawing: the same random step on all three axes
    q.p[0] = px + step + r;
    q.p[1] = py + r;
    q.p[2] = pz + r;
  }
}

int World::depth() const {
  return std::max(500, int(seaLevel() - sub_.pos.y) + 30000);
}

int World::depthDamageRate(int d, int t, bool artefact) {
  if (d < 1000) return t * 10;
  if (d < 5000) return t;
  if (!artefact) {
    if (d > 450000) return t * 10;
    if (d > 400000) return t;
    if (d > 390000) return t / 10;
  }
  return 0;
}

bool World::tooDeepForDormant() const {  // FUN_004d6e30: DAT_005c718c (390000) < sea - ground + 30000
  return seaLevel() - groundHeight(sub_.pos.x, sub_.pos.z) + 30000.0f > 390000.0f;
}

void World::setSubWorldPose(float x, float y, float z, float yaw) {
  sub_.pos = {x, std::max(y, groundHeight(x, z) + 300), z};
  sub_.setAngles(yaw, 0, 0);
  sub_.resetMotion();
  updateCamera();
}

int World::applySessionGapDamage(long long elapsedMs) {
  if (!ship_ || elapsedMs <= 0) return 0;
  long long t = std::min<long long>(elapsedMs, 0x7fffffffLL / 10);
  if (player_ && depth() > 390000) {
    // FUN_004bb100: longest remaining time of the deep hull (0x39) / damper (0x3A) artifacts; the deep hull protects
    // for (deep - damper), both consume that time (exhausted ones are removed)
    long long deep = 0, damp = 0;
    std::vector<int> bays;
    for (int b = 0; b < int(player_->cargo.size()); ++b) {
      if (cargo::anchorOf(*player_, b) != b) continue;
      const CatalogItem* it = catalog_.find(player_->cargo[size_t(b)]);
      if (!it || (it->artifact != CatalogItem::Artifact::DeepHull && it->artifact != CatalogItem::Artifact::Damper)) continue;
      const long long left = it->artifactLifeMs - std::max(0, player_->cargoFill[size_t(b)]);
      (it->artifact == CatalogItem::Artifact::DeepHull ? deep : damp) = std::max(it->artifact == CatalogItem::Artifact::DeepHull ? deep : damp, left);
      bays.push_back(b);
    }
    if (deep > 0) {
      deep = std::min(deep, t);
      damp = std::min(damp, t);
      const long long prot = damp < deep ? deep - damp : 0;
      t -= prot;
      for (int b : bays) {
        const CatalogItem* it = catalog_.find(player_->cargo[size_t(b)]);
        const long long use = it->artifact == CatalogItem::Artifact::DeepHull ? prot : damp;
        const long long used = std::max(0, player_->cargoFill[size_t(b)]) + use;
        if (used >= it->artifactLifeMs) cargo::remove(*player_, b);
        else cargo::setFill(*player_, b, int(used));
      }
    }
  }
  const int dmg = depthDamageRate(depth(), int(t));
  if (dmg > 0) damageShip(dmg, 0);
  return dmg;
}

void World::updateArtifacts() {
  artFlags_ = {};  // FUN_004b65d0 clears +0x400..+0x41C before the life support (FUN_00415f30)
  const bool fired = fired_;
  fired_ = false;  // asm 0x4b682d: +0x3FC = 0 after the tick
  if (!player_ || !ship_) { sub_.afterburner = false; sub_.relaxSpeed = 1.0; return; }
  const bool energy = !life_.outOfEnergy(*ship_) && !destroyed();  // FUN_004077d0: +0x380 != 0
  struct Act { int bay; const CatalogItem* it; };
  std::vector<Act> act;
  bool damper = false;
  for (int b = 0; b < int(player_->cargo.size()); ++b) {
    if (cargo::anchorOf(*player_, b) != b || b >= int(player_->cargoState.size()) || player_->cargoState[size_t(b)] != 2)
      continue;  // installed state only
    const CatalogItem* it = catalog_.find(player_->cargo[size_t(b)]);
    if (!it || it->artifact == CatalogItem::Artifact::None || !energy) continue;
    act.push_back({b, it});
    if (it->artifact == CatalogItem::Artifact::Damper) damper = true;  // FUN_00418cc0
  }
  // FUN_00415f30 / FUN_00416160: the effects are suppressed by the own damper (FUN_00418cc0) or by a foreign one
  // nearby (FUN_00535110); only the own one is reported in 0x0A (status +7 bit 28)
  const bool ownDamper = damper;
  if (!damper && !act.empty()) damper = foreignDamperNear();
  for (const Act& a : act) {  // FUN_00407840
    int& used = player_->cargoFill[size_t(a.bay)];
    used = std::max(0, used) + 20;
    if (a.it->artifactLifeMs > 0 && used > a.it->artifactLifeMs) {  // FUN_0040eaa0: gone
      cargo::remove(*player_, a.bay);
      continue;
    }
    for (int c : cargo::cellsOf(*player_, a.bay)) player_->cargoFill[size_t(c)] = used;
    using A = CatalogItem::Artifact;
    if (a.it->artifact == A::Sonar || a.it->artifact == A::Sight) {
      // FUN_00407890 / FUN_004078f0: fired (+0x3FC) -> +0xC8 = 60000; else +0xC8 > 0 -> -20; else without damper the
      // flag +0x400 (sonar) / +0x404 (sight). Both together keep the police from attacking (FUN_0046f530)
      int& t = cloakMs_[a.bay];
      if (fired) t = 60000;
      else if (t > 0) t -= kTickMs;
      else if (!damper) (a.it->artifact == A::Sonar ? artFlags_.sonar : artFlags_.sight) = true;
      continue;
    }
    if (damper) continue;  // effect suppressed (param != 0)
    switch (a.it->artifact) {
      case A::DeepHull: artFlags_.deepHull = true; break;        // FUN_004079b0
      case A::Afterburner: artFlags_.afterburner = true; break;  // FUN_00407970
      case A::Repair: artFlags_.repair = true; break;            // FUN_00407990
      case A::Chaff: artFlags_.chaff = true; break;              // FUN_00407a10 (decoy, other players)
      case A::Shield: artFlags_.shield = true; break;            // FUN_004079d0: +0x414 (drawn in mode 3)
      case A::Copy: artFlags_.copy = true; break;    // +0x408 (SONOPRO): sonar copies at the others
      case A::Blind: artFlags_.blind = true; break;  // +0x418 (ANTISON): sent to the others
      default: break;  // dummies: nothing
    }
  }
  for (auto it = cloakMs_.begin(); it != cloakMs_.end();) {  // the timer belongs to the artefact object in that bay
    const CatalogItem* c = it->first < int(player_->cargo.size()) ? catalog_.find(player_->cargo[size_t(it->first)]) : nullptr;
    const bool keep = c && (c->artifact == CatalogItem::Artifact::Sonar || c->artifact == CatalogItem::Artifact::Sight);
    it = keep ? std::next(it) : cloakMs_.erase(it);
  }
  artFlags_.damper = ownDamper;  // Cargo_HasActiveDamper FUN_00418cc0 (status +7 bit 28)
  sub_.afterburner = artFlags_.afterburner;
  sub_.relaxSpeed = cargo::relaxSpeed(*player_, catalog_);  // FUN_004bc190 -> FUN_00411620
  if (artFlags_.repair) ship_->repairTick(20);  // cargo +0x24 -> FUN_00417120(20)
}

// NetSub_DamperNear FUN_00528ce0: proxy damper bit (+0x294) and the wrapped 3D distance FUN_0054d600 to the player
// below 0x3A98 (asm 0x528d02); World_ForeignDamperNear FUN_00535110: any mover of DAT_006439b8 of type 0x4E22 with it
namespace {
constexpr double kForeignDamperReach = 15000.0;  // 0x3A98, FUN_00528ce0 asm 0x528d02 (cm)
}
bool World::foreignDamperNear() const {
  const Vec3 me = subPos();
  const float ww = terrain_ ? float(terrain_->width * terrain_->cellSize) : 0.0f;
  const float wd = terrain_ ? float(terrain_->depth * terrain_->cellSize) : 0.0f;
  auto wrap = [](float d, float size) {
    if (size <= 0) return d;
    if (d > size / 2) return d - size;
    if (d < -size / 2) return d + size;
    return d;
  };
  for (const RemoteSubs::View& v : remote_) {
    if (!v.damper) continue;
    const float dx = wrap(v.pos.x - me.x, ww), dy = v.pos.y - me.y, dz = wrap(v.pos.z - me.z, wd);
    if (std::sqrt(double(dx) * dx + double(dy) * dy + double(dz) * dz) < kForeignDamperReach) return true;
  }
  return false;
}

// FUN_004a2580 asm 0x4a27b8: copy bit rising -> FUN_00528c10 (3 x FUN_0047b1f0(-10000, 10000) for x and z); the
// offsets stay while the bit is set and are rolled anew at the next rising edge
// the sonar copies of FUN_00528c10 - rolled at the rising edge of the copy bit, dropped with it
void World::updateCopyGhosts() {
  for (auto it = copyGhosts_.begin(); it != copyGhosts_.end();) {
    bool keep = false;
    for (const RemoteSubs::View& r : remote_) keep |= r.station == it->first && r.copy;
    it = keep ? std::next(it) : copyGhosts_.erase(it);
  }
  for (const RemoteSubs::View& r : remote_)
    if (r.copy && !copyGhosts_.count(r.station)) {
      std::array<int, 6>& g = copyGhosts_[r.station];
      for (int& o : g) o = debrisRng_.range(-10000, 10000);  // x then z per pair, like the asm order
    }
}

// FUN_00533d40 resets DAT_00603b6c every frame; every foreign SARAC proxy (FUN_00526660) with its jammer (+0x2C0)
// closer than 100000 (FUN_0054d600, wrapped 3D distance) sets it; then FUN_0041f230: jammed by others and neither own
// jammer nor already jammed -> DAT_00603b64 = 1 and text 199 "Deine Funkfrequenzen werden gestört" for 3000 ms; no
// longer jammed and no own jammer -> DAT_00603b64 = 0
void World::updateJammed() {
  bool by = false;
  const Vec3 me = subPos();
  const float ww = terrain_ ? float(terrain_->width * terrain_->cellSize) : 0.0f;
  const float wd = terrain_ ? float(terrain_->depth * terrain_->cellSize) : 0.0f;
  auto wrap = [](float d, float size) {
    if (size <= 0) return d;
    if (d > size / 2) return d - size;
    if (d < -size / 2) return d + size;
    return d;
  };
  for (const RemoteSubs::View& v : remote_) {
    if (!v.jammer || !v.fresh) continue;
    const float dx = wrap(v.pos.x - me.x, ww), dy = v.pos.y - me.y, dz = wrap(v.pos.z - me.z, wd);
    if (std::sqrt(double(dx) * dx + double(dy) * dy + double(dz) * dz) < 100000.0) by = true;
  }
  jammedByOthers_ = by;
  if (by && !jamming_ && !jammedShown_) {
    jammedShown_ = true;
    msg_.text = catalog_.text(199);
    msg_.nextMs = 3000;
  }
  if (!by && !jamming_) jammedShown_ = false;
}

// FUN_00416c60: an item of type 0x27 (RADIO_DESCRAMBLER, vtable 0x58e61c) at its anchor bay anywhere in the cargo ->
// FUN_0041f460 (DAT_00603b68, 0x3C to the server)
bool World::descrambler() const {
  if (!player_) return false;
  for (size_t b = 0; b < player_->cargo.size(); ++b)
    if (const CatalogItem* it = catalog_.find(player_->cargo[b]); it && it->keyword == "RADIO_DESCRAMBLER") return true;
  return false;
}

// FUN_0045fdc0 (key J, kCmdJammer): not in combat mode 0x80; off -> FUN_004168b0(2) (2 energy units, else nothing),
// DAT_00603b60 = clock, DAT_00603b64 = 1 and text 198 "Du störst die Funkfrequenzen" for 3000 ms; on -> off. The
// jamming itself acts on the radio of other players
void World::toggleJammer() {
  if (jamming_) { jamming_ = false; return; }
  if (!ship_ || !ship_->usePower(2)) return;
  jamming_ = true;
  jamStart_ = clockMs_;
  msg_.text = catalog_.text(198);
  msg_.nextMs = 3000;
}

bool World::releaseCapsule() {
  // FUN_00460280: not destroyed (+0x190), +0x290 < 1 (only set while towing another SARAC, FUN_004c0330, or by the
  // network path FUN_004c0610 - always 0 in the single player), DAT_006439c0 == 0 (set from the docking start
  // FUN_00534950 until leaving FUN_005321a0 = our dock run), not dormant (+0x3E8), not in the capsule
  if (!ship_ || destroyed() || docking() || dormantRunning() || inCapsule() || combat_) return false;
  selfDestruct_ = true;
  return true;
}

void World::addPlaced(const CatalogItem& it, bool decor) {
  if (it.zones.empty()) return;
  std::vector<const Model*> vars = itemVariants(it);
  if (vars.empty() || !vars[0]) return;
  if (!decor) itemModels_[&it] = vars[0];
  for (const auto& [zone, weight] : it.zones) zoneItems_[zone].push_back({&it, weight, decor, vars});
}

void World::sortPlaced() {
  for (auto& [zone, v] : zoneItems_)  // FUN_00548ce0 walks the type ids 0..255 in order
    std::sort(v.begin(), v.end(), [](const ZoneEntry& a, const ZoneEntry& b) { return a.item->id < b.item->id; });
}

}  // namespace sarac
