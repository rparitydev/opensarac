// Dialog rendering and hit testing on a 640x480 RGB565 framebuffer (SDL-free).
// Visual details of buttons are an approximation (see docs/gameplay/21_options_ui.md).
#pragma once
#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "core/dialog.h"
#include "core/font.h"
#include "core/image.h"

namespace sarac {
class Vfs;

constexpr int kScreenW = 640, kScreenH = 480;

struct Framebuffer {
  std::vector<uint16_t> px = std::vector<uint16_t>(size_t(kScreenW) * kScreenH, 0);
  uint16_t* data() { return px.data(); }
  void clear(uint16_t c = 0) { std::fill(px.begin(), px.end(), c); }
  void set(int x, int y, uint16_t c) { if (x >= 0 && y >= 0 && x < kScreenW && y < kScreenH) px[size_t(y) * kScreenW + x] = c; }
};

// A dialog instance with runtime state (visibility, overridden texts, input).
struct DialogView {
  Dialog dlg;
  std::set<int> hidden;                 // widget ids not drawn / not clickable
  std::set<int> disabled;               // locked image buttons: drawn with the plain "<name>1" picture (FUN_004eb410)
  std::map<int, std::string> textOverride;  // id -> replaced label text
  std::map<int, uint16_t> textColor;        // id -> RGB565 label colour instead of the DLG colour (+0x4C..+0x4E)
  // id -> RGB565 background of a STATIC_TEXT instead of the DLG one (FUN_00560a00: +0x14B..+0x14D -> +0x158; 0 = none)
  std::map<int, uint16_t> textBg;
  int selected = -1;                    // highlighted button id (e.g. chosen city); text buttons: drawn pressed
  int pressed = -1;                     // button under the held mouse button (TEXT_BUTTON +0x34, FUN_0055df40)
  std::set<int> down;                   // buttons held down by the program (+0x34, e.g. the PROXI lamp 398)
  int focusInput = -1;                  // id of text input with keyboard focus
  std::map<std::string, std::string> vars;  // "[st_playername]" -> value (FUN_004c7e00)
  std::string backgroundFallback;       // used when the background is generated at runtime
  const std::vector<uint16_t>* externalBackground = nullptr;  // 640x480 RGB565 (e.g. rendered city)
  const std::vector<uint8_t>* externalMask = nullptr;         // 640x480 ids (overrides dlg.mask)
  std::map<int, std::vector<std::string>> linesOverride;  // text box id -> lines
  std::map<int, int> lineHighlight;                       // text box id -> highlighted line
  std::map<int, std::map<int, uint16_t>> lineColor;       // text box id -> line -> RGB565 (FUN_005648f0)
  // opt-in line window: text box id -> first shown line; at most fields[0] lines are drawn (list scroll position
  // +0x78 / visible count +0x7C of the original LIST_BOX); textBoxLineAt then returns absolute line numbers
  std::map<int, int> lineScroll;
  int scrollPressedId = 0, scrollPressedPart = 0;  // held scroller part (arrow drawn with its "1P" picture)
  // LIST_BOX column cursor (+0xA4, 1-based) on the highlighted row, selectable columns (+0x6C, FUN_00563dd0) and the
  // cursor colour +0x54
  std::map<int, int> cellCursor;
  std::map<int, std::set<int>> cellColumns;
  uint16_t cellCursorColour = 0xC618;  // (192, 192, 192)
  std::map<int, bool> checks;  // CHECK_BOX ('k') id -> on: frame + cross (FUN_00567c40), drawn unless hidden
  std::map<int, std::string> regionIcons;                 // mask region id -> image drawn centred in it
  std::map<int, std::string> widgetIcons;                 // widget id -> image centred in its rectangle (FUN_004eb410)
  std::map<int, std::string> imageOverride;  // image button id -> picture (GRAPH_BUTTON state, e.g. CHAT\SUB\SWITCH0n)
  std::set<int> hiddenFlicks;                // animated titles ('l') by their number (4th field, FUN_00434390)
  std::vector<std::pair<std::vector<int>, std::string>> spanIcons;  // image centred on the union of regions
  // selection marks (FUN_004f49f0 / FUN_005070f0 -> FUN_004eb410 -> FUN_004eb390 with parameter 0): image centred on
  // cells x cells of the mask region's box from its top-left, e.g. OBJECT\ICO\GALKA (selected device, cells = height
  // of its shape, vtable +0xD4) or OBJECT\ICO\BAKSIK (selected empty field, 1)
  struct Marker { int region = 0, cells = 1; std::string image; };
  std::vector<Marker> markers;
  // animated titles (tag 'l', FUN_00430d20): player per widget index and the time collected since the last frame
  // (+0x20); runtime state of the drawing, hence mutable (a new view starts the animation anew)
  struct FlickRun { std::shared_ptr<FlickPlayer> player; uint32_t lastMs = 0, accMs = 0; };
  mutable std::map<size_t, FlickRun> flicks;
};

// RESOURCE.RS$ font table: id -> file name (FONTS\\...)
std::map<int, std::string> parseResourceFonts(const std::vector<uint8_t>& data);

class Ui {
 public:
  explicit Ui(const Vfs& vfs);

  const Image* image(const std::string& nameWithoutExt);  // tries .CCC, .CLZ (cached)
  void setImage(const std::string& name, Image img) { images_[name] = std::make_unique<Image>(std::move(img)); }  // FUN_00493780
  const Font* font(int height);                          // nearest available font
  // Font by original font id (RESOURCE.RS$ records 'S' id name, Fnt_Define/Fnt_Select FUN_00488fa0)
  const Font* fontId(int id);
  const Image* mask(const std::string& name);            // 8-bit region mask (.RLE/.BLZ)
  const Flick* flick(const std::string& name);           // animated title *.FL2 (cached, FUN_004937d0)
  int maskAt(const DialogView& v, int x, int y);         // region id under (x,y) or 0
  bool maskBox(const DialogView& v, int id, int& x0, int& y0, int* x1 = nullptr, int* y1 = nullptr);
  int textBoxLineAt(const DialogView& v, int widgetId, int x, int y);  // -1 if outside
  int textBoxRows(const DialogView& v, int widgetId) const;            // visible lines (field 0, list +0x7C)
  static int textBoxSpacing(const Widget& w);  // row gap +0x80 (field 15 of the text box)
  // embedded scroller of a text box (FUN_0055ef30, vertical): right of the box (x + w), length = box height
  // (font * rows + (rows + 1) * gap) - 2 * border; value 1..max(1, lines - rows + 1) = first shown line + 1
  struct ScrollBar {
    enum Part { None = 0, Up = 1, Down = 2, Thumb = 3, Above = 4, Below = 5 };
    int id = 0, x = 0, y = 0, len = 0, lo = 1, hi = 1, val = 1, step = 1, page = 1, periodMs = 0;
    const Image *up = nullptr, *down = nullptr, *thumb = nullptr;
    uint16_t track = 0;
    bool fillTrack = false;
    int upH() const;
    int downH() const;
    int thumbH() const;
    int width() const;
    int trackY() const { return y + upH(); }
    int trackLen() const { return len - upH() - downH(); }
    int thumbCentre() const;           // FUN_0055fd90
    int valueAt(int py) const;         // FUN_00560380 + snap FUN_00560410
    Part partAt(int px, int py) const;
  };
  std::optional<ScrollBar> scrollBar(const DialogView& v, int widgetId);
  std::vector<int> scrollBarIds(const DialogView& v) const;
  static void setScrollValue(DialogView& v, const ScrollBar& sb, int value);  // list first = value - 1 (FUN_00564cb0)

  void drawImage(Framebuffer& fb, const Image& img, int x, int y, bool transparentBlack);
  void drawText(Framebuffer& fb, const Font& f, int x, int y, const std::string& s, uint16_t color);
  void drawCell(Framebuffer& fb, const Font& f, int x, int y, int w, const std::string& s, uint16_t fg, uint16_t fill);
  // LIST_BOX FUN_00566480 on a text box (row cursor = lineHighlight, 0-based; column cursor = cellCursor, 1-based):
  // click -> row + column by the tab stops (0 left of the first); keys (DIK codes) Up 0x48 / Down 0x50 / PgUp 0x49 /
  // PgDn 0x51 move the row and keep it visible (lineScroll), Left 0x4B / Right 0x4D the column cursor over the
  // selectable columns, wrapping to the previous / next row. Other keys: false (event 0x16 to the dialog)
  bool listClick(DialogView& v, int id, int x, int y);
  bool listKey(DialogView& v, int id, int dik);
  void drawDialog(Framebuffer& fb, const DialogView& v, int mouseX, int mouseY, uint32_t timeMs);
  // Returns id of a clickable widget (button) under the cursor, or -1.
  int hitTest(const DialogView& v, int mx, int my);
  static std::string substitute(const DialogView& v, std::string s);
  struct Rect { int x, y, w, h; };
  Rect widgetRect(const DialogView& v, const Widget& w) const;  // screen rectangle (x -1 = centred)

 private:
  std::map<std::string, std::map<int, std::array<int, 4>>> boxes_;
  const Vfs& vfs_;
  std::map<std::string, std::unique_ptr<Image>> images_, masks_;
  std::map<std::string, std::unique_ptr<Flick>> flicks_;
  std::map<int, std::unique_ptr<Font>> fonts_;
  std::map<int, std::string> fontFiles_;
  std::map<int, std::string> fontIds_;  // RESOURCE.RS$ font table (loaded on first use)
  std::map<int, std::unique_ptr<Font>> fontsById_;
  bool fontIdsLoaded_ = false;
};

// FUN_00503510: rows of a text wrapped to w pixels (words; a word wider than the row is cut, blanks between words
// are dropped at the row ends)
std::vector<std::string> wrapRows(const Font& f, std::string rest, int w);

// First shown row of a LIST_BOX filled anew (FUN_004e6820 around FUN_00564400): the scroller at its end (+0x5C == +0x4C,
// i.e. top == max(0, old rows - visible); the scroller range is max(1, rows - visible + 1), FUN_005640d0) -> to the end
// (FUN_00566400: rows <= visible -> 0, else FUN_00564cb0(rows - 1)); otherwise the old reading position +0x78 is kept
// (FUN_00564cb0(top): beyond the last row -> last row; a window reaching past the end -> rows - visible)
int listRefreshTop(int oldTop, int oldRows, int newRows, int visible);

}  // namespace sarac
