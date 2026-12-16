#include "game/socrates.h"

#include <algorithm>
#include <string>
#include <vector>

namespace sarac {

namespace {
constexpr uint16_t rgb(int r, int g, int b) { return uint16_t((r >> 3) << 11 | (g >> 2) << 5 | (b >> 3)); }
}  // namespace

// FUN_00441e70 (asm 0x441e70..0x442524), coordinates relative to the display surface:
// - rows +0x1E4 = largest n with (F+2)*n + F + 10 < H - F (F = font height, vtable +0x20)
// - texts (0,200,0); title at (10,5): with economy and home city sprintf(text 168, city) + " " and text 345 when
//   width(title) + width(345) + 10 < W - colA; otherwise text 398 alone (no headers, no prices)
// - column heads at y 5: 169 at x = W - colA, colA = max(B(169) + B(170) + 8, 15*B("8")); 170 at x = W - colB,
//   colB = max(B(170) + 4, 8*B("8"))
// - divider (0,100,0) FUN_00465570 from x 0 to the surface width at y = F + 6
// - rows from y = F + 10, step F + 2: cursor row (+0x1DC) bar (0,200,0) FUN_00576ff2 at (8, y-1) size (W-16, F+1),
//   text (8,8,8); group head (0x8000 entry followed by an item, index = start + 1) at x 10 in (200,0,0); item name
//   at x 10, prices (vtable +0x2C / +0x28 divided by capacity/100) left-aligned at x = W - 15*B("8") and
//   W - 8*B("8") (only with economy + home city)
// FUN_004426e0 (asm 0x442781..0x442981): chromatograph broken -> box (8,8,8) at ((W-m)/2 - 10, (H-5F)/2 - 10) size
// (m + 20, 5F + 20), m = max width of 160/162/213; frame (200,0,0) at +-5; the three texts centred at y, y+2F, y+4F
int drawHarvestDisplay(Framebuffer& fb, Ui& ui, const Font& f, World& world, int ox, int oy, int W, int H) {
  const World::PriceList pl = world.harvestPrices();
  const int F = f.height;
  const uint16_t green = rgb(0, 200, 0), dark = rgb(8, 8, 8), red = rgb(200, 0, 0), line = rgb(0, 100, 0);
  auto text = [&](int x, int y, const std::string& s, uint16_t c) { ui.drawText(fb, f, ox + x, oy + y, s, c); };
  auto fill = [&](int x, int y, int w, int h, uint16_t c) {
    for (int yy = std::max(0, y); yy < std::min(H, y + h); ++yy)
      for (int xx = std::max(0, x); xx < std::min(W, x + w); ++xx) fb.set(ox + xx, oy + yy, c);
  };
  auto hline = [&](int x0, int x1, int y, uint16_t c) {  // FUN_00465570: inclusive, clipped to the surface
    if (y < 0 || y >= H) return;
    if (x1 < x0) std::swap(x0, x1);
    x0 = std::max(0, x0);
    x1 = std::min(W - 1, x1);
    for (int x = x0; x <= x1; ++x) fb.set(ox + x, oy + y, c);
  };
  auto vline = [&](int x, int y0, int y1, uint16_t c) {  // FUN_00465470
    if (x < 0 || x >= W) return;
    if (y1 < y0) std::swap(y0, y1);
    y0 = std::max(0, y0);
    y1 = std::min(H - 1, y1);
    for (int y = y0; y <= y1; ++y) fb.set(ox + x, oy + y, c);
  };
  int rows = 0;
  while ((F + 2) * (rows + 1) + F + 10 < H - F) ++rows;
  const int w8 = f.textWidth("8");
  const int colA = std::max(f.textWidth(pl.colSell) + f.textWidth(pl.colBuy) + 8, 15 * w8);
  const int colB = std::max(f.textWidth(pl.colBuy) + 4, 8 * w8);
  if (pl.home) {
    std::string title = pl.title;
    if (f.textWidth(title) + f.textWidth(pl.unit) + 10 < W - colA) title += pl.unit;
    text(10, 5, title, green);
    text(W - colA, 5, pl.colSell, green);
    text(W - colB, 5, pl.colBuy, green);
  } else {
    text(10, 5, pl.title, green);
  }
  hline(0, W, F + 6, line);
  const std::vector<int> win = world.harvestWindow(rows);
  int y = F + 10;
  for (size_t wi = 0; wi < win.size(); ++wi, y += F + 2) {
    const World::PriceRow& r = pl.rows[size_t(win[wi])];
    const bool cur = int(wi) == world.harvestCursor();
    if (cur) fill(8, y - 1, W - 16, F + 1, green);
    if (r.header) {
      text(10, y, r.name, red);
    } else if (!r.blank) {
      const uint16_t c = cur ? dark : green;
      text(10, y, r.name, c);
      if (pl.home) {
        text(W - 15 * w8, y, std::to_string(r.sell), c);
        text(W - 8 * w8, y, std::to_string(r.buy), c);
      }
    }
  }
  if (!pl.warning.empty()) {
    int m = 0;
    for (const std::string& s : pl.warning) m = std::max(m, f.textWidth(s));
    const int bx = (W - m) / 2, by = (H - 5 * F) / 2;
    fill(bx - 10, by - 10, m + 20, 5 * F + 20, dark);
    hline(bx - 5, bx + m + 5, by - 5, red);
    hline(bx - 5, bx + m + 5, by + 5 * F + 5, red);
    vline(bx + m + 5, by - 5, by + 5 * F + 5, red);
    vline(bx - 5, by - 5, by + 5 * F + 5, red);
    for (size_t i = 0; i < pl.warning.size(); ++i)
      text((W - f.textWidth(pl.warning[i])) / 2, by + 2 * int(i) * F, pl.warning[i], red);
  }
  return rows;
}


// FUN_0041da70 (asm 0x41da70..0x41e036), relative to the display surface, font F:
// - header "%-3i \"%s\"" / "\"%s\"" at (10,5) in (0,200,0); divider (0,100,0) FUN_00465570 x 0..W at y F+5
// - rows = (H - 2F - 13) / F; message rows from y F+8 step F at x 10, wrapped to W-16 as "<name>: <text>"; the newest
//   messages that fit, oldest first; colours by sender (Radio::Sender)
// - own jammer on (DAT_00603b60): text 198, jammed otherwise 177 (both (0,200,0)? asm: FUN_0045c500(0,200,0)); a foreign
//   city channel without descrambler: text 196 in (200,0,0)
// FUN_0041e040 (asm 0x41e5a8.., not Japanese): while typing "%s%s" = text 32 + input at (10, H-F-2) in (0,200,0), cut
// from the left until width <= W-18; cursor (blinking) FUN_00465470 at x = width + 11 from y to y + F - 2
int drawRadioDisplay(Framebuffer& fb, Ui& ui, const Font& f, const World& world, int ox, int oy, int W, int H,
                     RadioCursor& cursor) {
  const Radio& r = world.radio();
  const int F = f.height;
  const uint16_t green = rgb(0, 200, 0), line = rgb(0, 100, 0), red = rgb(200, 0, 0);
  auto text = [&](int x, int y, const std::string& s, uint16_t c) { ui.drawText(fb, f, ox + x, oy + y, s, c); };
  if (r.numberInput()) {  // DAT_005aaeec == 4 (asm 0x41daf0): the typed digits, cursor (0,200,0) x = width + 10, y 5..F+4
    if (!r.input().empty()) text(10, 5, r.input(), green);
    if (cursor.number) {
      const int cx = f.textWidth(r.input()) + 10;
      for (int yy = 5; yy <= F + 4; ++yy)
        if (cx >= 0 && cx < W) fb.set(ox + cx, oy + yy, green);
    }
    cursor.number = !cursor.number;
  } else {
    text(10, 5, r.header(), green);
  }
  for (int x = 0; x < W; ++x) fb.set(ox + x, oy + F + 5, line);
  const int maxRows = std::max(0, (H - 2 * F - 13) / std::max(1, F));
  int drawn = 0;
  const int ch = r.currentChannel();
  if (world.jammed() && ch != 3 && ch != 0) {
    // own jammer: 198 "Du störst die Funkfrequenzen", jammed by others: 177 "Gestört"
    text(10, F + 8, world.text(world.jamming() ? 198 : 177), green);
  } else if (r.scrambled(ch, world.descrambler())) {
    text(10, F + 8, world.text(196), red);  // DAT_0060eb00 "Dieser Kanal ist gestört"
  } else {
    struct Row { std::string s; uint16_t c; };
    std::vector<Row> rows;
    for (const Radio::Message* m : r.messagesOf(ch)) {
      const Radio::Sender k = r.kindOf(*m);  // the sender's current flags (+0x3C bit 0)
      const uint16_t c = k == Radio::Sender::Friend ? rgb(0, 200, 200)
                       : k == Radio::Sender::Own   ? rgb(200, 0, 0)
                       : k == Radio::Sender::System ? rgb(0, 200, 0)
                                                          : rgb(200, 200, 200);
      const std::string full = (m->sender.empty() ? std::string() : m->sender + ": ") + m->text;
      for (const std::string& s : wrapRows(f, full, W - 16)) rows.push_back({s, c});
    }
    const size_t first = rows.size() > size_t(maxRows) ? rows.size() - size_t(maxRows) : 0;
    int y = F + 8;
    for (size_t i = first; i < rows.size(); ++i, y += F, ++drawn) text(10, y, rows[i].s, rows[i].c);
  }
  if (r.textInput()) {
    const std::string prompt = world.text(32);  // "Du sagst: " (DAT_0060e870)
    std::string in = r.input();
    while (!in.empty() && f.textWidth(prompt + in) > W - 18) in.erase(0, 1);
    const std::string s = prompt + in;
    const int y = H - F - 2;
    text(10, y, s, green);
    if (cursor.input) {
      const int cx = f.textWidth(s) + 11;
      for (int yy = y; yy <= y + F - 2; ++yy)
        if (cx >= 0 && cx < W) fb.set(ox + cx, oy + yy, green);
    }
    cursor.input = !cursor.input;
  }
  return drawn;
}

}  // namespace sarac

