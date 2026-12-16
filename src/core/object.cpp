#include "core/object.h"

#include "core/fixmath.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <map>

#include "core/bfile.h"
#include "core/textfile.h"
#include "core/vfs.h"

namespace sarac {
namespace {

// Facet tags -> prefix spec read before the facet body ('b' u8 texture index is the last 'b').
const std::map<uint8_t, const char*>& facetTags() {
  static const std::map<uint8_t, const char*> m = {
      {0x1E, ""}, {0x1F, ""}, {0x20, ""}, {0x21, ""}, {0x22, ""}, {0x2D, ""}, {0x2E, ""}, {0x2F, ""}, {0x4C, ""},
      {0x25, "t"}, {0x27, "t"}, {0x28, "t"}, {0x30, "t"}, {0x4A, "t"},
      {0x26, "hht"}, {0x4B, "hht"}, {0x31, "bt"}};
  return m;
}
// Simple tags of the geometry block -> payload spec.
const std::map<uint8_t, const char*>& simpleTags() {
  static const std::map<uint8_t, const char*> m = {
      {0x1B, ""}, {0x23, ""}, {0x24, ""}, {0x34, ""}, {0x36, "h"}, {0x37, "bhhh"}, {0x38, ""},
      {0x3A, "b"}, {0x3B, "b"}, {0x3C, "bbbhhh"}, {0x3D, ""}, {0x3E, ""}, {0x3F, "b"}, {0x47, "b"},
      {0x48, "b"}, {0x49, "b"}, {0x4D, "b"}, {0x8D, ""}};
  return m;
}
const std::map<uint8_t, const char*>& objectTags() {
  static const std::map<uint8_t, const char*> m = {{0x1A, ""},     {0x3C, "bbbhhh"}, {0x40, "b"},
                                                   {0x41, "b"},    {0x43, "bbhh"},   {0x44, "bbb"},
                                                   {0x8E, "bbhhhh"}, {0x8F, "b"},    {0x90, ""},
                                                   {0x89, "hhh"},  {0x8A, "h"}};
  return m;
}

int skipSpec(BReader& r, const char* spec, std::vector<int>* hs = nullptr) {  // returns last 't' (texture) or -1
  int tex = -1;
  for (const char* c = spec; *c; ++c) {
    if (*c == 'b') r.u8();
    else if (*c == 'h') { const int v = r.i16(); if (hs) hs->push_back(v); }
    else if (*c == 't') tex = r.u8();
  }
  return tex;
}

struct MapState {
  bool stretch = false, fit4 = false, mappingOn = false;
  int type = 0, group = 0;
  std::array<bool, 256> moveOn{};  // DAT_00635874: groups the next vertices belong to
  int combination = -1;            // DAT_006396e4
};

int ensureGroup(ObModel& m, int id) {  // groups are created on first use (0x3A / MovePoint, FUN_0049f220)
  const int i = m.moveGroupIndex(id);
  if (i >= 0) return i;
  m.moveGroups.push_back({id, {}, {}});
  return int(m.moveGroups.size()) - 1;
}
void readMovePoint(BReader& r, ObModel& m) {  // tag 0x3C (geometry and object level)
  ObMovePoint p;
  p.group = r.u8();
  p.id = r.u8();
  p.flag = r.u8();
  p.p[0] = r.i16();
  p.p[1] = r.i16();
  p.p[2] = r.i16();
  const int g = ensureGroup(m, p.group);
  m.movePoints.push_back(p);
  m.moveGroups[size_t(g)].points.push_back(int(m.movePoints.size()) - 1);
}

void parseGeometry(BReader& r, ObModel& m, MapState& ms, int block) {
  for (;;) {
    const uint8_t t = r.u8();
    if (t == 0x00 || t == 0x35 || t == 0x39) return;
    if (t == 0x1D) {
      const int n = r.i16();
      for (int i = 0; i < n; ++i) {
        int x = r.i16(), y, z;
        if (x == 0x7FFF) {
          x = r.i32();
          y = r.i32();
          z = r.i32();
        } else {
          y = r.i16();
          z = r.i16();
        }
        m.points.push_back({x, y, z});
        for (auto& g : m.moveGroups)  // vertex reader: member of every selected group
          if (ms.moveOn[size_t(g.id & 0xFF)]) g.verts.push_back(int(m.points.size()) - 1);
      }
    } else if (auto it = facetTags().find(t); it != facetTags().end()) {
      ObFacet f;
      f.tag = t;
      std::vector<int> hs;
      f.texture = skipSpec(r, it->second, &hs);
      if ((t == 0x26 || t == 0x4B) && hs.size() == 2) { f.flickFrames = hs[0]; f.flickMs = hs[1]; }
      f.gouraud = t == 0x1E && m.blocks[size_t(block)].guro;
      f.hasColor = r.u8() != 0;
      if (f.hasColor) f.color = uint16_t(r.i16());
      const int n = r.u8();
      const bool big = m.points.size() >= 0x100;
      f.idx.resize(size_t(n));
      for (int i = 0; i < n; ++i) f.idx[size_t(n - 1 - i)] = big ? r.i16() : r.u8();
      // Ob_ReadFacet (0x46b4e0..): the points of a facet read while groups are selected join those groups (once)
      for (auto& g : m.moveGroups)
        if (ms.moveOn[size_t(g.id & 0xFF)])
          for (int k : f.idx)
            if (std::find(g.verts.begin(), g.verts.end(), k) == g.verts.end()) g.verts.push_back(k);
      if (f.texture >= 0) {
        f.map = ms.fit4 ? ObFacet::Fit4 : (ms.mappingOn && !ms.stretch) ? ObFacet::Box
              : ms.stretch ? ObFacet::Stretch : ObFacet::Planar;
        f.mapType = ms.type;
        f.mapGroup = ms.group;
        ms.fit4 = ms.stretch = false;  // reset after each bitmap facet (FUN_0046c170)
      }
      f.block = block;
      m.facets.push_back(std::move(f));
      m.blocks[size_t(block)].facets.push_back(int(m.facets.size()) - 1);
    } else if (t == 0x1C) {  // "StoreFacet" (FUN_00469090 case 1 -> model +0xD4): the last facet is a docking gate.
      // FUN_00425cb0 -> FUN_004256b0 inserts at the list head, so gate k (FUN_00425990) is the k-th from the END of
      // the file order (Janus bulid.ob: docking point 0 at z -3282 <-> the second stored facet)
      if (!m.facets.empty()) m.storedFacets.insert(m.storedFacets.begin(), int(m.facets.size()) - 1);
    } else if (t == 0x33) {
      ObBlock nb;
      nb.parentFacet = m.blocks[size_t(block)].facets.empty() ? -1 : m.blocks[size_t(block)].facets.back();
      m.blocks.push_back(nb);
      const int id = int(m.blocks.size()) - 1;
      m.blocks[size_t(block)].children.push_back(id);
      parseGeometry(r, m, ms, id);
    } else if (t == 0x34) {  // Ob_ParseGeometry case '4': block +0x20 = 1 (Gouraud image)
      m.blocks[size_t(block)].guro = true;
    } else if (t == 0x23) {
      ms.stretch = true;
    } else if (t == 0x24) {
      ms.fit4 = true;
    } else if (t == 0x3D) {
      ms.mappingOn = true;
    } else if (t == 0x3E) {
      ms.mappingOn = false;
    } else if (t == 0x3F) {
      ms.type = r.u8();
    } else if (t == 0x4D) {
      ms.group = r.u8();
    } else if (t == 0x46) {
      const int n = r.u8();
      std::vector<std::array<int, 3>> uv;
      for (int i = 0; i < n; ++i) {
        const int vi = r.u8();
        const int u = r.i16();
        const int v = r.i16();
        uv.push_back({vi, u, v});
      }
      if (!m.facets.empty()) m.facets.back().uv = std::move(uv);
    } else if (t == 0x3A) {  // MoveGroupOn
      const int g = r.u8();
      ensureGroup(m, g);
      ms.moveOn[size_t(g)] = true;
    } else if (t == 0x3B) {  // MoveGroupOff (0 = all)
      const int g = r.u8();
      if (g == 0) ms.moveOn.fill(false);
      else ms.moveOn[size_t(g)] = false;
    } else if (t == 0x3C) {
      readMovePoint(r, m);
    } else if (t == 0x84 || t == 0x86 || t == 0x87) {  // Ob_ParseGeometry cases -0x7C / -0x7A / -0x79
      const std::vector<int>& bf = m.blocks[size_t(block)].facets;
      if (!bf.empty() && m.facets[size_t(bf.back())].texture >= 0)
        m.facets[size_t(bf.back())].blend = t == 0x84 ? 3 : t == 0x86 ? 1 : 2;
    } else if (t == 0x88) {  // collision box (Ob_ParseGeometry case -0x78): id, n, n point indices
      ObBox b;
      b.id = r.u8();
      const int n = r.u8();
      for (int i = 0; i < n; ++i) b.pointIdx.push_back(r.i16());
      m.boxes.push_back(std::move(b));
    } else if (auto st = simpleTags().find(t); st != simpleTags().end()) {
      skipSpec(r, st->second);
    } else {
      throw std::runtime_error("unknown geometry tag " + std::to_string(t));
    }
  }
}

}  // namespace

std::optional<ObModel> parseObject(const std::vector<uint8_t>& data, std::string* error) {
  ObModel m;
  try {
    BReader r(data);
    const int n = r.u8();
    for (int i = 0; i < n; ++i) m.textures.push_back(r.name());
    MapState ms;  // move state spans the whole file (globals of Ob_Load)
    for (;;) {
      const uint8_t t = r.u8();
      if (t == 0) break;
      if (t == 0x42) {
        MapState gs;
        gs.moveOn = ms.moveOn;
        m.blocks.push_back({});
        parseGeometry(r, m, gs, int(m.blocks.size()) - 1);
        ms.moveOn = gs.moveOn;
      } else if (t == 0x85) {
        r.name();
        r.u8();
      } else if (t == 0x3C) {
        readMovePoint(r, m);
      } else if (t == 0x43 || t == 0x44) {  // PermanentMove (b type, b point, h duration, h speed) / MovedThing (b thing, b type, b point)
        ObMove mv;
        if (t == 0x43) {
          mv.permanent = true;
          mv.typeIndex = r.u8();
          mv.point = r.u8();
          mv.duration = r.i16();
          mv.speed = r.i16();
        } else {
          mv.thing = r.u8();
          mv.typeIndex = r.u8();
          mv.point = r.u8();
        }
        m.moves.push_back(mv);
        if (ms.combination >= 0) m.moveCombinations[size_t(ms.combination)].moves.push_back(int(m.moves.size()) - 1);
      } else if (t == 0x8E) {
        ObTransform tf;
        tf.kind = r.u8();
        tf.group = r.u8();
        tf.a = r.i16();
        tf.b = r.i16();
        tf.c = r.i16();
        tf.d = r.i16();
        m.transforms.push_back(tf);
      } else if (t == 0x8F) {  // MoveCombination (group id)
        m.moveCombinations.push_back({r.u8(), {}});
        ms.combination = int(m.moveCombinations.size()) - 1;
      } else if (t == 0x90) {
        ms.combination = -1;
      } else if (auto it = objectTags().find(t); it != objectTags().end()) {
        skipSpec(r, it->second);
      } else {
        throw std::runtime_error("unknown object tag " + std::to_string(t));
      }
    }
  } catch (const std::exception& e) {
    if (error) *error = e.what();
    return std::nullopt;
  }
  if (!m.points.empty()) {
    m.minY = m.maxY = m.points[0][1];
    m.minX = m.maxX = m.points[0][0];
    m.minZ = m.maxZ = m.points[0][2];
    // object +0x18 (Ob_ReadVertices 0x46b0ff / FUN_0046ae40): max over the points of FUN_00575e72 = |p| through the
    // table root FUN_00575e24 (table 0x5b99f4 = floor(sqrt(i) * 65536), 13-bit mantissa)
    uint32_t rad = 0;
    for (const auto& p : m.points) {
      m.minX = std::min(m.minX, p[0]); m.maxX = std::max(m.maxX, p[0]);
      m.minZ = std::min(m.minZ, p[2]); m.maxZ = std::max(m.maxZ, p[2]);
      m.minY = std::min(m.minY, p[1]);
      m.maxY = std::max(m.maxY, p[1]);
      const int64_t x = p[0], y = p[1], z = p[2];
      rad = std::max(rad, fx::sqrt64(uint64_t(x * x + y * y + z * z)));
    }
    m.radius = int(rad);
  }
  for (ObBox& b : m.boxes)  // FUN_004b14c0 over the listed points (DAT_006396d4[i] +0xC/+0x10/+0x14)
    for (int i : b.pointIdx)
      if (i >= 0 && size_t(i) < m.points.size()) {
        const auto& p = m.points[size_t(i)];
        b.minX = std::min(b.minX, p[0]); b.maxX = std::max(b.maxX, p[0]);
        b.minY = std::min(b.minY, p[1]); b.maxY = std::max(b.maxY, p[1]);
        b.minZ = std::min(b.minZ, p[2]); b.maxZ = std::max(b.maxZ, p[2]);
      }
  return m;
}

std::optional<ObModel> loadObject(const Vfs& vfs, std::string_view name, std::string* error) {
  const std::string compiled = dollarName(name);  // "...\\gor1.ob" -> "...\\gor1.ob$"
  auto d = vfs.read(compiled);
  if (!d) {
    if (error) *error = "object not found: " + compiled;
    return std::nullopt;
  }
  auto m = parseObject(*d, error);
  if (m) {
    m->path = compiled;
    // movement flags: table 0x5B6778 of the user's SARAC.EXE (18 entries, index from the file); members of a
    // MoveCombination are relative (FUN_00466fa0: +0x34 = 1)
    for (ObMove& mv : m->moves) {
      int32_t f = 0;
      if (mv.typeIndex >= 0 && mv.typeIndex < 18 && vfs.readExe(0x5B6778u + uint32_t(mv.typeIndex) * 4u, &f, 4)) mv.flags = f;
    }
    for (const ObMoveCombination& c : m->moveCombinations)
      for (int k : c.moves) m->moves[size_t(k)].relative = true;
  }
  return m;
}

}  // namespace sarac
