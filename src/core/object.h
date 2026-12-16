// Compiled 3D objects (*.OB$). Spec: docs/formats/ob_objects.md. Port of tools/obparse.py.
#pragma once
#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace sarac {
class Vfs;

struct ObFacet {
  uint8_t tag = 0;           // geometry tag (facet variant, see ob_objects.md)
  int texture = -1;          // index into ObModel::textures for bitmap facets, else -1
  bool hasColor = false;
  uint16_t color = 0;        // RGB565
  std::vector<int> idx;      // vertex indices (already in drawing order)
  std::vector<std::array<int, 3>> uv;  // tag 0x46: (vertex, u, v) explicit texture coordinates
  // Mapping state at the time the facet was read (FUN_0046bae0):
  enum Map : uint8_t { Planar, Fit4, Stretch, Box } map = Planar;
  int mapType = 0;           // tag 0x3F (0..5), used by Box
  int mapGroup = 0;          // tag 0x4D, used by Box
  // FlickBitmap 0x26 / 0x4B (FUN_0046c3e0 / FUN_0046c690): frame count (+0x60) and duration (+0x64, ms; < 0 from the
  // first draw on, 0 = one frame per draw); frames = texture name with its last digit counted up
  int flickFrames = 0, flickMs = 0;
  int block = 0;             // geometry block (image) the facet belongs to (ObModel::blocks)
  // bitmap operation +0x5C (Ob_ParseGeometry: tags on the block's last facet if it is a bitmap facet, type 3/4):
  // 0 copy, 1 lighten (0x86, FUN_00573aa6), 2 darken (0x87, FUN_005740fa), 3 light (0x84, Fogfacet LAB_00570052)
  int blend = 0;
  // tag 0x1E in a block with tag 0x34 (Ob_ParseGeometry case 0x1E: block +0x20 != 0 -> FUN_004496d0 Gouraud facet,
  // vtable 0x591E1C, drawn by FUN_00449710); otherwise 0x1E is read as a plain facet like 0x22
  bool gouraud = false;
};
// Geometry blocks (images, Ob_ParseGeometry): block 0 = the 0x42 image, a nested 0x33 image hangs on the facet read
// last before it (prepended to that facet's +0x44 list)
struct ObBlock {
  int parentFacet = -1;
  bool guro = false;          // tag 0x34 (block +0x20, "GURO" image): 0x1E facets become Gouraud facets
  std::vector<int> facets;    // in file order (the original list +0x10 is prepended: reverse order)
  std::vector<int> children;  // nested blocks per facet are found via ObBlock::parentFacet
};

// Move groups (Move.cpp, docs/formats/ob_objects.md "Bewegungsgruppen"): tags 0x3A/0x3B select the groups the
// following vertices belong to, 0x3C MovePoint (group, id, flag, x, y, z; vtable 0x592784), 0x43 PermanentMove
// (FUN_0049fca0), 0x44 MovedThing (FUN_0049fd40), 0x8F/0x90 MoveCombination on / off (FUN_004a03b0)
struct ObMovePoint {
  int group = 0, id = 0, flag = 0;  // +0xC id, +0x28 flag: the point moves with its group
  std::array<int, 3> p{};           // +0x10..+0x18 (current +0x1C..+0x24)
};
struct ObMoveGroup {
  int id = 0;
  std::vector<int> verts;   // vertex indices (+0x10 pointer list, base copy +0xC)
  std::vector<int> points;  // indices into ObModel::movePoints (+0x1C list)
};
struct ObMove {
  int typeIndex = 0;        // file value; flags = table 0x5B6778[typeIndex] (read from the EXE by loadObject)
  int flags = 0;            // +0xC: & 0x3FF movement type 1..7, 0x400 swinging, 0x800 per draw, 0x1000 x1.5 clamped
  int point = 0;            // MovePoint id (+0x3C); the moved group is the group listing that point (+0x10)
  bool permanent = false;   // PermanentMove (+0x2C = 0) or MovedThing (+0x2C = thing)
  int thing = 0;
  int duration = 0, speed = 0;  // PermanentMove: end = start + duration (+0x28), speed (+0x14)
  bool relative = false;    // +0x34: member of a MoveCombination (applied to the current positions)
};
struct ObMoveCombination {
  int group = 0;              // +0x14 group id (+0x10 group)
  std::vector<int> moves;     // indices into ObModel::moves
};

// Deformation (tag 0x8E: u8 kind, u8 group, 4 x i16; FUN_004a0590 -> FUN_004a0630, vtable 0x592E50): applied on every
// draw to a copy of the current points of the group (FUN_004a0540 -> FUN_004a06d0)
struct ObTransform {
  int kind = 0, group = 0;
  int a = 0, b = 0, c = 0, d = 0;  // +0x14 / +0x18 / +0x1C / +0x20
};

// Tag 0x88 (Ob_ParseGeometry case -0x78, 0x469be0): collision box (vtable 0x591dbc, +0xC id byte) over the listed
// points (FUN_004b14a0 / FUN_004b14c0), added to the object's box list +0xD0 (FUN_004256b0). FUN_004b0fd0: a point is
// inside the object only if it is in the model box and - when the list is not empty - in one of these boxes.
struct ObBox {
  int id = 0;
  int maxX = INT32_MIN, minX = INT32_MAX, maxY = INT32_MIN, minY = INT32_MAX, maxZ = INT32_MIN, minZ = INT32_MAX;
  std::vector<int> pointIdx;
  bool contains(int x, int y, int z) const {  // FUN_004b1550
    return x >= minX && x <= maxX && y >= minY && y <= maxY && z >= minZ && z <= maxZ;
  }
};

struct ObModel {
  std::string path;                  // e.g. "OBJECT\\SARAC\\YELLOW\\SARAC.OB$"
  std::vector<std::string> textures; // as stored (relative to object dir or absolute)
  std::vector<std::array<int, 3>> points;
  std::vector<ObFacet> facets;       // all geometry blocks flattened
  std::vector<ObBlock> blocks;
  std::vector<int> storedFacets;     // tag 0x1C "StoreFacet" (model +0xD4): docking gate facets in gate order (list head first = reversed file order)
  int minY = 0, maxY = 0, radius = 0;
  // bounding box over all vertices (FUN_004b14a0/FUN_004b14c0 -> object +0xB8..+0xCC: maxX minX maxY minY maxZ minZ)
  int minX = 0, maxX = 0, minZ = 0, maxZ = 0;
  std::vector<ObBox> boxes;          // tag 0x88 collision boxes (object +0xD0)
  // FUN_004b0fd0 after the model box test: no list -> inside, else inside one of the boxes
  bool inBoxList(int x, int y, int z) const {
    if (boxes.empty()) return true;
    for (const ObBox& b : boxes)
      if (b.contains(x, y, z)) return true;
    return false;
  }
  std::vector<ObMovePoint> movePoints;
  std::vector<ObMoveGroup> moveGroups;
  std::vector<ObMove> moves;
  std::vector<ObMoveCombination> moveCombinations;
  std::vector<ObTransform> transforms;
  bool animated() const { return !moves.empty() || !transforms.empty(); }
  int moveGroupIndex(int id) const {
    for (size_t i = 0; i < moveGroups.size(); ++i)
      if (moveGroups[i].id == id) return int(i);
    return -1;
  }
};

std::optional<ObModel> parseObject(const std::vector<uint8_t>& data, std::string* error = nullptr);
// `name` as referenced by game files, e.g. "object\\gabriel\\1\\gor1.ob" (extension -> OB$).
std::optional<ObModel> loadObject(const Vfs& vfs, std::string_view name, std::string* error = nullptr);

}  // namespace sarac
