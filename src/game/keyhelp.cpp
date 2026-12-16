#include "game/keyhelp.h"
#include "core/portable.h"

#include <algorithm>
#include <vector>

#include "core/catalog.h"
#include "game/keymap.h"

namespace sarac {

namespace {
uint16_t rgb(int r, int g, int b) { return uint16_t((r >> 3) << 11 | (g >> 2) << 5 | (b >> 3)); }
void fill(Framebuffer& fb, int x, int y, int w, int h, uint16_t c) {
  for (int yy = y; yy < y + h; ++yy)
    for (int xx = x; xx < x + w; ++xx) fb.set(xx, yy, c);
}
}  // namespace

void KeyHelp::draw(Framebuffer& fb, Ui& ui, const Keymap& keys, const Catalog& cat, int dir, bool combat) {
  const int W = kScreenW, H = kScreenH, half = W / 2;  // DAT_005fe930 / DAT_005fe950 / DAT_005fe944
  const uint16_t cyan = rgb(16, 252, 220), grey = rgb(127, 127, 127);  // FUN_00426ec0: (0x7F, 0x7F, 0x7F)
  // FUN_00460c74: screen in grey (FUN_00483b10), frame 2 px (FUN_00483970), title text 90 in font 13 centred at y 4
  fb.clear(grey);
  fill(fb, 0, 0, W, 2, cyan);
  fill(fb, 0, H - 2, W, 2, cyan);
  fill(fb, 0, 0, 2, H, cyan);
  fill(fb, W - 2, 0, 2, H, cyan);
  const Font* f13 = ui.fontId(13);
  const Font* f2 = ui.fontId(2);
  if (!f13 || !f2) return;
  const std::string title = cat.text(90);
  ui.drawText(fb, *f13, (W - f13->textWidth(title)) / 2, 4, title, cyan);
  int y0 = f13->height + 6;
  fill(fb, 2, y0, W - 4, 1, cyan);              // FUN_00483700(2, y0, W - 3 - 1, 1)
  fill(fb, half, y0, 1, (H - 3) - y0 + 1, cyan);  // FUN_00483700(W / 2, y0, 1, H - 3 - y0 + 1)
  const int top = y0 + 3;

  // FUN_00460e5b
  if (dir == 0) show();
  else if (dir == 1) --page;
  else ++page;
  page = std::clamp(page, 0, 2);
  const int first = start[page];
  struct E { int cmd, group, nameW, w1, w2; std::string k1, k2; };
  std::vector<E> es;
  int maxName = 0;
  const std::string none = cat.text(577);  // DAT_0060f0f4 "kein"
  auto keyText = [&](const KeyBinding& b) {  // "%s%s" prefix + name; "???" and "kein" stay empty
    std::string s = keys.keyName(b);
    if (s.empty() || s.compare(0, 3, "???") == 0 || equalsNoCase(s, none)) return std::string();
    return s;
  };
  const auto& cmds = keys.commands();
  for (int i = 0; i < int(cmds.size()); ++i) {
    const KeyCommand& c = cmds[size_t(i)];
    // context bit 3 (shown here) and bit 0 (dispatched); in the combat modes (DAT_0063971c & 0x80) also bit 4
    if (!(c.context & 8) || !(c.context & 1) || (combat && !(c.context & 0x10))) continue;
    E e{i, c.group, f2->textWidth(cat.text(c.text)), 0, 0, keyText(c.bind[0]), keyText(c.bind[1])};
    e.w1 = e.k1.empty() ? 0 : f2->textWidth(e.k1);
    e.w2 = e.k2.empty() ? 0 : f2->textWidth(e.k2);
    maxName = std::max(maxName, e.nameW);
    es.push_back(e);
  }
  // layout: two columns from top to H - 4, row pitch = font height + 1 (local_11c); a group header needs room for
  // itself and one row, half a row before every header but the first; an entry whose name column + key 1 + 20 + key 2
  // is wider than half the screen takes two rows (key 2 on the second, right-aligned)
  const int fh = f2->height, g = 1, bottom = H - 4;
  struct P { int idx; bool left, wrap; };
  std::vector<P> placed;
  std::vector<std::pair<int, bool>> headers;  // group, left column
  bool left = true;
  int y = top, prevGroup = first - 1;
  bool full = false;
  int fullGroup = -1;
  for (int k = 0; k < int(es.size()) && !full; ++k) {
    const E& e = es[size_t(k)];
    if (e.group < first) continue;
    const bool wide = maxName + e.w1 + 0x14 + e.w2 > half;
    if (e.group != prevGroup) {
      if (!headers.empty()) y += fh / 2;
      if (bottom <= y + (fh + g) * 2) {
        if (!left) { full = true; fullGroup = e.group; break; }
        left = false;
        y = top;
      }
      y += fh + g;
      if (left && wide && y + (fh + g) * 2 >= bottom) { left = false; y = top + fh + g; }
      if (!left && wide && bottom <= y + fh + g) { full = true; fullGroup = e.group; break; }
      headers.push_back({e.group, left});
      prevGroup = e.group;
    }
    // the entry
    bool done = false;
    while (left && !done) {
      if (y + fh + g < bottom) {
        const int y1 = y + fh + g;
        if (!wide) { placed.push_back({k, true, false}); y = y1; done = true; break; }
        if (y1 + fh + g < bottom) { placed.push_back({k, true, true}); y = y1 + fh + g; done = true; break; }
      }
      left = false;
      y = top;
    }
    if (done) continue;
    if (bottom <= y + fh + g) { full = true; fullGroup = e.group; break; }
    y += fh + g;
    if (wide) {
      if (bottom <= y + fh + g) { full = true; fullGroup = e.group; break; }
      y += fh + g;
    }
    placed.push_back({k, false, wide});
  }
  if (full && page != 2) start[page + 1] = fullGroup;

  // drawing (second pass of FUN_00460e5b): same rows from the top of the column
  const uint16_t white = rgb(250, 250, 250);
  y = top;
  bool inLeft = true;
  size_t h = 0;
  prevGroup = first - 1;
  bool firstHeader = true;
  for (const P& p : placed) {
    const E& e = es[size_t(p.idx)];
    if (e.group != prevGroup && h < headers.size()) {
      if (!firstHeader) y += fh / 2;
      firstHeader = false;
      if (inLeft && !headers[h].second) { inLeft = false; y = top; }
      ui.drawText(fb, *f2, (headers[h].second ? 0 : half) + 5, y, cat.text(484 + e.group), white);  // 485..493
      y += fh + g;
      ++h;
      prevGroup = e.group;
    }
    if (inLeft && !p.left) { inLeft = false; y = top; }
    const int x0 = p.left ? 5 : half + 5;
    ui.drawText(fb, *f2, x0, y, cat.text(keys.commands()[size_t(e.cmd)].text), cyan);
    if (!e.k1.empty()) ui.drawText(fb, *f2, x0 + maxName + 5, y, e.k1, cyan);
    if (!e.k2.empty()) {
      if (p.wrap) y += fh + g;
      ui.drawText(fb, *f2, (p.left ? half : W) - 5 - e.w2, y, e.k2, cyan);
    }
    y += fh + g;
  }
  lastCmds.clear();
  for (const P& p : placed) lastCmds.push_back(es[size_t(p.idx)].cmd);

  // top right in font 13, red: name of PgDn when there is a next page, " / ", name of PgUp when there is a previous
  std::string hint;
  if (hasNext()) hint = keys.dikName(0x51);
  if (hasPrev()) {
    if (!hint.empty()) hint += " / ";
    hint += keys.dikName(0x49);
  }
  if (!hint.empty()) ui.drawText(fb, *f13, W - f13->textWidth(hint) - 5, 4, hint, rgb(255, 0, 0));
}

}  // namespace sarac
