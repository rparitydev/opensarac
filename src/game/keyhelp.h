// F1 "Hauptbefehle-Bildschirm" (key 72, FUN_00460640 -> DAT_005dbd40 | 0xC000000; drawn by FUN_00462489 ->
// FUN_00460c74 / FUN_00460e5b with the command table DAT_005b50c8 and the group names DAT_005b60c8). The game stands
// while it is open (FUN_00531580 skips the sea); Esc closes, PgDn / PgUp (DIK 0x51 / 0x49) page; any key command that
// runs (FUN_0048f2b0 != 0) closes it as well (docs/gameplay/17_input.md).
#pragma once
#include <string>
#include <vector>

#include "game/ui.h"

namespace sarac {
class Keymap;
struct Catalog;

struct KeyHelp {
  bool open = false;
  // DAT_0063517c page (0..2) and DAT_00635170[4]: first group of each page (1, then set while laying out; -2 = none)
  int page = 0;
  int start[4] = {1, -2, -2, 0};
  void show() { open = true; page = 0; start[0] = 1; start[1] = start[2] = -2; }
  bool hasNext() const { return page < 2 && start[page + 1] > 0; }  // FUN_00460c41
  bool hasPrev() const { return page != 0; }                        // FUN_00460c30
  // dir 0 first page, 1 back, 2 forward (FUN_00460e5b param 2)
  void draw(Framebuffer& fb, Ui& ui, const Keymap& keys, const Catalog& cat, int dir, bool combat = false);
  std::vector<int> lastCmds;  // tests: command indices drawn on the page
};

}  // namespace sarac
