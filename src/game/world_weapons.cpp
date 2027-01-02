// World (game/world.h), lights, the camera display, the beam weapon, firing, warnings and targeting.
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

// point lights DAT_006202d0 (at most 5), kept across the frames in the order they were set (see lightSlots_): the
// objects' vtable +4 (sprites FUN_0052b5c0, lasers FUN_00523570) set or drop their entry with the current projection
// and clip window. Called for the main view and - A185 - for the camera display: FUN_0043b350 renders the
// terrain with the frame stamp + 1 (FUN_00544ca0(DAT_00640e74 + 1, 1)), so every object there is prepared again with
// the display's projection; its entries are replaced or dropped and the display is lit by them
void World::pointLightPass(float clipW, float clipH, bool mainView) {
  {  // destructors (FUN_0052b2f0 sprite, FUN_005233d0 laser) removed the entries of objects that are gone
    std::set<uint32_t> alive;
    for (const Effect& e : sprites_.list) if (e.lightId) alive.insert(e.lightId);
    for (const Laser& l : lasers_) if (l.lightId) alive.insert(l.lightId);
    lightSlots_.erase(std::remove_if(lightSlots_.begin(), lightSlots_.end(), [&](uint32_t id) { return !alive.count(id); }),
                      lightSlots_.end());
  }
  for (auto it = lightData_.begin(); it != lightData_.end();)
    it = std::find(lightSlots_.begin(), lightSlots_.end(), it->first) == lightSlots_.end() ? lightData_.erase(it) : std::next(it);
  auto set = [&](uint32_t& id, const Rasterizer::PointLight& l) {  // FUN_0044fdf0: replace or append, full -> ignored
    if (!id) id = ++nextLightId_;
    if (std::find(lightSlots_.begin(), lightSlots_.end(), id) == lightSlots_.end()) {
      if (lightSlots_.size() >= 5) return;
      lightSlots_.push_back(id);
    }
    lightData_[id] = l;
  };
  auto drop = [&](uint32_t id) {  // FUN_0044feb0: the list closes up
    if (!id) return;
    lightSlots_.erase(std::remove(lightSlots_.begin(), lightSlots_.end(), id), lightSlots_.end());
    lightData_.erase(id);
  };
  // order of the vtable +4 calls (A140): the first pass of the terrain walk (FUN_00544ca0 -> FUN_00544f80 with
  // DAT_0064ea8c = 0) visits the cells of the view square (terrainScan); FUN_00548760 prepares the objects of a cell
  // (FUN_00547f10, each object once per frame stamp +0x60, i.e. in the first visited cell of its area) only when one
  // of the cell's corners lies strictly inside the rectangle of FUN_00548290 (scanCullRect). Objects that are not
  // prepared keep their entry with the old values
  const int shift = [&] { int s = 0; while ((1 << s) < (terrain_ ? terrain_->cellSize : 4096)) ++s; return s; }();
  const int cs = 1 << shift;
  const Vec3 c0 = rast_.toCamera(cam_.pos);
  const Vec3 ax[3] = {rast_.toCamera(cam_.pos + Vec3{1, 0, 0}) - c0, rast_.toCamera(cam_.pos + Vec3{0, 1, 0}) - c0,
                      rast_.toCamera(cam_.pos + Vec3{0, 0, 1}) - c0};  // the camera rows' world columns
  // DAT_006428e4..ec / DAT_006428f0..f8 (camera +0x80..+0x88, scale 1024); **approximation**: the float camera of
  // OpenSARAC rounded to the original's integers
  const std::array<int, 3> cam{int(std::floor(cam_.pos.x)), int(std::floor(cam_.pos.y)), int(std::floor(cam_.pos.z))};
  const int fwd[3] = {int(std::lround(ax[0].z * 1024)), int(std::lround(ax[1].z * 1024)), int(std::lround(ax[2].z * 1024))};
  const int range = int(cam_.farZ);  // DAT_00620378 * DAT_006202b0 = 16 * fog step (fog.md)
  const std::vector<std::array<int, 2>> cells = terrainScan(cam[0], cam[2], fwd[0], fwd[1], fwd[2], range, shift);
  std::array<int, 4> rect;
  {
    // DAT_005fe944 / DAT_005fe948 = half the screen size (320 / 240), DAT_006412a8/ac = focal;
    // **assumption** for the camera display: its own half size and focal
    const int f = std::max(1, int(rast_.focal()));
    const int hw = int(clipW) / 2 * range / f, hh = int(clipH) / 2 * range / f;
    const int cornersCam[5][3] = {{0, 0, 0}, {hw, hh, range}, {hw, -hh, range}, {-hw, -hh, range}, {-hw, hh, range}};
    std::array<std::array<int, 3>, 5> pts;
    for (int i = 0; i < 5; ++i) {
      const Vec3 v{float(cornersCam[i][0]), float(cornersCam[i][1]), float(cornersCam[i][2])};
      for (int k = 0; k < 3; ++k)  // FUN_004b3780 (camera -> world), **approximation**: float rows, truncated
        pts[size_t(i)][size_t(k)] = cam[size_t(k)] + int(v.x * ax[k].x + v.y * ax[k].y + v.z * ax[k].z);
    }
    const int mw = terrain_ ? terrain_->width * terrain_->cellSize : 1024 * 4096;
    const int md = terrain_ ? terrain_->depth * terrain_->cellSize : 1024 * 4096;
    rect = scanCullRect(pts, cam, mw, md);
  }
  auto cornerInside = [&](int cx, int cz) {  // FUN_00548760: corners (X, Z), (X + c, Z), (X, Z - c), (X + c, Z - c)
    const int X = cx * cs, Z = (cz + 1) * cs;
    auto in = [&](int x, int z) { return rect[0] < x && x < rect[2] && rect[1] < z && z < rect[3]; };
    return in(X, Z) || in(X + cs, Z) || in(X, Z - cs) || in(X + cs, Z - cs);
  };
  struct Cand { int x0, z0, x1, z1; bool laser; size_t i; bool done = false; };
  std::vector<Cand> order;
  // area of an object (FUN_0054c390, not a rotated box): cells of (x +- r, z +- r), r = radius +0x18
  auto area = [&](const Vec3& p, int r, bool laser, size_t i) {
    const int x = int(std::floor(p.x)), z = int(std::floor(p.z));
    order.push_back({(x - r) >> shift, (z - r) >> shift, (x + r) >> shift, (z + r) >> shift, laser, i});
  };
  // within a cell the area list is walked from its head and FUN_0053def0 inserts at the head: newest first;
  // sprites before lasers in the same cell (**approximation**, the original has one list for both and re-inserts a
  // moving object at the head when its area changes, FUN_0054c590)
  for (size_t i = sprites_.list.size(); i-- > 0;)
    if (sprites_.list[i].light) area(sprites_.list[i].pos, sprites_.list[i].size > 0 ? sprites_.list[i].size : sprites_.list[i].anim->size, false, i);
  for (size_t i = lasers_.size(); i-- > 0;) area(lasers_[i].pos, laserModel_ ? int(laserModel_->ob.radius) : 0, true, i);
  auto spriteLight = [&](Effect& e) {  // FUN_0052b5c0: sprites with the light flag +0x3C
    const Vec3 c = rast_.toCamera(e.pos);
    if (!gfx_.lights || c.z < cam_.nearZ) { drop(e.lightId); return; }
    const int n = int(e.anim->frames.size()), frame = std::min(n - 1, e.ageMs / e.frameMs);
    const float sx = rast_.centerX() + c.x * rast_.focal() / c.z, sy = rast_.centerY() - c.y * rast_.focal() / c.z;
    const float rad = float(e.size > 0 ? e.size : e.anim->size) * rast_.focal() / c.z;  // +0x20 = +0x18 f / z
    if (sx + rad < 0 || sx - rad >= clipW || sy + rad < 0 || sy - rad >= clipH) { drop(e.lightId); return; }
    const int strength = frame > n / 2 && n / 2 > 0 ? (n - frame) * 0x80 / (n / 2) : 0x80;
    set(e.lightId, {sx, sy, 3 * rad, float(strength) / 256.0f, c});
  };
  auto laserLight = [&](Laser& l) {  // FUN_00523570 (laser vtable): r = 2 * (+0x20), I = 0x80, centre inside the view
    const Vec3 c = rast_.toCamera(l.pos);
    if (!gfx_.lights || !laserModel_ || c.z < cam_.nearZ) { drop(l.lightId); return; }
    const float sx = rast_.centerX() + c.x * rast_.focal() / c.z, sy = rast_.centerY() - c.y * rast_.focal() / c.z;
    if (sx < 1 || sy < 1 || sx >= clipW || sy >= clipH) { drop(l.lightId); return; }
    // FUN_00543b40: +0x24 = distance to the camera (FUN_00575e72), +0x20 = radius +0x18 * focal / +0x24
    const float dist = std::sqrt(c.x * c.x + c.y * c.y + c.z * c.z);
    const float rad = float(laserModel_->ob.radius) * rast_.focal() / dist;
    set(l.lightId, {sx, sy, 2 * rad, 0x80 / 256.0f, c});
  };
  for (const auto& cell : cells) {
    bool culled = false, tested = false;
    for (Cand& o : order) {
      if (o.done || cell[0] < o.x0 || cell[0] > o.x1 || cell[1] < o.z0 || cell[1] > o.z1) continue;
      if (!tested) { tested = true; culled = !cornerInside(cell[0], cell[1]); }
      if (culled) break;  // flag 0: the cell's objects are left alone
      o.done = true;
      if (o.laser) laserLight(lasers_[o.i]);
      else spriteLight(sprites_.list[o.i]);
    }
  }
  // the sum over the lights does not depend on their order; the order only decides who gets the 5 entries
  std::vector<Rasterizer::PointLight> lights;
  for (uint32_t id : lightSlots_)
    if (auto it = lightData_.find(id); it != lightData_.end()) lights.push_back(it->second);
  (mainView ? pointLights_ : displayLights_) = lights.size();
  rast_.setPointLights(lights);
}

// FUN_0043b350 with the docking camera (vtable 0x595A90: +8 FUN_0043b4c0, +4 FUN_0043b0e0) or the winch camera
// (0x595A80: +8 FUN_0043b6b0, +4 FUN_0043b660 = FUN_0043b0e0 with the projection doubled): the scene in the display
// rectangle of CABIN\DISPLAY.TXT (width rounded down to 4, FUN_0049aab0; centre w/2, h/2; focal 480 * w / 640,
// FUN_0049ac50), view darkness +0x20, then green (0,200,0) cross lines (w/5..2w/5 and 3w/5..4w/5 at h/2, h/5..2h/5
// and 3h/5..4h/5 at w/2, ends included, FUN_00465570 / FUN_00465470)
void World::drawCameraDisplay(uint16_t* fb, bool winch) {
  const int w = sonar_.width & ~3, h = sonar_.height, x0 = sonar_.left, y0 = sonar_.top;
  if (w <= 0 || h <= 0 || !terrain_) return;
  double f[3], u[3];
  Vec3 pos;
  if (winch) {  // FUN_0043b6b0: at the player, forward = down row (+0x2C), up = forward row (+0x20), side +0x38
    winchMatrix();
    pos = sub_.pos;
    for (int k = 0; k < 3; ++k) { f[k] = winch_.aim.d[k] / 1024.0; u[k] = winch_.aim.f[k] / 1024.0; }
  } else {  // FUN_0043b4c0: player + (forward * 500 - up * 0x38) >> 10, the player's rows
    const int* fw = sub_.fwdRow();
    const int* up = sub_.upRow();
    const int p[3] = {int(sub_.pos.x), int(sub_.pos.y), int(sub_.pos.z)};
    int q[3];
    for (int k = 0; k < 3; ++k) {
      q[k] = p[k] + ((fw[k] * 500 + up[k] * -0x38) >> 10);
      f[k] = fw[k] / 1024.0;
      u[k] = up[k] / 1024.0;
    }
    pos = {float(q[0]), float(q[1]), float(q[2])};
  }
  // view darkness: 0xE0 - main * (winch 0x60 / docking 0x80) / 100 - (side lamps 1 + 2) * 0x20 / 100 - marker *
  // (winch 0x40 / docking 0x20) / 100 (FUN_004bebe0 main in light modes 1..2, FUN_004bec80 / FUN_004bec30 the side
  // lamps in mode 1, FUN_004becd0 marker 100 in modes 1..3; all 0 without energy / in the capsule / dormant)
  const bool energy = (!ship_ || !life_.outOfEnergy(*ship_)) && !inCapsule();  // +0x380, +0x388 (+0x3E8 0 at sea)
  auto eff = [&](int slot) { return ship_ ? int(ship_->efficiency(slot) * 100) : 100; };
  const int mainL = energy && lightMode_ >= 1 && lightMode_ <= 2 ? int((ship_ ? (ship_->efficiency(0x18) + ship_->efficiency(0x19)) * 0.5 : 1.0) * 100) : 0;
  const int sides = energy && lightMode_ == 1 ? eff(0x16) + eff(0x17) : 0;
  const int marker = energy && lightMode_ >= 1 && lightMode_ <= 3 ? 100 : 0;
  const int dark = winch ? 0xE0 - mainL * 0x60 / 100 - sides * 0x20 / 100 - marker * 0x40 / 100
                         : 0xE0 - mainL * 0x80 / 100 - sides * 0x20 / 100 - marker * 0x20 / 100;
  Camera c = cam_;
  c.pos = pos;
  // yaw / pitch / roll of the rows (forward f, up u): forward = (sin yaw cos pitch, sin pitch, cos yaw cos pitch)
  c.pitch = float(std::asin(std::clamp(f[1], -1.0, 1.0)));
  c.yaw = float(std::atan2(f[0], f[2]));
  {
    const double cy = std::cos(c.yaw), sy = std::sin(c.yaw), cp = std::cos(c.pitch), sp = std::sin(c.pitch);
    const double r0[3] = {cy, 0, -sy}, u0[3] = {-sy * sp, cp, -cy * sp};
    c.roll = float(std::atan2(-(u[0] * r0[0] + u[1] * r0[1] + u[2] * r0[2]), u[0] * u0[0] + u[1] * u0[1] + u[2] * u0[2]));
  }
  c.focalPx = float(480 * w / 640) * (winch ? 2.0f : 1.0f);  // DAT_006412a8 (FUN_0043b660 doubles it)
  c.centerX = float(w / 2);
  c.centerY = float(h / 2);
  c.fogBias = float(dark) / 256.0f;
  if (!dispRast_ || dispBuf_.size() != size_t(w) * size_t(h)) {
    dispRast_ = std::make_unique<Rasterizer>(w, h);
    dispBuf_.assign(size_t(w) * size_t(h), kWaterColor);
  }
  std::fill(dispBuf_.begin(), dispBuf_.end(), kWaterColor);
  const Camera saved = cam_;
  std::swap(rast_, *dispRast_);
  cam_ = c;
  // FUN_0044f910(0): no headlight mask; the point lights are set again for the display (pointLightPass, A185)
  rast_.begin(c, dispBuf_.data(), kWaterColor);
  pointLightPass(float(w), float(h), false);
  const size_t lastCones = size_t(conesDrawn_);
  drawSceneObjects(true);
  conesDrawn_ = int(lastCones);
  cam_ = saved;
  std::swap(rast_, *dispRast_);
  for (int y = 0; y < h && y0 + y < 480; ++y)
    for (int x = 0; x < w && x0 + x < 640; ++x)
      if (x0 + x >= 0 && y0 + y >= 0) fb[size_t(y0 + y) * 640 + size_t(x0 + x)] = dispBuf_[size_t(y) * w + x];
  const uint16_t green = uint16_t((200 >> 2) << 5);
  auto hline = [&](int xa, int xb, int y) {
    for (int x = xa; x <= xb; ++x)
      if (x >= 0 && x < w && y >= 0 && y < h) fb[size_t(y0 + y) * 640 + size_t(x0 + x)] = green;
  };
  auto vline = [&](int x, int ya, int yb) {
    for (int y = ya; y <= yb; ++y)
      if (x >= 0 && x < w && y >= 0 && y < h) fb[size_t(y0 + y) * 640 + size_t(x0 + x)] = green;
  };
  hline(w / 5, 2 * w / 5, h / 2);
  hline(3 * w / 5, 4 * w / 5, h / 2);
  vline(w / 2, h / 5, 2 * h / 5);
  vline(w / 2, 3 * h / 5, 4 * h / 5);
}

void World::updateBeam() {
  const bool click = beam_.click;  // the queue is drained (event type 1 = left button pressed)
  beam_.click = false;
  if (!beam_.on || beam_.all.phase != 0) return;
  BeamLock& L = beam_.lock;
  // the mouse moved 6 px or more since locking: unlocked
  if (L.on && (std::abs(mouseX_ - L.mx) >= 6 || std::abs(mouseY_ - L.my) >= 6)) L.on = false;
  if (view_ != View::Cockpit && view_ != View::Forward) {  // DAT_00634450 2 / 4 only
    L.on = false;
    L.target = L.box = L.torp = L.outpost = false;
    return;
  }
  const float fx = std::sin(sub_.yaw), fz = std::cos(sub_.yaw);
  const int W = 640, H = 480;
  float u = float((mouseX_ * 4000 + W / 2) / (W - 1) - 2000);
  float f = float(((H - mouseY_ - 1) * 6000 + H / 2) / (H - 1) + 1500);
  if (L.on) {
    // locked: the beam coordinates of the locked position; out of the field (|u| < 2000, 1500 < f < 7500) or more than
    // 800 from those at locking -> unlocked and back to them; the mouse follows (FUN_00536700 -> [7] / [8])
    const float rx = L.obj.x - sub_.pos.x, rz = L.obj.z - sub_.pos.z;
    u = rx * fz - rz * fx;
    f = rx * fx + rz * fz;
    if (!(u < 2000 && u > -2000 && f < 7500 && f > 1500) || std::abs(u - L.lu) > 800 || std::abs(f - L.lf) > 800) {
      L.on = false;
      u = L.lu;
      f = L.lf;
    }
    beamMouseFromLocal(u, f);
    L.mx = mouseX_;
    L.my = mouseY_;
  }
  auto lockAt = [&](const Vec3& p) {
    L.lu = u; L.lf = f; L.on = true; L.obj = p; L.mx = mouseX_; L.my = mouseY_;
  };
  // FUN_00537e60(0, 0, 0): the first catchable object at the point (no cargo test); new -> BEEP and lock on it
  std::vector<Spawn> sp;
  spawnsNear(sp, 2);
  const Spawn* cand = nullptr;
  for (const Spawn& s : sp)
    if (beamCatchable(s)) { cand = &s; break; }
  if (!cand) {
    L.target = false;
  } else if (!L.target) {
    playOwn(Sfx::Beep, 0.4f);
    L.target = true;
    lockAt(cand->pos);
  }
  if (L.target) {
    if (click) harvest(false);  // FUN_00537e60(1, 1, 1)
    L.box = L.torp = L.outpost = false;
  } else {
    auto device = [&](const char* prefix) {
      if (!player_) return false;
      const int wb = weapons::weaponBay(*player_, player_->activeWeapon);
      const int b = wb >= 0 && wb < int(player_->cargo.size()) ? cargo::anchorOf(*player_, wb) : -1;
      const CatalogItem* it = b >= 0 && player_->cargoState[size_t(b)] == 2 ? catalog_.find(player_->cargo[size_t(b)]) : nullptr;
      if (!it) return false;
      if (std::string(prefix) == "CITY_")
        return it->keyword.size() == 18 && it->keyword.rfind("CITY_", 0) == 0 && it->keyword.compare(6, 12, "_CONTROL_BOX") == 0;
      return it->keyword.rfind(prefix, 0) == 0;
    };
    auto use = [&]() { if (std::string m = fireWeapon(); !m.empty()) { msg_.text = m; msg_.nextMs = 3000; } };
    auto wrong = [&]() {  // 336 "Dies ist die falsche" / 337 "Kontrolleinheit für diese Struktur" (3000 ms)
      msg_.text = catalog_.text(336) + "\n" + catalog_.text(337);
      msg_.nextMs = 3000;
    };
    int ri = -1, oi = -1;
    const int box = selectedPlatform(&ri, false);  // FUN_005380c0 -> +0x58
    const int torp = box < 0 ? selectedPlatform(&ri, true) : -1;  // FUN_005382d0 -> +0x5C
    const int outp = box < 0 && torp < 0 ? selectedOutpostPlatform(&oi) : -1;  // FUN_005381c0 -> +0x64
    if (box >= 0) {
      if (!L.box) {  // new: BEEP, locked on the place object
        playOwn(Sfx::Beep, 0.4f);
        lockAt(instances_[size_t(refineryLinks_.placeInst[size_t(ri)][size_t(box)])].pos);
      }
      if (click) { if (device("REFINERY_BOX_")) use(); else if (device("CITY_")) wrong(); }
    } else if (torp >= 0) {
      if (!L.torp) playOwn(Sfx::Beep, 0.4f);
      Vec3 bp;
      beamPoint(bp);
      lockAt(bp);  // locked on the point itself (every frame)
      if (click && device("WEAPON_TORPEDO_TOWER")) use();
    } else if (outp >= 0) {
      if (!L.outpost) {
        playOwn(Sfx::Beep, 0.4f);
        lockAt(instances_[size_t(outpostLinks_.platformInst[size_t(oi)][size_t(outp)])].pos);
      }
      if (click) { if (device("CITY_")) use(); else if (device("REFINERY_BOX_")) wrong(); }
    }
    L.box = box >= 0;
    L.torp = torp >= 0;
    L.outpost = outp >= 0;
  }
  // nothing selected but locked: back to the coordinates at locking, mouse there, unlocked
  if (!L.target && !L.box && !L.torp && !L.outpost && L.on) {
    beamMouseFromLocal(L.lu, L.lf);
    L.on = false;
  }
}

std::string World::fireWeapon() {
  if (player_ && !destroyed())  // refinery unit in the active slot (FUN_00511590, needs the beam)
    if (const int wb = weapons::weaponBay(*player_, player_->activeWeapon); wb >= 0 && wb < int(player_->cargo.size()))
      if (const int b = cargo::anchorOf(*player_, wb); b >= 0 && b < int(player_->cargo.size()))  // multi-cell devices
      if (const CatalogItem* it = catalog_.find(player_->cargo[size_t(b)]); it && player_->cargoState[size_t(b)] == 2) {
        if (it->keyword.rfind("REFINERY_BOX_", 0) == 0)
          return beam_.on ? useRefineryBox(*it) : catalog_.text(216) + "\n" + catalog_.text(217);
        // SONIC_RESONATOR (vtable 0x599ba4) +0xAC -> +0x24C FUN_00558fb0 (the wave); BURST_EMITTER (0x599e24) -> +0x24C
        // FUN_005592e0 (the decoy); both with the 2000 ms cool-down of FUN_0042aed0
        if (it->keyword == "SONIC_RESONATOR" || it->keyword == "BURST_EMITTER") {
          if (clockMs_ - lastShotMs_ < 2000.0) return "";
          if ((it->keyword == "SONIC_RESONATOR" ? fireEmitter() : fireBurst()) < 0) return "";
          lastShotMs_ = clockMs_;
          fired_ = true;  // FUN_0042af50: +0x3FC = 1
          return "";
        }
        if (it->keyword == "ANTI_ARTIFACT_WEAPON") {  // +0xAC = FUN_0042aed0 (2000 ms) -> +0x24C FUN_00559f30
          if (clockMs_ - lastShotMs_ < 2000.0) return "";
          fireAntiArtifact();
          lastShotMs_ = clockMs_;
          fired_ = true;
          return "";
        }
        if (it->keyword == "WEAPON_TORPEDO_TOWER")  // FUN_00559990: needs the beam (DAT_00643ccc)
          return beam_.on ? useTorpedoTower() : catalog_.text(240) + "\n" + catalog_.text(217);
        if (it->keyword.size() == 18 && it->keyword.rfind("CITY_", 0) == 0 &&
            it->keyword.compare(6, 12, "_CONTROL_BOX") == 0)  // FUN_00511f30
          return beam_.on ? useControlBox(it->keyword[5] - '0') : catalog_.text(236) + "\n" + catalog_.text(217);
      }
  if (!player_ || destroyed()) return "";
  // FUN_0042aed0: +0x250 = 1 -> only when the 2000 ms cool-down (FUN_0042af30) has passed
  if (clockMs_ - lastShotMs_ < 2000.0) return "";
  // net launcher: +0x24C (FUN_00557eb0) returns 0 while a package or net exists -> no ammo used
  if (const CatalogItem* w = weapons::weaponAt(*player_, catalog_, player_->activeWeapon); w && w->ammoType == 14 && net_)
    return "";
  weapons::Shot shot;
  if (!weapons::fire(*player_, catalog_, &shot)) return "";
  lastShotMs_ = clockMs_;
  fired_ = true;  // FUN_0042b380: +0x3FC = 1
  playOwn(Sfx::Torpedo, 0.9f);
  if (ffOption_) {  // the launch functions: light / shock 0x800, heavy 0x1000, harpoon / net 0x400, mines 0x2000
    const CatalogItem* w = weapons::weaponAt(*player_, catalog_, player_->activeWeapon);
    const std::string k = w ? w->keyword : std::string();
    const uint32_t bit = k.rfind("HEAVY_", 0) == 0 ? 0x1000 : (k.rfind("HARPOON", 0) == 0 || shot.net) ? 0x400
                         : shot.mine >= 0 ? 0x2000 : 0x800;
    ffCmd(bit, 1);
  }
  if (shot.projectile) {  // FUN_00555790: start 5 m ahead (dir * 500) at the sub, speed max(max/2, own speed)
    Torpedo t;
    t.model = model(shot.model);
    const float cp = std::cos(sub_.pitch);
    t.dir = {std::sin(sub_.yaw) * cp, std::sin(sub_.pitch), std::cos(sub_.yaw) * cp};
    t.pos = frontPoint();  // FUN_00555790: dir * 500 - up * 100 (roll ignored)
    t.yaw = sub_.yaw;
    t.maxSpeed = shot.maxSpeed;
    t.speed = std::max(shot.maxSpeed / 2, int(sub_.speed));
    t.range = shot.range;
    t.damage = shot.damage;
    t.manual = shot.manual;
    if (shot.guided) t.target = targetLocked_;  // FUN_005251f0 with the locked target (DAT_00643ce8)
    // A215: the unguided torpedo and harpoon (FUN_00524470 / FUN_00522ff0) take the player's side and up rows
    // (FUN_00555790 asm after the constructor: +0x98..+0xA0 and +0x8C..+0x94 = Player's); the guided one
    // (FUN_005251f0) builds them from up (0, 1024, 0) - the guided tick's own start below
    if (!shot.guided) {
      int sd[3], up[3], fw[3];
      sub_.axes(sd, up, fw);
      t.rows = true;
      int d[3] = {int(std::lround(t.dir.x * 1024)), int(std::lround(t.dir.y * 1024)), int(std::lround(t.dir.z * 1024))};
      for (int k = 0; k < 3; ++k) {
        t.dI[k] = d[k];
        t.sI[k] = sd[k];
        t.uI[k] = up[k];
      }
    }
    {  // stepInfo type number (vtable +0x60 = +0x20C from the launch functions) and running number (Projectile_Ctor)
      const CatalogItem* w = weapons::weaponAt(*player_, catalog_, player_->activeWeapon);
      t.netType = launcherNetType(w ? w->ammoType : 0);  // FUN_00555ee0 passes 0x13 (shock)
      t.netId = nextWeaponId();
    }
    // FUN_00555790 & co.: guided (vtable +0x5C(4)) at a foreign SARAC (0x4E22) online -> 0xAE FUN_004ae000
    if (t.target >= kSaracTarget && t.target < kTransportTarget)
      launcherOut_.push_back({uint16_t(t.target - kSaracTarget), t.netType, t.netId, shot.stealth, t.pos, t.dir});
    torpedoes_.push_back(t);
  } else if (shot.net) {  // FUN_00557eb0: only when no package / net exists
    Net n;
    const float cp = std::cos(sub_.pitch);
    n.dir = {std::sin(sub_.yaw) * cp, std::sin(sub_.pitch), std::cos(sub_.yaw) * cp};
    n.speed = std::max(0, int(sub_.speed));
    n.range = shot.range;
    n.damage = shot.damage;
    n.pos = frontPoint();
    n.netId = nextWeaponId();
    if (!netModel_) netModel_ = model("object\\weapon\\net\\net.ob");
    if (!packModel_) packModel_ = model("object\\weapon\\net\\packnet.ob");
    net_ = n;
    packMoves_ = newMoves(packModel_);
    netMoves_.reset();
  } else if (shot.mine >= 0 && netMines_) {  // multiplayer: the server owns the mine (A216), same launch values
    minesLaid_.push_back({shot.mine, sub_.pos - Vec3{0, 100, 0}, sub_.yaw, std::max(0, int(sub_.speed)), shot.damage,
                          shot.manual, shot.smart, shot.mine == 2 && shot.stealth});
    markAttackerNear(sub_.pos);
    playOwn(Sfx::MineDrop, 0.9f);
  } else if (shot.mine >= 0) {  // FUN_00557170..: dropped 1 m below the sub, drifting with the own speed
    Mine m;
    m.kind = shot.mine;
    m.pos = sub_.pos;
    m.pos.y -= 100;
    m.dir = {std::sin(sub_.yaw), 0, std::cos(sub_.yaw)};
    m.hspeed = std::max(0, int(sub_.speed));
    m.damage = shot.damage;
    m.timer = shot.mine == 2 ? 8000 : 10000;
    m.manual = shot.manual;
    m.smart = shot.smart;
    m.tag = homeSelId_;  // +0x128: the friend tag is written when the mine is laid (Smart only counts it)
    m.stealth = shot.mine == 2 && shot.stealth;
    if (!mineModel_) mineModel_ = model("object\\weapon\\mine\\mine.ob");
    mines_.push_back(m);
    markAttackerNear(m.pos);  // FUN_00557170 / FUN_005575a0 / FUN_005579e0 -> FUN_00491d50 -> FUN_004c39a0(city, 1)
    playOwn(Sfx::MineDrop, 0.9f);
  }
  return "";
}

int World::warningBits() const {
  int bits = 0;
  const auto near = [&](const Vec3& p) {  // FUN_00576028 of the x / z difference < 30000
    const double dx = p.x - sub_.pos.x, dz = p.z - sub_.pos.z;
    return int(std::sqrt(dx * dx + dz * dz)) < 30000;
  };
  for (const Torpedo& t : torpedoes_) {
    if (t.police < 0 || !near(t.pos)) continue;  // own torpedoes: +0x21C = 0, owner = player
    bits |= 1;                                    // owner +0x228 = the boat, no stealth +0x148
    if (t.burst == -1 && t.aim != 2) bits |= 2;   // still aimed at the player (+0x224)
  }
  for (const WeaponCopy& c : weaponCopies_.list) {  // 0xAE copies (vtable 0x595564): +0x98 FUN_00529b50, +0x9C FUN_0052d090
    if (!c.launched || c.stealth || !near(c.pos)) continue;
    const Vec3 d = c.pos - sub_.pos;
    if (fx::length3(int(d.x), int(d.y), int(d.z)) <= 50000) bits |= 1;  // FUN_0054d600 < 0xC351
    if (c.aimed) bits |= 2;
  }
  for (const PoliceBoat& b : police_.boats())  // only active boats are in the mover list (FUN_005330c0)
    if (b.active && b.aiming && near(b.pos)) bits |= 4;
  if (ship_) {
    int o2 = 0, o2m = 0, en = 0, enm = 0;
    bool hasO2 = false, hasEn = false;
    for (int s = 0; s < int(ship_->slots().size()); ++s)
      if (const ShipSystems::Tank* t = ship_->tank(s)) {
        if (t->kind == 0) { hasO2 = true; o2 += t->fill; o2m += t->max; }
        else if (t->kind == 1) { hasEn = true; en += t->fill; enm += t->max; }
      }
    if (hasO2 && (o2m == 0 || o2 * 100 / o2m < 1)) bits |= 8;
    if (hasEn && (enm == 0 || en * 100 / enm < 1)) bits |= 8;
  }
  if (depthDamageRate(depth(), 20, artFlags_.deepHull) > 0) bits |= 0x10;
  return bits;
}

int World::warningState() const {
  const int b = warningBits();
  if (b & 2) return 6;
  if ((b & 1) && (b & 4)) return 5;
  if (b & 1) return 4;
  if (b & 4) return 3;
  if (b & 8) return 2;
  return b & 0x10 ? 1 : 0;
}

bool World::warningLampOn() const {
  const int st = warningState();
  if (st == 0 || inCapsule()) return false;
  if (st == 3 || st == 6) return true;
  return clockMs_ <= warnMarkMs_ + 500;  // FUN_0043ea00: within 500 ms of the 1-s mark +0x50
}

int World::updateWarning() {
  const int st = warningState();
  const int snd = st == 0 ? -1 : st == 3 || st == 5 ? 0x17 : 0;  // FUN_0043eb00
  if (snd != -1 && snd != warnSound_) warnChanged_ = true;     // FUN_0043e9d0
  warnSound_ = snd;
  if (warnMarkMs_ + 1000 < clockMs_) warnMarkMs_ = clockMs_;   // FUN_0043e940
  else if (!warnChanged_) return -1;
  warnChanged_ = false;
  int started = -1;
  if (snd != 0x17 && torpWarnVoice_ && mixer_) { mixer_->stop(torpWarnVoice_); torpWarnVoice_ = 0; }
  if (snd == 0x17) {
    if (!torpWarnVoice_ || !mixer_ || !mixer_->playing(torpWarnVoice_)) {
      started = 0x17;
      ++torpWarnStarts_;
      if (mixer_) torpWarnVoice_ = mixer_->play(Sfx::TorpWarn, 0.8f);
    }
  } else if (snd == 0) {
    started = 0;
    ++alarmStarts_;
    if (mixer_) mixer_->play(Sfx::Alarm, 0.8f);
  }
  return started;
}

// FUN_005592e0: vtable +0x264 = shots +0xB0 (10 at the purchase, FUN_00559230) > 0; c = ftol(+0x10C * 100) with
// FUN_00559400 (damage % >= limit +0xAC -> 0, > 75 -> 0.4, > 50 -> 0.6, < 26 -> 1, else 0.8); c = 0 -> nothing; shots -1;
// BURST_OBJECT FUN_0052c3c0 (box.ob) with the rising sprite expl.bi (lowexpl.bi without the graphics option) at the SARAC
// + (0, 300, 0): frame 400 ms, size 200, rise 500 -> 1000 cm/s (+ (500 * 20) / (frames * 400) per tick); added to the
// moving objects (FUN_005330c0); FUN_00533800: every guided torpedo (type 0x2717) aiming at the SARAC turns to it when
// FUN_0047b280(c) (rand % 100 < c); sound 13 (MINEDROP) at the SARAC
void World::engineBubbles(int& t, int& d, bool on, int speed, const Vec3& pos, const int side[3], const int up[3],
                          const int fwd[3], const std::array<std::array<int, 3>, 2>& pts, int zShift) {
  if (!on) { t = d = 0; return; }
  t += kTickMs;
  d += perTick(speed);
  if (d < debrisRng_.range(60, 100) && t < 200) return;
  for (const auto& p : pts) {
    const int z = p[2] - zShift;
    const int P[3] = {int(pos.x), int(pos.y), int(pos.z)};
    Vec3 at;
    float* o[3] = {&at.x, &at.y, &at.z};
    for (int k = 0; k < 3; ++k) *o[k] = float(P[k] + ((fwd[k] * z + up[k] * p[1] + side[k] * p[0]) >> 10));
    if (Effect* effect = spawnEffect("OBJECT\\CLOUD\\CLOUD.BI", at, {.frameMs = 250, .sizeCm = 100})) {
      effect->maxSpeed = 1000;
      effect->inc = (1000 * 20) / std::max(1, int(effect->anim->frames.size()) * 250);
    }
  }
  t = d = 0;
}

int World::fireAntiArtifact() {
  if (!player_ || destroyed()) return -1;
  // FUN_00559f30: +0xB0 = 1; FUN_00459590(SARAC, 0x18 = THUMPER); FUN_00418be0(1) on the own cargo: every installed
  // artefact (type 10, state installed) is destroyed (FUN_0040eaa0) -> FUN_0043a880(1, 3000, DAT_0060f12c = text 591)
  // and (asm 0x418c80) event 0 with code 0x1C to the open dialog of the dialog manager 0x620070 (FUN_00430ef0) - a
  // refresh; at sea no dialog is open, so it has no effect
  playOwn(Sfx::Thumper, 1.0f);
  bool gone = false;
  for (int b = 0; b < int(player_->cargo.size()); ++b) {
    if (cargo::anchorOf(*player_, b) != b || b >= int(player_->cargoState.size()) || player_->cargoState[size_t(b)] != 2)
      continue;
    const CatalogItem* it = catalog_.find(player_->cargo[size_t(b)]);
    if (!it || it->artifact == CatalogItem::Artifact::None) continue;
    cargo::remove(*player_, b);
    gone = true;
  }
  if (gone) msg_.text = catalog_.text(591);
  if (netRefineries_) effectNet_.push_back({2});  // 0xB0 FUN_004ae0a0 (the range is the server's)
  // FUN_00559ee0: range 15000, at more than 50 % damage (125 - %) * 200; FUN_004ae0a0 sends it to the others.
  // FUN_00535790 (outside the city, DAT_005dbd44 = 0): every SARAC (0x4E22 / 0x2711) within the range, the own one
  // included, sparks for 3000 ms (+0x200 = 3000, +0x204 = 0)
  trails_.startSparks();
  return 0;
}

void World::emitterKey() {
  if (!player_ || destroyed() || docking() || inCapsule() || dormantRunning()) return;
  int best = -1, bestD = 0;
  for (int b = 0; b < int(player_->cargo.size()); ++b) {
    if (cargo::anchorOf(*player_, b) != b) continue;
    const CatalogItem* it = catalog_.find(player_->cargo[size_t(b)]);
    if (!it || it->keyword != "BURST_EMITTER") continue;
    const int f = player_->cargoFill[size_t(b)];
    if (f == 0) continue;  // +0xB0
    const int d = player_->cargoDamage[size_t(b)] / 10000;  // +0x28 / 10000
    if (best < 0 || d < bestD) { best = b; bestD = d; }
  }
  if (best < 0 || player_->cargoState[size_t(best)] != 2) return;  // FUN_00410140: installed
  if (clockMs_ - lastShotMs_ < 2000.0) return;                     // +0xAC = FUN_0042aed0
  if (fireBurst(best) < 0) return;
  lastShotMs_ = clockMs_;
  fired_ = true;
}

int World::fireBurst(int bay) {
  if (!ship_ || destroyed() || !player_) return -1;
  const int wb = bay >= 0 ? bay : weapons::weaponBay(*player_, player_->activeWeapon);
  const int b = wb >= 0 ? cargo::anchorOf(*player_, wb) : -1;
  if (b < 0) return -1;
  const int f = player_->cargoFill[size_t(b)];
  int shots = f < 0 ? 10 : f;
  if (shots <= 0) return -1;
  const CatalogItem* it = catalog_.find(player_->cargo[size_t(b)]);
  const int dmax = it && it->numbers.size() > 1 ? it->numbers[1] * 10000 : 0;
  const int d = dmax > 0 ? int((long long)player_->cargoDamage[size_t(b)] * 100 / dmax) : 0;
  const double eff = d >= 80 ? 0.0 : d > 75 ? 0.4 : d > 50 ? 0.6 : d < 26 ? 1.0 : 0.8;  // +0xAC = 80 (FUN_0042b080)
  const int chance = int(eff * 100.0);
  if (chance == 0) return -1;
  cargo::setFill(*player_, b, shots - 1);
  Burst bu;
  bu.id = nextBurstId_++;
  bu.pos = sub_.pos + Vec3{0, 300, 0};
  bursts_.push_back(bu);
  if (!burstModel_) burstModel_ = model("object\\tools\\box\\box.ob");
  const size_t before = sprites_.list.size();
  spawnEffect("OBJECT\\EXPL\\EXPL.BI", bu.pos, {.frameMs = 400, .sizeCm = 200});
  if (sprites_.list.size() > before) {
    Effect& e = sprites_.list.back();
    const int frames = std::max(1, int(e.anim->frames.size()));
    e.speed = 500;
    e.maxSpeed = 1000;
    e.inc = (500 * 20) / (frames * 400);
    e.burst = bu.id;
  }
  // FUN_00533800 walks every mover of class 0x2717 aiming at the SARAC (+0x224) - the police torpedoes and
  // the guided tower torpedoes (FUN_005251f0, vtable 0x595018, vtable +0x10 FUN_0052cdc0 = 0x2717) alike
  for (Torpedo& t : torpedoes_)
    if ((t.police >= 0 || t.towerGuided) && t.burst == -1 && debrisRng_.range(0, 99) < chance) t.burst = bu.id;
  playOwn(Sfx::MineDrop, 1.0f);
  if (netRefineries_) effectNet_.push_back({0});  // 0x81 FUN_004ad510
  return 0;
}

// FUN_005330f0 (removing a mover): the burst leaves the list; every guided torpedo aiming at it (+0x224) loses its
// target (+0x224 = 0) and runs straight on (burst -2)
void World::endBurst(int id) {
  bursts_.erase(std::remove_if(bursts_.begin(), bursts_.end(), [&](const Burst& x) { return x.id == id; }), bursts_.end());
  for (Torpedo& t : torpedoes_)
    if (t.burst == id) t.burst = -2;
}

bool World::burstAlive(int id, Vec3* pos) const {
  for (const Burst& b : bursts_)
    if (b.id == id) { if (pos) *pos = b.pos; return true; }
  return false;
}

int World::fireEmitter() {
  if (!ship_ || destroyed()) return -1;
  // FUN_00558fb0: R = ftol(a * 7500), D = ftol(e * 20) with the emitter's own damage; 0 -> nothing (no power used)
  int dpct = 0;
  if (player_) dpct = weapons::damagePercent(*player_, catalog_, weapons::weaponBay(*player_, player_->activeWeapon));
  const int R = int(weapons::accuracy(dpct, true) * 7500), D = int(weapons::efficiency(dpct) * 20);
  if (R == 0 || D == 0 || !ship_->usePower(15)) return -1;
  // FUN_00558fb0 (asm 0x55901f..): every moving object (DAT_006439b8) except the own SARAC: d = |obj - SARAC| - SARAC
  // radius (+0x18) - object radius (+0x18); <= R/3 -> 3D, <= 2R/3 -> 2D, <= R -> D (vtable +0x48, type 5: animals
  // FUN_00402870, MAAT FUN_0046d790, torpedoes / mines FUN_0051f080 = +0x190 = 1 -> they go off)
  const int P[3] = {int(sub_.pos.x), int(sub_.pos.y), int(sub_.pos.z)};
  const int own = int(subRadius());
  auto band = [&](const Vec3& p, int r) {
    const int d = fx::length3(int(p.x) - P[0], int(p.y) - P[1], int(p.z) - P[2]) - own - r;
    return blast_rules::emitterShare(R, D, d);
  };
  int hits = 0;
  std::vector<int> smokedAnimals;
  for (const AnimalPos& ap : animalsNear(float(R) + 30000.0f)) {
    const Model* am = animalModels_[size_t(animals_.animals()[size_t(ap.index)].type)];
    const int r = am ? am->ob.radius : 0;
    if (const int dmg = band(ap.pos, r); dmg > 0) {
      hitAnimal(ap.index, dmg, ap.pos);
      ++hits;
    }
  }
  for (PoliceBoat& b : police_.boats())
    if (b.active && band(b.pos, int(policeRadius_)) > 0) {
      hitPolice(b, band(b.pos, int(policeRadius_)), true, DamageKind::SonicBlast);
      ++hits;
    }
  for (size_t i = 0; i < remote_.size(); ++i) {  // foreign SARACs: type 5 (SONICHIT at the owner)
    if (!remote_[i].fresh) continue;
    const Model* rm = remoteModel(remote_[i].shipClass);
    if (const int dmg = band(remote_[i].pos, rm ? rm->ob.radius : 500); dmg > 0) {
      hitRemote(i, dmg, DamageKind::SonicBlast, 0, 0);
      ++hits;
    }
  }
  const int tr = transports_.model ? transports_.model->ob.radius : 0;
  for (size_t k = transports_.ships.size(); k-- > 0;)  // transport ships: FUN_00552590 (points, type ignored offline)
    if (const int dmg = band(transports_.ships[k].pos, tr); dmg > 0) {
      damageTransport(k, dmg);
      ++hits;
    }
  for (Torpedo& t : torpedoes_)
    if (band(t.pos, t.model ? t.model->ob.radius : 0) > 0) t.range = t.travelled;  // +0x190 = 1
  for (Mine& m : mines_)
    if (!m.fixed && band(m.pos, mineModel_ ? mineModel_->ob.radius : 0) > 0) m.fuse = true;
  // FUN_00533850(R): every moving object with d <= R, the own SARAC included: +0x1F8 = 1000 ms smoke, +0x1FC = 0
  trails_.startSmoke();
  for (const AnimalPos& ap : animalsNear(float(R) + 30000.0f)) {
    const Model* am = animalModels_[size_t(animals_.animals()[size_t(ap.index)].type)];
    if (fx::length3(int(ap.pos.x) - P[0], int(ap.pos.y) - P[1], int(ap.pos.z) - P[2]) - own - (am ? am->ob.radius : 0) <= R)
      trails_.smokeAnimal(ap.index);
  }
  for (size_t k = 0; k < police_.boats().size(); ++k) {
    const PoliceBoat& b = police_.boats()[k];
    if (b.active && fx::length3(int(b.pos.x) - P[0], int(b.pos.y) - P[1], int(b.pos.z) - P[2]) - own - int(policeRadius_) <= R)
      trails_.smokeBoat(int(k));
  }
  for (const Transport& t : transports_.ships)
    if (fx::length3(int(t.pos.x) - P[0], int(t.pos.y) - P[1], int(t.pos.z) - P[2]) - own - tr <= R)
      trails_.smokeTransport(t.id);
  playOwn(Sfx::Sonic, 0.8f);  // FUN_00459590(SARAC, 0x15 = SONIC)
  if (netRefineries_) effectNet_.push_back({1});  // 0x8A FUN_004ad850
  return hits;
}

void World::damageShip(int amount, int zone, DamageKind kind) {
  if (!ship_ || invulnerable_) return;  // FUN_004bf7b0: DAT_00639764 (cheat word wryipxvn) - nothing at all
  // FUN_004bf7b0 (Player vtable +0x48): sound at the player before the damage - type 5 SONICHIT (0x14), 0x10 HIT,
  // 0 none, others HIT with the channel volume v = 0x310 (no amount), 6 * amount + 0x34C below 30, else 0x400
  // (FUN_00495750: +0x24 = 10000 (v - 1024) / 1024 mB)
  if (kind == DamageKind::SonicBlast) playOwn(Sfx::SonicHit, 0.8f);
  else if (kind == DamageKind::EnergyDrain) playOwn(Sfx::Hit, 0.8f);
  else if (kind != DamageKind::Silent) {
    playOwn(Sfx::Hit, 0.8f * float(std::pow(10.0, channelMb(damageSoundVolume(amount)) / 2000.0)));
  }
  // FUN_004bf7b0 before the damage: case 0x10 FUN_004168b0(5), else 4, .., 1 (the first the energy allows); case 0x13
  // (shock torpedo) FUN_004168b0(amount), else amount - 1, .., 1 - Cargo_DecreasePower takes nothing when the
  // storages hold less than asked
  if (kind == DamageKind::EnergyDrain || kind == DamageKind::ShockTorpedo)
    for (int n = kind == DamageKind::EnergyDrain ? 5 : amount; n > 0 && !ship_->usePower(n); --n) {}
  lastDamageType_ = kind;  // FUN_004bf7b0 hands it to Net_SendDestroyed when this call destroys the SARAC
  // the damage itself: shared with the server's damage book (inv::applyDamage); ship_ is the player's ship
  if (player_ && ship_ == &player_->ship) inv::applyDamage(*player_, catalog_, amount, zone, kind);
  else ship_->takeDamage(amount, zone, kind, nullptr);
  // FUN_004bf7b0: with an amount and the option, FUN_0048e030(0x100 up to 50 / 0x200 above, direction of the face)
  if (amount != 0 && ffOption_) ffCmd(amount <= 0x32 ? 0x100 : 0x200, 1, joy::ffHitDirection(zone));
}

std::string World::helpTopic() const {
  const CatalogItem* w = player_ ? weapons::weaponAt(*player_, catalog_, player_->activeWeapon) : nullptr;
  // vtable +0x1C of the active weapon (FUN_00410750): 0x3B..0x3F REFINERY_BOX_1..5, 0x44 WEAPON_TORPEDO_TOWER
  const bool claim = w && (w->keyword.rfind("REFINERY_BOX_", 0) == 0 || w->keyword == "WEAPON_TORPEDO_TOWER");
  std::string t;
  if (beam_.on) {  // DAT_00643ccc
    // DAT_00643b38 / DAT_00643b3c: box / torpedo place under the beam
    if (selectedPlatform(nullptr, false) >= 0 || selectedPlatform(nullptr, true) >= 0 || claim) return "CLAIMREF";
    t = "TRBEAM";
  } else if (view_ == View::Seraphim) {  // DAT_00634450 == 10
    return "SERAPHIM";
  } else if (dockDevice_) {  // player +0x28C
    return "DOCKINGP";
  } else if (winch_.on) {  // DAT_00643cd0
    return "TOWING";
  } else if (dormantState_ == 1) {  // DAT_00643be4
    return "DORMANT";
  } else if (view_ == View::Cockpit) {
    // cabin DAT_00602dc8 +0xC: set only by FUN_00458b40(2), cleared when mode 2 is left (FUN_00456cb0); +0x10 / +0x24
    // are never set in SARAC.EXE - "cockpit visible" = the cockpit view
    t = "COCKPIT";
    switch (cockpitMode_) {  // DAT_00643bdc
      case 1:
        if (claim) return "CLAIMREF";
        if (w && w->keyword == "HARPOON_LAUNCHER") return "HARPOON";   // class 7
        if (w && w->keyword == "NET_ARRAY_LAUNCHER") return "FISHING";  // class 0xF
        break;
      case 2: return "CMAP";
      case 3: return "CRADIO";
      case 4: return "CINFO";
      case 5: return "CHARVEST";
      default: break;
    }
  }
  if (view_ == View::Photo) return "VCAMERA";  // DAT_00634450 == 0xC
  return t;
}

bool World::activeWeaponGuides() const {  // vtable +0x1A0 of the active weapon: guidance upgrade (4)
  if (!player_) return false;
  const int wb = weapons::weaponBay(*player_, player_->activeWeapon);
  return wb >= 0 && weapons::weaponAt(*player_, catalog_, player_->activeWeapon) && weapons::hasUpgrade(*player_, wb, 4);
}

void World::skipTarget() {  // FUN_00460250 (beam off): the candidate goes onto the skip list
  if (beam_.on || targetCand_ < 0) return;
  skipPos_ = (skipPos_ + 1) % 8;
  skipList_[skipPos_] = targetCand_;
  targetCand_ = -1;
}

void World::updateTargeting() {
  const bool guides = activeWeaponGuides();
  const int wb = player_ ? weapons::weaponBay(*player_, player_->activeWeapon) : -1;
  const float range = guides && player_ && weapons::hasUpgrade(*player_, wb, 2) ? 22500.0f : 15000.0f;
  const float cp = std::cos(sub_.pitch);
  const Vec3 fwd{std::sin(sub_.yaw) * cp, std::sin(sub_.pitch), std::cos(sub_.yaw) * cp};
  bool seen[8] = {};
  int best = -1;
  float bestD = 50000;
  for (const AnimalPos& ap : animalsNear(range + 1000)) {
    if (animals_.animals()[size_t(ap.index)].dead) continue;
    const Vec3 d = ap.pos - sub_.pos;
    const float dist = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
    if (dist > range || dist * (900.0f / 1024.0f) > d.x * fwd.x + d.y * fwd.y + d.z * fwd.z) continue;
    bool skipped = false;
    for (int k = 0; k < 8; ++k)
      if (skipList_[k] == ap.index) { seen[k] = true; skipped = true; }
    if (!skipped && dist < bestD) { best = ap.index; bestD = dist; }
  }
  for (const Transport& tr : transports_.ships) {  // TRANSPORT_SHIP: vtable +0x50 = 1 (FUN_00403250)
    const int code = kTransportTarget + tr.id;
    const Vec3 d = tr.pos - sub_.pos;
    const float dist = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
    if (dist > range || dist * (900.0f / 1024.0f) > d.x * fwd.x + d.y * fwd.y + d.z * fwd.z) continue;
    bool skipped = false;
    for (int k = 0; k < 8; ++k)
      if (skipList_[k] == code) { seen[k] = true; skipped = true; }
    if (!skipped && dist < bestD) { best = code; bestD = dist; }
  }
  for (const RemoteSubs::View& v : remote_) {  // foreign SARACs (proxy 0x4E22 is a mover with +0x50)
    if (!v.fresh || v.capsule) continue;
    const int code = kSaracTarget + v.station;
    const Vec3 d = v.pos - sub_.pos;
    const float dist = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
    if (dist > range || dist * (900.0f / 1024.0f) > d.x * fwd.x + d.y * fwd.y + d.z * fwd.z) continue;
    bool skipped = false;
    for (int k = 0; k < 8; ++k)
      if (skipList_[k] == code) { seen[k] = true; skipped = true; }
    if (!skipped && dist < bestD) { best = code; bestD = dist; }
  }
  for (int k = 0; k < 8; ++k)
    if (!seen[k]) skipList_[k] = -1;  // out of sight: off the skip list
  if (best < 0)  // only skipped ones left: take the next of them again
    for (int k = 1; k <= 8; ++k) {
      const int j = (skipPos_ + k) % 8;
      if (skipList_[j] >= 0) { best = skipList_[j]; skipList_[j] = -1; break; }
    }
  targetCand_ = best;
  targetLocked_ = -1;
  if (best < 0 || !guides) { targetLast_ = best; targetSince_ = clockMs_; targetAnnounced_ = -1; return; }
  if (best != targetLast_) {  // FUN_005348f0: lock timer
    targetLast_ = best;
    targetSince_ = clockMs_;
    targetAnnounced_ = -1;  // in_ECX[3] = 0 while nothing is locked
    return;
  }
  if (clockMs_ - targetSince_ >= 1000.0) {                                          // DAT_005dbd4c
    if (targetAnnounced_ != best) msg_.text = catalog_.text(173) + "\n" + catalog_.text(174);  // "Zielerfassung aktiviert"
    targetAnnounced_ = best;
    targetLocked_ = best;
  }
}

int World::manualDetonate() {
  int n = 0;
  for (Torpedo& t : torpedoes_)
    if (t.manual) { t.range = t.travelled; ++n; }  // goes off in the next tick (same path as reaching the range)
  for (size_t i = 0; i < mines_.size();)
    if (mines_[i].manual) { explodeMine(i); ++n; }
    else ++i;
  if (netMines_) {  // the server's mines of the player: Alt+Space goes to the server
    mineIgnite_ = true;
    for (const auto& [id, sm] : serverMines_)
      if (sm.manual) ++n;
  }
  return n;
}

}  // namespace sarac
