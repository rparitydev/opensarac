// World (game/world.h), combat arena, wars, silent running, lights, police and transport damage.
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

void World::setCombatArena(int x0, int z0, int dx, int dz) {
  if (!combat_) {
    // Game_StartMode FUN_00475350: Trn_LoadObjectLists("trn\\saracc") - only TRN\SARACC00.GLP: plants, stones,
    // weapons, armour, devices and artifacts lie on the ground (in the full game the tools have no zones)
    combatPlace_ = loadPlacementList(vfs_, catalog_, vfs_.local("TRN\\SARACC00.KLP"));
    if (!combatPlace_.items.empty() || !combatPlace_.decor.empty()) {
      zoneItems_.clear();
      for (const CatalogItem& it : combatPlace_.items) addPlaced(it, false);
      for (const CatalogItem& it : combatPlace_.decor) addPlaced(it, true);
      sortPlaced();
      collected_.clear();
    }
  }
  combat_ = true;
  arena_[0] = x0;
  arena_[1] = x0 + dx;  // FUN_00422460: DAT_00603be4 = x + dx, DAT_00603bf4 = z + dz
  arena_[2] = z0;
  arena_[3] = z0 + dz;
  animals_.animals().clear();  // Animals_Init FUN_00532f40 skips the animals in the combat modes
  for (auto& sq : animalSquares_) sq.clear();  // the square index must not point into the cleared list (ASan)
  police_.boats().clear();     // ... and the police (FUN_00491880)
}

// FUN_004c0f00: z = rand[0, bf4 - bf0] + bf0, x = rand[0, be4 - be0] + be0, y = ground + 0x200, again while an object
// is there (FUN_0054b3c0); then stop (FUN_004bc9f0)
void World::placeInArena() {
  for (int tries = 0; tries < 1000; ++tries) {
    const int z = debrisRng_.range(0, arena_[3] - arena_[2]) + arena_[2];
    const int x = debrisRng_.range(0, arena_[1] - arena_[0]) + arena_[0];
    const Vec3 p{float(x), groundHeight(float(x), float(z)) + 0x200, float(z)};
    if (insideObject(p) && tries < 999) continue;
    sub_.pos = p;
    break;
  }
  sub_.halt();
  updateCamera();
}

void World::combatTick(float dt) {
  // Player_Tick (asm 0x4b8fe6..): outside the arena the position is set back onto the border, speed and velocity 0 and
  // Message_Show FUN_0043a880(1, 2000, 211, 321, .., 1, 0) every tick: two lines "Du befindest Dich an der Grenze" /
  // "der Gefechtsarena" (Japanese DAT_00639754 == 1: swapped - no Japanese texts here); the same texts only extend the
  // window, so it stays while at the border + 2 s and WARNING sounds once (showMsg in the platform)
  Vec3& p = sub_.pos;
  if (p.x < float(arena_[0]) || p.x > float(arena_[1]) || p.z < float(arena_[2]) || p.z > float(arena_[3])) {
    p.x = std::clamp(p.x, float(arena_[0]), float(arena_[1]));
    p.z = std::clamp(p.z, float(arena_[2]), float(arena_[3]));
    sub_.halt();
    message_ = catalog_.text(211) + "\n" + catalog_.text(321);
    nextMessageMs_ = 2000;
  }
  // Movers_Tick FUN_00533d40: destroyed for more than 15000 ms -> FUN_00532b90 (combat: FUN_004c0f00, start equipment
  // FUN_004169f0, lights 1) instead of the capsule's way home
  if (capsuleTimer_ >= kReviveSeconds) {
    if (player_ && ship_ == &player_->ship)
      cargo::startEquipment(*player_, catalog_, vfs_, true, false, false);  // layer 1 renewed, devices repaired
    else if (ship_)
      ship_->repairAll();
    recoverFromCapsule();
    placeInArena();
  }
}

void World::setCombatWars(int gameMode, int ownCity) {
  combatFfa_ = gameMode == 2;  // DAT_0063971c = 0x83
  // State_EnterWorldLoading FUN_00472180: team combat replaces the cockpit by cabin\saraccg.cbn (mode buttons scorg)
  loadModeButtons(vfs_.localSuffix(gameMode == 1 ? "CABIN\\SARACC.CB$" : "CABIN\\SARAC.CB$").c_str());
  if (gameMode == 2 && cockpitMode_ > 4) cockpitMode_ = 1;
  radio_.init(gameMode == 2 ? Radio::Mode::FreeForAll : Radio::Mode::TeamCombat, ownCity,  // FUN_0041b7a0
              [this](int id) { return catalog_.text(id); }, radioCities_);
  for (auto& r : war_)
    for (auto& v : r) v = gameMode == 2 ? 1 : v;
  if (gameMode == 1)
    for (int i = 0; i < 6; ++i)
      for (int j = 0; j < i; ++j) war_[i][j] = war_[j][i] = i == ownCity - 1 ? 0 : 1;
}

void World::applyWarFlags(const std::array<std::array<uint8_t, 6>, 6>& w, bool announce) {
  for (int i = 1; i <= 6; ++i) {
    if (announce)
      for (int j = i + 1; j <= 6; ++j) {
        if (war_[i - 1][j - 1] == w[size_t(i - 1)][size_t(j - 1)]) continue;
        char buf[256];
        std::snprintf(buf, sizeof buf, catalog_.text(w[size_t(i - 1)][size_t(j - 1)] ? 97 : 98).c_str(),
                      cityNameBySel(i).c_str(), cityNameBySel(j).c_str());
        message_ = message_.empty() ? std::string(buf) : message_ + "\n" + buf;
      }
    for (int a = 1; a <= 6; ++a) war_[i - 1][a - 1] = w[size_t(i - 1)][size_t(a - 1)];
  }
  // FUN_004a4b80 asm 0x4a4c79: after taking the six rows always Radio_RefreshNews FUN_0041f9f0 (the city news name the
  // transports of cities at war), also for the silent first table (A252)
  radio_.refreshNews();
}

bool World::atWar(int a, int b) const {
  if (a < 1 || b < 1 || a > 6 || b > 6) return false;
  return war_[b - 1][a - 1] != 0;
}

void World::reviveDemo() {
  recoverFromCapsule();
  if (chooseExitGate(0, {})) undock(0);
  else placeAtCity(0);
}

void World::recoverFromCapsule() {
  capsuleTimer_ = -1;
  suffocated_ = false;
  selfDestruct_ = false;
  cheatDestroyed_ = false;
  life_.reset();
  sub_.resetMotion();
  sub_.engines = true;
  lightMode_ = 1;  // FUN_005321a0: FUN_004beb10(1) without capsule
}

bool World::silentBlocks() {
  if (!silentRunning_) return false;
  message_ = catalog_.text(118) + "\n" + catalog_.text(125);  // DAT_0060e9c8 "Dein SARAC ist" / DAT_0060e9e4
  nextMessageMs_ = 3000;
  return true;
}

void World::allStop() {  // FUN_004be4e0(0) (out of energy, dormant state 1)
  if (inCapsule()) return;
  beam_ = false;   // DAT_00643ccc = 0
  winch_ = false;  // DAT_00643cd0 = 0 (directly, a kingpin out stays)
  sub_.stopControls();
  lightMode_ = 3;  // FUN_004beb10(3)
  silentRunning_ = false;
}

void World::silentKey() {  // FUN_00460160
  if (silentAllowed()) {  // FUN_004be4e0(1)
    if (dormantMs_ >= 0) {  // 0 < DAT_00643be4: the dormant mode ends, +0x270 = 1, +0x278 = 0
      dormantMs_ = -1;
      dormantState_ = 0;
      silentRunning_ = true;
      silentEndMs_ = 0;
    }
    if (!silentRunning_) {
      beam_ = false;
      winch_ = false;       // FUN_004be4e0: DAT_00643cd0 = 0
      sub_.stopControls();  // FUN_004be620(0)
      lightMode_ = 4;       // FUN_004beb10(4): neither the main nor the side lamps
      if (dockDevice_) toggleDockingDevice(false);  // FUN_004bef40(0, 0)
      silentRunning_ = true;
      silentEndMs_ = 0;
      message_ = catalog_.text(126);  // DAT_0060e9e8 "Schleichfahrt programmiert"
      nextMessageMs_ = 3000;
    } else if (silentEndMs_ == 0) {
      silentEndMs_ = 5000;
      silentEngine_ = false;
      message_ = catalog_.text(127);  // DAT_0060e9ec "Beende Schleichfahrt"
      nextMessageMs_ = 5000;
    }
  }
  if (autopilot_) autopilotOff(1);  // FUN_004c3ec0(1)
}

void World::engineKey() {  // FUN_004be330
  if (!silentAllowed() || (ship_ && life_.outOfEnergy(*ship_))) return;  // +0x380 != 0, +0x388 == 0
  if (dormantMs_ >= 0) {
    dormantMs_ = -1;
    dormantState_ = 0;
    silentRunning_ = true;
    silentEndMs_ = 0;
  }
  if (!silentRunning_) {
    sub_.setAction(SubAction::EngineToggle, true);  // FUN_004be430 / FUN_004be470
    sub_.setAction(SubAction::EngineToggle, false);
  } else if (silentEndMs_ == 0) {
    silentEndMs_ = 5000;
    silentEngine_ = true;
    message_ = catalog_.text(127);
    nextMessageMs_ = 5000;
  }
}

void World::cycleLights() {  // FUN_004beb10(0): not when destroyed (+0x190) or docked
  if (destroyed()) return;
  if (++lightMode_ == 4) lightMode_ = 1;
}

bool World::headlightMask() const { return headlightMaskImage() >= 0; }

int World::headlightMaskImage() const {  // FUN_00457990: [esp+0x20] = 1 and [esp+0x30] = mask when the lamp is on
  if (!gfx_.lights) return -1;
  if ((ship_ && life_.outOfEnergy(*ship_)) || destroyed()) return -1;
  auto eff = [&](int slot) { return ship_ ? ship_->efficiency(slot) : 1.0; };
  if (view_ == View::Cockpit || view_ == View::Forward)
    return lightMode_ <= 2 && int((eff(0x18) + eff(0x19)) * 0.5 * 100) > 0 ? 0 : -1;
  if (view_ == View::Port || view_ == View::Starboard)
    return lightMode_ == 1 && int(eff(view_ == View::Port ? 0x16 : 0x17) * 100) > 0 ? 1 : -1;
  return -1;
}

int World::viewDarkness() const {
  const bool energy = !ship_ || !life_.outOfEnergy(*ship_);  // +0x380 != 0
  if (!energy || destroyed()) return 0xE0;
  // lamp efficiencies (vtable +0x10C x 100): main = mean of slots 0x18/0x19, sides 0x16 / 0x17
  auto eff = [&](int slot) { return ship_ ? ship_->efficiency(slot) : 1.0; };
  const int main = lightMode_ <= 2 ? int((eff(0x18) + eff(0x19)) * 0.5 * 100) : 0;
  const int side = lightMode_ == 1 ? int(eff(0x16) * 100) + int(eff(0x17) * 100) : 0;
  const int marker = 100;
  const int sideAvg = side / 2;  // FUN_00457990 asm 0x4579df: ebx = (side1 + side2) / 2
  switch (view_) {
    case View::Cockpit:
    case View::Forward:  // 0x457c1f
      if (main > 0 && gfx_.lights) return 0x70 - main * 64 / 100 - sideAvg * 32 / 100 - marker * 16 / 100;
      return 0xE0 - main * 128 / 100 - sideAvg * 64 / 100 - marker * 32 / 100;
    case View::Port:         // 0x4581a0: side lamp 1 (ebp)
    case View::Starboard: {  // 0x457f2c: side lamp 2 ([esp+0x5c])
      const int l = lightMode_ == 1 ? int(eff(view_ == View::Port ? 0x16 : 0x17) * 100) : 0;
      if (l > 0 && gfx_.lights) return 0x70 - l * 64 / 100 - marker * 16 / 100 - main * 32 / 100;
      if (l > 0) return 0xE0 - l * 128 / 100 - marker * 32 / 100 - main * 48 / 100;
      return 0xE0 - marker * 32 / 100 - main * 48 / 100;  // 0x457f95
    }
    case View::Aft: return 0xE0 - sideAvg * 32 / 100 - marker * 16 / 100 - main * 32 / 100;   // 0x4584ad
    case View::Up: return 0xE0 - sideAvg * 32 / 100 - marker * 8 / 100 - main * 48 / 100;    // 0x4586d7
    case View::Down: return 0xE0 - sideAvg * 32 / 100 - marker * 32 / 100 - main * 48 / 100;  // 0x4588bd
    default: break;
  }
  return 0xE0 - main * 96 / 100 - side * 32 / 100 - marker * 64 / 100;  // outside views (FUN_0043b6b0)
}

// City police (game/police.h): FUN_00491a20 per frame, here in the 20 ms tick
void World::updatePolice() {
  if (police_.boats().empty()) return;
  PoliceInput in;
  in.player = sub_.pos;
  in.playerGround = groundHeight(sub_.pos.x, sub_.pos.z);
  // FUN_0046f530: not destroyed (+0x190), no capsule (+0x388), not cloaked by both SIGHT (+0x404) and SONAR (+0x400)
  in.playerValid = !destroyed() && !inCapsule() && !(artFlags_.sight && artFlags_.sonar);
  const int beacons = player_ ? cargo::beaconCityMask(*player_, catalog_) : 0;
  for (int c = 0; c < 4; ++c) {  // FUN_00470c00 (no towing, not docked; no wars in the single player)
    const bool banned = player_ && ((player_->banned >> c) & 1);
    in.enemy[size_t(c)] = attacker_[size_t(c)] || (homeSelId_ != c + 1 && !((beacons >> c) & 1) && banned);
  }
  for (const Torpedo& t : torpedoes_)
    if (t.police >= 0) in.torpedoInFlight[t.police / 8][t.police % 8] = true;
  in.online = netRefineries_;
  std::vector<Police::Fire> fires;
  std::vector<PoliceEvent> events;
  const std::array<bool, 4> clear = police_.update(clockMs_, in, fires, &events);
  {  // FUN_00491a20 asks per city (< 5 boats one by one 0x27, else 0x9A with the mask - here always the mask)
    int masks[4] = {};
    for (const PoliceEvent& e : events) {
      if (e.kind == PoliceEvent::Request) { masks[e.city] |= 1 << e.n; continue; }
      const PoliceBoat& b = police_.boats()[size_t(e.city * 8 + e.n)];
      const int kind = e.kind == PoliceEvent::Leave ? 1 : e.kind == PoliceEvent::Attack ? 2 : 3;
      policeNet_.push_back({kind, e.city + 1, e.n, 0, 0, 0, 0, b.pos, b.dir});
    }
    for (int c = 0; c < 4; ++c)
      if (masks[c]) policeNet_.push_back({0, c + 1, 0, masks[c], 0, 0, 0, {}, {}});
  }
  for (int c = 0; c < 4; ++c)
    if (clear[size_t(c)]) attacker_[size_t(c)] = false;  // FUN_004c39a0(city, 0)
  // A293: online the server runs the attacking boats and decides the shots (PoliceFire -> policeFire)
  if (in.online) return;
  for (const Police::Fire& f : fires) launchPoliceTorpedo(f.city * 8 + f.n, f.pos, f.dir);
}

// FUN_00470040: the boat's guided heavy torpedo at the player (game/police.h policeLaunch, shared with the server)
void World::launchPoliceTorpedo(int boat, const Vec3& pos, const Vec3& dir) {
  // the model cache belongs to this World (a function-static pointer dangled in every later World, ASan)
  const Model* heavy = model("object\\weapon\\heavtorp\\heavy.ob");
  Torpedo t;
  policeLaunch(pos, dir, t);
  t.model = heavy;
  t.damage = kPoliceTorpedoDamage;
  t.police = boat;
  t.netType = kPoliceTorpedoType;  // +0x20C = 2 (FUN_005251f0(heavy.ob, 2, ..), asm 0x4700db); no stepInfo entry
  torpedoes_.push_back(t);
  if (mixer_) {  // FUN_00459590(ECX = boat, TORPEDO): follows the boat; MAAT (0x271E) +0x160 stays 0 (ctor only)
    const int h = mixer_->play(Sfx::Torpedo, 0.6f);
    if (h) boatVoices_.push_back({h, boat});
    placeBoatVoices();
  }
}

// A293: the server's shot of a boat at the own SARAC - the boat takes the server's pose (it attacks the
// own player from there, FUN_00470b50 like 0x29) and launches its torpedo
void World::policeFire(int city, int boat, const Vec3& pos, const Vec3& dir) {
  if (city < 1 || city > 4 || boat < 0 || boat > 7 || police_.boats().size() < 32) return;
  PoliceBoat& b = police_.boats()[size_t((city - 1) * 8 + boat)];
  police_.netAttack(b, 0, pos, dir, clockMs_);
  b.active = true;
  b.lastShotMs = clockMs_;
  launchPoliceTorpedo((city - 1) * 8 + boat, pos, dir);
}

bool World::policeBoat(int index, PoliceBoat& out) const {
  if (index < 0 || size_t(index) >= police_.boats().size()) return false;
  out = police_.boats()[size_t(index)];
  return true;
}

// FUN_0046d790 (vtable +0x48 of the boat)
void World::spawnDebris(const Model* m, const Vec3& pos, const Vec3& side, const Vec3& up, const Vec3& dir) {
  if (!m) return;
  int slot = -1;
  for (size_t i = 0; i < debrisModels_.size(); ++i)
    if (debrisModels_[i] == m) slot = int(i);
  if (slot < 0) { debrisModels_.push_back(m); slot = int(debrisModels_.size()) - 1; }
  auto i3 = [](const Vec3& v, float s) {
    return std::array<int, 3>{int(std::lround(v.x * s)), int(std::lround(v.y * s)), int(std::lround(v.z * s))};
  };
  const auto p = i3(pos, 1), sd = i3(side, 1024), u = i3(up, 1024), d = i3(dir, 1024);
  for (const DebrisPiece& pc : splitDebris(m->ob)) {  // FUN_00534540: one object per piece, then the wreck is gone
    Debris db = makeDebris(m->ob, pc, p, d, u, sd, uint32_t(clockMs_), debrisRng_);
    db.model = slot;
    debris_.push_back(std::move(db));
  }
}

void World::updateDebris() {  // per 20-ms tick (FUN_0052c890)
  for (size_t i = 0; i < debris_.size();) {
    bool cloud = false;
    if (!tickDebris(debris_[i], uint32_t(clockMs_), debrisRng_, cloud)) {
      debris_.erase(debris_.begin() + long(i));
      continue;
    }
    if (cloud) {
      const auto& q = debris_[i].pos;
      spawnEffect("OBJECT\\CLOUD\\CLOUD.BI", {float(q[0]), float(q[1] + 100), float(q[2])}, 250,
                  90);  // asm 0x52c8f1: (cloud.bi, .., 250 ms, light 0, rise 2500, size 90, op 0)
    }
    ++i;
  }
}

void World::hitPolice(PoliceBoat& b, int amount, bool byPlayer, int type) {
  if (type == 0xE || type == 0xF) return;  // FUN_0046d790: net types ignored
  if (byPlayer && type != 4) attacker_[size_t(b.city)] = true;  // FUN_004c39a0(city + 1, 1) (not for damage type 4)
  if (netRefineries_) {  // online: 0x39 to the server, which decides (0x3A); mines: serverMineGone (0x98)
    if (b.state != 4 && amount > 0)
      policeNet_.push_back({4, b.city + 1, b.n, 0, std::min(amount, 0x82), 0, 0, b.pos, b.dir});
    return;
  }
  Vec3 wreck;
  const float yaw = std::atan2(b.dir.x, b.dir.z);
  if (!police_.damage(b, amount, type, clockMs_, &wreck)) return;
  policeWreck(b, wreck, yaw);
  // FUN_004c3a80(city + 1): home city -> 7 with expulsion; at war / banned there -> 5; otherwise 6
  const int sel = b.city + 1;
  const bool banned = player_ && ((player_->banned >> b.city) & 1);
  if (!player_) return;
  bool expel = false;
  const int ev = policeKillPoints(homeSelId_, sel, banned, false, &expel);  // no wars here
  awardPoints(player_->points, prizes_, ev, 0, expel);
  if (expel && onExpel) onExpel();
}

void World::policeWreck(PoliceBoat& b, const Vec3& wreck, float yaw) {
  ++policeKills_;
  // FUN_00470e30: wreck -> debris (FUN_00534540; no sprite or sound of its own - the torpedo / mine blast that
  // destroyed the boat has them), new boat FUN_004705a0, then FUN_005349f0 with EDX = 1: gate 0 of the first city
  // object opens (200 ms per frame, sound FUN_00459590 at the gate centre) and stays open
  spawnDebris(policeModel_, wreck, {std::cos(yaw), 0, -std::sin(yaw)}, {0, 1, 0}, {std::sin(yaw), 0, std::cos(yaw)});
  if (b.city >= 0 && b.city < 4)
    if (const int gi = policeGateInst_[size_t(b.city)]; gi >= 0) {
      Instance::Gate& g = instances_[size_t(gi)].gates[0];
      g.mode = 1;
      g.start = clockMs_;
      if (mixer_) playAt(Sfx::Shluse, g.centre, 0.8f);
    }
}

void World::applyPoliceState(int kind, int city, int boat, int state, uint16_t target, const Vec3& pos,
                             const Vec3& dir, int ageMs) {
  if (city < 1 || city > 4 || boat < 0 || boat > 7 || police_.boats().size() < 32) return;
  PoliceBoat& b = police_.boats()[size_t((city - 1) * 8 + boat)];
  const double t = clockMs_ - std::max(ageMs, 0);
  if (kind == 0) {  // FUN_004a4c90: only near its zone; target = the own station -> the own player (+0x3CC = 0)
    if (!b.nearZone(sub_.pos)) return;
    police_.netState(b, state, target == ownStation_ ? 0 : target, pos, dir, t);
    return;
  }
  if (target == ownStation_) return;  // the own reports come back (FUN_004a4e60 / FUN_004a4fc0 ignore them)
  if (kind == 1) {
    if (b.nearZone(sub_.pos)) police_.netAttack(b, target, pos, dir, t);
  } else {
    police_.netReturn(b, pos, dir, t);
  }
}

void World::policeDestroyed(int city, int boat, int ageMs) {
  if (city < 1 || city > 4 || boat < 0 || boat > 7 || police_.boats().size() < 32) return;
  PoliceBoat& b = police_.boats()[size_t((city - 1) * 8 + boat)];
  const float yaw = std::atan2(b.dir.x, b.dir.z);
  const bool shown = b.active;
  Vec3 wreck;
  police_.netDestroyed(b, clockMs_ - std::max(ageMs, 0), &wreck);
  if (shown) policeWreck(b, wreck, yaw);
}

void World::policeEscort(uint16_t station, int city, int boat, const Vec3& pos, const Vec3& dir, int ageMs) {
  if (city < 1 || city > 4 || boat < 0 || boat > 7 || police_.boats().size() < 32 || station == ownStation_) return;
  PoliceBoat& b = police_.boats()[size_t((city - 1) * 8 + boat)];
  const double t = clockMs_ - std::max(ageMs, 0);
  // FUN_004a28a0: not a new boat, and the last net change more than 5000 ms ago or it attacks him already
  if (b.state == 4 || !(t - b.netMs > 5000 || (b.state == 2 && b.remote == station))) return;
  police_.netAttack(b, station, pos, dir, t);
}

std::vector<World::EscortOut> World::policeEscorts() const {
  std::vector<EscortOut> v;
  for (const PoliceBoat& b : police_.boats())
    if (b.active && b.state == 2 && b.remote == 0 && v.size() < 8) v.push_back({b.city + 1, b.n, b.pos, b.dir});
  return v;
}

// FUN_00533320 for the police boats: distance minus radius <= 0 full, <= 500 a quarter, <= 1000 an eighth
void World::areaDamagePolice(const Vec3& at, int damage, const PoliceBoat* exclude) {
  for (PoliceBoat& b : police_.boats()) {
    if (!b.active || &b == exclude) continue;
    const Vec3 d = b.pos - at;
    const float dist = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z) - policeRadius_;
    const int dmg = dist <= 0 ? damage : dist <= 500 ? damage / 4 : dist <= 1000 ? damage / 8 : 0;
    if (dmg > 0) hitPolice(b, dmg, false);  // explosions do not set the attacker flag (FUN_0046d790 param_1)
  }
}

int World::transportHitBy(const Vec3& p, int radius) const {
  // FUN_004b10c0: |d|x + |d|y + |d|z <= (r + r') * 2 (+0x18), then FUN_004b0fd0: p in the frame of the ship (rows
  // +0x98 / +0x8C / +0x80, here the yaw only - A97) inside the model box (+0xB8..+0xCC, FUN_004b1550)
  if (!transportModel_) return -1;
  const auto& ob = transportModel_->ob;
  for (size_t i = 0; i < transports_.size(); ++i) {
    const Transport& t = transports_[i];
    const Vec3 d = p - t.pos;
    if (std::abs(d.x) + std::abs(d.y) + std::abs(d.z) > float(radius + ob.radius) * 2) continue;
    const float sx = std::cos(t.yaw), sz = -std::sin(t.yaw), fx = std::sin(t.yaw), fz = std::cos(t.yaw);
    const float lx = d.x * sx + d.z * sz, ly = d.y, lz = d.x * fx + d.z * fz;
    if (lx >= ob.minX && lx <= ob.maxX && ly >= ob.minY && ly <= ob.maxY && lz >= ob.minZ && lz <= ob.maxZ &&
        ob.inBoxList(int(std::floor(lx)), int(std::floor(ly)), int(std::floor(lz))))  // +0xD0 (A195)
      return int(i);
  }
  return -1;
}

int World::transportPhase(const Transport& t) { return t.phase; }

int World::transportMineGap(const Transport& t, const Vec3& m) const {
  if (!transportModel_) return -1;
  const auto& ob = transportModel_->ob;
  const Vec3 d = m - t.pos;
  const float sx = std::cos(t.yaw), sz = -std::sin(t.yaw), fx = std::sin(t.yaw), fz = std::cos(t.yaw);
  const int p[3] = {int(d.x * sx + d.z * sz), int(d.y), int(d.x * fx + d.z * fz)};
  const int box[6] = {ob.maxX, ob.minX, ob.maxY, ob.minY, ob.maxZ, ob.minZ};
  return Submarine::boxGap(box, p);
}

void World::areaDamageTransports(const Vec3& at, int damage, int exclude) {
  // FUN_00533320(damage, 1000): distance - radius (+0x18) <= 0 full, <= 500 a quarter, <= 1000 an eighth
  if (!transportModel_) return;
  for (size_t k = transports_.size(); k-- > 0;) {
    if (int(k) == exclude) continue;
    const Vec3 d = transports_[k].pos - at;
    const int dist = int(std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z)) - transportModel_->ob.radius;
    const int dmg = dist < 1 ? damage : dist <= 500 ? damage / 4 : dist <= 1000 ? damage / 8 : 0;
    if (dmg != 0) damageTransport(k, dmg);
  }
}

void World::damageTransport(size_t i, int points) {
  // FUN_00552590 (single player): sum = +0x2D8 / 10000 + points; below +0x2D4 / 10000 (600) it is stored, otherwise
  // FUN_00552d30: own ship (+0x304 = 1, set by FUN_00552c80) -> text 558 with the map square (FUN_0054f3a0) to the
  // message log FUN_0041c740; the cargo copy +0x2DC drops into the sea (FUN_00510aa0); guided torpedoes lose it
  // (FUN_005330f0); wreck pieces FUN_00534540
  Transport& t = transports_[i];
  if (t.net) {  // FUN_00552590 with VNet: no own damage, 0x6B to the server (the mine report 0x99: netTransportMines)
    if (points > 0) transportOut_.push_back({2, uint16_t(t.id), points, 0});
    return;
  }
  if (t.damage + points < 600) { t.damage += points; return; }
  destroyTransport(i);
}

void World::destroyTransport(size_t i) {
  Transport& t = transports_[i];
  const std::string sq = mapSquare(t.pos.x, t.pos.z);
  char buf[256];
  std::snprintf(buf, sizeof buf, catalog_.text(558).c_str(), sq.size() > 0 ? sq[0] : ' ', sq.size() > 1 ? sq[1] - '0' : 0,
                sq.size() > 2 ? sq[2] - '0' : 0);
  if (!t.net || t.own) message_ = buf;  // +0x304 == 1: the own ship
  // FUN_00510aa0 (ECX = the contents copy +0x2DC, if any): while entries are left, FUN_00510090 makes a packed
  // container of the first entry (FUN_0050ffe0: template clone, FUN_0042dd90(1), fill = min(units, capacity +0x244);
  // no template / not valid (+0x1B4) -> entry dropped) and drops the object of its +0x174 (packed: type 152) with
  // FUN_00521ab0 from the ship (heading +0x80, speed +0x154 = 0); drop k: vertical speed / drift (hi, lo) =
  // 0: 0 / (1000, 0), 1..4: 500 / (1500, 500), 5: 1000 / (1500, 1000), later rand(1000, 1500) / (2000, 1000);
  // visible while k <= DAT_005d9478 (20), else CARGO_UNVISIBLE_OBJECT
  {
    const std::array<int, 3> d{int(std::lround(std::sin(t.yaw) * 1024)), 0, int(std::lround(std::cos(t.yaw) * 1024))};
    int k = 0;
    for (auto& [id, units] : t.goods) {
      const CatalogItem* it = catalog_.find(id);
      const CatalogItem* refined = catalog_.find(152);
      if (!it || it->fillMax <= 0 || !refined) continue;
      for (; units > 0; units -= it->fillMax, ++k) {
        int vs, hi, lo;
        if (k == 0) { vs = 0; hi = 1000; lo = 0; }
        else if (k <= 4) { vs = 500; hi = 1500; lo = 500; }
        else if (k == 5) { vs = 1000; hi = 1500; lo = 1000; }
        else {
          pieceSeed_ = pieceSeed_ * 0x343FDu + 0x269EC3u;
          vs = int((pieceSeed_ >> 16) & 0x7FFF) % 501 + 1000;  // FUN_0047b1f0(1000, 1500)
          hi = 2000; lo = 1000;
        }
        Carcass c{refined, model(refined->model), t.pos, t.yaw, nextCarcassKey_--};
        dropFrom(c, t.pos, d, 0, vs, hi, lo, k <= 20);
      }
    }
  }
  if (transportModel_)
    spawnDebris(transportModel_, t.pos, {std::cos(t.yaw), 0, -std::sin(t.yaw)}, {0, 1, 0}, {std::sin(t.yaw), 0, std::cos(t.yaw)});
  // FUN_005330f0: torpedoes lose it (+0x224/+0x228 = 0), the lock DAT_00643ce0/ce4/ce8 is cleared
  const int code = kTransportTarget + t.id;
  for (Torpedo& tp : torpedoes_)
    if (tp.target == code) tp.target = -1;
  if (targetLocked_ == code || targetLast_ == code) { targetLocked_ = -1; targetLast_ = -1; targetAnnounced_ = -1; }
  if (targetCand_ == code) targetCand_ = -1;
  transports_.erase(transports_.begin() + long(i));
}

void World::markAttackerNear(const Vec3& p) {
  static const int kWorldOf[4] = {3, 0, 1, 2};
  if (cities_.size() < 4 || !terrain_) return;
  for (int c = 0; c < 4; ++c) {  // FUN_00491d50: city rectangle centre +- (size / 2 + 100000)
    const City& ci = cities_[size_t(kWorldOf[c])];
    const float w = float(ci.cellDX) * terrain_->cellSize, d = float(ci.cellDZ) * terrain_->cellSize;
    const float x = cellToWorldX(float(ci.cellX)) + w / 2, z = cellToWorldZ(float(ci.cellZ)) + d / 2;
    if (std::abs(p.x - x) < w / 2 + 100000 && std::abs(p.z - z) < d / 2 + 100000) {
      attacker_[size_t(c)] = true;
      return;
    }
  }
}

}  // namespace sarac
