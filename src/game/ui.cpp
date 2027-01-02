#include "game/ui.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>

#include "core/vfs.h"

namespace sarac {
namespace {
bool isPlaceholder(const std::string& t) {  // runtime-filled texts in dialogs ("Message12", "Msage20")
  size_t i = 0;
  for (const char* p : {"Message", "Msage"})
    if (t.rfind(p, 0) == 0) i = std::strlen(p);
  if (i == 0 || i >= t.size()) return false;
  for (; i < t.size(); ++i)
    if (t[i] < '0' || t[i] > '9') return false;
  return true;
}
bool isImageButton(char tag) { return tag == 'b' || tag == 'c'; }
bool isButton(char tag) { return tag == 'd' || tag == 's' || tag == 't' || tag == 'b' || tag == 'c' || tag == 'a'; }
bool isLabel(char tag) { return tag == 'g' || tag == 'h' || tag == '{' || tag == '}'; }

uint16_t scale565(uint16_t c, int num, int den) {
  int r = (c >> 11) * num / den, g = ((c >> 5) & 63) * num / den, b = (c & 31) * num / den;
  return uint16_t(std::min(r, 31) << 11 | std::min(g, 63) << 5 | std::min(b, 31));
}
uint16_t rgb565(uint8_t r, uint8_t g, uint8_t b) { return uint16_t((r >> 3) << 11 | (g >> 2) << 5 | (b >> 3)); }
}  // namespace

Ui::Ui(const Vfs& vfs) : vfs_(vfs) {
  fontFiles_ = {{8, "FONTS\\SARAC8A.FAA"},  {9, "FONTS\\FNT_XX09.FNP"}, {12, "FONTS\\FONT_X12.FNP"},
                {13, "FONTS\\ARIAL13.FN2"}, {15, "FONTS\\ALIENFT.FN2"}, {21, "FONTS\\ARIAL21S.FN2"}};
}

const Image* Ui::image(const std::string& name) {
  auto it = images_.find(name);
  if (it != images_.end()) return it->second.get();
  std::unique_ptr<Image> img;
  for (const char* ext : {".CCC", ".CLZ", ""}) {
    const std::string n = name + ext;
    if (auto d = vfs_.read(n)) {
      if (auto i = decodeImage(n, *d)) {
        img = std::make_unique<Image>(std::move(*i));
        break;
      }
    }
  }
  return (images_[name] = std::move(img)).get();
}

// FUN_004937d0: flicks are shared by name. With a 15-bit display (DAT_006350d8) the original loads the "<name>5.fl2"
// twin (FUN_0044d4e0); OpenSARAC draws RGB565 and always takes the named file.
const Flick* Ui::flick(const std::string& name) {
  auto it = flicks_.find(name);
  if (it != flicks_.end()) return it->second.get();
  std::unique_ptr<Flick> f;
  if (auto d = vfs_.read(name))
    if (auto fl = decodeFlick(*d)) f = std::make_unique<Flick>(std::move(*fl));
  return (flicks_[name] = std::move(f)).get();
}

const Image* Ui::mask(const std::string& name) {
  auto it = masks_.find(name);
  if (it != masks_.end()) return it->second.get();
  std::unique_ptr<Image> img;
  for (const char* ext : {".RLE", ".BLZ"}) {
    if (auto d = vfs_.read(name + ext))
      if (auto i = decodeImage(name + ext, *d); i && i->bpp == 1) {
        img = std::make_unique<Image>(std::move(*i));
        break;
      }
  }
  return (masks_[name] = std::move(img)).get();
}

int Ui::maskAt(const DialogView& v, int x, int y) {
  if (x < 0 || y < 0 || x >= kScreenW || y >= kScreenH) return 0;
  if (v.externalMask) return (*v.externalMask)[size_t(y) * kScreenW + x];
  if (v.dlg.mask.empty()) return 0;
  const Image* m = mask(v.dlg.mask);
  const int mx = x - v.dlg.x, my = y - v.dlg.y;
  if (!m || mx < 0 || my < 0 || mx >= m->width || my >= m->height) return 0;
  return m->pixels8[size_t(my) * m->width + mx];
}

bool Ui::maskBox(const DialogView& v, int id, int& x0, int& y0, int* x1, int* y1) {
  if (v.externalMask) {  // rendered id buffer (city CITYR.BBB, FUN_00472850): bounding box like FUN_0040c320
    const std::vector<uint8_t>& m = *v.externalMask;
    if (id <= 0 || m.size() < size_t(kScreenW) * kScreenH) return false;
    int bx0 = kScreenW, by0 = kScreenH, bx1 = -1, by1 = -1;
    for (int y = 0; y < kScreenH; ++y)
      for (int x = 0; x < kScreenW; ++x)
        if (m[size_t(y) * kScreenW + x] == id) {
          bx0 = std::min(bx0, x), by0 = std::min(by0, y), bx1 = std::max(bx1, x), by1 = std::max(by1, y);
        }
    if (bx1 < 0) return false;
    x0 = bx0, y0 = by0;
    if (x1) *x1 = bx1;
    if (y1) *y1 = by1;
    return true;
  }
  if (v.dlg.mask.empty()) return false;
  auto& cache = boxes_[v.dlg.mask];
  if (cache.empty()) {
    const Image* m = mask(v.dlg.mask);
    if (!m) return false;
    for (int y = 0; y < m->height; ++y)
      for (int x = 0; x < m->width; ++x) {
        const int k = m->pixels8[size_t(y) * m->width + x];
        if (!k) continue;
        auto it = cache.find(k);
        if (it == cache.end()) cache[k] = {x, y, x, y};
        else it->second = {std::min(it->second[0], x), std::min(it->second[1], y), std::max(it->second[2], x), std::max(it->second[3], y)};
      }
    cache[0] = {0, 0, 0, 0};
  }
  auto it = cache.find(id);
  if (it == cache.end() || id == 0) return false;
  x0 = v.dlg.x + it->second[0];
  y0 = v.dlg.y + it->second[1];
  if (x1) *x1 = v.dlg.x + it->second[2];
  if (y1) *y1 = v.dlg.y + it->second[3];
  return true;
}

int Ui::textBoxSpacing(const Widget& w) { return w.tag == 'i' && w.fields.size() > 15 ? w.fields[15] : 2; }

int Ui::ScrollBar::upH() const { return up ? up->height : 0; }
int Ui::ScrollBar::downH() const { return down ? down->height : 0; }
int Ui::ScrollBar::thumbH() const { return thumb ? thumb->height : 0; }
int Ui::ScrollBar::width() const {
  return std::max({up ? up->width : 0, down ? down->width : 0, thumb ? thumb->width : 0});
}

int Ui::ScrollBar::thumbCentre() const {  // FUN_0055fd90 (vertical branch, +0x74 = slider height)
  const int lt = trackLen(), h = thumbH();
  int c = hi == lo ? lt : (val - lo) * lt / (hi - lo);
  if (c < h / 2 || val == lo) c = h / 2;
  if (lt - h / 2 < c || (val == hi && lo != hi)) c = lt - (h + 1) / 2;
  return c;
}

int Ui::ScrollBar::valueAt(int py) const {
  const int lt = std::max(1, trackLen());
  const int v = (lt / 2 + (py - trackY()) * (hi - lo)) / lt + lo;  // FUN_00560380
  const int s = std::max(1, step);                                   // FUN_00560410
  if (hi - s / 2 <= v) return hi;
  if (lo + s / 2 < v) return ((s / 2 - lo + v) / s) * s + lo;
  return lo;
}

Ui::ScrollBar::Part Ui::ScrollBar::partAt(int px, int py) const {
  if (px < x || px >= x + width() || py < y || py >= y + len) return None;
  if (py < y + upH()) return Up;
  if (py >= y + len - downH()) return Down;
  const int top = trackY() + thumbCentre() - thumbH() / 2;
  if (py < top) return Above;
  if (py >= top + thumbH()) return Below;
  return Thumb;
}

std::optional<Ui::ScrollBar> Ui::scrollBar(const DialogView& v, int widgetId) {
  for (const Widget& w : v.dlg.widgets) {
    if (w.tag != 'i' || w.id != widgetId || v.hidden.count(w.id) || w.scrollFields.size() < 12 ||
        w.scrollImages.size() < 3 || !w.scrollFields[0])
      continue;  // only vertical scrollers exist in the dialogs
    const Font* f = fontId(w.fontHeight ? w.fontHeight : 13);
    if (!f) return std::nullopt;
    const auto& sf = w.scrollFields;
    const Rect r = widgetRect(v, w);
    const int rows = w.fields.empty() ? 1 : std::max(1, w.fields[0]), sp = textBoxSpacing(w);
    const int boxH = f->height * rows + (rows + 1) * sp;  // FUN_005632d0 in_ECX[6]
    ScrollBar sb;
    sb.id = w.id;
    sb.x = r.x + r.w + sf[10];  // scroller at list x + w (in_ECX[3] + in_ECX[5]), parts inset by the border +0x6C
    sb.y = r.y + sf[10];
    sb.len = sf[5] ? sf[5] : boxH - 2 * sf[10];  // +0x68 = 0 -> FUN_0055f540(height - 2 * border)
    sb.step = std::max(1, sf[3]);
    sb.page = std::max(1, sf[4]);
    sb.periodMs = sf[11];  // +0x30: timer of the parts (FUN_004997a0) -> held event 0x17
    sb.track = rgb565(uint8_t(sf[6]), uint8_t(sf[7]), uint8_t(sf[8]));
    sb.fillTrack = sf[6] || sf[7] || sf[8];
    sb.up = image(w.scrollImages[0] + "1D");
    sb.down = image(w.scrollImages[1] + "1D");
    sb.thumb = image(w.scrollImages[2]);
    const auto lo = v.linesOverride.find(w.id);
    const int n = int(lo != v.linesOverride.end() ? lo->second.size() : w.texts.size());
    sb.hi = std::max(1, n - rows + 1);  // FUN_00563e80: count - visible + 1
    const auto sc = v.lineScroll.find(w.id);
    sb.val = std::clamp((sc != v.lineScroll.end() ? sc->second : 0) + 1, sb.lo, sb.hi);
    return sb;
  }
  return std::nullopt;
}

std::vector<int> Ui::scrollBarIds(const DialogView& v) const {
  std::vector<int> ids;
  for (const Widget& w : v.dlg.widgets)
    if (w.tag == 'i' && !v.hidden.count(w.id) && w.scrollFields.size() >= 12 && w.scrollImages.size() >= 3)
      ids.push_back(w.id);
  return ids;
}

void Ui::setScrollValue(DialogView& v, const ScrollBar& sb, int value) {
  v.lineScroll[sb.id] = std::clamp(value, sb.lo, sb.hi) - 1;
}

int Ui::textBoxRows(const DialogView& v, int widgetId) const {
  for (const Widget& w : v.dlg.widgets)
    if (w.id == widgetId) return w.fields.empty() ? 1 : std::max(1, w.fields[0]);
  return 1;
}

int Ui::textBoxLineAt(const DialogView& v, int widgetId, int x, int y) {
  for (const Widget& w : v.dlg.widgets) {
    if (w.tag != 'i' || w.id != widgetId || v.hidden.count(w.id)) continue;
    const Font* f = fontId(w.fontHeight ? w.fontHeight : 13);  // byte = font id (Fnt_Select, e.g. +0x84 / +0x168)
    if (!f) return -1;
    const Rect r = widgetRect(v, w);
    auto it = v.linesOverride.find(w.id);
    size_t n = it != v.linesOverride.end() ? it->second.size() : w.texts.size();
    int first = 0;
    if (auto sc = v.lineScroll.find(w.id); sc != v.lineScroll.end() || !w.scrollFields.empty()) {
      first = sc != v.lineScroll.end() ? std::max(0, sc->second) : 0;
      const int vis = w.fields.empty() ? int(n) : std::max(1, w.fields[0]);
      n = size_t(std::clamp(int(n) - first, 0, vis));
    }
    // FUN_00566480: row i spans [top + sp + i * (font + sp), top + sp + (i + 1) * (font + sp)), sp = +0x80
    const int sp = textBoxSpacing(w), lh = f->height + sp;
    if (x < r.x || x >= r.x + std::max(r.w, 1) || y < r.y + sp || y >= r.y + sp + int(n) * lh) return -1;
    return first + (y - r.y - sp) / lh;
  }
  return -1;
}

const Font* Ui::font(int height) {
  int best = 21;
  for (const auto& [h, f] : fontFiles_)
    if (std::abs(h - height) < std::abs(best - height)) best = h;
  auto& slot = fonts_[best];
  if (!slot) {
    if (auto d = vfs_.read(fontFiles_[best]))
      if (auto f = decodeFont(fontFiles_[best], *d)) slot = std::make_unique<Font>(std::move(*f));
  }
  return slot.get();
}

// RESOURCE.RS$ (resource script FUN_00426480, names via BFile_GetName): command byte, 'S' = font (id byte + name), 'R' = image
// (name), names = length byte + bytes XOR (length + index). Only the leading S/R records are read here (T/P = other resources).
std::map<int, std::string> parseResourceFonts(const std::vector<uint8_t>& d) {
  std::map<int, std::string> out;
  size_t i = 0;
  auto name = [&](std::string& s) {
    if (i >= d.size()) return false;
    const int n = d[i++];
    if (i + size_t(n) > d.size()) return false;
    s.clear();
    for (int k = 0; k < n; ++k) s += char(d[i + size_t(k)] ^ uint8_t(n + k));
    i += size_t(n);
    return true;
  };
  while (i < d.size()) {
    const char c = char(d[i++]);
    std::string s;
    if (c == 'S') {
      if (i >= d.size()) break;
      const int id = d[i++];
      if (!name(s)) break;
      out[id] = s;
    } else if (c == 'R') {
      if (!name(s)) break;
    } else {
      break;
    }
  }
  return out;
}

const Font* Ui::fontId(int id) {
  if (!fontIdsLoaded_) {
    fontIdsLoaded_ = true;
    if (auto d = vfs_.read("RESOURCE.RS$")) fontIds_ = parseResourceFonts(*d);
  }
  auto it = fontIds_.find(id);
  if (it == fontIds_.end()) return font(21);
  auto& slot = fontsById_[id];
  if (!slot)
    if (auto d = vfs_.read(it->second))
      if (auto f = decodeFont(it->second, *d)) slot = std::make_unique<Font>(std::move(*f));
  return slot ? slot.get() : font(21);
}

void Ui::drawImage(Framebuffer& fb, const Image& img, int x, int y, bool transparentBlack) {
  for (int iy = 0; iy < img.height; ++iy) {
    const int py = y + iy;
    if (py < 0 || py >= kScreenH) continue;
    for (int ix = 0; ix < img.width; ++ix) {
      const int px = x + ix;
      if (px < 0 || px >= kScreenW) continue;
      uint16_t v;
      if (img.bpp == 2) {
        v = img.pixels16[size_t(iy) * img.width + ix];
      } else {
        const uint8_t g = img.pixels8[size_t(iy) * img.width + ix];
        v = uint16_t((g >> 3) << 11 | (g >> 2) << 5 | (g >> 3));
      }
      if (transparentBlack && v == 0) continue;
      fb.px[size_t(py) * kScreenW + px] = v;
    }
  }
}

bool Ui::listClick(DialogView& v, int id, int x, int y) {
  const int line = textBoxLineAt(v, id, x, y);
  if (line < 0) return false;
  v.lineHighlight[id] = line;
  int col = 0;
  for (const Widget& w : v.dlg.widgets)
    if (w.id == id && w.tag == 'i' && w.fields.size() > 16) {
      const Rect r = widgetRect(v, w);
      const int n = w.fields[16];
      auto tab = [&](int i) { return size_t(17 + i) < w.fields.size() ? w.fields[size_t(17 + i)] : 0; };
      if (n > 0 && x >= r.x + tab(n - 1) && x < r.x + r.w) col = n;
      else
        for (int k = 0; k + 1 < n; ++k)
          if (x >= r.x + tab(k) && x < r.x + tab(k + 1)) col = k + 1;
    }
  v.cellCursor[id] = col;
  return true;
}

bool Ui::listKey(DialogView& v, int id, int dik) {
  const Widget* lw = nullptr;
  for (const Widget& w : v.dlg.widgets)
    if (w.id == id && w.tag == 'i') lw = &w;
  if (!lw) return false;
  const auto lo = v.linesOverride.find(id);
  const int count = int(lo != v.linesOverride.end() ? lo->second.size() : lw->texts.size());
  const int vis = lw->fields.empty() ? 1 : std::max(1, lw->fields[0]);
  const int ncols = lw->fields.size() > 16 ? lw->fields[16] : 0;
  int& first = v.lineScroll[id];
  const auto hl = v.lineHighlight.find(id);
  int row = hl != v.lineHighlight.end() ? hl->second + 1 : 0;  // +0x88 (1-based, 0 = none)
  const std::set<int> none;
  const auto csIt = v.cellColumns.find(id);
  const std::set<int>& sel = csIt != v.cellColumns.end() ? csIt->second : none;
  auto set = [&](int r) { v.lineHighlight[id] = r - 1; };
  auto up = [&] {  // FUN_00566cd0
    if (row <= 1) return;
    if (row == first + 1) first = std::max(0, first - 1);
    set(--row);
  };
  auto down = [&] {  // FUN_00566dc0
    if (row == 0 || row == count) return;
    if (row == first + vis) ++first;
    set(++row);
  };
  switch (dik) {
    case 0x48: up(); return true;
    case 0x50: down(); return true;
    case 0x49:  // FUN_00566f20
      if (row == 0) return true;
      if (vis - 1 < row) { row = row - vis + 1; first = std::max(0, first + 1 - vis); }
      else { row = 1; first = 0; }
      set(row);
      return true;
    case 0x51:  // FUN_00566fe0
      if (row == 0 || row == count) return true;
      if (vis - 1 + row < count) {
        row += vis - 1;
        first += vis - 1;
        if (first + vis > count) first = count - vis;
      } else {
        row = count;
        first = count - vis;
      }
      first = std::max(0, first);
      set(row);
      return true;
    case 0x4B: case 0x4D: {
      if (sel.empty()) return false;  // +0x6C = 0
      int& c = v.cellCursor[id];
      if (row == 0 || c == 0) return true;
      if (dik == 0x4B) {
        for (int k = c - 1; k >= 1; --k)
          if (sel.count(k)) { c = k; return true; }
        if (row == 1) return true;
        int k = ncols;
        while (k > 0 && !sel.count(k)) --k;
        c = k;
        up();
      } else {
        for (int k = c + 1; k <= ncols; ++k)
          if (sel.count(k)) { c = k; return true; }
        if (row == count) return true;
        int k = 1;
        while (k <= ncols && !sel.count(k)) ++k;
        c = k;
        down();
      }
      return true;
    }
    default: return false;
  }
}

void Ui::drawCell(Framebuffer& fb, const Font& f, int x, int y, int w, const std::string& s, uint16_t fg, uint16_t fill) {
  // cell filled in `fill`, glyph pixels in `fg` - or, with fg 0 (transparent Font_DrawText), the picture beneath
  if (w <= 0) return;
  std::vector<uint16_t> glyphs(size_t(w) * size_t(f.height), 0);
  f.draw(glyphs.data(), w, f.height, 0, 0, s, 0xFFFF);
  for (int iy = 0; iy < f.height; ++iy)
    for (int ix = 0; ix < w; ++ix) {
      const int px = x + ix, py = y + iy;
      if (px < 0 || py < 0 || px >= kScreenW || py >= kScreenH) continue;
      const bool glyph = glyphs[size_t(iy) * size_t(w) + size_t(ix)] != 0;
      if (!glyph) fb.set(px, py, fill);
      else if (fg) fb.set(px, py, fg);
    }
}

void Ui::drawText(Framebuffer& fb, const Font& f, int x, int y, const std::string& s, uint16_t color) {
  f.draw(fb.data(), kScreenW, kScreenH, x, y, s, color);
}

Ui::Rect Ui::widgetRect(const DialogView& v, const Widget& w) const {
  Rect r{v.dlg.x + w.x, v.dlg.y + w.y, w.w, w.h};
  if (w.x == -1) r.x = v.dlg.x + (v.dlg.w - std::max(r.w, 0)) / 2;
  return r;
}

void Ui::drawDialog(Framebuffer& fb, const DialogView& v, int mouseX, int mouseY, uint32_t timeMs) {
  const int hover = hitTest(v, mouseX, mouseY);
  if (v.externalBackground) {
    std::copy(v.externalBackground->begin(), v.externalBackground->end(), fb.px.begin());
  } else if (!v.dlg.background.empty()) {
    const Image* bg = image(v.dlg.background);
    if (!bg && !v.backgroundFallback.empty()) bg = image(v.backgroundFallback);
    if (bg) drawImage(fb, *bg, v.dlg.x, v.dlg.y, false);
  }
  // Mask region highlight: pixels of the "...P" background variant (e.g. BSPODLP) or brightened.
  const int hotRegion = (hover > 0 && (v.externalMask || !v.dlg.mask.empty())) ? hover : (v.selected > 0 ? v.selected : 0);
  if (hotRegion > 0 && (v.externalMask || !v.dlg.mask.empty())) {
    const Image* pimg = v.dlg.background.empty() ? nullptr : image(v.dlg.background + "P");
    for (int y = 0; y < kScreenH; ++y)
      for (int x = 0; x < kScreenW; ++x) {
        if (maskAt(v, x, y) != hotRegion) continue;
        uint16_t& p = fb.px[size_t(y) * kScreenW + x];
        if (pimg && pimg->bpp == 2 && x - v.dlg.x < pimg->width && y - v.dlg.y < pimg->height && x >= v.dlg.x && y >= v.dlg.y)
          p = pimg->pixels16[size_t(y - v.dlg.y) * pimg->width + (x - v.dlg.x)];
        else
          p = scale565(p, 3, 2) | 0x0841;
      }
  }
  for (const Widget& w : v.dlg.widgets) {
    if (v.hidden.count(w.id)) continue;
    const auto tc = v.textColor.find(w.id);
    const uint16_t col = tc != v.textColor.end() ? tc->second : w.color.to565();
    if (w.tag == 'n' && !w.texts.empty()) {
      if (const Image* img = image(w.texts[0])) drawImage(fb, *img, v.dlg.x + w.x, v.dlg.y + w.y, true);
    } else if (isLabel(w.tag)) {
      const Font* f = fontId(w.fontHeight ? w.fontHeight : 21);  // byte = font id (Fnt_Select FUN_00488fa0)
      if (!f) continue;
      std::string text = w.texts.empty() ? "" : w.texts[0];
      if (auto it = v.textOverride.find(w.id); it != v.textOverride.end()) text = it->second;
      text = substitute(v, text);
      const bool input = (w.tag == 'h' || w.tag == '{' || w.tag == '}');
      if (w.tag == 'g' && w.w > 0 && w.h > 0) {
        // STATIC_TEXT draw FUN_00560e00: a frame colour (fields 7..9, +0x14E..+0x150) draws a 1-pixel frame
        // around the widget, a background (fields 4..6, +0x14B..+0x14D -> +0x158, FUN_00560a00) fills it before the
        // text (FUN_00483700); 0 = none
        auto fld = [&](size_t i) { return i < w.fields.size() ? uint8_t(w.fields[i]) : uint8_t(0); };
        const Rect r = widgetRect(v, w);
        const uint16_t fr = rgb565(fld(7), fld(8), fld(9));
        uint16_t bg = rgb565(fld(4), fld(5), fld(6));
        if (auto it = v.textBg.find(w.id); it != v.textBg.end()) bg = it->second;
        if (fr) {
          for (int ix = r.x - 1; ix <= r.x + r.w; ++ix) { fb.set(ix, r.y - 1, fr); fb.set(ix, r.y + r.h, fr); }
          for (int iy = r.y - 1; iy <= r.y + r.h; ++iy) { fb.set(r.x - 1, iy, fr); fb.set(r.x + r.w, iy, fr); }
        }
        if (bg)
          for (int iy = r.y; iy < r.y + r.h; ++iy)
            for (int ix = r.x; ix < r.x + r.w; ++ix) fb.set(ix, iy, bg);
      }
      if (input && v.focusInput == w.id && (timeMs / 400) % 2) text += '_';
      const int tw = f->textWidth(text);
      int x = v.dlg.x + w.x;
      if (w.x == -1) x = v.dlg.x + (v.dlg.w - (w.w > 0 ? w.w : tw)) / 2 + (w.w > 0 ? (w.w - tw) / 2 : 0);
      const int y = v.dlg.y + w.y + std::max(0, (w.h - f->height) / 2);
      if (input) {  // input field frame
        Rect r = widgetRect(v, w);
        const uint16_t frame = scale565(col, 1, 2);
        for (int ix = r.x; ix < r.x + r.w; ++ix)
          if (ix >= 0 && ix < kScreenW && r.y + r.h - 1 < kScreenH) fb.px[size_t(r.y + r.h - 1) * kScreenW + ix] = frame;
        x = r.x + 4;
      }
      drawText(fb, *f, x, y, text, col);
    } else if (isImageButton(w.tag) && !w.texts.empty()) {
      // FUN_0055d0e0: "1D" normally, "1P" while pressed (+0x34, or the chosen entry); no hover picture
      const bool hot = (v.pressed == w.id) || (v.selected == w.id) || v.down.count(w.id);
      // locked (FUN_004f4850 -> FUN_004eb410): the plain "<name>1" picture over the button (e.g. dlg\buysell\upgrad1)
      const Image* img = v.disabled.count(w.id) ? image(w.texts[0] + "1") : image(w.texts[0] + (hot ? "1P" : "1D"));
      if (auto ov = v.imageOverride.find(w.id); ov != v.imageOverride.end()) img = image(ov->second);
      if (!img) img = image(w.texts[0] + "1D");
      if (!img) img = image(w.texts[0]);
      int x = v.dlg.x + w.x, y = v.dlg.y + w.y;
      if ((w.x < 0 || w.y < 0) && !maskBox(v, w.id, x, y)) continue;
      if (img) drawImage(fb, *img, x, y, true);
    } else if (isButton(w.tag) && !w.texts.empty()) {
      const Font* f = fontId(w.fontHeight ? w.fontHeight : 21);  // byte = font id (Fnt_Select FUN_00488fa0)
      if (!f) continue;
      Rect r = widgetRect(v, w);
      if (w.tag == 'd' || w.tag == 's' || w.tag == 't') {
        // TEXT_BUTTON draw FUN_0055e0a0 (all dialog text buttons are type 1 TBT_SIMPLE with background 0):
        // background darkened by 4 * effect per 8-bit channel (+0x54, FUN_00484e80 -> FUN_0047bd00 / FUN_0049ad50),
        // a 3D frame of +0x48 pixels (FUN_00483970: top/left light, bottom/right dark, swapped while pressed;
        // DAT_005dfd3e.. = (255,255,255) / (128,128,128)), text centred in the inner area. No hover highlight.
        auto fld = [&](size_t i) { return i < w.fields.size() ? w.fields[i] : 0; };
        const int b = fld(2), dark = fld(3) * 4;
        const bool down = v.pressed == w.id || v.selected == w.id;
        const uint16_t bg = rgb565(uint8_t(fld(7)), uint8_t(fld(8)), uint8_t(fld(9)));
        for (int iy = std::max(0, r.y); iy < std::min(kScreenH, r.y + r.h); ++iy)
          for (int ix = std::max(0, r.x); ix < std::min(kScreenW, r.x + r.w); ++ix) {
            uint16_t& p = fb.px[size_t(iy) * kScreenW + ix];
            if (bg) {  // FUN_00483700 fill of the inner area
              if (ix >= r.x + b && ix < r.x + r.w - b && iy >= r.y + b && iy < r.y + r.h - b) p = bg;
            } else if (dark > 0) {
              const int r8 = std::max(0, ((p >> 11) << 3) - dark), g8 = std::max(0, (((p >> 5) & 63) << 2) - dark),
                        b8 = std::max(0, ((p & 31) << 3) - dark);
              p = rgb565(uint8_t(r8), uint8_t(g8), uint8_t(b8));
            }
          }
        const uint16_t light = 0xFFFF, shade = rgb565(128, 128, 128);
        for (int i = 0; i < b; ++i) {
          const uint16_t tl = down ? shade : light, br = down ? light : shade;
          for (int ix = r.x + i; ix < r.x + r.w - i; ++ix) { fb.set(ix, r.y + i, tl); fb.set(ix, r.y + r.h - 1 - i, br); }
          for (int iy = r.y + i; iy < r.y + r.h - i; ++iy) { fb.set(r.x + i, iy, tl); fb.set(r.x + r.w - 1 - i, iy, br); }
        }
        const std::string& text = w.texts[0];
        const int tw = f->textWidth(text), inner = r.w - 2 * b;
        const int tx = r.x + b + (tw > inner ? 0 : (inner - tw) / 2);
        drawText(fb, *f, tx, r.y + (r.h - f->height) / 2, text, col);
        continue;
      }
      // remaining tag 'a' (FUN_0055c1a0 base button): reads no texts after the header, so it never gets here; it is a
      // mask area without drawing of its own
    } else if (w.tag == 'i') {
      const Font* f = fontId(w.fontHeight ? w.fontHeight : 13);  // byte = font id (Fnt_Select, e.g. +0x84 / +0x168)
      if (!f) continue;
      Rect r = widgetRect(v, w);
      const int sp = textBoxSpacing(w);  // +0x80 (FUN_005632d0 in_ECX[0x20]): gap above every row
      int y = r.y + sp;
      auto lo = v.linesOverride.find(w.id);
      const std::vector<std::string>& lines = lo != v.linesOverride.end() ? lo->second : w.texts;
      auto hl = v.lineHighlight.find(w.id);
      auto lc = v.lineColor.find(w.id);
      int li = 0, first = 0, last = int(lines.size());
      if (auto sc = v.lineScroll.find(w.id); sc != v.lineScroll.end() || !w.scrollFields.empty()) {
        first = sc != v.lineScroll.end() ? std::max(0, sc->second) : 0;
        last = std::min(last, first + (w.fields.empty() ? last : std::max(1, w.fields[0])));
      }
      // FUN_00564d50 / FUN_005659c0: a row has text (+0x18), background (+0x1B) and selected colour (+0x1E), by
      // default (FUN_00563e80) the list's text colour +0x48 (fields 3..5), background +0x4B (fields 6..8) and again the
      // text colour. A row is font height tall; it starts as its background - or as the picture beneath (+0x98) when
      // the list background is black. Texts go through Font_DrawText(text, fg, bg, transparent = fg == 0 || bg == 0)
      // per cell (tab stops +0x64, the last cell to the list width) and are cut to the cell width. The selected row
      // (+0x24) swaps the colours (fg = row background, bg = text colour) and fills each cell in its bg, so black
      // glyphs leave the picture beneath visible; the column cursor +0xA4 (selectable columns +0x6C, FUN_00563dd0)
      // of the selected row uses the cursor colour +0x54 as bg instead
      const uint8_t br = uint8_t(w.fields.size() > 6 ? w.fields[6] : 0), bgG = uint8_t(w.fields.size() > 7 ? w.fields[7] : 0),
                    bb = uint8_t(w.fields.size() > 8 ? w.fields[8] : 0);
      const bool fillRows = br || bgG || bb;
      const uint16_t bg = rgb565(br, bgG, bb);
      const auto cc = v.cellCursor.find(w.id);
      const auto cs = v.cellColumns.find(w.id);
      if (fillRows) {  // FUN_00564d50: gaps (+0x80) and rows without a line are filled with the background too
        const int rows = w.fields.empty() ? int(lines.size()) : std::max(1, w.fields[0]);
        const int boxH = f->height * rows + (rows + 1) * sp;
        for (int iy = r.y; iy < r.y + boxH; ++iy)
          for (int ix = r.x; ix < r.x + r.w; ++ix) fb.set(ix, iy, bg);
      }
      for (const std::string& line : lines) {
        if (li < first || li >= last) { ++li; continue; }
        const int idx = li++;  // row number (counted for every row, also without a highlighted one)
        uint16_t c = col;
        if (lc != v.lineColor.end())
          if (auto it = lc->second.find(idx); it != lc->second.end()) c = it->second;
        const bool lit = hl != v.lineHighlight.end() && hl->second == idx;
        if (isPlaceholder(line)) { y += f->height + sp; continue; }
        const bool cols = line.find('\t') != std::string::npos && w.fields.size() > 16;
        const int n = cols ? w.fields[16] : 1;
        size_t start = 0;
        for (int k = 0; start <= line.size(); ++k) {
          const size_t e = cols ? line.find('\t', start) : std::string::npos;
          std::string cell = line.substr(start, e == std::string::npos ? std::string::npos : e - start);
          if (!cols) cell = substitute(v, cell);
          auto tabAt = [&](int i) { return cols && i < n && size_t(17 + i) < w.fields.size() ? w.fields[size_t(17 + i)] : 0; };
          const int x0 = r.x + tabAt(k), x1 = cols && k + 1 < n ? r.x + tabAt(k + 1) : r.x + r.w;
          while (!cell.empty() && f->textWidth(cell) > x1 - x0) cell.pop_back();  // cut to the cell width
          if (lit) {
            const bool cursor = cc != v.cellCursor.end() && cc->second == k + 1 && cs != v.cellColumns.end() &&
                                cs->second.count(k + 1);
            drawCell(fb, *f, x0, y, x1 - x0, cell, fillRows ? bg : 0, cursor ? v.cellCursorColour : c);
          } else if (!cell.empty()) {
            drawText(fb, *f, x0, y, cell, c);
          }
          if (e == std::string::npos) break;
          start = e + 1;
        }
        y += f->height + sp;
      }
      if (const auto sb = scrollBar(v, w.id)) {  // FUN_0055fd90: tracks in +0x48.., arrows, slider
        const int tw = sb->width(), tc = sb->thumbCentre(), th = sb->thumbH();
        if (sb->fillTrack)
          for (int iy = sb->trackY(); iy < sb->trackY() + sb->trackLen(); ++iy)
            for (int ix = sb->x; ix < sb->x + tw; ++ix) fb.set(ix, iy, sb->track);
        auto arrow = [&](const Image* img, const std::string& name, ScrollBar::Part part, int ay) {
          const Image* p = v.scrollPressedId == w.id && v.scrollPressedPart == part ? image(name + "1P") : nullptr;
          if (p || img) drawImage(fb, p ? *p : *img, sb->x, ay, true);
        };
        arrow(sb->up, w.scrollImages[0], ScrollBar::Up, sb->y);
        arrow(sb->down, w.scrollImages[1], ScrollBar::Down, sb->y + sb->len - sb->downH());
        if (sb->thumb) drawImage(fb, *sb->thumb, sb->x, sb->trackY() + tc - th / 2, true);
      }
    }
  }
  for (const Widget& w : v.dlg.widgets) {  // check boxes (FUN_00567c40): 16x16 frame, cross when on (+0x4C)
    const auto ck = v.checks.find(w.id);
    if (w.tag != 'k' || ck == v.checks.end() || v.hidden.count(w.id)) continue;
    const auto tc = v.textColor.find(w.id);  // FUN_005684b0 (e.g. PERIPH: grey (150,150,150) without the device)
    const uint16_t c = tc != v.textColor.end() ? tc->second : uint16_t(0x07E0);
    for (int k = 0; k < 16; ++k) {
      fb.set(w.x + k, w.y, c); fb.set(w.x + k, w.y + 15, c);
      fb.set(w.x, w.y + k, c); fb.set(w.x + 15, w.y + k, c);
      if (ck->second && k > 2 && k < 13) { fb.set(w.x + k, w.y + k, c); fb.set(w.x + 15 - k, w.y + k, c); }
    }
  }
  for (const auto& [rid, iconName] : v.regionIcons) {  // e.g. cargo bay contents
    int x0, y0, x1, y1;
    const Image* ic = image(iconName);
    if (ic && maskBox(v, rid, x0, y0, &x1, &y1))
      drawImage(fb, *ic, (x0 + x1 - ic->width) / 2, (y0 + y1 - ic->height) / 2, true);
  }
  for (const auto& [rids, iconName] : v.spanIcons) {  // multi-bay goods (game/cargo.h)
    int bx0 = 1 << 30, by0 = 1 << 30, bx1 = -1, by1 = -1;
    for (int rid : rids) {
      int x0, y0, x1, y1;
      if (!maskBox(v, rid, x0, y0, &x1, &y1)) continue;
      bx0 = std::min(bx0, x0); by0 = std::min(by0, y0); bx1 = std::max(bx1, x1); by1 = std::max(by1, y1);
    }
    if (const Image* ic = image(iconName); ic && bx1 >= 0)
      drawImage(fb, *ic, (bx0 + bx1 - ic->width) / 2, (by0 + by1 - ic->height) / 2, true);  // as regionIcons
  }
  for (const auto& [wid, iconName] : v.widgetIcons) {  // picture centred in a widget (FUN_004eb390 with param 0)
    const Image* ic = image(iconName);
    if (!ic || v.hidden.count(wid)) continue;
    for (const Widget& w : v.dlg.widgets)
      if (w.id == wid) {
        const Rect r = widgetRect(v, w);
        drawImage(fb, *ic, r.x + (r.w - ic->width) / 2, r.y + (r.h - ic->height) / 2, true);
        break;
      }
  }
  for (const DialogView::Marker& mk : v.markers) {  // FUN_004eb390(0, .., cells): widget box = mask region box
    int x0, y0, x1, y1;
    const Image* img = image(mk.image);
    if (!img || !maskBox(v, mk.region, x0, y0, &x1, &y1)) continue;
    const int ww = x1 - x0 + 1, wh = y1 - y0 + 1;  // +0x14 / +0x18 = (max - min) + 1 (FUN_0055bdc0)
    drawImage(fb, *img, x0 + (ww * mk.cells - img->width) / 2, y0 + (wh * mk.cells - img->height) / 2, true);
  }
  // Animated titles (tag 'l': name, x, y, ms per frame, 0; FUN_00430d20, ring mode +0x20 = 1). The full dialog draw
  // FUN_004334d0 steps every one once (FUN_00430da0(30000)), the dialog loop FUN_00434760 adds the frame time
  // (FUN_00430da0(DAT_00640e70)) and steps when it reaches the interval, then resets it to 0; each step copies the
  // canvas opaquely to the screen position (x, y) (FUN_0045de00 -> FUN_00577517, rep movsw per row).
  for (size_t i = 0; i < v.dlg.widgets.size(); ++i) {
    const Widget& w = v.dlg.widgets[i];
    if (w.tag != 'l' || w.texts.empty() || w.fields.size() < 3) continue;
    if (w.fields.size() > 3 && v.hiddenFlicks.count(w.fields[3])) continue;
    DialogView::FlickRun& run = v.flicks[i];
    if (!run.player) {
      const Flick* fl = flick(w.texts[0]);
      if (!fl) continue;
      run.player = std::make_shared<FlickPlayer>(fl);
      run.player->step();  // opening = full draw
      run.lastMs = timeMs;
    }
    run.accMs += timeMs - run.lastMs;
    run.lastMs = timeMs;
    if (run.accMs >= uint32_t(std::max(0, w.fields[2]))) {
      run.player->step();
      run.accMs = 0;
    }
    const FlickPlayer& pl = *run.player;
    const int fw = pl.flick->width, fh = pl.flick->height;
    for (int y = 0; y < fh; ++y)
      for (int x = 0; x < fw; ++x) fb.set(w.fields[0] + x, w.fields[1] + y, pl.canvas[size_t(y) * fw + x]);
  }
}

std::string Ui::substitute(const DialogView& v, std::string s) {
  for (const auto& [k, val] : v.vars) {
    for (size_t p = s.find(k); p != std::string::npos; p = s.find(k, p + val.size())) s.replace(p, k.size(), val);
  }
  return s;
}

int Ui::hitTest(const DialogView& v, int mx, int my) {
  // Original dispatch (FUN_00434760): first the mask id under the mouse (FUN_004344d0) goes to the first visible
  // element with that id; otherwise FUN_0055c0d0 walks the child list in file order (Dlg_ParseTags appends,
  // FUN_00425630) and the first visible, enabled element without a mask region (+0x2C) whose rectangle contains the
  // point (vtable +8 = FUN_0055bf10) receives the event - also non-clickable elements (base handler FUN_0055bf00
  // returns 0), which then swallow the click.
  if (const int m = maskAt(v, mx, my); m > 0) {
    for (const Widget& w : v.dlg.widgets)
      if (w.id == m && !v.hidden.count(w.id)) return m;
    if (v.externalMask) return m;
  }
  for (const Widget& w : v.dlg.widgets) {
    if (v.hidden.count(w.id) || v.disabled.count(w.id)) continue;  // only visible, enabled elements (vtable +0x18)
    if (w.tag == 'a' || (isImageButton(w.tag) && w.x < 0)) continue;  // mask elements (+0x2C)
    Rect r{};
    if ((isImageButton(w.tag) || w.tag == 'n') && !w.texts.empty()) {  // size from the picture
      const Image* img = isImageButton(w.tag) ? image(w.texts[0] + "1D") : nullptr;
      if (!img) img = image(w.texts[0]);
      if (!img) continue;
      r = {v.dlg.x + w.x, v.dlg.y + w.y, img->width, img->height};
    } else {
      r = widgetRect(v, w);
    }
    if (mx < r.x || my < r.y || mx >= r.x + r.w || my >= r.y + r.h) continue;
    // input fields (h / { / }, vtable 0x59a87c: FUN_00561a80 forwards the press, editing starts with 0x18) are hit too
    const bool clickable = w.tag == 'n' || w.tag == 'h' || w.tag == '{' || w.tag == '}' || (isButton(w.tag) && !w.texts.empty());
    return clickable ? w.id : -1;
  }
  return -1;
}

// FUN_00503510: words while they fit, the first word of a row cut to the characters that fit (as in flow_money.cpp, flow_radio.cpp)
std::vector<std::string> wrapRows(const Font& f, std::string rest, int w) {
  std::vector<std::string> rows;
  while (true) {
    const size_t p = rest.find_first_not_of(' ');
    if (p == std::string::npos) break;
    rest = rest.substr(p);
    std::string line;
    bool first = true;
    while (!rest.empty()) {
      const size_t e = rest.find(' ');
      const std::string word = rest.substr(0, e);
      if (first) {
        std::string fit;
        for (char c : word) {
          if (f.textWidth(fit + c) > w) break;
          fit += c;
        }
        if (fit.empty() && !word.empty()) fit = word.substr(0, 1);
        if (fit.size() < word.size()) { rest = rest.substr(fit.size()); line = fit; break; }
        line = word;
        first = false;
      } else {
        if (f.textWidth(line + " " + word) > w) break;
        line += " " + word;
      }
      rest = e == std::string::npos ? std::string() : rest.substr(e + 1);  // the blank after the word
    }
    rows.push_back(line);
  }
  return rows;
}

int listRefreshTop(int oldTop, int oldRows, int newRows, int visible) {
  visible = std::max(visible, 1);
  auto scrollTo = [&](int p) {  // FUN_00564cb0
    if (p < 0) return 0;
    if (newRows - 1 < p && newRows != 0) return newRows - 1;
    if (visible < newRows && newRows < visible + p) return newRows - visible;
    return p;
  };
  if (oldTop == std::max(0, oldRows - visible)) return newRows <= visible ? 0 : scrollTo(newRows - 1);  // FUN_00566400
  return scrollTo(oldTop);
}

}  // namespace sarac
