// On-screen display of the cockpit views (CABIN\ONSCREEN.GX$, loader FUN_0043eb90, values FUN_0043f510;
// docs/gameplay/16_cockpit_hud_sonar.md). "OnScreenDisplay n", then n lines "[e] <Type> x y ...": e = also shown in the escape capsule
// (+0x1C, FUN_0043be60), Text x y Left|Right|Left2|Right2 <label> <value>, HorzScale / RHorzScale / VertScale /
// RVertScale x y w h n (n segments w x h, 1 px gap; "R" = RED_..._SCALE_ON_SCREEN, see drawHudElement),
// Compass x y w h, Anglemeter x y w h, GunHyroscope x y w h, GunSight, Hyroscope,
// Emergency x y <text>. Texts: font 2 (FONTS\FNT_XX09.FNP, RESOURCE.RS$), colour (0,200,0), blinking (+0x148):
// 500 ms every second in the second colour (FUN_0043be60).
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace sarac {
class Vfs;

struct HudElement {
  enum Type { Text, HorzScale, RHorzScale, VertScale, RVertScale, Compass, Anglemeter, GunHyroscope, GunSight,
              Hyroscope, Emergency, Unknown };
  Type type = Unknown;
  bool capsule = false;    // "e" prefix
  int x = 0, y = 0, w = 0, h = 0, n = 0;
  int align = 0;           // 0 Left, 1 Right, 2 Left2, 3 Right2
  std::string label, value;
  // runtime values (FUN_0043f510)
  int pct = 0;             // scales: +0x34 (-100..100)
  double angle = 0;        // Compass: heading, Anglemeter: pitch, GunHyroscope: roll (degrees)
  int marks[2] = {0, 0};   // Anglemeter: player +0x334 / +0x338 (PitchAngle min / max, 0x1000 = 45 deg)
  bool blink = false;      // +0x148
  uint16_t color = 0, blinkColor = 0;  // +0x14C / +0x14E (RGB565)
  bool visible = true;
};

std::vector<HudElement> loadOnScreen(const Vfs& vfs);
struct Framebuffer;
struct Font;
class Ui;
// Draws one element like its class' vtable +4 (texts FUN_0043be60, scales FUN_0043c650 / FUN_0043c910 /
// FUN_0043cd00 / FUN_0043cf80, COMPASS FUN_0043dcf0, ANGLEMETER FUN_0043e1e0, GUN_HYROSCOPE FUN_0043d990); f = font 2
void drawHudElement(Framebuffer& fb, Ui& ui, const Font& f, const HudElement& e, bool blinkPhase);
// The elements laid out in the 3D window (vtable +0 of each class, called by FUN_0043f4d0 when the window y
// DAT_0063972a changes): full screen (y 0) unchanged; else positions x * W / 640, y * H / 480 inside the window, sizes
// scaled per class and pulled back when they would leave it (FUN_0043bc90 / FUN_0043c180 / FUN_0043c430 texts,
// FUN_0043c580 / FUN_0043cc30 scales, FUN_0043dbe0 compass, FUN_0043e0c0 anglemeter, FUN_0043d890 gun gyroscope,
// FUN_0043e8d0 emergency). small = window y > 40 (sizes 3..1): texts in font 3 (FONTS\FNT_XX08.FNP) - `f` is the font
// to draw with (font 2 or 3), `f2` font 2 for the left-aligned widths (+0x14 / +0x18).
std::vector<HudElement> layoutOnScreen(const std::vector<HudElement>& in, const Font& f, const Font& f2, int vx, int vy,
                                       int vw, int vh);
constexpr uint16_t rgb565(int r, int g, int b) { return uint16_t((r >> 3) << 11 | (g >> 2) << 5 | (b >> 3)); }

}  // namespace sarac
