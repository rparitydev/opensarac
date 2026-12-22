#include "game/world.h"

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
namespace {
void netAxes(const Vec3& dir, Vec3& side, Vec3& up) {  // the net's rows: side = (0,1,0) x dir, up = dir x side
  const float l = std::sqrt(dir.x * dir.x + dir.z * dir.z);
  side = l > 1e-4f ? Vec3{dir.z / l, 0, -dir.x / l} : Vec3{1, 0, 0};
  up = {dir.y * side.z - dir.z * side.y, dir.z * side.x - dir.x * side.z, dir.x * side.y - dir.y * side.x};
}
// fog colour FUN_0045c450(0, 0x29, 0x37) passed to FUN_0044f330 (FUN_00474b00): RGB (0, 41, 55)
constexpr uint16_t kWaterColor = (0 >> 3) << 11 | (41 >> 2) << 5 | (55 >> 3);

// Texture coordinates per facet vertex, reimplementing Load.cpp FUN_0046bae0 (see ob_objects.md).
std::vector<std::array<float, 2>> computeUV(const ObModel& ob, const ObFacet& f, int W, int H,
                                            const std::array<float, 6>& box) {
  const size_t n = f.idx.size();
  std::vector<std::array<float, 2>> uv(n, {0, 0});
  auto P = [&](size_t j) { const auto& p = ob.points[size_t(f.idx[j])]; return Vec3{float(p[0]), float(p[1]), float(p[2])}; };
  if (f.map == ObFacet::Fit4 && n == 4) {
    uv = {{{0, 0}}, {{float(W), 0}}, {{float(W), float(H)}}, {{0, float(H)}}};
    return uv;
  }
  if (!f.uv.empty()) {  // tag 0x46: entry vi refers to file-order vertex -> idx position n-1-vi
    for (const auto& e : f.uv) {
      const size_t j = n - 1 - size_t(e[0]);
      if (j < n) uv[j] = {float(std::clamp(e[1], 0, W - 1)), float(std::clamp(e[2], 0, H - 1))};
    }
    return uv;
  }
  if (f.map == ObFacet::Box) {
    // FUN_00466790: type from "Mapping y/x/z" (0/1/2) or "y-/x-/z-" (3/4/5) (parser FUN_004677b0); jump table
    // 0x466e2c: 0/3 (x,z), 1/4 (z,y), 2/5 (x,y), each u = W*(a - min)/(max - min), v = H*(b - min)/(max - min)
    // over the (texture, group, type) box; u mirrored (W - u) for types 3, 4 and 2 (not 5); then v = H - v and both
    // clamped to [1/16, size - 1/16] (16.16 fixed point)
    const int t = f.mapType % 3;
    const bool mirror = f.mapType == 3 || f.mapType == 4 || f.mapType == 2;
    for (size_t j = 0; j < n; ++j) {
      const Vec3 p = P(j);
      float a, b, a0, a1, b0, b1;
      if (t == 2) { a = p.x; b = p.y; a0 = box[0]; a1 = box[3]; b0 = box[1]; b1 = box[4]; }
      else if (t == 1) { a = p.z; b = p.y; a0 = box[2]; a1 = box[5]; b0 = box[1]; b1 = box[4]; }
      else { a = p.x; b = p.z; a0 = box[0]; a1 = box[3]; b0 = box[2]; b1 = box[5]; }
      float u = (a - a0) / std::max(1.0f, a1 - a0) * W;
      if (mirror) u = W - u;
      const float v = H - (b - b0) / std::max(1.0f, b1 - b0) * H;
      uv[j] = {std::clamp(u, 1.0f / 16, W - 1.0f / 16), std::clamp(v, 1.0f / 16, H - 1.0f / 16)};
    }
    return uv;
  }
  // Planar: basis from edge idx1->idx0 and the orthogonalised edge idx1->idx2, 4 world units per texel.
  const Vec3 p0 = P(0), p1 = P(1), p2 = P(2);
  Vec3 d1 = p0 - p1, d2 = p2 - p1;
  const float dd = d1.x * d1.x + d1.y * d1.y + d1.z * d1.z;
  if (dd <= 0) return uv;
  const float k = (d1.x * d2.x + d1.y * d2.y + d1.z * d2.z) / dd;
  d2 = d2 - d1 * k;
  const float l1 = std::sqrt(dd), l2 = std::sqrt(std::max(1e-6f, d2.x * d2.x + d2.y * d2.y + d2.z * d2.z));
  std::vector<std::array<float, 2>> a(n);  // in file order (reverse of idx)
  for (size_t kk = 0; kk < n; ++kk) {
    const Vec3 p = P(n - 1 - kk);
    a[kk] = {(p.x * d1.x + p.y * d1.y + p.z * d1.z) / l1 / 4, (p.x * d2.x + p.y * d2.y + p.z * d2.z) / l2 / 4};
  }
  for (size_t kk = 1; kk < n; ++kk) { a[kk][0] -= a[0][0]; a[kk][1] -= a[0][1]; }
  a[0] = {0, 0};
  const float ra = a[1][0], rb = a[1][1], rl = std::sqrt(ra * ra + rb * rb);
  if (rl > 0) {
    for (size_t kk = 1; kk < n; ++kk) {
      const float u = a[kk][0], v = a[kk][1];
      a[kk] = {(v * rb + u * ra) / rl, (v * ra - u * rb) / rl};
    }
  }
  float minU = 0, maxU = 0, maxV = 0;
  for (const auto& e : a) { minU = std::min(minU, e[0]); }
  for (auto& e : a) e[0] -= minU;
  for (const auto& e : a) { maxU = std::max(maxU, e[0]); maxV = std::max(maxV, e[1]); }
  if (f.map == ObFacet::Stretch) {
    for (auto& e : a) { e[0] = maxU > 0 ? e[0] * W / maxU : 0; e[1] = maxV > 0 ? e[1] * H / maxV : 0; }
  } else if (maxU > W - 1 || maxV > H - 1) {
    const float s2 = std::min((W - 1) / std::max(1.0f, maxU), (H - 1) / std::max(1.0f, maxV));
    for (auto& e : a) { e[0] *= s2; e[1] *= s2; }
  }
  for (size_t j = 0; j < n; ++j) {
    const auto& e = a[n - 1 - j];
    uv[j] = {std::clamp(e[0], 0.0f, float(W - 1)), std::clamp(H - e[1], 0.0f, float(H - 1))};
  }
  return uv;
}

// FUN_00493b50 (Mngr_obj.cpp, 16-bit, DAT_005c4620 == 2): textures whose name starts with TRN\HICOLOR get every
// pixel, and OBJECT* textures their non-zero pixels, brightened by 0x3C per 8-bit channel (FUN_0045c4b0/c0/d0 ->
// +0x3C, max 0xFF -> FUN_0045c450); not for names containing EXPL, CLOUD, BLOOD, BUBBLES, \LIGHTS\ or ICO (A200)
void brightenOnLoad(Image& img, const std::string& name) {
  if (img.bpp != 2) return;
  std::string up = name;
  for (char& ch : up) ch = char(std::toupper(static_cast<unsigned char>(ch)));
  const bool ground = up.rfind("TRN\\HICOLOR", 0) == 0;
  bool object = up.rfind("OBJECT", 0) == 0;
  for (const char* ex : {"EXPL", "CLOUD", "BLOOD", "BUBBLES", "\\LIGHTS\\", "ICO"})
    if (up.find(ex) != std::string::npos) object = false;
  if (!ground && !object) return;
  for (uint16_t& v : img.pixels16) {
    if (!ground && v == 0) continue;
    const int r = std::min(0xFF, int((v >> 8) & 0xF8) + 0x3C), g = std::min(0xFF, int((v >> 3) & 0xFC) + 0x3C),
              b = std::min(0xFF, int((v & 31) << 3) + 0x3C);
    v = uint16_t((r & 0xF8) << 8 | (g & 0xFC) << 3 | b >> 3);
  }
}

std::unique_ptr<Image> halve(const Image& src) {  // 2x2 box filter, RGB565
  auto dst = std::make_unique<Image>();
  dst->width = std::max(1, src.width / 2);
  dst->height = std::max(1, src.height / 2);
  dst->pixels16.resize(size_t(dst->width) * dst->height);
  for (int y = 0; y < dst->height; ++y)
    for (int x = 0; x < dst->width; ++x) {
      int r = 0, g = 0, b = 0;
      for (int k = 0; k < 4; ++k) {
        const uint16_t v = src.pixels16[size_t(2 * y + k / 2) * src.width + 2 * x + k % 2];
        r += v >> 11; g += (v >> 5) & 63; b += v & 31;
      }
      dst->pixels16[size_t(y) * dst->width + x] = uint16_t((r / 4) << 11 | (g / 4) << 5 | (b / 4));
    }
  return dst;
}

std::string dirOf(const std::string& path) {
  const auto p = path.rfind('\\');
  return p == std::string::npos ? std::string() : path.substr(0, p + 1);
}
}  // namespace

World::World(const Vfs& vfs) : vfs_(vfs), rast_(640, 480) {
  std::string err;
  auto t = loadTerrain(vfs, &err);
  if (!t) {
    error_ = err;
    return;
  }
  terrain_ = std::make_unique<Terrain>(std::move(*t));
  for (const std::string& name : terrain_->textureNames) {
    std::unique_ptr<Image> img;
    if (auto d = vfs.read(name + ".CLZ"))
      if (auto i = decodeImage(name + ".CLZ", *d)) {
        img = std::make_unique<Image>(std::move(*i));
        brightenOnLoad(*img, name);
      }
    for (int lvl = 0; lvl < 3; ++lvl) {
      const Image* prev = lvl == 0 ? img.get() : texturesLow_[lvl - 1].back().get();
      texturesLow_[lvl].push_back(prev && prev->bpp == 2 ? halve(*prev) : nullptr);
    }
    textures_.push_back(std::move(img));
  }
  // FUN_00543f70: ground colour per texture (+0xCCE, colour facets without ground textures) from TRN\SARAC.CLR (or
  // .CL$): one line "R, G, B" per texture (strtok " ,()\r\n\t" + atoi), FUN_0045c450: (R & 0xF8) << 8 | (G & 0xFC) << 3
  // | B >> 3
  groundFlat_.assign(textures_.size(), 0);
  if (auto lines = loadTextLines(vfs, "TRN\\SARAC.CLR")) {
    size_t k = 0;
    for (const std::string& ln : *lines) {
      if (k >= groundFlat_.size()) break;
      std::string buf = ln;  // FUN_00488320(1): ';' starts a comment, empty or blank lines are skipped
      if (size_t c = buf.find(';'); c != std::string::npos) buf.resize(c);
      if (buf.find_first_not_of(' ') == std::string::npos) continue;
      int v[3] = {0, 0, 0}, n = 0;
      for (char* tok = std::strtok(buf.data(), " ,()\r\n\t"); tok && n < 3; tok = std::strtok(nullptr, " ,()\r\n\t"))
        v[n++] = std::atoi(tok);
      groundFlat_[k++] = uint16_t((v[0] & 0xF8) << 8 | (v[1] & 0xFC) << 3 | (v[2] & 0xFF) >> 3);
    }
  }
  cities_ = loadAllCities(vfs);
  for (size_t ci = 0; ci < cities_.size(); ++ci) {
    const City& c = cities_[ci];
    const float cornerX = cellToWorldX(float(c.cellX)), cornerZ = cellToWorldZ(float(c.cellZ));
    for (const CityObject& o : c.objects) {
      const Model* m = model(o.file);
      if (!m) continue;
      Instance in{m, {}, 1, 0, 0, 1};
      in.pos.x = cornerX + float(o.ox);
      in.pos.z = cornerZ + float(o.oz);
      in.pos.y = groundHeight(in.pos.x, in.pos.z) - float(m->ob.minY);
      // FUN_00421220 -> Ob_Load: forward +0x80 = (dx, 0, dz), side +0x98 = up x forward = (dz, 0, -dx) (confirmed, A11)
      const float dx = o.dirX / 1024.0f, dz = o.dirZ / 1024.0f;
      in.m00 = dz; in.m02 = dx; in.m20 = -dx; in.m22 = dz;
      in.city = int(ci);
      in.building = true;  // FUN_00421220: +0x10 = 1
      in.id = uint8_t(o.flag);
      if (o.hasDock) {
        in.hasDock = true;
        for (const auto& g : o.docks) {
          const float lx = float(g[0]), lz = float(g[2]);
          in.docks.push_back({in.pos.x + in.m00 * lx + in.m02 * lz, in.pos.y + float(g[1]), in.pos.z + in.m20 * lx + in.m22 * lz});
        }
        in.dock = in.docks.front();
        // gate facets: centre = mean of the facet points, normal = (p0 - p1) x (p2 - p1) of the first three points in
        // file order (FUN_00420630 -> FUN_00553370, normalised FUN_00553290(10)); points outwards at all 21 gates
        for (size_t k = 0; k < in.docks.size() && k < m->ob.storedFacets.size(); ++k) {
          Instance::Gate gt;
          gt.facet = m->ob.storedFacets[k];
          const ObFacet& f = m->ob.facets[size_t(gt.facet)];
          std::vector<Vec3> pw;
          for (int vi : f.idx) {
            if (vi < 0 || size_t(vi) >= m->ob.points.size()) continue;
            const float x = float(m->ob.points[size_t(vi)][0]), y = float(m->ob.points[size_t(vi)][1]),
                        z = float(m->ob.points[size_t(vi)][2]);
            pw.push_back({in.pos.x + in.m00 * x + in.m02 * z, in.pos.y + y, in.pos.z + in.m20 * x + in.m22 * z});
          }
          if (pw.size() < 3) continue;
          for (const Vec3& q : pw) gt.centre = gt.centre + q * (1.0f / float(pw.size()));
          const size_t n = pw.size();  // file order = reversed idx
          const Vec3 p0 = pw[n - 1], p1 = pw[n - 2], p2 = pw[n - 3];
          const Vec3 a = p0 - p1, b = p2 - p1;
          Vec3 nr{a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
          const float nl = std::sqrt(nr.x * nr.x + nr.y * nr.y + nr.z * nr.z);
          if (nl <= 0) continue;
          nr = nr * (1.0f / nl);
          const Vec3 out = gt.centre - in.pos;
          ++gateCount_;
          if (nr.x * out.x + nr.z * out.z < 0) ++gateFlips_;  // check only: would point into the building
          gt.normal = nr;
          in.gates.push_back(gt);
        }
      }
      for (const auto& g : o.teleports) {  // landing pads, rotated like the docking gates
        const float lx = float(g[0]), lz = float(g[2]);
        teleportPads_.push_back({in.pos.x + in.m00 * lx + in.m02 * lz, in.pos.y + float(g[1]), in.pos.z + in.m20 * lx + in.m22 * lz});
      }
      instances_.push_back(in);
    }
  }
  // outposts (FUN_0051cea0 -> FUN_0051c810: platforms (empty / with control box), energy guns, building)
  if (loadOutposts(vfs, outposts_)) {
    // Created with y = 0 (FUN_00466fa0 / FUN_0046abb0) and inserted by Terrain vtable +0x70 (FUN_0054c8c0): types 3/4
    // get y = ground at the origin - lowest part y (FUN_004b0510 / FUN_004b04e0); with the flag (platforms and the
    // building, not the guns) they are also aligned to the ground normal N (FUN_0054a040, 1024-normalised):
    // up +0x8C = N, dir +0x80 = side x N, side +0x98 = N x dir (FUN_00553370). Built here frame-independently
    // (our world z is mirrored): side = old side projected onto the plane of N, dir = the perpendicular on the
    // side of the old dir - the same vectors as the original's right-handed cross products.
    auto put = [&](const std::string& file, const OutpostPart& p, bool align) {
      const Model* m = model(file);
      if (!m) return;
      Instance in{m, {float(p.x), 0, float(p.z)}, 1, 0, 0, 1};
      in.pos.y = groundHeight(in.pos.x, in.pos.z) - float(m->ob.minY);
      const float fx = p.dirX / 1024.0f, fz = p.dirZ / 1024.0f;
      in.m00 = fz; in.m02 = fx; in.m20 = -fx; in.m22 = fz;
      if (align) alignToGround(in);
      instances_.push_back(in);
    };
    for (const Outpost& o : outposts_) {
      std::vector<int> idx;
      for (const OutpostPart& p : o.platforms) { idx.push_back(int(instances_.size())); put(p.box ? p.modelBox : p.model, p, true); }
      outpostPlatformInst_.push_back(idx);
      std::vector<int> gidx;
      for (const OutpostPart& g : o.guns) { gidx.push_back(int(instances_.size())); put(g.model, g, false); }  // FUN_0051c810
      outpostGunInst_.push_back(gidx);
      outpostBuildingInst_.push_back(int(instances_.size()));
      put(o.building.model, o.building, true);
      // FUN_0051b130: docking points +0x44 = object position + the local points turned by the building direction
      // only (+0x40, FUN_0051aec0: (x*dz + z*dx, y, z*dz - x*dx) >> 10); gate k = k-th stored facet (+0x3C count,
      // FUN_004258b0), normal from its first three world points like the cities (FUN_0051b730 / FUN_0051b210)
      if (instances_.size() > size_t(outpostBuildingInst_.back())) {
        Instance& in = instances_[size_t(outpostBuildingInst_.back())];
        in.outpost = int(outpostBuildingInst_.size()) - 1;
        in.building = true;  // FUN_0051b0b0: +0x10 = 1
        const float fx = o.building.dirX / 1024.0f, fz = o.building.dirZ / 1024.0f;
        for (const auto& d : o.docking) {
          const float lx = float(d[0]), lz = float(d[2]);
          in.docks.push_back({in.pos.x + fz * lx + fx * lz, in.pos.y + float(d[1]), in.pos.z - fx * lx + fz * lz});
        }
        in.hasDock = !in.docks.empty();
        if (in.hasDock) in.dock = in.docks.front();
        const Model* m = in.model;
        for (size_t k = 0; k < in.docks.size() && k < m->ob.storedFacets.size(); ++k) {
          Instance::Gate gt;
          gt.facet = m->ob.storedFacets[k];
          const ObFacet& f = m->ob.facets[size_t(gt.facet)];
          std::vector<Vec3> pw;
          for (int vi : f.idx)
            if (vi >= 0 && size_t(vi) < m->ob.points.size())
              pw.push_back(in.toWorld({float(m->ob.points[size_t(vi)][0]), float(m->ob.points[size_t(vi)][1]),
                                       float(m->ob.points[size_t(vi)][2])}));
          if (pw.size() < 3) break;
          for (const Vec3& q : pw) gt.centre = gt.centre + q * (1.0f / float(pw.size()));
          const size_t n = pw.size();  // file order = reversed idx
          const Vec3 a = pw[n - 1] - pw[n - 2], b = pw[n - 3] - pw[n - 2];
          Vec3 nr{a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
          const float nl = std::sqrt(nr.x * nr.x + nr.y * nr.y + nr.z * nr.z);
          if (nl <= 0) break;
          gt.normal = nr * (1.0f / nl);
          in.gates.push_back(gt);
        }
      }
    }
  }
  // refineries (MAIN_REFINERY_OBJECT FUN_00513050, box platforms FUN_00514410, torpedo platforms FUN_00514e50)
  if (loadRefineries(vfs, refineries_)) {
    auto place = [&](const std::string& file, float x, float z, int dx, int dz) {
      const Model* m = model(file);
      if (!m) return;
      Instance in{m, {x, 0, z}, 1, 0, 0, 1};
      in.pos.y = groundHeight(x, z) - float(m->ob.minY);
      const float fx = dx / 1024.0f, fz = dz / 1024.0f;  // same xz rotation as the city objects
      in.m00 = fz; in.m02 = fx; in.m20 = -fx; in.m22 = fz;
      instances_.push_back(in);
    };
    for (const Refinery& r : refineries_.refineries) {
      const size_t before = instances_.size();
      place(refineries_.mainObject, float(r.x), float(r.z), r.dirX, r.dirZ);
      refineryMainInst_.push_back(int(instances_.size()) - 1);
      if (instances_.size() > before) instances_.back().mainRefinery = true;  // MAIN_REFINERY_DYNAMIC_FACETED_OBJECT
      // FUN_00513050: reference height +0x40 = max of the ground at the origin and 4 corners (local (x, z) (-514, 517),
      // (-514, -516), (515, -516), (512, 517)) + DAT_005d98d8 (2000); docking gates = centres of the 4 hexagons (sum of
      // their 6 points / 6: x -491 / 492, y -197, z 455 / -463), rotated (>> 10 towards zero) like the model, y on top
      // of the reference height
      const Instance& mi = instances_.back();
      auto rot = [&](int lx, int lz, float& wx, float& wz) {  // same xz rotation as the model (m00 = dz, m02 = dx)
        wx = float(r.x) + float((lx * r.dirZ + lz * r.dirX) / 1024);
        wz = float(r.z) + float((lz * r.dirZ - lx * r.dirX) / 1024);
      };
      float refY = -1e30f;
      const int cx[5] = {0, -514, -514, 515, 512}, cz[5] = {0, 517, -516, -516, 517};
      for (int k = 0; k < 5; ++k) {
        float wx, wz;
        rot(cx[k], cz[k], wx, wz);
        refY = std::max(refY, groundHeight(wx, wz));
      }
      {
        RefineryLift lift;
        lift.top = int(refY);
        lift.raised = r.level() != 0;  // FUN_00516e90: FUN_00514300(FUN_00516ce0(0) != 0, ..)
        refineryLift_.push_back(lift);
      }
      refY += 2000.0f;
      std::array<Vec3, 4> g;
      const int lx[4] = {-491, -491, 492, 492}, lz[4] = {455, -463, -463, 455};
      for (int k = 0; k < 4; ++k) {
        float wx, wz;
        rot(lx[k], lz[k], wx, wz);
        g[size_t(k)] = {wx, refY - 197.0f, wz};
      }
      (void)mi;
      refineryGates_.push_back(g);
      std::vector<int> idx;
      for (const RefineryPlace& p : r.places) {  // empty slots / platforms without a tower (level 0)
        idx.push_back(int(instances_.size()));
        const size_t before = instances_.size();
        place(p.torpedo ? (p.level > 0 ? refineries_.towerObject : refineries_.platformObject) : refineries_.boxLevel0Object,
              float(p.x), float(p.z), r.dirX, r.dirZ);
        if (p.torpedo && instances_.size() > before) placePlatformLegs(instances_.back(), float(p.x), float(p.z), r.dirX, r.dirZ);
      }
      refineryPlaceInst_.push_back(idx);
    }
  }
  for (Instance& in : instances_)  // PermanentMoves of the world objects start at the load (locomotive, guns, towers)
    if (!in.moves) in.moves = newMoves(in.model);
  for (int i = 0; i < int(refineryLift_.size()); ++i) applyRefineryLift(i, false);
  cam_.fovY = 0.9f;
  cam_.farZ = 60000;
  cam_.fogStart = 6000;
  cam_.fogEnd = 55000;
  catalog_ = loadCatalog(vfs);
  prizes_ = loadPrizes(vfs);
  if (cities_.size() >= 4 && terrain_) {  // FUN_00532f40 -> FUN_00491880 (not in the combat modes)
    static const int kWorldOf[4] = {3, 0, 1, 2};  // original city 0 Passage, 1 Gabriel, 2 Janus, 3 Demeter
    std::array<std::array<int, 4>, 4> rects{};
    std::array<std::array<int, 3>, 4> home{};
    std::array<std::vector<PoliceObstacle>, 4> obstacles;
    for (int c = 0; c < 4; ++c) {
      const City& ci = cities_[size_t(kWorldOf[c])];
      const int x0 = int(std::lround(cellToWorldX(float(ci.cellX)))), z0 = int(std::lround(cellToWorldZ(float(ci.cellZ))));
      rects[size_t(c)] = {x0, z0, int(std::lround(float(ci.cellDX) * terrain_->cellSize)),
                          int(std::lround(float(ci.cellDZ) * terrain_->cellSize))};
      home[size_t(c)] = {x0, 0, z0};
      for (size_t k = 0; k < ci.objects.size(); ++k) {
        const CityObject& o = ci.objects[k];
        const int ox = x0 + o.ox, oz = z0 + o.oz;
        if (k == 0) {  // FUN_0046cbd0: +0x2D4 = first docking point (FUN_00420550: object position + rotated offset)
          const int lx = o.hasDock ? o.dock[0] : 0, ly = o.hasDock ? o.dock[1] : 0, lz = o.hasDock ? o.dock[2] : 0;
          const int hx = ox + ((lz * o.dirX + lx * o.dirZ) >> 10), hz = oz + ((lz * o.dirZ - lx * o.dirX) >> 10);
          home[size_t(c)] = {hx, int(std::lround(groundHeight(float(ox), float(oz)))) + ly, hz};
        }
        // sector shrinking: half the diagonal of the object box (FUN_0046cbd0, ftol(sqrt(dx^2 + dz^2)) / 2)
        if (const Model* m = model(o.file)) {
          const double ddx = double(m->ob.maxX - m->ob.minX), ddz = double(m->ob.maxZ - m->ob.minZ);
          obstacles[size_t(c)].push_back({ox, oz, int(std::sqrt(ddx * ddx + ddz * ddz)) / 2});
        }
      }
    }
    for (int c = 0; c < 4; ++c)  // the boat's +0x2C4 -> +0x34: the first city object, its gate list +0xD4 entry 0
      for (size_t i = 0; i < instances_.size(); ++i)
        if (instances_[i].building && instances_[i].city == int(kWorldOf[c])) {
          policeGateInst_[size_t(c)] = instances_[i].gates.empty() ? -1 : int(i);
          break;
        }
    policeModel_ = model("object\\maat\\police\\maat.ob");
    // FUN_00491880: every boat gets FUN_00521890(0x1F, "object\\lights\\mmconeo.ob", (0, -163, 500), (0, 0, 0x400))
    policeCones_ = makeCones(0x1F, "object\\lights\\mmconeo.ob", {0, -163, 500}, {0, 0, 1024});
    std::array<int, 6> box{};
    if (policeModel_) {
      const ObModel& ob = policeModel_->ob;
      box = {ob.maxX, ob.minX, ob.maxY, ob.minY, ob.maxZ, ob.minZ};
    }
    police_.build(rects, home, obstacles, box, [this](float x, float z) { return groundHeight(x, z); });
    if (policeModel_) policeRadius_ = float(policeModel_->ob.radius);
  }
  for (const CatalogItem& it : catalog_.items)
    if (it.kind != "Tool" && it.price[0] + it.price[1] + it.price[2] + it.price[3] > 0) addPlaced(it, false);
  for (const CatalogItem& it : catalog_.decor) addPlaced(it, true);
  sortPlaced();
  classes_ = loadShipClasses(vfs);
  if (animals_.load(vfs)) {  // ANIMAL_MANAGER (FUN_00532f40 -> FUN_0047ffe0)
    std::vector<std::pair<float, float>> cityPos;
    for (const City& c : cities_) cityPos.push_back({cellToWorldX(c.cellX + c.cellDX * 0.5f), cellToWorldZ(c.cellZ + 7.0f)});
    // sea level = terrain +0x5C (FUN_00539760: HeightStep << 8)
    Animals::KeepOut ko;  // FUN_0047ffe0 keep-out: city rectangles DAT_00639700, refineries, outposts
    for (const City& ci : cities_)
      ko.cityRects.push_back({cellToWorldX(float(ci.cellX)), cellToWorldZ(float(ci.cellZ)),
                              float(ci.cellDX) * terrain_->cellSize, float(ci.cellDZ) * terrain_->cellSize});
    for (const Refinery& r : refineries_.refineries) ko.refineries.push_back({float(r.x), float(r.z)});
    for (const Outpost& o : outposts_) ko.outposts.push_back({float(o.x), float(o.z)});
    animals_.distribute([this](float x, float z) { return groundHeight(x, z); },
                        float(terrain_->width) * float(terrain_->cellSize), cityPos,
                        // our square (sx, sz) = block column r = sx, row block c = 31 - sz (rows grow against z)
                        [this](int sx, int sz) { return terrain_->blockDepth(sx, 31 - sz); }, 1, ko,
                        // path time = game clock DAT_00640e5c (timeGetTime / QueryPerformanceCounter based): the
                        // system timer at the start as the common offset
                        g_worldClockStart >= 0
                            ? g_worldClockStart
                            : double(std::chrono::duration_cast<std::chrono::milliseconds>(
                                         std::chrono::steady_clock::now().time_since_epoch()).count() % 86400000));
    for (const AnimalType& a : animals_.types()) {
      const Model* am = model(a.model);
      animalModels_.push_back(am);
      float r = 100;
      if (am) {
        const ObModel& b = am->ob;
        r = std::max({float(b.maxX - b.minX), float(b.maxY - b.minY), float(b.maxZ - b.minZ)}) / 2;
      }
      animalRadius_.push_back(r);
    }
    animalSquares_.assign(32 * 32, {});
    const float half = float(terrain_->width) * float(terrain_->cellSize) / 2;
    for (int i = 0; i < int(animals_.animals().size()); ++i) {
      const Animal& an = animals_.animals()[size_t(i)];
      const int sx = std::clamp(int((an.cx + half) / 131072.0f), 0, 31), sz = std::clamp(int((an.cz + half) / 131072.0f), 0, 31);
      animalSquares_[size_t(sx * 32 + sz)].push_back(i);
    }
  }
  if (auto lines = loadTextLines(vfs, "CABIN\\BDISPLAY.TXT"))
    for (const std::string& l : *lines) {
      char key[16] = {};
      int x, y, w, h;
      if (std::sscanf(l.c_str(), "%15s %d %d %d %d", key, &x, &y, &w, &h) == 5 && std::string(key) == "Display") {
        dispX_ = x; dispY_ = y; dispW_ = w; dispH_ = h;
      }
    }
  setShipClass(0);  // Barracuda (Handelsschiff) for a new agent
  if (auto lines = loadTextLines(vfs, "CABIN\\DISPLAY.TXT"))  // sonar display (FUN_0043b950)
    for (const std::string& l : *lines) {
      char key[16] = {};
      int x, y, w, h;
      if (std::sscanf(l.c_str(), "%15s %d %d %d %d", key, &x, &y, &w, &h) == 5 && std::string(key) == "Display") {
        sonX_ = x; sonY_ = y; sonW_ = w; sonH_ = h;
      }
    }
  buildHarvestList();
  if (auto d = vfs.read("DLG\\NAVIG\\GAMEMAP.CLZ"))
    if (auto img = decodeImage("DLG\\NAVIG\\GAMEMAP.CLZ", *d)) gameMap_ = std::make_unique<Image>(std::move(*img));
  loadModeButtons(vfs_.localSuffix("CABIN\\SARAC.CB$").c_str());  // FUN_00530f60: sarac / saracj / saracg.cbn
  for (int i = 0; i < 2; ++i) {
    const std::string n = "CABIN\\PROXI" + std::to_string(i + 1) + ".CLZ";
    if (auto d = vfs.read(n))
      if (auto img = decodeImage(n, *d)) proxi_[i] = std::make_unique<Image>(std::move(*img));
  }
  if (auto d = vfs.read("CABIN\\SARAC_3.CLZ"))
    if (auto i = decodeImage("CABIN\\SARAC_3.CLZ", *d)) cockpit_ = std::make_unique<Image>(std::move(*i));
  placeAtCity(0);
}

void World::setView(View v) {
  if (v == View::Seraphim && view_ != View::Seraphim) updateCamera();  // free camera starts at the current view
  view_ = v;
  particlesReset_ = true;  // FUN_00458b40: DAT_00643c84 = 1
  updateCamera();  // no-op for Seraphim
}

void World::renderModelPreview(const std::string& file, double ms, int w, int h, std::vector<uint16_t>& out) {
  out.assign(size_t(std::max(0, w) * std::max(0, h)), 0);
  const Model* m = model(file);
  if (!m || w <= 0 || h <= 0) return;
  std::vector<uint16_t> fb(640 * 480, 0);
  const Camera saved = cam_;
  rast_.resize(640, 480);  // after a scene at another size (A314)
  cam_ = Camera{};
  cam_.pos = {0, 0, -3500};
  cam_.fogStart = 1e9f;
  cam_.fogEnd = 2e9f;
  cam_.farZ = 20000;
  rast_.begin(cam_, fb.data(), 0);
  // FUN_004915a0: dir (+0x80) (-729,-555,-455), up (+0x8C) (-100,721,-720), side (+0x98) (-711,468,568) / 1024;
  // FUN_004b0820(p): dir -= side * p / 1024, re-orthogonalised -> turn about up; p = elapsed ms (timer FUN_004997a0(period 1) -> FUN_00499b30 passes the number of elapsed periods to FUN_004910e0)
  Vec3 az{-729 / 1024.0f, -555 / 1024.0f, -455 / 1024.0f}, ay{-100 / 1024.0f, 721 / 1024.0f, -720 / 1024.0f},
       ax{-711 / 1024.0f, 468 / 1024.0f, 568 / 1024.0f};
  const float a = float(ms / 1024.0);
  const Vec3 nz = az * std::cos(a) - ax * std::sin(a), nx = ax * std::cos(a) + az * std::sin(a);
  Instance in{m, {0, 0, 0}, 1, 0, 0, 1};
  in.full = true;
  in.ax = nx;
  in.ay = ay;
  in.az = nz;
  drawInstance(in);
  cam_ = saved;
  const int x0 = (640 - w) / 2, y0 = (480 - h) / 2;
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x) {
      const int sx = x0 + x, sy = y0 + y;
      if (sx >= 0 && sx < 640 && sy >= 0 && sy < 480) out[size_t(y * w + x)] = fb[size_t(sy * 640 + sx)];
    }
}

void World::viewRect(int screenSize, int& x, int& y, int& w, int& h) {
  x = 0, y = 0, w = 640, h = 480;  // FUN_004712c0
  for (int i = 0; i < 5 - std::clamp(screenSize, 1, 5); ++i)
    if (w > 0x180) { x += 32; y += 24; w -= 64; h -= 48; }  // FUN_00471320 (only when DAT_0060f2a6 == 1)
}

void World::renderCityView(int c, std::vector<uint16_t>& fb, std::vector<uint8_t>& ids, int W, int H) {
  const Graphics keep = gfx_;  // FUN_00545d20 forces DAT_0060f28e / DAT_0060f292 on
  gfx_.groundTextures = gfx_.objectTextures = true;
  struct Restore { World& w; Graphics g; ~Restore() { w.gfx_ = g; } } restore{*this, keep};
  fb.assign(size_t(W) * H, kWaterColor);
  ids.assign(size_t(W) * H, 0);
  if (!terrain_ || c < 0 || size_t(c) >= cities_.size()) return;
  const City& city = cities_[size_t(c)];
  const Camera saved = cam_;
  rast_.resize(W, H);
  // FUN_00545d20: FUN_0049aab0(-1, -1) centre x in the middle, FUN_0049ac50 focal 480 at 640x480, centre y
  // FUN_00483470(200) (full view); formerly the values of the last sea frame were kept
  cam_.focalPx = float(H);
  cam_.centerX = float(W / 2);
  cam_.centerY = float(200 * H / 480);
  cam_.pos = {float(city.menuOrg[0]), 0, float(city.menuOrg[2])};
  cam_.pos.y = groundHeight(cam_.pos.x, cam_.pos.z) + float(city.menuOrg[1]);  // y relative to the ground (FUN_00545d20, A10 confirmed)
  const float dx = float(city.menuDir[0]), dy = float(city.menuDir[1]), dz = float(city.menuDir[2]);
  cam_.yaw = std::atan2(dx, dz);
  cam_.pitch = std::atan2(dy, std::sqrt(dx * dx + dz * dz));
  cam_.roll = 0;
  // FUN_00545d20: fog steps FUN_0044fa20(4000, 6000) (normal / light facets), darkness FUN_0044f4d0(0) -> 16 levels
  cam_.fogStart = 0;
  cam_.fogEnd = 16 * 4000;
  cam_.fogEndLit = 16 * 6000;
  cam_.fogBias = 0;
  cam_.farZ = cam_.fogEnd;
  rast_.begin(cam_, fb.data(), kWaterColor);
  rast_.setIdTarget(ids.data());
  rast_.setId(0);
  drawTerrain();
  for (const Instance& in : instances_) {
    if (in.city != c) continue;
    rast_.setId(in.id);
    drawInstance(in);
  }
  rast_.setIdTarget(nullptr);
  debugLines_.clear();  // the department region picture shows no Strg F12 outlines
  cam_ = saved;
}

// **own addition** A320: the login screens' background as a live scene (see world.h); the place and the motion are
// chosen to look like the original still DLG\PODLO (a slope rising to the right, the SARAC facing left above it)
void World::drawMenuScene(uint16_t* fb, int W, int H, double ms) {
  std::fill(fb, fb + size_t(W) * H, kWaterColor);
  if (!terrain_) return;
  const Graphics keep = gfx_;
  gfx_.groundTextures = gfx_.objectTextures = true;
  struct Restore { World& w; Graphics g; Camera c; ~Restore() { w.gfx_ = g; w.cam_ = c; } } restore{*this, keep, cam_};
  rast_.resize(W, H);
  const float t = float(ms / 1000.0);
  Camera c;
  c.pos.x = cellToWorldX(kMenuScene.cell[0]);
  c.pos.z = cellToWorldZ(kMenuScene.cell[1]);
  c.pos.y = groundHeight(c.pos.x, c.pos.z) + kMenuScene.height;
  c.yaw = kMenuScene.yaw + 0.04f * std::sin(t * 0.11f);  // a slow look around
  c.pitch = kMenuScene.pitch;
  c.focalPx = float(H);
  c.centerX = float(W / 2);
  c.centerY = float(H / 2);
  {  // the fog of the sea at that depth (FUN_0044f960, see drawScene)
    const int d = std::max(500, int(seaLevel() - c.pos.y) + 30000);
    c.fogStart = 0;
    c.fogEnd = float(16 * fogStep(d));
    c.fogEndLit = float(16 * fogStepLit(d));
    c.farZ = c.fogEnd;
  }
  c.fogBias = kMenuScene.dark;  // the darkness of a view without lamps
  cam_ = c;
  rast_.begin(cam_, fb, kWaterColor);
  drawTerrain();
  if (const Model* m = model(kMenuScene.model)) {
    // ahead of the camera and a little to the right, facing left (across the view), hovering
    const float fx = std::sin(c.yaw), fz = std::cos(c.yaw);
    Instance in{m, {}, 1, 0, 0, 1};
    in.pos = c.pos + Vec3{fx, 0, fz} * kMenuScene.ahead + Vec3{fz, 0, -fx} * kMenuScene.right;
    in.pos.y = c.pos.y + kMenuScene.above + 60.0f * std::sin(t * 0.7f);
    const float yaw = c.yaw - 1.5708f + kMenuScene.turn + 0.05f * std::sin(t * 0.23f), roll = 0.04f * std::sin(t * 0.5f);
    in.full = true;
    in.az = Vec3{std::sin(yaw), 0, std::cos(yaw)};
    in.ay = Vec3{std::cos(yaw) * std::sin(roll), std::cos(roll), -std::sin(yaw) * std::sin(roll)};
    in.ax = Vec3{in.ay.y * in.az.z - in.ay.z * in.az.y, in.ay.z * in.az.x - in.ay.x * in.az.z,
                 in.ay.x * in.az.y - in.ay.y * in.az.x};
    drawInstance(in);
  }
}

// Original test (FUN_004bffc0 every frame -> FUN_00421cb0 city bbox -> FUN_00420e20 per gate):
//   |pos - gate| < DockingCoord.z + 800  and  dot(-gateNormal, heading) > 0.5 (FUN_00420d20, 0x80000 = 1024*1024/2).
// No speed limit. The gate normal comes from the k-th StoreFacet of the building model (A12/A129); the outward
// direction below is only a guard for models without that facet (none in the game data, selftest "dock").
World::DockState World::dockState() const {
  DockState best;
  const float fx = std::sin(sub_.yaw) * std::cos(sub_.pitch), fz = std::cos(sub_.yaw) * std::cos(sub_.pitch);
  for (const Instance& in : instances_) {
    if (!in.hasDock) continue;
    if (in.outpost >= 0) {  // FUN_0051ca80: the player inside the outpost area +0x10..+0x1C
      const Outpost& o = outposts_[size_t(in.outpost)];
      if (sub_.pos.x < o.x || sub_.pos.x > o.x + o.sizeX || sub_.pos.z < o.z || sub_.pos.z > o.z + o.sizeZ) continue;
    }  // cities: every object with a Docking list (FUN_004212a0 -> FUN_00420400, vtable 0x58fb34 +0xC = FUN_00420e20),
       // whatever its flag (A196; formerly only region ids 1..10)
    for (size_t gi = 0; gi < in.docks.size(); ++gi) {
      const Vec3& g = in.docks[gi];
      const Vec3 d = g - sub_.pos;
      const float dist = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
      if (best.inst >= 0 && dist >= best.distance) continue;
      best.city = in.city;
      best.distance = dist;
      best.inst = int(&in - instances_.data());
      best.gate = gi < in.gates.size() ? int(gi) : -1;
      if (best.gate >= 0) {  // FUN_00420d20: gate facet normal against the 3D heading
        const Vec3& nr = in.gates[gi].normal;
        const float fy = std::sin(sub_.pitch);
        best.facing = -(nr.x * fx + nr.y * fy + nr.z * fz);
      } else {
        float nx = g.x - in.pos.x, nz = g.z - in.pos.z;  // outward (no gate facet)
        const float nl = std::sqrt(nx * nx + nz * nz);
        if (nl > 0) { nx /= nl; nz /= nl; }
        best.facing = -(nx * fx + nz * fz);
      }
      best.bearing = std::atan2(d.x, d.z) - sub_.yaw;
      while (best.bearing > 3.14159265f) best.bearing -= 6.2831853f;
      while (best.bearing < -3.14159265f) best.bearing += 6.2831853f;
      best.inReach = dist < sub_.shipClass().dockingReach;
    }
  }
  return best;
}

bool World::canDock() const {
  if (docking() || destroyed() || inCapsule() || combat_) return false;  // FUN_004bffc0: not in the combat modes
  const DockState s = dockState();
  return s.inst >= 0 && s.inReach && s.facing > 0.5f;
}

int World::dockableCity() const {
  return dock_.inst >= 0 && dock_.done ? instances_[size_t(dock_.inst)].city : -1;
}

int World::dockableOutpost() const {
  return dock_.inst >= 0 && dock_.done ? instances_[size_t(dock_.inst)].outpost : -1;
}

// FUN_0051b830 after reach and facing (owner +8): owner 0 -> 224/213; team combat / free for all (DAT_0063971c & 0x80,
// network only) -> 334/335; pirate owner (> 4), escape capsule (+0x388) or a beacon of the owner in the cargo
// (FUN_004bfc60) -> dock; war with the owner (FUN_004c3760, none in the single player) -> 111/112; expelled
// (FUN_004bfcb0, +0x3CF bit) -> 111 / 115 / "%s %s" (110 "aus", city); otherwise dock (FUN_0051b210). 3000 ms.
bool World::outpostRefused(int oi) {
  const int owner = sarac::outpostOwner(outposts_[size_t(oi)]);
  std::string msg;
  if (owner == 0) {
    msg = catalog_.text(224) + "\n" + catalog_.text(213);
  } else if (owner <= 4 && !inCapsule() && player_ &&
             !((cargo::beaconCityMask(*player_, catalog_) >> (owner - 1)) & 1) && ((player_->banned >> (owner - 1)) & 1)) {
    msg = catalog_.text(111) + "\n" + catalog_.text(115) + "\n" + catalog_.text(110) + " " + cityNameBySel(owner);
  } else {
    return false;
  }
  if (outpostWarned_ != oi || outpostWarnText_ != msg) { message_ = msg; messageMs_ = 3000; }  // once per approach
  outpostWarned_ = oi;
  outpostWarnText_ = msg;
  return true;
}

// FUN_00420630 with the player: target = gate centre + normal * (DockingCoord.z - 400), y - 100; the SARAC glides there
// in steps of 20/2500 of the way per 20 ms tick (FUN_004b66a0, DAT_006439c0 = 1) and turns to the gate (integer vector steps
// re-orthonormalised by FUN_00553370, A129; dockTick); the gate opens (FUN_005349f0: frame 0 upwards, 200 ms per frame). When its last frame
// is reached (FUN_004495e0 in FUN_00534aa0) DAT_006439c0 = 2 -> the city (FUN_00472530).
bool World::startDockingIfPossible() {
  if (!canDock()) { outpostWarned_ = -1; return false; }
  const DockState s = dockState();
  if (const int o = instances_[size_t(s.inst)].outpost; o >= 0 && outpostRefused(o)) return false;
  outpostWarned_ = -1;
  dock_ = DockRun{};
  dock_.inst = s.inst;
  dock_.gate = s.gate;
  dock_.start = clockMs_;
  dock_.from = sub_.pos;
  dock_.yaw0 = sub_.yaw;
  Instance& in = instances_[size_t(s.inst)];
  const float dz = sub_.shipClass().dockingReach - 800.0f;  // Player +0xC8 = DockingCoord.z
  if (s.gate >= 0) {
    Instance::Gate& g = in.gates[size_t(s.gate)];
    dock_.to = g.centre + g.normal * (dz - 400.0f);
    dock_.to.y -= 100;
    dock_.yaw1 = std::atan2(-g.normal.x, -g.normal.z);
    g.mode = 1;
    if (mixer_) playAt(Sfx::Shluse, g.centre, 0.8f);  // FUN_005349f0 Gate_StartAnim
    g.start = clockMs_;
    if (netRefineries_) dockNet_.push_back({s.inst, s.gate});  // 0x21 FUN_004ac690
  } else {
    dock_.to = sub_.pos;
    dock_.yaw1 = sub_.yaw;
  }
  float dy = dock_.yaw1 - dock_.yaw0;
  while (dy > 3.14159265f) dy -= 6.2831853f;
  while (dy < -3.14159265f) dy += 6.2831853f;
  dock_.yaw1 = dock_.yaw0 + dy;
  // FUN_00420630 (param_4 = player position): target = centre + n * (DockingCoord.z - 400) >> 10, y - 100;
  // dpos = (target - pos) * 20 / 2500, ddir = -(dir + n) * 20 / 2500 (integers, towards zero)
  {
    const double cy = std::cos(sub_.yaw), sy = std::sin(sub_.yaw), cp = std::cos(sub_.pitch), sp = std::sin(sub_.pitch);
    const double cr = std::cos(sub_.roll), sr = std::sin(sub_.roll);
    const double f[3] = {sy * cp, sp, cy * cp}, r0[3] = {cy, 0, -sy}, u0[3] = {-sy * sp, cp, -cy * sp};
    std::array<int, 3> n{};
    if (s.gate >= 0) {
      const Vec3 gn = in.gates[size_t(s.gate)].normal;
      n = {int(std::lround(gn.x * 1024)), int(std::lround(gn.y * 1024)), int(std::lround(gn.z * 1024))};
    } else {
      n = {-int(std::lround(f[0] * 1024)), -int(std::lround(f[1] * 1024)), -int(std::lround(f[2] * 1024))};
    }
    const float p0[3] = {sub_.pos.x, sub_.pos.y, sub_.pos.z}, t0[3] = {dock_.to.x, dock_.to.y, dock_.to.z};
    for (int k = 0; k < 3; ++k) {
      dock_.pos[size_t(k)] = int(std::lround(p0[k]));
      dock_.dpos[size_t(k)] = (int(std::lround(t0[k])) - dock_.pos[size_t(k)]) * 20 / 2500;
      dock_.dir[size_t(k)] = int(std::lround(f[k] * 1024));
      dock_.up[size_t(k)] = int(std::lround((u0[k] * cr + r0[k] * sr) * 1024));
      dock_.ddir[size_t(k)] = -(dock_.dir[size_t(k)] + n[size_t(k)]) * 20 / 2500;
    }
  }
  for (int a = 0; a < int(SubAction::Count); ++a) sub_.setAction(SubAction(a), false);
  if (in.outpost < 0) towingPoints(in.city);
  return true;
}

// A275: FUN_004bffc0 at a city gate (FUN_00421cb0, asm 0x4c0050..0x4c00da): towing (+0x394) a SARAC whose home
// (+0x2BC) is this city -> FUN_004c3920(0x1C if the city is at war with any of the cities 1..6 (FUN_00422540), else
// 0x1B, the towed one's rank +0x2BF); online the server checks it (0x90).
void World::towingPoints(int cityIndex) {
  static const int kSelId[] = {2, 3, 4, 1, 5, 6};  // world city index -> SEL_CITY id (FrontEnd::citySelId)
  if (!player_ || !towing_ || combat_ || cityIndex < 0 || cityIndex >= 6) return;
  const int sel = kSelId[cityIndex];
  for (const RemoteSubs::View& v : remote_) {
    if (v.station != towing_ || v.city != sel) continue;
    bool war = false;
    for (int c = 1; c <= 6; ++c) war = war || atWar(c, sel);
    lastTowPoints_ = war ? 0x1C : 0x1B;
    awardPoints(player_->points, prizes_, lastTowPoints_, v.rank);
    return;
  }
}

void World::dockTick() {
  if (dock_.inst < 0 || dock_.done) return;
  const double t = clockMs_ - dock_.start;
  // FUN_004b66a0 DAT_006439c0 == 1: one step per 20 ms tick (no collision - the branch returns before it)
  auto cross = [](const std::array<int, 3>& a, const std::array<int, 3>& b) {  // FUN_00553370
    const int x = a[1] * b[2] - a[2] * b[1], y = a[2] * b[0] - a[0] * b[2], z = a[0] * b[1] - b[0] * a[1];
    const int len = fx::length3(x, y, z);
    if (len == 0) return std::array<int, 3>{0x400, 0, 0};
    return std::array<int, 3>{fx::shiftDiv(x, 10, len), fx::shiftDiv(y, 10, len), fx::shiftDiv(z, 10, len)};
  };
  const int want = int(t / 20.0);
  for (; dock_.ticks < want; ++dock_.ticks) {
    for (int k = 0; k < 3; ++k) {
      dock_.pos[size_t(k)] += dock_.dpos[size_t(k)];
      dock_.dir[size_t(k)] += dock_.ddir[size_t(k)];
    }
    const std::array<int, 3> side = cross(dock_.up, dock_.dir);
    dock_.up = cross(dock_.dir, side);
    dock_.dir = cross(side, dock_.up);
  }
  sub_.pos = {float(dock_.pos[0]), float(dock_.pos[1]), float(dock_.pos[2])};
  {  // angles of the integer frame (forward f, up u): yaw = atan2(f.x, f.z), pitch = asin(f.y), roll from u
    const double fxv = dock_.dir[0], fyv = dock_.dir[1], fzv = dock_.dir[2];
    const double yaw = std::atan2(fxv, fzv), pitch = std::atan2(fyv, std::hypot(fxv, fzv));
    const double cy = std::cos(yaw), sy = std::sin(yaw), cp = std::cos(pitch), sp = std::sin(pitch);
    const double r0[3] = {cy, 0, -sy}, u0[3] = {-sy * sp, cp, -cy * sp};
    const double ur = dock_.up[0] * r0[0] + dock_.up[1] * r0[1] + dock_.up[2] * r0[2];
    const double uu = dock_.up[0] * u0[0] + dock_.up[1] * u0[1] + dock_.up[2] * u0[2];
    sub_.setAngles(float(yaw), float(pitch), float(std::atan2(ur, uu)));
  }
  sub_.resetMotion();
  Instance& in = instances_[size_t(dock_.inst)];
  int frames = 1;
  if (dock_.gate >= 0) {
    const Instance::Gate& g = in.gates[size_t(dock_.gate)];
    frames = std::max<int>(1, int(in.model->facetFlick[size_t(g.facet)].frames.size()));
  }
  if (t >= double(frames - 1) * 200.0) {  // FUN_004495e0: frames <= elapsed / 200 + 1
    dock_.done = true;
    if (dock_.gate >= 0) in.gates[size_t(dock_.gate)].mode = 2;  // stays open (+0x64 = -10000, last frame)
  }
}

void World::leaveGate(int inst, int gate) {
  if (inst < 0 || gate < 0 || size_t(gate) >= instances_[size_t(inst)].gates.size()) return;
  Instance::Gate& g = instances_[size_t(inst)].gates[size_t(gate)];
  const float dz = sub_.shipClass().dockingReach - 800.0f;
  Vec3 n = g.normal;
  n.y = 0;
  const float nl = std::sqrt(n.x * n.x + n.z * n.z);
  if (nl > 0) n = n * (1.0f / nl);
  sub_.pos = g.centre + n * (dz + 1300.0f);
  sub_.pos.y = std::max(sub_.pos.y, groundHeight(sub_.pos.x, sub_.pos.z) + 800);
  sub_.setAngles(std::atan2(n.x, n.z), 0, 0);
  sub_.resetMotion();
  g.mode = 3;
  if (mixer_) playAt(Sfx::Shluse, g.centre, 0.8f);  // FUN_005349f0 Gate_StartAnim
  g.start = clockMs_;
  updateCamera();
}

void World::undock(int c) {
  particlesReset_ = true;  // FUN_005321a0: view FUN_00458b40 and FUN_00532f40 -> FUN_00532e50 (DAT_00643c84 = 1)
  // FUN_004c0ad0 (PlaceToDockingGate) -> FUN_00420630(.., 0): gate centre + normal * (DockingCoord.z + 1300), facing
  // along the normal; the gate closes (FUN_005349f0: from the last frame backwards)
  int inst = dock_.inst, gate = dock_.gate;
  dock_ = DockRun{};
  if (inst >= 0 && instances_[size_t(inst)].city != c) inst = gate = -1;  // a gate of another city
  if (inst < 0)
    for (size_t i = 0; i < instances_.size() && inst < 0; ++i) {
      const Instance& in = instances_[i];
      if (in.city == c && in.hasDock && in.id >= 1 && in.id <= 10 && !in.gates.empty()) { inst = int(i); gate = 0; }
    }
  if (inst >= 0 && gate >= 0 && size_t(gate) < instances_[size_t(inst)].gates.size()) {
    leaveGate(inst, gate);
    return;
  }
  for (const Instance& in : instances_) {
    if (in.city != c || !in.hasDock || in.id < 1 || in.id > 10) continue;
    Vec3 out = in.dock - in.pos;  // away from the building centre
    out.y = 0;
    const float len = std::sqrt(out.x * out.x + out.z * out.z);
    if (len > 0) out = out * (1.0f / len);
    sub_.pos = in.dock + out * 4000.0f;
    sub_.pos.y = std::max(in.dock.y, groundHeight(sub_.pos.x, sub_.pos.z) + 800);
    sub_.setAngles(std::atan2(out.x, out.z), 0, 0);
    sub_.resetMotion();
    updateCamera();
    return;
  }
  placeAtCity(c);
}

// up +0x8C = ground normal N (FUN_0054a040), side +0x98 = FUN_00553370(+0x8C, +0x80), dir +0x80 = FUN_00553370(+0x98,
// +0x8C) - built frame-independently (our world z is mirrored): side = old side projected onto the plane of N, dir =
// the perpendicular on the side of the old dir (the same vectors as the original's right-handed cross products)
void World::alignToGround(Instance& in) const {
  if (!terrain_) return;
  Vec3 n;
  terrain_->normalAt(worldToCellX(in.pos.x) * terrain_->cellSize, worldToCellZ(in.pos.z) * terrain_->cellSize, n.x, n.y,
                     n.z);
  const float nl = std::sqrt(n.x * n.x + n.y * n.y + n.z * n.z);
  if (nl <= 0) return;
  n = n * (1.0f / nl);
  const Vec3 side0{in.m00, 0, in.m20}, dir0{in.m02, 0, in.m22};
  const float sd = side0.x * n.x + side0.y * n.y + side0.z * n.z;
  Vec3 side = side0 - n * sd;
  const float sl = std::sqrt(side.x * side.x + side.y * side.y + side.z * side.z);
  if (sl <= 0) return;
  side = side * (1.0f / sl);
  Vec3 dir{n.y * side.z - n.z * side.y, n.z * side.x - n.x * side.z, n.x * side.y - n.y * side.x};
  if (dir.x * dir0.x + dir.y * dir0.y + dir.z * dir0.z < 0) dir = dir * -1.0f;
  in.full = true;
  in.ax = side;
  in.ay = n;
  in.az = dir;
}

// FUN_00541fc0 (vtable +0x14 of the crawlers, every tick via FUN_00549b70): e = clock - creation (+0x14C), T = +0x140;
// e < T * 1024 / 2pi: straight from the home point along +z, z = home + (e * b * 2pi / T) >> 10, dir (0, 0, 1024);
// then the ellipse k = (e - that) / T: x = home + (a sin1024 k) >> 10, z = home + (b cos1024 k) >> 10, dir (a cos k, 0,
// -b sin k) (FUN_00553290(10)); y from the ground, up = ground normal
void World::crawlOffset(uint32_t e, int T, int a, int b, int& ox, int& oz, float& dx, float& dz) {
  const uint32_t straight = uint32_t(double(T) * 162.97466450614888);  // T * 1024 / 2pi (0x595c38)
  double vx = 0, vz = 1024;
  if (e < straight) {
    ox = 0;
    oz = int(double(e) * double(b) * 6.2831852 / double(T)) >> 10;  // 0x595c30
  } else {
    const int k = int((e - straight) / uint32_t(T));
    const int sn = fx::sin1024(k), cs = fx::cos1024(k);
    ox = (a * sn) >> 10;
    oz = (b * cs) >> 10;
    vx = double(a * cs);
    vz = -double(b * sn);
  }
  const double l = std::sqrt(vx * vx + vz * vz);
  dx = l > 0 ? float(vx / l) : 0.0f;
  dz = l > 0 ? float(vz / l) : 1.0f;
}

void World::crawlPose(Spawn& s, int cell) const {
  const uint32_t now = uint32_t(clockMs_);
  const auto seen = cellSeen_.find(cell);
  const uint32_t e = now - (seen != cellSeen_.end() ? seen->second : now);
  int ox, oz;
  float dx, dz;
  crawlOffset(e, s.period, s.radA, s.radB, ox, oz, dx, dz);
  s.pos.x = float(s.home[0] + ox);
  s.pos.z = float(s.home[1] + oz);
  s.dir = {dx, 0, dz};
  s.pos.y = groundHeight(s.pos.x, s.pos.z) - (s.model ? float(s.model->ob.minY) : 0.0f);
}

std::vector<const World::Model*> World::itemVariants(const CatalogItem& it) {
  // model variants: the 2-digit number before the extension counted up (FUN_00542120 +0x2C, count = place[0])
  std::vector<const Model*> vars;
  const size_t dot = it.model.rfind('.');
  for (int v = 0; v < std::max(1, it.place[0]); ++v) {
    std::string name = it.model;
    if (dot != std::string::npos && dot >= 2 && std::isdigit((unsigned char)name[dot - 1]) &&
        std::isdigit((unsigned char)name[dot - 2])) {
      const int base = (name[dot - 2] - '0') * 10 + (name[dot - 1] - '0') + v;
      name[dot - 2] = char('0' + (base / 10) % 10);
      name[dot - 1] = char('0' + base % 10);
    } else if (v > 0) {
      break;
    }
    vars.push_back(model(name));
  }
  return vars;
}

World::Instance World::spawnInstance(const Spawn& s) const {
  float fx = s.dir.x, fz = s.dir.z;  // horizontal facing (FUN_00466fa0: (0, 0, 1024); crawlers: path tangent)
  if (s.face) {  // FUN_00541f60 (Face vtable +0x30, before drawing): dir = (object - camera) in x/z, side = up x dir
    const float dx = s.pos.x - cam_.pos.x, dz = s.pos.z - cam_.pos.z, l = std::sqrt(dx * dx + dz * dz);
    if (l > 0) { fx = dx / l; fz = dz / l; }
  }
  Instance in{s.model, s.pos, fz, fx, -fx, fz};
  if (s.full) {  // falling / fallen carcass pieces (FUN_00543460): their own turned frame
    in.full = true;
    in.ax = s.axSide;
    in.ay = s.axUp;
    in.az = s.axDir;
    return in;
  }
  if (s.tilt) alignToGround(in);
  // FUN_00542a80: BIG_FACETED without goods type -> +0x40 = 1, +0x44 = RGB(60, 70, 65) (FUN_00446d70)
  if (s.decor && s.item && s.item->placeKind == "BigObject") in.plainColor = (60 >> 3) << 11 | (70 >> 2) << 5 | (65 >> 3);
  return in;
}

void World::spawnsNear(std::vector<Spawn>& out, int R, bool withDecor, const Vec3* centre) const {
  // FUN_00548ce0 per visible cell: zone = ground texture (cell word >> 12 & 0xF); for every type with a weight w for it:
  // srand((id * 64 + cell) & 0x7FFF), rand % 100 < w (FUN_0047b280); FUN_00542390: depth ((sea - height) + 30000) / 100
  // in m within [n4, n5] and the distance to the nearest city in m within [n6, n7]; FUN_00542480 seeds again ->
  // count = rand % (n3 - n2 + 1) + n2; FUN_005424b0: variant k < n1 -> k, else random; position random in the cell
  // (FUN_00542950 / FUN_00542c30; big objects alone in a cell are centred). MSVC rand (FUN_0057a9a9).
  const Terrain& t = *terrain_;
  const Vec3& c0 = centre ? *centre : sub_.pos;
  const int ccx = int(worldToCellX(c0.x)), ccz = int(worldToCellZ(c0.z));
  for (int cz = ccz - R; cz <= ccz + R; ++cz)
    for (int cx = ccx - R; cx <= ccx + R; ++cx) {
      if (cx < 0 || cz < 0 || cx >= t.width || cz >= t.depth) continue;
      const int ci = cz * t.width + cx;
      const int zone = t.a[size_t(ci)] >> 12;
      auto zi = zoneItems_.find(zone);
      if (zi == zoneItems_.end()) continue;
      const float x0 = cellToWorldX(float(cx)), z0 = cellToWorldZ(float(cz));
      const float h = float(t.heightRaw(cx, cz)) * t.heightScale;
      const int depthM = int((float(t.seaLevel()) - h + 30000.0f) / 100.0f);
      // FUN_00542390 (asm 0x54241a): min over the six cities of FUN_00576028(cell corner +0x54 - city +0, +0x58 - city
      // +4) / 100 - the distance to the city rectangle's corner
      int cityM = 100000;
      for (const City& c : cities_) {
        const int dx = int(x0) - int(cellToWorldX(float(c.cellX))), dz = int(z0) - int(cellToWorldZ(float(c.cellZ)));
        cityM = std::min(cityM, fx::length2(dx, dz) / 100);
      }
      for (const ZoneEntry& e : zi->second) {
        const CatalogItem* it = e.item;
        if (e.decor && !withDecor) continue;
        uint32_t seed = uint32_t(it->id * 64 + ci) & 0x7FFF;
        auto rnd = [&seed]() { seed = seed * 0x343FDu + 0x269EC3u; return int((seed >> 16) & 0x7FFF); };
        const int r0 = rnd();
        if (r0 % 100 >= e.weight) continue;
        if (depthM < it->place[4] || depthM > it->place[5] || cityM < it->place[6] || cityM > it->place[7]) continue;
        const int lo = std::min(it->place[2], it->place[3]), hi = std::max(it->place[2], it->place[3]);
        const int count = r0 % (hi - lo + 1) + lo;  // same seed, first value again
        // FUN_0047b1f0(a, b): rand % (b - a + 1) + a (spans < 10000)
        auto range = [&](int a, int b) { if (a > b) std::swap(a, b); return rnd() % (b - a + 1) + a; };
        const int S = t.cellSize, nvar = int(e.variants.size());
        for (int k = 0; k < count; ++k) {  // FUN_005424b0 (+ DAT_00644a38: only multiplayer / runtime additions)
          // variant: k < n -> k; n + 1 < variants -> rand(n, variants - 1); else n (asm 0x5424d6..)
          const int n1 = it->place[1];
          int var = k < n1 ? k : (n1 + 1 < nvar ? range(n1, nvar - 1) : n1);
          var = std::clamp(var, 0, nvar - 1);
          const Model* m = e.variants[size_t(var)] ? e.variants[size_t(var)] : e.variants[0];
          const long long key = ((long long)ci * 256 + it->id) * 64 + k;
          Spawn s{it, m, {}, 0.0f, key, e.decor};
          const int r = m ? m->ob.radius : 0;  // object +0x18
          if (it->placeKind == "Face") {  // FACE_GROUND_OBJECT FUN_00542c30: z, x = rand(0, S); not tilted
            const int dz = range(0, S), dx = range(0, S);
            s.pos = {x0 + float(dx), 0, z0 - float(dz)};
            s.tilt = false;
            s.face = true;
          } else if (it->placeKind == "CrawlingPlane") {  // FUN_005431e0: 1000 cm away from the cell edges
            const int dz = range(0, S - r - 2000), dx = range(0, S - r - 2000);
            s.crawl = true;
            s.home[0] = int(x0) + dx + r + 1000;
            s.home[1] = int(z0) - r - dz - 1000;
            s.radB = range(500, 1000);  // +0x148 (z)
            s.radA = range(500, 1000);  // +0x144 (x)
            s.period = range(60, 90);   // +0x140
            (void)range(0, 3);          // +0x13C (not read by the movement)
            crawlPose(s, ci);
          } else if (r < S / 4) {  // FUN_00542950 (Object, BigObject, Plane, Mine, FloatingMine), argument 5 = 1
            const int dz = range(r, S - r), dx = range(r, S - r);
            s.pos = {x0 + float(dx), 0, z0 - float(dz)};
          } else {  // big objects: centre of the cell
            s.pos = {x0 + float(S / 2), 0, z0 - float(S / 2)};
          }
          if (!e.decor && (collected_.count(key) || netTaken_.count(key))) continue;
          // vtable +0x28 = FUN_004b04e0: y = ground (terrain vtable +0x6C) - lowest point y
          if (!s.crawl) s.pos.y = groundHeight(s.pos.x, s.pos.z) - (m ? float(m->ob.minY) : 0.0f);
          out.push_back(s);
        }
      }
    }
  for (const Carcass& c : carcasses_) {  // killed animals
    if (collected_.count(c.key) || !c.model) continue;
    const float dx = (c.pos.x - sub_.pos.x) / float(terrain_->cellSize), dz = (c.pos.z - sub_.pos.z) / float(terrain_->cellSize);
    if (std::abs(dx) <= R + 1 && std::abs(dz) <= R + 1) {
      Spawn sp{c.item, c.model, c.pos, c.yaw, c.key};
      if (c.full) { sp.full = true; sp.axSide = c.side; sp.axUp = c.up; sp.axDir = c.dir; }
      sp.unseen = c.unseen && c.falling;
      out.push_back(sp);
    }
  }
  for (size_t pi = 0; pi < pieces_.size(); ++pi) {  // falling carcass pieces: drawn, not catchable yet (decor)
    const Piece& p = pieces_[pi];
    if (!p.model) continue;
    const float dx = (p.pos.x - sub_.pos.x) / float(terrain_->cellSize), dz = (p.pos.z - sub_.pos.z) / float(terrain_->cellSize);
    if (std::abs(dx) > R + 1 || std::abs(dz) > R + 1) continue;
    Spawn sp{p.item, p.model, p.pos, 0.0f, -(1LL << 40) - (long long)pi, true};
    sp.full = true; sp.axSide = p.side; sp.axUp = p.up; sp.axDir = p.dir;
    out.push_back(sp);
  }
  if (flyer_.on && flyer_.model) {  // the caught object on its way (DAT_0064ea88): direction (0, 0, 1024), not tilted
    Spawn sp{flyer_.item, flyer_.model, flyer_.pos, 0.0f, -(1LL << 41), true};
    sp.tilt = false;
    out.push_back(sp);
  }
}

bool World::beamPoint(Vec3& p) const {
  if (view_ != View::Cockpit && view_ != View::Forward) return false;  // DAT_00634450 == 2 / 4
  if (beam_ && lock_.on) {  // FUN_00536850 in_ECX[6]: the point stays on the locked position
    p = lock_.obj;
    p.y = groundHeight(p.x, p.z);
    return true;
  }
  const int W = 640, H = 480;
  const float u = float((mouseX_ * 4000 + W / 2) / (W - 1) - 2000);
  const float f = float(((H - mouseY_ - 1) * 6000 + H / 2) / (H - 1) + 1500);
  const float dx = std::sin(sub_.yaw), dz = std::cos(sub_.yaw);  // +0x80/+0x88 with y = 0, normalised to 1024
  p.x = sub_.pos.x + dx * f + dz * u;
  p.z = sub_.pos.z + dz * f - dx * u;
  p.y = groundHeight(p.x, p.z);
  return true;
}

bool World::beamCatchable(const Spawn& s) const {
  // FUN_00537e60: object classes 1, 2, 4..10 (FUN_00544520: 1 Vegetable, 2 Mineral, 3 Metal, 4 MetStone, 5 Meat,
  // 6 Tool, 7 Crawling, 8 SmallFish, 9 RefinedMaterial, 10 RefinedFood, 0 other) - Metal and decoration stay
  if (s.decor || !s.model || !s.item || s.item->kind == "Metal") return false;
  return beamCatches(s.pos, float(s.model->ob.radius));
}

bool World::aimBeamAt(const Vec3& t) {
  const float dx = std::sin(sub_.yaw), dz = std::cos(sub_.yaw);
  const float rx = t.x - sub_.pos.x, rz = t.z - sub_.pos.z;
  const float f = rx * dx + rz * dz, u = rx * dz - rz * dx;
  if (std::abs(u) > 2000 || f < 1500 || f > 7500) return false;
  mouseX_ = std::clamp(int(std::lround((u + 2000.0f) * 639.0f / 4000.0f)), 0, 639);
  mouseY_ = std::clamp(int(std::lround(479.0f - (f - 1500.0f) * 479.0f / 6000.0f)), 0, 479);
  return true;
}

bool World::beamCatches(const Vec3& o, float radius) const {
  Vec3 p;
  if (!beamPoint(p)) return false;
  return std::abs(o.x - p.x) + std::abs(o.y - p.y) + std::abs(o.z - p.z) < 2.0f * radius;  // FUN_004b0f80
}

bool World::findSpawn(long long key, Spawn& out) const {
  std::vector<Spawn> sp;
  spawnsNear(sp, 3);
  for (const Spawn& s : sp)
    if (s.key == key && !s.decor) { out = s; return true; }
  return false;
}

bool World::catchFits(const CatalogItem& item) const {
  // FUN_00410310 with the place flag 0: the clone goes into a container or a free place of a copy of the cargo
  if (player_) { Player tmp = *player_; return cargo::addCaught(tmp, catalog_, item) >= 0; }
  return cargo_ && std::find(cargo_->begin(), cargo_->end(), -1) != cargo_->end();
}

void World::toggleBeam() {
  // FUN_00460440 -> FUN_00534ba0. Capsule (+0x388) and silent running (+0x270, FUN_004bdca0): no.
  if (inCapsule() || silentBlocks()) return;
  const bool was = beam_;
  if (beam_ && harvestAll_.phase == 0) {
    beam_ = false;
  } else {
    const int above = terrain_ ? int(sub_.pos.y - groundHeight(sub_.pos.x, sub_.pos.z)) : 0;  // +0x218
    const bool energy = !ship_ || !life_.outOfEnergy(*ship_);                                   // +0x380
    if (above > 4000) {
      message_ = catalog_.text(116) + "\n" + catalog_.text(117);  // "Dein SARAC ist zu weit" / "vom Grund entfernt"
      nextMessageMs_ = 3000;
    } else if (!energy) {
      message_ = catalog_.text(118) + "\n" + catalog_.text(119);  // "Dein SARAC ist" / "ohne Energie"
      nextMessageMs_ = 3000;
    } else {
      // +0x1BC (towed) -> text 3 "SARAC wird abgeschleppt"; a kingpin out (DAT_00643990) -> nothing
      if (towedBy_) {
        message_ = catalog_.text(3);
        nextMessageMs_ = 3000;
        return;
      }
      if (kingpin_.on) return;
      stopHarvestAll(false);  // FUN_005355a0 (ECX 0): ends "Ernte alles" silently, the beam goes off ...
      if (winch_) toggleWinch();  // FUN_00534cc0: the winch mode off (BEEP)
      // ... and on again: FUN_005366a0(0) beam point at (0, 0, 4900) in SARAC coordinates, FUN_00536700 puts the
      // mouse there (FUN_00492070 SetMousePosition: x = ((u + 2000) (W - 1) + 2000) / 4000,
      // y = H - ((f - 1500) (H - 1) + 3000) / 6000 - 1)
      const int W = 640, H = 480;
      mouseX_ = ((0 + 2000) * (W - 1) + 2000) / 4000;
      mouseY_ = H - ((4900 - 1500) * (H - 1) + 3000) / 6000 - 1;
      mouseWarp_ = true;
      lock_ = {};  // +0x18 = 0, +0x54.. = 0
      beam_ = true;
    }
  }
  if (beam_ != was) playOwn(Sfx::Beep, 0.4f);  // FUN_00459590 when DAT_00643ccc changed
}

void World::stopHarvestAll(bool report) {
  // FUN_005355a0: DAT_00643cf0 = 0, cf8 / 649d38 / cd8 = 0, list cleared (FUN_00425e50), beam off (DAT_00643ccc = 0);
  // with ECX != 0 (only the tick FUN_00533d40) and DAT_006439cc: 205 "Es gibt keinen Platz mehr" / 204 "in der
  // Ladebucht" (3000 ms)
  const bool noSpace = harvestAll_.noSpace;
  harvestAll_ = {};
  beam_ = false;
  if (report && noSpace) {
    message_ = catalog_.text(205) + "\n" + catalog_.text(204);
    nextMessageMs_ = 3000;
  }
}

bool World::harvestAllStart() {
  // FUN_00535150. Silent: capsule (+0x388), autopilot (+0x30C), destroyed (+0x190), an open screen (DAT_005dbd40 != 1:
  // the keys reach the world only in the sea view here); silent running (+0x270, FUN_004bdca0)
  if (inCapsule() || autopilot_ || destroyed() || silentBlocks()) return false;
  auto say = [this](int a, int b) {
    message_ = catalog_.text(a) + (b >= 0 ? "\n" + catalog_.text(b) : std::string());
    nextMessageMs_ = 3000;
    return false;
  };
  if (std::lround(sub_.speed) != 0 || std::lround(sub_.vertSpeed) != 0) return say(140, 141);  // +0x154 / +0x21C
  const int above = terrain_ ? int(sub_.pos.y - groundHeight(sub_.pos.x, sub_.pos.z)) : 0;
  if (above > 4000) return say(116, 117);                                                       // +0x218
  if (ship_ && life_.outOfEnergy(*ship_)) return say(118, 119);                                 // +0x380
  if (towedBy_) return say(3, -1);  // +0x1BC (towed): "SARAC wird abgeschleppt"
  if (flyer_.on) return false;                                                                  // DAT_0064ea88
  // 5 x 5 cells around the SARAC (x outer, z inner): ground objects (0x270B) of the classes 1, 2, 4..10 inside the
  // beam field FUN_004c3780: forward 1500 - r .. 7500 + r, sideways -2000 - r .. 2000 + r (r = +0x18) along the
  // horizontal heading; put at the head of the list DAT_00643b98 (FUN_00425cb0 -> FUN_004256b0) without a cargo test.
  // The cell lists are filled at their head too (FUN_0054ca20 -> FUN_0053def0 -> FUN_00425cb0) while FUN_00548ce0
  // creates the objects of a cell (type ids 0..255, then the count): the harvest list starts with the last cell
  // scanned, inside a cell in the order of creation
  std::vector<Spawn> sp;
  spawnsNear(sp, 2);
  const float fx = std::sin(sub_.yaw), fz = std::cos(sub_.yaw);
  std::vector<std::pair<std::pair<int, int>, long long>> found;
  for (const Spawn& s : sp) {
    if (s.decor || !s.model || !s.item || s.item->kind == "Metal") continue;
    const float r = float(s.model->ob.radius), dx = s.pos.x - sub_.pos.x, dz = s.pos.z - sub_.pos.z;
    const float f = dx * fx + dz * fz, u = dx * fz - dz * fx;
    if (f < 1500 - r || f > 7500 + r || u < -2000 - r || u > 2000 + r) continue;
    found.push_back({{int(worldToCellX(s.pos.x)), int(worldToCellZ(s.pos.z))}, s.key});
  }
  std::stable_sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
  if (found.empty()) return say(142, -1);  // "Nichts zu ernten"
  for (const auto& f : found) harvestAll_.list.push_back(f.second);
  harvestAll_.phase = 1;  // DAT_00643cf0 = 1, beam on
  lock_ = {};             // FUN_00536850 with DAT_00643cf0: in_ECX[6] = 0
  harvestAll_.hasCur = false;
  harvestAll_.noSpace = false;  // DAT_006439cc = 0
  beam_ = true;
  // FUN_00536780: the beam point starts at SARAC + horizontal heading (+0x80 / +0x88, 1024), on the ground
  harvestAll_.point = {sub_.pos.x + fx * 1024.0f, 0, sub_.pos.z + fz * 1024.0f};
  harvestAll_.point.y = groundHeight(harvestAll_.point.x, harvestAll_.point.z);
  return true;
}

bool World::harvestAllNext() {
  // FUN_00535430 (every tick from FUN_00533d40): goes on only while not in the capsule / autopilot / destroyed, at rest
  // (+0x154 = +0x21C = 0) and with energy (+0x380); not the height
  if (harvestAll_.phase == 0 || inCapsule() || autopilot_ || destroyed()) return false;
  if (std::lround(sub_.speed) != 0 || std::lround(sub_.vertSpeed) != 0) return false;
  if (ship_ && life_.outOfEnergy(*ship_)) return false;
  if (flyer_.on) return true;
  if ((harvestAll_.phase == 1 || harvestAll_.phase == 2) && harvestAll_.hasCur) return true;
  while (!harvestAll_.list.empty()) {
    const long long key = harvestAll_.list.front();
    harvestAll_.list.erase(harvestAll_.list.begin());
    Spawn s;  // FUN_00535650: an object that left the terrain meanwhile is no longer in the list
    if (collected_.count(key) || !findSpawn(key, s)) continue;
    if (catchFits(*s.item)) {  // FUN_00410310(.., 0, 1, 0): test without message
      harvestAll_.cur = key;
      harvestAll_.hasCur = true;
      harvestAll_.phase = 1;
      return true;
    }
    harvestAll_.noSpace = true;  // DAT_006439cc = 1
  }
  return false;
}

void World::startFlyer(const Spawn& s) {
  // FUN_0054d230: a "used" copy of the object (FUN_0054d030, direction (0, 0, 1024)) becomes DAT_0064ea88;
  // FUN_0054cd80 takes the ground object out of the terrain. FUN_004ac380 / FUN_004ab780 (type 0x7C): network.
  flyer_ = {};
  flyer_.on = true;
  flyer_.key = s.key;
  flyer_.item = s.item;
  flyer_.model = s.model;
  flyer_.pos = s.pos;
  for (const Carcass& c : carcasses_)
    if (c.key == s.key) { flyer_.carcass = true; flyer_.data = c; }
  collected_.insert(s.key);
  if (s.key < 0) syncCarcasses();
  // reported to the server (original: FUN_004ac380 type 0x7C); carcasses as well (A259)
  pickups_.push_back({s.key, s.item ? s.item->id : -1});
}

bool World::spawnByKey(long long key, int& itemId, Vec3& pos) const {
  if (key < 0 || !terrain_) return false;
  const long long ci = key / (256 * 64);
  if (ci >= (long long)terrain_->width * terrain_->depth) return false;
  const int cx = int(ci % terrain_->width), cz = int(ci / terrain_->width);
  // the centre of that cell: spawnsNear with radius 0 walks exactly this cell
  const Vec3 c{cellToWorldX(float(cx) + 0.5f), 0, cellToWorldZ(float(cz) + 0.5f)};
  std::vector<Spawn> sp;
  spawnsNear(sp, 0, false, &c);
  for (const Spawn& s : sp)
    if (s.key == key && !s.decor && s.item) {
      itemId = s.item->id;
      pos = s.pos;
      return true;
    }
  return false;
}

void World::updateFlyer() {
  if (!flyer_.on) return;
  // FUN_00533d40 0x5340f0..: target T = SARAC + 200 forward (+0x80) - 200 up (+0x8C); the object moves by
  // (T - P) * 20 >> 9 per 20-ms tick; |P - T| < 200 (FUN_00575e72) -> into the cargo (FUN_00410310(.., 1, 1, 1))
  const int* f = sub_.fwdRow();
  const int* u = sub_.upRow();
  const float tx = sub_.pos.x + float((f[0] * 200 - u[0] * 200) >> 10);
  const float ty = sub_.pos.y + float((f[1] * 200 - u[1] * 200) >> 10);
  const float tz = sub_.pos.z + float((f[2] * 200 - u[2] * 200) >> 10);
  Vec3& p = flyer_.pos;
  p.x += float((int(tx - p.x) * 20) >> 9);
  p.y += float((int(ty - p.y) * 20) >> 9);
  p.z += float((int(tz - p.z) * 20) >> 9);
  const float dx = p.x - tx, dy = p.y - ty, dz = p.z - tz;
  if (std::sqrt(dx * dx + dy * dy + dz * dz) >= 200.0f) {
    // FUN_005414c0: lifted by the deepest ground penetration of its box corners (direction (0, 0, 1024))
    if (flyer_.model && terrain_) {
      const auto& ob = flyer_.model->ob;
      float pen = 0;
      for (int cx : {ob.minX, ob.maxX})
        for (int cz : {ob.minZ, ob.maxZ})
          pen = std::max(pen, groundHeight(p.x + float(cx), p.z + float(cz)) - (p.y + float(ob.minY)));
      p.y += pen;
    }
    return;
  }
  flyer_.on = false;
  const CatalogItem& item = *flyer_.item;
  size_t slot = 0;
  int b = -1;
  if (player_) {
    // FUN_00410310: the new object (FUN_00410910: template clone, goods FUN_0042d6b0 with fill 300 = param 15 of
    // FUN_0042a080, i.e. full for 1x1 and half for 2x1; damage 0 via vtable +0x170) first goes into an object of the
    // cargo that accepts it (goods vtable +0xE0 = FUN_0042dec0: same kind +0x34, same order flag +0xC8, fill sum <=
    // capacity - bay order), otherwise to a free place of its shape
    b = cargo::addCaught(*player_, catalog_, item);
  } else if (cargo_) {
    auto free = std::find(cargo_->begin(), cargo_->end(), -1);
    if (free != cargo_->end()) { *free = item.id; b = int(free - cargo_->begin()); }
  }
  if (b < 0) {
    // no place: 203 "Kein Platz" / 204 "in der Ladebucht" (3000 ms), FUN_00521ab0(type, .., 0, 1000, 0, 1): dropped
    // as a salvage object 100 cm below the SARAC
    message_ = catalog_.text(203) + "\n" + catalog_.text(204);
    nextMessageMs_ = 3000;
    Carcass c = flyer_.carcass ? flyer_.data : Carcass{flyer_.item, flyer_.model, {}, 0.0f, 0};
    c.key = nextCarcassKey_--;
    c.full = false;
    dropFromSub(c);
    return;
  }
  slot = size_t(b);
  if (flyer_.carcass && player_) {  // beacon: its data travel in the cargo attributes (cargo::beacon*)
    const Carcass& c = flyer_.data;
    if (c.beaconPoints >= 0) {
      cargo::sync(*player_);
      player_->cargoDamage[slot] = c.beaconPoints;
      player_->cargoPacked[slot] = c.beaconHome | (c.beaconBanned << 8);
    } else if (c.damage > 0) {  // dropped device keeps its damage (+0x28)
      cargo::sync(*player_);
      player_->cargoDamage[slot] = c.damage;
    }
  }
  // success: no message (FUN_00430ef0 refreshes an open cargo screen)
}

void World::updateHarvestAll() {
  // FUN_00536850 with DAT_00643cf0 != 0 (only while the beam is on, DAT_00643ccc)
  HarvestAll& h = harvestAll_;
  if (!beam_ || !h.hasCur || (h.phase != 1 && h.phase != 2)) return;
  Spawn s;
  if (collected_.count(h.cur) || !findSpawn(h.cur, s)) { h.hasCur = false; return; }  // FUN_00535650
  if (h.phase == 1) {
    // pull: d = object - point (FUN_00576028 before the step); < 300 -> BEEP, phase 2, DAT_00643cf4 = now, point =
    // object; else point += d * 40000 / 1000 >> 10 in x / z, y = ground (terrain vtable +0x6C)
    const Vec3 d = s.pos - h.point;
    if (std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z) < 300.0f) {
      playOwn(Sfx::Beep, 0.4f);
      h.phase = 2;
      h.start = clockMs_;
      h.point = s.pos;
      return;
    }
    h.point.x += float((int(d.x) * 40000 / 1000) >> 10);
    h.point.z += float((int(d.z) * 40000 / 1000) >> 10);
    h.point.y = groundHeight(h.point.x, h.point.z);
    return;
  }
  h.point = s.pos;  // 2: on the object (+0x54 = 1, DAT_00643cd8 = object), 1000 ms (0x3E9)
  if (clockMs_ - h.start < 1001) return;
  h.phase = 3;  // DAT_00643cf8 = 0
  h.hasCur = false;
  if (catchFits(*s.item)) startFlyer(s);  // FUN_00410310(.., 0, 1, 0): test without message
}

void World::updateCatch() {
  // FUN_00533d40: "Ernte alles" goes on or ends (FUN_00535430 / FUN_005355a0 with report), then the caught object,
  // then FUN_00536850 (beam on and DAT_00643cf0). Before: the player tick FUN_004b66a0 switches the beam off above
  // 4000 cm over the ground (+0x218, in_ECX[0x86]); the destruction FUN_004be760 does so too.
  if (beam_ && (destroyed() || (terrain_ && sub_.pos.y - groundHeight(sub_.pos.x, sub_.pos.z) > 4000.0f))) beam_ = false;
  if (harvestAll_.phase != 0 && !harvestAllNext()) stopHarvestAll(true);
  updateFlyer();
  if (beam_ && harvestAll_.phase != 0) updateHarvestAll();
}

std::string World::harvest(bool all) {
  if (all) {  // FUN_00460460 -> FUN_00535610: start (a started run ends the winch mode, FUN_00534cc0), or (running)
              // end without message
    if (harvestAll_.phase == 0) {
      if (harvestAllStart() && winch_) toggleWinch();
    }
    else stopHarvestAll(false);
    return "";
  }
  // FUN_00460180 with the beam on: "Ernte alles" running -> 576 (3000 ms); else FUN_00537e60(1, 1, 1)
  if (!beam_) return "";
  if (harvestAll_.phase != 0) {
    message_ = catalog_.text(576);
    nextMessageMs_ = 3000;
    return "";
  }
  if (flyer_.on) return "";  // DAT_0064ea88: one object at a time
  playOwn(Sfx::Beep, 0.4f);  // FUN_00459590 at the player
  // objects of the cell list at the beam point (FUN_0054b470 / FUN_0054b4e0, FUN_004b0f80) of the classes 1, 2, 4..10;
  // FUN_00410310(.., 0, 1, 1) tests each: no place -> 203 / 204 (3000 ms); the first that fits flies (the remembered
  // list +0x6C stays empty: nothing writes it, so the first fitting object is taken)
  std::vector<Spawn> sp;
  spawnsNear(sp, 2);
  for (const Spawn& s : sp) {
    if (!beamCatchable(s)) continue;
    if (!catchFits(*s.item)) {
      message_ = catalog_.text(203) + "\n" + catalog_.text(204);
      nextMessageMs_ = 3000;
      continue;
    }
    startFlyer(s);
    return "";
  }
  return "";
}

bool World::nearestSpawn(Vec3& pos) const {
  std::vector<Spawn> sp;
  spawnsNear(sp, 3);
  float best = 1e30f;
  for (const Spawn& s : sp) {
    const Vec3 d = s.pos - sub_.pos;
    const float dd = d.x * d.x + d.y * d.y + d.z * d.z;
    if (dd < best) { best = dd; pos = s.pos; }
  }
  return best < 1e30f;
}

void World::teleportSub(Vec3 p) {
  sub_.pos = p;
  updateCamera();
}

std::string World::beamInfo(const OwnTexts& t) const {
  if (!beam_) return "";
  std::vector<Spawn> sp;
  spawnsNear(sp, 2);
  const Spawn* bs = nullptr;
  for (const Spawn& s : sp)
    if (beamCatchable(s)) { bs = &s; break; }
  Vec3 p;
  if (!beamPoint(p)) return t.get("hint.beam.view");
  if (!bs) return t.get("hint.beam.none");  // own hint line (A03)
  const Vec3 d = bs->pos - sub_.pos;
  return t.get("hint.beam.target",
               {bs->item->name, std::to_string(std::lround(std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z) / 100))});
}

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

RemoteReport World::ownReport() const {
  RemoteReport r;
  r.pos = sub_.pos;
  r.vel = sub_.velocity();
  r.yaw = sub_.yaw;
  r.pitch = sub_.pitch;
  r.roll = sub_.roll;
  r.shipClass = shipClass_;
  r.noise = sensorValues().noise;  // Net_BuildOwnStatus: +0x178
  r.quiet = artFlags_.sonar;       // byte +0x12 bit 0: +0x400 (sonar artifact)
  r.jammer = jamming_;             // byte +0x14 bit 7: DAT_00603b60 != 0
  r.dockDevice = dockDevice_;      // bit 6: +0x28C
  r.capsule = inCapsule();         // bit 7: +0x388
  r.throttle = sub_.throttlePercent() != 0;  // byte +0x10 bits 0..6: +0x15C + 10
  r.throttlePct = sub_.throttlePercent();    // v47: the value itself, as the original sends it
  r.light = lightMode_;                      // +0x210 (energy 0.1 / 0.05 / 0 per minute)
  r.silent = silentRunning_;                 // v48: the server computes the noise (sensor_rules.h)
  r.relief = reliefActive();
  r.autopilot = autopilot_;                  // v50: the server's crash check
  r.towedBy = towedBy_;            // byte +0x10 bit 7 and +0x1D: the tower's station (+0x1BC +0x20E)
  // the other artifact bits (+0x404..+0x41C), the damper (+7 bit 28) and the engines (+0x19C)
  r.sight = artFlags_.sight;
  r.copy = artFlags_.copy;
  r.shield = artFlags_.shield;
  r.blind = artFlags_.blind;
  r.chaff = artFlags_.chaff;
  r.damper = artFlags_.damper;
  r.engine = sub_.engines;
  r.turning = sub_.turning;  // Player +0x1A8 (FUN_004bda90) -> proxy +0x1A8: turning sound code 4 at the others
  r.guns = gunCities();  // byte +0x13 bits 4..7: +0x17C..+0x188 (FUN_004c39f0), +0x18C is set by the receiver
  // Movers_Tick -> vtable +0x5C Weapon_NetStepInfo FUN_00521820: every own moving weapon with a type number, at most
  // 12 (FUN_004ab140 refuses the rest: "Too many weapons in stepInfo packet")
  const auto add = [&](uint8_t type, uint8_t id, const Vec3& p, const Vec3& d, int sp, int mx, float roll = 0) {
    if (r.weapons.size() < kMaxWeaponSteps) r.weapons.push_back({type, id, p, d, sp, mx, roll});
  };
  // the entry carries the rows +0x80 / +0x98 (FUN_00576097); the side row as its turn about the direction
  for (const Torpedo& t : torpedoes_)
    if (t.netId && t.police < 0)
      add(t.netType, t.netId, t.pos, t.dir, t.speed, t.maxSpeed,
          t.rows ? rollOfRows(t.dir, Vec3{float(t.sI[0]), float(t.sI[1]), float(t.sI[2])} * (1.0f / 1024)) : 0.0f);
  if (net_ && net_->netId)  // package 0x0E (FUN_005235d0) in flight, then the net 0x0F (FUN_00523b00); **assumption** A215
    add(net_->phase < 0 ? 0x0E : 0x0F, net_->netId, net_->pos, net_->dir, net_->phase < 0 ? net_->speed : 0,
        net_->phase < 0 ? net_->maxSpeed : 0);
  // the kingpin (vtable +0x5C FUN_00525a50 -> Net_StatusAddKingpin, entry 0xFF): the tow target DAT_00643994 +0x20E
  if (kingpin_.on && kingpin_.netId) {
    KingpinStep k;
    k.id = kingpin_.netId;
    k.target = towTarget_;
    k.speed = kingpin_.speed;
    k.dist = kingpin_.dist;
    for (int i = 0; i < 3; ++i) {
      k.fwd[i] = kingpin_.dir[i];
      k.side[i] = kingpin_.side[i];
    }
    r.kingpin = k;
  }
  return r;
}

// Copies of foreign weapons (FUN_004a28a0 loop over the stepInfo entries): found by station, type and running number
// (FUN_00533b60) or created (FUN_00534fa0); position and direction from the entry, the time since the report is caught
// up with the copy's own ticks (Movers_Tick: now - report time, at most 3000 ms), +0xBC(0) shows it again. A copy missing
// from a newer report keeps flying (FUN_004a28a0 removes none) until 0x0F (remoteWeaponEnded) or its owner is gone (0x01;
// OpenSARAC: the owner no longer reports). Own (A215): kCopyLostMs without an entry ends it as well.
void World::ownerLeft(uint16_t station) {
  std::erase_if(weaponCopies_, [&](const WeaponCopy& c) {
    if (c.station != station) return false;
    explodeCopy(c, c.pos);
    return true;
  });
  std::erase_if(kingpinCopies_, [&](const KingpinCopy& c) { return c.station == station; });
  weaponNet_.erase(station);
}

void World::clearRemoteWeapons() {
  weaponCopies_.clear();
  kingpinCopies_.clear();
  weaponNet_.clear();
}

void World::syncRemoteWeapons(const std::vector<RemoteWeapons>& reports) {
  // A215: an owner who only stopped reporting (out of sight, 4000 ms without a report - A209) is no 0x01:
  // his copies fly on until their 0x0F (relayed to every receiver of their entries), and one without entries for
  // kCopyLostMs ends silently; the explosion belongs to ownerLeft
  std::erase_if(weaponCopies_, [&](const WeaponCopy& c) { return clockMs_ - c.seenMs > kCopyLostMs; });
  std::erase_if(kingpinCopies_, [&](const KingpinCopy& c) {
    return std::none_of(reports.begin(), reports.end(), [&](const RemoteWeapons& r) { return r.station == c.station; });
  });
  for (auto it = weaponNet_.begin(); it != weaponNet_.end();)
    it = std::any_of(reports.begin(), reports.end(), [&](const RemoteWeapons& r) { return r.station == it->first; })
             ? std::next(it)
             : weaponNet_.erase(it);
  for (const RemoteWeapons& r : reports) {
    auto [nt, fresh] = weaponNet_.try_emplace(r.station, r.netTime);
    if (!fresh && r.netTime <= nt->second) continue;
    nt->second = r.netTime;
    for (const WeaponStep& s : r.steps) {
      auto c = std::find_if(weaponCopies_.begin(), weaponCopies_.end(), [&](const WeaponCopy& w) {
        return w.station == r.station && w.type == s.type && w.id == s.id;
      });
      if (c == weaponCopies_.end()) {
        WeaponCopy w;
        w.station = r.station;
        w.type = s.type;
        w.id = s.id;
        // FUN_00534fa0: torpedo.ob (1, 0x13), heavy.ob (2), harpoon.ob (3), packnet.ob (0x0E), net.ob (0x0F)
        w.model = model(s.type == 2 ? "object\\weapon\\heavtorp\\heavy.ob"
                        : s.type == 3 ? "object\\weapon\\harpoon\\harpoon.ob"
                        : s.type == 0x0E ? "object\\weapon\\net\\packnet.ob"
                        : s.type == 0x0F ? "object\\weapon\\net\\net.ob"
                                         : "object\\weapon\\torpedo\\torpedo.ob");
        for (const LaunchMark& lm : launchMarks_)
          if (lm.station == w.station && lm.type == w.type && lm.id == w.id) {
            w.launched = true;
            w.aimed = lm.aimed;
            w.stealth = lm.stealth;
          }
        // A215: the package copy FUN_0052a0e0 starts with +0x154 = 0 (FUN_00525b40) and +0x158 = 2000;
        // FUN_004a28a0 never sets its speed, so the reported values do not reach it
        if (w.type == 0x0E) {
          w.speed = 0;
          w.maxSpeed = kPackageCopyMaxSpeed;
        }
        weaponCopies_.push_back(w);
        c = weaponCopies_.end() - 1;
      }
      c->pos = s.pos;
      c->dir = s.dir;
      c->roll = s.roll;  // the side row +0x98 of the entry (FUN_004a28a0)
      if (c->type != 0x0E) {
        c->speed = s.speed;
        c->maxSpeed = s.maxSpeed;
      }
      c->hidden = false;
      c->seenMs = clockMs_;
      bool alive = true;
      for (int ms = std::min(r.ageMs, 3000); alive && ms >= 20; ms -= 20) alive = weaponCopyTick(*c);
      if (!alive) weaponCopies_.erase(c);
    }
    // entry 0xFF (FUN_004a28a0 at 0x4a2a28): the copy of the owner's kingpin found (FUN_00533b60(0x4E29)) or made
    // (FUN_00529030 with the distance); speed, distance, rows +0x80 / +0x98 (+0x8C = their cross product, FUN_00553370),
    // tow target +0x230, then placed (FUN_005290e0)
    auto kc = std::find_if(kingpinCopies_.begin(), kingpinCopies_.end(),
                           [&](const KingpinCopy& k) { return k.station == r.station; });
    if (!r.kingpin) {
      if (kc != kingpinCopies_.end()) kingpinCopies_.erase(kc);
      continue;
    }
    if (kc == kingpinCopies_.end() || kc->id != r.kingpin->id) {
      if (kc != kingpinCopies_.end()) kingpinCopies_.erase(kc);
      if (!kingpinModel_) kingpinModel_ = model("object\\weapon\\kingpin\\kingpin.ob");
      KingpinCopy k;
      k.station = r.station;
      k.moves = newMoves(kingpinModel_);
      kingpinCopies_.push_back(k);
      kc = kingpinCopies_.end() - 1;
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
    for (int ms = std::min(r.ageMs, 3000); ms >= 20; ms -= 20) kingpinCopyTick(*kc);
    kingpinCopyPlace(*kc);
  }
}

// FUN_00553370: n(a x b), 1024 long
void World::crossNormalized(const int a[3], const int b[3], int out[3]) {
  const double c[3] = {double(a[1]) * b[2] - double(a[2]) * b[1], double(a[2]) * b[0] - double(a[0]) * b[2],
                       double(a[0]) * b[1] - double(a[1]) * b[0]};
  const double l = std::sqrt(c[0] * c[0] + c[1] * c[1] + c[2] * c[2]);
  for (int i = 0; i < 3; ++i) out[i] = l > 0 ? int(std::lround(c[i] * 1024 / l)) : 0;
}

// FUN_00529330 without a tow target: speed +-5 (DAT_005daddc) up to +-1000 (+0x158, the sign kept), distance += mean
// speed * 20 / 1000, then placed. The original never removes a copy here (the owner's report does).
void World::kingpinCopyTick(KingpinCopy& k) {
  if (k.target) return;  // hanging at the tow target: placed only
  const int v = k.speed;
  if (v > 0 && v < 1000) k.speed = std::min(1000, v + 5);
  else if (v < 0 && v > -1000) k.speed = std::max(-1000, v - 5);
  k.dist += ((k.speed + v) / 2) * 20 / 1000;
}

// FUN_005290e0: position = owner - up * distance >> 10. With a tow target (FUN_00529330): on top of the target (its up
// row * (box top +0xC0 + 50 + kingpin +0xC4) >> 10), the rows turned towards the owner (+0x8C = n(owner - kingpin),
// FUN_00553370 for the others), distance = |owner - kingpin|; the own SARAC as the target only while the speed is 0.
// The cable: MovedThing 1 to distance - box top - 200.
void World::kingpinCopyPlace(KingpinCopy& k) {
  const RemoteSubs::View* owner = nullptr;
  for (const RemoteSubs::View& v : remote_)
    if (v.station == k.station) owner = &v;
  k.shown = owner != nullptr;
  if (!owner) return;
  const int o[3] = {int(owner->pos.x), int(owner->pos.y), int(owner->pos.z)};
  bool hanging = false;
  if (k.target) {
    int tp[3], tup[3], top = 0;
    bool found = false;
    if (k.target == ownStation_ && k.speed == 0) {
      const int* u = sub_.upRow();
      for (int i = 0; i < 3; ++i) { tp[i] = int((&sub_.pos.x)[i]); tup[i] = u[i]; }
      if (const Model* m = remoteModel(shipClass_)) top = m->ob.maxY;
      found = true;
    } else if (k.target != ownStation_) {
      for (const RemoteSubs::View& v : remote_)
        if (v.station == k.target) {
          int sd[3], fw[3];
          subAxesRad(v.yaw, v.pitch, v.roll, sd, tup, fw);
          for (int i = 0; i < 3; ++i) tp[i] = int((&v.pos.x)[i]);
          if (const Model* m = remoteModel(v.shipClass)) top = m->ob.maxY;
          found = true;
        }
    }
    if (found) {
      const int h = top + 50 + (kingpinModel_ ? kingpinModel_->ob.minY : 0);
      for (int i = 0; i < 3; ++i) (&k.pos.x)[i] = float(tp[i] + ((tup[i] * h) >> 10));
      const double d[3] = {o[0] - double(k.pos.x), o[1] - double(k.pos.y), o[2] - double(k.pos.z)};
      const double l = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
      if (l > 0) {
        for (int i = 0; i < 3; ++i) k.up[i] = int(std::lround(d[i] * 1024 / l));
        crossNormalized(k.up, k.fwd, k.side);
        crossNormalized(k.side, k.up, k.fwd);
      }
      k.dist = int(l);
      hanging = true;
    }
  }
  if (!hanging)
    for (int i = 0; i < 3; ++i) (&k.pos.x)[i] = float(o[i] - ((k.up[i] * k.dist) >> 10));
  if (k.moves && kingpinModel_)
    k.moves->set(kingpinModel_->ob, 1, k.dist - kingpinModel_->ob.maxY - 200, 0, 0, uint32_t(clockMs_));
}

// FUN_0052a550 (20 ms, asm checked with the decompile): without the owner's proxy (DAT_00641808[station - 1]) nothing;
// first tick: +0x234 = |net - (owner + forward * 500 >> 10 - up * 100 >> 10)|; phase 0: 500 ms, then the rings unfold
// (phase 1, t = 0); phase 1: t += 20, after 4000 ms phase 2; phase 2: speed += 40 up to 1000, distance -= speed * 20 /
// 1000, below 301 -> 300 and phase 3 (t = 0); phase 3: folding, at 3500 ms phase 4 (radius 0). The same numbers as the
// own net (updateNet); the copy only shows the net, its place still comes from the owner's reports.
void World::netCopyPhase(WeaponCopy& c) const {
  const RemoteSubs::View* o = nullptr;
  for (const RemoteSubs::View& v : remote_)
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
        c.netT += 20;
      }
      break;
    case 1:
      c.netT += 20;
      if (c.netT > 4000) c.netPhase = 2;
      break;
    case 2:
      if (c.netSpeed < 1000) c.netSpeed += 40;  // +0x158 = 1000 (FUN_0052a4a0)
      c.netDist += -c.netSpeed * 20 / 1000;
      if (c.netDist < 301) {
        c.netDist = 300;
        c.netT = 0;
        c.netPhase = 3;
      }
      break;
    case 3:
      if (c.netT == 3500) c.netPhase = 4;
      c.netT += 20;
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
bool World::weaponCopyTick(WeaponCopy& c) {
  if (c.type == 0x0E) {
    const RemoteSubs::View* o = nullptr;
    for (const RemoteSubs::View& v : remote_)
      if (v.station == c.station) o = &v;
    if (!o) return false;
    if (c.speed < c.maxSpeed) c.speed += 40;
    c.pkgDist += c.speed * 20 / 1000;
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
  if (c.type == 0x0F) netCopyPhase(c);
  int v = c.speed;
  if (c.speed < c.maxSpeed) {
    c.speed = std::min(c.maxSpeed, c.speed + (c.type == 3 ? 40 : 10));
    v = (c.speed + v) / 2;
  }
  c.pos = c.pos + c.dir * float(v * 20 / 1000);
  if (!c.hidden && weaponCopyTouches(c)) c.hidden = true;
  if ((c.type == 1 || c.type == 2 || c.type == 0x13) && (c.bubbleMs += 20) > 99) {
    if (!c.hidden) {
      const int back = (c.model ? c.model->ob.minZ : 0) - 100;
      const int d[3] = {int(std::lround(c.dir.x * 1024)), int(std::lround(c.dir.y * 1024)),
                        int(std::lround(c.dir.z * 1024))};
      const Vec3 at{float(int(c.pos.x) + ((d[0] * back) >> 10)), float(int(c.pos.y) + ((d[1] * back) >> 10)),
                    float(int(c.pos.z) + ((d[2] * back) >> 10))};
      if (Effect* e = spawnEffect("OBJECT\\CLOUD\\CLOUD.BI", at, 200, 70)) {
        e->maxSpeed = 500;
        e->inc = (500 * 20) / std::max(1, int(e->anim->frames.size()) * 200);
      }
      ++copyBubbles_;
    }
    c.bubbleMs = 0;
  }
  return true;
}

// FUN_00529840 with +0x146 = 0 (0x0F FUN_004a3290 or the owner's 0x01 FUN_004a33c0): expl.bi, blexpl.bi for the shock
// torpedo (+0x230); harpoon, package and net copies end without one
void World::explodeCopy(const WeaponCopy& c, const Vec3& at) {
  if (c.type == 1 || c.type == 2 || c.type == 0x13) {
    spawnEffect(c.type == 0x13 ? "OBJECT\\EXPL\\BLEXPL.BI" : "OBJECT\\EXPL\\EXPL.BI", at);
    ++copyExplosions_;
  }
}

// FUN_0054a240 for a copy: the solid objects (statics, ground objects, debris, police boats, transport ships - as for
// the own torpedoes, insideObject), animals, the own SARAC and every foreign SARAC except the owner's proxy.
// A215: a copy is a mover of type 4 (vtable +0xC = FUN_00403240 returns 4), so FUN_00529840 tests its ten box points
// as for a SARAC (asm 0x54a30a..: the corners of the box +0xB8..+0xCC along the rows +0x98 / +0x8C / +0x80, the nose
// +0xC8 and the position); the rows of a copy are those it is drawn with (dir and the horizontal side, A215)
void World::rowsFromRoll(const Vec3& f, float roll, Vec3& side, Vec3& up) {
  const float sl = std::sqrt(f.z * f.z + f.x * f.x);
  const Vec3 hs = sl > 0 ? Vec3{f.z / sl, 0, -f.x / sl} : Vec3{1, 0, 0};  // horizontal side
  const Vec3 hu{f.y * hs.z - f.z * hs.y, f.z * hs.x - f.x * hs.z, f.x * hs.y - f.y * hs.x};
  const float c = std::cos(roll), s = std::sin(roll);
  side = hs * c + hu * s;
  up = Vec3{f.y * side.z - f.z * side.y, f.z * side.x - f.x * side.z, f.x * side.y - f.y * side.x};
}

float World::rollOfRows(const Vec3& f, const Vec3& side) {
  Vec3 hs, hu;
  rowsFromRoll(f, 0, hs, hu);
  return std::atan2(side.x * hu.x + side.y * hu.y + side.z * hu.z, side.x * hs.x + side.y * hs.y + side.z * hs.z);
}

int World::moverBoxPoints(const Model* m, const Vec3& pos, const Vec3& f, const Vec3& sd, const Vec3& up, Vec3 out[10]) {
  if (!m) return torpedo_sim::boxPoints(nullptr, pos, f, sd, up, out);
  const ObModel& b = m->ob;
  const int box[6] = {int(b.maxX), int(b.minX), int(b.maxY), int(b.minY), int(b.maxZ), int(b.minZ)};
  return torpedo_sim::boxPoints(box, pos, f, sd, up, out);  // shared
}

bool World::weaponCopyTouches(const WeaponCopy& c) {
  Vec3 pt[10], sd, up;
  rowsFromRoll(c.dir, c.roll, sd, up);  // the side row of the entry (+0x98, FUN_004a28a0)
  const int n = moverBoxPoints(c.model, c.pos, c.dir, sd, up, pt);
  const int radius = c.model ? c.model->ob.radius : 0;
  for (int k = 0; k < n; ++k) {
    const Vec3& p = pt[k];
    if (!destroyed() && sub_.insideBox(p)) return true;
    if (insideObject(p, radius) || insideAnimal(p)) return true;
    for (const RemoteSubs::View& v : remote_) {
      if (v.station == c.station) continue;
      const Model* m = remoteModel(v.shipClass);
      if (!m) continue;
      const ObModel& ob = m->ob;
      const Vec3 d = p - v.pos;
      if (std::fabs(d.x) + std::fabs(d.y) + std::fabs(d.z) > float(ob.radius * 2)) continue;
      const RamBody body = remoteBody(v);
      const int pi[3] = {int(p.x), int(p.y), int(p.z)};
      int l[3];
      body.local(pi, l);
      if (ramBoxTest(body, l, !ob.boxes.empty(), ob.boxes.empty() || ob.inBoxList(l[0], l[1], l[2]))) return true;
    }
  }
  return false;
}

uint8_t World::launcherNetType(int ammoType) {
  switch (ammoType) {
    case 2: return 0x13;
    case 4: return 2;
    case 6: return 3;
    default: return 1;
  }
}

void World::updateWeaponCopies() {
  std::erase_if(weaponCopies_, [&](WeaponCopy& c) { return !weaponCopyTick(c); });
  for (KingpinCopy& k : kingpinCopies_) {
    kingpinCopyTick(k);
    kingpinCopyPlace(k);
  }
}

// FUN_004a3290: copy found (or made) by type and number, removed, and with +0x146 = 0 its next tick shows the
// explosion at the reported place: expl.bi (lowexpl.bi without the graphics option), the second torpedo kind blexpl.bi
// 0xAE received (FUN_004a9040): the shooter's torpedo copy (FUN_00529b90) warns (+0x98) and, aimed at the own station
// (+0x244), raises the guided-torpedo warning (+0x9C). The copy is not guided at the receiver either (A267):
// vtable 0x595564 +0x14 FUN_00529de0 holds it at the shooter's proxy for DAT_005dadd0 = 1000 ms (+0x24C), then
// FUN_00529840 runs it straight on (+10 per tick up to +0x158, FUN_004b07d0) - new places only from the shooter's
// stepInfo entries, as weaponCopyTick. Own: the copy itself comes from SubState.weapons; a mark waits up to 3000 ms.
void World::launcherShotFrom(uint16_t station, uint8_t type, uint8_t id, bool atMe, bool stealth) {
  std::erase_if(launchMarks_, [&](const LaunchMark& m) { return clockMs_ - m.ms > 3000.0; });
  bool found = false;
  for (WeaponCopy& c : weaponCopies_)
    if (c.station == station && c.type == type && c.id == id) {
      c.launched = true;
      c.aimed = atMe;
      c.stealth = stealth;
      found = true;
    }
  if (!found) launchMarks_.push_back({station, type, id, atMe, stealth, clockMs_});
}

void World::applyDeposit(int kind, uint32_t id, int itemId, const Vec3& pos, int beaconPoints, int beaconHome) {
  if (kind == 1) {
    for (const Carcass& c : carcasses_)
      if (c.deposit == id && !collected_.count(c.key)) {
        collected_.insert(c.key);
        return;
      }
    const Carcass* best = nullptr;
    float bestD = kDepositMatch;
    for (const Carcass& c : carcasses_) {
      if (c.deposit != 0 || collected_.count(c.key) || !c.item || c.item->id != itemId) continue;
      const float d = std::hypot(c.pos.x - pos.x, c.pos.z - pos.z);
      if (d <= bestD) { bestD = d; best = &c; }
    }
    if (best) collected_.insert(best->key);
    return;
  }
  for (const Carcass& c : carcasses_)
    if (c.deposit == id) return;
  const CatalogItem* it = catalog_.find(itemId);
  if (!it) return;
  Carcass c{it, model(it->model), pos, 0.0f, nextCarcassKey_--};
  c.deposit = id;
  if (cargo::isBeacon(*it) && beaconPoints >= 0) {  // caught, its data go into the cargo (collect)
    c.beaconPoints = beaconPoints;
    c.beaconHome = beaconHome & 0xFF;
    c.beaconBanned = beaconHome >> 8;
  }
  dropFrom(c, {pos.x, pos.y + 100, pos.z}, {0, 0, 1024}, 0, 0, 0, 0, true);
}

// only the torpedo copies (FUN_00529840: +0x146 = 0 -> FUN_00549140(this, 1), explosion) explode; harpoon
// (FUN_00528e70), package (FUN_0052a140) and net copies end silently (return 0). The mines near the end point are the
// server's (A216): it triggers them once when it accepts the end.
void World::remoteWeaponEnded(uint16_t station, uint8_t type, uint8_t id, const Vec3& pos) {
  std::erase_if(weaponCopies_, [&](const WeaponCopy& c) { return c.station == station && c.type == type && c.id == id; });
  WeaponCopy c;
  c.type = type;
  explodeCopy(c, pos);
}

void World::applyServerMines(const std::vector<ServerMine>& list) {
  for (const ServerMine& m : list) serverMines_[m.id] = m;
}

// the server's 0x0F counterpart for mines (FUN_004a3290 mine branch): explosion picture and sound, mine removed
void World::serverMineGone(uint32_t id, const Vec3& pos, bool exploded) {
  serverMines_.erase(id);
  if (!exploded) return;
  // FUN_0046d790 type 4 with the mine (DAT_0064ea9c): 0x98 per boat in reach (FUN_00533320 bands)
  if (netRefineries_)
    for (const PoliceBoat& b : police_.boats()) {
      if (!b.active || b.state == 4) continue;
      const Vec3 d = b.pos - pos;
      const float dist = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z) - policeRadius_;
      if (dist > 1000) continue;
      policeNet_.push_back({5, b.city + 1, b.n, 0, 0, dist <= 0 ? 0 : dist <= 500 ? 1 : 2, id, b.pos, b.dir});
    }
  if (mixer_) playAt(Sfx::Blow, pos, 1.0f);
  spawnEffect("OBJECT\\EXPL\\EXPL.BI", pos);
}

void World::drawWeaponCopies() {
  if (kingpinModel_)
    for (const KingpinCopy& k : kingpinCopies_) {  // the foreign kingpin with its cable, as the own one
      if (!k.shown) continue;
      Instance in{kingpinModel_, k.pos, 1, 0, 0, 1};
      in.full = true;
      in.ax = Vec3{float(k.side[0]), float(k.side[1]), float(k.side[2])} * (1.0f / 1024);
      in.ay = Vec3{float(k.up[0]), float(k.up[1]), float(k.up[2])} * (1.0f / 1024);
      in.az = Vec3{float(k.fwd[0]), float(k.fwd[1]), float(k.fwd[2])} * (1.0f / 1024);
      in.moves = k.moves;
      drawInstance(in);
    }
  for (const WeaponCopy& c : weaponCopies_) {
    if (c.hidden || !c.model) continue;
    const Vec3 d = c.type == 0x0F ? c.dir * -1.0f : c.dir;  // the open net points back
    Instance in{c.model, c.pos, 1, 0, 0, 1};
    in.full = true;
    in.az = d;
    rowsFromRoll(d, c.roll, in.ax, in.ay);  // rows of the entry
    drawInstance(in);
  }
}

const World::Model* World::remoteModel(int shipClass) {
  auto [it, isNew] = remoteModels_.try_emplace(shipClass, nullptr);
  if (isNew) {
    const std::string file = shipClass >= 0 && size_t(shipClass) < classes_.size() &&
                                     !classes_[size_t(shipClass)].model.empty()
                                 ? classes_[size_t(shipClass)].model
                                 : "object\\sarac\\yellow\\sarac.ob";
    it->second = model(file);
  }
  return it->second;
}

// a foreign SARAC as a collision body (game/ram_sim.h): reported position, rows from the angles, model box and radius,
// its docking device (+0x274) and the DockingCoord.z of its class
RamBody World::remoteBody(const RemoteSubs::View& v) {
  RamBody b;
  b.pos[0] = int(v.pos.x);
  b.pos[1] = int(v.pos.y);
  b.pos[2] = int(v.pos.z);
  subAxesRad(v.yaw, v.pitch, v.roll, b.side, b.up, b.fwd);
  if (const Model* m = remoteModel(v.shipClass)) {
    b.box = {m->ob.maxX, m->ob.minX, m->ob.maxY, m->ob.minY, m->ob.maxZ, m->ob.minZ};
    b.radius = m->ob.radius;
  }
  b.dockOut = v.dockDevice;
  b.dockZ = v.shipClass >= 0 && size_t(v.shipClass) < classes_.size() ? classes_[size_t(v.shipClass)].dockingCoord[2]
                                                                      : sub_.shipClass().dockingCoord[2];
  return b;
}

// FUN_0054a240 -> proxy vtable +0x1C NetSub_BoxTest FUN_00526e60: Manhattan pre-test (FUN_0054a240), then the point in
// the proxy's frame (rows +0x98 / +0x8C / +0x80) inside the model box - with the docking device out reaching to
// DockingCoord.z - and its box list (FUN_004b1550), else the nose box (ram_sim.h ramBoxTest)
int World::remoteSolidAt(const Vec3& p) {
  for (size_t i = 0; i < remote_.size(); ++i) {
    const RemoteSubs::View& v = remote_[i];
    // **assumption** A223: the towed SARAC and the tower are not obstacles of each other (it hangs 400 below)
    if (v.station && (v.station == towing_ || v.station == towedBy_)) continue;
    const Model* m = remoteModel(v.shipClass);
    if (!m) continue;
    const ObModel& ob = m->ob;
    const Vec3 d = p - v.pos;
    if (std::fabs(d.x) + std::fabs(d.y) + std::fabs(d.z) > float((ob.radius + sub_.radius()) * 2)) continue;
    const RamBody b = remoteBody(v);
    const int pi[3] = {int(p.x), int(p.y), int(p.z)};
    int l[3];
    b.local(pi, l);
    if (ramBoxTest(b, l, !ob.boxes.empty(), ob.boxes.empty() || ob.inBoxList(l[0], l[1], l[2]))) return int(i);
  }
  return -1;
}

World::RamContact World::ramContact(int idx, int point) const {
  RamContact c;
  c.idx = idx;
  c.point = point;
  c.speed = int(sub_.speed);
  c.pos[0] = int(sub_.pos.x);
  c.pos[1] = int(sub_.pos.y);
  c.pos[2] = int(sub_.pos.z);
  for (int k = 0; k < 3; ++k) c.fwd[k] = sub_.fwdRow()[k];
  return c;
}

// own damage like the hit loop: FUN_004bf7b0 -> FUN_00410f60 (type 10), the shooter (a rammed station) is reported when
// it destroys the SARAC
void World::ownHit(int amount, int part, bool ground, uint16_t shooter) {
  const bool was = destroyed();
  lastRemoteHit_ = shooter;
  // A292: online the collision damage goes to the server's damage book too - source 2 object, 3 own ram
  // damage (ref = the rammed station), 4 ground
  if (ship_ && netDepth_ && !was && !inCapsule() && !invulnerable_ && amount > 0)
    envHits_.push_back({ground ? 4 : shooter ? 3 : 2, shooter & 0xFF, 10, part, amount});
  if (ship_) damageShip(amount, part);
  char buf[128];
  std::snprintf(buf, sizeof buf, "%s: Schaden %d - H\xFCllenschaden %d%%", ground ? "Grundber\xFChrung" : "Kollision",
                amount, ship_ ? ship_->hullPercent() : 0);
  message_ = buf;
  if (!was && destroyed()) startCapsule(false);
  lastRemoteHit_ = 0;
}

// FUN_004b66a0 0x4b7552..0x4b7a46 with a foreign SARAC (type 0x4E22, a mover) as the hit object:
//  - impact = |own speed * own forward - its speed * its forward| >> 10 (its speed = |reported velocity|), its face
//    (proxy vtable +0x44 NetSub_HitFace) and its damage FUN_004bf6b0(impact, face);
//  - the same station again within 3000 ms (+0x45C / +0x460): no damage on either side;
//  - test points 1/3/5/7/8/9 (DAT_006449e0): no damage for it, its front face, both docking devices out and not docked
//    (+0x290 == 0) -> docking to it (FUN_004c0330) instead of the own damage; otherwise own damage FUN_004bf6b0(impact,
//    1) with it as the shooter (vtable +0x48(station, 10, ..)); points 0/2/4/6 the same with mode 2;
//  - its damage through proxy vtable +0x48 (NetSub_TakeDamage -> Net_QueueDamage, type 10, the face as the zone).
//  - towing with the SARAC hooked (+0x394 / +0x398): the own damage of the points 0 / 1 / 4 / 5 goes to the towed one.
void World::processRams() {
  std::vector<RamContact> list;
  list.swap(ramContacts_);
  for (const RamContact& c : list) {
    if (c.idx < 0 || size_t(c.idx) >= remote_.size()) continue;
    const RemoteSubs::View& v = remote_[size_t(c.idx)];
    const RamBody b = remoteBody(v);
    const int vel[3] = {int(v.vel.x), int(v.vel.y), int(v.vel.z)};
    const int impact = ramImpact(c.speed, c.fwd, netSpeed(vel), b.fwd);
    const int face = ramFace(b, c.pos, c.fwd);
    const int other = impactDamage(impact, face);
    bool open = true;  // iStack_320
    if (v.station == lastRamStation_ && clockMs_ - lastRamMs_ < 3000) {
      open = false;
    } else {
      lastRamStation_ = v.station;
      lastRamMs_ = clockMs_;
    }
    const bool even = c.point < 8 && c.point % 2 == 0;
    bool dock = false;
    if (!even && other == 0 && face == 1 && dockDevice_ && pdState_ == 0 && v.dockDevice) {
      dock = true;
    } else {
      const int own = impactDamage(impact, even ? 2 : 1);
      const int towed = towRedirect(c.point);
      if (own > 0 && open && towed >= 0) hitRemote(size_t(towed), own, 10, 0, even ? 2 : 1);
      else if (own > 0 && open) ownHit(own, even ? 2 : 1, false, v.station);
    }
    if (other > 0 && open) hitRemote(size_t(c.idx), other, 10, 0, face);
    if (dock && !destroyed()) playerDockStart(size_t(c.idx));
  }
}

// FUN_004c0330 (Player_DockToPlayer): only while its docking device is out (+0x274); engines stopped (FUN_004bc9f0),
// +0x290 = 1, +0x298 = 3000, then 0x1C to it with its pose nose to nose (ram_sim.h dockPose)
void World::playerDockStart(size_t idx) {
  if (idx >= remote_.size() || !remote_[idx].dockDevice) return;
  const RemoteSubs::View& v = remote_[idx];
  sub_.halt();
  pdState_ = 1;
  pdWaitMs_ = 3000;
  const int pos[3] = {int(sub_.pos.x), int(sub_.pos.y), int(sub_.pos.z)};
  const std::array<int, 3> otherDc = v.shipClass >= 0 && size_t(v.shipClass) < classes_.size()
                                         ? classes_[size_t(v.shipClass)].dockingCoord
                                         : sub_.shipClass().dockingCoord;
  DockMessage m;
  m.kind = 0;
  m.station = v.station;
  m.pose = dockPose(pos, sub_.sideRow(), sub_.upRow(), sub_.fwdRow(), sub_.shipClass().dockingCoord, otherDc);
  dockOut_.push_back(m);
}

// FUN_004c06e0: undocked - the open dialog closes, 0xB8 to the partner while its proxy exists, +0x290 / +0x294 = 0
void World::playerUndock() {
  if (pdPartner_) {
    for (const RemoteSubs::View& v : remote_)
      if (v.station == pdPartner_) {
        dockOut_.push_back({2, pdPartner_, {}});
        break;
      }
  }
  pdState_ = 0;
  pdPartner_ = 0;
  trade_.close();  // event 0x15: the trade dialog closes with the undocking (FUN_004c06e0)
}

// the integer frame (forward, up) as the Submarine's angles (as dockTick): side = n(up x forward) (FUN_00553370)
void World::setSubFrame(const int fwd[3], const int up[3]) {
  const double fxv = fwd[0], fyv = fwd[1], fzv = fwd[2];
  const double yaw = std::atan2(fxv, fzv), pitch = std::atan2(fyv, std::hypot(fxv, fzv));
  const double cy = std::cos(yaw), sy = std::sin(yaw), cp = std::cos(pitch), sp = std::sin(pitch);
  const double r0[3] = {cy, 0, -sy}, u0[3] = {-sy * sp, cp, -cy * sp};
  const double ur = up[0] * r0[0] + up[1] * r0[1] + up[2] * r0[2];
  const double uu = up[0] * u0[0] + up[1] * u0[1] + up[2] * u0[2];
  sub_.setAngles(float(yaw), float(pitch), float(std::atan2(ur, uu)));
}

// FUN_004c0130 (0x1C received): own docking device out, not destroyed, no screen open; +0x290 0, or 1 and the asking
// station above the own one (both asked at once), or 2 with the same partner (answer again); its proxy with the
// device out -> engines stopped, position and rows from the message, +0x290 = 2, +0x294 = it, 0x1D back, text 123
// "Andocken erfolgreich" (3000 ms)
void World::dockRequestFrom(uint16_t station, const DockPose& pose) {
  if (!dockDevice_ || destroyed() || inCapsule() || docking()) return;
  if (pdState_ == 2) {
    if (pdPartner_ == station) dockOut_.push_back({1, station, {}});
    return;
  }
  if (pdState_ == 1 && station <= ownStation_) return;
  bool device = false;
  for (const RemoteSubs::View& v : remote_)
    if (v.station == station) device = v.dockDevice;
  if (!device) return;
  sub_.halt();
  sub_.pos = {float(pose.pos[0]), float(pose.pos[1]), float(pose.pos[2])};
  setSubFrame(pose.fwd, pose.up);
  pdPartner_ = station;
  pdState_ = 2;
  pdWaitMs_ = 0;
  dockOut_.push_back({1, station, {}});
  // asm 0x4c0294: FUN_0041ebb0(ECX = partner, DL = 6, room 0) -> the trade room is asked for (0x17 kind 6)
  if (netChat_) priv_.receive(station, 6, 0, {}, 0, false, false, true, false);
  if (netChat_) trade_.open(station);  // DAT_005dbd40 |= 0x4002: the trade dialog with the partner
  message_ = catalog_.text(123);
  nextMessageMs_ = 3000;
}

// FUN_004c0610 (0x1D received): not already docked; the device out if it is not (FUN_004bef40(1, 0)); +0x290 = 2 with
// the sender, text 123
void World::dockAcceptFrom(uint16_t station) {
  if (pdState_ == 2) return;
  if (!dockDevice_) setDockingDevice(true);
  pdState_ = 2;
  pdPartner_ = station;
  pdWaitMs_ = 0;
  if (netChat_) trade_.open(station);
  message_ = catalog_.text(123);
  nextMessageMs_ = 3000;
}

void World::dockReleaseFrom(uint16_t station) {  // FUN_004aa570
  if (station == pdPartner_ && station != 0) playerUndock();
}

// FUN_004b66a0 0x4b6e22..0x4b6ff0, before the movement: +0x290 == 2 -> destroyed or the partner's proxy gone ->
// undocked; the tick ends (no movement). +0x290 == 1 -> +0x298 -= 20 per tick, the tick ends while > 0; at 0 back to
// +0x290 = 0 and 300 / 1024 of the forward row backwards
void World::playerDockTick(float dt) {
  if (pdState_ == 2) {
    bool present = false;
    for (const RemoteSubs::View& v : remote_)
      if (v.station == pdPartner_) {
        present = true;
        // proxy FUN_00526d70: its docking device goes in while docked with it -> FUN_004c06e0
        if (!v.dockDevice) present = false;
      }
    if (destroyed() || !present) playerUndock();
  } else if (pdState_ == 1) {
    pdWaitMs_ -= dt * 1000.0f;
    if (pdWaitMs_ <= 0) {
      pdState_ = 0;
      pdWaitMs_ = 0;
      const int* f = sub_.fwdRow();
      sub_.pos.x -= float((f[0] * 300) >> 10);
      sub_.pos.y -= float((f[1] * 300) >> 10);
      sub_.pos.z -= float((f[2] * 300) >> 10);
    }
  }
}

// FUN_00526c50 (proxy vtable +0x4C): free for all (0x83) red; its BeaconFlags bit of the own city (+0x2BD) blue;
// pirates (city > 4), own ban by its city (+0x3CF) or war with it red; same main city blue; its CityFlags bit of the own
// city (+0x2BE) red; otherwise green
uint16_t World::remoteSonarColour(const RemoteSubs::View& v) const {
  const uint16_t red = 0xF800, blue = 0x001F, green = 0x07E0;  // RGB565 (FUN_0045c450)
  if (combatFfa_) return red;
  const int own = homeSelId_;
  auto bit = [](int flags, int city) { return city >= 1 && city <= 4 && ((flags >> (city - 1)) & 1); };
  if (bit(v.beaconFlags, own)) return blue;
  if (v.city > 4) return red;
  if (player_ && v.city >= 1 && ((player_->banned >> (v.city - 1)) & 1)) return red;
  if (atWar(own, v.city)) return red;
  if (own >= 1 && own <= 4) {
    if (own == v.city) return blue;
    if (bit(v.cityFlags, own)) return red;
  }
  return green;
}

int World::remoteHitBy(const Vec3& p, int radius) const {
  for (size_t i = 0; i < remote_.size(); ++i) {
    if (!remote_[i].fresh) continue;  // Net_QueueDamage: only with a report younger than 4000 ms
    auto it = remoteModels_.find(remote_[i].shipClass);
    const float r = float((it != remoteModels_.end() && it->second ? it->second->ob.radius : 500) + radius);
    const Vec3 d = remote_[i].pos - p;
    if (d.x * d.x + d.y * d.y + d.z * d.z < r * r) return int(i);
  }
  return -1;
}

// FUN_00520650 for the foreign SARAC: exit face of the segment from the centre through the projectile point (moved back
// by 2 radii against its direction) in the model box (1 front, 2 back, 3 top, 4 bottom, 5 left, 6 right; 0 inside)
int World::remoteFace(size_t i, const Vec3& at, const Vec3& dir) const {
  const RemoteSubs::View& v = remote_[i];
  auto it = remoteModels_.find(v.shipClass);
  if (it == remoteModels_.end() || !it->second) return 0;
  const auto& ob = it->second->ob;
  int sd[3], up[3], fw[3];
  subAxesRad(v.yaw, v.pitch, v.roll, sd, up, fw);
  const double q[3] = {at.x - dir.x * 2 * ob.radius - v.pos.x, at.y - dir.y * 2 * ob.radius - v.pos.y,
                       at.z - dir.z * 2 * ob.radius - v.pos.z};
  const double l[3] = {(q[0] * sd[0] + q[1] * sd[1] + q[2] * sd[2]) / 1024.0,
                       (q[0] * up[0] + q[1] * up[1] + q[2] * up[2]) / 1024.0,
                       (q[0] * fw[0] + q[1] * fw[1] + q[2] * fw[2]) / 1024.0};
  const double lo[3] = {double(ob.minX), double(ob.minY), double(ob.minZ)}, hi[3] = {double(ob.maxX), double(ob.maxY), double(ob.maxZ)};
  const int fLo[3] = {5, 4, 2}, fHi[3] = {6, 3, 1};
  double best = 2;
  int face = 0;
  for (int k = 0; k < 3; ++k) {
    if (l[k] > hi[k] && l[k] > 0) { const double t = hi[k] / l[k]; if (t < best) { best = t; face = fHi[k]; } }
    else if (l[k] < lo[k] && l[k] < 0) { const double t = lo[k] / l[k]; if (t < best) { best = t; face = fLo[k]; } }
  }
  return face;
}

// Original entries carry the amount in one byte: larger amounts are split.
void World::hitRemote(size_t i, int amount, int kind, int origin, int zone) {
  if (i >= remote_.size() || amount <= 0) return;
  while (amount > 0) {
    const int a = std::min(amount, 255);
    remoteHits_.push_back({remote_[i].station, kind, origin, zone, a});
    amount -= a;
  }
}

void World::applyRemoteHit(uint16_t from, const std::string& name, int kind, int zone, int amount) {
  if (!ship_ || destroyed() || inCapsule()) return;
  damageShip(amount, zone, kind);
  if (from == 0 && kind == 10 && zone == 0) {  // A282: the server's pressure damage (FUN_004bf650): TOODEEP
    if (mixer_) mixer_->play(Sfx::TooDeep, 0.8f);
  } else if (from == 0 && kind == 10) {  // A292: a collision damage the server proved - no text
  } else if (from == 0 && kind == kPoliceTorpedoType) {  // A293: the server's police hit - no text
  } else if (from == 0 && kind == 0xC) {  // A283: the server's animal collision - no text (animalCollision)
  } else if (from == 0 && kind == 0x11) {  // A291: the server's tower hit nobody reported - no text
  } else {
    showNetMessage((name.empty() ? "?" : name) + " " + catalog_.text(39));  // "hat Dich getroffen"
  }
  if (destroyed()) {  // FUN_004bf7b0 -> Net_SendDestroyed(shooter of this hit)
    lastRemoteHit_ = from;
    startCapsule(false);
    lastRemoteHit_ = 0;
  }
}

void World::serverDestroyed() {
  if (!ship_ || inCapsule()) return;
  lastRemoteHit_ = 0;
  startCapsule(false);
  destroyedPending_ = false;
}

bool World::takeDestroyedReport(uint16_t& shooter) {
  int type = 0;
  return takeDestroyedReport(shooter, type);
}

bool World::takeDestroyedReport(uint16_t& shooter, int& damageType) {
  if (!destroyedPending_) return false;
  destroyedPending_ = false;
  shooter = destroyedBy_;
  damageType = destroyedType_;
  // FUN_004ab7e0 case 0x11: the refinery of +0x3F0 belongs to another player (+0x54 == 2) -> 0x8D first
  if (damageType == 0x11 && towerHit_ >= 0 && size_t(towerHit_) < refineries_.refineries.size() &&
      refineries_.refineries[size_t(towerHit_)].state == 2) {
    towerKillPending_ = true;
    towerKillRefinery_ = towerHit_;
  }
  towerHit_ = -1;
  return true;
}

// FUN_005494d0 (asm 0x54968f..0x549737) / FUN_00522a90 for a ship that is not the own SARAC (no ban / beacon test):
// t = (+0x128 & 7) - 1 = city of the mine layer (Smart: Mine +0x21C = home city + 1), here tag = t or -1 without a
// tag; c = city of the ship (vtable +0x80). No tag: goes off. t 1..4: not for its own city, else at war
// (City_AtWar(ECX = c, EDX = t)) or c a pirate city (> 4). t 0 (layer without a city): only pirates. t >= 5: everybody.

bool World::mineHostile(int tag, int city) const {
  return sarac::mineHostile(tag, city, [this](int a, int b) { return atWar(a, b); });
}

std::string World::text(int id) const { return catalog_.text(id); }

void World::debugFireTorpedo(const Vec3& from, const Vec3& dir, int damage, uint8_t netType) {
  Torpedo t;
  t.pos = from;
  t.dir = dir;
  t.dI[0] = int(dir.x * 1024);
  t.dI[1] = int(dir.y * 1024);
  t.dI[2] = int(dir.z * 1024);
  t.range = 35000;
  t.maxSpeed = 6000;
  t.speed = 3000;
  t.damage = damage;
  t.netType = netType;
  t.model = model(netType == 3 ? "object\\weapon\\harpoon\\harpoon.ob" : "object\\weapon\\torpedo\\torpedo.ob");
  t.netId = nextWeaponId();
  torpedoes_.push_back(t);
}

bool World::towerFire(int refinery, int place, int upgrades) {
  if (refinery < 0 || size_t(refinery) >= refineryPlaceInst_.size() || place < 0 ||
      size_t(place) >= refineryPlaceInst_[size_t(refinery)].size() || destroyed() || inCapsule())
    return false;
  Torpedo t;
  if (!towerLaunch(refinery, place, upgrades, sub_.pos, t, t.damage)) return false;
  t.model = model("object\\weapon\\torpedo\\torpedo.ob");
  t.manual = (upgrades & 4) != 0;                // +0x148 = +0x50 & 4 (Alt+Space FUN_005332e0 sets it off)
  t.tower = refinery;
  t.towerGuided = (upgrades & 0x10) != 0;        // FUN_005251f0 with the player as target
  t.netId = nextWeaponId();                      // the others see it through the stepInfo (Net_StatusAddWeapon)
  torpedoes_.push_back(t);
  return true;
}

// the launch of a tower torpedo (FUN_004a7340 / FUN_00515a70) at target - shared with the server, which
// flies the tower torpedoes itself (server/tower_check.h)
bool World::towerLaunch(int refinery, int place, int upgrades, const Vec3& target, torpedo_sim::Flight& t,
                        int& damage) const {
  if (refinery < 0 || size_t(refinery) >= refineryPlaceInst_.size() || place < 0 ||
      size_t(place) >= refineryPlaceInst_[size_t(refinery)].size())
    return false;
  const int inst = refineryPlaceInst_[size_t(refinery)][size_t(place)];
  if (inst < 0 || size_t(inst) >= instances_.size()) return false;
  const Vec3 at = instances_[size_t(inst)].pos;
  // FUN_004a7340: aim = player - platform (+0x74.. - +0x28.., y - 0x9E), FUN_00553290(10) -> 1024 long
  int d[3] = {int(target.x - at.x), int(target.y - at.y) - 0x9E, int(target.z - at.z)};
  fx::norm1024(d);
  t = torpedo_sim::Flight{};
  // FUN_00515a70: start = platform + dir * 0xF5 / 1024 + dir * 1000 / 1024 (y + 0x9E)
  t.pos = Vec3{at.x + float((d[0] * 0xF5 >> 10) + (d[0] * 1000 >> 10)), at.y + 0x9E + float((d[1] * 0xF5 >> 10) + (d[1] * 1000 >> 10)),
               at.z + float((d[2] * 0xF5 >> 10) + (d[2] * 1000 >> 10))};
  t.dir = Vec3{float(d[0]), float(d[1]), float(d[2])} * (1.0f / 1024);
  for (int k = 0; k < 3; ++k) t.dI[k] = d[k];
  t.yaw = std::atan2(t.dir.x, t.dir.z);
  damage = (upgrades & 0x20) ? 45 : 30;          // (-((+0x50 & 0x20) != 0) & 0xF) + 0x1E
  t.range = (upgrades & 4) ? 40000 : 25000;      // (-((+0x50 & 4) != 0) & 15000) + 25000
  t.maxSpeed = (upgrades & 4) ? 9000 : 6000;     // (-((+0x50 & 4) != 0) & 3000) + 6000
  t.speed = t.maxSpeed / 2;                      // +0x154 = +0x158 / 2
  return true;
}

// the probe of a torpedo tick for the server's flight (FUN_0054a240, updateTorpedoes): its ten box points
// (torpedo.ob) and for each whether it touches a static object; ground = at or below the seabed
int World::torpedoProbe(const torpedo_sim::Flight& t, Vec3 pts[10], bool objectAt[10], bool& ground) {
  const Model* m = model("object\\weapon\\torpedo\\torpedo.ob");
  ground = t.pos.y <= groundHeight(t.pos.x, t.pos.z);
  Vec3 sd, up;
  if (t.rows) {
    sd = Vec3{float(t.sI[0]), float(t.sI[1]), float(t.sI[2])} * (1.0f / 1024);
    up = Vec3{float(t.uI[0]), float(t.uI[1]), float(t.uI[2])} * (1.0f / 1024);
  } else {
    rowsFromRoll(t.dir, 0, sd, up);
  }
  const int n = moverBoxPoints(m, t.pos, t.dir, sd, up, pts);
  for (int k = 0; k < n; ++k) objectAt[k] = insideObject(pts[k], m ? m->ob.radius : 0, -1, nullptr);
  return n;
}

int World::ownRefineryNear() const {
  const int px = int(sub_.pos.x), pz = int(sub_.pos.z);
  for (int i = 0; i < int(refineries_.refineries.size()); ++i) {
    const Refinery& r = refineries_.refineries[size_t(i)];
    if (r.state == 1 && fx::length2(px - r.x, pz - r.z) < 20000) return i;
  }
  return -1;
}

bool World::takeTowerKill(int& refinery) {
  if (!towerKillPending_) return false;
  towerKillPending_ = false;
  refinery = towerKillRefinery_;
  return true;
}

void World::setRefineryName(int ri, const std::string& name) {
  if (ri < 0 || ri >= int(refineries_.refineries.size())) return;
  if (refineryFileNames_.size() != refineries_.refineries.size()) {
    refineryFileNames_.clear();
    for (const Refinery& r : refineries_.refineries) refineryFileNames_.push_back(r.name);
  }
  refineries_.refineries[size_t(ri)].name = name.empty() ? refineryFileNames_[size_t(ri)] : name;  // FUN_00517b50
}

// Foreign submarines with the model of their ship class (TRN\PLAYER.GXT) and the orientation rows of Submarine::axes.
void World::setRemoteSubs(const std::vector<RemoteSubs::View>& views) {
  remote_ = views;
  updateCopyGhosts();
  if (!terrain_) return;
  for (RemoteSubs::View& v : remote_)
    if (!v.stepped) v.pos = remoteGroundStep(v.shipClass, v.yaw, v.pitch, v.roll, v.pos);
}

// FUN_00526660 after a step: vtable +0x38 FUN_00527050 lifts the proxy above the ground (10 hull points from the box of
// its class model), only without a lift the ceiling sea + 30000 - y < 500 -> y = sea + 0x733C (asm 0x5267cb..0x5267f9)
Vec3 World::remoteGroundStep(int shipClass, float yaw, float pitch, float roll, Vec3 pos) {
  if (!terrain_) return pos;
  int lift = 0;
  if (const Model* rm = remoteModel(shipClass)) {
    // FUN_00527050: the test points as Submarine::testPoints (box +0xB8..+0xCC = the model's bounds, rows
    // +0x98 / +0x8C / +0x80 from the reported angles)
    const ObModel& b = rm->ob;
    int sd[3], up[3], fw[3];
    subAxesRad(yaw, pitch, roll, sd, up, fw);
    auto at = [&](int sx, int uy, int fz) {
      return Vec3{pos.x + float(sd[0] * sx + up[0] * uy + fw[0] * fz) / 1024.0f,
                  pos.y + float(sd[1] * sx + up[1] * uy + fw[1] * fz) / 1024.0f,
                  pos.z + float(sd[2] * sx + up[2] * uy + fw[2] * fz) / 1024.0f};
    };
    Vec3 pt[10];
    int n = 0;
    for (int sx : {int(b.minX), int(b.maxX)})
      for (int uy : {int(b.minY), int(b.maxY)})
        for (int fz : {int(b.minZ), int(b.maxZ)}) pt[n++] = at(sx, uy, fz);
    pt[8] = at(0, 0, b.maxZ);
    pt[9] = pos;
    for (const Vec3& q : pt) {
      const int h = int(groundHeight(q.x, q.z)), y = int(q.y);
      if (lift <= h - y) lift = h + 1 - y;
    }
  }
  const float ceiling = seaLevel() + float(kRemoteCeiling);
  if (lift != 0) pos.y += float(lift);
  else if (pos.y > ceiling) pos.y = ceiling;  // sea + 30000 - y < 500 -> y = sea + 0x733C
  return pos;
}

void World::drawRemoteSubs() {
  remoteDrawn_ = 0;
  for (const RemoteSubs::View& v : remote_) {
    // NetSub_Draw FUN_005269a0: nothing at all (neither model FUN_0051e7d0 nor label FUN_0048cf30) while the sight
    // bit (+0x27C) is set; LightCone_Visible FUN_0051e340 hides its cones too (no proxy cones here). The sonar is
    // not affected (FUN_00528af0 reads +0x270 / +0x278 / +0x178 only)
    if (v.sight) continue;
    const Model* rm = remoteModel(v.shipClass);
    if (!rm) continue;
    int sd[3], up[3], fw[3];
    subAxesRad(v.yaw, v.pitch, v.roll, sd, up, fw);
    Instance in{rm, v.pos, 1, 0, 0, 1};
    in.full = true;
    in.ax = Vec3{float(sd[0]), float(sd[1]), float(sd[2])} * (1.0f / 1024);
    in.ay = Vec3{float(up[0]), float(up[1]), float(up[2])} * (1.0f / 1024);
    in.az = Vec3{float(fw[0]), float(fw[1]), float(fw[2])} * (1.0f / 1024);
    // FUN_005269a0: the shield bit (+0x284) brackets the model draw with DAT_006201d0 = 1 / 0 (all facets lit,
    // mode 3) - like the own shield (FUN_004b6610)
    in.allLight = v.shield;
    drawInstance(in);
    ++remoteDrawn_;
  }
}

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
    const float ny = std::atan2(net_->dir.x, net_->dir.z) + (net_->phase < 0 ? 0.0f : 3.14159265f);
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
  for (Bubble& b : bubbles_) {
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
  for (const Transport& t : transports_)
    if (transportModel_) {
      const Instance in{transportModel_, t.pos, std::cos(t.yaw), std::sin(t.yaw), -std::sin(t.yaw), std::cos(t.yaw)};
      drawInstance(in);
      queueCones(in, transportCones_, false);
    }
  // flight objects keep the player's heading of the start (FUN_00519980 / FUN_0051a350 / FUN_0051d3d0 -> Ob_Load)
  for (const TowerFlight& f : towerFlights_)
    if (towerModel_) drawInstance(headingInstance(towerModel_, f.pos, f.dir));
  for (const UnitFlight& f : unitFlights_)
    if (unitModel_) drawInstance(headingInstance(unitModel_, f.pos, f.dir));
  for (const BoxFlight& f : boxFlights_)
    if (boxModel_) drawInstance(headingInstance(boxModel_, f.pos, f.dir));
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
  for (Debris& d : debris_) {  // FUN_0052ca60: lands on the ground (y = ground + 1) when it reaches it
    const Model* m = d.model >= 0 && size_t(d.model) < debrisModels_.size() ? debrisModels_[size_t(d.model)] : nullptr;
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
    if (view_ == View::External) extra = orbitDist_;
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
    const int t = targetLocked_ >= 0 ? targetLocked_ : (cockpitMode_ == 4 && !beam_ ? targetCand_ : -1);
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
  if (beam_) {  // FUN_00537230 (from FUN_005327d0 in view modes 2/4): the tractor beam
    Vec3 bp;
    // "Ernte alles": the point of FUN_00536850 (in_ECX[9..11]); drawn only in view modes 2 / 4 (FUN_005327d0)
    const bool cabin = view_ == View::Cockpit || view_ == View::Forward;
    if (harvestAll_.phase != 0) bp = harvestAll_.point;
    if (cabin && (harvestAll_.phase != 0 || beamPoint(bp))) {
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
        bool hit = (harvestAll_.phase == 2 && harvestAll_.hasCur) || selectedPlatform(nullptr, false) >= 0 || selectedPlatform(nullptr, true) >= 0 ||
                   selectedOutpostPlatform(nullptr) >= 0;
        if (harvestAll_.phase == 0)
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
    else if (winch_) { winchFrame(); drawCameraDisplay(fb, true); }
    else drawSonar(fb);
  } else if (miniSonar_) {  // FUN_00531580: DAT_00643d00 +0x3C whenever no cockpit is visible (F3 is blocked in the capsule)
    drawMiniSonar(fb);
  }
}

bool World::hasAlienDecoder() const {  // FUN_00416cf0: an ALIEN_DECODER (type 0x28) anywhere in the cargo
  if (!player_) return false;
  for (int id : player_->cargo)
    if (const CatalogItem* it = catalog_.find(id); it && it->keyword == "ALIEN_DECODER") return true;
  return false;
}

int World::infoAlienLine() const {
  if (hasAlienDecoder()) return -1;
  const std::vector<std::string> l = infoLines();
  return l.size() == 2 && l[0] == catalog_.text(106) ? 1 : -1;
}

std::vector<std::string> World::playerInfoLines() const {
  // FUN_004407c0 (buffer +0x30 empty): +0x30 name (+0x3A0); +0xB0 text 135 "Gegenwärtiger Rang: %s" (FUN_004c51e0 =
  // highest rank with threshold <= points); +0x130 text 153 "Bürger von %s" (home city +0x3C1 != 0) or, outside the
  // combat modes (DAT_0063971c & 0x80 == 0), text 144, then five spaces (DAT_005ade48) and text 136 "Gesammelte
  // Punkte: %i" (+0x3C4); +0x1B0 (FUN_004c5430: threshold of the first rank above the points, below the last one)
  // text 137 "%i Punkte benötigt um %s zu werden" (threshold - points, name of the rank at that threshold)
  auto sub = [](std::string f, const std::string& a, const std::string* b = nullptr) {
    for (const std::string* v : {&a, b}) {
      if (!v) break;
      const size_t p = f.find('%');
      if (p == std::string::npos || p + 1 >= f.size()) break;
      f.replace(p, 2, *v);
    }
    return f;
  };
  const long pts = player_ ? player_->points : 0;
  std::vector<std::string> out;
  out.push_back(playerName_);
  auto rankName = [&](long v) {
    const int r = rankOf(prizes_, v);
    return r >= 0 && r < int(prizes_.ranks.size()) ? prizes_.ranks[size_t(r)].name : std::string();
  };
  out.push_back(sub(catalog_.text(135), rankName(pts)));
  std::string l3 = homeCity_.empty() ? catalog_.text(144) : sub(catalog_.text(153), homeCity_);
  out.push_back(l3 + "     " + sub(catalog_.text(136), std::to_string(pts)));
  if (!prizes_.ranks.empty() && pts < prizes_.ranks.back().points)
    for (const PrizeTable::RankRow& r : prizes_.ranks)
      if (pts < r.points) {
        const std::string need = std::to_string(r.points - pts), name = rankName(r.points);
        out.push_back(sub(catalog_.text(137), need, &name));
        break;
      }
  return out;
}

std::vector<std::string> World::infoLines() const {
  std::vector<std::string> out = targetInfoLines();
  if (out.empty()) out = playerInfoLines();
  return out;
}

// FUN_0043f510 (asm 0x4403fb..0x440425): colour = vtable +0x4C of the target (0 -> FUN_0045c500(0, 200, 0));
// animals (255,255,0); own transport ship (+0x304 = 1) FUN_00551470 -> (0,0,255); a foreign SARAC (vtable 0x595244,
// slot +0x4C = 0x526c50) NetSub_SonarColour FUN_00526c50 - the same colour as on the sonar
uint16_t World::targetBracketColour(int t) const {
  if (t >= kTransportTarget) return 0x001F;
  if (t >= kSaracTarget) {
    for (const RemoteSubs::View& v : remote_)
      if (kSaracTarget + v.station == t) return remoteSonarColour(v);
    return 0x07E0;  // no proxy any more: not drawn anyway (targetPos fails)
  }
  return 0xFFE0;
}

std::vector<std::string> World::targetInfoLines() const {
  std::vector<std::string> out;
  Vec3 tp;
  if (!beam_ && targetCand_ >= kSaracTarget && targetCand_ < kTransportTarget && targetPos(targetCand_, tp)) {
    // FUN_004407c0 target DAT_00643cdc of type 0x4E22 (asm 0x44124c..0x441452): line 0 the name (+0x125; empty ->
    // no target, asm 0x441457); line 1 "%s: %s" text 108 "Rang" + Rank_Name FUN_004c5210(+0x2BF); line 2 (+0x130)
    // text 153 "Bürger von %s" with the city name (+0x2BC > 0, DAT_006396fc[city] + 0x120), else outside free for
    // all (DAT_0063971c != 0x83) text 128 "%s: nicht ausgerichtet" with text 107 "Stadt"; then text 280 "Schaden an
    // der Hülle: %d%%" with 100 - remain (+0x2C4) - in free for all on line 2 (overwriting the city line), else on
    // line 3; last line "%s %d%s" text 64 "Entfernung:" distance / 100 text 60 "m"
    const RemoteSubs::View* rv = nullptr;
    for (const RemoteSubs::View& v : remote_)
      if (kSaracTarget + v.station == targetCand_) rv = &v;
    if (!rv || rv->name.empty()) return out;
    char buf[160];
    out.push_back(rv->name);
    const std::string rank =
        rv->rank >= 0 && size_t(rv->rank) < prizes_.ranks.size() ? prizes_.ranks[size_t(rv->rank)].name : std::string();
    std::snprintf(buf, sizeof buf, "%s: %s", catalog_.text(108).c_str(), rank.c_str());
    out.push_back(buf);
    if (!combatFfa_) {
      if (rv->city > 0) std::snprintf(buf, sizeof buf, catalog_.text(153).c_str(), cityNameBySel(rv->city).c_str());
      else std::snprintf(buf, sizeof buf, catalog_.text(128).c_str(), catalog_.text(107).c_str());
      out.push_back(buf);
    }
    std::snprintf(buf, sizeof buf, catalog_.text(280).c_str(), 100 - rv->remain);
    out.push_back(buf);
    const Vec3 d = tp - sub_.pos;
    std::snprintf(buf, sizeof buf, "%s %d%s", catalog_.text(64).c_str(),
                  fx::length3(int(d.x), int(d.y), int(d.z)) / 100, catalog_.text(60).c_str());
    out.push_back(buf);
    return out;
  }
  if (!beam_ && targetCand_ >= kTransportTarget && targetPos(targetCand_, tp)) {
    // FUN_004407c0 type 0x2724 (asm 0x441763): text 256 "Transportschiff", text 295 "Eigentümer: %s" with
    // FUN_00551410 (own ship +0x304 = 1: player name +0x3A0), text 258 "Zielort: %s" with the city +0x2B8, distance
    const Transport* tr = nullptr;
    for (const Transport& x : transports_)
      if (kTransportTarget + x.id == targetCand_) tr = &x;
    char buf[160];
    out.push_back(catalog_.text(256));
    std::snprintf(buf, sizeof buf, catalog_.text(295).c_str(), playerName_.c_str());
    out.push_back(buf);
    std::snprintf(buf, sizeof buf, catalog_.text(258).c_str(), tr ? tr->city.c_str() : "");
    out.push_back(buf);
    const Vec3 d = tp - sub_.pos;
    std::snprintf(buf, sizeof buf, "%s %d%s", catalog_.text(64).c_str(),
                  fx::length3(int(d.x), int(d.y), int(d.z)) / 100, catalog_.text(60).c_str());
    out.push_back(buf);
    return out;
  }
  if (!beam_ && targetCand_ >= 0 && targetCand_ < kTransportTarget && animalPos(targetCand_, tp)) {
    // target DAT_00643cdc = an animal (FUN_004407c0, ANIMAL_OBJECT, single animal +0x2C == 0): "%s: %s" Name (138) +
    // name of the catch (FUN_004108f0(FUN_00401a90)), "%s: %i %s" Gewicht (129) kg (344), "%s %d%s" Entfernung (64)
    // m (60). Weight = DAT_00648f84[carcass]+0x10 (placement record FUN_00542120: 4th number of the KLP header line)
    // * carcass +0xC0 (q of the data line); without a placement record the original shows nothing.
    // asm 0x441466..: line 0 "%s" text 154 "Tier" (single, +0x2C == 0) / 155 "Fisch" (school, +0x2C == 1); line 1
    // "%s: %s" text 138 + the name (+0xC) of the catch; single: line 2 "%s: %i %s" text 129, weight, text 344 (only
    // with a placement record, else nothing at all); school: line 2 text 130 "Menge: %d" (+0x3E), line 3 "%s: %i %s"
    // text 131, q (+0xC0) * count, literal "kg"; last line the distance. No catch item (FUN_004108f0 = 0): nothing.
    const Animal& tan = animals_.animals()[size_t(targetCand_)];
    const AnimalType& ty = animals_.types()[size_t(tan.type)];
    const CatalogItem* it = catalog_.find(ty.trupIndex);
    if (!it) return out;
    char buf[160];
    out.push_back(catalog_.text(ty.group ? 155 : 154));
    std::snprintf(buf, sizeof buf, "%s: %s", catalog_.text(138).c_str(), it->name.c_str());
    out.push_back(buf);
    if (ty.group) {
      std::snprintf(buf, sizeof buf, catalog_.text(130).c_str(), tan.count);
      out.push_back(buf);
      std::snprintf(buf, sizeof buf, "%s: %i %s", catalog_.text(131).c_str(), it->q * tan.count, "kg");
      out.push_back(buf);
    } else {
      std::snprintf(buf, sizeof buf, "%s: %i %s", catalog_.text(129).c_str(), it->place[3] * it->q, catalog_.text(344).c_str());
      out.push_back(buf);
    }
    const Vec3 d = tp - sub_.pos;
    std::snprintf(buf, sizeof buf, "%s %d%s", catalog_.text(64).c_str(), int(std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z) / 100),
                  catalog_.text(60).c_str());
    out.push_back(buf);
    return out;
  }
  if (!beam_) return out;  // nothing captured (selectors DAT_00643cd8/ccc/cdc all 0) -> player data (infoLines)
  std::vector<Spawn> sp;
  spawnsNear(sp, 2);
  float best = 1e30f;
  const Spawn* bs = nullptr;
  for (const Spawn& s : sp)  // "captured" = the object under the beam point (DAT_00643cd8, FUN_00537e60(0))
    if (beamCatchable(s)) { bs = &s; break; }
  (void)best;
  if (!bs) return out;
  const CatalogItem& it = *bs->item;
  if (it.artifact != CatalogItem::Artifact::None) {
    // FUN_004407c0 group 10: line 0 text 106 "Ausserirdisches Artefakt", line 1 the artifact name (+0xB4); the display
    // font 1 is the alien font without an ALIEN_DECODER in the cargo (FUN_004724d0 / FUN_00416cf0)
    out.push_back(catalog_.text(106));
    out.push_back(it.artifactName);
    return out;
  }
  // line 0: goods group by type code (vtable +0x20): 0 Mineral 99, 1 Erz 100, 2 Fisch 101, 3 Tier. Ressource 102,
  // 4 Pflanze 103, 5 Nahrung 248, 6 Ausstattung 104, 7 Waffe 197, 8 Kontrolleinheit 215
  int t = 104;
  if (it.kind == "Mineral") t = 99;
  else if (it.kind == "Metal" || it.kind == "MetStone") t = 100;
  else if (it.kind == "SmallFish") t = 101;
  else if (it.kind == "Meat" || it.kind == "Crawling") t = 102;  // LARGE_ANIMAL_CONTAINER (FUN_004116c0 cases 5/7)
  else if (it.kind == "Vegetable") t = 103;
  else if (it.kind == "RefinedFood" || it.kind == "RefinedMaterial") t = 248;
  else if (it.category == GoodsCategory::Weapons) t = 197;
  else if (it.category == GoodsCategory::ControlUnits) t = 215;
  out.push_back(catalog_.text(t));
  out.push_back(it.name);                                  // line 1: name (vtable +0xC)
  char buf[64];
  std::snprintf(buf, sizeof buf, "%ld %s", long(300 * it.w * it.h), catalog_.text(344).c_str());  // "%ld %s" mass +0xAC, "kg"
  out.push_back(buf);
  return out;
}

namespace {
// Goods type code (vtable +0x20; FUN_00417be0/FUN_00417c30): 0 Mineral, 1 Erz, 2 Fisch, 3 Tier. Ressource, 4 Pflanze.
// Mapping from the KLP kind (factory FUN_004116c0, vtable +0x20 of the containers): Vegetable 4, Mineral 0,
// MetStone 1 (METAL_CONTAINER), Meat/Crawling 3 (LARGE_ANIMAL_CONTAINER), SmallFish 2, RefinedFood 5 - confirmed.
int goodsCode(const CatalogItem& it) { return goodsTypeCode(it); }
constexpr int kHarvestCodes[5] = {4, 0, 2, 3, 1};         // FUN_00417be0 order
constexpr int kHarvestTexts[5] = {103, 99, 101, 102, 100};  // Pflanze, Mineral, Fisch, Tier. Ressource, Erz
}  // namespace

// FUN_00441d00: per group a blank entry and a header entry (both 0x8000), then every KLP item of that type code;
// +0x1C0[g] = index of the blank entry.
void World::buildHarvestList() {
  harvestList_.clear();
  for (int g = 0; g < 5; ++g) {
    harvestStart_[g] = int(harvestList_.size());
    harvestList_.push_back(-1);
    harvestList_.push_back(-1);
    for (size_t i = 0; i < catalog_.items.size(); ++i)
      if (goodsCode(catalog_.items[i]) == kHarvestCodes[g]) harvestList_.push_back(int(i));
  }
}

World::PriceList World::harvestPrices() const {
  PriceList p;
  // FUN_004426e0: the list is always drawn (FUN_00441e70); with the chromatograph (slot 0x1C) >= 100 % damaged
  // (FUN_00415ee0 == 0) a warning box with texts 160/162/213 lies over it
  if (ship_ && ship_->damagePercent(0x1c) > 99) p.warning = {catalog_.text(160), catalog_.text(162), catalog_.text(213)};
  p.home = !homeCity_.empty();  // economy[0] != 0 and an affiliation (Player+0x3C1)
  if (!p.home) {
    p.title = catalog_.text(398);
  } else {
    char buf[96];
    std::snprintf(buf, sizeof buf, catalog_.text(168).find("%s") != std::string::npos ? catalog_.text(168).c_str() : "%s",
                  homeCity_.c_str());
    p.title = std::string(buf) + " ";  // "%s Stadtpreise" + " " (0x5ade50); text 345 appended by the drawer if it fits
  }
  p.colSell = catalog_.text(169);  // "Wir verkaufen" = our buy price
  p.colBuy = catalog_.text(170);   // "Wir kaufen"   = our sell price
  p.unit = catalog_.text(345);     // "je 100 kg"
  const size_t n = harvestList_.size();
  for (size_t k = 0; k < n; ++k) {
    const int e = harvestList_[k];
    if (e < 0) {
      // FUN_00441e70: an 0x8000 entry followed by an item is the header of the group whose start + 1 it is
      PriceRow r;
      if (k + 1 < n && harvestList_[k + 1] >= 0)
        for (int g = 0; g < 5; ++g)
          if (int(k) == harvestStart_[g] + 1) { r.name = catalog_.text(kHarvestTexts[g]); r.header = true; }
      r.blank = !r.header;
      p.rows.push_back(r);
      continue;
    }
    const CatalogItem& it = catalog_.items[size_t(e)];
    const int per = 3 * it.w * it.h;  // capacity / 100 (FUN_00441e70 divides by vtable +0x244 / 100)
    // price mode FUN_004300b0 (FUN_00441e70 calls it): 0 when home +0x3C1 == FUN_004bff40(), which at sea
    // (DAT_005dbd44 == 0) returns +0x3CE; offline every writer sets +0x3CE = +0x3C1 -> mode 0, no surcharge
    p.rows.push_back({it.name, buyPrice(it, false) / per, sellPrice(it) / per, false, false});
  }
  return p;
}

std::vector<int> World::harvestWindow(int rows) {
  harvestVisible_ = std::max(1, rows);  // +0x1E4 (computed from the display height in FUN_00441e70)
  std::vector<int> out;
  const int n = int(harvestList_.size());
  if (n == 0) return out;
  for (int i = 0; i < harvestVisible_; ++i) out.push_back((harvestTop_ + i) % n);  // circular list
  if (harvestCursor_ > harvestVisible_ - 1) harvestCursor_ = harvestVisible_ - 1;
  return out;
}

// FUN_00442600 (-1) / FUN_00442660 (+1)
void World::harvestStep(int dir) {
  const int n = int(harvestList_.size());
  if (n == 0) return;
  playOwn(Sfx::Beep, 0.5f);  // FUN_00442600 / FUN_00442660: BEEP
  if (dir < 0) {
    if (--harvestCursor_ < 0) {
      harvestCursor_ = 0;
      if (--harvestTop_ < 0) harvestTop_ = n - 1;
    }
  } else if (++harvestCursor_ > harvestVisible_ - 1) {
    harvestCursor_ = harvestVisible_ - 1;
    if (++harvestTop_ > n - 1) harvestTop_ -= n;
  }
}

// FUN_00460600 (-1) / FUN_00460620 (+1): jump to the previous/next group, cursor on its header row
void World::harvestGroupStep(int dir) {
  if (dir < 0) harvestGroup_ = harvestGroup_ == 0 ? 4 : harvestGroup_ - 1;
  else harvestGroup_ = harvestGroup_ < 4 ? harvestGroup_ + 1 : 0;
  harvestCursor_ = 1;
  harvestTop_ = harvestStart_[harvestGroup_];
}

// FUN_00460580 / FUN_004605c0: first press steps at once, then every 201 ms while held (accumulator
// DAT_0063518c / DAT_00635190 >= 0xC9); only in mode 5.
void World::setHarvestHeld(int dir, bool down) {
  if (down) {
    harvestHeld_ = dir;
    harvestHoldMs_ = 0;
    if (cockpitMode_ == 5) harvestStep(dir);
  } else if (harvestHeld_ == dir) {
    harvestHeld_ = 0;
  }
}

int World::harvestSelectedId() const {  // FUN_004429f0: id (+0x34) of the selected KLP goods, 0 on blank/header
  const int n = int(harvestList_.size());
  if (n == 0) return 0;
  const int e = harvestList_[size_t((harvestTop_ + harvestCursor_) % n)];
  if (e < 0) return 0;
  const CatalogItem& it = catalog_.items[size_t(e)];
  return organic(it) ? it.id : 0;
}

int World::harvestSelectedCode() const {  // FUN_00442a50: type code of the selected row (header -> next item)
  const int n = int(harvestList_.size());
  if (n == 0) return 0xc;
  int k = (harvestTop_ + harvestCursor_) % n;
  if (harvestList_[size_t(k)] < 0) {
    if (harvestList_[size_t((k + 1) % n)] < 0) return 0xc;
    k = (k + 1) % n;
  }
  return goodsCode(catalog_.items[size_t(harvestList_[size_t(k)])]);
}

bool World::reliefActive() const {
  // FUN_004be720: no capsule (+0x388), no silent running (+0x270), not dormant, energy
  return sonarRelief_ && !inCapsule() && !(player_ && player_->capsule) && !silentRunning_ && !dormantRunning() &&
         !(ship_ && life_.outOfEnergy(*ship_));
}

World::Sensor World::sensorValues() const {  // FUN_004bfab0 / FUN_00415a10 (game/sensor_rules.h, shared with the server)
  return sensorValuesOf(sub_.shipClass(), silentRunning_, sub_.throttlePercent(), reliefActive(), ship_);
}

int World::sensorRange() const { return std::clamp(sensorValues().sensitivity, 25, 150) * 500; }

void World::cycleSonarRange() {  // FUN_0043bc50(0)
  sonarRange_ = sonarRange_ < 100000 ? sonarRange_ * 2 : 25000;
  sonarLast_ = -1e9;
}

void World::cycleSonarView() {  // FUN_004bef00
  if (sonarCircles_) {
    sonarCircles_ = false;
  } else {
    sonarCircles_ = true;
    sonarRelief_ = !sonarRelief_;
  }
  sonarLast_ = -1e9;
}

// FUN_0054d670 (one picture every > 0x200 ms, FUN_0043ba80). Integer re-implementation, see docs/gameplay/16_cockpit_hud_sonar.md.
void World::renderSonar() {
  const int w = sonW_, h = sonH_;
  sonarPix_.assign(size_t(w) * size_t(h), 0);
  sonarTexts_.clear();
  remoteOnSonar_ = 0;
  if (!terrain_ || w < 8 || h < 8) return;
  const Terrain& t = *terrain_;
  auto rgb = [](int r, int g, int b) {
    return uint16_t(((std::min(r, 255) & 0xf8) << 8) | ((std::min(g, 255) & 0xfc) << 3) | (std::min(b, 255) >> 3));
  };
  // palette (FUN_0043b950): 32 steps of (i,i,i) (i,i,i+8) (i,i+8,i+8), i = 8k; entry 0 = (0,0,8)
  uint16_t pal[96];
  for (int k = 0; k < 32; ++k) {
    const int i = 8 * k;
    pal[3 * k] = rgb(i, i, i);
    pal[3 * k + 1] = rgb(i, i, i + 8);
    pal[3 * k + 2] = rgb(i, i + 8, i + 8);
  }
  pal[0] = rgb(0, 0, 8);
  constexpr int kBase = 0x2e;  // +0x3C
  auto palIdx = [](int v) { return v < 0 ? 0 : v > 0x5c ? 0x5c : v; };
  const int hw = (w + 3) >> 1, hh = (h + 3) >> 1, half = std::max(hw, hh);
  const int range = sonarRange_;
  // heading Player+0x80/+0x88, horizontal part renormalised to 1024 (FUN_00553290(10)); < 10 -> (0, 1024)
  int dx = int(std::lround(std::sin(sub_.yaw) * 1024.0)), dz = int(std::lround(std::cos(sub_.yaw) * 1024.0));
  if (std::abs(dx) + std::abs(dz) < 10) { dx = 0; dz = 1024; }
  const int sx = (dx * range / half) >> 10, sz = (dz * range / half) >> 10;  // world units per pixel
  const long long s2 = (long long)sx * sx + (long long)sz * sz;
  if (s2 == 0) return;
  const int px = int(std::lround(sub_.pos.x)), py = int(std::lround(sub_.pos.y)), pz = int(std::lround(sub_.pos.z));
  const int S = 12;  // cell shift (Terrain +0x14), cell = 4096
  int hs = 0;
  while ((1 << hs) < t.heightScale) ++hs;  // Terrain +0x1C: raw height << hs = world height (7)
  const int mx = t.width - 1, mz = t.depth - 1, offX = t.width / 2, offZ = t.depth / 2;
  auto H = [&](int row, int col) { return int(t.a[size_t(row & mz) * size_t(t.width) + size_t(col & mx)] & 0xfff); };
  const int yRef = py << (S - hs);
  // relative height buffer (2hw x 2hh): B = (terrain - player y) << (S - hs), triangle interpolation as the original
  const int bw = 2 * hw, bh = 2 * hh;
  std::vector<int> B(size_t(bw) * size_t(bh));
  {
    int rowX = px + sx * hh, rowZ = pz + sx * hw + sz * hh;
    for (int j = 0; j < bh; ++j) {
      int x = rowX - sz * hw, z = rowZ;
      for (int i = 0; i < bw; ++i) {
        const int cx = x >> S, cz1 = (z >> S) + 1;
        const int col = cx + offX, row = offZ - cz1;
        const int h00 = H(row, col), h01 = H(row, col + 1), h10 = H(row + 1, col), h11 = H(row + 1, col + 1);
        const int fx = x - (cx << S), fz = z - (cz1 << S);
        B[size_t(j) * bw + i] = (fx - (1 << S) < fz) ? (h01 - h00) * fx - (h10 - h00) * fz + (h00 << S) - yRef
                                                     : (fx - (1 << S)) * (h11 - h10) - (h11 - h01) * fz + (h01 << S) - yRef;
        x += sz;
        z -= sx;
      }
      rowX -= sx;
      rowZ -= sz;
    }
  }
  const int r = range / 50000;
  const int sh = r - hs + 8 + S;
  auto put = [&](int x, int y, uint16_t c) {
    if (x >= 0 && y >= 0 && x < w && y < h) sonarPix_[size_t(y) * w + x] = c;
  };
  if (reliefActive()) {  // FUN_004be720 != 0
    for (int y = 0; y < h; ++y)
      for (int x = 0; x < w; ++x) {
        const int c = B[size_t(y + 1) * bw + x + 1] >> sh, d = (B[size_t(y + 2) * bw + x + 2] >> sh) - (B[size_t(y) * bw + x] >> sh);
        sonarPix_[size_t(y) * w + x] = pal[palIdx(kBase + c + d * 4)];
      }
  }
  // static objects (DAT_00643bfc, types 3/4, |dx|+|dz| <= 150000, box > 500 x 500): FUN_0054ee50 stamps the box
  // footprint (256-unit steps) with the colour of its top height into the picture and the height buffer.
  // owner markers (FUN_00533600 -> FUN_0054ee50 0x54f082..): refinery main object = square 5x5 (free (8,8,8), own
  // blue, else the city colour FUN_004223b0), torpedo platform with a tower = plus (only with an owner), outpost
  // platform with a control box = plus in the box city's colour, outpost building = double frame 7x7 (owner city)
  std::unordered_map<int, std::pair<int, uint16_t>> marks;
  {
    auto cityColour = [&](int sel) { return cityColour565(sel); };
    const auto& refs = refineries_.refineries;
    for (size_t r = 0; r < refs.size(); ++r) {
      const Refinery& rf = refs[r];
      const int owner = rf.state == 1 ? homeSelId_ : (rf.state == 2 || rf.state == 3) ? rf.ownerCity : -1;  // FUN_00517520
      const uint16_t col = owner == -1 ? rgb(8, 8, 8) : rf.state == 1 ? rgb(0, 0, 0xff) : cityColour(owner);
      if (r < refineryMainInst_.size()) marks[refineryMainInst_[r]] = {2, col};
      if (owner != -1 && r < refineryPlaceInst_.size())
        for (size_t k = 0; k < rf.places.size() && k < refineryPlaceInst_[r].size(); ++k)
          if (rf.places[k].torpedo && rf.places[k].level > 0) marks[refineryPlaceInst_[r][k]] = {1, col};  // +0x4C
    }
    for (size_t i = 0; i < outposts_.size(); ++i) {
      const Outpost& o = outposts_[i];
      if (i < outpostPlatformInst_.size())
        for (size_t k = 0; k < o.platforms.size() && k < outpostPlatformInst_[i].size(); ++k)
          if (o.platforms[k].box != 0) marks[outpostPlatformInst_[i][k]] = {1, cityColour(o.platforms[k].box)};
      if (i < outpostBuildingInst_.size())
        if (const int own = sarac::outpostOwner(o); own != 0) marks[outpostBuildingInst_[i]] = {3, cityColour(own)};
    }
  }
  for (const Instance& in : instances_) {
    const ObModel& ob = in.model->ob;
    const int ox = int(std::lround(in.pos.x)), oz = int(std::lround(in.pos.z)), oy = int(std::lround(in.pos.y));
    const int ddx = px - ox, ddz = pz - oz;
    if (std::abs(ddx) + std::abs(ddz) >= 0x249f1) continue;
    const auto mk = marks.find(int(&in - instances_.data()));
    const bool big = ob.maxX - ob.minX > 500 && ob.maxZ - ob.minZ > 500;
    if (!big && mk == marks.end()) continue;
    const int top = ob.maxY + oy - py;
    const uint16_t col = pal[palIdx((top >> (r + 8)) + kBase)];
    const int stamp = top << (S - hs);
    // FUN_0054ee50 computes in 32 bit (imul / idiv, wrapping like the original, e.g. at the 1000 m range)
    auto mul = [](int32_t x, int32_t y) { return int32_t(uint32_t(x) * uint32_t(y)); };
    auto add = [](int32_t x, int32_t y) { return int32_t(uint32_t(x) + uint32_t(y)); };
    auto sub = [](int32_t x, int32_t y) { return int32_t(uint32_t(x) - uint32_t(y)); };
    auto div = [](int32_t x, int32_t y) { return (x == INT32_MIN && y == -1) ? x : x / y; };
    const int32_t s2i = int32_t(s2);
    const int32_t cxl = div(sub(mul(sx, ddz), mul(sz, ddx)), s2i) + hw;
    const int32_t cyl = div(add(mul(sx, ddx), mul(sz, ddz)), s2i) + hh;
    const float dirX = in.full ? in.az.x : in.m02, dirZ = in.full ? in.az.z : in.m22;  // object +0x80/+0x88
    const int32_t odx = int32_t(std::lround(dirX * 1024.0f)), odz = int32_t(std::lround(dirZ * 1024.0f));
    const int32_t a6 = div(mul(add(mul(odx, sx), mul(odz, sz)), 0x400), s2i);
    const int32_t a7 = div(mul(sub(mul(odz, sx), mul(odx, sz)), 0x400), s2i);
    for (int a = ob.minX >> 8; big && a <= ob.maxX >> 8; ++a)
      for (int b = ob.minZ >> 8; b <= ob.maxZ >> 8; ++b) {
        const int32_t qx = add(sub(mul(a7, b), mul(a6, a)) >> 12, cxl), qy = add(add(mul(a6, b), mul(a7, a)) >> 12, cyl);
        if (qx <= 0 || qx >= w || qy <= 0 || qy >= h) continue;
        if (reliefActive()) put(int(qx), int(qy), col);
        B[size_t(qy) * bw + size_t(qx)] = stamp;  // line-of-sight buffer of the moving objects
      }
    if (mk == marks.end()) continue;
    const int mx = int(cxl), my = int(cyl);
    const uint16_t mc = mk->second.second;
    switch (mk->second.first) {  // FUN_0057668c (picture only)
      case 1:
        if (1 < mx && mx <= w - 2 && 1 < my && my <= h - 2) {
          put(mx, my, mc); put(mx - 1, my, mc); put(mx + 1, my, mc); put(mx, my - 1, mc); put(mx, my + 1, mc);
        }
        break;
      case 2:
        if (2 < mx && mx <= w - 3 && 2 < my && my <= h - 3) {
          for (int i = mx - 2; i <= mx + 2; ++i) { put(i, my - 2, mc); put(i, my + 2, mc); }
          for (int j = my - 1; j <= my + 1; ++j) { put(mx - 2, j, mc); put(mx + 2, j, mc); }
        }
        break;
      default:
        if (3 < mx && mx <= w - 4 && 3 < my && my <= h - 4) {
          for (int i = mx - 3; i <= mx + 3; ++i) { put(i, my - 3, mc); put(i, my - 2, mc); put(i, my + 2, mc); put(i, my + 3, mc); }
          for (int j = my - 1; j <= my + 1; ++j) { put(mx - 3, j, mc); put(mx - 2, j, mc); put(mx + 2, j, mc); put(mx + 3, j, mc); }
        }
        break;
    }
  }
  int selId = -1, selCode = -1;
  if (sonarRelief_ && (!ship_ || ship_->damagePercent(0x1c) <= 99)) {  // FUN_00415ee0 > 0
    selId = harvestSelectedId();
    selCode = harvestSelectedCode();
  }
  const uint16_t cyan = rgb(0, 0xff, 0xff);
  // moving objects DAT_006439b8 (FUN_0054d670 0x54dd30..): here the animals (type 0x2719, colour vtable +0x4C =
  // (255,255,0) FUN_00403370). Beyond 50000 cm a line-of-sight test through the height buffer; fish whose catch
  // matches the Ernte selection (FUN_00401a90 = carcass id / group) get a rounded frame. Dot = 2x2 at (x, y)
  // (FUN_005766b0)
  {
    const uint16_t yellow = rgb(0xff, 0xff, 0);
    // vtable +0x58 (animals; MAAT FUN_00470db0): only within the sensor range (3D distance FUN_0054d600)
    const long long sens = sensorRange();
    // position on the sonar and the line-of-sight test beyond 50000 cm (FUN_00576028) through the height buffer
    // FUN_0054d600: 3D distance with the world wrapped in x (DAT_00644f7c) and z (DAT_006494c0); the picture
    // position uses the same wrapped differences (0x54dd8d..)
    const int worldW = terrain_ ? int(terrain_->width * terrain_->cellSize) : 0;
    const int worldD = terrain_ ? int(terrain_->depth * terrain_->cellSize) : 0;
    auto wrap = [](int d, int size) {
      if (size <= 0) return d;
      if (size / 2 < d) return d - size;
      if (d < -(size / 2)) return d + size;
      return d;
    };
    auto project = [&](const Vec3& at, int& ix, int& iy, long long limit = -1) {  // limit: own vtable +0x58 range
      const int ax = int(std::lround(at.x)), ay = int(std::lround(at.y)), az = int(std::lround(at.z));
      const int ddx = wrap(px - ax, worldW), ddz = wrap(pz - az, worldD);
      if (fx::length3(ddx, py - ay, ddz) > (limit >= 0 ? limit : sens)) return false;
      const long long qx = ((long long)ddz * sx - (long long)ddx * sz) / s2 + hw;
      const long long qy = ((long long)ddz * sz + (long long)ddx * sx) / s2 + hh;
      if (qx < 2 || qx >= w - 1 || qy < 2 || qy >= h - 1) return false;
      if ((long long)ddx * ddx + (long long)ddz * ddz > 50000LL * 50000LL) {
        const int steps = int(std::max(std::abs(qx - hw), std::abs(qy - hh)));
        const long long target = ((long long)ay << (S - hs)) - yRef;
        for (int k = 1; k < steps; ++k) {
          const int bx = int(hw + 1 + (qx - hw) * k / steps), by = int(hh + 1 + (qy - hh) * k / steps);
          if (bx < 0 || by < 0 || bx >= bw || by >= bh) continue;
          if (B[size_t(by) * bw + size_t(bx)] > target * k / steps) return false;
        }
      }
      ix = int(qx);
      iy = int(qy);
      return true;
    };
    // police boats (type 0x271E): active ones, not during the first DAT_005b75a0 = 2000 ms of a new boat (state 4);
    // colour vtable +0x4C = FUN_0046d6f0: attacker bit (+0x350) red, home city (+0x3C1) blue, war (FUN_004c3760, none
    // in the single player) or expelled (+0x3CF, FUN_004bfcb0) red, otherwise green (Player +0x3F4 has no reader)
    for (const PoliceBoat& b : police_.boats()) {
      if (!b.active || (b.state == 4 && clockMs_ - b.stateStartMs < 2000.0)) continue;
      int ix, iy;
      if (!project(b.pos, ix, iy)) continue;
      const bool banned = player_ && ((player_->banned >> b.city) & 1);
      const uint16_t col = attacker_[size_t(b.city)] ? rgb(0xff, 0, 0)
                           : homeSelId_ == b.city + 1 ? rgb(0, 0, 0xff)
                           : banned || atWar(homeSelId_, b.city + 1) ? rgb(0xff, 0, 0) : rgb(0, 0xff, 0);
      for (int yy = 0; yy < 2; ++yy)
        for (int xx = 0; xx < 2; ++xx) put(ix + xx, iy + yy, col);
    }
    // foreign SARACs (type 0x4E22): vtable +0x58 NetworkPlayer_VisibleToPlayer FUN_00528af0 - not at all with +0x270
    // (the proxy is an escape capsule, OtherSarac_Ctor parameter 3) or +0x278 (its status bit +0x400: sonar artifact),
    // else 3D distance <= clamp(own sensitivity * its noise / 100, 25, 150) * 500; colour vtable +0x4C
    {
      const int sensVal = sensorValues().sensitivity;
      for (const RemoteSubs::View& v : remote_) {
        if (v.capsule || v.quiet) continue;
        const int reach = std::clamp(sensVal * v.noise / 100, 25, 150) * 500;
        int ix, iy;
        if (!project(v.pos, ix, iy, reach)) continue;
        const uint16_t col = remoteSonarColour(v);
        // asm 0x54dd50..0x54dd87: a proxy with the blind bit (+0x288, ANTISON) is skipped if its colour is red
        // (Gfx_Rgb(0xFF, 0, 0)) - only hostile SARACs vanish
        if (v.blind && col == rgb(0xff, 0, 0)) continue;
        for (int yy = 0; yy < 2; ++yy)
          for (int xx = 0; xx < 2; ++xx) put(ix + xx, iy + yy, col);
        ++remoteOnSonar_;
        // asm 0x54e2db..0x54e342: with the copy bit (+0x280) three more blips in the same colour at pos - offset
        // (x, z; y unchanged), re-entering the picture position at 0x54dda7 - after the range test FUN_00528af0, so
        // only the picture bounds and the line of sight apply
        if (auto g = copyGhosts_.find(v.station); v.copy && g != copyGhosts_.end())
          for (int k = 0; k < 3; ++k) {
            const Vec3 at{v.pos.x - float(g->second[size_t(2 * k)]), v.pos.y, v.pos.z - float(g->second[size_t(2 * k + 1)])};
            if (!project(at, ix, iy, std::numeric_limits<long long>::max())) continue;
            for (int yy = 0; yy < 2; ++yy)
              for (int xx = 0; xx < 2; ++xx) put(ix + xx, iy + yy, col);
            ++remoteOnSonar_;
          }
      }
    }
    // projectiles: colour vtable +0x4C = FUN_0052cc30 (255,0,0); torpedoes / harpoons / net package / net
    // FUN_00523310 (sensor range), guided torpedoes FUN_00525440 (only after the release +0x244, 1000 ms), depth
    // charges FUN_00522f50 (not with +0x148); mines and lasers are never shown (vtable +0x58 = FUN_00403260)
    {
      const uint16_t red = rgb(0xff, 0, 0);
      auto dot = [&](const Vec3& at) {
        int ix, iy;
        if (!project(at, ix, iy)) return;
        for (int yy = 0; yy < 2; ++yy)
          for (int xx = 0; xx < 2; ++xx) put(ix + xx, iy + yy, red);
      };
      for (const Torpedo& t : torpedoes_)
        if (!((t.target >= 0 || t.police >= 0) && t.ageMs < 1000)) dot(t.pos);
      if (net_) dot(net_->pos);
      for (const Mine& m : mines_)
        if (m.kind == 2 && !m.fixed && !m.stealth && !netMines_) dot(m.pos);
      for (const auto& [id, sm] : serverMines_)  // FUN_00522f50 for every depth charge, the foreign ones too
        if (sm.kind == 2 && !sm.fixed && !sm.stealth) dot(sm.pos);
      for (const WeaponCopy& c : weaponCopies_)  // copies of foreign weapons are movers like the own ones
        if (!c.hidden) dot(c.pos);
    }
    for (const AnimalPos& ap : animalsNear(float(range) * 1.5f)) {
      int ix, iy;
      if (!project(ap.pos, ix, iy)) continue;
      const AnimalType& ty = animals_.types()[size_t(animals_.animals()[size_t(ap.index)].type)];
      bool frame = false;
      if (selId >= 1) frame = ty.trupIndex == selId;
      else if (selId == 0)
        if (const CatalogItem* c = catalog_.find(ty.trupIndex)) frame = goodsCode(*c) == selCode;
      if (frame && ix > 2 && ix < w - 4 && iy > 2 && iy < h - 4) {  // asm 0x54e156: rounded frame, colour (0,255,255)
        for (int i = 0; i < 2; ++i) {
          put(ix + i, iy - 2, cyan); put(ix + i, iy + 3, cyan);  // FUN_00465570 rows y-2 / y+3, x..x+1
          put(ix - 2, iy + i, cyan); put(ix + 3, iy + i, cyan);  // FUN_00465470 columns x-2 / x+3, y..y+1
        }
        put(ix - 1, iy - 1, cyan); put(ix + 2, iy - 1, cyan);  // FUN_0057668c corners
        put(ix - 1, iy + 2, cyan); put(ix + 2, iy + 2, cyan);
      }
      for (int yy = 0; yy < 2; ++yy)  // FUN_005766b0(x, y): 2x2 at x..x+1, y..y+1
        for (int xx = 0; xx < 2; ++xx) put(ix + xx, iy + yy, yellow);
    }
  }
  // resources in the 7x7 cells around the player: marked (0,255,255) if they match the Ernte selection and the
  // chromatograph works; artifacts (id > 0x9F) within 5000 disturb the picture (+0x48).
  long long nearest = 20000;
  std::vector<Spawn> sp;
  spawnsNear(sp, 3);
  for (const Spawn& s : sp) {
    const int ac = s.item->id;
    bool mark = false;
    if (selId >= 1) {
      mark = ac == selId || (selCode == 1 && ac == selId - 30);
    } else if (selId == 0) {
      mark = goodsCode(*s.item) == selCode;
      if (!mark && selCode == 1)
        if (const CatalogItem* refined = catalog_.find(ac + 30)) mark = goodsCode(*refined) == 1;
    }
    if (mark) {
      const int ddx = px - int(std::lround(s.pos.x)), ddz = pz - int(std::lround(s.pos.z));
      const long long qx = ((long long)ddz * sx - (long long)ddx * sz) / s2 + hw;
      const long long qy = ((long long)ddz * sz + (long long)ddx * sx) / s2 + hh;
      if (qx > 1 && qx < w - 1 && qy > 1 && qy < h - 1) put(int(qx), int(qy), cyan);
    }
    if (ac > 0x9f) {
      const Vec3 d = s.pos - sub_.pos;
      nearest = std::min(nearest, (long long)std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z));  // FUN_0054d600
    }
  }
  nearest = std::max(nearest, 625LL);
  const int q = int(5000 / nearest);
  sonarNoise_ = q == 0 ? 0 : q * 4 + 1;
  // own position: red cross +-2 at the picture centre
  const uint16_t red = rgb(0xff, 0, 0);
  for (int i = -2; i <= 2; ++i) { put(hw, hh + i, red); put(hw + i, hh, red); }
  // range circles (Player +0x280, FUN_0054ec20): two radii per range, (0,150,0), label "%d" metres in (0,255,0)
  const uint16_t green = rgb(0, 0xff, 0);
  if (sonarCircles_) {
    const int r1 = range <= 25000 ? 10000 : range <= 50000 ? 20000 : 40000;
    const int len = int(std::sqrt(double(s2)));
    for (int R : {r1, 2 * r1}) {
      const int rp = int((long long)len * R / s2);
      if (rp >= hw || rp >= hh) continue;
      const uint16_t cc = rgb(0, 0x96, 0);
      int lx = 0, ly = 0;
      for (int k = 1; k < 0x3ff; ++k) {  // quarter circle, 4096 = 360 deg (FUN_004c5900 / FUN_004c58b0)
        const double a = k * 2.0 * 3.14159265358979 / 4096.0;
        const int x = int(std::sin(a) * 1024.0) * rp >> 10, y = int(std::cos(a) * 1024.0) * rp >> 10;
        if (x == lx && y == ly) continue;
        if (x > 8) { put(hw + x, hh - y, cc); put(hw - x, hh - y, cc); }  // gap at the top for the label
        put(hw + x, hh + y, cc);
        put(hw - x, hh + y, cc);
        lx = x;
        ly = y;
      }
      sonarTexts_.push_back({sonX_ + hw, sonY_ + hh - rp - 1, std::to_string(R / 100), green, true});
    }
  }
  // map square of the player (FUN_0054f3a0): "%c%d%d" at (7, h - 13)
  sonarTexts_.push_back({sonX_ + 7, sonY_ + h - 13, mapSquare(float(px), float(pz)), green, false});
  // autopilot target (+0x30C, +0x314..+0x31C): cross (0,255,0) when |dx|+|dz| <= 150000 and |dy| <= 100000, distance
  // "%6ld" m at (w/2 - 30, h - 10) (FUN_0054d670 asm 0x54eb86: FUN_00465470 x, y-2..y+2 / FUN_00465570 x-2..x+2, y)
  if (navSet_ && terrain_) {
    const int tx = int(navX_), tz = int(navZ_);
    const int ty = int(groundHeight(navX_, navZ_)) + navHeightM_ * 100;
    const int ddx = px - tx, ddz = pz - tz;
    if (std::abs(ddx) + std::abs(ddz) < 0x249f1 && std::abs(ty - py) < 0x186a1) {
      const long long qx = ((long long)ddz * sx - (long long)ddx * sz) / s2 + hw;
      const long long qy = ((long long)ddz * sz + (long long)ddx * sx) / s2 + hh;
      if (qx > 2 && qx < w - 2 && qy > 2 && qy < h - 2) {
        for (int i = -2; i <= 2; ++i) { put(int(qx) + i, int(qy), green); put(int(qx), int(qy) + i, green); }
        const int dist = fx::length3(-ddx, ty - py, -ddz);  // FUN_00575e72, / 100 towards zero
        char buf[16];
        std::snprintf(buf, sizeof buf, "%6ld", long(dist / 100));
        sonarTexts_.push_back({sonX_ + w / 2 - 30, sonY_ + h - 10, buf, green, false});
      }
    }
  }
  if (sonarTextRenderer_)  // the texts are part of the picture (FUN_0054d670) and are shifted with it
    for (const SonarText& t : sonarTexts_)
      sonarTextRenderer_(sonarPix_, w, h, t.x - sonX_, t.y - sonY_, t.text, t.color, t.centred);
}

// FUN_0043ba80: blit the last picture; with artifact disturbance (+0x48 > 0) rows 1..h-2 are shifted by
// (sin(3t + 32 row) * noise >> 12) + random(-k, k), k = (noise - 2) / 8 + 1 (sine table 1024 = 360 deg, +-1024).
void World::drawMiniSonar(uint16_t* fb) { drawMiniSonarAt(fb, 535, 375, 100, 100); }

void World::drawMiniSonarAt(uint16_t* fb, int x, int y, int w, int h) {
  // swap the cockpit sonar state with the mini view's own picture, draw, swap back
  std::swap(sonarPix_, miniPix_);
  std::swap(sonarTexts_, miniTexts_);
  std::swap(sonarLast_, miniLast_);
  const int ox = sonX_, oy = sonY_, ow = sonW_, oh = sonH_;
  if (miniRect_ != std::array<int, 4>{x, y, w, h}) {  // moved into / out of a dialog widget: new picture at once
    miniRect_ = {x, y, w, h};
    sonarLast_ = clockMs_ - 0x201;
  }
  sonX_ = x; sonY_ = y; sonW_ = w; sonH_ = h;
  drawSonar(fb);
  sonX_ = ox; sonY_ = oy; sonW_ = ow; sonH_ = oh;
  std::swap(sonarPix_, miniPix_);
  std::swap(sonarTexts_, miniTexts_);
  std::swap(sonarLast_, miniLast_);
}

void World::drawSonar(uint16_t* fb) {
  if (clockMs_ - sonarLast_ > 0x200) {
    renderSonar();
    sonarLast_ = clockMs_;
  }
  const int w = sonW_, h = sonH_;
  if (sonarPix_.size() != size_t(w) * size_t(h)) return;
  const int n = int(sonarPix_.size());
  const int k = (sonarNoise_ - 2) / 8 + 1;  // cdq / and 7 / sar 3: towards zero
  for (int y = 0; y < h; ++y) {
    int off = 0;
    if (sonarNoise_ > 0 && y > 0 && y < h - 1) {
      // FUN_0047b0e0(3t + 32y) = round(1024 sin(a * 2pi / 1024)) (table, by formula); * noise / 4096 towards zero;
      // FUN_0047b1f0(-k, k) = rand() % (2k + 1) - k with MSVC rand (global state seeded from the system timer
      // FUN_0047b230 and reseeded elsewhere - not reproducible in the original either; own state here)
      const int a = int((uint32_t(clockMs_) * 3u + uint32_t(32 * y)) & 0x3ffu);
      const int sn = int(std::lround(1024.0 * std::sin(double(a) * 2.0 * 3.14159265358979323846 / 1024.0)));
      sonarRng_ = sonarRng_ * 0x343fdu + 0x269ec3u;
      const int rnd = int((sonarRng_ >> 16) & 0x7fffu);
      off = sn * sonarNoise_ / 4096 + rnd % (2 * k + 1) - k;
    }
    for (int x = 0; x < w; ++x) {
      const int src = std::clamp(y * w + x + off, 0, n - 1);  // the original reads across row ends
      const int sxp = sonX_ + x, syp = sonY_ + y;
      if (sxp >= 0 && sxp < 640 && syp >= 0 && syp < 480) fb[syp * 640 + sxp] = sonarPix_[size_t(src)];
    }
  }
}

// FUN_00443e40: map section centred on the player, wrapping like the world (torus), city markers, player cross and
// a 32 px heading line. Map pixel = cell * mapSize / 1024 (cells from FUN_00443be0/FUN_00443c60).
void World::drawMapDisplay(uint16_t* fb) {
  if (!gameMap_ || !terrain_) return;
  const Image& m = *gameMap_;
  auto rgb = [](int r, int g, int b) { return uint16_t(((r & 0xf8) << 8) | ((g & 0xfc) << 3) | (b >> 3)); };
  auto col = [&](float wx) { return (int(std::floor(wx / 4096.0f)) + 512) & 1023; };   // +0x4C offset, +0x30 mask
  auto row = [&](float wz) { return (512 - int(std::floor(wz / 4096.0f)) - 1) & 1023; };  // +0x50 - z - 1
  const int pcx = col(sub_.pos.x) * m.width / 1024, pcy = row(sub_.pos.z) * m.height / 1024;
  for (int y = 0; y < dispH_; ++y)
    for (int x = 0; x < dispW_; ++x) {
      const int mx = ((pcx - dispW_ / 2 + x) % m.width + m.width) % m.width;
      const int my = ((pcy - dispH_ / 2 + y) % m.height + m.height) % m.height;
      fb[(dispY_ + y) * 640 + dispX_ + x] = m.pixels16[size_t(my) * m.width + mx];
    }
  auto rel = [&](int v, int centre, int size) {  // wrap the difference into [-size/2, size/2]
    int d = v - centre;
    if (d > size / 2) d -= size;
    if (d < -size / 2) d += size;
    return d;
  };
  auto plot = [&](int x, int y, uint16_t c) {
    if (x >= 0 && y >= 0 && x < dispW_ && y < dispH_) fb[(dispY_ + y) * 640 + dispX_ + x] = c;
  };
  // cities (DAT_00639700, FUN_00443e40): colour FUN_004223b0 (own +0x3C1 blue, banned (FUN_004bfcb0, +0x3CF bit) or
  // at war red, otherwise green); only drawn when not green (compared with FUN_0045c500(0,255,0)), as the 11x11
  // ellipse FUN_00443ce0(x, y, 11, 11, 1): for angles 1..0x3FE the four points (x +- sin(a)*rx >> 10, y +- cos(a)*ry
  // >> 10), rx = ry = 5, sin/cos from the EXE table 0x5C7B04 (trunc(1024*cos), FUN_004c5900/FUN_004c58b0).
  // Position = city +0x10/+0x14 = CI$ MAPX/MAPZ (map pixels; e.g. Gabriel X 481 DX 10 -> (481+5)*450/1024 = 213).
  static const int kSelId[] = {2, 3, 4, 1};
  if (cosTable_.empty()) {
    cosTable_.resize(0x401);
    if (!vfs_.readExe(0x5C7B04, cosTable_.data(), cosTable_.size() * 2))
      for (int a = 0; a <= 0x400; ++a) cosTable_[size_t(a)] = int16_t(1024.0 * std::cos(a * 6.283185307179586 / 4096.0));
  }
  auto ellipse = [&](int x, int y, int w, int h, int rings, uint16_t k) {  // FUN_00443ce0 (first quadrant only)
    int ry = h >> 1;
    const int d = (w >> 1) - ry;
    int px = 0, py = 0;
    for (; rings > 0; --rings, --ry)
      for (int a = 1; a < 0x3ff; ++a) {
        const int ex = cosTable_[size_t(0x400 - a)] * (d + ry) >> 10, ey = cosTable_[size_t(a)] * ry >> 10;
        if (ex == px && ey == py) continue;
        plot(x + ex, y - ey, k); plot(x - ex, y - ey, k); plot(x - ex, y + ey, k); plot(x + ex, y + ey, k);
        px = ex; py = ey;
      }
  };
  const int bannedMask = player_ ? player_->banned : 0;
  for (size_t ci = 0; ci < cities_.size() && ci < 4; ++ci) {
    const City& c = cities_[ci];
    const int cx = c.mapX, cy = c.mapZ;
    const int x = rel(cx, pcx, m.width) + dispW_ / 2, y = rel(cy, pcy, m.height) + dispH_ / 2;
    if (x < 6 || x >= dispW_ - 6 || y < 6 || y >= dispH_ - 6) continue;
    const int sel = kSelId[ci];
    const bool own = !homeCity_.empty() && homeSelId_ == sel;
    if (!own && !((bannedMask >> (sel - 1)) & 1)) continue;  // green: not drawn
    ellipse(x, y, 11, 11, 1, own ? rgb(0, 0, 0xff) : rgb(0xff, 0, 0));
  }
  // outposts (DAT_00643964): colour FUN_0045c500(0,0,0) without owner (+8 == 0), else the owner city colour
  // (FUN_004223b0). Marker (asm 0x4443ca): vertical lines x-2/x+2 and horizontal lines y-2/y+2, each from -2..+2
  auto marker = [&](float wx, float wz, uint16_t k) {
    const int x = rel(col(wx) * m.width / 1024, pcx, m.width) + dispW_ / 2;
    const int y = rel(row(wz) * m.height / 1024, pcy, m.height) + dispH_ / 2;
    if (x < 3 || x >= dispW_ - 3 || y < 3 || y >= dispH_ - 3) return;
    for (int i = -2; i <= 2; ++i) { plot(x + i, y - 2, k); plot(x + i, y + 2, k); plot(x - 2, y + i, k); plot(x + 2, y + i, k); }
  };
  for (const Outpost& o : outposts_) {  // owner colour FUN_004223b0 (own blue, expelled red, else green)
    const int own = sarac::outpostOwner(o);
    marker(float(o.x), float(o.z), own == 0 ? rgb(0, 0, 0) : cityColour565(own));
  }
  // own refineries (DAT_0064372c, +0x54 == 1; asm 0x44449e): colour (0,0,255), a 2 px wide cross: vertical lines
  // x and x-1 from y-3..y+2, horizontal lines y and y-1 from x-3..x+2
  for (const Refinery& r : refineries_.refineries) {
    if (r.state != 1) continue;
    const int x = rel(col(float(r.x)) * m.width / 1024, pcx, m.width) + dispW_ / 2;
    const int y = rel(row(float(r.z)) * m.height / 1024, pcy, m.height) + dispH_ / 2;
    if (x < 3 || x >= dispW_ - 3 || y < 3 || y >= dispH_ - 3) continue;
    for (int i = -3; i <= 2; ++i) {
      plot(x, y + i, rgb(0, 0, 0xff)); plot(x - 1, y + i, rgb(0, 0, 0xff));
      plot(x + i, y, rgb(0, 0, 0xff)); plot(x + i, y - 1, rgb(0, 0, 0xff));
    }
  }
  if (player_)  // cameras (DAT_00642a64, FUN_00443e40 0x4442e1): cross +-2 in (255,255,0), only 2 px inside the display
    for (const Player::Camera& c : player_->cameras) {
      const int x = rel(col(c.x) * m.width / 1024, pcx, m.width) + dispW_ / 2;
      const int y = rel(row(c.z) * m.height / 1024, pcy, m.height) + dispH_ / 2;
      if (x < 2 || x >= dispW_ - 2 || y < 2 || y >= dispH_ - 2) continue;
      for (int i = -2; i <= 2; ++i) { plot(x, y + i, rgb(0xff, 0xff, 0)); plot(x + i, y, rgb(0xff, 0xff, 0)); }
    }
  if (autopilot_) {  // autopilot target (+0x30C, +0x314/+0x31C; asm 0x44455d): (0,255,0) cross +-2, 2 px inside
    const int x = rel(col(navX_) * m.width / 1024, pcx, m.width) + dispW_ / 2;
    const int y = rel(row(navZ_) * m.height / 1024, pcy, m.height) + dispH_ / 2;
    if (x >= 2 && x < dispW_ - 2 && y >= 2 && y < dispH_ - 2)
      for (int i = -2; i <= 2; ++i) { plot(x + i, y, rgb(0, 0xff, 0)); plot(x, y + i, rgb(0, 0xff, 0)); }
  }
  // player: red cross +-2 and heading line (dir * 1024 >> 5 = 32 px)
  const uint16_t red = rgb(0xff, 0, 0);
  const int cx = dispW_ / 2, cy = dispH_ / 2;
  for (int i = -2; i <= 2; ++i) { plot(cx + i, cy, red); plot(cx, cy + i, red); }
  const float hx = std::sin(sub_.yaw) * 32.0f, hy = -std::cos(sub_.yaw) * 32.0f;  // map north = -z... (+z = up)
  for (int i = 0; i <= 32; ++i) plot(cx + int(hx * i / 32), cy + int(hy * i / 32), red);
}

// Navigation map (450 x 450 at ox, oy; FUN_004a1220 of the map object DAT_006412d4): cities FUN_004a0eb0 (the four
// player cities as in the cockpit, 11 x 11 ellipse), then vtable 0: FUN_004a1820 adds the navigation point
// (FUN_004a18f0: filled 5 x 5 square in (80,255,180) when set, and a line player -> point in that colour); cameras
// FUN_004a12c0 (+0x28: cross x-2..x+2 / y-2..y+2 in (255,255,0), the selected one (+0x34) over a filled square in +0x30 =
// (255,0,0) on PHOTO, black = none otherwise); outposts FUN_004a1660 (frame x-2..x+2 / y-2..y+2, owner colour);
// own refineries FUN_004a1480 (+0x2E (0,0,255): two-pixel cross -3..+2); player FUN_004a10a0 (red cross +-2 and the
// heading line forward (+0x80, +0x88) normalised >> 5). All marker extents are clamped to the map (0 .. size - 1).
void World::drawNavMap(uint16_t* fb, int ox, int oy, int mode, int selCamera, bool navSet, float navX, float navZ) {
  if (!terrain_) return;
  const int W = 450, H = 450;
  auto rgb = [](int r, int g, int b) { return uint16_t(((r & 0xf8) << 8) | ((g & 0xfc) << 3) | (b >> 3)); };
  auto toMap = [&](float wx, float wz, int& x, int& y) {  // FUN_004a0d00
    const int col = (int(std::floor(wx / 4096.0f)) + 512) & 1023, row = (512 - int(std::floor(wz / 4096.0f)) - 1) & 1023;
    x = col * W / 1024;
    y = row * H / 1024;
  };
  auto plot = [&](int x, int y, uint16_t c) {
    if (x >= 0 && y >= 0 && x < W && y < H) fb[(oy + y) * 640 + ox + x] = c;
  };
  auto line = [&](int x0, int y0, int x1, int y1, uint16_t c) {  // FUN_00465b30
    const int dx = std::abs(x1 - x0), dy = -std::abs(y1 - y0), sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    for (;;) {
      plot(x0, y0, c);
      if (x0 == x1 && y0 == y1) break;
      const int e2 = 2 * err;
      if (e2 >= dy) { err += dy; x0 += sx; }
      if (e2 <= dx) { err += dx; y0 += sy; }
    }
  };
  auto clampLo = [](int v, int d) { return v < d + 1 ? 0 : v - d; };
  auto clampHi = [](int v, int d, int size) { return v < size - d ? v + d : size - 1; };
  auto inside = [&](int x, int y) { return x >= 0 && x < W && y >= 0 && y < H; };
  if (cosTable_.empty()) {
    cosTable_.resize(0x401);
    if (!vfs_.readExe(0x5C7B04, cosTable_.data(), cosTable_.size() * 2))
      for (int a = 0; a <= 0x400; ++a) cosTable_[size_t(a)] = int16_t(1024.0 * std::cos(a * 6.283185307179586 / 4096.0));
  }
  {  // cities (as FUN_00443e40: own blue, banned red, others green = not drawn)
    static const int kSelId[] = {2, 3, 4, 1};
    const int bannedMask = player_ ? player_->banned : 0;
    for (size_t ci = 0; ci < cities_.size() && ci < 4; ++ci) {
      const int sel = kSelId[ci];
      const bool own = !homeCity_.empty() && homeSelId_ == sel;
      if (!own && !((bannedMask >> (sel - 1)) & 1)) continue;
      const uint16_t k = own ? rgb(0, 0, 0xff) : rgb(0xff, 0, 0);
      const int x = cities_[ci].mapX, y = cities_[ci].mapZ;
      int ry = 5, px = 0, py = 0;
      for (int a = 1; a < 0x3ff; ++a) {
        const int ex = cosTable_[size_t(0x400 - a)] * ry >> 10, ey = cosTable_[size_t(a)] * ry >> 10;
        if (ex == px && ey == py) continue;
        plot(x + ex, y - ey, k); plot(x - ex, y - ey, k); plot(x - ex, y + ey, k); plot(x + ex, y + ey, k);
        px = ex; py = ey;
      }
    }
  }
  int pxp, pyp;
  toMap(sub_.pos.x, sub_.pos.z, pxp, pyp);
  if (mode == 1 && navSet) {  // FUN_004a18f0
    int x, y;
    toMap(navX, navZ, x, y);
    const uint16_t k = rgb(0x50, 0xff, 0xb4);
    for (int yy = clampLo(y, 2); yy <= clampHi(y, 2, H); ++yy)
      for (int xx = clampLo(x, 2); xx <= clampHi(x, 2, W); ++xx) plot(xx, yy, k);
    line(pxp, pyp, x, y, k);
  }
  if (player_)  // FUN_004a12c0
    for (size_t i = 0; i < player_->cameras.size(); ++i) {
      int x, y;
      toMap(player_->cameras[i].x, player_->cameras[i].z, x, y);
      if (!inside(x, y)) continue;
      const int x0 = clampLo(x, 2), x1 = clampHi(x, 2, W), y0 = clampLo(y, 2), y1 = clampHi(y, 2, H);
      if (mode == 0 && int(i) == selCamera)  // +0x30 = (255,0,0) on PHOTO; black (= no fill) on the others
        for (int yy = y0; yy <= y1; ++yy)
          for (int xx = x0; xx <= x1; ++xx) plot(xx, yy, rgb(0xff, 0, 0));
      line(x0, y, x1, y, rgb(0xff, 0xff, 0));
      line(x, y0, x, y1, rgb(0xff, 0xff, 0));
    }
  for (const Outpost& o : outposts_) {  // FUN_004a1660: no owner black, else the owner city colour
    int x, y;
    toMap(float(o.x), float(o.z), x, y);
    if (!inside(x, y)) continue;
    const int own = sarac::outpostOwner(o);
    const uint16_t k = own == 0 ? rgb(0, 0, 0) : cityColour565(own);
    const int x0 = clampLo(x, 2), x1 = clampHi(x, 2, W), y0 = clampLo(y, 2), y1 = clampHi(y, 2, H);
    line(x0, y0, x1, y0, k); line(x1, y0, x1, y1, k); line(x0, y1, x1, y1, k); line(x0, y0, x0, y1, k);
  }
  for (const Refinery& r : refineries_.refineries) {  // FUN_004a1480: own refineries (+0x54 == 1)
    if (r.state != 1) continue;
    int x, y;
    toMap(float(r.x), float(r.z), x, y);
    if (!inside(x, y)) continue;
    const uint16_t k = rgb(0, 0, 0xff);
    const int x0 = clampLo(x, 3), x1 = clampHi(x, 2, W), y0 = clampLo(y, 3), y1 = clampHi(y, 2, H);
    line(x0, y, x1, y, k); line(x0, y - 1, x1, y - 1, k); line(x, y0, x, y1, k); line(x - 1, y0, x - 1, y1, k);
  }
  if (inside(pxp, pyp)) {  // FUN_004a10a0
    const uint16_t red = rgb(0xff, 0, 0);
    line(pxp - 2, pyp, pxp + 2, pyp, red);
    line(pxp, pyp - 2, pxp, pyp + 2, red);
    int d[3] = {sub_.fwdRow()[0], 0, sub_.fwdRow()[2]};
    if (fx::length3(d[0], 0, d[2]) > 9) fx::norm1024(d);
    line(pxp, pyp, pxp + (d[0] >> 5), pyp - (d[2] >> 5), red);
  }
}

void World::initRadio() {
  const Radio::Mode m = !combat_ ? Radio::Mode::Full : combatFfa_ ? Radio::Mode::FreeForAll : Radio::Mode::TeamCombat;
  radio_.init(m, homeSelId_, [this](int id) { return catalog_.text(id); }, radioCities_);
  radio_.setNewsSource([this](int city) { return cityNewsFor(city); });
  radio_.refreshNews();  // Game_StartMode 0x476e6e: Radio_SetSlot(3, 0x3DD + city) fills the own news
}

// Radio_FillNews FUN_0041f8a0 with what this world knows. **assumption** A240: offline only the war sources (beacon
// prize, transports of cities at war - wars only in the combat modes) and the start mission {Passage, item 40, 25000 kg}
// (FUN_0047f1d0, A08); attacks and structure missions come from the server (Phase F), the Japanese argument order is
// not swapped
void World::outpostLaunch(int oi, int place, int city, bool own, bool refused, const Vec3& pos,
                          const std::array<int, 3>& dir) {
  if (oi < 0 || oi >= int(outposts_.size()) || place < 0 || place >= int(outposts_[size_t(oi)].platforms.size())) return;
  if (own) {
    const bool mine = outpostPending_.outpost == oi && outpostPending_.platform == place;
    outpostPending_ = {};
    if (!mine || refused) return;  // 0x43 FUN_004a5dc0: +0xBC = 0, the device stays
    // FUN_005120e0 with the active CITY_n_CONTROL_BOX: still in the weapon bay?
    const int bay = player_ ? weapons::weaponBay(*player_, player_->activeWeapon) : -1;
    const CatalogItem* it = bay >= 0 ? catalog_.find(player_->cargo[size_t(bay)]) : nullptr;
    if (!it || it->keyword != "CITY_" + std::to_string(city) + "_CONTROL_BOX") return;
    (void)launchControlBox(oi, place, city);
    return;
  }
  if (refused) return;
  BoxFlight bf;  // FUN_0051d520 copy at the launcher's start point with his heading
  bf.pos = pos;
  bf.dir = dir;
  bf.outpost = oi;
  bf.place = place;
  bf.city = city;
  bf.copy = true;
  if (!boxModel_) boxModel_ = model("object\\remote\\contbox\\box.ob");
  boxFlights_.push_back(bf);
}

void World::applyOutpostBox(int oi, int place, int city, int damage, int playerCity, int rank, const std::string& name) {
  if (oi < 0 || oi >= int(outposts_.size()) || place < 0 || place >= int(outposts_[size_t(oi)].platforms.size())) return;
  OutpostPart& p = outposts_[size_t(oi)].platforms[size_t(place)];
  p.box = city;  // FUN_0051bc50
  p.boxDamage = damage;
  p.ownerCity = playerCity;  // FUN_0051be60
  p.ownerRank = rank;
  p.ownerName = name;
  const std::string msg = controlBoxPlaced(oi);  // FUN_0051cbb0 + "%s %s" .. 239 with an owner
  if (!msg.empty()) { message_ = msg; nextMessageMs_ = 5000; }
}

bool World::applyOutpostDamage(int oi, int place, int damage, bool destroyed) {
  if (oi < 0 || oi >= int(outposts_.size()) || place < 0 || place >= int(outposts_[size_t(oi)].platforms.size()))
    return false;
  Outpost& o = outposts_[size_t(oi)];
  OutpostPart& p = o.platforms[size_t(place)];
  if (!destroyed) {  // FUN_0051cc80
    p.boxDamage = damage;
    return false;
  }
  const int ownerBefore = sarac::outpostOwner(o);
  p.box = 0;  // FUN_0051cbf0 -> FUN_0051be40
  p.boxDamage = 0;
  p.ownerCity = p.ownerRank = 0;
  p.ownerName.clear();
  refreshOutpost(oi);
  if (ownerBefore != 0) {  // "%s %s" + kind + 255 "ist deaktiviert"
    const int kindText = o.kind == Outpost::SupplyShop ? 47 : o.kind == Outpost::Repair ? 282 : 283;
    message_ = cityNameBySel(ownerBefore) + " " + catalog_.text(281) + " " + catalog_.text(kindText) + " " +
               catalog_.text(255);
    nextMessageMs_ = 5000;
  }
  return true;
}

void World::applyOutpostInfo(int oi, int home, const std::vector<std::array<int, 4>>& boxes,
                             const std::vector<std::string>& names) {
  if (oi < 0 || oi >= int(outposts_.size())) return;
  Outpost& o = outposts_[size_t(oi)];
  for (size_t k = 0; k < o.platforms.size() && k < boxes.size(); ++k) {
    OutpostPart& p = o.platforms[k];
    p.box = boxes[k][0];
    p.boxDamage = boxes[k][1];
    p.ownerCity = boxes[k][2];
    p.ownerRank = boxes[k][3];
    p.ownerName = k < names.size() ? names[k] : std::string();
  }
  o.home = home;  // +0xC from byte 5
  refreshOutpost(oi);
}

void World::outpostMission(int oi, int city, bool start) {
  if (oi < 0 || oi >= int(outposts_.size())) return;
  Outpost& o = outposts_[size_t(oi)];
  if (start) {  // FUN_004a7b10: the home city's -> +0x64, else +0x68
    if (o.home != 0 && o.home == city) o.recapture = city;
    else o.conquest = city;
  } else if (o.recapture == city) {  // FUN_004a7b70
    o.recapture = 0;
  } else if (o.conquest == city) {
    o.conquest = 0;
  }
  radio_.refreshNews();  // FUN_0041f9f0
}

void World::outpostAlarm(int oi) {
  if (oi < 0 || oi >= int(outposts_.size())) return;
  outposts_[size_t(oi)].attackedMs = int64_t(clockMs_);
  radio_.refreshNews();
}

void World::outpostPlayer(int oi, int place, int city, int rank) {
  if (oi < 0 || oi >= int(outposts_.size()) || place < 0 || place >= int(outposts_[size_t(oi)].platforms.size())) return;
  outposts_[size_t(oi)].platforms[size_t(place)].ownerCity = city;
  outposts_[size_t(oi)].platforms[size_t(place)].ownerRank = rank;
}

Radio::News World::cityNewsFor(int city) const {
  CityNewsInput in;
  in.text = [this](int id) { return catalog_.text(id); };
  for (int c = 1; c <= 6; ++c) in.cityName[size_t(c)] = cityNameBySel(c);
  in.atWar = [this](int a, int b) { return atWar(a, b); };
  in.beaconPrize = prizes_.beacon;
  in.transportPrize = prizes_.transport[1];
  in.strategicPrize = prizes_.remote[7];
  in.structurePrize = prizes_.remote[6];
  if (!combat_)  // FUN_004730e0 (full game only)
    for (const CityMission& m : missions())  // offline the start entry, online the server's (0x72 / 0x74)
      if (const CatalogItem* it = catalog_.find(m.id)) in.missions.push_back({m.city, it->name, m.amount});
  for (const Transport& t : transports_)
    in.transports.push_back({t.citySel, mapSquare(t.pos.x, t.pos.z), t.attackedMs, t.phase != 0});
  // FUN_00519370: refineries with an owner city and their last alarm (0x8E); own: the home city (A254)
  for (size_t r = 0; r < refineries_.refineries.size() && r < refineryAttackedMs_.size(); ++r) {
    const Refinery& rf = refineries_.refineries[r];
    const int c = rf.state == 1 && player_ ? player_->lastHome : rf.ownerCity;
    if (c > 0 && refineryAttackedMs_[r] > 0) in.refineries.push_back({c, mapSquare(float(rf.x), float(rf.z)), refineryAttackedMs_[r]});
  }
  // FUN_0051d140: the outposts with their owner, last alarm and missions (online)
  for (const Outpost& o : outposts_)
    in.outposts.push_back({sarac::outpostOwner(o), mapSquare(float(o.x + o.sizeX / 2), float(o.z + o.sizeZ / 2)),
                           o.attackedMs, o.recapture, o.conquest});
  in.nowMs = int64_t(clockMs_);
  const CityNews n = cityNews(city, in);
  return {n.lines, n.newestAttackMs};
}

bool World::radioEnter() {
  // FUN_0045fd10: FUN_00532b60 = cockpit shown and Socrates mode 3; then FUN_0041cc80
  if (view_ != View::Cockpit || cockpitMode_ != 3 || radio_.typing()) return false;
  const int r = radio_.beginInput(jammed());
  if (r > 0) {  // FUN_0043a880(1, 3000, text)
    message_ = catalog_.text(r);
    nextMessageMs_ = 3000;
  }
  return r == 0;
}

bool World::radioMainChannel() {
  if (view_ != View::Cockpit || cockpitMode_ != 3 || combat_ || radio_.typing()) return false;
  const int r = radio_.beginNumber();
  if (r > 0) {  // FUN_0043a880(1, 3000, DAT_0060ec40)
    message_ = catalog_.text(r);
    nextMessageMs_ = 3000;
  }
  return r == 0;
}

bool World::radioCycle() {
  if (view_ != View::Cockpit || cockpitMode_ != 3) return false;  // FUN_0045fda0: FUN_00532b60
  radio_.cycle();
  return true;
}

void World::radioText(const std::string& cp1252) {
  for (char c : cp1252) radio_.typeChar(static_cast<unsigned char>(c));
}

void World::radioKey(int c) {
  if (c == 8) radio_.backspace();
  else if (c == 0x1B) radio_.cancel();
  else if (c == 0x0D) {
    if (auto s = radio_.commit()) radioSay(*s);
  }
}

void World::radioSay(const std::string& text) {
  const size_t first = text.find_first_not_of(' ');
  if (first == std::string::npos) return;
  const std::string s = text.substr(first);
  const int ch = radio_.currentChannel();
  // the input is not offered then; in a city (DAT_005dbd44) the jammer does not count (FUN_0041cc80)
  if (!Radio::maySend(ch, radio_.ownCity()) || (jammed() && !radioInCity_ && ch != 3)) return;
  if (ch == 3 && !(ship_ && ship_->usePower(5))) return;  // "Satellit": FUN_004168b0(5)
  // FUN_0041c740 with sender 0: online only sent (FUN_004ac240, 0x08), offline into the log as "Du"
  if (netChat_) radioOut_.push_back({ch, s});
  else radio_.addMessage(ch, Radio::Sender::Own, catalog_.text(29), s, int64_t(clockMs_));
}

// trade dialog 0x36, line 400: on the trade room DAT_00603728 (Chat_AddMessage lets it through while jammed - the
// jam test skips dialog 0x36, asm 0x41c7a0..)
void World::tradeSay(const std::string& text) {
  const size_t first = text.find_first_not_of(' ');
  const int ch = radio_.tradeChannel();
  if (first == std::string::npos || ch == 0 || !netChat_) return;
  radioOut_.push_back({ch, text.substr(first)});
}

std::vector<std::string> World::tradeLines() const {  // FUN_004ef190: "%s : %s" (0x5d3c08), without a sender "%s"
  std::vector<std::string> out;
  for (const Radio::Message* m : radio_.messagesOf(radio_.tradeChannel()))
    out.push_back(m->sender.empty() ? m->text : m->sender + " : " + m->text);
  return out;
}

// Chat_AddMessage FUN_0041c740 (not AOL): channel 1 from a station 1..399 whose proxy exists (FUN_004200d0(station - 1))
// is dropped when it is farther than 100000 (FUN_0054d600 between Player +0x74 and the proxy +0x74). The server sends
// channel 1 only to stations that know the sender (Radio::reaches); the distance is the receiver's own check.
bool World::radioReceive(int channel, const std::string& sender, const std::string& text, int station) {
  if (channel == 1 && station > 0 && station < 400 && radioTooFar(station)) return false;
  return radio_.addMessage(channel, Radio::Sender::Other, sender, text, int64_t(clockMs_), station);
}

bool World::radioTooFar(int station) const {
  const Vec3 me = subPos();
  const float ww = terrain_ ? float(terrain_->width * terrain_->cellSize) : 0.0f;
  const float wd = terrain_ ? float(terrain_->depth * terrain_->cellSize) : 0.0f;
  auto wrap = [](float d, float size) {  // wrapped like updateJammed (FUN_0054d600)
    if (size <= 0) return d;
    if (d > size / 2) return d - size;
    if (d < -size / 2) return d + size;
    return d;
  };
  for (const RemoteSubs::View& v : remote_) {
    if (v.station != station) continue;
    const float dx = wrap(v.pos.x - me.x, ww), dy = v.pos.y - me.y, dz = wrap(v.pos.z - me.z, wd);
    return std::sqrt(double(dx) * dx + double(dy) * dy + double(dz) * dz) > 100000.0;
  }
  return false;  // no proxy: kept
}

void World::loadModeButtons(const char* cabinFile) {
  // Cabin_Load FUN_0040b7b0: command 06 <apparatus> <count> <name> (names like OB$: u8 n, b[i] ^= n + i); apparatus 1
  // = the Socrates mode buttons, images "%s%i" 1..n (FUN_00408ba0). SARACG.CB$: CABIN\buttg, team combat
  // SARACCG.CB$ (State_EnterWorldLoading FUN_00472180): CABIN\scorg
  std::string base = "CABIN\\buttg";
  int count = 5;
  if (auto d = vfs_.read(cabinFile))
    for (size_t i = 0; i < d->size();) {
      const uint8_t cmd = (*d)[i++];
      if (cmd == 0) break;
      int app = 0, n = 0;
      if (cmd == 6 && i + 2 < d->size()) { app = (*d)[i]; n = (*d)[i + 1]; i += 2; }
      else if (cmd != 1) break;  // other commands do not occur in the cockpit files
      if (i >= d->size()) break;
      const size_t len = (*d)[i++];
      std::string s;
      for (size_t k = 0; k < len && i + k < d->size(); ++k) s += char((*d)[i + k] ^ uint8_t(len + k));
      i += len;
      if (cmd == 6 && app == 1) { base = s; count = std::min(5, n); }
    }
  for (auto& b : modeButtons_) b.reset();
  for (int i = 0; i < count; ++i) {
    const std::string n = base + std::to_string(i + 1) + ".CLZ";
    if (auto d = vfs_.read(n))
      if (auto img = decodeImage(n, *d)) modeButtons_[i] = std::make_unique<Image>(std::move(*img));
  }
}

void World::cycleCockpitMode(int dir) {
  playOwn(Sfx::Beep, 0.6f);  // FUN_005329a0 Cabin_CycleMode: BEEP
  cockpitMode_ += dir < 0 ? -1 : 1;
  if (teamCombat()) {  // 0x82: 1, 2, 3, 4, 6 (5 skipped)
    if (cockpitMode_ == 5) cockpitMode_ = dir < 0 ? 4 : 6;
    if (cockpitMode_ > 6) cockpitMode_ = 1;
    if (cockpitMode_ < 1) cockpitMode_ = 6;
  } else if (combat_) {  // 0x83: 1..4
    if (cockpitMode_ > 4) cockpitMode_ = 1;
    if (cockpitMode_ < 1) cockpitMode_ = 4;
  } else {  // full game: 1..5
    if (cockpitMode_ > 5) cockpitMode_ = 1;
    if (cockpitMode_ < 1) cockpitMode_ = 5;
  }
  if (inCapsule() && (cockpitMode_ == 1 || cockpitMode_ > 3)) cockpitMode_ = 2;  // Player +0x388: only map / radio
  if (cockpitMode_ == 1) flash_.clear();  // FUN_00443250: status redrawn
}

std::vector<World::ScoreRow> World::scoreRows() const {
  std::vector<ScoreRow> r;
  r.push_back({catalog_.text(29), ownKills_, ownDowned_, ownCrashes_, true});  // DAT_0060e864 = text 29 "Du"
  for (int t = 0; t < 4; ++t)  // city +0x120 in SEL_CITY order
    r.push_back({cityNameBySel(t + 1), teamScores_[size_t(t)][0], teamScores_[size_t(t)][1], teamScores_[size_t(t)][2], homeSelId_ == t + 1});
  return r;
}

void World::noteKillNotice(int cause, bool hasShooter, bool shooterIsMe, bool victimIsMe, int shooterTeam) {
  // Net_SendDestroyed FUN_004ab7e0 (asm 0x4ab7e0..0x4abdd9): only the destroyed player's own client counts, at its own
  // destruction (the self-destruction FUN_00460280 goes the same way). The shooter's kills (+0x3D2) come with the
  // player record at the next login (FUN_004a2380) or with a tower kill (0x8D FUN_004a8890); third parties count
  // nothing. Team counters of the city records (DAT_006396fc[city] +0x174 kills, +0x170 downed, +0x178 crashes) only
  // in team combat (DAT_0063971c == 0x82); the server's 0x7E overwrites them every 20 s.
  // **assumption** A226: counted when the server's kill notice of the own destruction arrives (the original counts
  // before sending its exit code; same result, the notice follows at once)
  if (!victimIsMe) return;
  auto team = [&](int t, int k) {
    if (teamCombat() && t >= 1 && t <= 4) ++teamScores_[size_t(t - 1)][size_t(k)];
  };
  if (hasShooter && !shooterIsMe) {
    // branch "from a foreign station" (CX != own station and != 0): own +0x3D0 + 1 (asm 0x4abb50); damage kind 10 ->
    // code 0x0F with both teams +0x178 (asm 0x4aba74 / 0x4aba94), else 0x10 with the own team +0x170 and the
    // shooter's team (his record +0x2BC) +0x174 (asm 0x4abb09 / 0x4abb25)
    ++ownDowned_;
    if (cause == 0x0F) {
      team(homeSelId_, 2);
      team(shooterTeam, 2);
    } else {
      team(homeSelId_, 1);
      team(shooterTeam, 0);
    }
    return;
  }
  switch (cause) {  // own branch (no shooter or the own station)
    case 0x0E: ++ownCrashes_; team(homeSelId_, 2); break;           // default: +0x3D4, team +0x178 (asm 0x4abdbe)
    case 0x12: ++ownCrashes_; break;                                // case 0xC: +0x3D4
    case 0x11: case 0x13: case 0x14: case 0x15: ++ownDowned_; break;  // cases 0xD / 4 / 0x11 / 0x10: +0x3D0
    default: break;
  }
}

// Own addition (**assumption** A33, E): the original has no mouse handling for the Socrates mode buttons - every caller
// of Cabin_CycleMode FUN_005329a0 (asm) is a key command (0x460300 Tab, 0x460310 Ctrl+Tab), the dive start
// FUN_0041e9a0/FUN_005321a0 or the destruction FUN_004be760. Here a click on BUTTG<n> picks mode n by five equal rows.
bool World::cockpitClick(int x, int y) {
  if (view_ != View::Cockpit) return false;
  const Image* b = modeButtons_[0].get();
  if (!b || x < 10 || y < 320 || x >= 10 + b->width || y >= 320 + b->height) return false;
  const int row = (y - 320) * 5 / b->height + 1;
  if (combat_ && row == 5) {
    if (combatFfa_) return true;  // free for all: no fifth mode
    setCockpitMode(6);            // team combat: SCORG5 = scores (mode 6)
  } else {
    setCockpitMode(row);
  }
  return true;
}

// Socrates "Status" (FUN_00443280): every region of the damage silhouette (mask ids = cargo-space slot ids) is
// coloured by the device in that slot: armor layer first, level = damage% / 25. Drawn 1:1 from the display corner
// (display size == reference size at 640x480). Colours are RGB 0..255 converted like FUN_0045c450.
uint16_t World::statusColour(int id) const {
  auto rgb = [](int r, int g, int b) { return uint16_t(((r & 0xf8) << 8) | ((g & 0xfc) << 3) | (b >> 3)); };
  auto byLevel = [&](int pct) {
    const int level = pct / 25;
    return level == 0 ? rgb(0, 0x64, 0) : level == 1 ? rgb(0x4b, 0x4b, 0) : level == 2 ? rgb(0x64, 0x32, 0) : rgb(0x64, 0, 0);
  };
  if (id == 0xff) return rgb(0x32, 0x32, 0x32);
  if (!ship_) return rgb(0x1e, 0x1e, 0x1e);
  const int slot = ship_->slotForMask(id);
  const bool hasArmor = ship_->armor(slot) != nullptr;  // FUN_00443280: armor layer first
  // cargo bays: the cargo items are devices of layer 0 too (goods, magazines, launchers with their damage +0x24)
  const int bay = ship_->bayForMask(id);
  if (bay >= 0 && !hasArmor) {
    const bool cargoItem = player_ && size_t(bay) < player_->cargo.size() && player_->cargo[size_t(bay)] >= 0;
    if (!cargoItem) return rgb(0x1e, 0x1e, 0x1e);
    if (flash_.count(id)) return rgb(0xc8, 0xc8, 0);
    return byLevel(weapons::damagePercent(*player_, catalog_, bay));
  }
  if (slot < 0 || (!ship_->device(slot) && !hasArmor)) return rgb(0x1e, 0x1e, 0x1e);  // empty slot
  if (flash_.count(id)) return rgb(0xc8, 0xc8, 0);
  return byLevel(hasArmor ? ship_->armorPercent(slot) : ship_->damagePercent(slot));
}

void World::drawStatusDisplay(uint16_t* fb) {
  if (!damageMask_ || !ship_) return;
  std::map<int, uint16_t> colour;  // per-region cache (local_200)
  const Image& m = *damageMask_;
  for (int y = 0; y < std::min(dispH_, m.height); ++y)
    for (int x = 0; x < std::min(dispW_, m.width); ++x) {
      const int id = m.pixels8[size_t(y) * m.width + x];
      if (id == 0) continue;
      auto it = colour.find(id);
      const uint16_t c = it != colour.end() ? it->second : (colour[id] = statusColour(id));
      const int sx = dispX_ + x, sy = dispY_ + y;
      if (sx >= 0 && sx < 640 && sy >= 0 && sy < 480) fb[sy * 640 + sx] = c;
    }
}

// vtable +0x1C of the faceted objects = FUN_004b0fd0: the point into object coordinates (rows +0x98 / +0x8C / +0x80,
// >> 10) and the model box FUN_004b1550 (+0x14..+0x24 min / max), then the box list +0xD0 (tag 0x88, A195). The building stands with its lowest point on the ground at its origin (type 4 vtable +0x28 FUN_004b04e0) -
// the original levels no terrain, so a ground point on a slope may lie below the box as there.
bool World::insideInstance(int idx, const Vec3& p) const {
  if (idx < 0 || idx >= int(instances_.size()) || !instances_[size_t(idx)].model) return false;
  const Instance& in = instances_[size_t(idx)];
  const ObModel& b = in.model->ob;
  const Vec3 l = in.toLocal(Vec3{p.x - in.pos.x, p.y - in.pos.y, p.z - in.pos.z});
  return l.x >= b.minX && l.x <= b.maxX && l.y >= b.minY && l.y <= b.maxY && l.z >= b.minZ && l.z <= b.maxZ &&
         b.inBoxList(int(std::floor(l.x)), int(std::floor(l.y)), int(std::floor(l.z)));
}

// FUN_00512d40: a segment against an object - FUN_004b1240: the segment clipped against the model box (FUN_004b15a0),
// then against a box of the list +0xD0 when the model has one
bool World::segmentHitsInstance(int idx, const Vec3& a, const Vec3& b) const {
  if (idx < 0 || idx >= int(instances_.size()) || !instances_[size_t(idx)].model) return false;
  const ObModel& m = instances_[size_t(idx)].model->ob;
  const float lo[3] = {float(m.minX), float(m.minY), float(m.minZ)}, hi[3] = {float(m.maxX), float(m.maxY), float(m.maxZ)};
  if (!segmentHitsBox(idx, a, b, lo, hi)) return false;
  if (m.boxes.empty()) return true;
  for (const ObBox& x : m.boxes) {  // FUN_004b1240: then a box of the list +0xD0 (tag 0x88, A195)
    const float blo[3] = {float(x.minX), float(x.minY), float(x.minZ)}, bhi[3] = {float(x.maxX), float(x.maxY), float(x.maxZ)};
    if (segmentHitsBox(idx, a, b, blo, bhi)) return true;
  }
  return false;
}

// FUN_00512d40 (FUN_00518550 with param_3 = 1: refinery unit FUN_00511590, tower FUN_00559990): the model box
// (FUN_004b1240), then the column under the building (FUN_005128f0, ECX = the main object): x / z -517..517 in object
// coordinates, y from the lowest terrain height (vtable +0x6C) of the points (+-517, 0, +-517) - object y up to +0xC4
// (lowest model y); FUN_004b15a0 clips the segment against it
bool World::segmentHitsBuilding(int idx, const Vec3& a, const Vec3& b) const {
  if (segmentHitsInstance(idx, a, b)) return true;
  if (idx < 0 || idx >= int(instances_.size()) || !instances_[size_t(idx)].model) return false;
  const Instance& in = instances_[size_t(idx)];
  float g = 1e30f;
  for (const float x : {-517.0f, 517.0f})
    for (const float z : {-517.0f, 517.0f}) g = std::min(g, groundHeight(x, z));  // absolute points (asm 0x5128f0)
  const float lo[3] = {-517.0f, g - in.pos.y, -517.0f}, hi[3] = {517.0f, float(in.model->ob.minY), 517.0f};
  return segmentHitsBox(idx, a, b, lo, hi);
}

// The terrain walk FUN_00544ca0 -> FUN_00544f80 (A140): its first pass (DAT_0064ea8c = 0) prepares the objects of the
// cells (FUN_00548760 -> FUN_00547f10 -> object vtable +4), so the cells' order is the order of new point lights.
// View polygon DAT_00643f08 (FUN_00544ca0, asm 0x544dd4..0x544f28): with the forward row (fx, fy, fz) of the camera
// (DAT_006428f0..f8, scale 1024) and the half side R (terrain +0x6C = DAT_00620378 * DAT_006202b0):
//   |fy| > 900: a = 0, b = R; else L = FUN_00575e72(fx, fz, 0), a = MulDiv(fx, R, L), b = MulDiv(fz, R, L)
//   corners camera + (a - b, a + b), (a + b, b - a), (b - a, -a - b), (-a - b, a - b): a square of half side R
//   around the camera, turned to the heading (no view cone)
// FUN_00544f80: rows along x when |fz| < |fx| (else along z), from the corner with the largest x (z); the two chains
// to the opposite corner (first strict minimum / maximum) go through FUN_00538b00 (cells cut by an edge, z rows in
// "z' = (z >> s) + 1", the terrain's mirrored row index DAT + 0x3C - z') into the buffer DAT_0064a8e0 (callbacks
// FUN_0053a910 / 9b0 / a50 / af0: row index |key - first key|, minimum / maximum, unset -30000); rows = the smaller
// count. Row order and walkers (split only when the camera column lies strictly inside the row's extent):
//   x rows (z walkers FUN_0053add0 / ae60 ascending z', FUN_0053aef0 / af80 descending), k = (cam z >> s) + 1:
//     fz < 0: [min..k-1] ascending, then [k..max] descending; without split [min..max] ascending
//     fz >= 0: [k+1..max] descending, then [min..k] ascending; without split [min..max] descending
//     rows from the corner: fx < 0 ascending x, else descending x
//   z rows (x walkers FUN_0053ab90 / ac20 ascending, FUN_0053acb0 / ad40 descending), k = cam x >> s:
//     fx < 0: [min..k-1] ascending, then [k..max] descending; without split ascending
//     fx >= 0: [k+1..max] descending, then [min..k] ascending; without split descending
//     rows from the corner: fz < 0 ascending z, else descending z
namespace {
constexpr int kScanUnset = -30000;  // 0xFFFF8AD0 (FUN_0053a8e0)
}

std::vector<std::array<int, 2>> World::terrainScan(int camX, int camZ, int fwdX, int fwdY, int fwdZ, int range, int shift) {
  int a, b;
  if (std::abs(fwdY) > 900) {
    a = 0;
    b = range;
  } else {
    const int len = fx::length3(fwdX, fwdZ, 0);
    a = fx::mulDiv(fwdX, range, len);
    b = fx::mulDiv(fwdZ, range, len);
  }
  const int P[4][2] = {{camX + a - b, camZ + a + b}, {camX + a + b, camZ + b - a}, {camX + b - a, camZ - a - b},
                       {camX - a - b, camZ + a - b}};
  const bool xRows = std::abs(fwdZ) < std::abs(fwdX);
  const int ax = xRows ? 0 : 1;  // the row axis
  int hi = 0, lo = 0;            // DAT_00643ef0 / DAT_00643ef8
  for (int k = 1; k < 4; ++k) {
    if (P[k][ax] < P[lo][ax]) lo = k;
    else if (P[hi][ax] < P[k][ax]) hi = k;
  }
  std::vector<int> side[2];  // [0] maximum (DAT_0064e8e8 = 0), [1] minimum
  int count[2] = {0, 0};
  for (int pass = 0; pass < 2; ++pass) {
    const int sd = pass == 0 ? 1 : 0;  // first the minimum
    std::vector<int>& row = side[sd];
    row.assign(0x800, kScanUnset);
    int base = kScanUnset, cnt = 0;
    // x rows: key = x cell, value = z'; z rows: key = z', value = x cell (callback ECX = flag, EDX = x, stack = z')
    auto cb = [&](int flag, int x, int zp) {
      const int key = xRows ? x : zp, val = xRows ? zp : x;
      if (flag == 0 && base == kScanUnset) {
        base = key;
        cnt = 1;
        row[0] = val;
        return;
      }
      const int idx = std::abs(key - base);
      if (idx >= 0x800) return;  // logged by the original
      if (idx >= cnt) cnt = idx + 1;
      int& v = row[size_t(idx)];
      if (v == kScanUnset || (sd == 1 ? v > val : v < val)) v = val;
    };
    // FUN_00538b00 (x0, z0, x1, z1, callback)
    auto edge = [&](int x0, int z0, int x1, int z1) {
      const int cx0 = x0 >> shift, cz0 = (z0 >> shift) + 1, cx1 = x1 >> shift, cz1 = (z1 >> shift) + 1;
      auto between = [](int v, int p, int q) { return (v >= p && v <= q) || (v >= q && v <= p); };
      cb(0, cx0, cz0);
      cb(1, cx1, cz1);
      if (cx0 != cx1) {
        const int step = cx1 > cx0 ? 1 : -1, end = cx1 + step;
        for (int e = cx0 - 1; e + 1 != end; e += step) {
          const int X = (e + 1) * (1 << shift);
          const int z = ((z0 + fx::mulDiv(X - x0, z1 - z0, x1 - x0)) >> shift) + 1;
          if (!between(z, cz0, cz1)) continue;
          if (between(e, cx0, cx1)) cb(2, e, z);
          cb(2, e + 1, z);
        }
      }
      if (cz0 != cz1) {
        const int step = cz1 > cz0 ? 1 : -1, end = cz1 + step;
        for (int e = cz0 + 1; e - 1 != end; e += step) {
          const int Z = (e - 1) * (1 << shift);
          const int x = (x0 + fx::mulDiv(Z - z0, x1 - x0, z1 - z0)) >> shift;
          if (!between(x, cx0, cx1)) continue;
          cb(2, x, e - 1);
          if (between(e, cz0, cz1)) cb(2, x, e);
        }
      }
    };
    // x rows: the minimum chain forward (p + 1), the maximum chain backward; z rows the other way round
    const bool forward = xRows ? sd == 1 : sd == 0;
    for (int p = hi; p != lo;) {
      const int q = forward ? (p + 1) % 4 : (p + 3) % 4;
      edge(P[p][0], P[p][1], P[q][0], P[q][1]);
      p = q;
    }
    count[sd] = cnt;
  }
  const int rows = std::min(std::min(count[0], count[1]), 0x800);  // > 0x7FF: "TerrainScanBuffer overflow"
  std::vector<std::array<int, 2>> out;
  // a walker over the cells of a row: along z' (x rows) or x (z rows), from `from` to `to` inclusive
  auto walk = [&](int rowKey, int from, int to) {
    if (from == kScanUnset || to == kScanUnset) return;  // (not reached with a closed polygon)
    const int stp = to >= from ? 1 : -1;
    for (int v = from;; v += stp) {
      if (xRows) out.push_back({rowKey, v - 1});
      else out.push_back({v, rowKey - 1});
      if (v == to) break;
    }
  };
  auto asc = [&](int rowKey, int lo2, int hi2) { if (hi2 >= lo2) walk(rowKey, lo2, hi2); };
  auto desc = [&](int rowKey, int lo2, int hi2) { if (hi2 >= lo2) walk(rowKey, hi2, lo2); };
  const int base = xRows ? P[hi][0] >> shift : (P[hi][1] >> shift) + 1;
  const int k = xRows ? (camZ >> shift) + 1 : camX >> shift;  // camera column in the row
  const bool negRow = xRows ? fwdX < 0 : fwdZ < 0;                 // rows from the far end of the buffer
  const bool negCol = xRows ? fwdZ < 0 : fwdX < 0;                 // within a row
  for (int i = 0; i < rows; ++i) {
    const int r = negRow ? rows - 1 - i : i;
    const int key = base - r, mn = side[1][size_t(r)], mx = side[0][size_t(r)];
    const bool split = mn < k && k < mx;
    if (negCol) {
      if (split) { asc(key, mn, k - 1); desc(key, k, mx); }
      else asc(key, mn, mx);
    } else {
      if (split) { desc(key, k + 1, mx); asc(key, mn, k); }
      else desc(key, mn, mx);
    }
  }
  return out;
}

// FUN_00548290: corners (0, 0, 0), (w, h, R), (w, -h, R), (-w, -h, R), (-w, h, R) of the view in camera space
// (w = DAT_005fe944 * R / DAT_006412a8, h = DAT_005fe948 * R / DAT_006412ac) turned to the world (FUN_004b3780) and
// moved by the camera; FUN_00548220 puts each on y = 0 (below 0: along the line from the camera); the bounding box
// starts inverted at the map's half sizes; reaching past the map edge makes it twice the map
std::array<int, 4> World::scanCullRect(const std::array<std::array<int, 3>, 5>& pts, const std::array<int, 3>& cam,
                                       int mapW, int mapD) {
  const int hx = mapW / 2, hz = mapD / 2;
  int maxX = -hx, maxZ = -hz, minX = hx, minZ = hz;  // DAT_006494b0 / b4 / b8 / bc
  for (const auto& p0 : pts) {
    int x = p0[0], z = p0[2];
    if (p0[1] < 0 && p0[1] != cam[1]) {  // FUN_00548220 (camera y < 0: assertion)
      const int dy = p0[1] - cam[1];
      x = cam[0] - int(int64_t(x - cam[0]) * cam[1] / dy);
      z = cam[2] - int(int64_t(z - cam[2]) * cam[1] / dy);
    }
    if (x <= minX) minX = x;
    if (z <= minZ) minZ = z;
    if (maxX <= x) maxX = x;
    if (maxZ <= z) maxZ = z;
  }
  if (maxZ > hz || minZ < -hz || maxX > hx || minX < -hx) {
    maxX = hx > 0 ? 2 * hx : hx / 2;
    maxZ = hz > 0 ? 2 * hz : hz / 2;
    minX = -hx < 1 ? -2 * hx : -hx / 2;
    minZ = -hz > 0 ? -hz / 2 : -2 * hz;
  }
  return {minX, minZ, maxX, maxZ};
}

// FUN_00512ed0 (ECX = the main refinery): four vertical segments at refinery x / z + (-0x202, +0x205),
// (-0x202, -0x204), (+0x203, -0x204), (+0x200, +0x205) (world axes, not rotated; asm 0x512ef0..0x512fae), from
// refinery y + lowest model y (+0xC4) down to the terrain height there (DAT_00643bd0 vtable +0x6C)
void World::refineryPillars(std::vector<RefineryPillars>& out) const {
  out.clear();
  static constexpr int kOff[4][2] = {{-0x202, 0x205}, {-0x202, -0x204}, {0x203, -0x204}, {0x200, 0x205}};
  for (const Instance& in : instances_) {
    if (!in.mainRefinery || !in.model) continue;
    RefineryPillars rp;
    rp.cx = in.pos.x;
    rp.cz = in.pos.z;
    {  // FUN_0054c390 for MAIN_REFINERY_DYNAMIC_FACETED_OBJECT (vtable +0xC = 4): the square +- radius +0x18
      const float cs = float(terrain_->cellSize), r = float(in.model->ob.radius);
      rp.cellSize = cs;
      rp.x0 = int(std::floor((in.pos.x - r) / cs));
      rp.x1 = int(std::floor((in.pos.x + r) / cs));
      rp.z0 = int(std::floor((in.pos.z - r) / cs));
      rp.z1 = int(std::floor((in.pos.z + r) / cs));
    }
    for (int i = 0; i < 4; ++i) {
      const float x = float(int(in.pos.x) + kOff[i][0]), z = float(int(in.pos.z) + kOff[i][1]);
      rp.top[i] = {x, float(int(in.pos.y) + in.model->ob.minY), z};
      rp.bottom[i] = {x, float(int(groundHeight(x, z))), z};
    }
    out.push_back(rp);
  }
}

bool World::segmentHitsBox(int idx, const Vec3& a, const Vec3& b, const float lo[3], const float hi[3]) const {
  const Instance& in = instances_[size_t(idx)];
  auto local = [&](const Vec3& p) { return in.toLocal(Vec3{p.x - in.pos.x, p.y - in.pos.y, p.z - in.pos.z}); };
  const Vec3 la = local(a), lb = local(b);
  const float p0[3] = {la.x, la.y, la.z}, d[3] = {lb.x - la.x, lb.y - la.y, lb.z - la.z};
  float t0 = 0, t1 = 1;
  for (int k = 0; k < 3; ++k) {  // slab test
    if (std::abs(d[k]) < 1e-6f) {
      if (p0[k] < lo[k] || p0[k] > hi[k]) return false;
      continue;
    }
    float ta = (lo[k] - p0[k]) / d[k], tb = (hi[k] - p0[k]) / d[k];
    if (ta > tb) std::swap(ta, tb);
    t0 = std::max(t0, ta);
    t1 = std::min(t1, tb);
    if (t0 > t1) return false;
  }
  return true;
}

// FUN_0054a240 per test point: the objects of its terrain cell (every object sits in all cells its extent overlaps,
// FUN_0054c6f0) with vtable +0x24 != 0 ("solid": STATIC/DYNAMIC/REFINERY_DYNAMIC_FACETED_OBJECT, BIG_GROUND_FACETED
// (BigObject), OBJECT_PIECE / SUBMARINE_PIECE (debris), MAAT, TRANSPORT_SHIP, ANIMAL_OBJECT (insideAnimal), not the
// mover itself); Manhattan pre-test |d|1 > (object +0x18 + mover +0x18) * 2 -> skip (FUN_005502d0; not for
// MAIN_REFINERY_DYNAMIC_FACETED_OBJECT), then vtable +0x1C = FUN_004b0fd0: the point in object coordinates (rows
// +0x98 / +0x8C / +0x80) inside the model box (FUN_004b1550) and, if the model has one, in a box of its list +0xD0
// (binary tag 0x88, Ob_ParseGeometry case -0x78; A195 - 67 models: city buildings, outposts, refinery, MAAT, ...)
bool World::insideObject(const Vec3& p, int moverRadius, int excludeBoat, int* hitInst) const {
  if (hitInst) *hitInst = -1;
  auto boxHit = [&](const Instance& in, const int box[6], int radius, bool pretest, const ObModel* list = nullptr) {
    const Vec3 d{p.x - in.pos.x, p.y - in.pos.y, p.z - in.pos.z};
    if (pretest && std::fabs(d.x) + std::fabs(d.y) + std::fabs(d.z) > float((radius + moverRadius) * 2)) return false;
    const Vec3 l = in.toLocal(d);
    if (!(l.x >= box[1] && l.x <= box[0] && l.y >= box[3] && l.y <= box[2] && l.z >= box[5] && l.z <= box[4])) return false;
    return !list || list->inBoxList(int(std::floor(l.x)), int(std::floor(l.y)), int(std::floor(l.z)));  // +0xD0
  };
  auto modelBox = [](const ObModel& b, int out[6]) {
    out[0] = b.maxX; out[1] = b.minX; out[2] = b.maxY; out[3] = b.minY; out[4] = b.maxZ; out[5] = b.minZ;
  };
  int box[6];
  for (size_t ii = 0; ii < instances_.size(); ++ii) {
    const Instance& in = instances_[ii];
    if (!in.model) continue;
    modelBox(in.model->ob, box);
    if (boxHit(in, box, in.model->ob.radius, !in.mainRefinery, &in.model->ob)) {
      if (hitInst) *hitInst = int(ii);
      return true;
    }
  }
  if (terrain_) {  // BigObject ground objects of the point's cell
    std::vector<Spawn> sp;
    spawnsNear(sp, 0, true, &p);
    for (const Spawn& s : sp) {
      if (!s.item || s.item->placeKind != "BigObject" || !s.model) continue;
      modelBox(s.model->ob, box);
      if (boxHit(spawnInstance(s), box, s.model->ob.radius, true, &s.model->ob)) return true;
    }
  }
  for (const Debris& d : debris_) {  // OBJECT_PIECE / SUBMARINE_PIECE: box of the piece's points
    if (d.pts.empty()) continue;
    int b[6] = {INT32_MIN, INT32_MAX, INT32_MIN, INT32_MAX, INT32_MIN, INT32_MAX};
    int r = 0;
    for (const auto& q : d.pts) {
      b[0] = std::max(b[0], q[0]); b[1] = std::min(b[1], q[0]);
      b[2] = std::max(b[2], q[1]); b[3] = std::min(b[3], q[1]);
      b[4] = std::max(b[4], q[2]); b[5] = std::min(b[5], q[2]);
      r = std::max(r, fx::length3(q[0], q[1], q[2]));
    }
    Instance in{nullptr, {float(d.pos[0]), float(d.pos[1]), float(d.pos[2])}, 1, 0, 0, 1};
    in.full = true;
    in.ax = Vec3{float(d.side[0]), float(d.side[1]), float(d.side[2])} * (1.0f / 1024);
    in.ay = Vec3{float(d.up[0]), float(d.up[1]), float(d.up[2])} * (1.0f / 1024);
    in.az = Vec3{float(d.dir[0]), float(d.dir[1]), float(d.dir[2])} * (1.0f / 1024);
    if (boxHit(in, b, r, true)) return true;
  }
  if (policeModel_) {  // MAAT
    modelBox(policeModel_->ob, box);
    for (size_t bi = 0; bi < police_.boats().size(); ++bi) {
      const PoliceBoat& b = police_.boats()[bi];
      if (!b.active || int(bi) == excludeBoat) continue;
      Instance in{policeModel_, b.pos, 1, 0, 0, 1};
      in.full = true;
      in.ax = Vec3{float(b.side[0]), float(b.side[1]), float(b.side[2])} * (1.0f / 1024);
      in.ay = Vec3{float(b.up[0]), float(b.up[1]), float(b.up[2])} * (1.0f / 1024);
      in.az = b.dir;
      if (boxHit(in, box, policeModel_->ob.radius, true, &policeModel_->ob)) return true;
    }
  }
  if (transportModel_) {  // TRANSPORT_SHIP
    modelBox(transportModel_->ob, box);
    for (const Transport& t : transports_) {
      const Instance in{transportModel_, t.pos, std::cos(t.yaw), std::sin(t.yaw), -std::sin(t.yaw), std::cos(t.yaw)};
      if (boxHit(in, box, transportModel_->ob.radius, true, &transportModel_->ob)) return true;
    }
  }
  return false;
}

bool World::insideAnimal(const Vec3& p) const {
  // animal objects (vtable 0x58A3A4 +0x1C = FUN_004b0fd0, same box test) in their frame (FUN_00402b60)
  for (const AnimalPos& ap : animalsNear(25000)) {
    const Model* am = animalModels_[size_t(animals_.animals()[size_t(ap.index)].type)];
    if (!am) continue;
    const ObModel& b = am->ob;
    for (const Vec3& mp : animalMembers(ap.index)) {  // schools: FUN_00407230 tests every member
      const Vec3 d{p.x - mp.x, p.y - mp.y, p.z - mp.z};
      const Vec3 sd = ap.side(), up = ap.up();  // rows +0x98 / +0x8C / +0x80 (FUN_004b0fd0)
      const float lx = sd.x * d.x + sd.y * d.y + sd.z * d.z, ly = up.x * d.x + up.y * d.y + up.z * d.z,
                  lz = ap.dir.x * d.x + ap.dir.y * d.y + ap.dir.z * d.z;
      if (lx >= b.minX && lx <= b.maxX && ly >= b.minY && ly <= b.maxY && lz >= b.minZ && lz <= b.maxZ &&
          b.inBoxList(int(std::floor(lx)), int(std::floor(ly)), int(std::floor(lz)))) {
        hitAnimal_ = ap.index;
        return true;
      }
    }
  }
  return false;
}

void World::animalCollision() {
  // FUN_004b66a0 0x4b768e..0x4b770d: hit object of kind 4 (vtable +0xC) cast to the attack animal (+0x20C), state
  // +0x22 == 1 and no network target (+0xA6 == 0) -> Player vtable +0x48(DAT_006427d8, 0xC, DamagePts (+0x3E),
  // face) and animal vtable +0x4C(now, 1) = end of the attack (FUN_00404810). The impact damage and the stop of
  // the SARAC are the common object collision (Submarine::update).
  const int i = hitAnimal_;
  hitAnimal_ = -1;
  if (i < 0 || i >= int(animals_.animals().size())) return;
  Animal& an = animals_.animals()[size_t(i)];
  if (an.state != 1 || an.target != 0 || !ship_) return;
  const AnimalType& ty = animals_.types()[size_t(an.type)];
  const Model* am = animalModels_[size_t(an.type)];
  int face = 0;
  if (am) {  // FUN_00520650 (vtable +0x44): face of the animal box crossed by centre -> q (FUN_004b15a0)
    const ObModel& b = am->ob;
    AnimalPos ap{-1, {}, 0};
    for (const AnimalPos& a : animalsNear(25000))
      if (a.index == i) ap = a;
    if (ap.index == i) {
      const double cp = std::cos(sub_.pitch);
      const double f[3] = {std::sin(sub_.yaw) * cp, std::sin(sub_.pitch), std::cos(sub_.yaw) * cp};
      // the segment centre -> q = player - fwd * 2 * radius (+0x18) leaves the box through the face it crosses first
      // (shared with the server's referee)
      const int sp[3] = {int(std::lround(sub_.pos.x)), int(std::lround(sub_.pos.y)), int(std::lround(sub_.pos.z))};
      const int sf[3] = {int(std::lround(f[0] * 1024)), int(std::lround(f[1] * 1024)), int(std::lround(f[2] * 1024))};
      const int apos[3] = {int(std::lround(ap.pos.x)), int(std::lround(ap.pos.y)), int(std::lround(ap.pos.z))};
      const int adir[3] = {int(std::lround(ap.dir.x * 1024)), int(std::lround(ap.dir.y * 1024)),
                           int(std::lround(ap.dir.z * 1024))};
      face = chase::hitFace(sp, sf, apos, adir, b);
    }
  }
  // A283: online the server referees the collision and deals the damage (a hit from station 0, type 0xC);
  // the end goes to it marked as the collision
  if (!netRefineries_) damageShip(ty.damagePts, face, 0xC);
  animalEndCollision_ = true;
  endAttack(an, uint32_t(clockMs_));  // vtable +0x4C(now, 1) = FUN_00404810
  animalEndCollision_ = false;
}

std::string World::popMessage() {
  // FUN_0043a880: a different text replaces the window together with its kind and callback
  if (sellQuestion_ >= 0 && !message_.empty() && message_ != sellQuestionText_) sellQuestion_ = -1;
  std::string m = std::move(message_);
  message_.clear();
  messageMs_ = nextMessageMs_;
  nextMessageMs_ = 3000;
  messageSilent_ = nextMessageSilent_;
  nextMessageSilent_ = false;
  return m;
}

void World::playMessageSound() {
  if (mixer_) mixer_->play(Sfx::Warning, 0.8f);  // FUN_0043a880 -> FUN_00459790(0x12), EDX 0
}

void World::setSubYaw(float r) {
  sub_.setAngles(r, sub_.pitch, sub_.roll);
  updateCamera();
}

std::string World::dockHint(const OwnTexts& t) const {
  const DockState s = dockState();
  if (s.city < 0 || s.distance > 40000) return {};
  const int deg = int(std::lround(s.bearing * 57.2958f));
  const std::string name = s.city < int(cities_.size()) ? cities_[size_t(s.city)].name : std::string();
  const std::string dir = std::abs(deg) <= 5 ? t.get("hint.dock.ahead")
                                             : t.get(deg > 0 ? "hint.dock.right" : "hint.dock.left",
                                                     {std::to_string(std::abs(deg))});
  return t.get("hint.dock", {name, std::to_string(std::lround(s.distance / 100)), dir,
                             s.inReach && s.facing <= 0.5f ? t.get("hint.dock.turn") : std::string()});
}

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
  if (beam_ && (beamTarget() || !specialDeviceActive())) return harvest(false);
  if (winch_) {  // FUN_00460180: winch mode -> the kingpin (only without one out)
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
  if (!beam_) {  // FUN_004604c0 ..: beam first, else the winch
    if (winch_) winchMove(k, ms);
    return;
  }
  const int W = 640, H = 480;  // the beam point from the mouse as in updateBeam
  int u = (mouseX_ * 4000 + W / 2) / (W - 1) - 2000;
  int f = ((H - mouseY_ - 1) * 6000 + H / 2) / (H - 1) + 1500;
  if (k == 0) u = std::max(-2000, u - ms / 2);
  else if (k == 1) u = std::min(2000, u + ms / 2);
  else if (k == 2) f = std::max(1500, f - ms / 2);
  else f = std::min(7500, f + ms / 2);
  lock_.on = false;  // +0x18 = 0
  beamMouseFromLocal(float(u), float(f));
}

void World::toggleWinch() {
  if (inCapsule() || combat_) return;  // FUN_004604a0: +0x388, not in the combat modes
  if (silentBlocks()) return;       // FUN_004bdca0
  if (winch_) {
    if (kingpin_.on) return;        // DAT_00643990
    winch_ = false;
  } else {
    if (view_ != View::Cockpit) return;  // DAT_00634450 == 2; combat modes (DAT_0063971c & 0x80) do not exist offline
    if (towing_) {
      towRelease();  // +0x394 (towing another SARAC) -> FUN_004c3340: unhook instead
    } else if (ship_ && ship_->efficiency(0x1D) < 0.01) {  // FUN_00415ec0: the winch (slot 29)
      message_ = catalog_.text(572);  // DAT_0060f0e0 "Winde wegen starker Beschädigung außer Funktion", 3000 ms
      nextMessageMs_ = 3000;
    } else {
      if (dockDevice_) toggleDockingDevice(true);  // FUN_004bef40(1, 0)
      stopHarvestAll(false);                       // FUN_005355a0(0)
      beam_ = false;                               // DAT_00643ccc = 0
      winch_ = true;
    }
  }
  playOwn(Sfx::Beep, 0.4f);  // FUN_00459590(ECX = player, EDX = 0x13)
}

// FUN_00538410: the winch object's rows from the player (+0x80 forward, +0x8C up, +0x98 side) and the aim angles
// (4096ths of a turn, FUN_004c5900 / FUN_004c58b0): down d = -up cos(ay) + forward sin(ay) (normalised), forward =
// n(d x side); side' = side cos(ax) - d sin(ax) (normalised), d = n(side' x forward)
void World::winchMatrix() {
  WinchAim& w = winchAim_;
  const int* up = sub_.upRow();
  for (int k = 0; k < 3; ++k) {
    w.d[k] = -up[k];
    w.r[k] = sub_.sideRow()[k];
    w.f[k] = sub_.fwdRow()[k];
  }
  {
    const int s = fx::sin4096(w.ay), c = fx::cos4096(w.ay);
    int t[3];
    for (int k = 0; k < 3; ++k) t[k] = w.d[k] * c + w.f[k] * s;
    for (int k = 0; k < 3; ++k) w.d[k] = t[k];
    fx::norm1024(w.d);
    fx::cross1024(w.d, w.r, w.f);
  }
  {
    const int s = fx::sin4096(w.ax), c = fx::cos4096(w.ax);
    int t[3];
    for (int k = 0; k < 3; ++k) t[k] = w.r[k] * c - w.d[k] * s;
    for (int k = 0; k < 3; ++k) w.r[k] = t[k];
    fx::norm1024(w.r);
    fx::cross1024(w.r, w.f, w.d);
  }
}

// FUN_005385e0 (only without a kingpin out): aim x = (mouse x * 1024 + W / 2) / (W - 1) - 0x200, y = ((H - mouse y -
// 1) * 1024 + H / 2) / (H - 1) - 0x200; every queued left click (event type 1) fires (FUN_00538930)
void World::winchFrame() {
  if (kingpin_.on) { winchClicks_ = 0; return; }
  const int W = 640, H = 480;
  winchAim_.ax = (mouseX_ * 1024 + W / 2) / (W - 1) - 0x200;
  winchAim_.ay = ((H - mouseY_ - 1) * 1024 + H / 2) / (H - 1) - 0x200;
  const int clicks = winchClicks_;
  winchClicks_ = 0;
  for (int i = 0; i < clicks; ++i) fireKingpin();
}

// Alt + arrows in the winch mode (FUN_005388a0 left x -, FUN_00538810 right x +, FUN_00538780 back y -, FUN_005386f0
// forward y +): ms / 4 (towards zero), limited to +-0x200, then the mouse to the aim (FUN_00492070): x = ((ax + 0x200)
// (W - 1) + 0x200) >> 10, y = H - 1 - (((ay + 0x200) (H - 1) + 0x200) >> 10); nothing with a kingpin out
void World::winchMove(int k, int ms) {
  if (kingpin_.on) return;
  const int step = ms / 4;
  int& v = k < 2 ? winchAim_.ax : winchAim_.ay;
  v = (k == 0 || k == 2) ? std::max(-0x200, v - step) : std::min(0x200, v + step);
  const int W = 640, H = 480;
  mouseX_ = ((winchAim_.ax + 0x200) * (W - 1) + 0x200) / 1024;
  mouseY_ = H - 1 - ((winchAim_.ay + 0x200) * (H - 1) + 0x200) / 1024;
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
    k.dir[i] = winchAim_.f[i];
    k.side[i] = winchAim_.r[i];
    k.up[i] = -winchAim_.d[i];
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
  if (towTarget_) {  // DAT_00643994: sitting on the tow target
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
            const float ar = animalRadius_[size_t(animals_.animals()[size_t(ap.index)].type)];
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
constexpr double kTurnUnits = 4096.0 / (2.0 * 3.14159265358979323846);  // angle units of FUN_0051eb30 (4096 / turn)
}  // namespace

// FUN_004c3190 (Kingpin_Tick before 0xA7): standing still (+0x15C throttle, +0x154 speed, +0x21C vertical), not
// destroyed, not docked to a player (+0x290 < 1) or docking (DAT_006439c0), not dormant (+0x3E8 / DAT_00643be4), not in
// the capsule, neither towed (+0x1BC) nor towing (+0x394), a kingpin out, no pause (+0x39C); the screen flags
// (DAT_005dbd40 & 0x22) do not exist at sea here
bool World::towStartOk() const {
  return sub_.throttlePercent() == 0 && sub_.speedInt() == 0 && std::lround(sub_.vertSpeed) == 0 && !destroyed() &&
         pdState_ < 1 && !docking() && dormantMs_ < 0 && !inCapsule() && !towedBy_ && !towing_ && kingpin_.on &&
         towCooldownMs_ == 0;
}

// FUN_004c3230: the same, but towing (+0x394 set)
bool World::towKeepOk() const {
  return sub_.throttlePercent() == 0 && sub_.speedInt() == 0 && std::lround(sub_.vertSpeed) == 0 && !destroyed() &&
         pdState_ < 1 && !docking() && dormantMs_ < 0 && !inCapsule() && !towedBy_ && towing_ && kingpin_.on &&
         towCooldownMs_ == 0;
}

// Player vtable +0x94 FUN_004c30f0 (asked by 0xA7): FUN_00521e50 (speed 0 and +0x90 = FUN_004c3090: throttle 0, not
// destroyed, no +0x290, not docking, not dormant, not in the capsule, docking device in), neither towed nor towing, no
// kingpin on a target (DAT_00643990 / DAT_00643994)
bool World::canBeTowed() const {
  return sub_.speedInt() == 0 && sub_.throttlePercent() == 0 && !destroyed() && pdState_ < 1 && !docking() &&
         dormantMs_ < 0 && !inCapsule() && !dockDevice_ && !towedBy_ && !towing_ && !(kingpin_.on && towTarget_);
}

// Kingpin_Tick FUN_00525550 0x5258..: the extending kingpin touched a foreign SARAC (DAT_00649d38, type 0x4E22): its
// docking device out -> texts 545 / 546; the winch < 0.01 -> text 572; FUN_004c3190 and its vtable +0x94
// (FUN_00528cb0: speed 0, +0x90) -> FUN_00525ad0: 0xA7 to it, waiting (+0x220 = 1, +0x224 = now); otherwise back
void World::kingpinTowHit(size_t idx) {
  if (idx >= remote_.size() || !kingpin_.on) return;
  const RemoteSubs::View& v = remote_[idx];
  kingpin_.speed = -1;
  if (v.dockDevice) {  // piVar2[0x9d] = +0x274
    message_ = catalog_.text(545) + "\n" + catalog_.text(546);
    nextMessageMs_ = 3000;
    return;
  }
  if (ship_ && ship_->efficiency(0x1D) < 0.01) {
    message_ = catalog_.text(572);
    nextMessageMs_ = 3000;
    return;
  }
  if (!towStartOk() || !v.fresh || speedOf(v) >= 1.0f || !proxyTowable(v)) return;
  towTarget_ = v.station;
  towPending_ = true;
  towPendingMs_ = clockMs_;
  towOut_.push_back({0, v.station});
  kingpinOnTarget();  // sits on it at once
}

// Kingpin_Tick FUN_00525550 with DAT_00643994: no answer within DAT_005dadd8 = 10000 ms -> "CONNECTOR: Timeout", back;
// otherwise on top of the target (its up row * (box top +0xC0 + 50 + kingpin +0xC4) >> 10), the rows towards the
// player (+0x8C = n(player - kingpin)), distance = |player - kingpin|. It goes (return 0) once the distance is below
// player +0xC4 + 50 + kingpin +0xC0 or the target hangs at the tower (+0x1C0), unless still waiting.
bool World::kingpinOnTarget() {
  Kingpin& k = kingpin_;
  if (towPending_ && clockMs_ - towPendingMs_ > 10000.0) {
    towPending_ = false;
    towTarget_ = 0;
    k.speed = -1;
    return true;
  }
  const RemoteSubs::View* t = viewOf(remote_, towTarget_);
  if (!t) {  // **assumption** A223: the target's proxy is gone (no reports) -> back as after a refusal
    towPending_ = false;
    towTarget_ = 0;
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
  const auto f = towFollow_.find(towTarget_);
  const bool hangs = f != towFollow_.end() && f->second.attached;
  const int near = (subModel_ ? subModel_->ob.minY : 0) + 50 + (kingpinModel_ ? kingpinModel_->ob.maxY : 0);
  if (k.moves && kingpinModel_)
    k.moves->set(kingpinModel_->ob, 1, k.dist - kingpinModel_->ob.maxY - 200, 0, 0, uint32_t(clockMs_));
  return !((k.dist < near || hangs) && !towPending_);
}

// 0xA7 received (FUN_004a8ef0): its proxy known and vtable +0x94 -> 0xA8 back and FUN_004c3400 (harvesting ends
// FUN_005355a0, +0x1C0 = 0, +0x1BC = it); otherwise 0xA9
void World::towRequestFrom(uint16_t station) {
  if (viewOf(remote_, station) && canBeTowed()) {
    towOut_.push_back({1, station});
    stopHarvestAll(false);
    beam_ = false;
    towedBy_ = station;
    towAttached_ = false;
    // FUN_004c3400 keeps the angle fields as they are: +0x16C / +0x170 of the player count 32768 per turn, which
    // FUN_0051eb30 compares with its 4096-per-turn targets (the original mixes the units, kept)
    ownFollow_ = TowFollow{};
    ownFollow_.pos = sub_.pos;
    sub_.angleFields(ownFollow_.a3, ownFollow_.a1, ownFollow_.a2);
    ownFollow_.yaw = sub_.yaw;
    ownFollow_.pitch = sub_.pitch;
    ownFollow_.roll = sub_.roll;
  } else {
    towOut_.push_back({2, station});
  }
}

// 0xA8 (FUN_004a8f80) / 0xA9 (FUN_004a8ff0): with a kingpin out FUN_00525b10(proxy or 0): no longer waiting; refused or
// no proxy -> FUN_00525ab0: target gone, back
void World::towAnswerFrom(uint16_t station, bool accept) {
  if (!kingpin_.on) return;
  towPending_ = false;
  if (!accept || !viewOf(remote_, station)) {
    towTarget_ = 0;
    kingpin_.speed = -1;
  }
}

// 0x2D received (FUN_004a5120, station = the tower): towed by it -> vtable +0x68 (unhooked); its kingpin copies lose
// their target and go back (+0x230 = 0, speed -1)
void World::towReleaseFrom(uint16_t station) {
  if (towedBy_ && towedBy_ == station) {
    towUnhookSelf();
    return;
  }
  for (KingpinCopy& k : kingpinCopies_)
    if (k.station == station && k.target) {
      k.target = 0;
      k.speed = -1;
    }
}

// A276: FUN_004a33c0 (0x01, exit code 3): towed (+0x1BC) by the station that entered the city -> the penalty
// (0x1D / 0x1E for the own home; online the server's), DAT_00603bfc = 0 and FUN_00534950(city - 1): the docking run
// state 2, i.e. straight into that city. The tow ends with it.
void World::cityEnteredBy(uint16_t station, int city) {
  if (!towedBy_ || towedBy_ != station || city < 1 || city > 6 || destroyed()) return;
  towedBy_ = 0;
  towAttached_ = false;
  towedIntoCity_ = city;
}

// FUN_004c32c0 (its report says towed by the own station): only another one and without the pause +0x39C; +0x394 =
// it, +0x398 = 0; with a kingpin out it becomes the kingpin's target, no longer waiting (FUN_00525b10)
void World::towTake(uint16_t station) {
  if (towing_ == station || towCooldownMs_ != 0) return;
  towing_ = station;
  towHooked_ = false;
  if (kingpin_.on) {
    towTarget_ = station;
    towPending_ = false;
  }
}

// FUN_004c3340: kingpin target gone (FUN_00525ab0), 0x2D (FUN_004ac8c0, a SARAC: type >= 0x4E21) and the pause +0x39C
// = 4000, +0x394 / +0x398 = 0, "Schleppvorrichtung" / "ausgeklinkt" (120 / 122, 3000 ms)
void World::towRelease() {
  if (!towing_) return;
  if (kingpin_.on) {
    towTarget_ = 0;
    towPending_ = false;
    kingpin_.speed = -1;
  }
  towOut_.push_back({3, towing_});
  towCooldownMs_ = 4000;
  towing_ = 0;
  towHooked_ = false;
  message_ = catalog_.text(120) + "\n" + catalog_.text(122);
  nextMessageMs_ = 3000;
}

// Player vtable +0x68 FUN_004c33d0: FUN_0051f060 (+0x64, +0x1BC / +0x1C0 = 0), "Schleppvorrichtung" / "ausgeklinkt"
void World::towUnhookSelf() {
  // FUN_0051f060 -> vtable +0x64 FUN_004bc060 (A223): the angle fields from the rows, pitch / roll << 3 -
  // the pull's 4096ths (FUN_0051eb30) become the player's 32768ths again (asin(side.y): the roll changes sign)
  if (towedBy_) sub_.anglesFromOwnRows();
  towedBy_ = 0;
  towAttached_ = false;
  message_ = catalog_.text(120) + "\n" + catalog_.text(122);
  nextMessageMs_ = 3000;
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

// FUN_0051eb30 (one tick of ms): not yet hanging (+0x1C0 = 0) and |towed - tower| = d >= 500: the time it still needs
// T = max((d - 400) / 250, |yaw diff| / 344, |pitch diff| / 344, |roll diff| / 344) * 1000 (DAT_005dadc4 = 250 cm/s,
// DAT_005dadc8 = 344 / 4096 turn per s); T >= ms: position = tower + (towed - tower) * ((T - ms) * 400 / T + d - 400)
// / d, each angle += trunc(diff * ms / T) (at least one unit towards it). Otherwise it hangs: the tower's rows and
// tower - up * 400 >> 10; true at the moment it starts hanging. A223, asm 0x51eb8e..0x51ec34: the targets
// are FUN_004c59a0 of the tower's rows as FUN_0051e890 (pitch asin(forward.y), roll asin(side.y), the heading of the
// forward row in x / z with its quadrant), compared with the towed one's fields +0x16C / +0x170 without wrapping and
// +0x174 wrapped to +-0x800; the rows are rebuilt from the identity with FUN_0051e920(+0x16C) / FUN_0051e9c0(+0x170) /
// FUN_0051ea60(+0x174), unshifted - so the shown pitch / roll are a1 / a2 in 4096ths of a turn.
World::TowFollow World::towFollowOfRows(const Vec3& pos, float yaw, float pitch, float roll) {
  TowFollow f;
  f.pos = pos;
  int sd[3], up[3], fw[3];
  subAxesRad(yaw, pitch, roll, sd, up, fw);
  anglesFromRows(sd, fw, f.a1, f.a2, f.a3);
  f.yaw = yaw;
  f.pitch = pitch;
  f.roll = roll;
  return f;
}

bool World::towFollowStep(TowFollow& f, const Vec3& tpos, float tyaw, float tpitch, float troll, int ms) {
  const double d[3] = {double(f.pos.x) - tpos.x, double(f.pos.y) - tpos.y, double(f.pos.z) - tpos.z};
  const double len = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
  if (!f.attached && len >= 500) {
    int tsd[3], tup[3], tfw[3], t1 = 0, t2 = 0, t3 = 0;
    subAxesRad(tyaw, tpitch, troll, tsd, tup, tfw);
    anglesFromRows(tsd, tfw, t1, t2, t3);
    const int dp = t1 - f.a1, dr = t2 - f.a2;
    int dy = t3 - f.a3;
    if (dy > 0x800) dy -= 0x1000;
    if (dy < -0x800) dy += 0x1000;
    // __ftol of each term (asm 0x51ec41..), the largest as unsigned
    const int64_t t = std::max({int64_t((len - 400.0) / 250.0 * 1000.0), int64_t(std::abs(dp) / 344.0 * 1000.0),
                                int64_t(std::abs(dr) / 344.0 * 1000.0), int64_t(std::abs(dy) / 344.0 * 1000.0)});
    if (t >= ms && t > 0) {
      const double k = ((double(t) - ms) * 400.0 / double(t) + len - 400.0) / len;
      f.pos = {float(tpos.x + d[0] * k), float(tpos.y + d[1] * k), float(tpos.z + d[2] * k)};
      auto step = [&](int diff, int& a) {
        if (diff == 0) return;
        int s = int(diff * double(ms) / double(t));
        if (s == 0) s = diff > 0 ? 1 : -1;
        a += s;
      };
      step(dp, f.a1);
      step(dr, f.a2);
      step(dy, f.a3);
      constexpr double kRad = 2.0 * 3.14159265358979323846 / 4096.0;
      f.yaw = float((f.a3 & 0xfff) * kRad);
      f.pitch = float(f.a1 * kRad);
      f.roll = float(f.a2 * kRad);
      return false;
    }
  }
  int sd[3], up[3], fw[3];
  subAxesRad(tyaw, tpitch, troll, sd, up, fw);
  f.pos = {float(int(tpos.x) - ((up[0] * 400) >> 10)), float(int(tpos.y) - ((up[1] * 400) >> 10)),
           float(int(tpos.z) - ((up[2] * 400) >> 10))};
  f.yaw = tyaw;
  f.pitch = tpitch;
  f.roll = troll;
  const bool now = !f.attached;
  f.attached = true;
  return now;
}

// Per tick (FUN_004b66a0 0x4b68..): the pause +0x39C -= 20; towing: its proxy +0x90 (throttle 0, no capsule, docking
// device in) or unhooked; the winch < 0.01 -> text 572 and unhooked; with the kingpin out FUN_004c3230 or unhooked.
// Destroyed (Player_Destroyed FUN_004be760): unhooked on both sides. The others' reports (FUN_004a2580): towed by the
// own station -> FUN_004c32c0; the own towed one not towed any more -> FUN_004c3340; every towed proxy follows its tower
// (FUN_0051eb30); one hanging at the own SARAC hooks it (FUN_004c3320: +0x398 = 1, winch mode off, 120 / 121).
void World::towTick(float dt) {
  const int ms = int(std::lround(dt * 1000.0f));
  towCooldownMs_ = std::max(0, towCooldownMs_ - ms);
  if (destroyed()) {
    if (towing_) towRelease();
    if (towedBy_) towUnhookSelf();
  }
  for (RemoteSubs::View& v : remote_) {
    if (ownStation_ && v.towedBy == ownStation_) towTake(v.station);
    else if (towing_ == v.station && !(kingpin_.on && towPending_)) towRelease();
  }
  if (towing_) {
    const RemoteSubs::View* t = viewOf(remote_, towing_);
    if (!t || !proxyTowable(*t)) {
      towRelease();
    } else if (ship_ && ship_->efficiency(0x1D) < 0.01) {
      message_ = catalog_.text(572);
      nextMessageMs_ = 3000;
      towRelease();
    } else if (kingpin_.on && !towKeepOk()) {
      towRelease();
    }
  }
  sub_.towLoad = towing_ ? (ship_ ? ship_->damagePercent(0x1D) : 0) : -1;
  sub_.towHooked = towing_ && towHooked_;
  // foreign towed SARACs: drawn at their tower (proxy +0x1BC set by the report, +0x64 angles from the rows at the start)
  for (auto it = towFollow_.begin(); it != towFollow_.end();) {
    const RemoteSubs::View* v = viewOf(remote_, it->first);
    it = v && v->towedBy ? std::next(it) : towFollow_.erase(it);
  }
  for (RemoteSubs::View& v : remote_) {
    if (!v.towedBy) continue;
    Vec3 tp, tv;
    float ty, tpitch, tr;
    if (!towerPose(v.towedBy, tp, ty, tpitch, tr, tv)) continue;
    auto [it, fresh] = towFollow_.try_emplace(v.station, towFollowOfRows(v.pos, v.yaw, v.pitch, v.roll));
    if (towFollowStep(it->second, tp, ty, tpitch, tr, ms) && v.towedBy == ownStation_ && towing_ == v.station) {
      towHooked_ = true;  // FUN_004c3320
      winch_ = false;
      message_ = catalog_.text(120) + "\n" + catalog_.text(121);
      nextMessageMs_ = 3000;
    }
    v.pos = it->second.pos;
    v.yaw = it->second.yaw;
    v.pitch = it->second.pitch;
    v.roll = it->second.roll;
  }
}

int World::towRedirect(int point) const {
  if (!towing_ || !towHooked_ || (point != 0 && point != 1 && point != 4 && point != 5)) return -1;
  for (size_t i = 0; i < remote_.size(); ++i)
    if (remote_[i].station == towing_) return int(i);
  return -1;
}

std::optional<World::TowView> World::towView(uint16_t station) const {
  const auto it = towFollow_.find(station);
  if (it == towFollow_.end()) return std::nullopt;
  return TowView{it->second.pos, it->second.yaw, it->second.pitch, it->second.roll, it->second.attached};
}

// point lights DAT_006202d0 (at most 5), kept across the frames in the order they were set (see lightSlots_): the
// objects' vtable +4 (sprites FUN_0052b5c0, lasers FUN_00523570) set or drop their entry with the current projection
// and clip window. Called for the main view and - A185 - for the camera display: FUN_0043b350 renders the
// terrain with the frame stamp + 1 (FUN_00544ca0(DAT_00640e74 + 1, 1)), so every object there is prepared again with
// the display's projection; its entries are replaced or dropped and the display is lit by them
void World::pointLightPass(float clipW, float clipH, bool mainView) {
  {  // destructors (FUN_0052b2f0 sprite, FUN_005233d0 laser) removed the entries of objects that are gone
    std::set<uint32_t> alive;
    for (const Effect& e : effects_) if (e.lightId) alive.insert(e.lightId);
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
  for (size_t i = effects_.size(); i-- > 0;)
    if (effects_[i].light) area(effects_[i].pos, effects_[i].size > 0 ? effects_[i].size : effects_[i].anim->size, false, i);
  for (size_t i = lasers_.size(); i-- > 0;) area(lasers_[i].pos, laserModel_ ? int(laserModel_->ob.radius) : 0, true, i);
  auto spriteLight = [&](Effect& e) {  // FUN_0052b5c0: sprites with the light flag +0x3C
    const Vec3 c = rast_.toCamera(e.pos);
    if (!gfx_.lights || c.z < cam_.nearZ) { drop(e.lightId); return; }
    const int n = int(e.anim->frames.size()), frame = std::min(n - 1, int(e.t * 1000.0f) / e.frameMs);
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
      else spriteLight(effects_[o.i]);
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
  const int w = sonW_ & ~3, h = sonH_, x0 = sonX_, y0 = sonY_;
  if (w <= 0 || h <= 0 || !terrain_) return;
  double f[3], u[3];
  Vec3 pos;
  if (winch) {  // FUN_0043b6b0: at the player, forward = down row (+0x2C), up = forward row (+0x20), side +0x38
    winchMatrix();
    pos = sub_.pos;
    for (int k = 0; k < 3; ++k) { f[k] = winchAim_.d[k] / 1024.0; u[k] = winchAim_.f[k] / 1024.0; }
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
  const bool click = beamClick_;  // the queue is drained (event type 1 = left button pressed)
  beamClick_ = false;
  if (!beam_ || harvestAll_.phase != 0) return;
  BeamLock& L = lock_;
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
    auto use = [&]() { if (std::string m = fireWeapon(); !m.empty()) { message_ = m; nextMessageMs_ = 3000; } };
    auto wrong = [&]() {  // 336 "Dies ist die falsche" / 337 "Kontrolleinheit für diese Struktur" (3000 ms)
      message_ = catalog_.text(336) + "\n" + catalog_.text(337);
      nextMessageMs_ = 3000;
    };
    int ri = -1, oi = -1;
    const int box = selectedPlatform(&ri, false);  // FUN_005380c0 -> +0x58
    const int torp = box < 0 ? selectedPlatform(&ri, true) : -1;  // FUN_005382d0 -> +0x5C
    const int outp = box < 0 && torp < 0 ? selectedOutpostPlatform(&oi) : -1;  // FUN_005381c0 -> +0x64
    if (box >= 0) {
      if (!L.box) {  // new: BEEP, locked on the place object
        playOwn(Sfx::Beep, 0.4f);
        lockAt(instances_[size_t(refineryPlaceInst_[size_t(ri)][size_t(box)])].pos);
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
        lockAt(instances_[size_t(outpostPlatformInst_[size_t(oi)][size_t(outp)])].pos);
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
          return beam_ ? useRefineryBox(*it) : catalog_.text(216) + "\n" + catalog_.text(217);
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
          return beam_ ? useTorpedoTower() : catalog_.text(240) + "\n" + catalog_.text(217);
        if (it->keyword.size() == 18 && it->keyword.rfind("CITY_", 0) == 0 &&
            it->keyword.compare(6, 12, "_CONTROL_BOX") == 0)  // FUN_00511f30
          return beam_ ? useControlBox(it->keyword[5] - '0') : catalog_.text(236) + "\n" + catalog_.text(217);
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
  for (const WeaponCopy& c : weaponCopies_) {  // 0xAE copies (vtable 0x595564): +0x98 FUN_00529b50, +0x9C FUN_0052d090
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
  t += 20;
  d += speed * 20 / 1000;
  if (d < debrisRng_.range(60, 100) && t < 200) return;
  for (const auto& p : pts) {
    const int z = p[2] - zShift;
    const int P[3] = {int(pos.x), int(pos.y), int(pos.z)};
    Vec3 at;
    float* o[3] = {&at.x, &at.y, &at.z};
    for (int k = 0; k < 3; ++k) *o[k] = float(P[k] + ((fwd[k] * z + up[k] * p[1] + side[k] * p[0]) >> 10));
    if (Effect* e = spawnEffect("OBJECT\\CLOUD\\CLOUD.BI", at, 250, 100)) {
      e->maxSpeed = 1000;
      e->inc = (1000 * 20) / std::max(1, int(e->anim->frames.size()) * 250);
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
  if (gone) message_ = catalog_.text(591);
  if (netRefineries_) effectNet_.push_back({2});  // 0xB0 FUN_004ae0a0 (the range is the server's)
  // FUN_00559ee0: range 15000, at more than 50 % damage (125 - %) * 200; FUN_004ae0a0 sends it to the others.
  // FUN_00535790 (outside the city, DAT_005dbd44 = 0): every SARAC (0x4E22 / 0x2711) within the range, the own one
  // included, sparks for 3000 ms (+0x200 = 3000, +0x204 = 0)
  sparkMs_ = 3000;
  sparkNext_ = 0;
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
  const size_t before = effects_.size();
  spawnEffect("OBJECT\\EXPL\\EXPL.BI", bu.pos, 400, 200);
  if (effects_.size() > before) {
    Effect& e = effects_.back();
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
    return d <= R / 3 ? 3 * D : d <= 2 * R / 3 ? 2 * D : d <= R ? D : 0;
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
      hitPolice(b, band(b.pos, int(policeRadius_)), true, 5);
      ++hits;
    }
  for (size_t i = 0; i < remote_.size(); ++i) {  // foreign SARACs: type 5 (SONICHIT at the owner)
    if (!remote_[i].fresh) continue;
    const Model* rm = remoteModel(remote_[i].shipClass);
    if (const int dmg = band(remote_[i].pos, rm ? rm->ob.radius : 500); dmg > 0) {
      hitRemote(i, dmg, 5, 0, 0);
      ++hits;
    }
  }
  const int tr = transportModel_ ? transportModel_->ob.radius : 0;
  for (size_t k = transports_.size(); k-- > 0;)  // transport ships: FUN_00552590 (points, type ignored offline)
    if (const int dmg = band(transports_[k].pos, tr); dmg > 0) {
      damageTransport(k, dmg);
      ++hits;
    }
  for (Torpedo& t : torpedoes_)
    if (band(t.pos, t.model ? t.model->ob.radius : 0) > 0) t.range = t.travelled;  // +0x190 = 1
  for (Mine& m : mines_)
    if (!m.fixed && band(m.pos, mineModel_ ? mineModel_->ob.radius : 0) > 0) m.fuse = true;
  // FUN_00533850(R): every moving object with d <= R, the own SARAC included: +0x1F8 = 1000 ms smoke, +0x1FC = 0
  smokeMs_ = 1000;
  smokeNext_ = 0;
  for (const AnimalPos& ap : animalsNear(float(R) + 30000.0f)) {
    const Model* am = animalModels_[size_t(animals_.animals()[size_t(ap.index)].type)];
    if (fx::length3(int(ap.pos.x) - P[0], int(ap.pos.y) - P[1], int(ap.pos.z) - P[2]) - own - (am ? am->ob.radius : 0) <= R)
      smokers_.push_back({ap.index, -1, 1000, 0});
  }
  for (size_t k = 0; k < police_.boats().size(); ++k) {
    const PoliceBoat& b = police_.boats()[k];
    if (b.active && fx::length3(int(b.pos.x) - P[0], int(b.pos.y) - P[1], int(b.pos.z) - P[2]) - own - int(policeRadius_) <= R)
      smokers_.push_back({-1, int(k), 1000, 0});
  }
  for (const Transport& t : transports_)
    if (fx::length3(int(t.pos.x) - P[0], int(t.pos.y) - P[1], int(t.pos.z) - P[2]) - own - tr <= R)
      smokers_.push_back({-1, -1, 1000, 0, t.id});
  playOwn(Sfx::Sonic, 0.8f);  // FUN_00459590(SARAC, 0x15 = SONIC)
  if (netRefineries_) effectNet_.push_back({1});  // 0x8A FUN_004ad850
  return hits;
}

void World::damageShip(int amount, int zone, int type) {
  if (!ship_ || invulnerable_) return;  // FUN_004bf7b0: DAT_00639764 (cheat word wryipxvn) - nothing at all
  // FUN_004bf7b0 (Player vtable +0x48): sound at the player before the damage - type 5 SONICHIT (0x14), 0x10 HIT,
  // 0 none, others HIT with the channel volume v = 0x310 (no amount), 6 * amount + 0x34C below 30, else 0x400
  // (FUN_00495750: +0x24 = 10000 (v - 1024) / 1024 mB)
  if (type == 5) playOwn(Sfx::SonicHit, 0.8f);
  else if (type == 0x10) playOwn(Sfx::Hit, 0.8f);
  else if (type != 0) {
    playOwn(Sfx::Hit, 0.8f * float(std::pow(10.0, channelMb(damageSoundVolume(amount)) / 2000.0)));
  }
  // FUN_004bf7b0 before the damage: case 0x10 FUN_004168b0(5), else 4, .., 1 (the first the energy allows); case 0x13
  // (shock torpedo) FUN_004168b0(amount), else amount - 1, .., 1 - Cargo_DecreasePower takes nothing when the
  // storages hold less than asked
  if (type == 0x10 || type == 0x13)
    for (int n = type == 0x10 ? 5 : amount; n > 0 && !ship_->usePower(n); --n) {
    }
  lastDamageType_ = type;  // FUN_004bf7b0 hands it to Net_SendDestroyed when this call destroys the SARAC
  // the damage itself: shared with the server's damage book (inv::applyDamage); ship_ is the player's ship
  if (player_ && ship_ == &player_->ship) inv::applyDamage(*player_, catalog_, amount, zone, type);
  else ship_->takeDamage(amount, zone, type, nullptr);
  // FUN_004bf7b0: with an amount and the option, FUN_0048e030(0x100 up to 50 / 0x200 above, direction of the face)
  if (amount != 0 && ffOption_) ffCmd(amount <= 0x32 ? 0x100 : 0x200, 1, joy::ffHitDirection(zone));
}

std::string World::helpTopic() const {
  const CatalogItem* w = player_ ? weapons::weaponAt(*player_, catalog_, player_->activeWeapon) : nullptr;
  // vtable +0x1C of the active weapon (FUN_00410750): 0x3B..0x3F REFINERY_BOX_1..5, 0x44 WEAPON_TORPEDO_TOWER
  const bool claim = w && (w->keyword.rfind("REFINERY_BOX_", 0) == 0 || w->keyword == "WEAPON_TORPEDO_TOWER");
  std::string t;
  if (beam_) {  // DAT_00643ccc
    // DAT_00643b38 / DAT_00643b3c: box / torpedo place under the beam
    if (selectedPlatform(nullptr, false) >= 0 || selectedPlatform(nullptr, true) >= 0 || claim) return "CLAIMREF";
    t = "TRBEAM";
  } else if (view_ == View::Seraphim) {  // DAT_00634450 == 10
    return "SERAPHIM";
  } else if (dockDevice_) {  // player +0x28C
    return "DOCKINGP";
  } else if (winch_) {  // DAT_00643cd0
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
  if (beam_ || targetCand_ < 0) return;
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
  for (const Transport& tr : transports_) {  // TRANSPORT_SHIP: vtable +0x50 = 1 (FUN_00403250)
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
    if (targetAnnounced_ != best) message_ = catalog_.text(173) + "\n" + catalog_.text(174);  // "Zielerfassung aktiviert"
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

void World::setPlayer(Player* p) {
  player_ = p;
  if (!p) return;
  mines_.clear();  // saved mines (A138)
  for (const Player::SavedMine& sm : p->mines) {
    Mine m;
    m.kind = sm.kind;
    m.pos = {sm.x, sm.y, sm.z};
    m.dir = {sm.dx, 0, sm.dz};
    m.hspeed = sm.hspeed;
    m.vspeed = sm.vspeed;
    m.timer = sm.timer;
    m.damage = sm.damage;
    m.settled = sm.settled;
    m.fixed = sm.fixed;
    m.manual = sm.manual;
    m.smart = sm.smart;
    m.tag = sm.tag >= -1 ? sm.tag : homeSelId_;  // older saves without the tag: the home city now
    mines_.push_back(m);
  }
  transports_.clear();  // saved transport ships (A97): route rebuilt, elapsed time and damage restored
  for (const Player::SavedTransport& st : p->transports)
    if (startTransport(st.refinery, st.city, st.goods)) {
      transports_.back().t = float(st.t);
      transports_.back().damage = st.damage;
      updateTransports(0.0f);
    }
  carcasses_.clear();  // saved carcasses / beacons
  for (const Player::SavedCarcass& sc : p->carcasses)
    if (const CatalogItem* it = catalog_.find(sc.itemId)) {
      Carcass c{it, model(it->model), {sc.x, sc.y, sc.z}, sc.yaw, nextCarcassKey_--};
      if (sc.variant > 0) {
        const std::vector<const Model*> vars = itemVariants(*it);
        if (size_t(sc.variant) < vars.size() && vars[size_t(sc.variant)]) c.model = vars[size_t(sc.variant)];
        c.variant = sc.variant;
      }
      if (sc.full) {
        c.full = true;
        c.up = {sc.ux, sc.uy, sc.uz};
        c.dir = {sc.dx, sc.dy, sc.dz};
        c.side = {c.up.y * c.dir.z - c.up.z * c.dir.y, c.up.z * c.dir.x - c.up.x * c.dir.z, c.up.x * c.dir.y - c.up.y * c.dir.x};
      }
      c.beaconPoints = sc.bPoints;
      c.damage = sc.damage;
      // a salvage object saved while sinking goes on sinking from rest (speeds are not saved, own savegame A138)
      if (!sc.full && c.model && c.pos.y + float(c.model->ob.minY) > groundHeight(c.pos.x, c.pos.z) + 2) c.falling = true;
      c.beaconHome = sc.bHome;
      c.beaconBanned = sc.bBanned;
      carcasses_.push_back(c);
    }
  for (const Player::RefineryState& rs : p->refineries) {
    if (rs.index < 0 || rs.index >= int(refineries_.refineries.size())) continue;
    Refinery& r = refineries_.refineries[size_t(rs.index)];
    r.state = rs.state;
    if (rs.state == 3 && rs.ownerCity > 0) r.ownerCity = rs.ownerCity;
    for (size_t k = 0; k < r.places.size() && k < rs.levels.size(); ++k) r.places[k].level = rs.levels[k];
    for (size_t k = 0; k < r.places.size() && k < rs.placed.size(); ++k) r.places[k].placedS = rs.placed[k];
    for (size_t k = 0; k < r.places.size() && k < rs.damages.size(); ++k) r.places[k].damage = rs.damages[k];
    refreshRefinery(rs.index);
  }
  for (const Player::OutpostState& os : p->outposts) {
    if (os.index < 0 || os.index >= int(outposts_.size())) continue;
    Outpost& o = outposts_[size_t(os.index)];
    for (size_t k = 0; k < o.platforms.size() && k < os.boxes.size(); ++k) o.platforms[k].box = os.boxes[k];
    refreshOutpost(os.index);
  }
}

bool World::toggleDockingDevice(bool key) {
  // FUN_00460270 (key D, key table 0x5B5540, text 438) -> FUN_004bef40(1, 1): not in a combat mode, not destroyed
  // (+0x190), not in the capsule (+0x388); switching on only 2000 ms after the last switch-off (+0x2A4)
  // (key path: FUN_004bdca0 refuses during silent running +0x270)
  if (destroyed() || inCapsule() || combat_) return false;
  if (key && silentBlocks()) return false;
  if ((towedBy_ || towing_) && !dockDevice_) {  // +0x1BC / +0x394: texts 543 / 544, 3000 ms
    message_ = catalog_.text(543) + "\n" + catalog_.text(544);
    nextMessageMs_ = 3000;
    return false;
  }
  if (!dockDevice_) {
    if (dormantMs_ >= 0) return false;  // DAT_00643be4 != 0: no switching on in the dormant mode
    if (kingpin_.on) return false;      // DAT_00643990: a kingpin out
    if (clockMs_ - dockToggleMs_ < 2000.0) return false;
  } else {
    dockToggleMs_ = clockMs_;
  }
  dockDevice_ = !dockDevice_;
  if (dockDevice_ && winch_) toggleWinch();  // FUN_00534cc0
  if (!dockDevice_) priv_.leaveTrade(pdPartner_);  // asm 0x4bf0bf: kind 7 to +0x294, case 7 locally
  if (!dockDevice_) playerUndock();          // FUN_004bef40: switching off -> FUN_004c06e0
  // parts to the class angles (DockingOn) or back to 0: in 3000 ms in the outside views (DAT_00634450 3/10/11/12),
  // else at once
  const bool outside = view_ == View::External || view_ == View::Seraphim || view_ == View::Photo;
  moveDockingDevice(dockDevice_, outside ? 3000 : 0);
  playOwn(Sfx::DockOn, 0.6f);  // FUN_00459590(ECX = player, EDX = 0xC = DOCKON) at the player
  return true;
}

void World::setDockingDevice(bool on) {
  dockDevice_ = on;
  moveDockingDevice(on, 0);
}

void World::moveDockingDevice(bool on, int duration) {
  if (!subModel_ || !subMoves_) return;
  const auto& t = sub_.shipClass().dockingOn;
  for (int k = 0; k < 4 && t[size_t(k)] != 0; ++k)  // FUN_004a0270(k + 1, target, 0, duration)
    subMoves_->set(subModel_->ob, k + 1, on ? t[size_t(k)] : 0, 0, duration, uint32_t(clockMs_));
}

std::shared_ptr<MoveState> World::newMoves(const Model* m) {
  if (!m || !m->ob.animated()) return nullptr;
  auto st = std::make_shared<MoveState>();
  st->init(m->ob, uint32_t(clockMs_));
  return st;
}

void World::placePlatformLegs(Instance& in, float x, float z, int dx, int dz) {
  // FUN_00514e50: ground (terrain vtable +0x6C) at the centre and the corners (+-334, +-334) rotated like the
  // refinery (x' = (dz*lx + dx*lz) >> 10, z' = (dz*lz - dx*lx) >> 10, towards zero); the object stands at the
  // highest of them + 600 (DAT_005d98f8), the legs (MovedThings 4..7, FUN_00515130) reach down to their corner:
  // (ground_k - highest - 600) + 244
  static const int kx[5] = {0, 334, 334, -334, -334}, kz[5] = {0, -334, 334, -334, 334};
  int y[5];
  for (int k = 0; k < 5; ++k) {
    const int wx = int(x) + (dz * kx[k] + dx * kz[k]) / 1024, wz = int(z) + (dz * kz[k] - dx * kx[k]) / 1024;
    y[k] = int(std::lround(groundHeight(float(wx), float(wz))));
  }
  int hi = 0;
  for (int k = 1; k < 5; ++k)
    if (y[hi] < y[k]) hi = k;
  const int top = y[hi];
  in.pos.y = float(top + 600);
  in.moves = newMoves(in.model);
  if (in.moves)
    for (int k = 0; k < 4; ++k) in.moves->set(in.model->ob, 4 + k, y[k + 1] - top - 600 + 244, 0, 0, uint32_t(clockMs_));
}

void World::updateRefineryLifts() {
  for (int ri = 0; ri < int(refineryLift_.size()); ++ri) {  // FUN_00516e90 / FUN_005148d0: raised with a unit
    const bool want = refineries_.refineries[size_t(ri)].level() != 0;
    if (want != refineryLift_[size_t(ri)].raised) setRefineryRaised(ri, want, true);
    if (refineryLift_[size_t(ri)].anim) applyRefineryLift(ri, true);
  }
}

void World::setRefineryRaised(int i, bool raised, bool animate) {
  // FUN_00514300(raised, animate, now): restarts / reverses the 10000 ms animation (+0x7C) or sets it at once
  RefineryLift& l = refineryLift_[size_t(i)];
  if (l.raised == raised) return;
  l.raised = raised;
  if (!animate) { applyRefineryLift(i, false); return; }
  if (!l.anim) { l.anim = true; l.start = clockMs_; }
  else if (l.start < clockMs_) l.start = l.start - 10000.0 + clockMs_;  // as in the original (unsigned arithmetic)
  else l.start = clockMs_;
}

void World::applyRefineryLift(int i, bool animate) {
  // FUN_00513b80(animate, now): +0x2C between +0x44 (lowered) and +0x40 (raised), the object follows (+0x74..+0x7C)
  RefineryLift& l = refineryLift_[size_t(i)];
  if (size_t(i) >= refineryMainInst_.size()) return;
  Instance& in = instances_[size_t(refineryMainInst_[size_t(i)])];
  const int lo = l.top + 1000, hi = l.top + 2000;
  if (animate && l.anim) {
    const double u = clockMs_ - l.start;
    if (u <= 10000.0) {
      const int a = l.raised ? lo : hi, b = l.raised ? hi : lo;
      in.pos.y = float(int((b - a) * u / 10000.0) + a);
      return;
    }
    l.anim = false;
  }
  in.pos.y = float(l.raised ? hi : lo);
}

int World::dockableRefinery() const {
  if (!dockDevice_ || destroyed()) return -1;  // FUN_004c4160: only with the docking device (+0x28C)
  const float reach = sub_.shipClass().dockingReach;
  const float cp = std::cos(sub_.pitch);
  const Vec3 probe = sub_.pos + Vec3{std::sin(sub_.yaw) * cp, std::sin(sub_.pitch), std::cos(sub_.yaw) * cp} * reach;
  for (int i = 0; i < int(refineries_.refineries.size()); ++i) {
    const Refinery& r = refineries_.refineries[size_t(i)];
    if (r.state == 0) continue;  // FUN_00516fd0 / FUN_00516ce0(1): only refineries with an owner
    if (std::abs(probe.x - r.x) + std::abs(probe.z - r.z) + std::abs(probe.y - refineryGates_[size_t(i)][0].y) >= 5001)
      continue;
    for (const Vec3& g : refineryGates_[size_t(i)]) {
      const Vec3 d = g - probe;
      if (d.x * d.x + d.y * d.y + d.z * d.z < 300.0f * 300.0f) return i;
    }
  }
  return -1;
}

void World::undockRefinery(int i) {
  if (i < 0 || i >= int(refineries_.refineries.size())) return;
  const Refinery& r = refineries_.refineries[size_t(i)];
  // FUN_004788b0: position -= forward row (+0x80, 1024 long) / 10, i.e. about 1 m back, same heading; a extended
  // docking device is retracted (FUN_004bef40(1, 0), so the gate does not catch it again), +0x3E8 = 0, back to the sea
  // (FUN_00533a50). Speed and engines stay (A168 resolved: neither the docking FUN_004c4340 / FUN_004bc090 nor the
  // leaving touch +0x154)
  int sd[3], up[3], fw[3];
  sub_.axes(sd, up, fw);
  sub_.pos = Vec3{float(int(sub_.pos.x) - fw[0] / 10), float(int(sub_.pos.y) - fw[1] / 10), float(int(sub_.pos.z) - fw[2] / 10)};
  if (dockDevice_) toggleDockingDevice(false);
  updateCamera();
  // FUN_004788b0: a refinery without owner (+0x54 == 0) -> FUN_0043a880(1, 7000, text 249 "Raffinerie", 255 "ist
  // deaktiviert")
  if (r.state == 0) {
    message_ = catalog_.text(249) + "\n" + catalog_.text(255);
    nextMessageMs_ = 7000;
  }
}

void World::refreshRefinery(int i) {
  if (i < 0 || i >= int(refineries_.refineries.size())) return;
  const Refinery& r = refineries_.refineries[size_t(i)];
  for (size_t k = 0; k < r.places.size(); ++k) {
    Instance& in = instances_[size_t(refineryPlaceInst_[size_t(i)][k])];
    const std::string& name = r.places[k].torpedo
                                  ? (r.places[k].level > 0 ? refineries_.towerObject : refineries_.platformObject)
                                  : (r.places[k].level > 0 ? refineries_.boxLargeObject : refineries_.boxLevel0Object);
    if (const Model* m = model(name)) {
      if (in.model == m) continue;  // unchanged (keeps its move state)
      in.model = m;
      in.pos.y = groundHeight(in.pos.x, in.pos.z) - float(m->ob.minY);
      in.moves = newMoves(m);
      if (r.places[k].torpedo) placePlatformLegs(in, float(r.places[k].x), float(r.places[k].z), r.dirX, r.dirZ);
    }
  }
}

int World::selectedPlatform(int* refinery, bool torpedo) const {
  // FUN_005380c0 (box place, place object type 1 -> beam +0x58) / FUN_005382d0 (torpedo place, type 2 -> +0x5C):
  // the static objects of the terrain cell under the beam point; the place whose object contains the beam point
  // (vtable +0x1C). Only while the beam point exists (cabin views, FUN_00536850). Box places test the beam point
  // itself (asm 0x5380e8 lea [ebx + 0x24]); torpedo places (on legs, 600 above the highest corner) the point with the
  // y of the place object (asm 0x5383a6: +0x78), i.e. only x / z
  Vec3 bp;
  if (!beam_ || !beamPoint(bp)) return -1;
  for (int i = 0; i < int(refineries_.refineries.size()) && i < int(refineryPlaceInst_.size()); ++i) {
    const Refinery& r = refineries_.refineries[size_t(i)];
    for (int k = 0; k < int(r.places.size()) && k < int(refineryPlaceInst_[size_t(i)].size()); ++k) {
      const int inst = refineryPlaceInst_[size_t(i)][size_t(k)];
      Vec3 q = bp;
      if (torpedo && inst >= 0 && inst < int(instances_.size())) q.y = instances_[size_t(inst)].pos.y;
      if (r.places[size_t(k)].torpedo == torpedo && insideInstance(inst, q)) {
        if (refinery) *refinery = i;
        return k;
      }
    }
  }
  return -1;
}

std::string World::useRefineryBox(const CatalogItem& box) {
  // REFINERY_BOX_n in the active weapon slot, fired with the beam on (FUN_00511590)
  const int level = box.keyword.back() - '0';
  int ri = -1;
  const int place = selectedPlatform(&ri);
  auto two = [&](int t) { return catalog_.text(t) + "\n" + catalog_.text(t + 1); };
  // FUN_00511590: an outpost platform under the beam -> 336/337 "Dies ist die falsche Kontrolleinheit ..."
  if (selectedOutpostPlatform(nullptr) >= 0) return catalog_.text(336) + "\n" + catalog_.text(337);
  if (place < 0) return two(216);  // "Plattform für eine Raffinerieeinheit mit dem Traktorstrahl auswählen"
  // FUN_00511590: the checks (on a copy - the unit is only set on arrival, FUN_0051a110)
  Refinery trial = refineries_.refineries[size_t(ri)];
  const int rc = placeRefineryBox(trial, place, level, std::abs(sub_.speed) < 1, nullptr);
  if (rc == 140) return catalog_.text(140) + "\n" + catalog_.text(220);
  if (rc == 227) return catalog_.text(227);
  if (rc != 0) return two(rc);
  // FUN_00518550 -> FUN_00512d40: the way must not cross the building (599/600 "Umfahre die Einrichtung, ...")
  if (wayBlocked(ri, place)) return two(599);
  for (const UnitFlight& f : unitFlights_)  // a unit already flies to this place: nothing happens
    if (f.refinery == ri && f.place == place) return "";
  // FUN_005118a0: the unit leaves the weapon bay (in_ECX[0x2D] = 1) and flies; no message now; +0x210 =
  // DAT_005d98e0[level] (250) * +0x28 / vtable +0x1B0(10000) (durability 250, FUN_00511cf0 / FUN_005114b0)
  UnitFlight uf;
  uf.damage = 250 * weaponDamage() / 250;
  if (netRefineries_) refineryNet_.push_back({0, ri, place, level, uf.damage});  // 0x4F before the cargo report
  cargo::remove(*player_, weapons::weaponBay(*player_, player_->activeWeapon));
  uf.pos = launchPoint();
  uf.dir = launchHeading();
  uf.refinery = ri;
  uf.place = place;
  uf.level = level;
  if (!unitModel_) unitModel_ = model("object\\refinery\\refinbox\\commbox.ob");
  unitFlights_.push_back(uf);
  return "";
}

void World::updateUnitFlights(float dt) {
  for (size_t i = 0; i < unitFlights_.size();) {
    UnitFlight& f = unitFlights_[i];
    Refinery& r = refineries_.refineries[size_t(f.refinery)];
    // target: the place object's point (+0x20C, +0x28..: the ground point at the place, FUN_005127f0)
    const Vec3 target = placePoint(f.refinery, f.place);
    if (flightStep(f.pos, target, 500, 299)) { ++i; continue; }  // FUN_00519ca0: 299 < distance -> still flying
    const Vec3 d{float(f.dir[0]), float(f.dir[1]), float(f.dir[2])};  // +0x80 (FUN_00519e70)
    if (netRefineries_) {  // 0x51: the server sets it (or refuses: refineryBoxRefused)
      refineryNet_.push_back({1, f.refinery, f.place, f.level, f.damage});
      unitFlights_.erase(unitFlights_.begin() + long(i));
      continue;
    }
    // FUN_0051a110: set it (the place must still be free, FUN_00517a50); level 1 claims the refinery (FUN_005173b0)
    // with the 10 s message 233 / 234
    bool claimed = false;
    const int rc = placeRefineryBox(r, f.place, f.level, true, &claimed, wallS());
    if (rc == 0) {
      r.places[size_t(f.place)].damage = f.damage;  // FUN_0051a110: place +0x38 = +0x210
      if (f.level == 1) { message_ = catalog_.text(233) + "\n" + catalog_.text(234); nextMessageMs_ = 10000; }  // FUN_0043a880(1, 10000, ..)
      noteRefineryLevel(f.refinery);  // FUN_00516e90 -> +0x164 / +0x168
      refreshRefinery(f.refinery);
      rememberRefinery(f.refinery);
    } else {  // FUN_00519e70: a new unit of this level, 3 m back and 1 m up, into the sea
      dropDevice("REFINERY_BOX_" + std::to_string(f.level), f.pos, d, 300.0f, 100.0f, 100,
                 250 * f.damage / 250);  // +0x28 = vtable +0x1B0(10000) * +0x210 / DAT_005d98e0[level]
    }
    unitFlights_.erase(unitFlights_.begin() + long(i));
  }
}

int World::weaponDamage() const {
  if (!player_) return 0;
  const int a = cargo::anchorOf(*player_, weapons::weaponBay(*player_, player_->activeWeapon));
  return a >= 0 && a < int(player_->cargoDamage.size()) ? player_->cargoDamage[size_t(a)] : 0;
}

std::string World::useTorpedoTower() {
  int ri = -1;
  const int place = selectedPlatform(&ri, true);
  auto two = [&](int a, int b) { return catalog_.text(a) + "\n" + catalog_.text(b); };
  if (place < 0) return two(240, 217);  // "Du mußt einen Torpedoturm auswählen" "mit dem Traktorstrahl auswählen"
  const int rc = placeTorpedoTower(refineries_.refineries[size_t(ri)], place, std::abs(sub_.speed) < 1);
  if (rc == 241) return two(241, 219);
  if (rc == 140) return two(140, 242);
  if (rc == 602) return two(602, 604);
  if (rc == 227) return catalog_.text(227);
  if (rc != 0) return two(240, 217);
  if (wayBlocked(ri, place)) return two(599, 601);  // FUN_00559990 -> FUN_00518550: "... um den Torpedoturm zu plazieren."
  // FUN_00559b80: tower weapon object (object\refinery\tower\weapon.ob, FUN_0051a350, +0x154 = 500 cm/s) starts 5 m
  // before the SARAC (FUN_00559da0); +0x210 = (+0x28 / 10000) * 150 (DAT_005d991c) / vtable +0x1B0(10000)
  // (FUN_00407b90: +0x24 / 10000 = durability 150, FUN_005598b0) = the damage points
  TowerFlight tf;
  tf.damage = (weaponDamage() / 10000) * 150 / 150;
  if (netRefineries_) refineryNet_.push_back({0, ri, place, 1, tf.damage});  // 0x55 FUN_004acf40
  cargo::remove(*player_, weapons::weaponBay(*player_, player_->activeWeapon));  // in_ECX[0x2c] = 1: used up
  tf.pos = launchPoint();
  tf.dir = launchHeading();
  tf.refinery = ri;
  tf.place = place;
  if (!towerModel_) towerModel_ = model("object\\refinery\\tower\\weapon.ob");
  towerFlights_.push_back(tf);
  return "";
}

namespace {
// FUN_005536d0(10): an (x, z) pair scaled to length 1024
std::array<int, 2> norm1024(double x, double z) {
  const double l = std::sqrt(x * x + z * z);
  if (l <= 0) return {0, 0};
  return {int(x * 1024.0 / l), int(z * 1024.0 / l)};
}
// FUN_0047b1a0: arc cosine of c / 1024 in 1024 units per turn (0x100 = 90 degrees)
int acos1024(int c) { return int(std::acos(std::clamp(c / 1024.0, -1.0, 1.0)) * 512.0 / 3.14159265358979); }
// FUN_00552280 -> FUN_00552240: turn time (ms) from direction a to b, both (x, z) normalised, at `rate` units per second
int turnMs(int rate, const std::array<int, 3>& a, const std::array<int, 3>& b) {
  const auto u = norm1024(a[0], a[2]), v = norm1024(b[0], b[2]);
  return acos1024((u[0] * v[0] + u[1] * v[1]) >> 10) * 1000 / rate;
}
// FUN_005522f0: a turned towards b by rate * t / 1000 units (perpendicular on the side of b), normalised to 1024
std::array<int, 3> turnTowards(const std::array<int, 3>& a, const std::array<int, 3>& b, int rate, int t) {
  if (t == 0) return a;
  const int p1 = a[0], p2 = a[2], p3 = b[0], p4 = b[2];
  const int px = p2 * p3 - p4 * p1 >= 0 ? p2 : -p2, pz = p2 * p3 - p4 * p1 >= 0 ? -p1 : p1;
  const double th = double(unsigned(rate * t) / 1000u) * 3.14159265358979 / 512.0;
  const auto o = norm1024(std::cos(th) * p1 + std::sin(th) * px, std::cos(th) * p2 + std::sin(th) * pz);
  return {o[0], 0, o[1]};
}
}  // namespace

int World::transportClearance(const Transport& t) const {
  // vtable +0x38 FUN_0051f090: the lowest model points (box bottom corners, minY) against the ground: max(ground - y + 1)
  // over the points at or below the ground, else 0
  if (!transportModel_) return 0;
  const auto& ob = transportModel_->ob;
  const float c = std::cos(t.yaw), sn = std::sin(t.yaw);
  int best = 0;
  for (const int lx : {ob.minX, ob.maxX})
    for (const int lz : {ob.minZ, ob.maxZ}) {
      const float x = t.pos.x + c * float(lx) + sn * float(lz), z = t.pos.z - sn * float(lx) + c * float(lz);
      const int g = int(groundHeight(x, z)), y = int(t.pos.y) + ob.minY;
      if (best <= g - y) best = g - y + 1;
    }
  return best;
}

bool World::cityRectBySel(int sel, int& x, int& z, int& w, int& d) const {
  static const int kWorld[] = {-1, 3, 0, 1, 2, 4, 5};  // SEL_CITY -> world order (cityNameBySel)
  if (sel < 1 || sel > 6 || kWorld[sel] >= int(cities_.size()) || !terrain_) return false;
  const City& c = cities_[size_t(kWorld[sel])];
  const float cs = cellToWorldX(1.0f) - cellToWorldX(0.0f);
  x = int(cellToWorldX(float(c.cellX)));
  z = int(cellToWorldZ(float(c.cellZ)));
  w = int(float(c.cellDX) * cs);
  d = int(float(c.cellDZ) * cs);
  return true;
}

bool World::startTransport(int refinery, const std::string& cityName, std::vector<std::pair<int, int>> goods) {
  // FUN_00552960 -> FUN_00550740(refinery, city, start time, owner 1 = own ship, name, .., 0)
  if (refinery < 0 || refinery >= int(refineries_.refineries.size()) || !terrain_) return false;
  const Refinery& r = refineries_.refineries[size_t(refinery)];
  Transport t;
  t.refinery = refinery;
  t.goods = std::move(goods);  // FUN_00517ac0 -> FUN_00552650: +0x2DC = copy of the contents +0x114
  t.city = cityName;  // +0x2B8 (vtable +0x80 FUN_00552f20; info line text 258)
  for (int sel = 1; sel <= 6; ++sel)
    if (cityNameBySel(sel) == cityName) t.citySel = sel;
  // FUN_004222b0(2, +0x2C0, +0x2C4): the third gate of the city, counted over its dock objects in order
  int seen = 0;
  for (size_t ii = 0; ii < instances_.size() && t.gate < 0; ++ii) {
    const Instance& in = instances_[ii];
    if (!in.hasDock || in.city < 0 || in.city >= int(cities_.size()) || cities_[size_t(in.city)].name != cityName) continue;
    if (2 < seen + int(in.gates.size())) { t.inst = int(ii); t.gate = 2 - seen; }
    seen += int(in.gates.size());
  }
  if (t.gate < 0) return false;
  // main refinery object (FUN_00513050): +0x8C = (dirX, 0, dirZ); logical height +0x40 = highest ground of the centre
  // and the four corners (local (-514,517) (-514,-516) (515,-516) (512,517)) + DAT_005d98d8 (2000); docking point +0x80
  // = (+0x28, +0x40, +0x30) + rows * (0, -197, -732)
  const auto dn = norm1024(r.dirX, r.dirZ);
  t.dir = {dn[0], 0, dn[1]};
  const float fx = t.dir[0] / 1024.0f, fz = t.dir[2] / 1024.0f;
  auto local = [&](float lx, float lz) { return Vec3{float(r.x) + fz * lx + fx * lz, 0, float(r.z) - fx * lx + fz * lz}; };
  float top = groundHeight(float(r.x), float(r.z));
  for (const auto& c : {std::array<float, 2>{-514, 517}, {-514, -516}, {515, -516}, {512, 517}}) {
    const Vec3 q = local(c[0], c[1]);
    top = std::max(top, groundHeight(q.x, q.z));
  }
  const int refY = int(top) + 2000;
  const int dockX = r.x - 732 * t.dir[0] / 1024, dockY = refY - 197, dockZ = r.z - 732 * t.dir[2] / 1024;
  // FUN_00550740: the ship's hook point C = (0, -413, 1109) (mean of six model points + 10 forward) on the dock:
  // L = dock - (up * -413 + dir * 1109) / 1024; H0 = L - dir * DAT_005ddb10 (2000) / 1024
  t.L = {dockX - 1109 * t.dir[0] / 1024, dockY + 413, dockZ - 1109 * t.dir[2] / 1024};
  t.H0 = {t.L[0] - 2000 * t.dir[0] / 1024, t.L[1], t.L[2] - 2000 * t.dir[2] / 1024};
  // FUN_00552100: W1 = H0 clamped into the city rectangle widened by DAT_005ddb14 (40000), y = ground + 2000;
  // W1w = W1 in the torus copy next to the refinery (+0x10/+0x14, world size DAT_00644f7c / DAT_006494c0)
  int cx = 0, cz = 0, cw = 0, cd = 0;
  cityRectBySel(t.citySel, cx, cz, cw, cd);
  t.W1 = {std::clamp(t.L[0], cx - 40000, cx + cw + 40000), 0, std::clamp(t.L[2], cz - 40000, cz + cd + 40000)};
  t.W1[1] = int(groundHeight(float(t.W1[0]), float(t.W1[2]))) + 2000;
  t.W1w = t.W1;
  const int ww = int(terrain_->width * terrain_->cellSize), wd = int(terrain_->depth * terrain_->cellSize);
  if (t.W1w[0] - r.x < -(ww >> 1)) t.W1w[0] += ww;
  else if (t.W1w[0] - r.x > (ww >> 1)) t.W1w[0] -= ww;
  if (t.W1w[2] - r.z < -(wd >> 1)) t.W1w[2] += wd;
  else if (t.W1w[2] - r.z > (wd >> 1)) t.W1w[2] -= wd;
  const auto d1 = norm1024(t.W1w[0] - t.H0[0], t.W1w[2] - t.H0[2]);
  t.D1 = {d1[0], 0, d1[1]};
  // phase 5: turn (DAT_005ddb1c = 100 units/s) or the climb to ground + 4500 at 1500 cm/s (DAT_005ddb04), the longer
  t.T5 = turnMs(100, t.dir, t.D1);
  const int g0 = int(groundHeight(float(t.H0[0]), float(t.H0[2])));
  const int climb = std::abs(t.H0[1] - 4500 - g0) * 1000 / 1500;
  if (t.T5 < climb) t.T5 = climb;
  t.T5 = std::max(t.T5, 1);
  t.rate5 = acos1024((t.D1[0] * t.dir[0] + t.D1[2] * t.dir[2]) >> 10) * 1000 / t.T5;
  t.climb5 = double(t.H0[1] - 4500 - g0) / double(t.T5);
  t.T6 = int(std::hypot(double(t.H0[0] - t.W1w[0]), double(t.H0[2] - t.W1w[2])) / 1805.0 * 1000.0);
  t.T7 = (22000 - 2000) * 1000 / 1500;  // DAT_005ddb30 - DAT_005ddb20 at DAT_005ddb3c
  // gate: centre of the facet points, +0x278 = -(normal_x, 0, normal_z) normalised (into the gate), G = centre -
  // gd * 1100 / 1024 (in front), P2 = G - gd * 2
  const Instance::Gate& gt = instances_[size_t(t.inst)].gates[size_t(t.gate)];
  const auto gn = norm1024(-gt.normal.x, -gt.normal.z);
  t.gd = {gn[0], 0, gn[1]};
  t.G = {int(gt.centre.x) - t.gd[0] * 1100 / 1024, int(gt.centre.y), int(gt.centre.z) - t.gd[2] * 1100 / 1024};
  t.P2 = {t.G[0] - 2 * t.gd[0], t.G[1], t.G[2] - 2 * t.gd[2]};
  const auto d2 = norm1024(t.P2[0] - t.W1[0], t.P2[2] - t.W1[2]);
  t.D2 = {d2[0], 0, d2[1]};
  t.T8 = turnMs(100, t.D1, t.D2);
  t.T9 = int(std::hypot(double(t.P2[0] - t.W1[0]), double(t.P2[2] - t.W1[2]))) * 1000 / 1805;
  t.T10 = (int(groundHeight(float(t.P2[0]), float(t.P2[2]))) + 22000 - t.P2[1]) * 1000 / 1500;
  t.T11 = turnMs(100, t.D2, t.gd);
  t.pos = {float(t.H0[0]), float(t.H0[1] + 10000), float(t.H0[2])};
  t.yaw = std::atan2(float(t.dir[0]), float(t.dir[2]));
  if (!transportModel_) {
    transportModel_ = model("object\\refinery\\transpor\\transp.ob");
    // FUN_00550470: FUN_00521890(0x1F, "object\\lights\\coneo.ob", (0, 0xDD, 0x37B), (0, 0, 0x400)), +0x150 = 0x1F
    transportCones_ = makeCones(0x1F, "object\\lights\\coneo.ob", {0, 221, 891}, {0, 0, 1024});
  }
  t.id = nextTransportId_++;
  transports_.push_back(t);
  return true;
}

bool World::startTransportNet(uint16_t id, int refinery, int citySel, uint32_t ageMs, bool own) {
  // FUN_004a76e0 / FUN_004a7660 -> FUN_00552960(refinery, city, start, owner kind, name, .., ident, 0)
  if (transportKnown(id) || citySel < 1 || citySel > 6) return false;
  if (!startTransport(refinery, cityNameBySel(citySel))) return false;
  Transport& t = transports_.back();
  t.id = id;
  t.net = true;
  t.own = own;
  t.t = float(ageMs);  // the phases follow the elapsed time
  return true;
}

int World::transportWayMs(uint16_t id) const {
  // FUN_00552530: 4000 + T11 + T10 + T9 + T8 + T7 + T6 + T5 + 2 * 2000 + 5000 + 6666
  for (const Transport& t : transports_)
    if (t.id == id) return 4000 + t.T11 + t.T10 + t.T9 + t.T8 + t.T7 + t.T6 + t.T5 + 2 * 2000 + 5000 + 6666;
  return 0;
}

void World::transportAttacked(uint16_t id) {
  // FUN_004a8d60: +0x2D0 = now, Radio_RefreshNews; the own ship: text 556 "Transportschiff bei (%c%i%i) wird
  // angegriffen" for 3000 ms (FUN_0043a880)
  bool known = false;
  for (Transport& t : transports_)
    if (t.id == id) {
      t.attackedMs = std::max<int64_t>(int64_t(clockMs_), 1);  // +0x2D0 = DAT_00640e74 (0 means never)
      known = true;
    }
  if (known) radio_.refreshNews();  // FUN_0041f9f0: the city news 990..993 (text 556 for 120 s)
  for (const Transport& t : transports_)
    if (t.id == id && t.own) {
      const std::string sq = mapSquare(t.pos.x, t.pos.z);
      char buf[256];
      std::snprintf(buf, sizeof buf, catalog_.text(556).c_str(), sq.size() > 0 ? sq[0] : ' ',
                    sq.size() > 1 ? sq[1] - '0' : 0, sq.size() > 2 ? sq[2] - '0' : 0);
      message_ = buf;
      nextMessageMs_ = 3000;
    }
}

bool World::transportDestroyedNet(uint16_t id, std::vector<std::pair<int, int>> cargo) {
  const int i = transportIndexOf(id);
  if (i < 0) return false;
  transports_[size_t(i)].goods = std::move(cargo);  // 0x78: the list into a contents copy (FUN_00510490)
  destroyTransport(size_t(i));
  return true;
}

void World::netTransportMines(size_t i) {
  // FUN_00533d40 for a ship from phase 4 and the lying mines (server mines with the terrain flag): prefilter
  // radius + 2000, box gap < 2000 (FUN_005494d0) -> 0x99 FUN_004adbe0 (once per mine; the server sets it off)
  Transport& t = transports_[i];
  const int tpre = (transportModel_ ? transportModel_->ob.radius : 0) + 2000;
  for (const auto& [mid, m] : serverMines_) {
    if (!m.fixed || std::find(t.minesReported.begin(), t.minesReported.end(), mid) != t.minesReported.end()) continue;
    const Vec3 e = t.pos - m.pos;
    if (fx::length3(int(e.x), int(e.y), int(e.z)) > tpre) continue;
    const int g = transportMineGap(t, m.pos);
    if (g < 0 || g >= 2000) continue;
    t.minesReported.push_back(mid);
    transportOut_.push_back({3, uint16_t(t.id), 0, mid});
  }
}

void World::updateGates() {
  // FUN_00534aa0 (every tick) for the gates in DAT_00643bc0: once the flick reached its last frame (FUN_004495e0,
  // 200 ms per frame): the player's docking gate DAT_00603bfc stays open (handled by the docking run); a closing gate
  // (+0x74 = 0) stops at frame 0 and leaves the list; an opening one turns at once: +0x74 = 0, from the last frame
  // back, sound FUN_00459590 at the gate centre (mean of its facet points)
  for (int ii = 0; ii < int(instances_.size()); ++ii) {
    Instance& in = instances_[size_t(ii)];
    for (int gi = 0; gi < int(in.gates.size()); ++gi) {
      Instance::Gate& g = in.gates[size_t(gi)];
      if (g.mode != 1 && g.mode != 3) continue;
      if (g.mode == 1 && dock_.inst == ii && dock_.gate == gi) continue;
      const int frames = g.facet >= 0 && size_t(g.facet) < in.model->facetFlick.size()
                             ? std::max<int>(1, int(in.model->facetFlick[size_t(g.facet)].frames.size()))
                             : 1;
      const double run = double(frames - 1) * 200.0;
      if (clockMs_ - g.start < run) continue;
      if (g.mode == 3) {
        g.mode = 0;
        continue;
      }
      g.mode = 3;
      g.start += run;
      if (mixer_) playAt(Sfx::Shluse, g.centre, 0.8f);
    }
  }
}

void World::updateTransports(float dt) {
  // FUN_005516d0 with the phase of FUN_005514f0 (elapsed time; DAT_0064eac8 = 10000 * 1000 / 1500 = 6666 ms,
  // DAT_0064eac4 = 2000 * 1000 / 1000 = 2000 ms, DAT_005ddb18 = 5000 ms, phase 12 DAT_005ddb44 = 4000 ms)
  constexpr int kDown = 6666, kSlide = 2000, kPause = 5000, kGate = 4000;
  for (size_t i = 0; i < transports_.size();) {
    Transport& t = transports_[i];
    t.t += dt * 1000.0f;
    int e = int(t.t);
    const int dur[12] = {kDown, kSlide, kPause, kSlide, t.T5, t.T6, t.T7, t.T8, t.T9, t.T10, t.T11, kGate};
    int ph = 0;
    for (int k = 0; k < 12; ++k) {
      if (e <= dur[k]) { ph = k + 1; break; }
      e -= dur[k];
    }
    t.phase = ph;
    auto V = [](const std::array<int, 3>& a) { return Vec3{float(a[0]), float(a[1]), float(a[2])}; };
    auto ground = [&](float x, float z) { return int(groundHeight(x, z)); };
    std::array<int, 3> fwd = t.dir;
    bool clear = false;  // vtable +0x38 (FUN_0051f090) lifts the ship over the ground
    switch (ph) {
      case 1:  // above H0, down from +10000 (DAT_005ddb0c)
        t.pos = V(t.H0);
        t.pos.y += float(int64_t(kDown - e) * 10000 / kDown);
        break;
      case 2:  // H0 -> L at DAT_005ddb08 = 1000 cm/s
        t.pos = V(t.L) - V(t.dir) * (float(kSlide - e) / 1024.0f);
        break;
      case 3:
        t.pos = V(t.L);
        break;
      case 4:  // L -> H0
        t.pos = V(t.L) - V(t.dir) * (float(e) / 1024.0f);
        break;
      case 5:  // turn dir -> D1 (+0x294), height to ground + 4500 (+0x298)
        t.pos = V(t.H0);
        t.pos.y = float(int(double(t.H0[1]) - t.climb5 * e));
        fwd = turnTowards(t.dir, t.D1, t.rate5, e);
        break;
      case 6: {  // H0 -> W1w at 1805 cm/s, FUN_0051e840 keeps it in the world
        const double k = t.T6 > 0 ? double(e) / t.T6 : 1.0;
        t.pos.x = float(t.H0[0] + int((t.W1w[0] - t.H0[0]) * k));
        t.pos.z = float(t.H0[2] + int((t.W1w[2] - t.H0[2]) * k));
        const float ww = terrain_->width * terrain_->cellSize, wd = terrain_->depth * terrain_->cellSize;
        if (t.pos.x < -ww / 2) t.pos.x += ww; else if (t.pos.x >= ww / 2) t.pos.x -= ww;
        if (t.pos.z < -wd / 2) t.pos.z += wd; else if (t.pos.z >= wd / 2) t.pos.z -= wd;
        // over the ground: 4500 (DAT_005ddb24) within 15000 cm of the refinery, falling to 2000 (DAT_005ddb20) at
        // 20000 (both axes beyond 20000: 2000); at least the obstacle height of every other city (FUN_005523b0)
        const Refinery& r = refineries_.refineries[size_t(t.refinery)];
        const int dx = int(t.pos.x) - r.x, dz = int(t.pos.z) - r.z;
        int h = 2000;
        if (std::abs(dx) <= 20000 && std::abs(dz) <= 20000) {
          const int d = fx::length3(dx, 0, dz);
          h = d <= 15000 ? 4500 : d >= 20000 ? 2000 : (2000 - 4500) * (d - 15000) / 5000 + 4500;
        }
        for (int sel = 1; sel < 7; ++sel) {
          int o = 0;
          if (cityObstacle(t, sel, o) && h < o) h = o;
        }
        t.pos.y = float(ground(t.pos.x, t.pos.z) + h);
        fwd = t.D1;
        clear = true;
        break;
      }
      case 7:  // climb at W1 by 20000 (DAT_005ddb30 - DAT_005ddb20)
        t.pos = V(t.W1);
        t.pos.y += float(unsigned((22000 - 2000) * e) / unsigned(std::max(t.T7, 1)));
        fwd = t.D1;
        clear = true;
        break;
      case 8:  // turn D1 -> D2 (100 units/s)
        t.pos = V(t.W1) + Vec3{0, 20000, 0};
        fwd = turnTowards(t.D1, t.D2, 100, e);
        break;
      case 9: {  // W1 -> P2 at ground + 22000
        const double k = t.T9 > 0 ? double(e) / t.T9 : 1.0;
        t.pos.x = float(t.W1[0] + int((t.P2[0] - t.W1[0]) * k));
        t.pos.z = float(t.W1[2] + int((t.P2[2] - t.W1[2]) * k));
        t.pos.y = float(ground(t.pos.x, t.pos.z) + 22000);
        fwd = t.D2;
        break;
      }
      case 10: {  // down to the gate height
        const int g = ground(float(t.P2[0]), float(t.P2[2]));
        t.pos = V(t.P2);
        t.pos.y = float((t.P2[1] - (22000 + g)) * e / std::max(t.T10, 1) + 22000 + g);
        fwd = t.D2;
        clear = true;
        break;
      }
      case 11:  // turn D2 -> into the gate
        t.pos = V(t.P2);
        fwd = turnTowards(t.D2, t.gd, 100, e);
        clear = true;
        break;
      case 12: {  // into the gate in 4000 ms; 1000 ms before the end the gate opens (FUN_005349b0)
        const double k = double(e) / kGate;
        t.pos = V(t.P2) + Vec3{float(int((t.G[0] - t.P2[0]) * k)), float(int((t.G[1] - t.P2[1]) * k)),
                               float(int((t.G[2] - t.P2[2]) * k))};
        fwd = t.gd;
        clear = true;
        if (!t.opened && e + 1000 > kGate) {
          Instance::Gate& g = instances_[size_t(t.inst)].gates[size_t(t.gate)];
          t.opened = true;
          g.mode = 1;
          if (mixer_) playAt(Sfx::Shluse, g.centre, 0.8f);  // FUN_005349f0 Gate_StartAnim
          g.start = clockMs_;
        }
        break;
      }
      default:
        break;
    }
    t.yaw = std::atan2(float(fwd[0]), float(fwd[2]));
    if (clear) {
      if (const int c = transportClearance(t)) t.pos.y += float(c);
    }
    if (ph == 0) {  // after phase 12: deleted (FUN_00552ac0 -> FUN_00552a50: the cargo copy is gone; the gate closes
      // by itself once open, FUN_00534aa0). VNet and the own ship (+0x304 == 1): 0x7A FUN_004ad2e0 and text 559
      if (t.net && t.own) {
        transportOut_.push_back({4, uint16_t(t.id), 0, 0});
        std::string m = catalog_.text(559);
        if (const auto p = m.find("%s"); p != std::string::npos) m.replace(p, 2, t.city);
        message_ = m;
      }
      transports_.erase(transports_.begin() + long(i));
    } else {
      if (t.net && netMines_ && ph >= 4 && !transportsAway_) netTransportMines(i);
      ++i;
    }
  }
}

void World::advanceTransports(int ms) {
  if (ms <= 0 || transports_.empty()) return;
  transportsAway_ = true;
  updateTransports(float(ms) / 1000.0f);
  transportsAway_ = false;
  if (player_) syncTransports();
}

bool World::cityObstacle(const Transport& t, int sel, int& out) const {
  // FUN_005523b0: cities 1..6 except the destination; within DAT_0064eac0 = (22000 - 2000) * 1805 / 1500 + 50000 of
  // the rectangle the ship must fly 2000 .. 30000 (DAT_005ddb34) high, 30000 within 50000 (DAT_005ddb38), the lower of
  // the x and z ramps
  if (sel == t.citySel) return false;
  int x = 0, z = 0, w = 0, d = 0;
  if (!cityRectBySel(sel, x, z, w, d)) return false;
  const int R = (22000 - 2000) * 1805 / 1500 + 50000, px = int(t.pos.x), pz = int(t.pos.z);
  if (px <= x - R || px >= x + w + R || pz <= z - R || pz >= z + d + R) return false;
  auto ramp = [&](int p, int lo, int len) {
    if (p < lo - 50000) return (p - lo + R) * (30000 - 2000) / (R - 50000) + 2000;
    if (p > lo + len + 50000) return 30000 - (p - len - lo - 50000) * (30000 - 2000) / (R - 50000);
    return 30000;
  };
  out = std::min(ramp(px, x, w), ramp(pz, z, d));
  return true;
}

void World::updateTowerFlights(float dt) {
  // FUN_0051a670: straight towards the platform (+0x20C) at +0x154 cm/s, arrived within 800 cm; FUN_0051a8b0:
  // FUN_005154a0 + message 301 239 ("Torpedoturm ist aktiviert"), else FUN_0051aa20 (device back into the sea)
  for (size_t i = 0; i < towerFlights_.size();) {
    TowerFlight& f = towerFlights_[i];
    Refinery& r = refineries_.refineries[size_t(f.refinery)];
    const RefineryPlace& p = r.places[size_t(f.place)];
    const Model* pm = refineryPlaceInst_.empty() ? nullptr
                                                 : instances_[size_t(refineryPlaceInst_[size_t(f.refinery)][size_t(f.place)])].model;
    // FUN_0051a670: place point (+0x28, ground) + platform object +0xC0 (top) - tower +0xC4 (bottom): the tower's
    // bottom on the platform top (+0xC0/+0xC4 = upper/lower y bound relative to the origin, FUN_0054a240/FUN_00540190);
    // our platform origin is ground - minY, so its top is ground + maxY - minY
    const float towerMinY = towerModel_ ? float(towerModel_->ob.minY) : 0.0f;
    const Vec3 target{float(p.x),
                      groundHeight(float(p.x), float(p.z)) + (pm ? float(pm->ob.maxY - pm->ob.minY) : 0.0f) - towerMinY,
                      float(p.z)};
    if (flightStep(f.pos, target, 500, 799)) { ++i; continue; }  // FUN_0051a670: 799 < distance -> flying
    const Vec3 d{float(f.dir[0]), float(f.dir[1]), float(f.dir[2])};  // +0x80 (FUN_0051aa20)
    if (netRefineries_) {  // 0x57 FUN_004acfa0: the server sets it (echo to all, FUN_004a70b0) or refuses (0x58)
      refineryNet_.push_back({1, f.refinery, f.place, 1, f.damage});
      towerAwait_.push_back({f.refinery, f.place});
      towerFlights_.erase(towerFlights_.begin() + long(i));
      continue;
    }
    if (towerArrived(r, f.place, f.damage)) {
      message_ = catalog_.text(301) + "\n" + catalog_.text(239);
      refreshRefinery(f.refinery);
      rememberRefinery(f.refinery);
    } else {
      message_ = catalog_.text(301);
      // FUN_0051aa20: 1 m back, +0x28 = (vtable +0x1B0(10000) * +0x210 / 150) * 10000
      dropDevice("WEAPON_TORPEDO_TOWER", f.pos, d, 100.0f, 0.0f, 200, (150 * f.damage / 150) * 10000);
    }
    towerFlights_.erase(towerFlights_.begin() + long(i));
  }
}

Vec3 World::launchPoint() const {
  const float cp = std::cos(sub_.pitch);
  return sub_.pos + Vec3{std::sin(sub_.yaw) * cp, std::sin(sub_.pitch), std::cos(sub_.yaw) * cp} * 500.0f;
}

Vec3 World::placePoint(int ri, int place) const {
  // FUN_005127f0: place object +0x28..+0x30 = (refinery + offset, terrain height there (vtable +0x6C), ..)
  const RefineryPlace& p = refineries_.refineries[size_t(ri)].places[size_t(place)];
  return {float(p.x), groundHeight(float(p.x), float(p.z)), float(p.z)};
}

bool World::wayBlocked(int ri, int place) const {
  return size_t(ri) < refineryMainInst_.size() &&
         segmentHitsBuilding(refineryMainInst_[size_t(ri)], launchPoint(), placePoint(ri, place));
}

void World::dropDevice(const std::string& keyword, const Vec3& at, const Vec3& dir, float back, float up, int speed,
                       int damage) {
  const CatalogItem* it = nullptr;
  for (const CatalogItem& c : catalog_.items)
    if (c.keyword == keyword) it = &c;
  if (!it) return;
  const float h = std::hypot(dir.x, dir.z), len = std::sqrt(h * h + dir.y * dir.y);
  // +0x84 < 0x3FC (not nearly vertical): -(dir.x, 0, dir.z) normalised, else (0, 0, 1)
  Vec3 b{0, 0, 1};
  if (len > 0 && dir.y / len < 1020.0f / 1024.0f && h > 0) b = Vec3{-dir.x / h, 0, -dir.z / h};
  const Vec3 p{at.x + b.x * back, at.y + up, at.z + b.z * back};
  const Model* m = model(it->model);
  Carcass c{it, m, p, std::atan2(b.x, b.z), nextCarcassKey_--};
  c.damage = damage;
  // FUN_00521e90 with the direction b and +0x154 = speed (box / unit 100, tower 200), no drift, +0x238 = 0
  dropSalvage(c, p, {int(std::lround(b.x * 1024)), 0, int(std::lround(b.z * 1024))}, speed);
}

bool World::cellVisible(const Vec3& p) const {
  if (!terrain_) return true;
  const int ccx = int(worldToCellX(cam_.pos.x)), ccz = int(worldToCellZ(cam_.pos.z));
  return std::abs(int(worldToCellX(p.x)) - ccx) <= viewRadius_ && std::abs(int(worldToCellZ(p.z)) - ccz) <= viewRadius_;
}

void World::dropSalvage(Carcass c, const Vec3& p, const std::array<int, 3>& d, int speed) {
  c.pos = p;
  c.falling = true;
  c.fdir = d;
  c.hs = speed;
  carcasses_.push_back(c);
  syncCarcasses();
}

// FUN_005221c0 (every 20 ms): speeds +0x154 / +0x234 -5 while > 0; forward FUN_004b07d0(+0x154 * 20 / 1000) along
// +0x80, drift (+0x228.. * (+0x234 * 20 / 1000)) >> 10; +0x238 -5 down to -500, y += +0x238 * 20 / 1000; an object
// with +0x10 hit (FUN_0054a240) -> removed; y + lowest model y (+0xC4) <= ground -> y = ground + 1 - lowest y and
// +0x23C = 1 (next tick: terrain object FUN_0054cc10)
void World::updateSalvage() {
  bool changed = false;
  for (Carcass& c : carcasses_) {
    if (!c.falling || collected_.count(c.key)) continue;
    if (c.hs > 0) c.hs -= 5;
    if (c.ds > 0) c.ds -= 5;
    const int f = c.hs * 20 / 1000, g = c.ds * 20 / 1000;
    c.pos.x += float((c.fdir[0] * f) >> 10) + float((c.ddir[0] * g) >> 10);
    c.pos.y += float((c.fdir[1] * f) >> 10) + float((c.ddir[1] * g) >> 10);
    c.pos.z += float((c.fdir[2] * f) >> 10) + float((c.ddir[2] * g) >> 10);
    if (c.vs > -500) c.vs -= 5;
    c.pos.y += float(c.vs * 20 / 1000);
    if (int hit = -1; insideObject(c.pos, c.model ? c.model->ob.radius : 0, -1, &hit) && hit >= 0 &&
                      instances_[size_t(hit)].building) {
      collected_.insert(c.key);  // return 0: unlinked and deleted (asm 0x533f73)
      changed = true;
      continue;
    }
    const float minY = c.model ? float(c.model->ob.minY) : 0.0f;
    const float gr = groundHeight(c.pos.x, c.pos.z);
    if (c.pos.y + minY <= gr) {
      c.pos.y = gr + 1 - minY;
      c.falling = false;
      changed = true;
    }
  }
  if (changed) syncCarcasses();
}

// FUN_004223b0: own city (+0x3C1) blue, expelled (+0x3CF bit, FUN_004bfcb0) or war (FUN_004c3760, none in the single
// player) red, otherwise green
uint16_t World::cityColour565(int sel) const {
  if (sel != 0) {
    if (homeSelId_ == sel) return 0x001F;
    if (player_ && sel >= 1 && sel <= 4 && ((player_->banned >> (sel - 1)) & 1)) return 0xF800;
    if (atWar(homeSelId_, sel)) return 0xF800;  // FUN_004c3760
  }
  return 0x07E0;
}

Vec3 World::outpostPartPoint(int oi, int k) const {
  const OutpostPart& p = outposts_[size_t(oi)].platforms[size_t(k)];
  const Model* m = const_cast<World*>(this)->model(p.model);
  return {float(p.x), groundHeight(float(p.x), float(p.z)) - (m ? float(m->ob.minY) : 0.0f), float(p.z)};
}

std::string World::mapSquare(float x, float z) const {  // FUN_0054f3a0: "%c%d%d", letters without 'I'
  const Terrain& t = *terrain_;
  const int S = 12, offX = t.width / 2, offZ = t.depth / 2;
  const int px = int(std::lround(x)), pz = int(std::lround(z));
  const int mxp = ((px >> S) + offX) * 45 >> 10, myp = (offZ - (pz >> S) - 1) * 45 >> 10;
  char letter = char('A' + (myp / 9) * 5 + mxp / 9);
  if (letter > 'H') ++letter;  // no 'I'
  char buf[16];
  std::snprintf(buf, sizeof buf, "%c%d%d", letter, myp % 9 + 1, mxp % 9 + 1);
  return buf;
}

void World::hitRefineryTowers(const Vec3& at, int damage, int hitInst, bool area, bool own) {
  // direct hit on the place object (FUN_00533500 -> +0x124 place, vtable +0x24: tower FUN_00516000, unit FUN_005147f0)
  // or the blast of a lying mine (FUN_00518390: refineries < 15000 cm, vtable +0x3C: tower FUN_00516300 full < 1500 /
  // a third < 2500 cm, unit FUN_00514d00 1000 / 2000 cm)
  for (int ri = 0; ri < int(refineries_.refineries.size()); ++ri) {
    Refinery& r = refineries_.refineries[size_t(ri)];
    if (area && std::hypot(at.x - r.x, at.z - r.z) >= 15000) continue;
    bool changed = false;
    const int levelBefore = r.activeLevel(wallS());
    for (int k = 0; k < int(r.places.size()); ++k) {
      const RefineryPlace& p = r.places[size_t(k)];
      if (p.level == 0) continue;
      const float dy = at.y - groundHeight(float(p.x), float(p.z));
      const float dist = std::sqrt((at.x - p.x) * (at.x - p.x) + dy * dy + (at.z - p.z) * (at.z - p.z));
      // towers (FUN_00516300): 1500 / 2500 cm; units (FUN_00514d00, vtable +0x34 / +0x38): 1000 / 2000 cm
      const float full = p.torpedo ? 1500.0f : 1000.0f, outer = p.torpedo ? 2500.0f : 2000.0f;
      int dmg = 0;
      if (hitInst >= 0 && size_t(ri) < refineryPlaceInst_.size() && size_t(k) < refineryPlaceInst_[size_t(ri)].size() &&
          refineryPlaceInst_[size_t(ri)][size_t(k)] == hitInst)
        dmg = damage;
      else if (area && dist < outer) dmg = dist < full ? damage : damage / 3;
      if (dmg <= 0) continue;
      if (netRefineries_) {  // 0x53 / 0x59 (FUN_004acea0 / FUN_004acff0): own hits to the server, its answer changes it
        if (own) refineryNet_.push_back({2, ri, k, p.level, std::min(dmg, 255)});
        continue;
      } else if (p.torpedo) {
        damageTower(r, k, dmg);
      } else {
        bool lost = false;
        damageBox(r, k, dmg, &lost);
        if (lost) {  // FUN_005148d0: text 557 with the name and the map square (FUN_0054f3a0) via FUN_0041c740
          const std::string sq = mapSquare(float(r.x), float(r.z));
          char buf[256];
          std::snprintf(buf, sizeof buf, catalog_.text(557).c_str(), r.name.c_str(), sq.size() > 0 ? sq[0] : ' ',
                        sq.size() > 1 ? sq[1] - '0' : 0, sq.size() > 2 ? sq[2] - '0' : 0);
          message_ = buf;
          if (player_) {  // FUN_005148d0: Player +0x3C8 += refinery account +0x84
            Player::RefineryState& rs = player_->refinery(ri);
            player_->credits += int(rs.account);
            rs.account = 0;
          }
        }
      }
      changed = true;
    }
    if (changed) {
      noteRefineryLevel(ri);  // FUN_005148d0 -> +0x164 / +0x168
      refreshRefinery(ri);
      if (player_) {
        rememberRefinery(ri);
        // FUN_005148d0 -> FUN_00517ed0: an own refinery falling below level 5 loses its orders (+0x140) and the
        // automatic production (+0x7C)
        if (r.state == 1 && levelBefore >= 5 && r.activeLevel(wallS()) < 5)
          for (Player::RefineryState& rs : player_->refineries)
            if (rs.index == ri) rs.eco.queue.clear();
      }
    }
  }
}

void World::sellRefineryToCity(int refinery, int homeCity) {
  if (refinery < 0 || refinery >= int(refineries_.refineries.size())) return;
  sellToCity(refineries_.refineries[size_t(refinery)], homeCity);
  refreshRefinery(refinery);
  if (player_) rememberRefinery(refinery);
}

void World::noteRefineryLevel(int ri) {  // tail of FUN_00516e90 / FUN_005148d0
  if (ri < 0 || ri >= int(refineries_.refineries.size())) return;
  if (refCheck_.size() < refineries_.refineries.size()) refCheck_.resize(refineries_.refineries.size());
  const Refinery& r = refineries_.refineries[size_t(ri)];
  RefLevelCheck& c = refCheck_[size_t(ri)];
  const long long now = wallS();
  c.on = r.activeLevel(now) != r.level();
  if (c.on) c.s = now;
}

void World::updateSellQuestion() {
  if (sellQuestion_ >= 0 && clockMs_ >= sellQuestionEndMs_) sellQuestion_ = -1;  // expired: callback(4) does nothing
  if (refCheck_.size() < refineries_.refineries.size()) refCheck_.resize(refineries_.refineries.size());
  const long long now = wallS();
  const bool second = now != refCheckS_;
  refCheckS_ = now;
  for (int ri = 0; ri < int(refineries_.refineries.size()); ++ri) {
    const Refinery& r = refineries_.refineries[size_t(ri)];
    RefLevelCheck& c = refCheck_[size_t(ri)];
    // 0x518f57: +0x164 set and FUN_0045adf0 != +0x168 (once per second)
    if (second && c.on && now != c.s) {
      const int cur = r.activeLevel(now), old = r.activeLevel(c.s);  // FUN_00516ce0(1) / FUN_00516de0(+0x168)
      // old < 4, built > 3, FUN_00517bb0, not in the refinery screen (DAT_005dbd40 & 2; the world stands there);
      // FUN_004aeb50 (server notice) has no offline effect
      if (cur != old && old < 4 && r.level() > 3 && canSellToCity(r, homeSelId_, now)) c.ask = true;
      if (cur == r.level()) c.on = false; else c.s = now;
    }
    // 0x51903f: +0x16C and the economy table (FUN_004aeb00: offline always present)
    if (c.ask) {
      c.ask = false;
      if (!canSellToCity(r, homeSelId_, now)) continue;
      char a[192], b[96];
      std::snprintf(a, sizeof a, catalog_.text(346).c_str(), r.name.c_str(), cityNameBySel(homeSelId_).c_str());
      std::snprintf(b, sizeof b, catalog_.text(286).c_str(), long(cityPrice(r, catalog_)));
      // "%s / %s" (0x5da5a4) with 30 "Ja" / 31 "Nein"
      sellQuestionText_ = std::string(a) + "\n" + b + "\n" + catalog_.text(30) + " / " + catalog_.text(31);
      message_ = sellQuestionText_;
      nextMessageMs_ = 10000;
      sellQuestion_ = ri;
      sellQuestionEndMs_ = clockMs_ + 10000;
    }
  }
}

int World::answerSellQuestion(bool yes) {
  const int ri = sellQuestion_;
  sellQuestion_ = -1;
  if (!yes || ri < 0) return -1;  // N / Esc: callback(2) / callback(4) do nothing
  const Refinery& r = refineries_.refineries[size_t(ri)];
  if (!canSellToCity(r, homeSelId_, wallS())) return -1;  // FUN_00512710: FUN_00517bb0 again
  // FUN_00512710 after FUN_00517ce0: "Raffineriename: %s" (272) / "wurden an %s verkauft" (374, home +0x120), 10 s
  char a[160], b[160];
  std::snprintf(a, sizeof a, catalog_.text(272).c_str(), r.name.c_str());
  std::snprintf(b, sizeof b, catalog_.text(374).c_str(), cityNameBySel(homeSelId_).c_str());
  message_ = std::string(a) + "\n" + b;
  nextMessageMs_ = 10000;
  return ri;
}

void World::repairTower(int refinery, int tower) {
  if (refinery < 0 || refinery >= int(refineries_.refineries.size())) return;
  Refinery& r = refineries_.refineries[size_t(refinery)];
  for (int k = 0; k < int(r.places.size()); ++k)
    if (r.places[size_t(k)].torpedo && tower-- == 0) {
      if (netRefineries_) refineryNet_.push_back({3, refinery, k, 1, 0});  // 0x66 FUN_004ad120, echo sets it
      else r.places[size_t(k)].damage = 0;                                  // FUN_005162a0
      break;
    }
  if (player_) rememberRefinery(refinery);
}

void World::repairUnit(int refinery, int level) {
  if (refinery < 0 || refinery >= int(refineries_.refineries.size())) return;
  Refinery& r = refineries_.refineries[size_t(refinery)];
  for (int k = 0; k < int(r.places.size()); ++k)
    if (!r.places[size_t(k)].torpedo && r.places[size_t(k)].level == level) {
      if (netRefineries_) refineryNet_.push_back({3, refinery, k, level, 0});  // 0x64 FUN_004ad0f0, echo sets it
      else r.places[size_t(k)].damage = 0;                                      // FUN_00514ca0
      break;
    }
  if (player_) rememberRefinery(refinery);
}

int World::selectedOutpostPlatform(int* outpost) const {
  // FUN_005381c0 (-> beam +0x64): the outpost platform (FUN_0051cf90 / FUN_0051cb20 over the 12 outposts) whose
  // object contains the beam point (vtable +0x1C)
  Vec3 bp;
  if (!beam_ || !beamPoint(bp)) return -1;
  for (int i = 0; i < int(outposts_.size()) && i < int(outpostPlatformInst_.size()); ++i) {
    const Outpost& o = outposts_[size_t(i)];
    for (int k = 0; k < int(o.platforms.size()) && k < int(outpostPlatformInst_[size_t(i)].size()); ++k)
      if (insideInstance(outpostPlatformInst_[size_t(i)][size_t(k)], bp)) {
        if (outpost) *outpost = i;
        return k;
      }
  }
  return -1;
}

void World::refreshOutpost(int i) {
  if (i < 0 || i >= int(outposts_.size()) || size_t(i) >= outpostPlatformInst_.size()) return;
  const Outpost& o = outposts_[size_t(i)];
  for (size_t k = 0; k < o.platforms.size() && k < outpostPlatformInst_[size_t(i)].size(); ++k) {
    Instance& in = instances_[size_t(outpostPlatformInst_[size_t(i)][k])];
    if (const Model* m = model(o.platforms[k].box ? o.platforms[k].modelBox : o.platforms[k].model)) {
      in.model = m;
      in.pos.y = groundHeight(in.pos.x, in.pos.z) - float(m->ob.minY);
    }
  }
}

std::string World::useControlBox(int city) {
  auto two = [&](int a, int b) { return catalog_.text(a) + "\n" + catalog_.text(b); };
  int ri = -1;
  if (selectedPlatform(&ri) >= 0) {  // a refinery platform is selected (DAT_00643b38): wrong unit
    int oi = -1;
    const int op = selectedOutpostPlatform(&oi);
    const RefineryPlace& rp = refineries_.refineries[size_t(ri)].places[size_t(selectedPlatform(&ri))];
    if (op < 0 || std::hypot(sub_.pos.x - rp.x, sub_.pos.z - rp.z) <
                      std::hypot(sub_.pos.x - outposts_[size_t(oi)].platforms[size_t(op)].x,
                                 sub_.pos.z - outposts_[size_t(oi)].platforms[size_t(op)].z))
      return two(336, 337);  // "Dies ist die falsche Kontrolleinheit für diese Struktur"
  }
  int oi = -1;
  const int place = selectedOutpostPlatform(&oi);
  if (place < 0) return two(236, 217);
  Outpost& o = outposts_[size_t(oi)];
  const int rc = placeControlBox(o, place, city, std::abs(sub_.speed) < 1);
  if (rc == 237) return two(237, 219);
  if (rc == 140) return two(140, 238);
  if (rc != 0) return two(236, 217);
  // FUN_00511f30: the way from 5 m ahead (FUN_005122d0) to the part point must not cross the outpost building
  // (building object vtable +0x18) -> 599/600
  if (size_t(oi) < outpostBuildingInst_.size() &&
      segmentHitsInstance(outpostBuildingInst_[size_t(oi)], launchPoint(), outpostPartPoint(oi, place)))
    return two(599, 600);
  if (netRefineries_) {  // FUN_005121f0: ask the server (0x42); the device fires with its echo (FUN_004a5c00)
    o.platforms[size_t(place)].box = 0;
    if (outpostPending_.outpost >= 0) return "";  // +0xBC: already waiting
    outpostPending_ = {oi, place, city};
    outpostNet_.push_back({0, oi, place, city, weaponDamage() / 10000, launchPoint(), launchHeading()});
    return "";
  }
  return launchControlBox(oi, place, city);
}

std::string World::launchControlBox(int oi, int place, int city) {
  Outpost& o = outposts_[size_t(oi)];
  const int dmg = weaponDamage() / 10000;
  cargo::remove(*player_, weapons::weaponBay(*player_, player_->activeWeapon));
  o.platforms[size_t(place)].box = 0;  // not yet: the box flies there first
  BoxFlight bf;
  bf.pos = launchPoint();  // FUN_005120e0: from FUN_005122d0 (5 m ahead)
  bf.dir = launchHeading();
  bf.damage = dmg;         // +0x210 = device +0x28 / 10000
  bf.outpost = oi;
  bf.place = place;
  bf.city = city;
  if (!boxModel_) boxModel_ = model("object\\remote\\contbox\\box.ob");
  boxFlights_.push_back(bf);
  return "";
}

void World::updateBoxFlights(float dt) {
  for (size_t i = 0; i < boxFlights_.size();) {
    BoxFlight& f = boxFlights_[i];
    Outpost& o = outposts_[size_t(f.outpost)];
    const Vec3 target = outpostPartPoint(f.outpost, f.place);  // FUN_0051d6f0: part +0x24..+0x2C
    if (flightStep(f.pos, target, 500, 299)) { ++i; continue; }  // FUN_0051d6f0: still flying while 299 < distance
    const Vec3 d{float(f.dir[0]), float(f.dir[1]), float(f.dir[2])};  // +0x80 (FUN_0051da00)
    const int oi = f.outpost, place = f.place, city = f.city, fdamage = f.damage;
    const Vec3 fpos = f.pos;
    const bool copy = f.copy;
    boxFlights_.erase(boxFlights_.begin() + long(i));
    if (copy) continue;  // another player's box: his client reports it
    if (netRefineries_) {  // FUN_0051d8c0 online: 0x44, the server sets it (0x44 to all) or it is lost (0x45)
      outpostNet_.push_back({1, oi, place, city, fdamage, fpos, {}});
      continue;
    }
    if (o.platforms[size_t(place)].box != 0) {
      // FUN_0051da00: platform taken meanwhile -> a new CITY_n_CONTROL_BOX (+0x214) with the damage +0x210 * 10000
      // drops 1 m back against the horizontal flight direction (FUN_00521e90, no message)
      dropDevice("CITY_" + std::to_string(city) + "_CONTROL_BOX", fpos, d, 100.0f, 0.0f, 100, fdamage * 10000);
      continue;
    }
    o.platforms[size_t(place)].box = city;  // FUN_0051bc50
    const std::string msg = controlBoxPlaced(oi);
    if (!msg.empty()) { message_ = msg; nextMessageMs_ = 5000; }  // FUN_0051d8c0: FUN_0043a880(1, 5000, ..)
  }
}

std::string World::controlBoxPlaced(int oi) {
  Outpost& o = outposts_[size_t(oi)];
  refreshOutpost(oi);
  if (player_) {  // savegame
    Player::OutpostState st{oi, {}};
    for (const OutpostPart& p : o.platforms) st.boxes.push_back(p.box);
    auto& v = player_->outposts;
    auto it = std::find_if(v.begin(), v.end(), [&](const Player::OutpostState& x) { return x.index == oi; });
    if (it != v.end()) *it = st; else v.push_back(st);
  }
  // FUN_0051d8c0: owner recomputed (FUN_0051cbb0); with an owner "%s %s" (city, text 281 "außen") +
  // kind (FUN_0051cca0: 47 / 282 / 283) "ist aktiviert" (239)
  if (const int own = sarac::outpostOwner(o)) {
    const int kindText = o.kind == Outpost::SupplyShop ? 47 : o.kind == Outpost::Repair ? 282 : 283;
    return cityNameBySel(own) + " " + catalog_.text(281) + " " + catalog_.text(kindText) + " " +
           catalog_.text(239);
  }
  return "";
}

Vec3 World::outpostDockPoint(int i, int k) const {
  return instances_[size_t(outpostBuildingInst_[size_t(i)])].docks[size_t(k)];  // FUN_0051b130 (+0x44)
}

void World::undockOutpost(int i) {
  // FUN_004c0ad0 -> FUN_0051b210(.., 0) like the cities: in front of the gate the SARAC docked at
  if (i < 0 || i >= int(outposts_.size()) || size_t(i) >= outpostBuildingInst_.size()) return;
  const int inst = outpostBuildingInst_[size_t(i)];
  const int gate = dock_.inst == inst && dock_.gate >= 0 ? dock_.gate : 0;
  dock_ = DockRun{};
  leaveGate(inst, gate);
  outpostWarned_ = i;  // no message right after leaving
}

void World::setNavPoint(float x, float z, int heightM) {
  navX_ = x;
  navZ_ = z;
  navHeightM_ = std::clamp(heightM, 1, 999);
  navSet_ = true;  // FUN_004c5830: +0x308 = +0x30C = 1, phase 1, quick stop off
  autopilot_ = true;
  sub_.apPhase = 1;
  // AUTOPILO.DLG: target y = ground height at the point + height (DAT_00643154), FUN_004c5830(x, y, z)
  apEnv_.target[0] = int(x);
  apEnv_.target[1] = int(groundHeight(x, z)) + navHeightM_ * 100;
  apEnv_.target[2] = int(z);
  // FUN_004799a0 after AUTOPILO.DLG: autopilot on during silent running -> FUN_004bdca0 + FUN_004c3ec0(0)
  if (silentBlocks()) autopilotOff(0);
}

bool World::addCamera(const std::string& name) {
  if (!player_ || name.empty()) return false;
  for (const Player::Camera& c : player_->cameras)
    if (c.name == name) return false;  // FUN_004d60b0: existing name -> refresh only (text 389 in the network path)
  // FUN_004b3c70 from the PHOTO handler: position = SARAC +0x74 + (0, 500, 0) in world space (FUN_00407380 /
  // FUN_00407460), rows = the SARAC's forward +0x80, up +0x8C, side +0x98 (with its roll)
  Player::Camera c;
  c.name = name;
  c.x = sub_.pos.x;
  c.y = sub_.pos.y + 500.0f;
  c.z = sub_.pos.z;
  c.yaw = sub_.yaw;
  c.pitch = sub_.pitch;
  for (int k = 0; k < 3; ++k) { c.f[k] = sub_.fwdRow()[k]; c.u[k] = sub_.upRow()[k]; c.s[k] = sub_.sideRow()[k]; }
  player_->cameras.push_back(c);
  if (netRefineries_) cameraNet_.push_back({true, c});
  return true;
}

void World::deleteCamera(int index) {
  if (!player_ || index < 0 || index >= int(player_->cameras.size())) return;
  if (netRefineries_) cameraNet_.push_back({false, player_->cameras[size_t(index)]});
  player_->cameras.erase(player_->cameras.begin() + index);
  if (photoCam_ == index) { photoCam_ = -1; if (view_ == View::Photo) view_ = View::Cockpit; }
}

void World::viewCamera(int index) {
  if (!player_ || index < 0 || index >= int(player_->cameras.size())) return;
  photoCam_ = index;
  view_ = View::Photo;
  resetPhotoView();  // FUN_004d8840: both copies from the stored camera
  updateCamera();
}

void World::resetPhotoView() {
  photoLastMs_ = 0;
  if (!player_ || photoCam_ < 0 || photoCam_ >= int(player_->cameras.size())) return;
  const Player::Camera& c = player_->cameras[size_t(photoCam_)];
  for (int k = 0; k < 3; ++k) { photoF_[k] = c.f[k]; photoU_[k] = c.u[k]; photoS_[k] = c.s[k]; }
}

// FUN_004b4410 (left) / FUN_004b44b0 (right): forward -/+= side * t >> 10, side = n(up x forward), forward = n(side x
// up); FUN_004b4550 (up) / FUN_004b45f0 (down): forward +/-= up * t >> 10, up = n(forward x side), forward = n(side x up)
// (FUN_00553370: dest = n(a x b)); t = DAT_00640e74 - DAT_00642a68 (0 for the first event), then DAT_00642a68 = now
void World::photoKey(PhotoKey k) {
  const int t = photoLastMs_ != 0 ? int(clockMs_ - photoLastMs_) : 0;
  const int* by = (k == PhotoLeft || k == PhotoRight) ? photoS_ : photoU_;
  const int sg = (k == PhotoRight || k == PhotoUp) ? 1 : -1;
  for (int i = 0; i < 3; ++i) photoF_[i] += sg * ((by[i] * t) >> 10);
  if (k == PhotoLeft || k == PhotoRight) fx::cross1024(photoU_, photoF_, photoS_);
  else fx::cross1024(photoF_, photoS_, photoU_);
  fx::cross1024(photoS_, photoU_, photoF_);
  photoLastMs_ = clockMs_ != 0 ? clockMs_ : 1;
  updateCamera();
}

int World::teleportPadEntered() {
  int pad = -1;
  if (!destroyed() && !combat_)  // FUN_004c00e0: not in the combat modes
    for (size_t i = 0; i < teleportPads_.size(); ++i) {
      const Vec3 d = teleportPads_[i] - sub_.pos;
      if (d.x * d.x + d.y * d.y + d.z * d.z < 1000.0f * 1000.0f) { pad = int(i); break; }
    }
  if (pad < 0) { onPad_ = false; return -1; }
  if (onPad_) return -1;
  onPad_ = true;
  if (towing_) {  // +0x394: "Teleporternutzung nicht möglich" / "beim Abschleppen"
    message_ = catalog_.text(113) + "\n" + catalog_.text(114);
    nextMessageMs_ = 3000;
    return -1;
  }
  sub_.resetMotion();  // FUN_004bc9f0
  return pad;
}

void World::teleportTo(float x, float z, int heightM) {
  particlesReset_ = true;  // FUN_004c2e70: DAT_00643c84 = 1 (with particles)
  if (autopilot_) autopilotOff(0);
  // FUN_004c2e70(pos, 1): the target height comes from the chosen point; a target closer than 50000 cm to a city
  // rectangle (DAT_00639700: corner, width, depth) is moved to the nearest side + 50000 (x/z only, y kept)
  const float y = groundHeight(x, z) + float(heightM) * 100.0f;
  for (const City& ci : cities_) {
    const float cx = cellToWorldX(float(ci.cellX)), cz = cellToWorldZ(float(ci.cellZ));
    const float w = float(ci.cellDX) * terrain_->cellSize, d = float(ci.cellDZ) * terrain_->cellSize;
    if (!(cx - 50000 < x && x < cx + w + 50000 && cz - 50000 < z && z < cz + d + 50000)) continue;
    const float dist[4] = {std::fabs(x - cx), std::fabs(x - w - cx), std::fabs(z - cz), std::fabs(z - d - cz)};
    int k = 0;
    for (int i = 1; i < 4; ++i)
      if (dist[i] < dist[k]) k = i;
    if (k == 0) x = cx - 50000;
    else if (k == 1) x = cx + w + 50000;
    else if (k == 2) z = cz - 50000;
    else z = cz + d + 50000;
    break;
  }
  sub_.pos = {x, y, z};
  sub_.resetMotion();
  attackedCities_ = 0;  // FUN_004c2e70 -> FUN_00521e70: the outpost gun flags are cleared
  onPad_ = false;
  message_ = catalog_.text(214);  // "Teleportiere": FUN_0043a880(1, 5000, text 214) - 5 s
  nextMessageMs_ = 5000;
  teleportArrived_ = true;  // +0x3E4: cross-fade and TELEPORT in the frame function (platform)
  if (ffOption_) { ffStopAll(); ffCmd(0x20, 1); }  // FUN_004c4720 + effect 0x20 (stopped at the end of the fade)
  // FUN_004c2e70 also ends the autopilot without message (FUN_004c3ec0(0)) and clears the outpost-gun flags
  // +0x17C..+0x18C (FUN_00521e70; recomputed every tick by FUN_004c39f0, here evaluated per tick anyway)
  updateCamera();
}

void World::toggleAutopilot() {  // FUN_004c3f90(1)
  if (autopilot_) { autopilotOff(1); return; }
  if (!navSet_) { message_ = catalog_.text(277); return; }  // "Navigationspunkt nicht bestimmt"
  if (silentBlocks()) return;  // FUN_004bdca0
  autopilot_ = true;
  sub_.apPhase = 1;
  message_ = catalog_.text(278);  // "Autopilot eingeschaltet"
}

// Player vtable +0x70 FUN_004bac10 (0x4b9247): without smoke (+0x1F8 <= 0) a running effect 4 stops (bit 4 of
// +0x44B). FUN_004bbd50(contact) (0x4b924d, option and device): v = |speed * 36 / 1000| (max 100): 1 below 60 (off at
// 0 or above 60), 2 above 89 (off at 61..89); 0x10 while the tick had contact (not in the dormant mode); hull
// health h = 100 - damage % (FUN_004bfa90): 4 at 25..49, 8 below 25; depth +0x214: 4 at 4000..4500 m, 8 from 4500 m.
void World::ffTick(bool contact, int speed) {
  if (smokeMs_ <= 0 && ffOption_ && (ffFlags_ & 4)) { ffCmd(4, 2); ffFlags_ &= ~4; }
  if (!ffOption_ || !ffDevice_) return;
  int v = std::abs(speed * 0x24 / 1000);
  if (v > 100) v = 100;
  auto start = [&](int b) { ffCmd(uint32_t(b), 1); ffFlags_ |= b; };
  auto stop = [&](int b) { ffCmd(uint32_t(b), 2); ffFlags_ &= ~b; };
  if (!(ffFlags_ & 1) && v < 0x3c) start(1);
  if ((ffFlags_ & 1) && (v == 0 || v > 0x3c)) stop(1);
  if (!(ffFlags_ & 2) && v > 0x59) start(2);
  if ((ffFlags_ & 2) && v < 0x5a && v > 0x3c) stop(2);
  const bool dormant = dormantMs_ >= 0 && dormantState_ != 0;  // DAT_00643be4
  if (!(ffFlags_ & 0x10) && contact && !dormant) start(0x10);
  if ((ffFlags_ & 0x10) && !contact) stop(0x10);
  const int h = lifePercent();  // FUN_004bfa90
  if (!(ffFlags_ & 4) && h > 0x18 && h < 0x32) start(4);
  if ((ffFlags_ & 4) && (h < 0x19 || h > 0x32)) stop(4);
  if (!(ffFlags_ & 8) && h < 0x19) start(8);
  if ((ffFlags_ & 8) && h > 0x18) stop(8);
  const int d = depth();
  if (!(ffFlags_ & 4) && d > 399999 && d < 0x6ddd1) start(4);
  if ((ffFlags_ & 4) && d < 400000) stop(4);
  if (!(ffFlags_ & 8) && d > 449999) start(8);
  if ((ffFlags_ & 8) && d < 450000 && d > 399999) stop(8);
}

void World::dockRefinery() {
  sub_.resetMotion();  // FUN_004bc9f0
  // (the DOCKING sound FUN_00459590(EDX 0xB) of 0x4b780e is cut by the screen change at once; the platform plays
  // DOCKON on entering the refinery as before)
  if (ffOption_) { ffStopAll(); ffCmd(0x40, 1); }
}

// FUN_004624a9 (POV part, per player tick; here per frame - the POV only acts on a change): a new POV angle (not in
// the remote camera view 0xC, no dialog FUN_00430ef0(0x620070)) saves the view at the first press (DAT_00635180)
// and switches with FUN_00458b40: 0 -> 8 up, 90 -> 7 starboard, 180 -> 6 aft, 270 -> 5 port, -1 -> the saved view.
// The axes go to the player tick (Submarine::joyTick); the throttle target only on a change (FUN_00462749).
void World::joystickFrame(const joy::Raw& raw, const joy::Calib& c, const JoyOptions& o, bool dialogOpen) {
  sub_.joy.stick = sub_.joy.rudder = false;
  if (raw.ok) joyRaw_ = raw;  // rudder and throttle read the last polled values (DAT_0063a328 / a2e4)
  const joy::Derived d = joy::derive(c);
  if (o.stick && raw.ok) {  // DAT_00635198 (FUN_0048d7c0 in Movers_Tick FUN_00533d40)
    if (raw.pov != joyPovPrev_ && view_ != View::Photo && !dialogOpen) {
      if (raw.pov >= 0 && joyPovPrev_ == -1) joyPovSaved_ = view_;
      static const View kPov[9] = {View::Cockpit, View::Cockpit, View::Cockpit, View::Cockpit, View::Cockpit,
                                   View::Port, View::Aft, View::Starboard, View::Up};
      const int v = joy::povView(raw.pov);
      if (v < 0) setView(joyPovSaved_);
      else if (v > 0) setView(kPov[v]);
      joyPovPrev_ = raw.pov;
    }
    sub_.joy.stick = true;
    sub_.joy.x = joy::stickAxis(raw.x, c.xC, d.dead, d.sxNeg, d.sxPos);
    sub_.joy.y = joy::stickAxis(raw.y, c.yC, d.dead, d.syNeg, d.syPos);  // the X deadzone a340 (asm 0x4625c8)
  }
  if (o.rudder) {
    sub_.joy.rudder = true;
    sub_.joy.r = joy::rudderAxis(joyRaw_.r, c, d);
  }
  int t = 0;
  if (o.throttle && joy::throttleTarget(joyRaw_.z, c, d, joyThrottleLast_, t)) sub_.joy.throttle = t;
}

void World::autopilotOff(int reason) {  // FUN_004c3ec0
  if (autopilot_) {  // FUN_0043a880(1, 5000, ..) asm 0x4c3f05
    if (reason == 1) message_ = catalog_.text(167);
    else if (reason == 2) message_ = catalog_.text(397);
    if (reason == 1 || reason == 2) nextMessageMs_ = 5000;
  }
  autopilot_ = false;
  sub_.apPhase = 0;
  for (SubAction a : {SubAction::YawLeft, SubAction::YawRight, SubAction::Sink, SubAction::Climb, SubAction::ThrottleUp})
    sub_.setAction(a, false);
}

void World::updateAutopilot() {
  // FUN_004c0fb0 runs in Submarine::tick; when it reached the target (phase 6 at the height, or lifted by the ground)
  // it called FUN_004c3f20(2): text 397 "Autopilot-Navigationspunkt erreicht" for 5000 ms (FUN_004c3ec0 ->
  // FUN_0043a880(1, 5000, ..)), +0x30C / +0x310 = 0 and the point is cleared (+0x308 = 0)
  if (sub_.apEnded == 2 && autopilot_) {
    message_ = catalog_.text(397);
    nextMessageMs_ = 5000;
    autopilot_ = false;
    navSet_ = false;
    sub_.apEnded = 0;
  }
  if (!autopilot_) sub_.apPhase = 0;
}

void World::apObstacleList(std::vector<ApObstacle>& out) const {
  // FUN_0054b580 walks the cells under the three 15000-cm rays: the solid FACETED_OBJECTs (vtable +0x24 != 0) of the
  // cell lists - city / outpost / refinery objects, BigObject ground objects, debris (OBJECT_PIECE type 0,
  // SUBMARINE_PIECE 0x270F in the list DAT_00643bcc) - but not the movers of DAT_006439b8 with type >= 10000
  // (FUN_00533290: MAAT 0x271E, TRANSPORT_SHIP 0x2724, ANIMAL_OBJECT 0x2719). Objects that no ray can reach (plan
  // distance > 15000 + both radii) are left out here; the ray test itself is Submarine::apObstacles
  const Vec3 c = sub_.pos;
  const float reach = 15000.0f + float(sub_.radius());
  auto add = [&](const Instance& in, const int box[6], int radius) {
    const float dx = in.pos.x - c.x, dz = in.pos.z - c.z;
    if (std::sqrt(dx * dx + dz * dz) > reach + float(radius)) return;
    ApObstacle o{};
    o.pos[0] = int(std::lround(in.pos.x));
    o.pos[1] = int(std::lround(in.pos.y));
    o.pos[2] = int(std::lround(in.pos.z));
    const Vec3 sd = in.full ? in.ax : Vec3{in.m00, 0, in.m20};
    const Vec3 up = in.full ? in.ay : Vec3{0, 1, 0};
    const Vec3 fw = in.full ? in.az : Vec3{in.m02, 0, in.m22};
    const Vec3* rows[3] = {&sd, &up, &fw};
    int* dst[3] = {o.side, o.up, o.fwd};
    for (int r = 0; r < 3; ++r) {
      dst[r][0] = int(std::lround(rows[r]->x * 1024));
      dst[r][1] = int(std::lround(rows[r]->y * 1024));
      dst[r][2] = int(std::lround(rows[r]->z * 1024));
    }
    for (int k = 0; k < 6; ++k) o.box[k] = box[k];
    out.push_back(o);
  };
  auto modelBox = [](const ObModel& b, int bx[6]) {
    bx[0] = b.maxX; bx[1] = b.minX; bx[2] = b.maxY; bx[3] = b.minY; bx[4] = b.maxZ; bx[5] = b.minZ;
  };
  int box[6];
  for (const Instance& in : instances_) {
    if (!in.model) continue;
    modelBox(in.model->ob, box);
    add(in, box, in.model->ob.radius);
  }
  if (terrain_) {
    std::vector<Spawn> sp;
    spawnsNear(sp, 15000 / terrain_->cellSize + 2, true, &c);
    for (const Spawn& s : sp) {
      if (!s.item || s.item->placeKind != "BigObject" || !s.model) continue;
      modelBox(s.model->ob, box);
      add(spawnInstance(s), box, s.model->ob.radius);
    }
  }
  for (const Debris& d : debris_) {
    if (d.pts.empty()) continue;
    int b[6] = {INT32_MIN, INT32_MAX, INT32_MIN, INT32_MAX, INT32_MIN, INT32_MAX};
    int r = 0;
    for (const auto& q : d.pts) {
      b[0] = std::max(b[0], q[0]); b[1] = std::min(b[1], q[0]);
      b[2] = std::max(b[2], q[1]); b[3] = std::min(b[3], q[1]);
      b[4] = std::max(b[4], q[2]); b[5] = std::min(b[5], q[2]);
      r = std::max(r, fx::length3(q[0], q[1], q[2]));
    }
    Instance in{nullptr, {float(d.pos[0]), float(d.pos[1]), float(d.pos[2])}, 1, 0, 0, 1};
    in.full = true;
    in.ax = Vec3{float(d.side[0]), float(d.side[1]), float(d.side[2])} * (1.0f / 1024);
    in.ay = Vec3{float(d.up[0]), float(d.up[1]), float(d.up[2])} * (1.0f / 1024);
    in.az = Vec3{float(d.dir[0]), float(d.dir[1]), float(d.dir[2])} * (1.0f / 1024);
    add(in, b, r);
  }
}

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
    for (int k = 0; hitInst >= 0 && k < int(o.platforms.size()) && k < int(outpostPlatformInst_[size_t(oi)].size()); ++k)
      if (outpostPlatformInst_[size_t(oi)][size_t(k)] == hitInst) hitPlatform = k;
    for (int gi = 0; hitInst >= 0 && gi < int(o.guns.size()) && gi < int(outpostGunInst_[size_t(oi)].size()); ++gi) {
      const OutpostPart& g = o.guns[size_t(gi)];
      if (outpostGunInst_[size_t(oi)][size_t(gi)] == hitInst && o.platforms[size_t(g.platform)].box)
        attackedCities_ |= 1u << o.platforms[size_t(g.platform)].box;  // FUN_0051cfd0 -> FUN_0051c210
    }
    if (hitPlatform < 0 && !area) continue;
    if (netRefineries_) {  // FUN_0051bce0 / FUN_0051bd60 online: own direct hits go to the server (0x46), blasts are
      if (hitPlatform >= 0 && o.platforms[size_t(hitPlatform)].box) {  // the server's (0xA2)
        attackedCities_ |= 1u << o.platforms[size_t(hitPlatform)].box;
        outpostNet_.push_back({2, oi, hitPlatform, o.platforms[size_t(hitPlatform)].box, std::min(damage, 255), {}, {}});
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
      } else if (const float d = dist(k); area && d < 2500) {
        dmg = d < 1500 ? damage : damage / 3;
      }
      if (dmg > 0 && damageControlBox(o, k, dmg)) changed = true;
    }
    if (changed) {
      refreshOutpost(oi);
      remember(oi);
      if (ownerBefore != 0 && sarac::outpostOwner(o) == 0) {  // FUN_0051cbf0: "%s %s" + kind + 255 "ist deaktiviert"
        const int kindText = o.kind == Outpost::SupplyShop ? 47 : o.kind == Outpost::Repair ? 282 : 283;
        message_ = cityNameBySel(ownerBefore) + " " + catalog_.text(281) + " " +
                   catalog_.text(kindText) + " " + catalog_.text(255);
        nextMessageMs_ = 5000;  // FUN_0043a880(1, 5000, ..) asm 0x51cc61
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
  const float tick = 0.02f;
  for (size_t i = 0; i < lasers_.size();) {  // lasers: 5000 cm/s, 50000 cm, 10 damage on the SARAC
    Laser& l = lasers_[i];
    const float step = 5000.0f * tick;
    l.pos = l.pos + l.dir * step;
    l.travelled += step;
    const Vec3 d = sub_.pos - l.pos;
    bool end = l.travelled >= 50000.0f || l.pos.y <= groundHeight(l.pos.x, l.pos.z);
    if (!end && sub_.insideBox(l.pos)) {  // collision with the SARAC box (FUN_0054a240 / vtable +0x1C)
      end = true;
      // a laser at a proxy does no damage here (A272: the target's own client fires its own lasers at it)
      if (!l.visual && ship_ && !destroyed()) damageShip(10, sub_.hitFace(l.pos, l.dir, int(subRadius())));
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
  const auto proxyFlag = [](const RemoteSubs::View& v, int city) {
    return city == 5 || (city >= 1 && city <= 4 && (v.guns & (1u << (city - 1))) != 0);
  };
  bool anyProxy = false;
  for (const RemoteSubs::View& v : remote_) anyProxy |= v.fresh;
  if (attackedCities_ == 0 && !anyProxy) return;  // nobody to shoot at (only movers with the city flag are targets)
  for (size_t oi = 0; oi < outposts_.size(); ++oi) {
    Outpost& o = outposts_[oi];
    const float dp = std::hypot(sub_.pos.x - o.building.x, sub_.pos.z - o.building.z);
    if (!o.gunsActive && dp < 90001) o.gunsActive = true;      // FUN_0051ca00 (FUN_0054d600 distance)
    else if (o.gunsActive && dp > 90000) o.gunsActive = false;
    if (!o.gunsActive) continue;
    for (size_t gi = 0; gi < o.guns.size(); ++gi) {
      OutpostPart& g = o.guns[gi];
      int city = o.platforms[size_t(g.platform)].box;
      if (city == 0) city = 5;
      // FUN_0051bfc0 (once at the set-up, FUN_0051c9b0): gun object position +0x74.. (ground - smallest y, FUN_0054c8c0)
      // with y + 0x21C
      Vec3 muzzle{float(g.x), groundHeight(float(g.x), float(g.z)) + 0x21c, float(g.z)};
      if (oi < outpostGunInst_.size() && gi < outpostGunInst_[oi].size())
        muzzle = instances_[size_t(outpostGunInst_[oi][gi])].pos + Vec3{0, float(0x21c), 0};
      // one shot at a target: distance <= 50000, lead = velocity * dist / 5000 (+0x160..), no shot when gun and target
      // lie on opposite sides of the building in x and z
      const auto shoot = [&](const Vec3& tpos, const Vec3& vel, bool visual) {
        const Vec3 dv = tpos - muzzle;
        const float dist = std::sqrt(dv.x * dv.x + dv.y * dv.y + dv.z * dv.z);
        if (dist > 50000) return false;
        const Vec3 aim = tpos + vel * (dist / 5000.0f);
        if ((muzzle.x - o.building.x) * (aim.x - o.building.x) < 0 && (muzzle.z - o.building.z) * (aim.z - o.building.z) < 0)
          return false;
        const Vec3 dir = aim - muzzle;
        const float l = std::sqrt(dir.x * dir.x + dir.y * dir.y + dir.z * dir.z);
        if (l <= 0) return false;
        if (!laserModel_) laserModel_ = model("object\\weapon\\laser\\laser.ob");
        Laser ls{muzzle, dir * (1.0f / l), 0};
        ls.visual = visual;
        lasers_.push_back(ls);
        return true;
      };
      if (clockMs_ - g.lastShotMs >= 2000 && (attackedCities_ & (1u << city)) && shoot(sub_.pos, sub_.velocity(), false))
        g.lastShotMs = clockMs_;
      if (clockMs_ - g.remoteShotMs < 2000) continue;
      // the next proxy with the flag after the last one (by station), else the first one (+0x44)
      const RemoteSubs::View* next = nullptr;
      const RemoteSubs::View* first = nullptr;
      for (const RemoteSubs::View& v : remote_) {
        if (!v.fresh || !proxyFlag(v, city)) continue;
        if (!first || v.station < first->station) first = &v;
        if (v.station > g.remoteLast && (!next || v.station < next->station)) next = &v;
      }
      if (!next) next = first;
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
  in.docked = towedBy_ != 0;  // Player +0x1BC (towed): no base load, no engine energy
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
  destroyedType_ = oxygen ? 0xB : lastDamageType_;  // FUN_004b66a0 (asm 0x4b681d): suffocation with type 0xB
  if (ffOption_) { ffStopAll(); ffCmd(0x80, 1); }  // FUN_004be760: FUN_004c4720 + effect 0x80
  capsuleTimer_ = 0;
  wreckPos_ = sub_.pos;  // FUN_004be760 copies position + matrix into the wreck; FUN_004bb330 the capsule
  particlesReset_ = true;  // FUN_004be760 -> FUN_00458b40 (view of the capsule)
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
  message_ = catalog_.text(201) + (oxygen ? " " + catalog_.text(202) : "") + " - " + catalog_.text(175) + " " +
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
  auto rnd = [this](int a, int b) {
    pieceSeed_ = pieceSeed_ * 0x343FDu + 0x269EC3u;
    return int((pieceSeed_ >> 16) & 0x7FFF) % (b - a + 1) + a;
  };
  const int a = rnd(0, 0x3FF);
  c.ddir = {fx::sin1024(a), 0, fx::cos1024(a)};
  c.ds = rnd(lo, hi);
  c.vs = vs;
  c.unseen = !visible;
  dropSalvage(c, {p.x, p.y - 100, p.z}, d, speed);
}

void World::updateOrbit(float dt) {
  if (view_ != View::External) return;  // the handlers act only in view mode 3 (DAT_00634450 == 3)
  const int ms = int(dt * 1000.0f);
  auto wrap = [](int& v) { if (v >= 0x400) v -= 0x400; else if (v < -0x400) v += 0x400; };
  if (orbitHeld_[0]) orbitYaw_ -= ms >> 2;  // 1: clockwise (FUN_0045fb70)
  if (orbitHeld_[1]) orbitYaw_ += ms >> 2;  // 2: counter-clockwise (FUN_0045fba0)
  if (orbitHeld_[2]) orbitDist_ -= ms << 2; // 3: zoom in (FUN_0045fbd0)
  if (orbitHeld_[3]) orbitDist_ += ms << 2; // 4: zoom out (FUN_0045fc00)
  if (orbitHeld_[4]) orbitPitch_ += ms >> 2;  // 5: from above (FUN_0045fc30)
  if (orbitHeld_[5]) orbitPitch_ -= ms >> 2;  // 6: from below (FUN_0045fc60)
  wrap(orbitYaw_);
  wrap(orbitPitch_);
  // FUN_00456d00 (asm 0x457027): minimum distance (r * 14) / 10 with r = object +0x18 (largest point distance of the
  // model, Ob_ReadVertices); FUN_0045fc00 / FUN_00458d90: at most 20000
  const int r = int(subRadius());
  orbitDist_ = std::clamp(orbitDist_, r * 14 / 10, 20000);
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

void World::updateBubbles() {  // FUN_00535b20 (per frame, FUN_00533070)
  if (!gfx_.visualEffects || !terrain_) { bubbles_.clear(); return; }  // FUN_00532ef0
  static const char* const kFile[3] = {"object\\bubbles\\bubl_b.ob", "object\\bubbles\\bubl.ob",
                                       "object\\bubbles\\bubl_e.ob"};  // FUN_00535e60 kinds 0 / 1 / 2
  for (int k = 0; k < 3; ++k)
    if (!bubbleModel_[k]) bubbleModel_[k] = model(kFile[k]);
  auto rand15 = [&]() { particleRng_ = particleRng_ * 0x343FD + 0x269EC3; return int((particleRng_ >> 16) & 0x7FFF); };
  auto range = [&](int a, int b) { if (a > b) std::swap(a, b); return rand15() % (b - a + 1) + a; };  // FUN_0047b1f0
  const uint32_t now = uint32_t(clockMs_);
  // FUN_004495e0 on the first facet: the flick (8 x 120 ms from the first draw, +0x70) has shown its last frame;
  // never drawn (+0x70 = 0) -> not finished
  auto finished = [&](const Bubble& b) {
    const Model* m = b.in.model;
    if (!m || m->facetFlick.empty() || m->facetFlick[0].frames.empty() || b.in.flickFirst.empty()) return false;
    const Model::Flick& fl = m->facetFlick[0];
    const uint32_t first = b.in.flickFirst[0];
    if (first == 0) return false;
    const int nf = int(fl.frames.size());
    if (fl.ms < 0) return nf <= int((now - first) / uint32_t(-fl.ms)) + 1;
    if (fl.ms == 0) return nf <= b.in.flickFrame[0] + 1;
    return nf <= int(now / uint32_t(fl.ms)) + 1;
  };
  auto make = [&](int kind, Vec3 p) {
    Bubble b;
    b.kind = kind;
    b.in = Instance{bubbleModel_[kind], p, 1, 0, 0, 1};  // FUN_00466fa0(name, x, y, z, 0, 0, 0x400)
    return b;
  };
  // FUN_00459590(ECX = bubble, EDX = 2 BUBBLE) at the object; FUN_00459b40 stops it when the object goes
  auto sound = [&](Bubble& b) {
    if (!mixer_) return;
    const float q[3] = {b.in.pos.x, b.in.pos.y, b.in.pos.z};
    b.voice = mixer_->play3d(Sfx::Bubble, q, 0.8f);
  };
  auto drop = [&](size_t i) {
    if (mixer_ && bubbles_[i].voice) mixer_->stop(bubbles_[i].voice);
    bubbles_.erase(bubbles_.begin() + long(i));
  };
  // The list DAT_00643bd8 is walked with the next pointer read first: a successor (removed, appended at the end with
  // FUN_00425630) is reached in the same pass unless the old one was the last
  for (size_t i = 0; i < bubbles_.size();) {
    Bubble& b = bubbles_[i];
    const bool last = i + 1 == bubbles_.size();
    const Vec3 d = b.in.pos - cam_.pos;
    const float dist = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);  // FUN_00575e72
    if (dist > 5000) { drop(i); continue; }
    int next = -1;
    if (b.kind == 2) {
      if (finished(b)) { drop(i); continue; }
    } else if (b.kind == 1) {
      // +0x24 < 500 or rand(0, 3000) < frame time -> the end animation
      if (b.projDist < 500 || range(0, 3000) < int(frameMs_)) next = 2;
    } else if (finished(b)) {
      next = 1;
    }
    if (next < 0) { ++i; continue; }
    const Vec3 at = b.in.pos;  // the successor keeps the position (no ground placement, vtable +0x60 only)
    // **assumption** (A166): +0x24 of the new object is uninitialised heap memory in the original (operator new); it
    // is read in this pass when the successor is reached before its first draw. We take the predecessor's last drawn
    // distance: same position, same camera, so it is what the first draw would store.
    const float inherited = b.projDist;
    drop(i);
    bubbles_.push_back(make(next, at));
    bubbles_.back().projDist = inherited;
    if (bubbleStarts_.size() < 256) {
      const Vec3 dd = at - cam_.pos;
      bubbleStarts_.push_back({inherited, bubbles_.back().projDist, std::sqrt(dd.x * dd.x + dd.y * dd.y + dd.z * dd.z)});
    }
    sound(bubbles_.back());
    if (last) break;
  }
  const Terrain& t = *terrain_;
  // no limit in the original: it retries until 4 stand or a try lands on ground texture 10; ours stops after 10000
  // tries of one frame (own safety net against a hang, never reached in practice)
  for (int tries = 0; bubbles_.size() < 4 && tries < 10000; ++tries) {
    const int dist = range(3000, 6000), ang = range(0, 0x3FF);
    const float a = float(ang) * 6.2831853f / 1024.0f;
    Vec3 p{cam_.pos.x + float(int(std::sin(a) * 1024.0f) * dist >> 10), 0,
           cam_.pos.z + float(int(std::cos(a) * 1024.0f) * dist >> 10)};  // FUN_0047b0e0 / FUN_0047b060
    // the map index is masked (+0x30 / +0x34) - the map wraps
    const int cx = ((int(worldToCellX(p.x)) % t.width) + t.width) % t.width;
    const int cz = ((int(worldToCellZ(p.z)) % t.depth) + t.depth) % t.depth;
    if ((t.a[size_t(cz * t.width + cx)] >> 12) == 0xA) return;  // ground texture 10: no bubbles (and none this frame)
    const float ground = groundHeight(p.x, p.z);
    p.y = ground + 200;
    if (insideObject(p)) continue;  // FUN_0054b3c0 at ground + 200
    // vtable +0x28 = FUN_004b04e0 (terrain +0x6C): y = ground - lowest part y
    p.y = ground - (bubbleModel_[0] ? float(bubbleModel_[0]->ob.minY) : 0.0f);
    bubbles_.push_back(make(0, p));
    sound(bubbles_.back());
  }
}

void World::drawParticles(uint16_t* fb) {
  particlesDrawn_ = 0;
  if (!gfx_.visualEffects) { particles_.clear(); return; }  // FUN_00532ef0 frees them when switched off
  // FUN_00531580: only when the player is deeper than 10000 (+0x214; remote camera: sea level - camera y + 30000)
  const int d = view_ == View::Photo ? int(seaLevel() - cam_.pos.y) + 30000 : depth();
  if (d <= 10000) return;
  constexpr int kSize = 0x1000;  // DAT_00643bf8
  auto rand15 = [&]() { particleRng_ = particleRng_ * 0x343FD + 0x269EC3; return int((particleRng_ >> 16) & 0x7FFF); };
  auto range = [&](int a, int b) { if (a > b) std::swap(a, b); return rand15() % (b - a + 1) + a; };  // FUN_0047b1f0
  const int cx = int(cam_.pos.x), cy = int(cam_.pos.y), cz = int(cam_.pos.z);
  // re-scattered only on DAT_00643c84 (view FUN_00458b40, teleport FUN_004c2e70 / FUN_004db770, return to the sea
  // FUN_005321a0 -> FUN_00532e50, debug jumps FUN_00460a20 / FUN_00460a40); otherwise far particles wrap back by
  // 2 * 0x1000 per axis and frame (FUN_00536050)
  if (particles_.empty()) { particles_.resize(20000 / 9); particlesReset_ = true; }
  if (particlesReset_) {  // FUN_00536490 + FUN_00535ff0
    for (Particle& q : particles_) {
      q.p[0] = range(-kSize, kSize) + cx;
      q.p[1] = range(-kSize, kSize) + cy;
      q.p[2] = range(-kSize, kSize) + cz;
      for (int k = 0; k < 8; ++k) {
        const int a = range(-12, 12), b = range(-12, 12);
        q.ox[k] = a > 0 ? a + 8 : a - 8;
        q.oy[k] = b > 0 ? b + 8 : b - 8;
      }
    }
    particlesReset_ = false;
  }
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
  for (Particle& q : particles_) {  // FUN_00536050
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
    ++particlesDrawn_;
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
      else if (t > 0) t -= 20;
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
    message_ = catalog_.text(199);
    nextMessageMs_ = 3000;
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
  message_ = catalog_.text(198);
  nextMessageMs_ = 3000;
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

// ---- cheat words and debug keys (docs/gameplay/17_input.md) ----

void World::cheat(int id) {  // FUN_00473800 (ECX = word id)
  if (!player_) return;
  const bool dbg = player_->debug;  // DAT_006036f8 +0x530
  switch (id) {
    case CheatWords::kWitchOn: case CheatWords::kWitchOff: break;  // DAT_005b3114 = 1 / 0: nothing reads it
    case CheatWords::kDebug:
      // case 0xB: switches outside the AOL mode (DAT_00639768), offline (DAT_005c6010 = 0) or for an admin
      player_->debug = !player_->debug;
      break;
    case CheatWords::kDormantNow:  // case 0xE: dormant run (DAT_00643be4 > 0) -> state 3, +0x464.. = the position now
      if (dbg && dormantMs_ >= 0 && dormantState_ > 0) dormantMs_ = 10000;
      break;
    case CheatWords::kInvulnerable:  // case 0x10: DAT_00639764
      if (dbg) invulnerable_ = !invulnerable_;
      break;
    case CheatWords::kRefineryFast:  // case 0x12 -> FUN_005143b0
      if (dbg) toggleFastLevelDelays();
      break;
    case CheatWords::kFillCargo:  // case 0x14
      // FUN_004108b0(0x28): the registered goods class with id 0x28 (vtable +0xDC: +0x34 == id); for every place i
      // of the cargo (FUN_00417cd0) where it fits in its state (FUN_0040e8d0(i, item, -1, 0)) a new one (vtable +0xC4
      // (-1)) is put there (FUN_0040e930(i, new, 0, 0))
      if (dbg)
        if (const CatalogItem* it = catalog_.find(0x28)) {
          cargo::sync(*player_);
          for (int i = 0; i < int(player_->cargo.size()); ++i)
            if (cargo::fits(*player_, i, cargo::shapeOf(*it, 0))) cargo::place(*player_, *it, i, 0);
        }
      break;
    case CheatWords::kNetLost:  // case 0x15: DAT_0064efdc |= 0x10, DAT_0064f130 = 90, FUN_00474200 (network screen)
    case CheatWords::kNetRefinery:  // case 0x17: FUN_004ad220 network message for the own refinery
      break;
    case CheatWords::kDestroy:  // case 0x16: Player +0x190 = 1
      if (dbg) cheatDestroyed_ = true;
      break;
    case CheatWords::kCredits:  // case 0x1A: Player +0x3C8 = 50000000
      if (dbg) player_->credits = 50000000;
      break;
    default:
      // cases 3..9: Player vtable +0x48 (FUN_004bf7b0)(0, type 0, 100, face 0..6) - no sound, no flash
      if (dbg && id >= CheatWords::kHitFirst && id <= CheatWords::kHitLast) damageShip(100, id - CheatWords::kHitFirst, 0);
      break;  // 10, 0xC, 0xD, 0xF, 0x11, 0x13, 0x18, 0x19: registered without a case
  }
}

void World::debugJump(const Vec3& p, bool halt) {
  // the debug jumps: position, then the redraw flags (DAT_00643c8c +0x2008, DAT_00643c84 particles, FUN_004710c0)
  // and FUN_00521e70 (outpost gun flags +0x17C..+0x18C, recomputed per tick here)
  sub_.pos = p;
  if (halt) sub_.halt();  // FUN_004bc9f0
  particlesReset_ = true;
  updateCamera();
}

void World::debugNextStartPlace() {  // FUN_00460a20
  if (!debugFlag() || !terrain_) return;
  static const int kWorld[] = {3, 0, 1, 2, 4, 5};  // DAT_00639700 slot -> our city index
  const int slot = debugStartPlace_;
  if (++debugStartPlace_ == 6) debugStartPlace_ = 0;
  if (kWorld[slot] >= int(cities_.size())) return;
  const City& ci = cities_[size_t(kWorld[slot])];
  // FUN_004c07f0: corner (x, z), y = ground + 0x200; while an object is there (FUN_0054b3c0) a random point on a
  // random side: side = rand(0..3), t = rand(0..10): 0 (x + w t / 10, z), 1 (x + w t / 10, z + d), 2 (x, z + d t /
  // 10), 3 (x + w, z + d t / 10)
  const float x0 = cellToWorldX(float(ci.cellX)), z0 = cellToWorldZ(float(ci.cellZ));
  const float w = float(ci.cellDX) * terrain_->cellSize, d = float(ci.cellDZ) * terrain_->cellSize;
  auto rnd = [this](int hi) {  // FUN_0047b1f0(0, hi) = rand() % (hi + 1)
    debugRng_ = debugRng_ * 0x343fdu + 0x269ec3u;
    return int((debugRng_ >> 16) & 0x7fffu) % (hi + 1);
  };
  Vec3 p{x0, 0, z0};
  p.y = groundHeight(p.x, p.z) + 0x200;
  for (int tries = 0; tries < 1000 && insideObject(p); ++tries) {  // (the original tries without limit)
    const int side = rnd(3), t = rnd(10);
    if (side == 0) p = {x0 + float(int(w) * t / 10), 0, z0};
    else if (side == 1) p = {x0 + float(int(w) * t / 10), 0, z0 + d};
    else if (side == 2) p = {x0, 0, z0 + float(int(d) * t / 10)};
    else p = {x0 + w, 0, z0 + float(int(d) * t / 10)};
    p.y = groundHeight(p.x, p.z) + 0x200;
  }
  debugJump(p, true);
}

void World::debugNextOutpost() {  // FUN_00460a40
  if (!debugFlag() || outposts_.empty()) return;
  // DAT_00643964: 12 places, empty ones skipped; position +0x10 / +0x14, y = ground (terrain vtable +0x6C) + 1000
  if (debugOutpost_ >= int(outposts_.size())) debugOutpost_ = 0;
  const Outpost& o = outposts_[size_t(debugOutpost_)];
  if (++debugOutpost_ >= int(outposts_.size())) debugOutpost_ = 0;
  debugJump({float(o.x), groundHeight(float(o.x), float(o.z)) + 1000, float(o.z)}, false);
}

void World::debugNextRefinery() {  // FUN_00460a60 -> FUN_004c40a0(DAT_00643954)
  const auto& rs = refineries_.refineries;
  if (!debugFlag() || rs.empty()) return;
  if (debugRefinery_ >= int(rs.size())) debugRefinery_ = 0;
  const Refinery& r = rs[size_t(debugRefinery_)];
  if (++debugRefinery_ >= int(rs.size())) debugRefinery_ = 0;
  // x - 10000, y = ground + 0x200, forward row (0x400, 0, 0) and FUN_004bc090 (pitch / roll 0, yaw from the row)
  const float x = float(r.x) - 10000, z = float(r.z);
  sub_.setAngles(float(M_PI / 2), 0, 0);
  debugJump({x, groundHeight(x, z) + 0x200, z}, false);
}

void World::debugStop() {  // FUN_00460a80: +0x238, +0x1A8, +0x19C, +0x23C, +0x154, +0x15C..+0x168 = 0
  if (debugFlag()) sub_.halt();
}

uint16_t World::debugBoxColour(unsigned n) {
  const int r = int((n & 3) << 6) + 0x1F, g = int(8 * (n & 0x18)) + 0x1F, bl = ((n & 4) ? 0xC0 : 0) + 0x1F;
  return uint16_t((r >> 3) << 11 | (g >> 2) << 5 | (bl >> 3));  // Rgb_To565 (ecx = r, edx = g, push b)
}

void World::debugObjectBoxes(const Instance& in, float nearestZ) {
  // FUN_004af300 -> FUN_004b2160 with DAT_0064ea7c after the object (FUN_004aef90): without a box list (+0xD0 = 0)
  // the model box (+0xA8) in the raw colour 0x000E, else every list box (tag 0x88) in debugBoxColour(n); FUN_004b2220:
  // 8 corners projected, the 12 edges whose two corners are both in front
  if (!in.model || debugSkipBoxes_) return;
  const ObModel& ob = in.model->ob;
  auto box = [&](int x0, int x1, int y0, int y1, int z0, int z1, uint16_t col) {
    Vec3 c[8];
    for (int k = 0; k < 8; ++k)
      c[k] = rast_.toCamera(in.toWorld({float(k & 1 ? x1 : x0), float(k & 2 ? y1 : y0), float(k & 4 ? z1 : z0)}));
    static const int kEdge[12][2] = {{0, 1}, {2, 3}, {4, 5}, {6, 7}, {0, 2}, {1, 3}, {4, 6}, {5, 7},
                                     {0, 4}, {1, 5}, {2, 6}, {3, 7}};
    for (const auto& e : kEdge) debugLines_.push_back({c[e[0]], c[e[1]], col, std::max(cam_.nearZ, nearestZ)});
  };
  if (ob.boxes.empty()) {
    box(ob.minX, ob.maxX, ob.minY, ob.maxY, ob.minZ, ob.maxZ, 0x000E);
    return;
  }
  unsigned n = 1;
  for (const ObBox& b : ob.boxes) box(b.minX, b.maxX, b.minY, b.maxY, b.minZ, b.maxZ, debugBoxColour(n++));
}

void World::debugGroundOutline(const RVertex& a, const RVertex& b, const RVertex& c) {
  // FUN_00539060 / FUN_005390d0 (ground facets of Terrain.cpp FUN_0053bbe0) with DAT_0064ea7c: after the fill, every
  // edge point i -> i + 1 whose two points are projected (+0x1C) in DAT_005dc5b0 = 0x000C (FUN_00465960)
  debugLines_.push_back({a.p, b.p, 0x000C, 0});
  debugLines_.push_back({b.p, c.p, 0x000C, 0});
  debugLines_.push_back({c.p, a.p, 0x000C, 0});
}

void World::flushDebugLines() {
  for (const DebugLine& l : debugLines_) rast_.depthLine(l.a, l.b, l.col, l.occZ);
  debugLines_.clear();
}

void World::applyRefinery(int ri, int state, int city, const std::string& ownerName, const std::vector<NetPlace>& places,
                          long account, bool autoTransport) {
  if (ri < 0 || ri >= int(refineries_.refineries.size())) return;
  Refinery& r = refineries_.refineries[size_t(ri)];
  const int before = r.state;
  // FUN_004a62d0: FUN_00517430(0) free / FUN_005173b0 own / FUN_005172e0 other player / FUN_00517490 city
  r.state = state;
  r.ownerCity = city;
  r.ownerName = state == 2 ? ownerName : std::string();
  const long long now = wallS();
  for (size_t k = 0; k < r.places.size() && k < places.size(); ++k) {  // FUN_00516f10 per unit
    RefineryPlace& p = r.places[k];
    p.level = places[k].level;
    p.damage = places[k].damage;
    p.placedS = p.level ? now - places[k].ageS : 0;
  }
  noteRefineryLevel(ri);
  refreshRefinery(ri);
  for (size_t i = 0; i < towerAwait_.size(); ++i)  // FUN_004a70b0: own tower set -> FUN_0043a880(1, 3000, 301, 239)
    if (towerAwait_[i].first == ri && towerAwait_[i].second < int(r.places.size()) &&
        r.places[size_t(towerAwait_[i].second)].level > 0) {
      message_ = catalog_.text(301) + "\n" + catalog_.text(239);
      nextMessageMs_ = 3000;
      towerAwait_.erase(towerAwait_.begin() + long(i));
      break;
    }
  if (!player_) return;
  if (state == 1 && before != 1) {  // FUN_0051a110: 10 s message 233 / 234
    message_ = catalog_.text(233) + "\n" + catalog_.text(234);
    nextMessageMs_ = 10000;
  } else if (before == 1 && state != 1 && state != 3) {  // FUN_005148d0: text 557 (a sale to the city: no loss)
    const std::string sq = mapSquare(float(r.x), float(r.z));
    char buf[256];
    std::snprintf(buf, sizeof buf, catalog_.text(557).c_str(), r.name.c_str(), sq.size() > 0 ? sq[0] : ' ',
                  sq.size() > 1 ? sq[1] - '0' : 0, sq.size() > 2 ? sq[2] - '0' : 0);
    message_ = buf;
  }
  if (state == 1 || before == 1) rememberRefinery(ri);
  if (state == 1) {
    player_->refinery(ri).account = account;  // the server's account (0x48 / 0x5E)
    player_->refinery(ri).autoTransport = autoTransport;  // +0x5C (0x7D)
  } else if (before == 1) {  // FUN_005148d0: the lost refinery's account goes to the credits (server: A253)
    Player::RefineryState& rs = player_->refinery(ri);
    player_->credits += int(rs.account);
    rs.account = 0;
  }
}

void World::refineryBoxRefused(int ri, int place, int level) {
  if (ri < 0 || ri >= int(refineries_.refineries.size()) || place < 0 ||
      place >= int(refineries_.refineries[size_t(ri)].places.size()))
    return;
  // the unit is lost for the server; on the client it falls into the sea at its place (FUN_00519e70)
  for (size_t i = 0; i < unitFlights_.size(); ++i)
    if (unitFlights_[i].refinery == ri && unitFlights_[i].place == place) {
      unitFlights_.erase(unitFlights_.begin() + long(i));
      break;
    }
  const Vec3 at = placePoint(ri, place);
  if (refineries_.refineries[size_t(ri)].places[size_t(place)].torpedo) {  // 0x56 / 0x58: the tower device (A254)
    std::erase_if(towerFlights_, [&](const TowerFlight& f) { return f.refinery == ri && f.place == place; });
    std::erase_if(towerAwait_, [&](const std::pair<int, int>& a) { return a.first == ri && a.second == place; });
    dropDevice("WEAPON_TORPEDO_TOWER", {at.x, at.y + 300.0f, at.z}, {0, 0, 1}, 100.0f, 0.0f, 200, 0);
    return;
  }
  dropDevice("REFINERY_BOX_" + std::to_string(level), {at.x, at.y + 300.0f, at.z}, {0, 0, 1}, 300.0f, 100.0f, 100, 0);
}

void World::refineryAttacked(int r) {
  if (r < 0 || r >= int(refineries_.refineries.size())) return;
  if (refineryAttackedMs_.size() < refineries_.refineries.size()) refineryAttackedMs_.resize(refineries_.refineries.size(), 0);
  refineryAttackedMs_[size_t(r)] = std::max<int64_t>(int64_t(clockMs_), 1);  // +0x160 = now (0 means never)
  radio_.refreshNews();  // Radio_RefreshNews FUN_0041f9f0
}

}  // namespace sarac


namespace sarac {

bool World::animalTargetPos(uint16_t station, int out[3]) const {
  if (station == 0) {
    out[0] = int(sub_.pos.x); out[1] = int(sub_.pos.y); out[2] = int(sub_.pos.z);
    return true;
  }
  for (const RemoteSubs::View& v : remote_)
    if (v.station == station && !v.capsule) {
      out[0] = int(v.pos.x); out[1] = int(v.pos.y); out[2] = int(v.pos.z);
      return true;
    }
  return false;
}

void World::applyAnimalAttack(int kind, int animal, uint16_t station, int startAgeMs) {
  if (animal < 0 || animal >= int(animals_.animals().size())) return;
  Animal& an = animals_.animals()[size_t(animal)];
  if (an.dead || !animals_.types()[size_t(an.type)].attack) return;
  const uint32_t t = uint32_t(clockMs_);
  const bool own = station == ownStation_;
  int q[3];
  switch (kind) {
    case 1:  // FUN_004a4090: own -> vtable +0x48(now, 0, 0); a known foreign SARAC -> +0x48(now, proxy, 0)
      if (own) {
        startAttack(animal, t, 0);
        // A283: the start of the chase for the server's referee (the animal went on along its path while
        // the answer was under way)
        if (an.state == 1)
          animalNet_.push_back({10, animal, 0, 0, {float(an.pos[0]), float(an.pos[1]), float(an.pos[2])},
                                {float(an.dir[0]), float(an.dir[1]), float(an.dir[2])}, {}, false});
      }
      else if (animalTargetPos(station, q)) startAttack(animal, t, 0, station);
      break;
    case 2:  // FUN_004a4140: own -> vtable +0x50(0, 1): state 0, +0x9E = 1
      if (own) {
        an.state = 0;
        an.noAttack = true;
      }
      break;
    case 3:  // FUN_004a4210: a foreign station, the animal attacking -> +0x4C(now, 0)
      if (!own && an.state == 1 && an.target == station) endAttack(an, t);
      // A283: the server ended an attack on the own SARAC (its referee found the collision) - no own 0x14
      if (own && an.state == 1 && an.target == 0) {
        animalEndQuiet_ = true;
        endAttack(an, t);
        animalEndQuiet_ = false;
      }
      break;
    case 4:  // FUN_004a8a20: a foreign station -> +0x48(start, proxy, now)
      if (!own && animalTargetPos(station, q))
        startAttack(animal, t, t - uint32_t(std::clamp(startAgeMs, 0, 150000)), station);
      break;
    default:
      break;
  }
}

void World::applyAnimalKilled(int animal, bool shredded, int ageMs) {
  (void)ageMs;
  if (animal < 0 || animal >= int(animals_.animals().size())) return;
  Animal& an = animals_.animals()[size_t(animal)];
  if (an.dead) return;
  // FUN_00481970: vtable +0x30(time) - dead; the carcass of FUN_004810a0 on every client (not shredded)
  an.damage = std::max(an.hp, an.damage);
  an.dead = true;
  an.shredded = shredded;
  an.state = 0;
  an.target = 0;
  const AnimalType& ty = animals_.types()[size_t(an.type)];
  if (!shredded && ty.trupIndex > 0)
    if (const CatalogItem* it = catalog_.find(ty.trupIndex)) dropPieces(animal, *it);
}

void World::applyAnimalEvent(int kind, int animal, uint16_t station, int value, int ageMs) {
  if (animal < 0 || animal >= int(animals_.animals().size()) || station == ownStation_) return;
  Animal& an = animals_.animals()[size_t(animal)];
  if (an.dead) return;
  const uint32_t t = uint32_t(clockMs_) - uint32_t(std::clamp(ageMs, 0, 100000));
  const AnimalType& ty = animals_.types()[size_t(an.type)];
  if (kind == 0) {  // FUN_00481830(id, 0, 0, point): bleeding from now
    bleeds_.push_back({animal, uint32_t(clockMs_), uint32_t(clockMs_) + 900000u, value});
  } else if (kind == 1) {  // FUN_004a50a0: a school (vtable +0x2C == 1) in the net of that station (FUN_00406670)
    // only with the station's net copy (class 0x4E2B, +0x20E = station; none -> nothing, asm 0x4a50ff), the
    // members placed from their real positions relative to it (FUN_00405360 -> FUN_00405810)
    Vec3 np, nd;
    int R = 0;
    if (ty.group && an.state != 7 && netFrame(station, np, nd, R)) {
      an.state = 7;
      an.t46 = t;
      NettedSchool ns;
      ns.animal = animal;
      ns.station = station;
      ns.since = clockMs_;
      ns.local = membersInNet(animal, station);
      netted_.push_back(ns);
    }
  } else if (!ty.attack && !ty.group) {  // FUN_004aa710: vtable +0x44(time, 0)
    an.state = 8;
    an.t46 = t;
  }
}

void World::applyAnimalSquare(int first, const uint16_t* ages, int n) {
  // FUN_004a5a50: entry != 0 -> vtable +0x30(time - s * 1000) and FUN_00401b50(1) (no carcass)
  for (int i = 0; i < n; ++i) {
    const int id = first + i;
    if (ages[i] == 0 || id < 0 || id >= int(animals_.animals().size())) continue;
    Animal& an = animals_.animals()[size_t(id)];
    an.damage = std::max(an.hp, an.damage);
    an.dead = true;
    an.state = 0;
    an.target = 0;
  }
}

}  // namespace sarac

namespace sarac {

void World::applyTerrainCells(bool area, int cx, int cz, int radius, const std::vector<long long>& keys) {
  if (area && terrain_) {  // FUN_004a4280: the changes of the area; what is not listed any more has grown again
    const long long w = terrain_->width;
    for (auto it = netTaken_.begin(); it != netTaken_.end();) {
      const long long cell = *it / (256 * 64);
      const int kx = int(cell % w), kz = int(cell / w);
      if (std::abs(kx - cx) + std::abs(kz - cz) <= radius) it = netTaken_.erase(it);
      else ++it;
    }
  }
  for (long long k : keys)
    if (k >= 0) netTaken_.insert(k);
}

bool World::takeTerrainAsk(Vec3& pos) {
  if (!netRefineries_ || !terrain_) return false;
  const long long cell = (long long)std::floor(worldToCellZ(sub_.pos.z)) * terrain_->width +
                         (long long)std::floor(worldToCellX(sub_.pos.x));
  if (cell == terrainAskedCell_ || clockMs_ - terrainAskedMs_ < kTerrainAskMs) return false;
  terrainAskedCell_ = cell;
  terrainAskedMs_ = clockMs_;
  pos = sub_.pos;
  return true;
}

void World::applyWeaponEffect(int kind, uint16_t station, int value) {
  if (station == ownStation_) return;
  const RemoteSubs::View* v = nullptr;
  for (const RemoteSubs::View& r : remote_)
    if (r.station == station) v = &r;
  if (!v) return;  // DAT_00641808[station - 1] == 0
  if (kind == 0) {  // FUN_004a8150: rising expl.bi (lowexpl.bi without the option) at the proxy + 300: 400 ms, 1000, 200
    // a BURST_OBJECT like the own one (FUN_0052c3c0 + FUN_005330c0 registers it as a mover), then
    // FUN_00533800(proxy, burst, chance) (asm 0x4a8230..0x4a8241, 0x533816..0x53383d): every guided torpedo (0x2717)
    // of this client whose target (+0x224) is that SARAC switches to the burst when FUN_0047b280(chance) (rand % 100 <
    // chance); at its end they lose the target (FUN_005330f0)
    Burst bu;
    bu.id = nextBurstId_++;
    bu.pos = v->pos + Vec3{0, 300, 0};
    bursts_.push_back(bu);
    if (!burstModel_) burstModel_ = model("object\\tools\\box\\box.ob");
    const size_t before = effects_.size();
    spawnEffect("OBJECT\\EXPL\\EXPL.BI", bu.pos, 400, 200);
    if (effects_.size() > before) {
      Effect& e = effects_.back();
      const int frames = std::max(1, int(e.anim->frames.size()));
      e.speed = 500;
      e.maxSpeed = 1000;
      e.inc = (500 * 20) / (frames * 400);
      e.burst = bu.id;
    } else {
      bursts_.pop_back();  // no sprite: nothing to follow (the original's object ends with its sprite)
      return;
    }
    for (Torpedo& t : torpedoes_)
      if (t.police < 0 && !t.towerGuided && t.burst == -1 && t.target == kSaracTarget + int(station) &&
          debrisRng_.range(0, 99) < value)
        t.burst = bu.id;
  } else if (kind == 1) {  // FUN_004a8820 -> FUN_00533850(R): smoke within R of the proxy, not the own SARAC
    const int P[3] = {int(v->pos.x), int(v->pos.y), int(v->pos.z)};
    for (const AnimalPos& ap : animalsNear(v->pos, float(value) + 30000.0f)) {
      const Model* am = animalModels_[size_t(animals_.animals()[size_t(ap.index)].type)];
      if (fx::length3(int(ap.pos.x) - P[0], int(ap.pos.y) - P[1], int(ap.pos.z) - P[2]) - (am ? am->ob.radius : 0) <= value)
        smokers_.push_back({ap.index, -1, 1000, 0});
    }
    for (size_t k = 0; k < police_.boats().size(); ++k) {
      const PoliceBoat& b = police_.boats()[k];
      if (b.active && fx::length3(int(b.pos.x) - P[0], int(b.pos.y) - P[1], int(b.pos.z) - P[2]) - int(policeRadius_) <= value)
        smokers_.push_back({-1, int(k), 1000, 0});
    }
  } else {  // FUN_004a9160: not in the city (DAT_005dbd44), the own SARAC within the range -> FUN_00418be0(1) + sparks
    const Vec3 d = v->pos - sub_.pos;
    if (destroyed() || std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z) >= float(value)) return;
    playOwn(Sfx::Thumper, 1.0f);  // FUN_00459590
    bool gone = false;
    if (player_)
      for (int b = 0; b < int(player_->cargo.size()); ++b) {
        if (cargo::anchorOf(*player_, b) != b || b >= int(player_->cargoState.size()) || player_->cargoState[size_t(b)] != 2)
          continue;
        const CatalogItem* it = catalog_.find(player_->cargo[size_t(b)]);
        if (!it || it->artifact == CatalogItem::Artifact::None) continue;
        cargo::remove(*player_, b);
        gone = true;
      }
    if (gone) message_ = catalog_.text(591);
    sparkMs_ = 3000;  // FUN_00535790
    sparkNext_ = 0;
  }
}

void World::applyDockFlight(int inst, int gate) {  // FUN_005349b0 -> the gate's vtable +0x14 (Gate_StartAnim)
  if (inst < 0 || size_t(inst) >= instances_.size() || gate < 0 || size_t(gate) >= instances_[size_t(inst)].gates.size())
    return;
  Instance::Gate& g = instances_[size_t(inst)].gates[size_t(gate)];
  if (g.mode == 1 || g.mode == 2) return;
  g.mode = 1;
  g.start = clockMs_;
  if (mixer_) playAt(Sfx::Shluse, g.centre, 0.8f);
}

}  // namespace sarac

namespace sarac {

std::vector<std::pair<int, int>> World::cityGates(int c) const {  // FUN_00422270 / FUN_004222b0: the city's gates
  std::vector<std::pair<int, int>> v;
  for (size_t i = 0; i < instances_.size(); ++i) {
    const Instance& in = instances_[i];
    if (in.city != c || !in.hasDock || in.id < 1 || in.id > 10) continue;
    for (size_t g = 0; g < in.gates.size(); ++g) v.push_back({int(i), int(g)});
  }
  return v;
}

Vec3 World::gateExitPoint(int inst, int gate, float dockingReach) const {
  const Instance::Gate& g = instances_[size_t(inst)].gates[size_t(gate)];
  const float dz = dockingReach - 800.0f;  // Player +0xC8 = DockingCoord.z
  return g.centre + g.normal * (dz + 1300.0f);
}

std::vector<std::pair<int, int>> World::exitGateChoices(int c, const std::vector<Vec3>& saracs, float radius,
                                                        float dockingReach) const {
  const auto gates = cityGates(c);
  const float reach = 3.0f * radius;  // FUN_004c0ca0: FUN_00575e72(gate - SARAC) < radius * 3 (3D, asm 0x4c0da4)
  std::vector<std::pair<int, int>> free;
  for (const auto& [inst, gate] : gates) {
    const Vec3 g = gateExitPoint(inst, gate, dockingReach);  // FUN_00422320 -> FUN_00420b60, asm 0x4c0d76
    bool busy = false;
    for (const Vec3& p : saracs) {
      const Vec3 d = p - g;
      busy = busy || std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z) < reach;
    }
    if (!busy) free.push_back({inst, gate});
  }
  return free.empty() ? gates : free;  // FUN_004c0e10: none free -> FUN_0047b1f0 over all
}

bool World::chooseExitGate(int c, const std::vector<Vec3>& saracs) {
  const auto from = exitGateChoices(c, saracs, subRadius(), sub_.shipClass().dockingReach);
  if (from.empty()) return false;
  const auto pick = from[size_t(debrisRng_.range(0, int(from.size()) - 1))];
  dock_ = DockRun{};
  dock_.inst = pick.first;
  dock_.gate = pick.second;
  return true;
}

bool World::setExitGate(int c, int inst, int gate) {
  const auto gates = cityGates(c);
  if (std::find(gates.begin(), gates.end(), std::pair<int, int>{inst, gate}) == gates.end()) return false;
  dock_ = DockRun{};
  dock_.inst = inst;
  dock_.gate = gate;
  return true;
}

float World::classRadius(int cls) {
  if (cls < 0 || cls >= int(classes_.size())) return 500.0f;
  const ShipClass& sc = classes_[size_t(cls)];
  const Model* m = model(sc.model.empty() ? "object\\sarac\\yellow\\sarac.ob" : sc.model);
  return m ? float(m->ob.radius) : 500.0f;  // subRadius without a model
}

int World::cityIndexOfSel(int sel) {
  static const int kWorld[] = {-1, 3, 0, 1, 2, 4, 5};  // SEL_CITY -> world order (cityRectBySel)
  return sel >= 1 && sel <= 6 ? kWorld[sel] : -1;
}

}  // namespace sarac
