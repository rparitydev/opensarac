// World (game/world.h), torpedoes, schools, pieces and syncing.
#include "game/tick.h"
#include "game/world.h"
#include "game/world_internal.h"
#include "game/blast_rules.h"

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

// the game's fixed 20 ms step (the original runs its movers and timers in 20 ms ticks): every system that runs on
// it, in the original's order; dt of the frame is collected until a whole tick is due
void World::fixedStep(float dt) {
  fixedStepAcc_ += dt;
  while (fixedStepAcc_ >= kTickSeconds) {
    fixedStepAcc_ -= kTickSeconds;
    fixedTick();
  }
}

// one 20 ms tick of every system
void World::fixedTick() {
  updateMines();
  updateWeaponCopies();
  updateSalvage();
  updatePieces();
  if (player_ && (!mines_.empty() || !player_->mines.empty())) syncMines();
  updateNet();
  netSchools();
  kingpinTick();
  updateAnimals();
  updateGunFlags();
  updateOutpostGuns();
  updatePolice();
  updateDebris();
  updateArtifacts();
  updateTowerFlights(kTickSeconds);
  updateUnitFlights(kTickSeconds);
  updateSellQuestion();
  updateCatch();
  updateBoxFlights(kTickSeconds);
  updateTargeting();
  updateTransports(kTickSeconds);
  updateGates();  // FUN_00534aa0
  updateRefineryLifts();
  if (player_ && (!transports_.ships.empty() || !player_->transports.empty())) syncTransports();
  payJammer();
  updateJammed();
  updateOwnTrails();
  updateEngineBubbles();
  updateSmokers();
  updateBleeds();  // FUN_004810a0 -> FUN_0047fc80
  updateSpriteEffects();
  updateTorpedoes();
}

// FUN_0041f3e0 (from the player update FUN_004b66a0): a running jammer costs 2 energy units every 10000 ms; without
// them it switches off (DAT_00603b60 = 0, DAT_00603b64 = 0 unless jammed by others DAT_00603b6c)
void World::payJammer() {
  if (jamming_ && clockMs_ - jamStart_ > 9999) {
    jamStart_ = clockMs_;
    if (!ship_ || !ship_->usePower(2)) jamming_ = false;
  }
}

// own SARAC: FUN_004bac10 in the cabin views (the camera object, views other than 3/10/11/12): at the camera +
// forward * rand(500, 800) + the two other camera rows * rand(-300, 300) (>> 10); outside FUN_00521c60 (vtable
// +0x70): at the SARAC + rand(-r/2, r/2) per axis (r = +0x18)
Vec3 World::ownPuffPoint() {
  const bool outside = view_ == View::External || view_ == View::Seraphim || view_ == View::Photo;
  if (!outside) {
    const Vec3 origin = rast_.toCamera(cam_.pos);
    auto row = [&](Vec3 axis) { return rast_.toCamera(cam_.pos + axis); };
    const Vec3 cx = row({1, 0, 0}) - origin, cy = row({0, 1, 0}) - origin, cz = row({0, 0, 1}) - origin;
    const Vec3 fwd{cx.z, cy.z, cz.z}, up{cx.y, cy.y, cz.y}, side{cx.x, cy.x, cz.x};
    const float upCm = float(debrisRng_.range(-300, 300)), sideCm = float(debrisRng_.range(-300, 300)),
                forwardCm = float(debrisRng_.range(500, 800));
    return cam_.pos + up * upCm + side * sideCm + fwd * forwardCm;
  }
  const int halfRadius = int(subRadius()) / 2;
  return sub_.pos + Vec3{float(debrisRng_.range(-halfRadius, halfRadius)),
                         float(debrisRng_.range(-halfRadius, halfRadius)),
                         float(debrisRng_.range(-halfRadius, halfRadius))};
}

// the own SARAC's smoke and sparks when it is damaged
void World::updateOwnTrails() {
  if (trails_.smoke.tick()) {  // next after rand(30, 60) ms
    // FUN_0052c060(cloud.bi, .., 250, 0, 2500, 300, 0, ..)
    spawnEffect("OBJECT\\CLOUD\\CLOUD.BI", ownPuffPoint(), {.frameMs = 250, .sizeCm = 300});
    trails_.smoke.next = debrisRng_.range(30, 60);
  }
  if (trails_.sparks.tick()) {  // the same places (asm 0x4baeca.. / 0x521d50..), next after rand(20, 30) ms
    // FUN_0052c060(blexpl.bi, .., 50 ms, light 1, rise 0, size 100, op 1), then FUN_004c5800: +0xB0 = SARAC speed
    // (+0x154), +0xB4..BC = its forward row (+0x80) - the spark drifts with the SARAC
    if (Effect* effect =
            spawnEffect("OBJECT\\EXPL\\BLEXPL.BI", ownPuffPoint(), {.frameMs = 50, .sizeCm = 100, .fixedFile = true})) {
      effect->emit = Effect::Emit::None;
      effect->cloudClass = true;
      const float cp = std::cos(sub_.pitch);
      const Vec3 forward{std::sin(sub_.yaw) * cp, std::sin(sub_.pitch), std::cos(sub_.yaw) * cp};
      effect->drift = forward * float(perTick(int(sub_.speed)));
    }
    trails_.sparks.next = debrisRng_.range(20, 30);
  }
}

// engine bubbles: own SARAC (FUN_004b66a0, +0x19C = engines on; class 0x4E22: EnginesBackward while the throttle
// +0x15C < 0, z - speed / 20) and the MAAT boats (FUN_0046d6d0: +0x19C = 1, (+-423, -102, -40), z - 500 / 10,
// speed +0x154 stays 0 -> every 200 ms); transport ships never set +0x19C
void World::updateEngineBubbles() {
  const ShipClass& sc = sub_.shipClass();
  int sd[3], up[3], fw[3];
  sub_.axes(sd, up, fw);
  const int speed = sub_.speedInt();
  engineBubbles(bubbleT_, bubbleD_, sub_.engines && !destroyed(), speed, sub_.pos, sd, up, fw,
                sub_.throttlePercent() < 0 ? sc.enginesBackward : sc.enginesForward, speed / 20);
  static const std::array<std::array<int, 3>, 2> kMaat{{{423, -102, -40}, {-423, -102, -40}}};
  for (PoliceBoat& boat : police_.boats()) {
    if (!boat.active) continue;
    const int forwardRow[3] = {int(std::lround(boat.dir.x * 1024)), int(std::lround(boat.dir.y * 1024)),
                               int(std::lround(boat.dir.z * 1024))};
    // DAT_005b753c = 500
    engineBubbles(boat.bubbleT, boat.bubbleD, true, 0, boat.pos, boat.side, boat.up, forwardRow, kMaat, 500 / 10);
  }
}

// the smoke of other damaged objects (animals, police boats, transport ships)
void World::updateSmokers() {
  for (size_t i = 0; i < trails_.smokers.size();) {  // other objects: FUN_00521c60
    Smoker& sm = trails_.smokers[i];
    const bool due = sm.clock.tick();
    Vec3 smokePos;
    int radius = 0;
    bool ok = false;
    if (sm.animal >= 0 && animalPos(sm.animal, smokePos)) {
      const Model* am = animalModels_[size_t(animals_.animals()[size_t(sm.animal)].type)];
      radius = am ? am->ob.radius : 0;
      ok = !animals_.animals()[size_t(sm.animal)].dead;
    } else if (sm.boat >= 0 && sm.boat < int(police_.boats().size()) && police_.boats()[size_t(sm.boat)].active) {
      smokePos = police_.boats()[size_t(sm.boat)].pos;
      radius = int(policeRadius_);
      ok = true;
    } else if (sm.transport > 0) {
      for (const Transport& tr : transports_.ships)
        if (tr.id == sm.transport) {
          smokePos = tr.pos;
          radius = transports_.model ? transports_.model->ob.radius : 0;
          ok = true;
        }
    }
    if (ok && due) {
      const int halfRadius = radius / 2;
      // asm 0x521d16: (cloud.bi, .., 250 ms, light 0, rise 2500, size 300, op 0); the offsets drawn x, y, z in order
      const Vec3 jitter{float(debrisRng_.range(-halfRadius, halfRadius)),
                        float(debrisRng_.range(-halfRadius, halfRadius)),
                        float(debrisRng_.range(-halfRadius, halfRadius))};
      spawnEffect("OBJECT\\CLOUD\\CLOUD.BI", smokePos + jitter, {.frameMs = 250, .sizeCm = 300});
      sm.clock.next = debrisRng_.range(30, 60);
    }
    if (!ok || sm.over()) trails_.smokers.erase(trails_.smokers.begin() + long(i));
    else ++i;
  }
}

// the sprite effects, and the fixed mines their chain points set off
void World::updateSpriteEffects() {
  std::vector<Vec3> chainAt;
  sprites_.tick(debrisRng_, chainAt, [this](SpriteEffect& sprite, bool end) {
    // FUN_0052c590: the burst object follows its sprite and ends on hitting an object
    for (Burst& bu : bursts_)
      if (bu.id == sprite.burst) {
        bu.pos = sprite.pos;
        if (insideObject(bu.pos, burstModel_ ? burstModel_->ob.radius : 0) || insideAnimal(bu.pos)) end = true;
      }
    if (end) endBurst(sprite.burst);
    return end;
  });
  // FUN_00549210: no friend check; each blast as in FUN_005494d0 (explodeMine)
  for (const Vec3& chainPoint : chainAt)
    for (size_t k = mines_.size(); k-- > 0;) {
      if (k >= mines_.size() || !mines_[k].fixed) continue;
      const Vec3 offset = mines_[k].pos - chainPoint;
      if (fx::length3(int(offset.x), int(offset.y), int(offset.z)) < kMineChainCm) explodeMine(k);
    }
}

// the flying torpedoes and harpoons
void World::updateTorpedoes() {
  for (size_t i = 0; i < torpedoes_.size();) {
    Torpedo& torpedo = torpedoes_[i];
    // FUN_005244d0: speed +10 per tick up to the maximum (mean of old/new), step = v * 20 / 1000
    const PoliceBoat* launcher = torpedo.police >= 0 && torpedo.police < int(police_.boats().size())
                                     ? &police_.boats()[size_t(torpedo.police)]
                                     : nullptr;
    if (torpedoHold(torpedo, launcher, frontPoint())) {  // FUN_00525340: held at the launching ship
      ++i;
      continue;
    }
    const bool guided = torpedoGuided(torpedo);
    // A215: the harpoon's tick FUN_005231f0 - speed +40 (0x28) while below +0x158, step = speed * 20 / 1000, no
    // bubble trail; the guided one (upgrade 4, FUN_00524860 -> vtable 0x594F64) is a guided torpedo with the
    // harpoon model and type 3
    const bool harpoon = torpedoHarpoon(torpedo);
    Vec3 tp;
    bool hasTarget = false;
    if (guided) {
      // +0x224: a decoy (own one: police / tower torpedoes, foreign one: own torpedoes), 0 after
      // its end (FUN_005330f0, burst -2), else the own SARAC or the chosen target
      const bool atOwn = torpedo.towerGuided || torpedo.police >= 0;
      hasTarget = torpedo.burst >= 0    ? burstAlive(torpedo.burst, &tp)
                  : torpedo.burst == -2 ? false
                  : atOwn               ? (tp = sub_.pos, !destroyed() && !inCapsule())
                                        : torpedo.target >= 0 && targetPos(torpedo.target, tp);
      if (hasTarget) {
        // GuidedTorpedo_Move FUN_00524960 asm 0x5249d8..0x524a57: aim +0x230 == 0 and the target a foreign SARAC
        // proxy (0x4E22) with its chaff bit (+0x28C, status 0x0A Chaff) or the own SARAC with the docking device /
        // the chaff artefact (+0x41C): once a random aim mode +0x230 = FUN_0047b1f0(0, 100) (jump table 0x525124):
        // < 20 -> 1 (exact), < 40 -> 2 (+ up), < 60 -> 3 (- up), < 80 -> 4 (+ side), else 5 (- side) of the
        // torpedo's own rows (1024 cm). +0x28C is the proxy's chaff flag (FUN_004a2580 stores status bit
        // 0x400 there), the proxy's docking device is +0x274 and plays no part here
        bool foreignChaff = false;
        // +0x224 still the SARAC
        if (torpedo.burst == -1 && torpedo.target >= kSaracTarget && torpedo.target < kTransportTarget)
          for (const RemoteSubs::View& view : remote_)
            if (kSaracTarget + view.station == torpedo.target) foreignChaff = view.chaff;
        if (torpedo.aim == 0 &&
            ((atOwn && torpedo.burst == -1 && (dockDevice_ || artFlags_.chaff)) || foreignChaff)) {
          torpedo.aim = chaffAimMode(debrisRng_.range(0, 100));
        }
      }
    }
    // the shared flight step (game/torpedo_sim.h)
    torpedo_sim::step(torpedo, guided, harpoon, hasTarget ? &tp : nullptr);
    // bubble trail: a cloud.bi via FUN_0052c120(.., 200 ms, light 0, rise 500, size 70, op 0)
    if (!harpoon && torpedoBubbleDue(torpedo))
      if (Effect* effect =
              spawnEffect("OBJECT\\CLOUD\\CLOUD.BI", torpedoBubblePoint(torpedo), {.frameMs = 200, .sizeCm = 70})) {
        effect->maxSpeed = 500;
        effect->inc = (500 * 20) / std::max(1, int(effect->anim->frames.size()) * 200);
      }
    bool end = false;
    const float groundY = groundHeight(torpedo.pos.x, torpedo.pos.z);
    if (torpedo.pos.y <= groundY) {  // terrain +0x6C: on the ground -> explodes
      torpedo.pos.y = groundY + 1;
      end = true;
    }
    // FUN_0054a240: a projectile is a mover of type 4 (vtable +0xC = FUN_00403240), so its ten box points P0..P9 are
    // tested in turn, each against the objects of its cell; the first point that touches decides (A215)
    Vec3 pts[10];
    int npts;
    {
      Vec3 sd, up;
      if (torpedo.rows) {
        sd = Vec3{float(torpedo.sI[0]), float(torpedo.sI[1]), float(torpedo.sI[2])} * (1.0f / 1024);
        up = Vec3{float(torpedo.uI[0]), float(torpedo.uI[1]), float(torpedo.uI[2])} * (1.0f / 1024);
      } else {
        rowsFromRoll(torpedo.dir, 0, sd, up);
      }
      npts = moverBoxPoints(torpedo.model, torpedo.pos, torpedo.dir, sd, up, pts);
    }
    int hitInst = -1;  // FUN_0054a240: the static object hit -> FUN_00533500 (outpost part / refinery place)
    int direct = -1;
    PoliceBoat* directBoat = nullptr;  // moving police boats (radius of maat.ob)
    int directRemote = -1, directTransport = -1;
    bool directSub = false;  // a police torpedo hits the SARAC (FUN_0054a240: moving object -> +0x48 full damage)
    for (int k = 0; k < npts; ++k) {
      const Vec3& point = pts[k];
      bool touched = false;
      if (insideObject(point, torpedo.model ? torpedo.model->ob.radius : 0, torpedo.police, &hitInst)) touched = true;
      for (const AnimalPos& ap : animalsNear(point, 3000)) {  // moving objects: direct hit -> +0x48 full damage
        const float radius = animalGrid_.radius[size_t(animals_.animals()[size_t(ap.index)].type)];
        for (const Vec3& mp : animalMembers(ap.index)) {  // schools: every member (FUN_00407230)
          const Vec3 offset = mp - point;
          if (offset.x * offset.x + offset.y * offset.y + offset.z * offset.z < radius * radius) {
            direct = ap.index;
            break;
          }
        }
        if (direct >= 0) break;
      }
      if (direct >= 0) touched = true;
      for (PoliceBoat& boat : police_.boats()) {
        if (!boat.active || (torpedo.police >= 0 && &boat == &police_.boats()[size_t(torpedo.police)])) continue;
        const Vec3 offset = boat.pos - point;
        if (offset.x * offset.x + offset.y * offset.y + offset.z * offset.z < policeRadius_ * policeRadius_) {
          directBoat = &boat;
          break;
        }
      }
      if (directBoat) touched = true;
      // a foreign SARAC (proxy object in the moving-object list): own torpedoes only, the owner applies the damage
      directRemote =
          directBoat || touched || end || torpedo.police >= 0 || torpedo.tower >= 0 ? -1 : remoteHitBy(point, 0);
      if (directRemote >= 0) touched = true;
      // the flying transport ship (in the moving-object list DAT_006439b8 and the cell lists in every phase)
      directTransport =
          directBoat || touched || end ? -1 : transportHitBy(point, torpedo.model ? torpedo.model->ob.radius : 0);
      if (directTransport >= 0) touched = true;
      // box test +0x1C
      if ((torpedo.police >= 0 || torpedo.tower >= 0) && !destroyed() && sub_.insideBox(point)) {
        directSub = true;
        touched = true;
      }
      // FUN_005231f0: the harpoon passes the SARAC the player tows (Player +0x394 = DAT_00642d94[0xE5])
      if (harpoon && touched && directRemote >= 0 && tow_.towing && remote_[size_t(directRemote)].station == tow_.towing &&
          hitInst < 0 && direct < 0 && !directBoat) {
        directRemote = -1;
        break;
      }
      if (touched) {
        end = true;
        break;
      }
    }
    if (torpedo.travelled >= torpedo.range) end = true;
    if (end && harpoon) {
      // FUN_005231f0: only a listed mover of type 0x2719 (an animal) takes the hit - vtable +0x6C(0, position) (the
      // bleeding at once), then +0x48(station, 3, +0x210, face); anything else (ground, objects, SARACs, police,
      // transports) just ends it: no explosion, no area damage, no mine; the destructor reports 0x0F (FUN_00523190)
      const Vec3 at = torpedo.pos;
      const int dmg = torpedo.damage;
      if (torpedo.netId) weaponsGone_.push_back({0, torpedo.netType, torpedo.netId, at});
      torpedoes_.erase(torpedoes_.begin() + long(i));
      ++harpoonEnds_;
      if (direct >= 0) {
        Vec3 ap;
        animalPos(direct, ap);
        startBleed(direct, 0, at);
        hitAnimal(direct, dmg, ap);
      }
      continue;
    }
    if (end) {
      const Vec3 at = torpedo.pos;
      const int dmg = torpedo.damage;
      const bool byPlayer = torpedo.police < 0 && torpedo.tower < 0;
      const int fromTower = torpedo.tower, fromPolice = torpedo.police;
      const Vec3 tdir = torpedo.dir;
      const bool guidedTorp = torpedo.target >= 0;  // locked guided torpedo (upgrade 4)
      // damage type (EDX of +0x48 / FUN_00533320, asm 0x5245ee / 0x524d86): 0x11 when +0x21C is set, else the
      // torpedo's +0x20C. A214: +0x21C is the projectile constructor's owner argument (FUN_00522ff0 param
      // 11, via FUN_00524470 arg 12 / FUN_005251f0 arg 15) - only the refinery towers pass their platform
      // (FUN_00515a70); the police boat passes itself as +0x228 only (asm 0x4700b3: 0, 0, 0, boat), so its torpedo
      // hits with 2 (heavy.ob). Player launch functions: light 1, shock 0x13 (drains energy, FUN_004bf7b0), heavy 2,
      // guided harpoon 3 (FUN_00524860(.., 3, ..)); exit code and scoring of 2 / 3 / 0x13 as 1 (FUN_004ab7e0)
      const DamageKind dtype = blast_rules::torpedoDamageType(torpedo.tower >= 0, torpedo.netType);
      // FUN_00523190 (projectile destructor): type number +0x20C != 0 -> 0x0F with the position and +0x146
      if (torpedo.netId) weaponsGone_.push_back({0, torpedo.netType, torpedo.netId, at});
      torpedoes_.erase(torpedoes_.begin() + long(i));
      if (directBoat) hitPolice(*directBoat, dmg, byPlayer);
      // origin: 0x40 torpedo, 0x80 guided torpedo (Torpedo_Tick / GuidedTorpedo_Move set DAT_00643979)
      const int origin = guidedTorp ? 2 : 1;
      if (directRemote >= 0) hitRemote(size_t(directRemote), dmg, dtype, origin, remoteFace(size_t(directRemote), at, tdir));
      if (directSub) towerHit_ = fromTower;  // Player +0x3F0 (police: none)
      if (directSub) {
        const int face = sub_.hitFace(at, tdir, int(subRadius()));
        // online the direct tower hit goes to the server's damage book (EnvHit; it flies the tower
        // torpedoes itself and delivers a hit it is sure of that nobody reported)
        if (netDepth_ && fromTower >= 0 && !destroyed() && !inCapsule() && !invulnerable_)
          envHits_.push_back({1, fromTower, dtype, face, dmg});
        // likewise a police torpedo (the server runs the boats and flies their torpedoes)
        if (netDepth_ && fromPolice >= 0 && !destroyed() && !inCapsule() && !invulnerable_)
          envHits_.push_back({5, fromPolice, dtype, face, dmg});
        damageShip(dmg, face, dtype);  // +0x48(.., vtable +0x44(torpedo))
      }
      areaDamagePolice(at, dmg, directBoat);
      // FUN_00533320 visits the movers in list order: the direct hit (+0x48 full) and the area damage of the others
      areaDamageTransports(at, dmg, directTransport);
      if (directTransport >= 0) damageTransport(size_t(directTransport), dmg);
      if (direct >= 0) {
        Vec3 ap;
        animalPos(direct, ap);
        // FUN_005244d0 / FUN_00524960: vtable +0x6c(2000, torpedo position) before +0x48 (school member: the
        // display object of the school, at the school's place)
        startBleed(direct, 2000, at);
        hitAnimal(direct, dmg, ap);
      }
      if (hitInst >= 0) {
        hitOutposts(at, dmg, hitInst, false);
        hitRefineryTowers(at, dmg, hitInst, false, byPlayer);
      }
      explode(at, dmg, directSub, &tdir, byPlayer, directRemote, dtype);
      areaDamageAnimals(at, dmg, direct);
      for (size_t k = 0; k < mines_.size();) {  // FUN_00549140(.., 500): a mine at the impact goes off too
        const Vec3 dm = mines_[k].pos - at;
        if (dm.x * dm.x + dm.y * dm.y + dm.z * dm.z < 500.0f * 500.0f) explodeMine(k);
        else ++k;
      }
    } else {
      ++i;
    }
  }
}

std::vector<World::WeaponLine> World::weaponLines() const {
  std::vector<WeaponLine> out;
  if (!player_) return out;
  // blink period DAT_005ada44 = 0x1F4 = 500 ms; the active empty weapon blinks while a reload is possible
  const bool phase = (int(clockMs_) / 500) % 2 == 0;
  for (int s = 1; s <= 4; ++s) {
    WeaponLine l{s, "", "", 0, s == player_->activeWeapon, false};
    if (const CatalogItem* w = weapons::weaponAt(*player_, catalog_, s)) {
      l.icon = "OBJECT\\ICO\\" + w->iconInstalled;
      // FUN_0042ae00: ["Ausgebaut " (338) if upgraded] + vtable +0x244 = texts 532..539 per launcher class
      l.name = w->ammoType >= 0 ? catalog_.text(532 + w->ammoType / 2) : w->name;
      // vtable +0x80 (launcher FUN_0042eb40 -> loaded cartridge FUN_00429d60): any applied upgrade (+0x60[i] && +0x78[i])
      const int wb = weapons::weaponBay(*player_, s);
      if (wb >= 0 && wb < int(player_->cargoUpgrades.size()) && (player_->cargoUpgrades[size_t(wb)] & 0x3F))
        l.name = catalog_.text(338) + " " + l.name;
      l.ammo = weapons::ammo(*player_, catalog_, s);
      l.blinkOff = l.active && l.ammo == 0 && !phase && weapons::canReload(*player_, catalog_, s);  // FUN_004434f0
    }
    out.push_back(l);
  }
  return out;
}

// ANIMAL_MANAGER::Process (FUN_004810a0): the 3 x 3 squares around the player; < 100000 active, < 25000 detailed
std::vector<World::AnimalPos> World::animalsNear(float radius) const { return animalsNear(sub_.pos, radius); }

int World::debugFaceSchool() {
  int best = -1;
  float bd = 1e30f;
  Vec3 bp;
  for (int i = 0; i < int(animals_.animals().size()); ++i) {
    const Animal& an = animals_.animals()[size_t(i)];
    if (!animals_.types()[size_t(an.type)].group) continue;
    Vec3 p;
    if (!animalPos(i, p)) continue;
    const float d = std::hypot(p.x - sub_.pos.x, p.z - sub_.pos.z);
    if (d < bd) { bd = d; best = i; bp = p; }
  }
  if (best < 0) return 0;
  sub_.pos = bp + Vec3{0, 0, -1500};
  sub_.setAngles(0, 0, 0);
  cam_.pos = sub_.pos;
  cam_.yaw = sub_.yaw;
  cam_.pitch = 0;
  return animals_.animals()[size_t(best)].count;
}

std::vector<Vec3> World::animalMembers(int index) const {
  std::vector<Vec3> out;
  if (index < 0 || index >= int(animals_.animals().size())) return out;
  std::vector<Animals::Member> m;
  float yaw = 0;
  animals_.members(animals_.animals()[size_t(index)], clockMs_, [this](float x, float z) { return groundHeight(x, z); }, m, yaw);
  for (const Animals::Member& p : m) out.push_back({p.x, p.y, p.z});
  return out;
}

std::vector<World::AnimalPos> World::animalsNear(const Vec3& centre, float radius) const {
  std::vector<AnimalPos> out;
  if (animalGrid_.squares.empty() || !terrain_) return out;
  const int sx = animalGrid_.square(centre.x), sz = animalGrid_.square(centre.z);
  for (int dx = -1; dx <= 1; ++dx)
    for (int dz = -1; dz <= 1; ++dz) {
      const int x = sx + dx, z = sz + dz;
      if (x < 0 || z < 0 || x > 31 || z > 31) continue;
      for (int i : animalGrid_.squares[size_t(x * 32 + z)]) {
        const Animal& an = animals_.animals()[size_t(i)];
        if (an.dead) continue;
        AnimalPos p{i, {}, 0};
        float dv[3];
        animals_.position(an, clockMs_, [this](float x, float z) { return groundHeight(x, z); }, p.pos.x, p.pos.y, p.pos.z,
                          p.yaw, dv);
        p.dir = {dv[0], dv[1], dv[2]};
        const Vec3 d = p.pos - centre;
        if (d.x * d.x + d.y * d.y + d.z * d.z < radius * radius) out.push_back(p);
      }
    }
  return out;
}

// FUN_00543750 (via FUN_005491d0, vertical speed 0): srand((id * 64 + cell) & 0x7FFF), count = rand(n2, n3) of the
// carcass placement record (FUN_00542480: +0xC / +0x10); per piece a point of the animal's box (+0xB8..+0xCC):
// rand(minX, maxX) * row +0x98 + rand(minY, maxY) * row +0x8C + rand(minZ, maxZ) * row +0x80 (each >> 10) around
// +0x74..+0x7C (asm 0x543836..), then FUN_00543350: variant (k < n1 -> k, else rand(n1, variants - 1)), heading
// a = rand(0, 1023) -> +0x14 / +0x1C, speed rand(500, 1000) (+0x20), vertical speed 0 (+0x24), turning axis rand(0, 5)
void World::dropPieces(int index, const CatalogItem& it) {
  Vec3 ap;
  if (!terrain_ || !animalPos(index, ap)) return;
  AnimalPos pose{index, ap, 0.0f};
  for (const AnimalPos& a : animalsNear(ap, 100))
    if (a.index == index) pose = a;
  const Terrain& t = *terrain_;
  const int cx = int(worldToCellX(ap.x)), cz = int(worldToCellZ(ap.z));
  const Model* am = animalModels_[size_t(animals_.animals()[size_t(index)].type)];
  spawnCarcassPieces(pieces_, it, uint32_t(it.id * 64 + cz * t.width + cx) & 0x7FFF, ap, pose.side(), pose.up(), pose.dir,
                     am ? &am->ob : nullptr, itemVariants(it), [&] { return model(it.model); });
}

// FUN_00543460, every 20 ms: turn by 0x50/1024 about the axis +0x2C (FUN_004b0820..FUN_004b0aa0: 0/1 dir -/+ side,
// 2/3 dir +/- up, 4/5 up -/+ side, re-orthonormalised FUN_00553370), speed -5 while > 0, move along the heading by
// speed * 20 / 1000, vertical speed -5 down to -500, y += vs * 20 / 1000; with vs < 1 and the object in the ground
// (FUN_005414c0) it is lifted out and lands: timer 5000 ms for the meat classes 60..69, else 0; when the timer runs
// out it becomes a ground object (FUN_0054d470) - here a carcass keeping frame and variant. Classes 60..69: blood
// cloud (FUN_0052c5f0 blood.bi 100 ms, size radius * 3, +0xAC = 2000 / landed 4000) whenever +0x30 runs out, then
// +0x30 = rand(1500 - timer / 10, 2000 - timer / 10) (asm 0x5436c2)
void World::updatePieces() {
  for (size_t i = 0; i < pieces_.size();) {
    Piece& p = pieces_[i];
    if (p.landed) {
      p.timer -= kTickMs;
      if (p.timer < 0) {
        // FUN_0054d470 (change record +1) + FUN_0054c7b0 (cell object at its place); FUN_00548fc0: cell not visible ->
        // no record, the piece is deleted. The record and the object go when the cell leaves the visible list
        // (FUN_00549060) - see the visibility update
        if (!cellVisible(p.pos)) {
          pieces_.erase(pieces_.begin() + long(i));
          continue;
        }
        Carcass c{p.item, p.model, p.pos, 0.0f, nextCarcassKey_--};
        c.full = true;
        c.side = p.side;
        c.up = p.up;
        c.dir = p.dir;
        c.variant = p.variant;
        carcasses_.push_back(c);
        syncCarcasses();
        pieces_.erase(pieces_.begin() + long(i));
        continue;
      }
    } else {
      carcassPieceFall(p, [this](float x, float z) { return groundHeight(x, z); });
    }
    if (carcassPieceBleeds(p, pieceRand_))
      if (const BiAnim* an = anim("OBJECT\\BLOOD\\BLOOD.BI")) {
        Effect e{an, p.pos, 100, p.model ? p.model->ob.radius * 3 : 0, 0};
        e.rise = p.landed ? 4000 : 2000;
        e.op = 2;  // asm 0x5436ab: darken
        e.emit = Effect::Emit::None;
        sprites_.list.push_back(e);
      }
    ++i;
  }
}

void World::syncCarcasses() {
  if (!player_) return;
  player_->carcasses.clear();
  for (const Carcass& c : carcasses_) {
    if (collected_.count(c.key) || !c.item) continue;
    Player::SavedCarcass sc{c.item->id, c.pos.x, c.pos.y, c.pos.z, c.yaw, c.beaconPoints, c.beaconHome, c.beaconBanned};
    sc.full = c.full;
    sc.variant = c.variant;
    sc.ux = c.up.x; sc.uy = c.up.y; sc.uz = c.up.z;
    sc.dx = c.dir.x; sc.dy = c.dir.y; sc.dz = c.dir.z;
    sc.damage = c.damage;
    player_->carcasses.push_back(sc);
  }
}

void World::syncMines() {
  if (!player_) return;
  player_->mines.clear();
  for (const Mine& m : mines_)
    player_->mines.push_back({m.kind, m.pos.x, m.pos.y, m.pos.z, m.dir.x, m.dir.z, m.hspeed, m.vspeed, m.timer, m.damage,
                              m.settled, m.fixed, m.manual, m.smart, m.tag});
}

void World::syncTransports() {
  if (!player_) return;
  player_->transports.clear();
  for (const Transport& t : transports_.ships)
    player_->transports.push_back({t.refinery, int(t.elapsedMs), t.damage, t.city, t.goods});
}

}  // namespace sarac
