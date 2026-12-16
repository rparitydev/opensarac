// Socrates display contents drawn into the big display (CABIN\BDISPLAY.TX$ "Display 176 326 292 140").
#pragma once
#include "game/ui.h"
#include "game/world.h"

namespace sarac {

// "Ernte" (mode 5): FUN_004426e0 -> FUN_00441e70 at the display origin (ox, oy), size w x h, font f (font 4).
// Returns the number of list rows (+0x1E4).
int drawHarvestDisplay(Framebuffer& fb, Ui& ui, const Font& f, World& world, int ox, int oy, int w, int h);

// "Funk" (mode 3): FUN_00440710 -> FUN_0041da70 (channel, messages) and FUN_0041e040 (input line), font 4.
// Returns the number of message rows drawn.
// The cursors blink per drawing as in the original: DAT_00603b7c (number input, asm 0x41db28..0x41db93) and
// DAT_00603b80 (text input, asm 0x41e64e..0x41e6bd) flip on every drawing in their mode (0 at the start: the first
// drawing shows no cursor); while typing the original redraws the display every frame (FUN_00440710, mode 4 / 6).
struct RadioCursor {
  bool number = false;  // DAT_00603b7c
  bool input = false;   // DAT_00603b80
};
int drawRadioDisplay(Framebuffer& fb, Ui& ui, const Font& f, const World& world, int ox, int oy, int w, int h,
                     RadioCursor& cursor);

}  // namespace sarac
