// World (game/world.h), torpedoes, schools, pieces and syncing.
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

void World::updateTorpedoes(float dt) {
  torpTickAcc_ += dt;
  while (torpTickAcc_ >= 0.02f) {
    torpTickAcc_ -= 0.02f;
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
    updateTowerFlights(0.02f);
    updateUnitFlights(0.02f);
    updateSellQuestion();
    updateCatch();
    updateBoxFlights(0.02f);
    updateTargeting();
    updateTransports(0.02f);
    updateGates();  // FUN_00534aa0
    updateRefineryLifts();
    if (player_ && (!transports_.empty() || !player_->transports.empty())) syncTransports();
    // FUN_0041f3e0 (from the player update FUN_004b66a0): a running jammer costs 2 energy units every 10000 ms; without
    // them it switches off (DAT_00603b60 = 0, DAT_00603b64 = 0 unless jammed by others DAT_00603b6c)
    if (jamming_ && clockMs_ - jamStart_ > 9999) {
      jamStart_ = clockMs_;
      if (!ship_ || !ship_->usePower(2)) jamming_ = false;
    }
    updateJammed();
    // own SARAC: FUN_004bac10 in the cabin views (the camera object, views other than 3/10/11/12): at the camera +
    // forward * rand(500, 800) + the two other camera rows * rand(-300, 300) (>> 10); outside FUN_00521c60 (vtable
    // +0x70): at the SARAC + rand(-r/2, r/2) per axis (r = +0x18)
    auto ownPuff = [&]() {
      const bool outside = view_ == View::External || view_ == View::Seraphim || view_ == View::Photo;
      if (!outside) {
        const Vec3 o = rast_.toCamera(cam_.pos);
        auto row = [&](Vec3 e) { return rast_.toCamera(cam_.pos + e); };
        const Vec3 cx = row({1, 0, 0}) - o, cy = row({0, 1, 0}) - o, cz = row({0, 0, 1}) - o;
        const Vec3 fwd{cx.z, cy.z, cz.z}, up{cx.y, cy.y, cz.y}, side{cx.x, cy.x, cz.x};
        const float a = float(debrisRng_.range(-300, 300)), b = float(debrisRng_.range(-300, 300)),
                    f = float(debrisRng_.range(500, 800));
        return cam_.pos + up * a + side * b + fwd * f;
      }
      const int h = int(subRadius()) / 2;
      return sub_.pos + Vec3{float(debrisRng_.range(-h, h)), float(debrisRng_.range(-h, h)), float(debrisRng_.range(-h, h))};
    };
    if (smokeMs_ > 0) {  // next after rand(30, 60) ms
      smokeMs_ -= 20;
      smokeNext_ -= 20;
      if (smokeNext_ < 1) {
        spawnEffect("OBJECT\\CLOUD\\CLOUD.BI", ownPuff(), 250, 300);  // FUN_0052c060(cloud.bi, .., 250, 0, 2500, 300, 0, ..)
        smokeNext_ = debrisRng_.range(30, 60);
      }
    }
    if (sparkMs_ > 0) {  // the same places (asm 0x4baeca.. / 0x521d50..), next after rand(20, 30) ms
      sparkMs_ -= 20;
      sparkNext_ -= 20;
      if (sparkNext_ < 1) {
        // FUN_0052c060(blexpl.bi, .., 50 ms, light 1, rise 0, size 100, op 1), then FUN_004c5800: +0xB0 = SARAC speed
        // (+0x154), +0xB4..BC = its forward row (+0x80) - the spark drifts with the SARAC
        if (Effect* e = spawnEffect("OBJECT\\EXPL\\BLEXPL.BI", ownPuff(), 50, 100, true)) {
          e->emit = Effect::Emit::None;
          e->cloudClass = true;
          const float cp = std::cos(sub_.pitch);
          const Vec3 f{std::sin(sub_.yaw) * cp, std::sin(sub_.pitch), std::cos(sub_.yaw) * cp};
          e->drift = f * float(int(sub_.speed) * 20 / 1000);
        }
        sparkNext_ = debrisRng_.range(20, 30);
      }
    }
    {  // engine bubbles: own SARAC (FUN_004b66a0, +0x19C = engines on; class 0x4E22: EnginesBackward while the throttle
       // +0x15C < 0, z - speed / 20) and the MAAT boats (FUN_0046d6d0: +0x19C = 1, (+-423, -102, -40), z - 500 / 10,
       // speed +0x154 stays 0 -> every 200 ms); transport ships never set +0x19C
      const ShipClass& sc = sub_.shipClass();
      int sd[3], up[3], fw[3];
      sub_.axes(sd, up, fw);
      const int v = sub_.speedInt();
      engineBubbles(bubbleT_, bubbleD_, sub_.engines && !destroyed(), v, sub_.pos, sd, up, fw,
                    sub_.throttlePercent() < 0 ? sc.enginesBackward : sc.enginesForward, v / 20);
      static const std::array<std::array<int, 3>, 2> kMaat{{{423, -102, -40}, {-423, -102, -40}}};
      for (PoliceBoat& b : police_.boats()) {
        if (!b.active) continue;
        const int f[3] = {int(std::lround(b.dir.x * 1024)), int(std::lround(b.dir.y * 1024)), int(std::lround(b.dir.z * 1024))};
        engineBubbles(b.bubbleT, b.bubbleD, true, 0, b.pos, b.side, b.up, f, kMaat, 500 / 10);  // DAT_005b753c = 500
      }
    }
    for (size_t i = 0; i < smokers_.size();) {  // other objects: FUN_00521c60
      Smoker& sm = smokers_[i];
      sm.ms -= 20;
      sm.next -= 20;
      Vec3 p;
      int r = 0;
      bool ok = false;
      if (sm.animal >= 0 && animalPos(sm.animal, p)) {
        const Model* am = animalModels_[size_t(animals_.animals()[size_t(sm.animal)].type)];
        r = am ? am->ob.radius : 0;
        ok = !animals_.animals()[size_t(sm.animal)].dead;
      } else if (sm.boat >= 0 && sm.boat < int(police_.boats().size()) && police_.boats()[size_t(sm.boat)].active) {
        p = police_.boats()[size_t(sm.boat)].pos;
        r = int(policeRadius_);
        ok = true;
      } else if (sm.transport > 0) {
        for (const Transport& tr : transports_)
          if (tr.id == sm.transport) {
            p = tr.pos;
            r = transportModel_ ? transportModel_->ob.radius : 0;
            ok = true;
          }
      }
      if (ok && sm.next < 1) {
        const int h = r / 2;
        spawnEffect("OBJECT\\CLOUD\\CLOUD.BI",
                    p + Vec3{float(debrisRng_.range(-h, h)), float(debrisRng_.range(-h, h)), float(debrisRng_.range(-h, h))}, 250,
                    300);  // asm 0x521d16: (cloud.bi, .., 250 ms, light 0, rise 2500, size 300, op 0)
        sm.next = debrisRng_.range(30, 60);
      }
      if (!ok || sm.ms <= 0) smokers_.erase(smokers_.begin() + long(i));
      else ++i;
    }
    updateBleeds();  // FUN_004810a0 -> FUN_0047fc80
    std::vector<Effect> emitted;
    std::vector<Vec3> chainAt;
    for (size_t i = 0; i < effects_.size();) {  // FUN_0052b350
      Effect& e = effects_[i];
      if (e.emit != Effect::Emit::None && (e.emitMs -= 20) < 1) {  // vtable +0x34 (see Effect::emit)
        const int s = e.size > 0 ? e.size : e.anim->size;
        const bool smoke = e.emit == Effect::Emit::Smoke;
        const int h = smoke ? s / 2 : 2 * s / 3;
        const Vec3 at = e.pos + Vec3{float(debrisRng_.range(-h, h)), float(debrisRng_.range(-h, h)),
                                     float(debrisRng_.range(-h, h))};
        if (const BiAnim* an = anim(smoke ? "OBJECT\\CLOUD\\CLOUD.BI" : "OBJECT\\BLOOD\\BLOOD.BI")) {
          Effect c{an, at, smoke ? 250 : 100, smoke ? s / 3 : s, 0};
          c.emit = Effect::Emit::None;
          c.cloudClass = smoke;
          if (smoke) {
            c.maxSpeed = 2500;
            c.inc = (2500 * 20) / std::max(1, int(an->frames.size()) * 250);
          } else {
            c.rise = 2500;  // +0xAC, +0xB0 = 0: constant
            c.op = 2;
          }
          emitted.push_back(c);
        }
        e.emitMs = smoke ? debrisRng_.range(140, 200) : debrisRng_.range(100, 160);
      }
      const int frameBefore = int(e.t * 1000.0f) / e.frameMs;
      e.t += 0.02f;
      // FUN_0052b350: on the frame change to n, vtable +0x38 (light +0x3C; clouds 0) and n * ms >= 400 > (n - 1) * ms
      // -> FUN_00549210(position, 5000): every lying mine within 5000 cm goes off (chain reaction)
      if (const int n = int(e.t * 1000.0f) / e.frameMs;
          n > frameBefore && e.light && !e.cloudClass && n * e.frameMs > 399 && (n - 1) * e.frameMs < 400)
        chainAt.push_back(e.pos);
      if (e.rise) e.pos.y = float(int(e.pos.y) + (e.rise >> 10));  // FUN_0052c730 (vtable 0x5959AC +0x14)
      e.pos = e.pos + e.drift;
      if (e.maxSpeed > 0) {  // FUN_0052c370
        if (e.speed < e.maxSpeed) e.speed += e.inc;
        e.pos.y = float(int(e.pos.y) + e.speed * 20 / 1000);
      }
      bool end = int(e.t * 1000.0f) / e.frameMs >= int(e.anim->frames.size());
      if (e.burst >= 0) {  // FUN_0052c590: the burst object follows its sprite and ends on hitting an object
        for (Burst& bu : bursts_)
          if (bu.id == e.burst) {
            bu.pos = e.pos;
            if (insideObject(bu.pos, burstModel_ ? burstModel_->ob.radius : 0) || insideAnimal(bu.pos)) end = true;
          }
        if (end) endBurst(e.burst);
      }
      if (end) effects_.erase(effects_.begin() + long(i));
      else ++i;
    }
    effects_.insert(effects_.end(), emitted.begin(), emitted.end());
    for (const Vec3& c : chainAt)  // FUN_00549210: no friend check; each blast as in FUN_005494d0 (explodeMine)
      for (size_t k = mines_.size(); k-- > 0;) {
        if (k >= mines_.size() || !mines_[k].fixed) continue;
        const Vec3 d = mines_[k].pos - c;
        if (fx::length3(int(d.x), int(d.y), int(d.z)) < 5000) explodeMine(k);
      }
    for (size_t i = 0; i < torpedoes_.size();) {
      Torpedo& t = torpedoes_[i];
      // FUN_005244d0: speed +10 per tick up to the maximum (mean of old/new), step = v * 20 / 1000
      if ((t.target >= 0 || t.police >= 0 || t.towerGuided) && t.ageMs < weapon_rules::kHoldMs) {  // FUN_00525340: held at the launching
        t.ageMs += 20;                                               // ship for DAT_005dadd0 = 1000 ms
        if (t.towerGuided) {  // the platform stands still: the start point stays
        } else if (t.police >= 0 && t.police < int(police_.boats().size())) {
          const PoliceBoat& b = police_.boats()[size_t(t.police)];
          t.pos = b.pos + b.dir * 500.0f;
          t.dir = b.dir;
          t.yaw = std::atan2(t.dir.x, t.dir.z);
        } else {
          t.pos = frontPoint();
        }
        ++i;
        continue;
      }
      const bool guided = t.target >= 0 || t.police >= 0 || t.towerGuided;
      // A215: the unguided harpoon is a plain projectile (FUN_00522ff0, vtable 0x594BF4) with its own tick
      // FUN_005231f0 - speed +40 (0x28) while below +0x158, step = speed * 20 / 1000, no bubble trail; the guided one
      // (upgrade 4, FUN_00524860 -> vtable 0x594F64) is a guided torpedo with the harpoon model and type 3
      const bool harpoon = !guided && t.netType == 3 && t.tower < 0;
      Vec3 tp;
      bool hasTarget = false;
      if (guided) {
        // +0x224: a decoy (own one: police / tower torpedoes, foreign one: own torpedoes), 0 after
        // its end (FUN_005330f0, burst -2), else the own SARAC or the chosen target
        const bool atOwn = t.towerGuided || t.police >= 0;
        hasTarget = t.burst >= 0    ? burstAlive(t.burst, &tp)
                    : t.burst == -2 ? false
                    : atOwn         ? (tp = sub_.pos, !destroyed() && !inCapsule())
                                    : t.target >= 0 && targetPos(t.target, tp);
        if (hasTarget) {
          // GuidedTorpedo_Move FUN_00524960 asm 0x5249d8..0x524a57: aim +0x230 == 0 and the target a foreign SARAC
          // proxy (0x4E22) with its chaff bit (+0x28C, status 0x0A Chaff) or the own SARAC with the docking device /
          // the chaff artefact (+0x41C): once a random aim mode +0x230 = FUN_0047b1f0(0, 100) (jump table 0x525124):
          // < 20 -> 1 (exact), < 40 -> 2 (+ up), < 60 -> 3 (- up), < 80 -> 4 (+ side), else 5 (- side) of the
          // torpedo's own rows (1024 cm). +0x28C is the proxy's chaff flag (FUN_004a2580 stores status bit
          // 0x400 there), the proxy's docking device is +0x274 and plays no part here
          bool foreignChaff = false;
          if (t.burst == -1 && t.target >= kSaracTarget && t.target < kTransportTarget)  // +0x224 still the SARAC
            for (const RemoteSubs::View& v : remote_)
              if (kSaracTarget + v.station == t.target) foreignChaff = v.chaff;
          if (t.aim == 0 && ((atOwn && t.burst == -1 && (dockDevice_ || artFlags_.chaff)) || foreignChaff)) {
            const int r = debrisRng_.range(0, 100);
            t.aim = r < 20 ? 1 : r < 40 ? 2 : r < 60 ? 3 : r < 80 ? 4 : 5;
          }
        }
      }
      // the shared flight step (game/torpedo_sim.h)
      torpedo_sim::step(t, guided, harpoon, hasTarget ? &tp : nullptr);
      // bubble trail (FUN_005244d0 asm 0x5245d9 / FUN_00524960 asm 0x524d71): +0x220 += 20, from 100 ms a cloud.bi at
      // pos + dir * (box minZ +0xCC - 100) >> 10 via FUN_0052c120(.., 200 ms, light 0, rise 500, size 70, op 0)
      if (!harpoon && (t.bubbleMs += 20) > 99) {
        const int back = (t.model ? t.model->ob.minZ : 0) - 100;
        const Vec3 at{float(int(t.pos.x) + ((t.dI[0] * back) >> 10)), float(int(t.pos.y) + ((t.dI[1] * back) >> 10)),
                      float(int(t.pos.z) + ((t.dI[2] * back) >> 10))};
        if (Effect* e = spawnEffect("OBJECT\\CLOUD\\CLOUD.BI", at, 200, 70)) {
          e->maxSpeed = 500;
          e->inc = (500 * 20) / std::max(1, int(e->anim->frames.size()) * 200);
        }
        t.bubbleMs = 0;
      }
      bool end = false;
      const float g = groundHeight(t.pos.x, t.pos.z);
      if (t.pos.y <= g) {  // terrain +0x6C: on the ground -> explodes
        t.pos.y = g + 1;
        end = true;
      }
      // FUN_0054a240: a projectile is a mover of type 4 (vtable +0xC = FUN_00403240), so its ten box points P0..P9 are
      // tested in turn, each against the objects of its cell; the first point that touches decides (A215)
      Vec3 pts[10];
      int npts;
      {
        Vec3 sd, up;
        if (t.rows) {
          sd = Vec3{float(t.sI[0]), float(t.sI[1]), float(t.sI[2])} * (1.0f / 1024);
          up = Vec3{float(t.uI[0]), float(t.uI[1]), float(t.uI[2])} * (1.0f / 1024);
        } else {
          rowsFromRoll(t.dir, 0, sd, up);
        }
        npts = moverBoxPoints(t.model, t.pos, t.dir, sd, up, pts);
      }
      int hitInst = -1;  // FUN_0054a240: the static object hit -> FUN_00533500 (outpost part / refinery place)
      int direct = -1;
      PoliceBoat* directBoat = nullptr;  // moving police boats (radius of maat.ob)
      int directRemote = -1, directTransport = -1;
      bool directSub = false;  // a police torpedo hits the SARAC (FUN_0054a240: moving object -> +0x48 full damage)
      for (int k = 0; k < npts; ++k) {
        const Vec3& p = pts[k];
        bool touched = false;
        if (insideObject(p, t.model ? t.model->ob.radius : 0, t.police, &hitInst)) touched = true;
        for (const AnimalPos& ap : animalsNear(p, 3000)) {  // moving objects: direct hit -> +0x48 full damage
          const float r = animalRadius_[size_t(animals_.animals()[size_t(ap.index)].type)];
          for (const Vec3& mp : animalMembers(ap.index)) {  // schools: every member (FUN_00407230)
            const Vec3 d = mp - p;
            if (d.x * d.x + d.y * d.y + d.z * d.z < r * r) { direct = ap.index; break; }
          }
          if (direct >= 0) break;
        }
        if (direct >= 0) touched = true;
        for (PoliceBoat& b : police_.boats()) {
          if (!b.active || (t.police >= 0 && &b == &police_.boats()[size_t(t.police)])) continue;
          const Vec3 d = b.pos - p;
          if (d.x * d.x + d.y * d.y + d.z * d.z < policeRadius_ * policeRadius_) { directBoat = &b; break; }
        }
        if (directBoat) touched = true;
        // a foreign SARAC (proxy object in the moving-object list): own torpedoes only, the owner applies the damage
        directRemote = directBoat || touched || end || t.police >= 0 || t.tower >= 0 ? -1 : remoteHitBy(p, 0);
        if (directRemote >= 0) touched = true;
        // the flying transport ship (in the moving-object list DAT_006439b8 and the cell lists in every phase)
        directTransport = directBoat || touched || end ? -1 : transportHitBy(p, t.model ? t.model->ob.radius : 0);
        if (directTransport >= 0) touched = true;
        if ((t.police >= 0 || t.tower >= 0) && !destroyed() && sub_.insideBox(p)) { directSub = true; touched = true; }  // box test +0x1C
        // FUN_005231f0: the harpoon passes the SARAC the player tows (Player +0x394 = DAT_00642d94[0xE5])
        if (harpoon && touched && directRemote >= 0 && towing_ && remote_[size_t(directRemote)].station == towing_ &&
            hitInst < 0 && direct < 0 && !directBoat) {
          directRemote = -1;
          break;
        }
        if (touched) {
          end = true;
          break;
        }
      }
      if (t.travelled >= t.range) end = true;
      if (end && harpoon) {
        // FUN_005231f0: only a listed mover of type 0x2719 (an animal) takes the hit - vtable +0x6C(0, position) (the
        // bleeding at once), then +0x48(station, 3, +0x210, face); anything else (ground, objects, SARACs, police,
        // transports) just ends it: no explosion, no area damage, no mine; the destructor reports 0x0F (FUN_00523190)
        const Vec3 at = t.pos;
        const int dmg = t.damage;
        if (t.netId) weaponsGone_.push_back({0, t.netType, t.netId, at});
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
        const Vec3 at = t.pos;
        const int dmg = t.damage;
        const bool byPlayer = t.police < 0 && t.tower < 0;
        const int fromTower = t.tower, fromPolice = t.police;
        const Vec3 tdir = t.dir;
        const bool guidedTorp = t.target >= 0;  // locked guided torpedo (upgrade 4)
        // damage type (EDX of +0x48 / FUN_00533320, asm 0x5245ee / 0x524d86): 0x11 when +0x21C is set, else the
        // torpedo's +0x20C. A214: +0x21C is the projectile constructor's owner argument (FUN_00522ff0 param
        // 11, via FUN_00524470 arg 12 / FUN_005251f0 arg 15) - only the refinery towers pass their platform
        // (FUN_00515a70); the police boat passes itself as +0x228 only (asm 0x4700b3: 0, 0, 0, boat), so its torpedo
        // hits with 2 (heavy.ob). Player launch functions: light 1, shock 0x13 (drains energy, FUN_004bf7b0), heavy 2,
        // guided harpoon 3 (FUN_00524860(.., 3, ..)); exit code and scoring of 2 / 3 / 0x13 as 1 (FUN_004ab7e0)
        const int dtype = t.tower >= 0 ? 0x11
                          : t.netType == 2 || t.netType == 0x13 || t.netType == 3 ? int(t.netType) : 1;
        // FUN_00523190 (projectile destructor): type number +0x20C != 0 -> 0x0F with the position and +0x146
        if (t.netId) weaponsGone_.push_back({0, t.netType, t.netId, at});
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
  if (animalSquares_.empty() || !terrain_) return out;
  const float half = float(terrain_->width) * float(terrain_->cellSize) / 2;
  const int sx = int((centre.x + half) / 131072.0f), sz = int((centre.z + half) / 131072.0f);
  for (int dx = -1; dx <= 1; ++dx)
    for (int dz = -1; dz <= 1; ++dz) {
      const int x = sx + dx, z = sz + dz;
      if (x < 0 || z < 0 || x > 31 || z > 31) continue;
      for (int i : animalSquares_[size_t(x * 32 + z)]) {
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
  uint32_t seed = uint32_t(it.id * 64 + cz * t.width + cx) & 0x7FFF;
  auto rnd = [&seed]() { seed = seed * 0x343FDu + 0x269EC3u; return int((seed >> 16) & 0x7FFF); };
  auto range = [&](int a, int b) { if (a > b) std::swap(a, b); return rnd() % (b - a + 1) + a; };  // FUN_0047b1f0
  const int count = range(it.place[2], it.place[3]);
  const Model* am = animalModels_[size_t(animals_.animals()[size_t(index)].type)];
  const std::vector<const Model*> vars = itemVariants(it);
  const int nvar = int(vars.size()), n1 = it.place[1];
  const Vec3 side = pose.side(), up = pose.up(), dir = pose.dir;
  for (int k = 0; k < count; ++k) {
    Piece p;
    p.item = &it;
    const int rx = am ? range(am->ob.minX, am->ob.maxX) : 0;
    const int ry = am ? range(am->ob.minY, am->ob.maxY) : 0;
    const int rz = am ? range(am->ob.minZ, am->ob.maxZ) : 0;
    p.pos = ap + side * float(rx) + up * float(ry) + dir * float(rz);
    int var = k < n1 ? k : (n1 + 1 < nvar ? range(n1, nvar - 1) : n1);
    var = std::clamp(var, 0, std::max(0, nvar - 1));
    p.variant = var;
    p.model = nvar > 0 && vars[size_t(var)] ? vars[size_t(var)] : model(it.model);
    const int a = range(0, 0x3FF);
    p.hx = int(std::lround(std::sin(a * 2.0 * M_PI / 1024.0) * 1024.0));  // FUN_0047b0e0 -> +0x14
    p.hz = int(std::lround(std::cos(a * 2.0 * M_PI / 1024.0) * 1024.0));  // FUN_0047b060 -> +0x1C
    p.hs = range(500, 1000);
    p.axis = range(0, 5);
    pieces_.push_back(p);
  }
}

// FUN_00543460, every 20 ms: turn by 0x50/1024 about the axis +0x2C (FUN_004b0820..FUN_004b0aa0: 0/1 dir -/+ side,
// 2/3 dir +/- up, 4/5 up -/+ side, re-orthonormalised FUN_00553370), speed -5 while > 0, move along the heading by
// speed * 20 / 1000, vertical speed -5 down to -500, y += vs * 20 / 1000; with vs < 1 and the object in the ground
// (FUN_005414c0) it is lifted out and lands: timer 5000 ms for the meat classes 60..69, else 0; when the timer runs
// out it becomes a ground object (FUN_0054d470) - here a carcass keeping frame and variant. Classes 60..69: blood
// cloud (FUN_0052c5f0 blood.bi 100 ms, size radius * 3, +0xAC = 2000 / landed 4000) whenever +0x30 runs out, then
// +0x30 = rand(1500 - timer / 10, 2000 - timer / 10) (asm 0x5436c2)
void World::updatePieces() {
  auto gram = [](Vec3& a, Vec3& b, Vec3& c) {
    auto n = [](Vec3 v) { const float l = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z); return l > 0 ? v * (1.0f / l) : v; };
    auto dot = [](const Vec3& u, const Vec3& v) { return u.x * v.x + u.y * v.y + u.z * v.z; };
    a = n(a);
    b = n(b - a * dot(b, a));
    c = n(c - a * dot(c, a) - b * dot(c, b));
  };
  const float k = 0x50 / 1024.0f;
  for (size_t i = 0; i < pieces_.size();) {
    Piece& p = pieces_[i];
    const bool meat = p.item->id >= 60 && p.item->id <= 69;  // template +4 (class id = carcass id)
    if (p.landed) {
      p.timer -= 20;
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
      switch (p.axis) {
        case 0: p.dir = p.dir - p.side * k; gram(p.dir, p.up, p.side); break;
        case 1: p.dir = p.dir + p.side * k; gram(p.dir, p.up, p.side); break;
        case 2: p.dir = p.dir + p.up * k; gram(p.dir, p.side, p.up); break;
        case 3: p.dir = p.dir - p.up * k; gram(p.dir, p.side, p.up); break;
        case 4: p.up = p.up - p.side * k; gram(p.up, p.dir, p.side); break;
        default: p.up = p.up + p.side * k; gram(p.up, p.dir, p.side); break;
      }
      if (p.hs > 0) p.hs -= 5;
      const int step = p.hs * 20 / 1000;
      p.pos.x += float((step * p.hx) >> 10);
      p.pos.z += float((step * p.hz) >> 10);
      if (p.vs > -500) p.vs -= 5;
      p.pos.y += float(p.vs * 20 / 1000);
      if (p.vs < 1 && p.model) {
        // FUN_005414c0: the 8 corners of the turned box (+0xB8..+0xCC along the rows), max(terrain (vtable +0x6C) - y)
        const ObModel& b = p.model->ob;
        float low = 1e30f;
        for (int c = 0; c < 8; ++c) {
          const Vec3 q = p.pos + p.side * float(c & 1 ? b.maxX : b.minX) + p.up * float(c & 2 ? b.maxY : b.minY) +
                         p.dir * float(c & 4 ? b.maxZ : b.minZ);
          low = std::min(low, q.y - groundHeight(q.x, q.z));
        }
        if (low < 0) {
          p.pos.y -= low;
          p.landed = true;
          p.timer = meat ? 5000 : 0;
        }
      }
    }
    if (meat && (p.blood -= 20) < 1) {
      if (const BiAnim* an = anim("OBJECT\\BLOOD\\BLOOD.BI")) {
        Effect e{an, p.pos, 100, p.model ? p.model->ob.radius * 3 : 0, 0};
        e.rise = p.landed ? 4000 : 2000;
        e.op = 2;  // asm 0x5436ab: darken
        e.emit = Effect::Emit::None;
        effects_.push_back(e);
      }
      const int t = p.timer / 10;
      pieceSeed_ = pieceSeed_ * 0x343FDu + 0x269EC3u;  // own rand state (the original shares the C rand)
      p.blood = int((pieceSeed_ >> 16) & 0x7FFF) % 501 + 1500 - t;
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
  for (const Transport& t : transports_) player_->transports.push_back({t.refinery, int(t.t), t.damage, t.city, t.goods});
}

}  // namespace sarac
