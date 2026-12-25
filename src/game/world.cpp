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

}  // namespace sarac
