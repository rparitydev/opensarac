// World (game/world.h), screen fill, weapon keys, the winch, the kingpin and towing.
#include "core/math_constants.h"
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

// oxygen / energy minutes (FUN_0043f510: "%3d" = status +0x37C / +0x380 / 60000, energy -1 -> "999");
// own position and labels (the original HUD fields are not placed yet)
void World::fillOnScreen(std::vector<HudElement>& hud, int hour, int minute, int second) const {
  auto el = [&](size_t i) -> HudElement* { return i < hud.size() ? &hud[i] : nullptr; };
  auto txt = [&](size_t i, bool label, const char* fmt, auto... v) {
    if (HudElement* e = el(i)) {
      char b[96];
      std::snprintf(b, sizeof b, fmt, v...);
      (label ? e->label : e->value) = b;
    }
  };
  auto pct = [&](size_t i, int v) { if (HudElement* e = el(i)) e->pct = v; };
  const bool capsule = inCapsule();
  for (HudElement& e : hud) e.visible = !capsule || e.capsule;  // FUN_0043be60: +0x388 -> only "e" elements
  const int kmh = int(sub_.speed) * 0x24 / 1000;               // +0x154 * 36 / 1000
  txt(0, false, "%4d", kmh);
  pct(1, std::min(100, kmh));
  txt(2, false, "%4d", sub_.throttlePercent());                 // +0x15C
  pct(3, sub_.throttlePercent());
  const int dep = depth();                                       // +0x214
  const int above = terrain_ ? int(sub_.pos.y - groundHeight(sub_.pos.x, sub_.pos.z)) : 0;  // +0x218
  txt(5, true, "%5d", dep / 100);
  pct(6, (500000 - dep) / 5000);
  txt(8, true, "%5d", above / 100);
  pct(9, above / 5000);
  txt(10, false, "%02d:%02d:%02d", hour, minute, second);        // _SYSTEMTIME
  // life support status (FUN_00410000 -> Player +0x364..): units / max, minutes left
  int o2 = 0, o2max = 0, en = 0, enmax = 0;
  if (ship_)
    for (int s = 0; s < int(ship_->slots().size()); ++s)
      if (const ShipSystems::Tank* t = ship_->tank(s); t && t->kind < 2) {
        (t->kind == 0 ? o2 : en) += t->fill;
        (t->kind == 0 ? o2max : enmax) += t->max;
      }
  txt(14, false, "%3d", o2);
  pct(15, o2max ? o2 * 100 / o2max : 0);
  txt(16, false, "%3d", en);
  pct(17, enmax ? en * 100 / enmax : 0);
  const int om = ship_ ? life_.oxygenMinutes(*ship_, sub_.shipClass()) : 0;
  const int em = ship_ ? life_.energyMinutes(*ship_, sub_.shipClass(), lifeInput()) : -1;
  txt(23, true, "%3d ", om);
  if (em < 0) txt(24, true, "%s", "999 ");
  else txt(24, true, "%3d ", em);
  // colours by minutes left: < 5 blinking green/red, < 10 red, < 20 yellow, else green (FUN_0043f510 0x43fadf..)
  auto colour = [&](size_t a, size_t b, int m) {
    for (size_t i : {a, b})
      if (HudElement* e = el(i)) {
        e->blink = m < 5;
        e->color = m < 5 ? rgb565(0, 200, 0) : m < 10 ? rgb565(255, 0, 0) : m < 20 ? rgb565(255, 200, 0) : rgb565(0, 200, 0);
        e->blinkColor = rgb565(255, 0, 0);
      }
  };
  colour(23, 14, om);
  colour(24, 16, em < 0 ? 999 : em);
  // cargo capacity (FUN_00410000: +0x374 = slots with flag 1 (= the bays) whose layer 1 is empty, +0x378 =
  // FUN_00417cf0 12/24/36 = all bays; every cell of a placed item is occupied, FUN_0040f2f0)
  if (player_) {
    int freeCells = 0;
    for (int c : player_->cargo) freeCells += c < 0;
    const int all = int(player_->cargo.size());
    txt(12, false, "%2d", freeCells);
    pct(13, all ? freeCells * 100 / all : 0);
  }
  // active weapon (FUN_0043f510): 25 value " %d: " slot; 26 / 27 values cleared, labels: no device or an artifact
  // (vtable +0x20 = 10) -> 26 "" ; else the name FUN_0042ae00 (["Ausgebaut " (338) if upgraded] + class text),
  // launchers (+0x270) "%s (%d)" with the shots +0x268; a name starting with text 338 is split: 26 = text 338,
  // 27 = the rest after it and the blank. Blinking (+0x148) of 26 / 27: no shots and a reload possible (FUN_00417530)
  if (player_) {
    txt(25, false, " %d: ", player_->activeWeapon);
    HudElement* e26 = el(26);
    HudElement* e27 = el(27);
    for (HudElement* e : {e26, e27})
      if (e) { e->label.clear(); e->value.clear(); e->blink = false; }
    const CatalogItem* w = weapons::weaponAt(*player_, catalog_, player_->activeWeapon);
    if (w && e26) {
      std::string name;
      for (const WeaponLine& l : weaponLines())
        if (l.slot == player_->activeWeapon) name = l.name;
      const int shots = weapons::ammo(*player_, catalog_, player_->activeWeapon);
      if (w->launcher) {
        name += " (" + std::to_string(shots) + ")";
        const bool blink = shots == 0 && weapons::canReload(*player_, catalog_, player_->activeWeapon);
        e26->blink = blink;
        if (e27) e27->blink = blink;
      }
      const std::string prefix = catalog_.text(338);
      if (!prefix.empty() && name.compare(0, prefix.size(), prefix) == 0) {
        e26->label = prefix;
        if (e27) e27->label = name.size() > prefix.size() + 1 ? name.substr(prefix.size() + 1) : "";
      } else {
        e26->label = name;
      }
    }
  }
  // instruments: compass heading (FUN_0047b370 of the forward vector, 0 = +z), pitch ladder, roll line
  for (HudElement& e : hud) {
    if (e.type == HudElement::Compass) e.angle = std::fmod(sub_.yaw * 57.29578 + 720.0, 360.0);
    else if (e.type == HudElement::Anglemeter) {
      e.angle = sub_.pitch * 57.29578;
      e.marks[0] = sub_.shipClass().pitchMinI;  // +0x334 / +0x338 (PitchAngle of the class, FUN_004b6480)
      e.marks[1] = sub_.shipClass().pitchMaxI;
    }
    else if (e.type == HudElement::GunHyroscope) e.angle = sub_.roll * 57.29578;
  }
  // hull: text = damage %, scale = remaining (FUN_004bfa90), blinking below 10
  const int health = ship_ ? 100 - ship_->hullPercent() : 100;
  txt(21, false, "%3d", 100 - health);
  pct(22, health);
  if (HudElement* e = el(21)) e->blink = health < 10;
}

std::string World::lifeHud() const {
  if (!ship_) return "";
  const int em = life_.energyMinutes(*ship_, sub_.shipClass(), lifeInput());
  char buf[64];
  std::snprintf(buf, sizeof buf, "Sauerstoff %3d min  Energie %3d min", life_.oxygenMinutes(*ship_, sub_.shipClass()),
                em < 0 ? 999 : em);
  return buf;
}

std::string World::weaponKey(int slot) {
  if (!player_) return "";
  if (slot == 0) weapons::selectNext(*player_, catalog_);  // FUN_0045fcd0
  else if (slot == player_->activeWeapon) return weapons::reload(*player_, catalog_) ? "Nachgeladen" : "";
  else {
    weapons::select(*player_, catalog_, slot);  // FUN_00410630 (BEEP)
    playOwn(Sfx::Beep, 0.6f);
  }
  return "";
}

bool World::specialDeviceActive() const {
  // FUN_00410750 (active weapon device) with RTTI REFINERY_BOX / CITY_CONTROL_BOX / WEAPON_TORPEDO_TOWER
  if (!player_) return false;
  const int wb = weapons::weaponBay(*player_, player_->activeWeapon);
  if (wb < 0 || wb >= int(player_->cargo.size())) return false;
  const int b = cargo::anchorOf(*player_, wb);
  if (b < 0 || b >= int(player_->cargo.size()) || player_->cargoState[size_t(b)] != 2) return false;
  const CatalogItem* it = catalog_.find(player_->cargo[size_t(b)]);
  if (!it) return false;
  return it->keyword.rfind("REFINERY_BOX_", 0) == 0 || it->keyword == "WEAPON_TORPEDO_TOWER" ||
         (it->keyword.size() == 18 && it->keyword.rfind("CITY_", 0) == 0 && it->keyword.compare(6, 12, "_CONTROL_BOX") == 0);
}

std::string World::fireKey() {
  // FUN_00460180: beam on (DAT_00643ccc) and either no special device active or a target marked (DAT_00643cd8) ->
  // catch ("Ernte alles" running: 576); winch mode (DAT_00643cd0) -> kingpin (FUN_00538410 / FUN_005254a0); otherwise
  // the weapon / device (FUN_004bed00(0))
  if (beam_.on && (beamTarget() || !specialDeviceActive())) return harvest(false);
  if (winch_.on) {  // FUN_00460180: winch mode -> the kingpin (only without one out)
    fireKingpin();
    return "";
  }
  return fireWeapon();
}

void World::beamMouseFromLocal(float u, float f) {
  // FUN_00536700: x = ((u + 2000) (W - 1) + 2000) / 4000, y = H - ((f - 1500) (H - 1) + 3000) / 6000 - 1
  const int W = 640, H = 480;
  mouseX_ = std::clamp((int(u + 2000.0f) * (W - 1) + 2000) / 4000, 0, W - 1);
  mouseY_ = std::clamp(H - (int(f - 1500.0f) * (H - 1) + 3000) / 6000 - 1, 0, H - 1);
  mouseWarp_ = true;
}

void World::beamMove(int k, int ms) {
  if (!beam_.on) {  // FUN_004604c0 ..: beam first, else the winch
    if (winch_.on) winchMove(k, ms);
    return;
  }
  const int W = 640, H = 480;  // the beam point from the mouse as in updateBeam
  int u = (mouseX_ * 4000 + W / 2) / (W - 1) - 2000;
  int f = ((H - mouseY_ - 1) * 6000 + H / 2) / (H - 1) + 1500;
  if (k == 0) u = std::max(-2000, u - ms / 2);
  else if (k == 1) u = std::min(2000, u + ms / 2);
  else if (k == 2) f = std::max(1500, f - ms / 2);
  else f = std::min(7500, f + ms / 2);
  beam_.lock.on = false;  // +0x18 = 0
  beamMouseFromLocal(float(u), float(f));
}

void World::toggleWinch() {
  if (inCapsule() || combat_) return;  // FUN_004604a0: +0x388, not in the combat modes
  if (silentBlocks()) return;       // FUN_004bdca0
  if (winch_.on) {
    if (kingpin_.on) return;        // DAT_00643990
    winch_.on = false;
  } else {
    if (view_ != View::Cockpit) return;  // DAT_00634450 == 2; combat modes (DAT_0063971c & 0x80) do not exist offline
    if (tow_.towing) {
      towRelease();  // +0x394 (towing another SARAC) -> FUN_004c3340: unhook instead
    } else if (ship_ && ship_->efficiency(0x1D) < 0.01) {  // FUN_00415ec0: the winch (slot 29)
      msg_.text = catalog_.text(572);  // DAT_0060f0e0 "Winde wegen starker Beschädigung außer Funktion", 3000 ms
      msg_.nextMs = 3000;
    } else {
      if (dockDevice_) toggleDockingDevice(true);  // FUN_004bef40(1, 0)
      stopHarvestAll(false);                       // FUN_005355a0(0)
      beam_.on = false;                               // DAT_00643ccc = 0
      winch_.on = true;
    }
  }
  playOwn(Sfx::Beep, 0.4f);  // FUN_00459590(ECX = player, EDX = 0x13)
}

// FUN_00538410: the winch object's rows from the player (+0x80 forward, +0x8C up, +0x98 side) and the aim angles
// (4096ths of a turn, FUN_004c5900 / FUN_004c58b0): down d = -up cos(ay) + forward sin(ay) (normalised), forward =
// n(d x side); side' = side cos(ax) - d sin(ax) (normalised), d = n(side' x forward)
void World::winchMatrix() { winchRows(winch_.aim, sub_.upRow(), sub_.sideRow(), sub_.fwdRow()); }

// FUN_005385e0 (only without a kingpin out): aim x = (mouse x * 1024 + W / 2) / (W - 1) - 0x200, y = ((H - mouse y -
// 1) * 1024 + H / 2) / (H - 1) - 0x200; every queued left click (event type 1) fires (FUN_00538930)
void World::winchFrame() {
  if (kingpin_.on) { winch_.clicks = 0; return; }
  const int W = 640, H = 480;
  winch_.aim.ax = (mouseX_ * 1024 + W / 2) / (W - 1) - 0x200;
  winch_.aim.ay = ((H - mouseY_ - 1) * 1024 + H / 2) / (H - 1) - 0x200;
  const int clicks = winch_.clicks;
  winch_.clicks = 0;
  for (int i = 0; i < clicks; ++i) fireKingpin();
}

// Alt + arrows in the winch mode (FUN_005388a0 left x -, FUN_00538810 right x +, FUN_00538780 back y -, FUN_005386f0
// forward y +): ms / 4 (towards zero), limited to +-0x200, then the mouse to the aim (FUN_00492070): x = ((ax + 0x200)
// (W - 1) + 0x200) >> 10, y = H - 1 - (((ay + 0x200) (H - 1) + 0x200) >> 10); nothing with a kingpin out
void World::winchMove(int k, int ms) {
  if (kingpin_.on) return;
  const int step = ms / 4;
  int& v = k < 2 ? winch_.aim.ax : winch_.aim.ay;
  v = (k == 0 || k == 2) ? std::max(-0x200, v - step) : std::min(0x200, v + step);
  const int W = 640, H = 480;
  mouseX_ = ((winch_.aim.ax + 0x200) * (W - 1) + 0x200) / 1024;
  mouseY_ = H - 1 - ((winch_.aim.ay + 0x200) * (H - 1) + 0x200) / 1024;
  mouseWarp_ = true;
}

// FUN_00538930 (click) / FUN_00460180 (fire key in the winch mode): only without a kingpin out; rows from
// FUN_00538410, the kingpin at the player (FUN_005254a0(kingpin.ob, 3000, player pos, forward): +0x154 0, +0x214
// 200, +0x158 1000, +0x218 3000), +0x8C = -down, +0x98 = side; TORPEDO (7) at the player
void World::fireKingpin() {
  if (kingpin_.on) return;
  winchMatrix();
  if (!kingpinModel_) kingpinModel_ = model("object\\weapon\\kingpin\\kingpin.ob");
  Kingpin k;
  k.on = true;
  k.pos = {float(int(sub_.pos.x)), float(int(sub_.pos.y)), float(int(sub_.pos.z))};
  for (int i = 0; i < 3; ++i) {
    k.dir[i] = winch_.aim.f[i];
    k.side[i] = winch_.aim.r[i];
    k.up[i] = -winch_.aim.d[i];
  }
  k.moves = newMoves(kingpinModel_);
  k.netId = nextWeaponId();
  kingpin_ = k;
  playOwn(Sfx::Torpedo, 0.9f);
}

// FUN_00525550 every 20-ms tick (no tow target DAT_00643994 offline): speed +-5 (DAT_005dadd4) up to +-1000 (+0x158,
// the sign kept), distance += speed * 20 / 1000, position = player - up * distance >> 10; below 200 -> removed
// (return 0, FUN_00525530: DAT_00643990 = 0, +0x390 = 0). Above the ground (terrain +0x6C) and within the range 3000:
// an object hit (FUN_0054a240; the player itself does not count) while flying out -> back (speed -1); otherwise (at
// the ground / the range) flying out -> back. Last: MovedThing 1 (the cable) to distance - maxY (+0xC0) - 200
// (FUN_004a0270(1, .., 0, 0))
void World::kingpinTick() {
  Kingpin& k = kingpin_;
  if (!k.on) return;
  if (tow_.target) {  // DAT_00643994: sitting on the tow target
    if (!kingpinOnTarget()) k = Kingpin{};
    return;
  }
  if (k.speed < 0) {
    if (-1000 < k.speed) k.speed -= 5;
  } else if (k.speed < 1000) {
    k.speed += 5;
  }
  k.dist += k.speed * 0x14 / 1000;
  const int p[3] = {int(sub_.pos.x), int(sub_.pos.y), int(sub_.pos.z)};
  for (int i = 0; i < 3; ++i) {
    const int v = (k.up[i] * k.dist) >> 10;
    (&k.pos.x)[i] = float(p[i] - v);
  }
  if (k.dist < 200) { k = Kingpin{}; return; }
  const float g = groundHeight(k.pos.x, k.pos.z);
  if (g < k.pos.y && k.dist < 3000) {
    // FUN_0054a240 with the kingpin (asm 0x525987): only while extending (+0x154 >= 1, else the result is ignored). The
    // kingpin is a mover of type 4 (vtable 0x5950CC +0xC = FUN_00403240), so its ten box points along its rows (+0x80
    // forward, +0x8C = -cable direction, +0x98 side) are tested in turn, each against the fixed objects, animals,
    // police boats, transport ships and foreign SARACs as for a torpedo (A186); the first point that touches
    // decides: a foreign SARAC (type 0x4E22) is the tow branch, anything else sends it back (+0x154 = -1)
    const int r = kingpinModel_ ? kingpinModel_->ob.radius : 0;
    if (k.speed > 0) {
      Vec3 pts[10];
      const Vec3 f{float(k.dir[0]) / 1024, float(k.dir[1]) / 1024, float(k.dir[2]) / 1024};
      const Vec3 sd{float(k.side[0]) / 1024, float(k.side[1]) / 1024, float(k.side[2]) / 1024};
      const Vec3 up{float(k.up[0]) / 1024, float(k.up[1]) / 1024, float(k.up[2]) / 1024};
      const int n = moverBoxPoints(kingpinModel_, k.pos, f, sd, up, pts);
      bool hit = false;
      for (int q = 0; q < n && !hit; ++q) {
        const Vec3& p = pts[q];
        if (const int ri = remoteHitBy(p, r); ri >= 0) {
          kingpinTowHit(size_t(ri));
          if (k.moves && kingpinModel_)
            k.moves->set(kingpinModel_->ob, 1, k.dist - kingpinModel_->ob.maxY - 200, 0, 0, uint32_t(clockMs_));
          return;
        }
        hit = insideObject(p, r, -1, nullptr);
        if (!hit)
          for (const AnimalPos& ap : animalsNear(p, 3000)) {  // moving objects (animal collision objects)
            const float ar = animalGrid_.radius[size_t(animals_.animals()[size_t(ap.index)].type)];
            for (const Vec3& mp : animalMembers(ap.index)) {
              const Vec3 d = mp - p;
              if (d.x * d.x + d.y * d.y + d.z * d.z < ar * ar) { hit = true; break; }
            }
            if (hit) break;
          }
        if (!hit)
          for (const PoliceBoat& b : police_.boats()) {
            if (!b.active) continue;
            const Vec3 d = b.pos - p;
            if (d.x * d.x + d.y * d.y + d.z * d.z < policeRadius_ * policeRadius_) { hit = true; break; }
          }
        if (!hit) hit = transportHitBy(p, r) >= 0;
      }
      if (hit) k.speed = -1;
    }
  } else if (k.speed > 0) {
    k.speed = -1;
  }
  if (k.moves && kingpinModel_)
    k.moves->set(kingpinModel_->ob, 1, k.dist - kingpinModel_->ob.maxY - 200, 0, 0, uint32_t(clockMs_));
}

// ---- winch tow (docs/gameplay/09_harvesting.md) ----------------------------------------------------------------------

namespace {
const RemoteSubs::View* viewOf(const std::vector<RemoteSubs::View>& r, uint16_t station) {
  for (const RemoteSubs::View& v : r)
    if (v.station == station) return &v;
  return nullptr;
}
float speedOf(const RemoteSubs::View& v) { return std::sqrt(v.vel.x * v.vel.x + v.vel.y * v.vel.y + v.vel.z * v.vel.z); }
// proxy vtable +0x90 FUN_00528c80: FUN_00521e30 (not destroyed, throttle +0x15C 0), not the capsule (+0x270), the
// docking device in (+0x274)
bool proxyTowable(const RemoteSubs::View& v) { return !v.throttle && !v.capsule && !v.dockDevice; }
constexpr double kTurnUnits = 4096.0 / (2.0 * kPi);  // angle units of FUN_0051eb30 (4096 / turn)
}  // namespace

// FUN_004c3190 (Kingpin_Tick before 0xA7): standing still (+0x15C throttle, +0x154 speed, +0x21C vertical), not
// destroyed, not docked to a player (+0x290 < 1) or docking (DAT_006439c0), not dormant (+0x3E8 / DAT_00643be4), not in
// the capsule, neither towed (+0x1BC) nor towing (+0x394), a kingpin out, no pause (+0x39C); the screen flags
// (DAT_005dbd40 & 0x22) do not exist at sea here
bool World::towStartOk() const {
  return sub_.throttlePercent() == 0 && sub_.speedInt() == 0 && std::lround(sub_.vertSpeed) == 0 && !destroyed() &&
         pd_.state < 1 && !docking() && dormantMs_ < 0 && !inCapsule() && !tow_.towedBy && !tow_.towing && kingpin_.on &&
         tow_.cooldownMs == 0;
}

// FUN_004c3230: the same, but towing (+0x394 set)
bool World::towKeepOk() const {
  return sub_.throttlePercent() == 0 && sub_.speedInt() == 0 && std::lround(sub_.vertSpeed) == 0 && !destroyed() &&
         pd_.state < 1 && !docking() && dormantMs_ < 0 && !inCapsule() && !tow_.towedBy && tow_.towing && kingpin_.on &&
         tow_.cooldownMs == 0;
}

// Player vtable +0x94 FUN_004c30f0 (asked by 0xA7): FUN_00521e50 (speed 0 and +0x90 = FUN_004c3090: throttle 0, not
// destroyed, no +0x290, not docking, not dormant, not in the capsule, docking device in), neither towed nor towing, no
// kingpin on a target (DAT_00643990 / DAT_00643994)
bool World::canBeTowed() const {
  return sub_.speedInt() == 0 && sub_.throttlePercent() == 0 && !destroyed() && pd_.state < 1 && !docking() &&
         dormantMs_ < 0 && !inCapsule() && !dockDevice_ && !tow_.towedBy && !tow_.towing && !(kingpin_.on && tow_.target);
}

// Kingpin_Tick FUN_00525550 0x5258..: the extending kingpin touched a foreign SARAC (DAT_00649d38, type 0x4E22): its
// docking device out -> texts 545 / 546; the winch < 0.01 -> text 572; FUN_004c3190 and its vtable +0x94
// (FUN_00528cb0: speed 0, +0x90) -> FUN_00525ad0: 0xA7 to it, waiting (+0x220 = 1, +0x224 = now); otherwise back
void World::kingpinTowHit(size_t idx) {
  if (idx >= remote_.size() || !kingpin_.on) return;
  const RemoteSubs::View& v = remote_[idx];
  kingpin_.speed = -1;
  if (v.dockDevice) {  // piVar2[0x9d] = +0x274
    msg_.text = catalog_.text(545) + "\n" + catalog_.text(546);
    msg_.nextMs = 3000;
    return;
  }
  if (ship_ && ship_->efficiency(0x1D) < 0.01) {
    msg_.text = catalog_.text(572);
    msg_.nextMs = 3000;
    return;
  }
  if (!towStartOk() || !v.fresh || speedOf(v) >= 1.0f || !proxyTowable(v)) return;
  tow_.target = v.station;
  tow_.pending = true;
  tow_.pendingMs = clockMs_;
  tow_.out.push_back({0, v.station});
  kingpinOnTarget();  // sits on it at once
}

// Kingpin_Tick FUN_00525550 with DAT_00643994: no answer within DAT_005dadd8 = 10000 ms -> "CONNECTOR: Timeout", back;
// otherwise on top of the target (its up row * (box top +0xC0 + 50 + kingpin +0xC4) >> 10), the rows towards the
// player (+0x8C = n(player - kingpin)), distance = |player - kingpin|. It goes (return 0) once the distance is below
// player +0xC4 + 50 + kingpin +0xC0 or the target hangs at the tower (+0x1C0), unless still waiting.
bool World::kingpinOnTarget() {
  Kingpin& k = kingpin_;
  if (tow_.pending && clockMs_ - tow_.pendingMs > 10000.0) {
    tow_.pending = false;
    tow_.target = 0;
    k.speed = -1;
    return true;
  }
  const RemoteSubs::View* t = viewOf(remote_, tow_.target);
  if (!t) {  // **assumption** A223: the target's proxy is gone (no reports) -> back as after a refusal
    tow_.pending = false;
    tow_.target = 0;
    k.speed = -1;
    return true;
  }
  int sd[3], up[3], fw[3];
  subAxesRad(t->yaw, t->pitch, t->roll, sd, up, fw);
  const Model* tm = remoteModel(t->shipClass);
  const int h = (tm ? tm->ob.maxY : 0) + 50 + (kingpinModel_ ? kingpinModel_->ob.minY : 0);
  for (int i = 0; i < 3; ++i) (&k.pos.x)[i] = float(int((&t->pos.x)[i]) + ((up[i] * h) >> 10));
  const double d[3] = {double(sub_.pos.x) - k.pos.x, double(sub_.pos.y) - k.pos.y, double(sub_.pos.z) - k.pos.z};
  const double l = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
  if (l > 0) {
    for (int i = 0; i < 3; ++i) k.up[i] = int(std::lround(d[i] * 1024 / l));
    crossNormalized(k.up, k.dir, k.side);
    crossNormalized(k.side, k.up, k.dir);
  }
  k.dist = int(l);
  const auto f = tow_.follow.find(tow_.target);
  const bool hangs = f != tow_.follow.end() && f->second.attached;
  const int near = (subModel_ ? subModel_->ob.minY : 0) + 50 + (kingpinModel_ ? kingpinModel_->ob.maxY : 0);
  if (k.moves && kingpinModel_)
    k.moves->set(kingpinModel_->ob, 1, k.dist - kingpinModel_->ob.maxY - 200, 0, 0, uint32_t(clockMs_));
  return !((k.dist < near || hangs) && !tow_.pending);
}

// 0xA7 received (FUN_004a8ef0): its proxy known and vtable +0x94 -> 0xA8 back and FUN_004c3400 (harvesting ends
// FUN_005355a0, +0x1C0 = 0, +0x1BC = it); otherwise 0xA9
void World::towRequestFrom(uint16_t station) {
  if (viewOf(remote_, station) && canBeTowed()) {
    tow_.out.push_back({1, station});
    stopHarvestAll(false);
    beam_.on = false;
    tow_.towedBy = station;
    tow_.attached = false;
    // FUN_004c3400 keeps the angle fields as they are: +0x16C / +0x170 of the player count 32768 per turn, which
    // FUN_0051eb30 compares with its 4096-per-turn targets (the original mixes the units, kept)
    tow_.own = TowFollow{};
    tow_.own.pos = sub_.pos;
    sub_.angleFields(tow_.own.a3, tow_.own.a1, tow_.own.a2);
    tow_.own.yaw = sub_.yaw;
    tow_.own.pitch = sub_.pitch;
    tow_.own.roll = sub_.roll;
  } else {
    tow_.out.push_back({2, station});
  }
}

// 0xA8 (FUN_004a8f80) / 0xA9 (FUN_004a8ff0): with a kingpin out FUN_00525b10(proxy or 0): no longer waiting; refused or
// no proxy -> FUN_00525ab0: target gone, back
void World::towAnswerFrom(uint16_t station, bool accept) {
  if (!kingpin_.on) return;
  tow_.pending = false;
  if (!accept || !viewOf(remote_, station)) {
    tow_.target = 0;
    kingpin_.speed = -1;
  }
}

// 0x2D received (FUN_004a5120, station = the tower): towed by it -> vtable +0x68 (unhooked); its kingpin copies lose
// their target and go back (+0x230 = 0, speed -1)
void World::towReleaseFrom(uint16_t station) {
  if (tow_.towedBy && tow_.towedBy == station) {
    towUnhookSelf();
    return;
  }
  for (KingpinCopy& k : weaponCopies_.kingpins)
    if (k.station == station && k.target) {
      k.target = 0;
      k.speed = -1;
    }
}

// A276: FUN_004a33c0 (0x01, exit code 3): towed (+0x1BC) by the station that entered the city -> the penalty
// (0x1D / 0x1E for the own home; online the server's), DAT_00603bfc = 0 and FUN_00534950(city - 1): the docking run
// state 2, i.e. straight into that city. The tow ends with it.
void World::cityEnteredBy(uint16_t station, int city) {
  if (!tow_.towedBy || tow_.towedBy != station || city < 1 || city > 6 || destroyed()) return;
  tow_.towedBy = 0;
  tow_.attached = false;
  tow_.intoCity = city;
}

// FUN_004c32c0 (its report says towed by the own station): only another one and without the pause +0x39C; +0x394 =
// it, +0x398 = 0; with a kingpin out it becomes the kingpin's target, no longer waiting (FUN_00525b10)
void World::towTake(uint16_t station) {
  if (tow_.towing == station || tow_.cooldownMs != 0) return;
  tow_.towing = station;
  tow_.hooked = false;
  if (kingpin_.on) {
    tow_.target = station;
    tow_.pending = false;
  }
}

// FUN_004c3340: kingpin target gone (FUN_00525ab0), 0x2D (FUN_004ac8c0, a SARAC: type >= 0x4E21) and the pause +0x39C
// = 4000, +0x394 / +0x398 = 0, "Schleppvorrichtung" / "ausgeklinkt" (120 / 122, 3000 ms)
void World::towRelease() {
  if (!tow_.towing) return;
  if (kingpin_.on) {
    tow_.target = 0;
    tow_.pending = false;
    kingpin_.speed = -1;
  }
  tow_.out.push_back({3, tow_.towing});
  tow_.cooldownMs = 4000;
  tow_.towing = 0;
  tow_.hooked = false;
  msg_.text = catalog_.text(120) + "\n" + catalog_.text(122);
  msg_.nextMs = 3000;
}

// Player vtable +0x68 FUN_004c33d0: FUN_0051f060 (+0x64, +0x1BC / +0x1C0 = 0), "Schleppvorrichtung" / "ausgeklinkt"
void World::towUnhookSelf() {
  // FUN_0051f060 -> vtable +0x64 FUN_004bc060 (A223): the angle fields from the rows, pitch / roll << 3 -
  // the pull's 4096ths (FUN_0051eb30) become the player's 32768ths again (asin(side.y): the roll changes sign)
  if (tow_.towedBy) sub_.anglesFromOwnRows();
  tow_.towedBy = 0;
  tow_.attached = false;
  msg_.text = catalog_.text(120) + "\n" + catalog_.text(122);
  msg_.nextMs = 3000;
}

bool World::towerPose(uint16_t station, Vec3& pos, float& yaw, float& pitch, float& roll, Vec3& vel) const {
  if (station == ownStation_) {
    pos = sub_.pos;
    yaw = sub_.yaw;
    pitch = sub_.pitch;
    roll = sub_.roll;
    vel = sub_.velocity();
    return true;
  }
  const RemoteSubs::View* v = viewOf(remote_, station);
  if (!v) return false;
  pos = v->pos;
  yaw = v->yaw;
  pitch = v->pitch;
  roll = v->roll;
  vel = v->vel;
  return true;
}

// Per tick (FUN_004b66a0 0x4b68..): the pause +0x39C -= 20; towing: its proxy +0x90 (throttle 0, no capsule, docking
// device in) or unhooked; the winch < 0.01 -> text 572 and unhooked; with the kingpin out FUN_004c3230 or unhooked.
// Destroyed (Player_Destroyed FUN_004be760): unhooked on both sides. The others' reports (FUN_004a2580): towed by the
// own station -> FUN_004c32c0; the own towed one not towed any more -> FUN_004c3340; every towed proxy follows its tower
// (FUN_0051eb30); one hanging at the own SARAC hooks it (FUN_004c3320: +0x398 = 1, winch mode off, 120 / 121).
void World::towTick(float dt) {
  const int ms = int(std::lround(dt * 1000.0f));
  tow_.cooldownMs = std::max(0, tow_.cooldownMs - ms);
  if (destroyed()) {
    if (tow_.towing) towRelease();
    if (tow_.towedBy) towUnhookSelf();
  }
  for (RemoteSubs::View& v : remote_) {
    if (ownStation_ && v.towedBy == ownStation_) towTake(v.station);
    else if (tow_.towing == v.station && !(kingpin_.on && tow_.pending)) towRelease();
  }
  if (tow_.towing) {
    const RemoteSubs::View* t = viewOf(remote_, tow_.towing);
    if (!t || !proxyTowable(*t)) {
      towRelease();
    } else if (ship_ && ship_->efficiency(0x1D) < 0.01) {
      msg_.text = catalog_.text(572);
      msg_.nextMs = 3000;
      towRelease();
    } else if (kingpin_.on && !towKeepOk()) {
      towRelease();
    }
  }
  sub_.towLoad = tow_.towing ? (ship_ ? ship_->damagePercent(0x1D) : 0) : -1;
  sub_.towHooked = tow_.towing && tow_.hooked;
  // foreign towed SARACs: drawn at their tower (proxy +0x1BC set by the report, +0x64 angles from the rows at the start)
  for (auto it = tow_.follow.begin(); it != tow_.follow.end();) {
    const RemoteSubs::View* v = viewOf(remote_, it->first);
    it = v && v->towedBy ? std::next(it) : tow_.follow.erase(it);
  }
  for (RemoteSubs::View& v : remote_) {
    if (!v.towedBy) continue;
    Vec3 tp, tv;
    float ty, tpitch, tr;
    if (!towerPose(v.towedBy, tp, ty, tpitch, tr, tv)) continue;
    auto [it, fresh] = tow_.follow.try_emplace(v.station, towFollowOfRows(v.pos, v.yaw, v.pitch, v.roll));
    if (towFollowStep(it->second, tp, ty, tpitch, tr, ms) && v.towedBy == ownStation_ && tow_.towing == v.station) {
      tow_.hooked = true;  // FUN_004c3320
      winch_.on = false;
      msg_.text = catalog_.text(120) + "\n" + catalog_.text(121);
      msg_.nextMs = 3000;
    }
    v.pos = it->second.pos;
    v.yaw = it->second.yaw;
    v.pitch = it->second.pitch;
    v.roll = it->second.roll;
  }
}

int World::towRedirect(int point) const {
  if (!tow_.towing || !tow_.hooked || (point != 0 && point != 1 && point != 4 && point != 5)) return -1;
  for (size_t i = 0; i < remote_.size(); ++i)
    if (remote_[i].station == tow_.towing) return int(i);
  return -1;
}

std::optional<World::TowView> World::towView(uint16_t station) const {
  const auto it = tow_.follow.find(station);
  if (it == tow_.follow.end()) return std::nullopt;
  return TowView{it->second.pos, it->second.yaw, it->second.pitch, it->second.roll, it->second.attached};
}

}  // namespace sarac
