// Debris of destroyed objects (FUN_00534540, pieces FUN_0052c790 / FUN_00436a20, vtable 0x5959EC). Spec:
// docs/formats/ob_objects.md "Trümmer".
#pragma once
#include <array>
#include <cstdint>
#include <vector>

#include "core/object.h"

namespace sarac {

struct DebrisPiece {
  std::vector<int> facets;     // facets of the piece (its block and the nested blocks still attached)
  int size = 0;                // DAT_006200f4: Manhattan perimeters of its facets (FUN_00436730 / FUN_00436680)
  std::array<int, 3> centre{}; // FUN_00436430: mean of its distinct points (object coordinates, towards zero)
};
// FUN_004367d0 loop: FUN_00436750 takes, depth first, the first nested block of size >= 1000 (FUN_00436780) and
// detaches it; when there is none the rest of the model is the last piece
std::vector<DebrisPiece> splitDebris(const ObModel& m);

// One flying piece (20-ms tick FUN_0052c890, ground FUN_0052ca60)
struct Debris {
  int model = -1;                   // owner's model slot (World)
  std::vector<uint8_t> mask;        // facets drawn
  std::vector<std::array<int, 3>> pts;  // model points - centre
  std::array<int, 3> pos{}, vel{};  // +0x74.. / +0x128..
  std::array<int, 3> dir{}, up{}, side{};  // +0x80 / +0x8C / +0x98 (1024)
  int size = 2000;                  // +0x138 = max(piece size, 2000)
  uint32_t end = 0;                 // +0x124
  int axis = 0;                     // +0x134 (0..5)
  int smoke = 0;                    // +0x13C
  bool landed = false;              // +0x140
};

// MSVC rand (FUN_0057a9a9) and FUN_0047b1f0(lo, hi)
struct MsRand {
  uint32_t state = 1;
  int next() { state = state * 0x343FDu + 0x269EC3u; return int((state >> 16) & 0x7FFF); }
  int range(int lo, int hi);
};

// FUN_00534540 for one piece: lifetime rand(-1000, 1000) + 10000, axis rand(0, 5), velocity = random unit * 1024
// (the base adds the object direction, the derived constructor draws it again), position = object + centre (not rotated)
Debris makeDebris(const ObModel& m, const DebrisPiece& p, const std::array<int, 3>& pos, const std::array<int, 3>& dir,
                  const std::array<int, 3>& up, const std::array<int, 3>& side, uint32_t now, MsRand& rnd);
// FUN_0052c890; returns false when the piece is to be removed; `cloud` is set when a smoke cloud starts
bool tickDebris(Debris& d, uint32_t now, MsRand& rnd, bool& cloud);

}  // namespace sarac
