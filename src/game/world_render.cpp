// World (game/world.h), drawing the scene, the cabin sides and the overlays.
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

// +0x44 of a facet: a nested 0x33 image hangs on it (ObBlock::parentFacet, Ob_ParseGeometry)
bool World::facetHasBlocks(const ObModel& ob, int facet) {
  for (const ObBlock& b : ob.blocks)
    if (b.parentFacet == facet) return true;
  return false;
}

// winding of a facet seen from the camera (camera space, x right, y up, z forward): the projected winding of
// FUN_004b0b20 (y down) is -det(p0, p1, p2) / (z0 z1 z2), so for the part in front of the camera back = det > 0
bool World::backFacingInCamera(const Vec3& p0, const Vec3& p1, const Vec3& p2) {
  const double det = double(p0.x) * (double(p1.y) * p2.z - double(p1.z) * p2.y) -
                     double(p0.y) * (double(p1.x) * p2.z - double(p1.z) * p2.x) +
                     double(p0.z) * (double(p1.x) * p2.y - double(p1.y) * p2.x);
  return det > 0;
}

void World::drawInstance(const Instance& in) {
  const ObModel& ob = in.model->ob;
  const Vec3 c = rast_.toCamera(in.pos);
  if (c.z + float(ob.radius) < cam_.nearZ || c.z - float(ob.radius) > cam_.farZ) return;
  if (debugBoxes_) debugObjectBoxes(in, c.z - float(ob.radius));
  // move groups (FUN_004af300 -> FUN_0049fe90): the instance's current vertex positions
  const std::vector<std::array<int, 3>>* pts = &ob.points;
  if (in.points) pts = in.points;
  else if (in.moves && ob.animated()) {
    in.moves->apply(ob, uint32_t(clockMs_), frameMs_);
    pts = &in.moves->shown;
  }
  std::vector<Vec3> world(pts->size()), cs(pts->size());
  for (size_t i = 0; i < pts->size(); ++i) {
    const float x = float((*pts)[i][0]), y = float((*pts)[i][1]), z = float((*pts)[i][2]);
    world[i] = in.full ? in.pos + in.ax * x + in.ay * y + in.az * z
                       : Vec3{in.pos.x + in.m00 * x + in.m02 * z, in.pos.y + y, in.pos.z + in.m20 * x + in.m22 * z};
    cs[i] = rast_.toCamera(world[i]);
  }
  for (size_t fi = 0; fi < ob.facets.size(); ++fi) {
    const ObFacet& f = ob.facets[fi];
    if (f.idx.size() < 3) continue;
    // FUN_004aef90: a facet without colour byte (+0x34 = 0, Ob_ReadFacet) is not drawn - only its attached blocks
    // (FUN_00446d50); 592 such facets (all tag 0x1E), e.g. the floor plate under Gabriel gor7 (A197)
    if (!f.hasColor) continue;
    if (in.facetMask && (fi >= in.facetMask->size() || !(*in.facetMask)[fi])) continue;
    bool valid = true;
    for (int k : f.idx) valid &= (k >= 0 && size_t(k) < cs.size());
    if (!valid) continue;
    if (cullBackfaces_) {
      // FUN_004b0b20 (Object.cpp): +0x30 (drawn by FUN_004aef90 / FUN_004af160) = winding of the first three projected
      // points (+0x24 x, +0x28 y, y down): (y2 - y0)(x1 - x0) - (y1 - y0)(x2 - x0) >= 0 -> front side. A point not
      // projected (+0x1C = 0, behind the camera): without attached blocks (+0x44 = 0) visible; with attached blocks
      // (A198) the facet is clipped against the near plane in camera space (Clip3d.cpp FUN_004246a0 for
      // main objects of type 4, FUN_00424c00 type 8, else FUN_00424af0; nothing left -> +0x30 = 0) and the winding of
      // the first three clipped, projected points (DAT_0060cbd0.., stride 0x58) decides - for a plane cut by the near
      // plane that is the side the camera is on: det(p0, p1, p2) <= 0 in camera space (= winding >= 0)
      const Vec3 &p0 = cs[size_t(f.idx[0])], &p1 = cs[size_t(f.idx[1])], &p2 = cs[size_t(f.idx[2])];
      if (p0.z >= cam_.nearZ && p1.z >= cam_.nearZ && p2.z >= cam_.nearZ) {
        const float x0 = p0.x / p0.z, y0 = -p0.y / p0.z, x1 = p1.x / p1.z, y1 = -p1.y / p1.z, x2 = p2.x / p2.z,
                    y2 = -p2.y / p2.z;
        if ((y2 - y0) * (x1 - x0) - (y1 - y0) * (x2 - x0) < 0) {
          ++culledFacets_;
          continue;
        }
      } else if (facetHasBlocks(ob, int(fi))) {
        bool anyFront = false;
        for (int k : f.idx) anyFront = anyFront || cs[size_t(k)].z >= cam_.nearZ;
        if (!anyFront || backFacingInCamera(p0, p1, p2)) {
          ++culledFacets_;
          continue;
        }
      }
    }
    const Vec3 a = world[size_t(f.idx[0])], b = world[size_t(f.idx[1])], d = world[size_t(f.idx[2])];
    const Vec3 u = b - a, v = d - a;
    const Vec3 nrm{u.y * v.z - u.z * v.y, u.z * v.x - u.x * v.z, u.x * v.y - u.y * v.x};
    const float len = std::sqrt(nrm.x * nrm.x + nrm.y * nrm.y + nrm.z * nrm.z);
    RVertex r0, r1, r2;
    // the option "object textures" (DAT_0060f292) only acts in FUN_00446d70: bitmap facets of objects with +0x40
    // (plainColor) and facet colour +0x20 & 0x1F == 0, not flick facets (DAT_006201d4), drawn as colour facets
    // (FUN_0044ac40) in +0x44; every other bitmap facet stays textured
    const Image* tex = in.model->facetTex[fi];
    const bool flick = !in.model->facetFlick[fi].frames.empty();
    const bool plain = tex && !flick && !gfx_.objectTextures && in.plainColor >= 0 && (f.hasColor ? f.color : 0) % 32 == 0;
    if (plain) tex = nullptr;
    if (plain) ++plainFacets_;
    else if (tex) ++texFacets_;
    if (const Model::Flick& fl = in.model->facetFlick[fi]; !fl.frames.empty()) {
      // FUN_00449560: frame = (time / duration) % count; duration < 0: time since the facet's first draw (+0x70),
      // 0: the next frame on every draw (+0x68 + 1); +0x74 = 1 forward (only the door routines FUN_005349f0 /
      // FUN_00534aa0 / FUN_00420550 change it - modelled by the gate states below)
      const size_t nf = fl.frames.size();
      if (in.flickFirst.size() < in.model->facetFlick.size()) {
        in.flickFirst.assign(in.model->facetFlick.size(), 0);
        in.flickFrame.assign(in.model->facetFlick.size(), 0);
      }
      const uint32_t now = uint32_t(clockMs_);
      if (in.flickFirst[fi] == 0) in.flickFirst[fi] = now ? now : 1;
      size_t frame;
      if (fl.ms < 0) frame = size_t((now - in.flickFirst[fi]) / uint32_t(-fl.ms) % nf);
      else if (fl.ms == 0) frame = size_t((in.flickFrame[fi] + 1) % int(nf));
      else frame = size_t(now / uint32_t(fl.ms) % nf);
      in.flickFrame[fi] = int(frame);
      tex = fl.frames[frame];
      for (const Instance::Gate& g : in.gates) {  // docking gates: closed (frame 0) unless docking (FUN_00420550)
        if (g.facet != int(fi)) continue;
        const int last = int(fl.frames.size()) - 1, step = int((clockMs_ - g.start) / 200.0);
        const int fr = g.mode == 1 ? std::min(last, step) : g.mode == 2 ? last : g.mode == 3 ? std::max(0, last - step) : 0;
        tex = fl.frames[size_t(fr)];
      }
    }
    // FUN_0044b470: the load-time facet normal (object space) turned by the object rows ((row . n) >> 10), . light
    // (-124, 187, -124) (DAT_00642830..38), negative -> 0, >> 14, at most 15
    (void)len;
    int L = 0;
    {
      const std::array<int, 3>& fn = in.model->facetNormal[fi];
      Vec3 w;
      if (in.full) w = in.ax * float(fn[0]) + in.ay * float(fn[1]) + in.az * float(fn[2]);
      else w = {in.m00 * float(fn[0]) + in.m02 * float(fn[2]), float(fn[1]), in.m20 * float(fn[0]) + in.m22 * float(fn[2])};
      const int d = int(w.x) * -124 + int(w.y) * 187 + int(w.z) * -124;
      L = d < 0 ? 0 : std::min(15, d >> 14);
    }
    if (tex) {
      // FUN_00446e10 (16-bit): texel + L * 0x841 only for bitmap facets with +0x58 != 0 (asm 0x4472ac -> 0x449005,
      // FUN_0044b470); +0x58 = 0 -> FUN_0057302f(row, 0) / FUN_00454820, no light. Every bitmap facet in the data is
      // built with +0x58 = 0 (Ob_ParseGeometry 0x25/0x26/0x30/0x31 -> FUN_0046c170(.., 0)) -> raw texel (A199)
      r0.light = r1.light = r2.light = 256;
      r0.add = 0;
    } else if (in.model->facetShadeless[fi]) {
      r0.light = r1.light = r2.light = 256;  // FUN_0044ac40: +0x18 == 2 -> facet colour (+0x20) as is
    } else {
      // FUN_0049adb0: colour * (L + 16) / 16
      r0.light = r1.light = r2.light = float(256 * (L + 16) / 16);
    }
    // bitmap operation +0x5C (forced to 3 by DAT_006201d0) and light facets (colour & DAT_00620370, FUN_0044fa30)
    // (colour facets FUN_0044ac40 have no bitmap operation; FUN_0044fa30 is called with colour 0 -> never light facets)
    const int blend = tex ? (in.allLight ? 3 : f.blend) : 0;
    rast_.setBlend(blend == 1 ? Rasterizer::Blend::Lighten : blend == 2 ? Rasterizer::Blend::Darken
                   : blend == 3 ? Rasterizer::Blend::Light : Rasterizer::Blend::Opaque);
    // (every bitmap facet in the data has a colour byte; Ob_ReadFacet leaves +0x20 unset otherwise)
    rast_.setLit(tex && f.hasColor && (f.color & in.lightMask) != 0);
    const auto& uv = in.model->facetUV[fi];
    auto setUV = [&](RVertex& r, size_t k) {
      if (tex && k < uv.size()) { r.u = uv[k][0]; r.v = uv[k][1]; }
    };
    r0.p = cs[size_t(f.idx[0])];
    setUV(r0, 0);
    for (size_t k = 1; k + 1 < f.idx.size(); ++k) {
      r1.p = cs[size_t(f.idx[k])];
      r2.p = cs[size_t(f.idx[k + 1])];
      setUV(r1, k);
      setUV(r2, k + 1);
      rast_.triangle(r0, r1, r2, tex, plain ? uint16_t(in.plainColor) : in.model->facetColor[fi]);
    }
  }
  rast_.setBlend(Rasterizer::Blend::Opaque);
  rast_.setLit(false);
}

// The 3D objects of a frame (terrain, objects, goods, animals, weapons, debris, cones, sprites). secondary: a second
// view in the same frame (the cockpit camera display FUN_0043b350 -> FUN_00544ca0(.., 1)) - no state updates
void World::drawSceneObjects(bool secondary) {
  coneDraws_.clear();
  debugLines_.clear();
  drawTerrain();
  for (const Instance& in : instances_) drawInstance(in);
  {  // harvestable goods around the sub
    std::vector<Spawn> sp;
    spawnsNear(sp, viewRadius_, gfx_.visualEffects, &cam_.pos);  // FUN_00542390: no decoration without "Visuelle Effekte"
    for (const Spawn& s : sp)
      if (!s.unseen) drawInstance(spawnInstance(s));
  }
  if (net_) {
    const Model* nm = net_->phase < 0 ? packModel_ : netModel_;
    const float ny = std::atan2(net_->dir.x, net_->dir.z) + (net_->phase < 0 ? 0.0f : kPiF);
    if (nm) {
      Instance in{nm, net_->pos, std::cos(ny), std::sin(ny), -std::sin(ny), std::cos(ny)};
      in.moves = net_->phase < 0 ? packMoves_ : netMoves_;
      drawInstance(in);
    }
  }
  std::vector<AnimalPos> shown = animalsNear(25000);  // detailed range (FUN_004810a0: < 25000)
  std::erase_if(shown, [&](const AnimalPos& ap) {
    return std::any_of(netted_.begin(), netted_.end(), [&](const NettedSchool& n) { return n.animal == ap.index; });
  });
  for (const NettedSchool& n : netted_) {  // schools in a net: drawn where the net is (their path place may be far)
    Vec3 np, nd;
    int R;
    if (!netFrame(n.station, np, nd, R)) continue;
    const Vec3 d = np - cam_.pos;
    if (d.x * d.x + d.y * d.y + d.z * d.z >= 25000.0f * 25000.0f) continue;
    AnimalPos ap{n.animal, np, std::atan2(nd.x, nd.z)};
    ap.dir = nd;
    shown.push_back(ap);
  }
  for (const AnimalPos& ap : shown) {
    const Model* am = animalModels_[size_t(animals_.animals()[size_t(ap.index)].type)];
    if (!am) continue;
    const AnimalType& aty = animals_.types()[size_t(animals_.animals()[size_t(ap.index)].type)];
    std::vector<Vec3> members;
    const NettedSchool* ns = nullptr;
    for (const NettedSchool& n : netted_)
      if (n.animal == ap.index) ns = &n;
    if (ns) {  // state 7 (FUN_00405810 / FUN_004056a0): the members in the net plane, at most its radius from the centre
      Vec3 np, nd, side, up;
      int R = 0;
      if (!netFrame(ns->station, np, nd, R)) continue;  // foreign net not seen (yet): hidden
      netAxes(nd, side, up);
      for (const auto& l : ns->local) {
        float a = l[0], b = l[1];
        const float r = std::hypot(a, b);
        if (r > float(R)) {
          const float f = r > 0 ? float(R) / r : 0.0f;
          a *= f;
          b *= f;
        }
        members.push_back(np + side * a + up * b);
      }
    } else {
      members = animalMembers(ap.index);
    }
    for (const Vec3& mp : members) {  // FUN_00406f10: every member of a school at its place
    // the frame of the display object (FUN_00402b60); FaceOrientation: FUN_004068f0 turns it once per frame to
    // object +0x74 (the school's place) - camera, horizontal; FUN_00406f10 only moves +0x74 per member (restored
    // afterwards), so all members share that frame
    const AnimalPos fr = animalFrame(ap, aty);
    Instance in{am, mp, 1, 0, 0, 1};
    in.full = true;
    in.az = fr.dir;
    in.ax = fr.side();
    in.ay = fr.up();
    if (am->ob.animated()) {
      // the 3D animal objects come from a pool made at the load (FUN_004810a0 -> vtable +0xB4), so their
      // PermanentMoves (turtle, frog: all swinging) run from the start of the game (time 0)
      auto& st = animalMoves_[ap.index];
      if (!st) {
        st = std::make_shared<MoveState>();
        st->init(am->ob, 0);
      }
      in.moves = st;
    }
    drawInstance(in);
    }
  }
  if (kingpin_.on && kingpinModel_) {  // the kingpin with its cable (MovedThing 1, translation y)
    Instance in{kingpinModel_, kingpin_.pos, 1, 0, 0, 1};
    in.full = true;
    in.ax = Vec3{float(kingpin_.side[0]), float(kingpin_.side[1]), float(kingpin_.side[2])} * (1.0f / 1024);
    in.ay = Vec3{float(kingpin_.up[0]), float(kingpin_.up[1]), float(kingpin_.up[2])} * (1.0f / 1024);
    in.az = Vec3{float(kingpin_.dir[0]), float(kingpin_.dir[1]), float(kingpin_.dir[2])} * (1.0f / 1024);
    in.moves = kingpin_.moves;
    drawInstance(in);
  }
  if (mineModel_ && !netMines_)
    for (const Mine& m : mines_) {
      Instance in{mineModel_, m.pos, 1, 0, 0, 1};
      drawInstance(in);
    }
  if (!serverMines_.empty() && !mineModel_) mineModel_ = model("object\\weapon\\mine\\mine.ob");
  if (mineModel_)
    for (const auto& [id, sm] : serverMines_) drawInstance(Instance{mineModel_, sm.pos, 1, 0, 0, 1});
  if (!secondary) updateBubbles();
  for (Bubble& b : ambient_.bubbles) {
    if (!secondary) {  // FUN_00543b40 -> FUN_004af810: +0x24 for the next FUN_00535b20 (the main view's camera)
      const Vec3 d = b.in.pos - cam_.pos;
      b.projDist = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
    }
    if (b.in.model) drawInstance(b.in);
  }
  for (const Laser& l : lasers_)
    if (laserModel_) {
      const float yaw = std::atan2(l.dir.x, l.dir.z);
      drawInstance(Instance{laserModel_, l.pos, std::cos(yaw), std::sin(yaw), -std::sin(yaw), std::cos(yaw)});
    }
  for (const Transport& t : transports_.ships)
    if (transports_.model) {
      const Instance in{transports_.model, t.pos, std::cos(t.yaw), std::sin(t.yaw), -std::sin(t.yaw), std::cos(t.yaw)};
      drawInstance(in);
      queueCones(in, transportCones_, false);
    }
  // flight objects keep the player's heading of the start (FUN_00519980 / FUN_0051a350 / FUN_0051d3d0 -> Ob_Load)
  for (const TowerFlight& f : flights_.towers)
    if (flights_.towerModel) drawInstance(headingInstance(flights_.towerModel, f.pos, f.dir));
  for (const UnitFlight& f : flights_.units)
    if (flights_.unitModel) drawInstance(headingInstance(flights_.unitModel, f.pos, f.dir));
  for (const BoxFlight& f : flights_.boxes)
    if (flights_.boxModel) drawInstance(headingInstance(flights_.boxModel, f.pos, f.dir));
  if (policeModel_) {
    for (const PoliceBoat& b : police_.boats())
      if (b.active) {
        Instance in{policeModel_, b.pos, 1, 0, 0, 1};
        in.full = true;  // rows +0x98 / +0x8C / +0x80 of the boat
        in.ax = Vec3{float(b.side[0]), float(b.side[1]), float(b.side[2])} * (1.0f / 1024);
        in.ay = Vec3{float(b.up[0]), float(b.up[1]), float(b.up[2])} * (1.0f / 1024);
        in.az = b.dir;
        in.lightMask = 0x11;  // FUN_0046cbd0 end: +0x150 = 0x11
        drawInstance(in);
        queueCones(in, policeCones_, false);
      }
  }
  drawRemoteSubs();
  drawWeaponCopies();
  for (const Torpedo& t : torpedoes_)
    if (t.model) {  // rows +0x80 / +0x8C / +0x98 (side = n(up x dir), up = n(dir x side) with up (0, 1, 0))
      Instance in{t.model, t.pos, 1, 0, 0, 1};
      in.full = true;
      in.az = t.dir;
      const float sl = std::sqrt(t.dir.z * t.dir.z + t.dir.x * t.dir.x);
      in.ax = sl > 0 ? Vec3{t.dir.z / sl, 0, -t.dir.x / sl} : Vec3{1, 0, 0};
      in.ay = Vec3{t.dir.y * in.ax.z - t.dir.z * in.ax.y, t.dir.z * in.ax.x - t.dir.x * in.ax.z,
                   t.dir.x * in.ax.y - t.dir.y * in.ax.x};
      if (t.rows) {
        in.ax = Vec3{float(t.sI[0]), float(t.sI[1]), float(t.sI[2])} * (1.0f / 1024);
        in.ay = Vec3{float(t.uI[0]), float(t.uI[1]), float(t.uI[2])} * (1.0f / 1024);
      }
      drawInstance(in);
    }
  if (inCapsule()) {  // the capsule at the place of the destruction (the wreck broke into debris, FUN_004be760)
    const float c = capsuleDir_.z, s = capsuleDir_.x;
    if (capsuleModel_ && (view_ == View::External || view_ == View::Seraphim || view_ == View::Photo))
      drawInstance(Instance{capsuleModel_, wreckPos_, c, s, -s, c});
  } else if (subModel_ && (view_ == View::External || view_ == View::Seraphim || view_ == View::Photo)) {
    Instance own = subInstance();
    own.moves = subMoves_;  // docking device parts (MovedThings 1..4)
    own.allLight = artFlags_.shield;  // FUN_004b6610: +0x414 -> DAT_006201d0
    drawInstance(own);
  }
  if (!inCapsule() && subModel_) queueCones(subInstance(), subCones_, true);  // carrier = the SARAC (its matrix)
  for (Debris& d : wrecks_.list) {  // FUN_0052ca60: lands on the ground (y = ground + 1) when it reaches it
    const Model* m = d.model >= 0 && size_t(d.model) < wrecks_.models.size() ? wrecks_.models[size_t(d.model)] : nullptr;
    if (!m) continue;
    if (!d.landed) {
      const int g = int(std::lround(groundHeight(float(d.pos[0]), float(d.pos[2]))));
      if (d.pos[1] <= g) { d.landed = true; d.pos[1] = g + 1; }
    }
    Instance in{m, {float(d.pos[0]), float(d.pos[1]), float(d.pos[2])}, 1, 0, 0, 1};
    in.full = true;
    in.ax = Vec3{float(d.side[0]), float(d.side[1]), float(d.side[2])} * (1.0f / 1024);
    in.ay = Vec3{float(d.up[0]), float(d.up[1]), float(d.up[2])} * (1.0f / 1024);
    in.az = Vec3{float(d.dir[0]), float(d.dir[1]), float(d.dir[2])} * (1.0f / 1024);
    in.points = &d.pts;
    in.facetMask = &d.mask;
    drawInstance(in);
  }
  // light cones after the solid objects, back to front (they do not write z; own z-buffer renderer instead of the
  // original's facet order **approximation** A158);
  // FUN_004af4a0 with the global DAT_00620370 = 0x1F
  std::stable_sort(coneDraws_.begin(), coneDraws_.end(), [this](const Instance& a, const Instance& b) {
    return rast_.toCamera(a.pos).z > rast_.toCamera(b.pos).z;  // far ones first (blending order, A158)
  });
  debugSkipBoxes_ = true;
  for (const Instance& c : coneDraws_) drawInstance(c);
  debugSkipBoxes_ = false;
  conesDrawn_ = int(coneDraws_.size());
  if (debugBoxes_) flushDebugLines();  // Strg F12 outlines of this pass (main view or camera display)
  debugLines_.clear();
  drawEffects();
}

void World::draw(uint16_t* fb) {
  drawScene(fb, 640, 480);
  drawOverlays(fb);
}

void World::drawScene(uint16_t* fb, int W, int H) {
  // A314: other sizes than 640x480 - full 3D window, full resolution, everything scaled by H / 480
  const bool ref = W == 640 && H == 480;
  const int screenSize = ref ? gfx_.screenSize : 5, resolution = ref ? gfx_.resolution : 1;
  scrW_ = W;
  scrH_ = H;
  rast_.resize(W, H);
  auto view = [&](int& vx, int& vy, int& vw, int& vh) {
    if (ref) viewRect(screenSize, vx, vy, vw, vh);
    else vx = 0, vy = 0, vw = W, vh = H;
  };
  frameMs_ = lastDrawMs_ < 0 ? 0 : uint32_t(std::max(0.0, clockMs_ - lastDrawMs_));  // DAT_00640e70
  texFacets_ = plainFacets_ = culledFacets_ = 0;
  lastDrawMs_ = clockMs_;
  // the original renders only the 3D window into DAT_005fe960 (size DAT_005fe920 = bpp w h, FUN_0040c520) and copies
  // it into the one memory back buffer DAT_00635134 (blitted whole to the primary, FUN_0045d120 "Can't copy
  // backbuffer"); nothing fills the rest (no DDBLT_COLORFILL): around a smaller window the old content stays
  if (screenSize < 5) borderKeep_.assign(fb, fb + 640 * 480);
  std::fill(fb, fb + size_t(W) * H, kWaterColor);
  if (!terrain_) return;
  // view darkness (0 full light .. 224 dark): view +0x20 -> FUN_0044f4d0 -> added to every fog/shade level
  // (FUN_0044fa30; 16 levels of 16, level 16 = fog colour) -> uniform darkening plus shorter visibility
  {  // + FUN_0044fa30 for the view modes 3/10/11/12: (FUN_00457950() << 4) / step, FUN_00457950 = F11 (10): |camera
     // offset DAT_00634448|, remote camera (12): 0, else DAT_005b2004 (F4: the orbit distance)
    int extra = 0;
    if (view_ == View::External) extra = orbit_.dist;
    else if (view_ == View::Seraphim)
      extra = fx::length3(int(cam_.pos.x - sub_.pos.x), int(cam_.pos.y - sub_.pos.y), int(cam_.pos.z - sub_.pos.z));
    const int step = fogStep(depth());
    cam_.fogBias = float(viewDarkness() + (extra << 4) / step) / 256.0f;
  }
  {  // FUN_0044f960 (ECX = player depth +0x214): p = depth / 6000, step = ((100 - p) * 900 + p * 400) / 100 cm per fog
     // level (FUN_0044f330(16, fog colour, 900, 2400, 400, 1100)); 16 levels -> fully fogged at 16 * step.
     // Light facets (facet colour & DAT_00620370) use the second pair 2400 / 1100: Camera::fogEndLit (A113 / A153)
    const int step = fogStep(depth());
    cam_.fogStart = 0;
    cam_.fogEnd = float(16 * step);
    cam_.farZ = cam_.fogEnd;
    cam_.fogEndLit = float(16 * fogStepLit(depth()));
  }
  {  // projection (FUN_0040cf60: focal 480 / 480 at 640x480; FUN_0049aab0: x centre = view width / 2; y centre
     // FUN_00483470(c, 1): c = 180 in the cabin F2 (FUN_00534640, cabin picture), else 200 (FUN_00456cb0 /
     // FUN_00471210); smaller view (DAT_005a5c40 = 0): (view height * c + 240) / 480 inside the view
    int vx, vy, vw, vh;
    view(vx, vy, vw, vh);
    const int c = view_ == View::Cockpit ? 180 : 200;
    cam_.focalPx = float(H);  // 480 at 640x480 (A314: the same vertical view at every height)
    cam_.centerX = float(vx + vw / 2);
    cam_.centerY = float(screenSize >= 5 ? c * H / 480 : vy + (vh * c + 240) / 480);
  }
  {
    // resolution 2 / 3 (FUN_00530370): the scene goes into a 640x240 / 320x240 buffer with half the focal length and
    // centre on the reduced axis, so the low-res pixel Y samples (like our rasterizer at the pixel centre) the full
    // position 2 Y + 1; the full render shifted by half a pixel samples exactly that in row 2 Y, which is kept and
    // doubled below (FUN_00530470)
    Camera rc = cam_;
    if (resolution == 2 || resolution == 3) rc.centerY -= 0.5f;
    if (resolution == 3) rc.centerX -= 0.5f;
    rast_.begin(rc, fb, kWaterColor);
  }
  pointLightPass(float(W), float(H), true);  // point lights DAT_006202d0 (at most 5), see pointLightPass
  if (const int mi = headlightMaskImage(); mi >= 0) {  // FUN_0044f7c0: TRN\LMASK0/1 scaled to half the view, 255 - pixel
    int vx, vy, vw, vh;
    view(vx, vy, vw, vh);
    if (!ref) {  // A314: the mask keeps the shape it has at 4:3, in the middle; its edge columns go on to the sides
      vw = std::min(W, H * 4 / 3);
      vx = (W - vw) / 2;
    }
    const int w2 = vw / 2, h2 = vh / 2;
    if (!lmask_[mi]) {  // FUN_0044f330: DAT_006202b4 / DAT_006202b8
      lmask_[mi] = std::make_unique<Image>();
      const std::string n = mi ? "TRN\\LMASK1.BLZ" : "TRN\\LMASK0.BLZ";
      if (auto d = vfs_.read(n))
        if (auto i = decodeImage(n, *d)) *lmask_[mi] = std::move(*i);
    }
    const Image& lm = *lmask_[mi];
    if (lm.bpp == 1 && lm.width > 0 && (maskW_ != w2 || maskH_ != h2 || maskImg_ != mi)) {  // FUN_0044f930: rebuild
      maskW_ = w2;
      maskH_ = h2;
      maskImg_ = mi;
      maskTable_.assign(size_t(w2) * h2, 0);
      // FUN_00576deb(w2, h2, src w, src h, src, dst, w2): Bresenham steps - column i: err = 1 - 2 w2, per further
      // column err += 2 sw, while err >= 0 { x++, err -= 2 w2 }; rows likewise after each row (starting at 0);
      // source 0 stays 0 in the cleared target (= the same value); the table is 255 - pixel (FUN_0044f7c0)
      std::vector<int> sx(size_t(std::max(0, w2)), 0);
      for (int i = 1, x = 0, err = 1 - 2 * w2; i < w2; ++i) {
        for (err += 2 * lm.width; err >= 0; err -= 2 * w2) ++x;
        sx[size_t(i)] = x;
      }
      for (int y = 0, row = 0, err = 1 - 2 * h2; y < h2; ++y) {
        for (int x = 0; x < w2; ++x)
          maskTable_[size_t(y) * w2 + x] = uint8_t(255 - lm.pixels8[size_t(row) * lm.width + size_t(sx[size_t(x)])]);
        for (err += 2 * lm.height; err >= 0; err -= 2 * h2) ++row;
      }
    }
    // FUN_0044f8e0: DAT_006202c8 = (view height / 2) * 200 / 240 - projection centre (view coordinates); the table is
    // read at y + DAT_006202c8 (20 rows lower in the cabin F2 with its centre at 180)
    maskOff_ = (vh / 2) * 200 / 240 - (int(rast_.centerY()) - vy);
    maskX0_ = vx;
    if (!maskTable_.empty()) rast_.setScreenMask(&maskTable_, maskW_, maskH_, vx, vy - maskOff_);
  }
  drawSceneObjects(false);
  {  // FUN_0043f510 end: target bracket around the candidate (Socrates "Info", beam off) or the locked target, in the
     // target's colour (animals (255,255,0)); corner legs x-10..x-4 / x+4..x+10 at y+-10 and y-10..y-4 / y+4..y+10 at
     // x+-10 (asm 0x440456..)
    const int t = targetLocked_ >= 0 ? targetLocked_ : (cockpitMode_ == 4 && !beam_.on ? targetCand_ : -1);
    Vec3 tp;
    int sx = 0, sy = 0;
    if (t >= 0 && targetPos(t, tp) && rast_.project(tp, sx, sy)) {
      const uint16_t c = targetBracketColour(t);
      const int u = std::max(1, (H + 240) / 480);  // A314: pixel size of the bracket at other heights
      auto px = [&](int x, int y) {
        for (int dy = 0; dy < u; ++dy)
          for (int dx = 0; dx < u; ++dx)
            if (const int X = sx + (x - sx) * u + dx, Y = sy + (y - sy) * u + dy; X >= 0 && Y >= 0 && X < W && Y < H)
              fb[size_t(Y) * W + X] = c;
      };
      for (int k = 0; k < 7; ++k) {
        px(sx - 10 + k, sy - 10); px(sx + 10 - k, sy - 10); px(sx - 10 + k, sy + 10); px(sx + 10 - k, sy + 10);
        px(sx - 10, sy - 10 + k); px(sx + 10, sy - 10 + k); px(sx - 10, sy + 10 - k); px(sx + 10, sy + 10 - k);
      }
    }
  }
  if (beam_.on) {  // FUN_00537230 (from FUN_005327d0 in view modes 2/4): the tractor beam
    Vec3 bp;
    // "Ernte alles": the point of FUN_00536850 (in_ECX[9..11]); drawn only in view modes 2 / 4 (FUN_005327d0)
    const bool cabin = view_ == View::Cockpit || view_ == View::Forward;
    if (beam_.all.phase != 0) bp = beam_.all.point;
    if (cabin && (beam_.all.phase != 0 || beamPoint(bp))) {
      // square around the beam point (+0x24): corners P +- (100 S + 200 F), P +- (200 S - 100 F) with F = heading
      // without pitch (+0x3C) and S = (F.z, 0, -F.x) (+0x48), each on the ground (vtable +0x6C of DAT_00643bd0)
      const float fx = std::sin(sub_.yaw), fz = std::cos(sub_.yaw), sx0 = fz, sz0 = -fx;
      const float off[4][2] = {{100 * sx0 + 200 * fx, 100 * sz0 + 200 * fz},
                               {200 * sx0 - 100 * fx, 200 * sz0 - 100 * fz},
                               {-(100 * sx0 + 200 * fx), -(100 * sz0 + 200 * fz)},
                               {-(200 * sx0 - 100 * fx), -(200 * sz0 - 100 * fz)}};
      int px[4], py[4];
      bool all = true;  // a corner behind the camera: nothing is drawn
      for (int k = 0; k < 4 && all; ++k) {
        Vec3 c{bp.x + off[k][0], 0, bp.z + off[k][1]};
        c.y = groundHeight(c.x, c.z);
        all = rast_.project(c, px[k], py[k]);
      }
      if (all) {
        auto rgb = [](int r, int g, int b) { return uint16_t(((r & 0xf8) << 8) | ((g & 0xfc) << 3) | (b >> 3)); };
        auto line = [&](int x0, int y0, int x1, int y1, uint16_t c) {  // FUN_00465960 (clipped to the screen)
          const int dx = std::abs(x1 - x0), dy = -std::abs(y1 - y0), stx = x0 < x1 ? 1 : -1, sty = y0 < y1 ? 1 : -1;
          int err = dx + dy;
          for (int n = 0; n < 4000; ++n) {
            if (x0 >= 0 && y0 >= 0 && x0 < W && y0 < H) fb[size_t(y0) * W + size_t(x0)] = c;
            if (x0 == x1 && y0 == y1) break;
            const int e2 = 2 * err;
            if (e2 >= dy) { err += dy; x0 += stx; }
            if (e2 <= dx) { err += dx; y0 += sty; }
          }
        };
        // frame colour: (200,250,200) while the beam has a target (+0x54 catchable object, +0x58 / +0x5C refinery
        // box / torpedo place, +0x64 outpost platform), else (0,200,0); the rays are always (0,200,0)
        std::vector<Spawn> sp;
        spawnsNear(sp, 2);
        bool hit = (beam_.all.phase == 2 && beam_.all.hasCur) || selectedPlatform(nullptr, false) >= 0 || selectedPlatform(nullptr, true) >= 0 ||
                   selectedOutpostPlatform(nullptr) >= 0;
        if (beam_.all.phase == 0)
          for (const Spawn& s2 : sp) hit = hit || beamCatchable(s2);
        const uint16_t ray = rgb(0, 200, 0), frame = hit ? rgb(200, 250, 200) : ray;
        const int ox = int(rast_.centerX()), oy = int(rast_.centerY()) + 15 * H / 480;  // FUN_00537230: centre + (0, 15)
        for (int k = 0; k < 4; ++k) line(ox, oy, px[k], py[k], ray);
        for (int k = 0; k < 4; ++k) line(px[k], py[k], px[(k + 1) % 4], py[(k + 1) % 4], frame);
      }
    }
  }
  if (resolution == 2 || resolution == 3) {
    // FUN_00530470 -> FUN_0056d140 (2: every row twice) / FUN_0056d09d (3: every pixel 2x2), no interpolation: the
    // top-left pixel of every 1x2 / 2x2 block of the half-pixel shifted render (see rast_.begin above) is the low-res
    // pixel
    const int sx = resolution == 3 ? 2 : 1;
    for (int y = 0; y + 1 < 480; y += 2) {
      uint16_t* r0 = fb + size_t(y) * 640;
      uint16_t* r1 = r0 + 640;
      for (int x = 0; x < 640; x += sx) {
        const uint16_t c = r0[x];
        r1[x] = c;
        if (sx == 2) r0[x + 1] = r1[x + 1] = c;
      }
    }
  }
  drawParticles(fb);
  if (screenSize < 5 && borderKeep_.size() == size_t(640 * 480)) {  // smaller 3D window (FUN_00471320): the
    int vx, vy, vw, vh;                                             // border keeps the old frame-buffer content
    view(vx, vy, vw, vh);
    for (int y = 0; y < 480; ++y)
      for (int x = 0; x < 640; ++x)
        if (x < vx || x >= vx + vw || y < vy || y >= vy + vh) fb[size_t(y) * 640 + x] = borderKeep_[size_t(y) * 640 + x];
  }
  if (!ref) drawCabinSides(fb, W, H);
}

// **own addition** A318: on a screen wider than 4:3 the cabin picture (drawn by drawOverlays in the 4:3 middle) goes
// on to the screen's edges: every row continues the outermost cabin columns outwards (smoothed over neighbouring rows,
// darkening towards the edge); where the edge is a window (black) the scene stays
void World::drawCabinSides(uint16_t* fb, int W, int H) const {
  if (view_ != View::Cockpit || !cockpit_ || !cabinSides_) return;
  const Image& c = *cockpit_;
  const int uw = H * 4 / 3, ux = (W - uw) / 2;
  if (ux <= 0 || c.width < 640 || c.height < 480) return;
  constexpr int kCols = 4, kRows = 5;  // the edge strip, the smoothing (rows of 480 each way)
  for (int side = 0; side < 2; ++side) {
    // per cabin row: the strip's mean colour, or none where a pixel of it is a window
    int col[480][3];
    bool solid[480];
    for (int cy = 0; cy < 480; ++cy) {
      int r = 0, g = 0, b = 0;
      solid[cy] = true;
      for (int k = 0; k < kCols; ++k) {
        const uint16_t v = c.pixels16[size_t(cy) * c.width + (side ? 639 - k : k)];
        if (!v) solid[cy] = false;
        r += (v >> 11) << 3, g += ((v >> 5) & 63) << 2, b += (v & 31) << 3;
      }
      col[cy][0] = r / kCols, col[cy][1] = g / kCols, col[cy][2] = b / kCols;
    }
    const int x0 = side ? ux + uw : 0, x1 = side ? W : ux;
    for (int y = 0; y < H; ++y) {
      const int cy = std::min(479, int(int64_t(y) * 480 / H));
      if (!solid[cy]) continue;
      int m[3] = {0, 0, 0}, n = 0;
      for (int d = -kRows; d <= kRows; ++d)
        if (const int ry = cy + d; ry >= 0 && ry < 480 && solid[ry]) {
          for (int k = 0; k < 3; ++k) m[k] += col[ry][k];
          ++n;
        }
      for (int x = x0; x < x1; ++x) {
        const int d = side ? x - x0 : x1 - 1 - x;      // distance from the picture
        const int f = 256 - 160 * d / std::max(1, ux);  // 256 at the picture, 96 at the screen's edge
        const int r = m[0] * f / (n * 256), g = m[1] * f / (n * 256), b = m[2] * f / (n * 256);
        fb[size_t(y) * W + x] = uint16_t((r >> 3) << 11 | (g >> 2) << 5 | (b >> 3));
      }
    }
  }
}

void World::drawOverlays(uint16_t* fb) {
  if (!terrain_) return;
  if (view_ == View::Cockpit && cockpit_) {  // overlay, pure black = window
    const Image& c = *cockpit_;
    for (int y = 0; y < std::min(480, c.height); ++y)
      for (int x = 0; x < std::min(640, c.width); ++x)
        if (const uint16_t v = c.pixels16[size_t(y) * c.width + x]) fb[y * 640 + x] = v;
    if (const Image* b = modeButtons_[std::min(cockpitMode_, 5) - 1].get())  // apparatus 1 (mode 6 shows image 5)
      for (int y = 0; y < b->height && 320 + y < 480; ++y)
        for (int x = 0; x < b->width && 10 + x < 640; ++x)
          if (const uint16_t v = b->pixels16[size_t(y) * b->width + x]) fb[(320 + y) * 640 + 10 + x] = v;
    if (const Image* lamp = proxi_[warningLampOn() ? 1 : 0].get())  // apparatus 2 at (559,439)
      for (int y = 0; y < lamp->height && 439 + y < 480; ++y)
        for (int x = 0; x < lamp->width && 559 + x < 640; ++x)
          if (const uint16_t v = lamp->pixels16[size_t(y) * lamp->width + x]) fb[(439 + y) * 640 + 559 + x] = v;
    if (cockpitMode_ == 1) drawStatusDisplay(fb);
    else if (cockpitMode_ == 2) drawMapDisplay(fb);  // 3 Funk: not implemented; 4/5 are text (drawn by the platform)
    // FUN_00532890: docking device out (+0x28C, +0x290 != 2) -> docking camera; winch mode -> FUN_005385e0 + winch
    // camera; else the sonar (FUN_0043ba80)
    if (dockDevice_) drawCameraDisplay(fb, false);
    else if (winch_.on) { winchFrame(); drawCameraDisplay(fb, true); }
    else drawSonar(fb);
  } else if (sonar_.mini) {  // FUN_00531580: DAT_00643d00 +0x3C whenever no cockpit is visible (F3 is blocked in the capsule)
    drawMiniSonar(fb);
  }
}

}  // namespace sarac
