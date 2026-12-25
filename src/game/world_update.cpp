// World (game/world.h), sound, camera, models and textures, the frame update, terrain and effects.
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

void World::playAt(Sfx s, const Vec3& at, float volume) {  // FUN_00459590: object sound at its position
  const float p[3] = {at.x, at.y, at.z};
  mixer_->play3d(s, p, volume);
}

int World::playOwn(Sfx s, float volume) {
  if (!mixer_) return 0;
  const int h = mixer_->play(s, volume);
  if (h) ownVoices_.push_back(h);
  placeOwnVoice(h);
  return h;
}

void World::placeOwnVoice(int h) {  // FUN_00459830 for a voice of the player object (type 0x4E22: +0x74 / +0x160)
  if (!h || !mixer_) return;
  if (view_ == View::External || view_ == View::Seraphim || view_ == View::Photo) {
    const Vec3 v = sub_.velocity();
    const float p[3] = {sub_.pos.x, sub_.pos.y, sub_.pos.z}, vel[3] = {v.x, v.y, v.z};
    mixer_->setPosition(h, p, vel);
  } else {
    mixer_->setHeadRelative(h);
  }
}

void World::placeBoatVoices() {
  if (!mixer_) return;
  boatVoices_.erase(std::remove_if(boatVoices_.begin(), boatVoices_.end(),
                                   [&](const std::pair<int, int>& v) { return !mixer_->playing(v.first); }),
                    boatVoices_.end());
  for (const auto& [h, id] : boatVoices_)
    for (const PoliceBoat& b : police_.boats())
      if (b.city * 8 + b.n == id) {
        const float p[3] = {b.pos.x, b.pos.y, b.pos.z}, zero[3] = {0, 0, 0};
        mixer_->setPosition(h, p, zero);
      }
}

void World::stopSounds() {
  if (!mixer_) return;
  mixer_->stop(sndEngine_);
  mixer_->stop(sndTurn_);
  sndTurn_ = 0;
  mixer_->stop(sndBubble_);
  sndEngine_ = sndBubble_ = 0;
  for (const auto& [key, h] : remoteVoices_) mixer_->stop(h);
  remoteVoices_.clear();
}

void World::updateSound(float dt, bool touching) {
  if (!mixer_) return;
  {  // FUN_00459830 Poll: listener = camera (FUN_004960b0), velocity from its movement
    Mixer::Listener l;
    const float sy = std::sin(cam_.yaw), cy = std::cos(cam_.yaw), sp = std::sin(cam_.pitch), cp = std::cos(cam_.pitch);
    const float p[3] = {cam_.pos.x, cam_.pos.y, cam_.pos.z};
    for (int i = 0; i < 3; ++i) {
      l.pos[i] = p[i];
      l.vel[i] = dt > 0 && listenerValid_ ? (p[i] - lastListener_[i]) / dt : 0.0f;
      lastListener_[i] = p[i];
    }
    listenerValid_ = true;
    const float f[3] = {sy * cp, sp, cy * cp}, r[3] = {cy, 0, -sy};
    for (int i = 0; i < 3; ++i) { l.front[i] = f[i]; l.right[i] = r[i]; }
    mixer_->setListener(l);
  }
  // own sounds: not positioned in the cabin views, at the SARAC in the outside views (Poll: DAT_00634450 3/10/11/12)
  const bool outside = view_ == View::External || view_ == View::Seraphim || view_ == View::Photo;
  (void)outside;
  auto placeOwn = [&](int h) { placeOwnVoice(h); };
  // every frame the voices of the player object follow it (Poll), finished ones are dropped
  ownVoices_.erase(std::remove_if(ownVoices_.begin(), ownVoices_.end(), [&](int h) { return !mixer_->playing(h); }),
                   ownVoices_.end());
  for (int h : ownVoices_) placeOwnVoice(h);
  placeBoatVoices();
  const float rel = std::min(1.0f, std::fabs(sub_.speed) / std::max(1.0f, sub_.shipClass().maxSpeed));
  // Own engine / turning loops: GameSound_Poll FUN_00459830 also walks the own player (it is in DAT_006439b8, see
  // subVoiceCodes): engines +0x19C -> code 3 ENGIN2C, turning +0x1A8 -> code 4 ENGINE22, each through
  // FUN_00459690 -> FUN_00495750(pos +0x74, vel +0x160, 0x400 = 0 mB) - no volume / frequency change afterwards
  // (no other reader of the channels +0x1A0 / +0x1AC)
  {
    const std::vector<int> codes = ownLoopCodes();
    const bool eng = std::find(codes.begin(), codes.end(), 3) != codes.end();
    const bool turn = std::find(codes.begin(), codes.end(), 4) != codes.end();
    auto loop = [&](int& h, bool on, Sfx s) {
      if (on) {
        if (!h || !mixer_->playing(h)) h = mixer_->play(s, 1.0f, 1.0f, true);
        placeOwn(h);
      } else if (h) {
        mixer_->stop(h);  // FUN_00495f10 once the flag dropped
        h = 0;
      }
    };
    loop(sndEngine_, eng, Sfx::Engine2);
    loop(sndTurn_, turn, Sfx::Engine);
  }
  {  // GameSound_Poll FUN_00459830 for the foreign SARAC proxies: engine (code 3) / turning (code 4) loops
    std::map<std::pair<uint16_t, int>, int> keep;
    for (const RemoteVoice& rv : remoteSubVoices(remote_)) {
      const auto key = std::make_pair(rv.station, rv.code);
      int h = 0;
      if (auto it = remoteVoices_.find(key); it != remoteVoices_.end() && mixer_->playing(it->second)) h = it->second;
      if (!h) h = mixer_->play(Sfx(rv.code), 1.0f, 1.0f, true);  // FUN_00459690: channel volume 0x400 (0 mB)
      if (!h) continue;
      const float p[3] = {rv.pos.x, rv.pos.y, rv.pos.z}, vel[3] = {rv.vel.x, rv.vel.y, rv.vel.z};
      mixer_->setPosition(h, p, vel);
      keep[key] = h;
    }
    for (const auto& [key, h] : remoteVoices_)
      if (!keep.count(key) || keep[key] != h) mixer_->stop(h);  // FUN_00495f10 once the flag dropped
    remoteVoices_ = std::move(keep);
  }
  if (rel > 0.15f) {
    if (!sndBubble_ || !mixer_->playing(sndBubble_)) sndBubble_ = mixer_->play(Sfx::Bubble, 0.0f, 1.0f, true);
    mixer_->set(sndBubble_, 0.4f * (rel - 0.15f), 0.8f + 0.4f * rel);
    placeOwn(sndBubble_);
  } else if (sndBubble_) {
    mixer_->stop(sndBubble_);
    sndBubble_ = 0;
  }
  // **own addition** A193: the original lets BLOWTANK / FILLTANK (12.9 / 11.7 s one-shots) run to the end; here they
  // fade out over 300 ms once the climb / sink state (+0x2EC / +0x2F0) is over and the key is released
  if (sndTank_) {
    const bool active = sndTankClimb_ ? (sub_.climbState() || sub_.held(SubAction::Climb))
                                      : (sub_.sinkState() || sub_.held(SubAction::Sink));
    if (!mixer_->playing(sndTank_)) sndTank_ = 0;
    else if (!active) {
      sndTankVol_ -= 0.6f * dt / 0.3f;
      if (sndTankVol_ <= 0) { mixer_->stop(sndTank_); sndTank_ = 0; }
      else mixer_->set(sndTank_, sndTankVol_, 1.0f);
    }
  }
  scratchCooldown_ -= dt;
  // FUN_004b66a0 (0x4b7a4b): stopped by an object with throttle +0x15C > 10 -> ENGSTRAI (the channel of the player
  // object does not restart a playing sound: here at most once per sound length)
  strainCooldown_ -= dt;
  if (sub_.blocked && sub_.throttlePercent() > 10 && strainCooldown_ <= 0) {
    playOwn(Sfx::EngStrain, 0.7f);
    strainCooldown_ = 1.0f;
  }
  if (touching && rel > 0.1f && scratchCooldown_ <= 0) {
    playOwn(Sfx::Scratch, 0.7f);
    scratchCooldown_ = 0.6f;
  }
}

void World::setCameraBasis(const int fi[3], const int ui[3]) {
  // view rows (1024 long) -> our camera angles (Rasterizer::toCamera: forward (sy cp, sp, cy cp), up' = up0 cr - right0 sr)
  const double f[3] = {fi[0] / 1024.0, fi[1] / 1024.0, fi[2] / 1024.0}, u[3] = {ui[0] / 1024.0, ui[1] / 1024.0, ui[2] / 1024.0};
  const double fl = std::sqrt(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]);
  const double yaw = std::atan2(f[0], f[2]), pitch = std::asin(std::clamp(fl > 0 ? f[1] / fl : 0.0, -1.0, 1.0));
  const double cy = std::cos(yaw), sy = std::sin(yaw), cp = std::cos(pitch), sp = std::sin(pitch);
  const double up0[3] = {-sy * sp, cp, -cy * sp}, right0[3] = {cy, 0, -sy};
  const double cr = u[0] * up0[0] + u[1] * up0[1] + u[2] * up0[2], sr = -(u[0] * right0[0] + u[2] * right0[2]);
  cam_.yaw = float(yaw);
  cam_.pitch = float(pitch);
  cam_.roll = float(std::atan2(sr, cr));
}

void World::updateCamera() {
  if (view_ == View::Seraphim) return;
  if (view_ == View::Photo) {
    if (player_ && photoCam_ >= 0 && photoCam_ < int(player_->cameras.size())) {
      const Player::Camera& c = player_->cameras[size_t(photoCam_)];
      cam_.pos = {c.x, c.y, c.z};
      // the view rows -> our camera angles (Rasterizer::toCamera: forward (sy cp, sp, cy cp), up' = up0 cr - right0 sr)
      setCameraBasis(photoF_, photoU_);
      return;
    }
    view_ = View::Cockpit;
  }
  const float fx = std::sin(sub_.yaw) * std::cos(sub_.pitch), fz = std::cos(sub_.yaw) * std::cos(sub_.pitch);
  const float fy = std::sin(sub_.pitch);
  if (view_ == View::External) {  // F4 orbit camera (FUN_00456d00): heading + yaw offset, pitch, distance
    (void)fx; (void)fy; (void)fz;
    const float k = 6.2831853f / 1024.0f;
    const float yaw = sub_.yaw + float(orbitYaw_) * k, pitch = float(orbitPitch_) * k;
    const float d = float(orbitDist_);
    const float dx = std::sin(yaw) * std::cos(pitch), dz = std::cos(yaw) * std::cos(pitch), dy = -std::sin(pitch);
    cam_.pos = {sub_.pos.x - dx * d, sub_.pos.y - dy * d, sub_.pos.z - dz * d};
    // (FUN_00456d00 does not query the terrain: the camera may go below the ground like in the original)
    cam_.yaw = yaw;
    cam_.pitch = -pitch;
    cam_.roll = 0;
  } else {  // cabin views (FUN_00457990): the ship's rows (+0x80 forward, +0x8C up, +0x98 side = starboard) turned
    (void)fx; (void)fy; (void)fz;
    const int* F = sub_.fwdRow();
    const int* U = sub_.upRow();
    const int* S = sub_.sideRow();
    int f[3], u[3];
    int ahead = 0;  // eye = pos + (forward * ahead + up * 100) >> 10 (cm)
    for (int k = 0; k < 3; ++k) {
      switch (view_) {
        case View::Port: f[k] = -S[k]; u[k] = U[k]; break;       // 0x457fd9: forward -side, up, side forward
        case View::Starboard: f[k] = S[k]; u[k] = U[k]; break;   // 0x457d2e: forward side, up, side -forward
        case View::Aft: f[k] = -F[k]; u[k] = U[k]; break;        // 0x458285: forward -forward, side -side
        case View::Up: f[k] = U[k]; u[k] = -F[k]; break;         // 0x45850b: forward up, up -forward
        case View::Down: f[k] = -U[k]; u[k] = F[k]; break;       // 0x45873f: forward -up, up forward
        default: f[k] = F[k]; u[k] = U[k]; break;                // 2 / 4 (0x457aa5): the ship's matrix (FUN_004b29b0)
      }
    }
    if (view_ == View::Cockpit || view_ == View::Forward || view_ == View::Aft) ahead = 200;
    cam_.pos = {sub_.pos.x + float(F[0] * ahead + U[0] * 100) / 1024.0f, sub_.pos.y + float(F[1] * ahead + U[1] * 100) / 1024.0f,
                sub_.pos.z + float(F[2] * ahead + U[2] * 100) / 1024.0f};
    setCameraBasis(f, u);
  }
}

float World::groundHeight(float x, float z) const {
  // Terrain::heightAt() works in "cell space" (x = cx*cell, z = cz*cell)
  return terrain_->heightAt(worldToCellX(x) * terrain_->cellSize, worldToCellZ(z) * terrain_->cellSize);
}

const World::Model* World::model(const std::string& file) {
  auto it = models_.find(file);
  if (it != models_.end()) return it->second.get();
  std::unique_ptr<Model> m;
  if (auto ob = loadObject(vfs_, file)) {
    m = std::make_unique<Model>();
    m->ob = std::move(*ob);
    const std::string dir = dirOf(m->ob.path);
    // bounding boxes for box mapping, per (texture, group, type): FUN_00466410 keeps 6 boxes (FUN_004b14a0) per
    // (texture, group DAT_006396ec), FUN_004664d0(ECX = type) adds the facet's vertices to that type's box
    std::map<std::tuple<int, int, int>, std::array<float, 6>> boxes;
    for (const ObFacet& f : m->ob.facets) {
      if (f.map != ObFacet::Box) continue;
      auto [it2, fresh] = boxes.try_emplace({f.texture, f.mapGroup, f.mapType}, std::array<float, 6>{1e9f, 1e9f, 1e9f, -1e9f, -1e9f, -1e9f});
      (void)fresh;
      for (int k : f.idx) {
        if (k < 0 || size_t(k) >= m->ob.points.size()) continue;
        for (int ax = 0; ax < 3; ++ax) {
          it2->second[size_t(ax)] = std::min(it2->second[size_t(ax)], float(m->ob.points[size_t(k)][size_t(ax)]));
          it2->second[size_t(ax) + 3] = std::max(it2->second[size_t(ax) + 3], float(m->ob.points[size_t(k)][size_t(ax)]));
        }
      }
    }
    for (const ObFacet& f : m->ob.facets) {
      uint16_t c = 0xA514;  // neutral grey
      const Image* tex = nullptr;
      std::vector<std::array<float, 2>> uv;
      bool valid = f.idx.size() >= 3;
      for (int k : f.idx) valid &= (k >= 0 && size_t(k) < m->ob.points.size());
      if (f.texture >= 0 && size_t(f.texture) < m->ob.textures.size()) {
        c = textureAverage(dir, m->ob.textures[size_t(f.texture)]);
        tex = texture(dir, m->ob.textures[size_t(f.texture)]);
        if (tex && valid) {
          const std::tuple<int, int, int> key{f.texture, f.mapGroup, f.mapType};
          auto bx = boxes.count(key) ? boxes[key] : std::array<float, 6>{};
          uv = computeUV(m->ob, f, tex->width, tex->height, bx);
        } else {
          tex = nullptr;
        }
      } else {
        // colour facets (FUN_0044ac40 / FUN_00455f90) draw +0x20 as read (69 untextured facets have colour 0 = black);
        // facets without colour byte are never drawn (FUN_004aef90, drawInstance)
        c = f.hasColor ? f.color : 0;
      }
      m->facetColor.push_back(c);
      m->facetTex.push_back(tex);
      m->facetShadeless.push_back(f.tag == 0x21);
      {
        std::array<int, 3> nn{0, 0, 0x400};
        if (f.idx.size() >= 3) {
          const auto& P = m->ob.points;
          auto at = [&](int k) { return P[size_t(std::clamp(f.idx[size_t(k)], 0, int(P.size()) - 1))]; };
          if (!P.empty()) {
            const auto p0 = at(0), p1 = at(1), p2 = at(2);
            const int a[3] = {p0[0] - p1[0], p0[1] - p1[1], p0[2] - p1[2]}, b[3] = {p2[0] - p1[0], p2[1] - p1[1], p2[2] - p1[2]};
            int o[3];
            fx::cross1024(b, a, o);
            nn = {o[0], o[1], o[2]};
          }
        }
        m->facetNormal.push_back(nn);
      }
      Model::Flick fl;
      if (tex && f.flickFrames > 1) {  // FUN_0046c3e0: frame k = texture name with the last digit counted up k times
        std::string name = m->ob.textures[size_t(f.texture)];
        fl.frames.push_back(tex);
        fl.ms = f.flickMs;
        for (int k = 1; k < f.flickFrames && !name.empty(); ++k) {
          size_t p = name.size() - 1;
          name[p] = char(name[p] + 1);
          if (name[p] == ':' && p > 0) { name[p] = '0'; name[p - 1] = char(name[p - 1] + 1); }
          const Image* fr = texture(dir, name);
          fl.frames.push_back(fr ? fr : tex);
        }
      }
      m->facetFlick.push_back(std::move(fl));
      m->facetUV.push_back(std::move(uv));
    }
  }
  return (models_[file] = std::move(m)).get();
}

const Image* World::texture(const std::string& objDir, const std::string& tex) {
  const std::string key = objDir + "|" + tex;
  if (auto it = objTextures_.find(key); it != objTextures_.end()) return it->second.get();
  std::unique_ptr<Image> out;
  for (const std::string& base : {objDir + tex, tex}) {
    for (const char* ext : {".CLZ", ".CCC"}) {
      auto d = vfs_.read(base + ext);
      if (auto img = d ? decodeImage(base + ext, *d) : std::nullopt; img && img->bpp == 2) {
        out = std::make_unique<Image>(std::move(*img));
        brightenOnLoad(*out, base);
        out->updateKeyed();
        break;
      }
    }
    if (out) break;
  }
  return (objTextures_[key] = std::move(out)).get();
}

uint16_t World::textureAverage(const std::string& objDir, const std::string& tex) {
  const std::string key = objDir + "|" + tex;
  if (auto it = texAvg_.find(key); it != texAvg_.end()) return it->second;
  const Image* img = texture(objDir, tex);  // as loaded (FUN_00493b50 brightening included)
  if (!img || img->pixels16.empty()) return texAvg_[key] = 0xA514;
  uint64_t r = 0, g = 0, b = 0, n = 0;
  for (size_t i = 0; i < img->pixels16.size(); i += 7) {
    const uint16_t v = img->pixels16[i];
    r += v >> 11;
    g += (v >> 5) & 63;
    b += v & 31;
    ++n;
  }
  return texAvg_[key] = uint16_t((r / n) << 11 | (g / n) << 5 | (b / n));
}

void World::placeAtCity(int i) {
  particlesReset_ = true;  // placement = FUN_005321a0 (see undock)
  if (!terrain_ || cities_.empty()) return;
  const City& c = cities_[size_t(std::clamp(i, 0, int(cities_.size()) - 1))];
  setPose(c.cellX + c.cellDX * 0.5f, c.cellZ + 14.0f, 6000, 0, -12);  // south of the city, looking north (+z)
}

void World::setShipClass(int index) {
  if (classes_.empty()) return;
  if (index < 0 || index >= int(classes_.size())) index = 0;
  shipClass_ = index;
  sub_.setClass(classes_[size_t(index)]);
  subModel_ = model(sub_.shipClass().model.empty() ? "object\\sarac\\yellow\\sarac.ob" : sub_.shipClass().model);
  if (subModel_) {
    const ObModel& b = subModel_->ob;
    sub_.setBox(b.maxX, b.minX, b.maxY, b.minY, b.maxZ, b.minZ);
    sub_.setRadius(b.radius);
    subMoves_ = std::make_shared<MoveState>();  // new player object: parts at 0 (FUN_004b61b0)
    subMoves_->init(b, uint32_t(clockMs_));
    if (dockDevice_) moveDockingDevice(true, 0);
  }
  subCones_.clear();  // FUN_005219b0: the class's LightCone entries (until the first mask 0)
  for (const ShipClass::LightCone& lc : sub_.shipClass().lightCones) {
    if (lc.mask == 0) break;
    for (LightCone& c : makeCones(lc.mask, lc.file, {float(lc.pos[0]), float(lc.pos[1]), float(lc.pos[2])},
                                  {float(lc.dir[0]), float(lc.dir[1]), float(lc.dir[2])}))
      subCones_.push_back(c);
  }
  damageMask_.reset();
  std::string n = sub_.shipClass().damageBmp;  // DamageBmpName (class +0x2E0)
  for (char& ch : n) ch = char(std::toupper(static_cast<unsigned char>(ch)));
  for (const char* ext : {".RLE", ".BLZ"})
    if (!damageMask_)
      if (auto d = vfs_.read(n + ext))
        if (auto i = decodeImage(n + ext, *d); i && i->bpp == 1) damageMask_ = std::make_unique<Image>(std::move(*i));
}

void World::setPose(float cx, float cz, float h, float yawDeg, float pitchDeg) {
  if (!terrain_) return;
  particlesReset_ = true;  // a placement (FUN_005321a0)
  sub_.pos.x = cellToWorldX(cx);
  sub_.pos.z = cellToWorldZ(cz);
  sub_.pos.y = groundHeight(sub_.pos.x, sub_.pos.z) + h;
  sub_.setAngles(yawDeg / 57.2958f, pitchDeg / 57.2958f, 0);
  cam_.pos = sub_.pos;
  cam_.yaw = sub_.yaw;
  cam_.pitch = sub_.pitch;
  updateCamera();
}

void World::releaseInputs() {
  // **assumption** (A189, own addition): the original polls the keyboard every frame (DirectInput) and FUN_0043eb80 only
  // clears the target lock; here the key-up would go to the screen and the key would stay held
  for (int a = 0; a < int(SubAction::Count); ++a) sub_.setAction(SubAction(a), false);
  harvestHeld_ = 0;
  for (bool& b : beamMoveHeld_) b = false;
}

void World::backgroundTick(float elapsed) {
  if (!terrain_ || destroyed()) return;  // Player_Destroyed FUN_004be760 removes the timer
  background_ = true;
  float left = std::min(elapsed, 1.0f);  // FUN_00499bd0: at most 0x32 steps of 20 ms
  while (left > 1e-4f) {
    const float step = std::min(left, 0.1f);
    update(step);
    left -= step;
  }
  background_ = false;
}

void World::update(float dt) {
  if (!terrain_) return;
  clockMs_ += double(dt) * 1000.0;
  radio_.expire(int64_t(clockMs_));  // FUN_0041ca70
  if (harvestHeld_ != 0) {  // Ernte row keys held: step every 201 ms
    harvestHoldMs_ += dt * 1000.0f;
    if (harvestHoldMs_ >= 201) {
      harvestHoldMs_ = 0;
      if (cockpitMode_ == 5) harvestStep(harvestHeld_);
    }
  }
  for (int k = 0; k < 4; ++k)
    if (beamMoveHeld_[k]) beamMove(k, int(std::lround(dt * 1000.0f)));
  CollisionEnv env;
  env.ground = [this](float x, float z) { return groundHeight(x, z); };
  env.groundNormal = [this](float x, float z) {
    Vec3 n;
    terrain_->normalAt(worldToCellX(x) * terrain_->cellSize, worldToCellZ(z) * terrain_->cellSize, n.x, n.y, n.z);
    return n;
  };
  env.solid = [this](const Vec3& p) {
    solidRemote_ = -1;
    // FUN_0054a240: towing with the SARAC hooked (+0x394 / +0x398) -> radius + 400
    if (insideObject(p, sub_.radius() + (sub_.towHooked ? 400 : 0)) || insideAnimal(p)) return true;
    solidRemote_ = remoteSolidAt(p);  // foreign SARACs are solid objects too (proxy vtable +0x1C FUN_00526e60)
    return solidRemote_ >= 0;
  };
  env.moverHit = [this](int point, int speed) {  // FUN_00533290: the hit object is a mover (DAT_00649d38)
    if (solidRemote_ < 0 || size_t(solidRemote_) >= remote_.size()) return false;
    RamContact c = ramContact(solidRemote_, point);
    c.speed = speed;
    ramContacts_.push_back(c);
    return true;
  };
  refineryPillars(env.refineries);
  if (autopilot_ && terrain_) {  // FUN_004c0fb0 runs inside the player tick (0x4b70f8)
    apEnv_.seaLevel = int(seaLevel());
    apEnv_.worldW = int(terrain_->width * terrain_->cellSize);
    apEnv_.worldD = int(terrain_->depth * terrain_->cellSize);
    apEnv_.ground = [this](int x, int z) { return int(groundHeight(float(x), float(z))); };  // vtable +0x6C
    apEnv_.obstacles = [this](std::vector<ApObstacle>& out) { apObstacleList(out); };
    env.autopilot = &apEnv_;
  }
  if (ship_) {
    for (int s = 0; s < 16; ++s) sub_.efficiency[s] = ship_->efficiency(s);  // device slots 1..15 drive the model
    // FUN_00443170 / FUN_00443280: the status display only redraws when a device has its "changed" flag (+0x1C),
    // the redraw flag +0x2C is set (cargo changes FUN_00410310 / FUN_00416160, ...) or the empty active weapon blinks;
    // the redraw colours the flagged devices (200,200,0) and clears the flags - so a highlight stays until the next
    // redraw; FUN_00415f30 sets +0x2C when it removes a used-up device or expired artifact - covered by the cargo
    // comparison below
    std::map<int, float> changed;
    for (size_t s = 0; s < ship_->slots().size(); ++s)
      if (ship_->takeChanged(int(s))) changed[ship_->slots()[s].maskId] = 1.0f;
    // empty active weapon (vtable +0x268 = 0) that can be reloaded (FUN_00417530): redraw every DAT_005ada44 = 500 ms
    bool emptyActive = false;
    for (const WeaponLine& l : weaponLines())
      emptyActive = emptyActive || (l.active && !l.icon.empty() && l.ammo == 0 &&
                                    player_ && weapons::canReload(*player_, catalog_, l.slot));
    const bool blink = emptyActive && clockMs_ - statusRedrawMs_ > 500;
    if (!changed.empty()) { flash_ = std::move(changed); statusRedrawMs_ = clockMs_; }
    else if ((player_ && player_->cargo != flashCargo_) || blink) { flash_.clear(); statusRedrawMs_ = clockMs_; }
    if (player_) flashCargo_ = player_->cargo;
  }
  if (silentEndMs_ > 0) {  // FUN_004b66a0: +0x278 -= 20 per tick; below 1 silent running ends
    silentEndMs_ -= int(std::lround(dt * 1000.0f));
    if (silentEndMs_ < 1) {
      silentRunning_ = false;
      silentEndMs_ = 0;
      if (mixer_) mixer_->play(Sfx::Warning, 0.8f);  // FUN_00459790(0x12)
      lightMode_ = 1;  // FUN_004beb10(1)
      if (silentEngine_ && !destroyed() && !docking() && !inCapsule()) sub_.engines = true;  // FUN_004be430
      silentEngine_ = false;
    }
  }
  if (ship_ && !destroyed() && !combat_) {  // life support (FUN_004b66a0 -> FUN_00415f30), docs/gameplay/05_life_support.md
    life_.update(*ship_, sub_.shipClass(), lifeInput(), dt);
    for (float t = 0; t < dt - 1e-6f; t += 0.02f) ship_->leakTick();  // FUN_0042c980 / FUN_0042ccc0 per 20-ms tick
    if (life_.outOfEnergy(*ship_)) {
      // FUN_004b66a0 0x4b7205..: +0x380 == 0 -> text 200 once per failure (+0x288, FUN_0043a880(1, 3000, ..)),
      // autopilot off without message (FUN_004c3ec0(0)), engines off (FUN_004be4e0(0)); leveling and sinking with
      // half range while vtable +0x3C < -300 in Submarine::tick
      if (!energyOutShown_) { message_ = catalog_.text(200); nextMessageMs_ = 3000; }
      energyOutShown_ = true;
      if (autopilot_) autopilotOff(0);
      if (!silentRunning_) allStop();  // FUN_004be4e0(0) only without silent running (in_ECX[0x9c] == 0)
    } else {
      energyOutShown_ = false;
    }
    if (life_.outOfOxygen(*ship_) && !suffocated_) {  // status +0x37C == 0 -> Player+0x190 = 1
      suffocated_ = true;
      startCapsule(true);
    }
  }
  if (destroyed()) {  // Player+0x190 set: controls dead (FUN_004bdce0), engines off
    for (int a = 0; a < int(SubAction::Count); ++a) sub_.setAction(SubAction(a), false);
    sub_.engines = false;
  }
  sub_.hasEnergy = !ship_ || !life_.outOfEnergy(*ship_);  // +0x380
  sub_.autopilot = autopilot_;                              // +0x30C
  sub_.silentRunning = silentRunning_;                      // +0x270
  sub_.steerBase = !destroyed() && !docking();             // FUN_004bdce0 (+0x190, DAT_006439c0)
  sub_.dockDevice = dockDevice_;                            // +0x28C
  sub_.dormantState = dormantMs_ >= 0 ? dormantState_ : 0;
  sub_.dormantGround = false;
  hitAnimal_ = -1;
  playerDockTick(dt);  // FUN_004b66a0 0x4b6e22..: docked to / asking another player -> the tick ends before the movement
  towTick(dt);         // FUN_004b66a0 0x4b6914..: the tower's checks; the others' towed SARACs follow their towers
  if (pdState_ == 0) sub_.update(dt, env);
  if (towedBy_ && pdState_ == 0) {
    // FUN_004b66a0 with +0x1BC: a throttle set (+0x15C) unhooks (vtable +0x68); otherwise FUN_0051eb30 instead of the
    // own movement - pulled up to the tower, then hanging 400 below it with its rows and velocity -, the terrain lift
    // (vtable +0x38) and no collision damage. **assumption** A223: the tower's proxy gone -> unhooked.
    Vec3 tp, tv;
    float ty, tpitch, tr;
    if (sub_.throttlePercent() != 0 || !towerPose(towedBy_, tp, ty, tpitch, tr, tv)) {
      towUnhookSelf();
    } else {
      sub_.takeHits();
      ramContacts_.clear();
      if (towFollowStep(ownFollow_, tp, ty, tpitch, tr, int(std::lround(dt * 1000.0f)))) {
        towAttached_ = true;
        message_ = catalog_.text(120) + "\n" + catalog_.text(121);  // "Schleppvorrichtung" / "eingeklinkt"
        nextMessageMs_ = 3000;
      }
      sub_.towPose(ownFollow_.pos, ownFollow_.yaw, ownFollow_.pitch, ownFollow_.roll, ownFollow_.attached ? tv : Vec3{});
      // vtable +0x38 (asm 0x4b7049..0x4b706f): a lift raises the own SARAC and the tower's proxy (+0x1BC +0x78) by the
      // same amount (A223); the proxy keeps it until its next report (RemoteSubs::lift via takeProxyLifts)
      const int lift = sub_.groundGap(env);
      if (lift > 0) {
        sub_.pos.y += float(lift);
        for (RemoteSubs::View& v : remote_)
          if (v.station == towedBy_) {
            v.pos.y += float(lift);
            proxyLifts_.push_back({towedBy_, lift});
          }
      }
    }
  }
  if (combat_) combatTick(dt);
  for (const Submarine::TickInfo& t : sub_.tickLog) ffTick(t.contact, t.speed);  // 0x4b9247 / 0x4b924d
  if (sub_.joyApOff) {  // FUN_004c3ec0(1) from a joystick handler (Submarine::joyTick): text 167 for 5000 ms
    sub_.joyApOff = false;
    autopilotOff(1);
  }
  if (sub_.silentRefused) {  // FUN_004bdca0: "Dein SARAC ist" / "auf Schleichfahrt" (3000 ms)
    sub_.silentRefused = false;
    message_ = catalog_.text(118) + "\n" + catalog_.text(125);
    nextMessageMs_ = 3000;
  }
  if (sub_.blocked) animalCollision();
  else hitAnimal_ = -1;
  if (dormantMs_ >= 0 && dormantState_ == 1 && sub_.dormantGround) dormantState_ = 2;
  dockTick();
  if (terrain_) {  // FUN_004bc140: never above the water surface (sea + 0x733C)
    const float surface = seaLevel() + 29500.0f;
    if (sub_.pos.y > surface) { sub_.pos.y = surface; sub_.vertSpeed = 0; }
  }
  for (depthTick_ += dt; depthTick_ >= 0.02f; depthTick_ -= 0.02f) {  // FUN_004bf650 (player update, 20 ms)
    if (!ship_ || destroyed() || netDepth_) continue;  // online: the server's hit (applyRemoteHit)
    const int r = depthDamageRate(depth(), 20, artFlags_.deepHull);
    if (r <= 0) continue;
    depthAcc_ += r;
    if (depthAcc_ > 6000) {
      depthAcc_ -= 6000;
      damageShip(6, 0);  // vtable +0x48 (type 6) - zone 0
      if (mixer_) mixer_->play(Sfx::TooDeep, 0.8f);  // FUN_00459790(10) = TOODEEP; no text in the original
    }
  }
  updateAutopilot();
  updateTorpedoes(dt);
  updateBeam();  // FUN_005327d0 -> FUN_00536850 once per frame (view modes 2 / 4)
  updateWarning();  // FUN_0043ea00 -> FUN_0043e940 (the on-screen display is drawn every frame)
  for (const Submarine::Hit& h : sub_.takeHits()) {
    // FUN_004b66a0 0x4b78..: towing with the SARAC hooked (+0x394 / +0x398) - the points 0 / 4 (mode 2) and 1 / 5
    // (mode 1), the lower ones, hit the towed SARAC instead (its vtable +0x48 with the own station, type 10)
    const int towed = towRedirect(h.point);
    if (towed >= 0) hitRemote(size_t(towed), h.amount, 10, 0, h.part);
    else ownHit(h.amount, h.part, h.ground, 0);
  }
  processRams();  // contacts with foreign SARACs: relative speed, both sides, docking (FUN_004b66a0 0x4b7552..)
  if (capsuleTimer_ >= 0) capsuleTimer_ += dt;
  if (dormantMs_ >= 0 && dormantMs_ < 10000) {
    // FUN_004b66a0 (asm 0x4b69b7..): state 1 (FUN_004c07a0): autopilot off without message, engines off
    // (FUN_004be4e0(0)), sink with half range at unit rate (+0x2E8 = 1, +0x2C8 = 20) and "Schalte auf Ruhemodus" (232,
    // without seconds outside AOL: +0x29C stays 20) until the terrain lifts the SARAC (vtable +0x38) -> state 2:
    // engines stopped (FUN_004bc9f0), +0x29C += 20 per tick, 232 + seconds; at 10000 state 3 (position kept)
    dormantMsgMs_ -= dt * 1000.0f;
    if (dormantState_ == 1) {  // sinking per tick in Submarine::tick (dormantState 1), ground -> state 2 above
      if (autopilot_) autopilotOff(0);
      for (int a = 0; a < int(SubAction::Count); ++a) sub_.setAction(SubAction(a), false);
      allStop();  // asm 0x4b69e8: DAT_00643be4 = 0, FUN_004be4e0(0), DAT_00643be4 = 1 (lights 3, silent running off)
      if (dormantMsgMs_ <= 0) { message_ = catalog_.text(232); nextMessageMs_ = 1000; nextMessageSilent_ = true; dormantMsgMs_ = 1000; }
    } else {
      dormantMs_ += dt * 1000.0f;
      for (int a = 0; a < int(SubAction::Count); ++a) sub_.setAction(SubAction(a), false);
      sub_.halt();  // FUN_004bc9f0
      if (dormantMs_ < 10000 && dormantMsgMs_ <= 0) {
        message_ = catalog_.text(232) + " " + std::to_string(std::max(0, (10000 - int(dormantMs_)) / 1000));
        nextMessageMs_ = 1000;
        nextMessageSilent_ = true;  // FUN_0043a880(1, 1000, 232, "%d", 0, 0, 0, 1, 1)
        dormantMsgMs_ = 1000;
      }
    }
  }
  else if (destroyed()) startCapsule(false);  // destroyed by an explosion, an animal or a laser
  if (!background_) updateSound(dt, sub_.groundContact);  // FUN_00459830 runs in the sea frame only
  updateOrbit(dt);
  if (terrain_) {  // visible cells = the drawn terrain square around the camera (A158)
    // FUN_00548ce0: a cell entering the visible list creates its objects (crawlers start their path, +0x14C = clock);
    // FUN_00544ca0 -> FUN_00549060: a cell leaving it drops its change records (DAT_00644088) -> harvested goods are
    // there again when it is visited next time
    const int ccx = int(worldToCellX(cam_.pos.x)), ccz = int(worldToCellZ(cam_.pos.z)), R = viewRadius_;
    auto visible = [&](long long cell) {
      const int cx = int(cell % terrain_->width), cz = int(cell / terrain_->width);
      return std::abs(cx - ccx) <= R && std::abs(cz - ccz) <= R;
    };
    for (auto it = collected_.begin(); it != collected_.end();) {
      if (*it >= 0 && !visible(*it / (256 * 64))) it = collected_.erase(it);  // (< 0: carcasses / beacons)
      else ++it;
    }
    // landed carcass pieces are cell objects with a change record (FUN_0054d470): dropped with the cell (FUN_00549060);
    // beacons / devices stay (own addition A138: the server kept them)
    const size_t nCarc = carcasses_.size();
    carcasses_.erase(std::remove_if(carcasses_.begin(), carcasses_.end(),
                                    [&](const Carcass& c) { return c.full && !cellVisible(c.pos); }),
                     carcasses_.end());
    if (carcasses_.size() != nCarc) syncCarcasses();
    for (auto it = cellSeen_.begin(); it != cellSeen_.end();) {
      if (!visible(it->first)) it = cellSeen_.erase(it);
      else ++it;
    }
    for (int cz = ccz - R; cz <= ccz + R; ++cz)
      for (int cx = ccx - R; cx <= ccx + R; ++cx)
        if (cx >= 0 && cz >= 0 && cx < terrain_->width && cz < terrain_->depth)
          cellSeen_.emplace((long long)cz * terrain_->width + cx, uint32_t(clockMs_));
  }
  if (background_) return;  // no sea frame: no camera
  if (view_ != View::Seraphim) {
    updateCamera();
    return;
  }
  const float speed = (keys_[Fast] ? 12000.0f : 3000.0f) * dt;
  const float turn = 1.2f * dt;
  if (keys_[Left]) cam_.yaw -= turn;
  if (keys_[Right]) cam_.yaw += turn;
  if (keys_[PitchUp]) cam_.pitch = std::min(1.2f, cam_.pitch + turn);
  if (keys_[PitchDown]) cam_.pitch = std::max(-1.2f, cam_.pitch - turn);
  const float fx = std::sin(cam_.yaw), fz = std::cos(cam_.yaw);
  if (keys_[Forward]) { cam_.pos.x += fx * speed; cam_.pos.z += fz * speed; }
  if (keys_[Back]) { cam_.pos.x -= fx * speed; cam_.pos.z -= fz * speed; }
  if (keys_[Up]) cam_.pos.y += speed;
  if (keys_[Down]) cam_.pos.y -= speed;
  cam_.pos.y = std::max(cam_.pos.y, groundHeight(cam_.pos.x, cam_.pos.z) + 150);
}

void World::drawTerrain() {
  const Terrain& t = *terrain_;
  const int ccx = int(worldToCellX(cam_.pos.x)), ccz = int(worldToCellZ(cam_.pos.z));
  const int R = viewRadius_, n = 2 * R + 2;
  std::vector<RVertex> grid(size_t(n) * n);
  for (int j = 0; j < n; ++j) {
    for (int i = 0; i < n; ++i) {
      const int cx = ccx - R + i, cz = ccz - R + j;
      const float h = float(t.heightRaw(cx, cz)) * t.heightScale;
      RVertex& v = grid[size_t(j) * n + i];
      v.p = rast_.toCamera({cellToWorldX(float(cx)), h, cellToWorldZ(float(cz))});
      const float dx = float(t.heightRaw(cx + 1, cz) - t.heightRaw(cx - 1, cz)) * t.heightScale;
      const float dz = float(t.heightRaw(cx, cz - 1) - t.heightRaw(cx, cz + 1)) * t.heightScale;
      const float nx = -dx, ny = 2.0f * t.cellSize, nz = -dz;
      const float len = std::sqrt(nx * nx + ny * ny + nz * nz);
      // textured ground (FUN_00546c30 case 2 with DAT_0060f28e: FUN_00546a40, texture coordinates only) is not lit
      (void)nx; (void)ny; (void)nz; (void)len;
      v.light = 256;
    }
  }
  for (int j = 0; j + 1 < n; ++j) {
    for (int i = 0; i + 1 < n; ++i) {
      const int ti = t.texture(ccx - R + i, ccz - R + j);
      const int dist = std::max(std::abs(i - R), std::abs(j - R));  // cells from the camera
      const int lvl = dist <= 1 ? -1 : dist <= 3 ? 0 : dist <= 6 ? 1 : 2;
      const Image* tex = (ti >= 0 && size_t(ti) < textures_.size())
                             ? (lvl < 0 ? textures_[size_t(ti)].get() : texturesLow_[lvl][size_t(ti)].get()) : nullptr;
      uint16_t flat = 0x8410;
      if (!gfx_.groundTextures && tex) {  // FUN_00546c30 case 2 without DAT_0060f28e: colour of the texture (+0xCCE)
        if (size_t(ti) < groundFlat_.size()) flat = groundFlat_[size_t(ti)];
        tex = nullptr;
      }
      const float tsz = tex ? float(tex->width) : 256.0f;
      RVertex v00 = grid[size_t(j) * n + i], v10 = grid[size_t(j) * n + i + 1];
      RVertex v01 = grid[size_t(j + 1) * n + i], v11 = grid[size_t(j + 1) * n + i + 1];
      if (v00.p.z < cam_.nearZ && v10.p.z < cam_.nearZ && v01.p.z < cam_.nearZ && v11.p.z < cam_.nearZ) continue;
      v00.u = 0;   v00.v = 0;   v10.u = tsz; v10.v = 0;
      v01.u = 0;   v01.v = tsz; v11.u = tsz; v11.v = tsz;
      // FUN_00549bc0 / FUN_00546c30: a non-planar cell is quartered (corners averaged, levels 8/4/2) and every piece
      // split along the diagonal (x+1, z)-(x, z+1) (triangles A B C / B D C) - the same surface as the height query.
      // (FUN_00548760 always starts FUN_00546c30 at level 8, asm 0x548baa)
      const int cx = ccx - R + i, cz = ccz - R + j;
      struct Q { int hA, hB, hC, hD; float x, z, s; RVertex a, b, c, d; };  // x, z = top-left world corner
      const int hs = t.heightScale;
      Q q0{t.heightRaw(cx, cz) * hs, t.heightRaw(cx + 1, cz) * hs, t.heightRaw(cx, cz + 1) * hs,
           t.heightRaw(cx + 1, cz + 1) * hs, cellToWorldX(float(cx)), cellToWorldZ(float(cz)), float(t.cellSize),
           v00, v10, v01, v11};
      auto mid = [&](const RVertex& p, const RVertex& q2, float wx, int h, float wz) {
        RVertex m;
        m.p = rast_.toCamera({wx, float(h), wz});
        m.u = 0.5f * (p.u + q2.u); m.v = 0.5f * (p.v + q2.v); m.light = 0.5f * (p.light + q2.light);
        return m;
      };
      std::function<void(const Q&, int)> draw = [&](const Q& q, int level) {
        const int d = std::abs(q.hA - q.hB - q.hC + q.hD);
        if (level <= 1 || d <= t.cellSize * level / 8 / 4 || !Terrain::quartering) {
          if (debugBoxes_) {
            debugGroundOutline(q.a, q.b, q.c);
            debugGroundOutline(q.b, q.d, q.c);
          }
          if (tex) {
            rast_.triangle(q.a, q.b, q.c, tex, flat);
            rast_.triangle(q.b, q.d, q.c, tex, flat);
          } else {
            // without ground textures: colour facets (+0xCCE colour) with their normal (FUN_0044b870: n((p2 - p1) x
            // (p0 - p1)), seen from above) lit like object facets (FUN_0044b470 / FUN_0049adb0: colour * (L + 16) / 16)
            auto lit = [&](float ax, float ay, float az, float bx, float by, float bz, float cx2, float cy, float cz2) {
              int a[3] = {int(ax - bx), int(ay - by), int(az - bz)}, b[3] = {int(cx2 - bx), int(cy - by), int(cz2 - bz)}, o[3];
              fx::cross1024(b, a, o);
              if (o[1] < 0) for (int& k : o) k = -k;  // the visible (upper) side
              const int dd = o[0] * -124 + o[1] * 187 + o[2] * -124;
              return float(256 * ((dd < 0 ? 0 : std::min(15, dd >> 14)) + 16) / 16);
            };
            const float xA = q.x, zA = q.z, xB = q.x + q.s, zC = q.z - q.s;
            RVertex a2 = q.a, b2 = q.b, c2 = q.c, d2 = q.d;
            a2.light = b2.light = c2.light = lit(xA, float(q.hA), zA, xB, float(q.hB), zA, xA, float(q.hC), zC);
            rast_.triangle(a2, b2, c2, nullptr, flat);
            b2.light = d2.light = c2.light = lit(xB, float(q.hB), zA, xB, float(q.hD), zC, xA, float(q.hC), zC);
            rast_.triangle(b2, d2, c2, nullptr, flat);
          }
          return;
        }
        const float h2 = q.s * 0.5f;
        const int top = (q.hA + q.hB) / 2, left = (q.hA + q.hC) / 2, right = (q.hB + q.hD) / 2, bottom = (q.hC + q.hD) / 2,
                  centre = (q.hA + q.hB + q.hC + q.hD) / 4;
        RVertex mt = mid(q.a, q.b, q.x + h2, top, q.z), ml = mid(q.a, q.c, q.x, left, q.z - h2),
                mr = mid(q.b, q.d, q.x + q.s, right, q.z - h2), mb = mid(q.c, q.d, q.x + h2, bottom, q.z - q.s);
        RVertex mc = mid(mt, mb, q.x + h2, centre, q.z - h2);
        mc.light = 0.25f * (q.a.light + q.b.light + q.c.light + q.d.light);
        draw(Q{q.hA, top, left, centre, q.x, q.z, h2, q.a, mt, ml, mc}, level / 2);
        draw(Q{top, q.hB, centre, right, q.x + h2, q.z, h2, mt, q.b, mc, mr}, level / 2);
        draw(Q{left, centre, q.hC, bottom, q.x, q.z - h2, h2, ml, mc, q.c, mb}, level / 2);
        draw(Q{centre, right, bottom, q.hD, q.x + h2, q.z - h2, h2, mc, mr, mb, q.d}, level / 2);
      };
      draw(q0, 8);
    }
  }
}

const BiAnim* World::anim(const std::string& path) {
  if (auto it = anims_.find(path); it != anims_.end()) return it->second.get();
  auto a = loadBi(vfs_, path);
  auto& slot = anims_[path];
  if (a) slot = std::make_unique<BiAnim>(std::move(*a));
  return slot.get();
}

World::Effect* World::spawnEffect(const std::string& bi, const Vec3& pos, int frameMs, int size, bool fixedFile) {
  const std::string file = !fixedFile && !gfx_.explosions && bi == "OBJECT\\EXPL\\EXPL.BI" ? "OBJECT\\EXPL\\LOWEXPL.BI" : bi;
  const BiAnim* a = anim(file);
  if (!a) return nullptr;
  effects_.push_back({a, pos, std::max(1, frameMs), size, 0});
  Effect& e = effects_.back();
  e.light = file.find("EXPL.BI") != std::string::npos;  // EXPL / LOWEXPL / BLEXPL (FUN_0052b1f0 param_4 = 1)
  // bitmap operation (FUN_0052b1f0 param_6 at every call site): lighten for expl / blexpl, copy for lowexpl and
  // cloud, darken for blood (FUN_0052c5f0 callers 0x47ff81 / 0x5436ab)
  e.op = file.find("LOWEXPL") != std::string::npos ? 0 : e.light ? 1 : file.find("BLOOD") != std::string::npos ? 2 : 0;
  if (file.find("CLOUD") != std::string::npos || file.find("BLOOD") != std::string::npos) e.emit = Effect::Emit::None;
  if (file.find("CLOUD") != std::string::npos) {
    e.cloudClass = true;
    // FUN_0052c060: rising cloud, +0xA0 = 2500 at every caller, +0xA8 = 2500 * 20 / (frames * frame time)
    e.maxSpeed = 2500;
    e.inc = (2500 * 20) / std::max(1, int(a->frames.size()) * e.frameMs);
  }
  return &e;
}

void World::drawEffects() {
  // billboard facing the camera (FUN_004b1c50 builds the sprite polygon), size = edge length in cm; the polygon is a
  // bitmap facet (FUN_00446d70 -> FUN_00446e10) with the sprite's operation: 1 lighten (FUN_00573aa6) / 2 darken
  // (FUN_005740fa) on the raw texels without fog, 0 a keyed copy with fog, as a light facet for light sprites
  // (FUN_0052b400: colour RGB(0, 0, 255) & DAT_00620370 -> second fog step, no darkness)
  for (const Effect& e : effects_) {
    if (!e.visible) continue;
    rast_.setBlend(e.op == 1 ? Rasterizer::Blend::Lighten : e.op == 2 ? Rasterizer::Blend::Darken
                                                              : Rasterizer::Blend::Opaque);
    rast_.setLit(e.op == 0 && e.light);
    const int frame = std::min(int(e.anim->frames.size()) - 1, int(e.t * 1000.0f) / e.frameMs);
    const Image& img = e.anim->frames[size_t(frame)];
    const float h = float(e.size > 0 ? e.size : e.anim->size) * 0.5f;
    const Vec3 c = rast_.toCamera(e.pos);
    if (c.z - h < cam_.nearZ || c.z > cam_.farZ) continue;
    RVertex v[4];
    const float xs[4] = {-h, h, h, -h}, ys[4] = {h, h, -h, -h};
    const float us[4] = {0, float(img.width), float(img.width), 0}, vs[4] = {0, 0, float(img.height), float(img.height)};
    for (int k = 0; k < 4; ++k) {
      v[k].p = {c.x + xs[k], c.y + ys[k], c.z};
      v[k].u = us[k];
      v[k].v = vs[k];
      v[k].light = 256;
    }
    rast_.triangle(v[0], v[1], v[2], &img, 0);
    rast_.triangle(v[0], v[2], v[3], &img, 0);
  }
  rast_.setBlend(Rasterizer::Blend::Opaque);
  rast_.setLit(false);
}

int World::debugFlick(const std::string& file, int* frames, int* ms, int* distinct) {
  const Model* m = model(file);
  int n = 0;
  if (!m) return 0;
  for (const Model::Flick& f : m->facetFlick)
    if (!f.frames.empty()) {
      if (n++ == 0) {
        *frames = int(f.frames.size());
        *ms = f.ms;
        std::set<const Image*> s(f.frames.begin(), f.frames.end());
        *distinct = int(s.size());
      }
    }
  return n;
}

bool World::flightStep(Vec3& pos, const Vec3& target, int speed, int arrive) {
  int n[3] = {int(std::lround(target.x - pos.x)), int(std::lround(target.y - pos.y)), int(std::lround(target.z - pos.z))};
  fx::norm1024(n);
  for (int k = 0; k < 3; ++k) {
    const int t = n[k] * speed / 1000 * 20;
    const int s = (t + ((t >> 31) & 0x3FF)) >> 10;
    (k == 0 ? pos.x : k == 1 ? pos.y : pos.z) += float(s);
  }
  const Vec3 r = target - pos;
  return std::sqrt(r.x * r.x + r.y * r.y + r.z * r.z) > float(arrive);
}

std::array<int, 3> World::launchHeading() const {
  const int* fw = sub_.fwdRow();
  return {fw[0], fw[1], fw[2]};
}

World::Instance World::headingInstance(const Model* m, const Vec3& pos, const std::array<int, 3>& dir) const {
  auto cross = [](Vec3 a, Vec3 b) { return Vec3{a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; };
  auto unit = [](Vec3 v) {
    const float l = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
    return l > 0 ? v * (1.0f / l) : Vec3{1, 0, 0};
  };
  const Vec3 f = unit(Vec3{float(dir[0]), float(dir[1]), float(dir[2])});
  Vec3 up = std::abs(dir[1]) > 0x3FC ? Vec3{1, 0, 0} : Vec3{0, 1, 0};
  const Vec3 side = unit(cross(up, f));
  up = unit(cross(f, side));
  Instance in{m, pos, 1, 0, 0, 1};
  in.full = true;
  in.ax = side;
  in.ay = up;
  in.az = f;
  return in;
}

World::Instance World::subInstance() const {  // the own SARAC with its matrix (rows +0x98 / +0x8C / +0x80)
  Instance in{subModel_, sub_.pos, 1, 0, 0, 1};
  in.full = true;
  const int* sd = sub_.sideRow();
  const int* up = sub_.upRow();
  const int* fw = sub_.fwdRow();
  in.ax = Vec3{float(sd[0]), float(sd[1]), float(sd[2])} * (1.0f / 1024);
  in.ay = Vec3{float(up[0]), float(up[1]), float(up[2])} * (1.0f / 1024);
  in.az = Vec3{float(fw[0]), float(fw[1]), float(fw[2])} * (1.0f / 1024);
  return in;
}

std::vector<World::LightCone> World::makeCones(int mask, const std::string& file, Vec3 pos, Vec3 dir) {
  // Ob_Load (0x4673d0..): up (0, 0x400, 0), (0x400, 0, 0) when |dir.y| > 0x3FC; side = up x dir, up = dir x side
  // (FUN_00553370, normalised to 1024)
  auto cross = [](Vec3 a, Vec3 b) { return Vec3{a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; };
  auto unit = [](Vec3 v) {
    const float l = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
    return l > 0 ? v * (1.0f / l) : Vec3{1, 0, 0};
  };
  const Vec3 f = unit(dir);
  Vec3 up = std::fabs(dir.y) > 0x3FC ? Vec3{1, 0, 0} : Vec3{0, 1, 0};
  const Vec3 side = unit(cross(up, f));
  up = unit(cross(f, side));
  std::vector<LightCone> out;
  std::string name = file;
  for (int k = 0; k < 2; ++k) {  // FUN_00521890: outer cone, then strstr("o.ob") -> 'i' the inner one
    if (k == 1) {
      std::string low = name;
      std::transform(low.begin(), low.end(), low.begin(), [](unsigned char ch) { return char(std::tolower(ch)); });
      const size_t at = low.find("o.ob");
      if (at == std::string::npos) break;
      name[at] = 'i';
    }
    if (const Model* m = model(name)) out.push_back({m, k == 1, mask, pos, side, up, f});
  }
  return out;
}

void World::queueCones(const Instance& carrier, const std::vector<LightCone>& cones, bool own) {
  const bool outside = view_ == View::External || view_ == View::Seraphim || view_ == View::Photo;
  if (own && (!outside || sonarRelief_)) return;  // FUN_0051e340: inside views / player +0x27C
  if (!own && !moverCones_) return;  // DAT_005dadc0 = 0 (Strg Alt F2): the movers' cones are out of the scene
  const int carrierMask = carrier.lightMask;      // carrier +0x150
  const Vec3 o = rast_.toCamera(cam_.pos);         // view direction in world space = camera-space z of the axes
  const Vec3 camF{rast_.toCamera(cam_.pos + Vec3{1, 0, 0}).z - o.z, rast_.toCamera(cam_.pos + Vec3{0, 1, 0}).z - o.z,
                  rast_.toCamera(cam_.pos + Vec3{0, 0, 1}).z - o.z};
  for (const LightCone& c : cones) {
    if ((c.mask & carrierMask) == 0) continue;
    Instance in{c.model, carrier.toWorld(c.local), 1, 0, 0, 1};  // FUN_0051e420
    in.full = true;
    in.ax = carrier.toWorld(c.side) - carrier.pos;
    in.ay = carrier.toWorld(c.up) - carrier.pos;
    in.az = carrier.toWorld(c.fwd) - carrier.pos;
    // direction (+0x80) . view direction (DAT_006428f0..), both 1024 long, as integers: outer cone hidden when < 1,
    // inner one when > 0
    const int d = int(std::lround(in.az.x * 1024)) * int(std::lround(camF.x * 1024)) +
                  int(std::lround(in.az.y * 1024)) * int(std::lround(camF.y * 1024)) +
                  int(std::lround(in.az.z * 1024)) * int(std::lround(camF.z * 1024));
    if (c.inner ? d > 0 : d < 1) continue;
    coneDraws_.push_back(in);
  }
}

}  // namespace sarac
