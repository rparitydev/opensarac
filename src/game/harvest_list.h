#pragma once
// The Ernte list of the cockpit (FUN_00441d00, drawn by FUN_00441e70; list +0x1E0 top, +0x1DC cursor row, +0x1E4
// visible rows, +0x1D4 group; circular): per goods group a blank and a header entry, then the KLP goods of that type
// code. Keys [ / ] row (repeat every 201 ms while held), Shift+[ / ] group; the world plays the beep and allows the
// keys only in mode 5. The prices of the rows: World::harvestPrices.

#include <vector>
#include "core/catalog.h"

namespace sarac {

struct HarvestList {
  static constexpr int kCodes[5] = {4, 0, 2, 3, 1};          // FUN_00417be0 order
  static constexpr int kTexts[5] = {103, 99, 101, 102, 100};  // Pflanze, Mineral, Fisch, Tier. Ressource, Erz

  std::vector<int> list;  // catalog index or -1 (= 0x8000 blank/header)
  int start[5] = {};      // +0x1C0: index of each group's blank entry
  int top = 0, cursor = 0, group = 0, visible = 1;
  int held = 0;           // row key held: -1 up, +1 down
  float holdMs = 0;

  void build(const Catalog& catalog);
  std::vector<int> window(int rows);  // row indices of the visible window (sets the visible rows)
  void step(int dir);                 // one row up (-1) / down (+1)
  void groupStep(int dir);            // previous / next group, cursor on its header row
  bool press(int dir, bool down);     // a row key down / up; true: step at once
  bool hold(float ms);                // while held: true every 201 ms
  int selectedId(const Catalog& catalog) const;    // FUN_004429f0: organic goods id of the row, 0 on blank/header
  int selectedCode(const Catalog& catalog) const;  // FUN_00442a50: type code (header -> next item; 0xC none)
};

}  // namespace sarac
