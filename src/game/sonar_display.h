#pragma once
// The sonar display (right cabin display, CABIN\DISPLAY.TX$; FUN_0043ba80 -> FUN_0054d670) and its second view
// (DAT_00643d00, F3): range and view keys, the last picture with its labels, the blit with the artifact disturbance
// and the swap for the second view. The picture itself is computed by the world (World::renderSonar), which this
// class calls when a new one is due (> 0x200 ms).

#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace sarac {

struct SonarText { int x, y; std::string text; uint16_t color; bool centred; };  // screen coordinates
// FUN_0054d670 writes its texts (font 4) into the sonar picture, so the disturbance of FUN_0043ba80 shifts them
// too: the platform supplies the text renderer (picture buffer, width, height, x, y, text, colour, centred)
using SonarTextRenderer = std::function<void(std::vector<uint16_t>&, int, int, int, int, const std::string&, uint16_t, bool)>;

struct SonarDisplay {
  int left = 512, top = 302, width = 112, height = 94;  // CABIN\DISPLAY.TX$ "Display 512 302 112 94"
  int range = 25000;                       // display object +0x40 (world units to the display edge)
  bool relief = true, circles = true;      // Player +0x27C / +0x280 (both 1 at start, FUN_004bc..)
  std::vector<uint16_t> pix;               // last rendered picture (width x height)
  std::vector<SonarText> texts;
  double last = -1e9;                      // game time of the picture; re-rendered after > 0x200 ms
  int noise = 0;                           // +0x48 artifact disturbance (row wobble)
  uint32_t rng = 12345;  // MSVC rand state (FUN_0057a9a9: * 0x343FD + 0x269EC3, >> 16 & 0x7FFF)
  SonarTextRenderer textRenderer;
  int remotes = 0;                         // foreign SARACs drawn on the last picture
  // second view: FUN_00444670(535, 375, 100, 100), key F3 toggles +0x3C (start 1); own picture, texts and time
  bool mini = true;
  std::vector<uint16_t> miniPix;
  std::vector<SonarText> miniTexts;
  double miniLast = -1e9;
  std::array<int, 4> miniRect{535, 375, 100, 100};  // where the second view was drawn last

  void cycleRange();  // S, FUN_0043bc50(0): 25000 -> 50000 -> 100000 -> 25000
  void cycleView();   // Alt+S, FUN_004bef00: relief / range circles
  void stampTexts();  // the labels into the picture through the text renderer
  // FUN_0043ba80: render (if due), then blit the last picture into the 640 x 480 frame; with artifact disturbance
  // (noise > 0) rows 1..h-2 are shifted by (sin(3t + 32 row) * noise >> 12) + random(-k, k), k = (noise - 2) / 8 + 1
  void draw(uint16_t* fb, double clockMs, const std::function<void()>& render);
  // the second view at (x, y, w, h): its own picture state swapped in; a moved rectangle renders at once
  void drawMiniAt(uint16_t* fb, int x, int y, int w, int h, double clockMs, const std::function<void()>& render);
};

}  // namespace sarac
