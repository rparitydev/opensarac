// The screen in other sizes than 640x480 (own addition, A314): the 3D scene is drawn at the screen's size, the
// original's 640x480 picture (cockpit, displays, texts, dialogs) on top, scaled to the screen height in the 4:3 middle.
// Which of its pixels belong on top is found by comparison: the scene is scaled down into the 640x480 picture first
// (its base), everything drawn after that changes pixels. Unchanged pixels show the scene at full size.
#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace sarac::screen {

struct Size {
  int w = 640, h = 480;
  bool window = false;  // the window's size, following it
  bool original() const { return !window && w == 640 && h == 480; }
};
// "640x480", "1280x720" (320x240 .. 7680x4320), "window"
std::optional<Size> parse(std::string_view s);
std::string value(const Size& s);  // the opposite of parse: "" for 640x480, "window", "1280x720"
std::string label(const Size& s);  // a line of the list "Bildschirmauflösung" like the original's: "1280X720"
// A316 (own addition): the sizes the graphics options offer after the original stages, unless "Resolutions = .." in
// the user configuration names others
// 854x480 (16:9 with the original's 480 lines) first: the coarse look of 640x480 across a wide screen
inline constexpr std::string_view kOfferedSizes = "854x480, 1280x720, 1600x900, 1920x1080";
std::vector<Size> parseList(std::string_view list);  // separated by commas or spaces; 640x480, window and errors left out

struct Rect {
  int x = 0, y = 0, w = 0, h = 0;
  bool operator==(const Rect&) const = default;
};
Rect fit(int outW, int outH, int w, int h);  // w x h scaled into outW x outH, aspect kept, centred
Rect uiRect(const Rect& scene);              // the 4:3 part of a scene rectangle, centred

// the base: the scene's 4:3 middle in 640x480 (nearest pixel)
void downscale(const uint16_t* scene, int W, int H, uint16_t* fb);
void downscale(const uint8_t* scene, int W, int H, uint8_t* fb);  // the same for an id buffer (A319: city regions)
// the 640x480 picture as ARGB8888: pixels unlike the base opaque, the others clear
void overlay(const uint16_t* fb, const uint16_t* base, uint32_t* argbPixels);
// the whole screen in one W x H picture (screenshots): the scene, the changed pixels of the picture on top
std::vector<uint16_t> compose(const uint16_t* scene, int W, int H, const uint16_t* fb, const uint16_t* base);
// a point of rect (window pixels) in 640x480; false outside
bool toUi(const Rect& ui, float x, float y, int& lx, int& ly);
// the opposite: a point of 640x480 in window pixels (the middle of its pixel)
void fromUi(const Rect& ui, int lx, int ly, float& x, float& y);

// A317 (own addition): the sides beside the 4:3 picture. Without a scene behind it the picture itself fills them:
// shrunk to kBlurW x kBlurH, blurred, darkened, enlarged (smoothly) until it covers the whole output.
inline constexpr int kBlurW = 64, kBlurH = 48;
inline constexpr int kBlurDim = 150;  // brightness of the sides, of 256
void blurred(const uint16_t* fb, uint32_t* small);  // fb 640x480 -> small kBlurW x kBlurH, XRGB8888
struct FRect {
  float x = 0, y = 0, w = 0, h = 0;
};
FRect blurSource(const Rect& out);  // the part of the small picture that covers out (4:3 enlarged to its width/height)
// the whole screen W x H without a scene (screenshots): the blurred sides (small; null: black), fb in the 4:3 middle
std::vector<uint16_t> composeFlat(const uint16_t* fb, int W, int H, const uint32_t* small);

}  // namespace sarac::screen
