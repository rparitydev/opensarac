#pragma once
// The objects of the sea scene: a loaded object model with its resolved facet colours and textures, and one placed
// object (city and outpost buildings, refineries, ground objects, the SARAC itself for drawing). The world owns them;
// subsystems read them through the world context.

#include <array>
#include <cstdint>
#include <memory>
#include <vector>
#include "core/image.h"
#include "core/object.h"
#include "game/moves.h"
#include "render/raster.h"

namespace sarac {

struct SceneModel {
  ObModel ob;
  std::vector<uint16_t> facetColor;     // resolved flat colour per facet
  std::vector<const Image*> facetTex;   // texture per facet (nullptr = flat)
  std::vector<uint8_t> facetShadeless;
  // facet normal +0x24..+0x2C of Ob_ReadFacet (object space, at the load): n((p2 - p1) x (p0 - p1)) of the first
  // three points (FUN_00553370, 1024); fewer than 3 points: (0, 0, 1024)
  std::vector<std::array<int, 3>> facetNormal;
  struct Flick { std::vector<const Image*> frames; int ms = 0; };  // FlickBitmap 0x26 / 0x4B
  std::vector<Flick> facetFlick;  // tag 0x21 (ShadelessFacet / TerrainFacet: +0x18 = 2, colour unlit)
  std::vector<std::vector<std::array<float, 2>>> facetUV;  // texel coords per facet vertex
};
struct SceneObject {
  const SceneModel* model;
  Vec3 pos;
  float m00, m02, m20, m22;             // rotation in the xz plane
  int city = -1;
  int outpost = -1;                     // outpost building (docking gates like a city, FUN_0051b830)
  // object +0x10 = 1: city objects (FUN_00421220 / FUN_00420380) and outpost buildings (FUN_0051b0b0); a mine or a
  // salvage object that touches one is removed (FUN_005223e0 / FUN_005221c0: DAT_00649d38 +0x10 != 0 -> return 0)
  bool building = false;
  bool full = false;                    // full orientation: world = pos + ax * x + ay * y + az * z
  Vec3 ax{1, 0, 0}, ay{0, 1, 0}, az{0, 0, 1};
  // object coordinates of a world offset d (rows +0x98 / +0x8C / +0x80) and back
  Vec3 toLocal(const Vec3& d) const {
    return full ? Vec3{ax.x * d.x + ax.y * d.y + ax.z * d.z, ay.x * d.x + ay.y * d.y + ay.z * d.z,
                       az.x * d.x + az.y * d.y + az.z * d.z}
                : Vec3{m00 * d.x + m20 * d.z, d.y, m02 * d.x + m22 * d.z};
  }
  Vec3 toWorld(const Vec3& l) const {
    return full ? pos + ax * l.x + ay * l.y + az * l.z
                : Vec3{pos.x + m00 * l.x + m02 * l.z, pos.y + l.y, pos.z + m20 * l.x + m22 * l.z};
  }
  uint8_t id = 0;                       // object "flag" = department region id (FUN_004c8a30)
  bool hasDock = false;
  bool mainRefinery = false;            // MAIN_REFINERY_DYNAMIC_FACETED_OBJECT: no pre-test in FUN_0054a240
  Vec3 dock;                            // world position of the first docking gate
  std::vector<Vec3> docks;              // all docking gates (world)
  // gate facets (tag 0x1C StoreFacet, model +0xD4, k-th facet = k-th Docking point): centre / normal from the
  // facet (FUN_00420630 / FUN_00420d20) and the door animation (FlickBitmap frames, FUN_005349f0 / FUN_00534aa0)
  struct Gate { int facet = -1; Vec3 centre, normal; int mode = 0; double start = 0; };  // 0 closed 1 opening 2 open 3 closing
  std::vector<Gate> gates;
  // FlickBitmap state per facet (+0x70 time of the first draw, +0x68 frame for duration 0), lazily sized
  mutable std::vector<uint32_t> flickFirst;
  mutable std::vector<int> flickFrame;
  std::shared_ptr<MoveState> moves;     // move groups of this object (A155), nullptr = model positions
  const std::vector<std::array<int, 3>>* points = nullptr;  // own points (debris), else model / moves
  const std::vector<uint8_t>* facetMask = nullptr;          // only these facets (debris)
  // light mask (+0x150 -> DAT_00620370 while drawing, FUN_0051e7d0; 0x1F by default and for the plain objects,
  // MAAT 0x11): bitmap facets with colour & mask are light facets (second fog step, no darkness, FUN_0044fa30)
  int lightMask = 0x1F;
  bool allLight = false;  // DAT_006201d0 (player +0x414 shield artefact, FUN_004b6610): all bitmap facets mode 3
  // object +0x40 / +0x44: plain colour without object textures (FUN_00446d70); set only by FUN_00542a80 for
  // BigObject ground objects without goods type (+0x30 = 0, "Useless"): RGB(60, 70, 65); -1 = none
  int plainColor = -1;
};

}  // namespace sarac
