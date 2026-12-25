// FrontEnd (game/flow.h), sub dialogs, help, chat area and combo boxes.
#include "game/flow.h"
#include "game/flow_internal.h"
#include "core/portable.h"
#include "game/private_chat.h"
#include "game/itemhelp.h"
#include "game/moneylog.h"
#include "core/city.h"
#include "core/fixmath.h"
#include "core/textfile.h"
#include "game/lifesupport.h"
#include "game/cargo.h"
#include <cstdio>
#include <ctime>
#include <algorithm>
#include <chrono>
#include <fstream>
#include <cctype>
#include <sys/stat.h>
#include "core/vfs.h"

namespace sarac {
using namespace flow_detail;


void FrontEnd::openSub(const char* dlg, int kind) {  // FUN_00431040: centred (x/y -1), darkening 'o', focus '`'
  auto d = loadDialog(vfs_, dlg);
  if (!d) return;
  sub_ = std::make_unique<SubDialog>();
  sub_->kind = kind;
  DialogView& v = sub_->view;
  v.dlg = std::move(*d);
  if (v.dlg.x < 0) v.dlg.x = (kScreenW - v.dlg.w) / 2;
  if (v.dlg.y < 0) v.dlg.y = (kScreenH - v.dlg.h) / 2;
  for (size_t i = 0; i < v.dlg.widgets.size(); ++i)
    if (v.dlg.widgets[i].tag == '`') {  // default focus: the element after the mark
      for (size_t j = i + 1; j < v.dlg.widgets.size(); ++j)
        if (v.dlg.widgets[j].tag == 'h') { v.focusInput = v.dlg.widgets[j].id; break; }
      if (v.focusInput < 0)
        for (size_t j = i; j-- > 0;)
          if (v.dlg.widgets[j].tag == 'h') { v.focusInput = v.dlg.widgets[j].id; break; }
    }
  if (kind == 1) v.textOverride[1] = sub_->input;
}

void FrontEnd::pushSub(const char* dlg, int kind) {  // FUN_00435070: over the open dialog (A237)
  std::unique_ptr<SubDialog> below = std::move(sub_);
  openSub(dlg, kind);
  if (sub_ && !okBox_.empty()) sub_->overOk = true;  // FUN_00435070 over the OK box (A237)
  if (below) {
    if (sub_) subBelow_.push_back(std::move(below));
    else sub_ = std::move(below);  // the dialog could not be loaded: the old one stays on top
  }
}

void FrontEnd::subRestore() {  // the top dialog ended: the one beneath is the top again
  if (!sub_ && !subBelow_.empty()) {
    sub_ = std::move(subBelow_.back());
    subBelow_.pop_back();
  }
}

FrontEnd::SubDialog* FrontEnd::findSub(int kind) {
  if (sub_ && sub_->kind == kind) return sub_.get();
  for (auto& s : subBelow_)
    if (s->kind == kind) return s.get();
  return nullptr;
}

void FrontEnd::dropSub(int kind) {
  if (sub_ && sub_->kind == kind) {
    sub_.reset();
    subRestore();
    return;
  }
  for (auto it = subBelow_.begin(); it != subBelow_.end(); ++it)
    if ((*it)->kind == kind) { subBelow_.erase(it); return; }
}

void FrontEnd::closeSub(int result) {  // the dialog ends, the editor gets event 0x2E with DAT_0062009c = result
  const int kind = sub_ ? sub_->kind : 0;
  if (kind == 1 && result > 0) subName_ = sub_->input;
  sub_.reset();
  switch (kind) {
    case 1: keySetNewName(); break;
    case 3: {  // BUG_KEY: Abbrechen (4) restores the binding, else (Ok, Esc) the other command loses its key
      if (result == 4) {
        keymap.commands()[size_t(keyCap_.cmd)].bind[size_t(keyCap_.col)] = keyCap_.old;
        if (const auto hl = view_->lineHighlight.find(kKeyList); hl != view_->lineHighlight.end()) keySetRow(hl->second);
      } else if (keyOther_ >= 0) {
        KeyBinding& b = keymap.commands()[size_t(keyOther_)].bind[size_t(keyOtherCol_)];
        b.key = 0x7F;
        b.mod &= 0xF8;
        keySetRow(keyOther_);  // FUN_004641a0 with ECX = command + 1 used as row number (0x463897)
      }
      keyOther_ = -1;
      break;
    }
    case 4:
      if (result == 1) keySetOverwrite();
      else keyNewThenCapture_ = false;
      break;
    case kSubRadioMenu: radioMenuChoice(result); break;
    default: break;
  }
  subRestore();
}

void FrontEnd::subButton(int id) {
  if (!sub_) return;
  switch (sub_->kind) {
    case 1:  // FUN_00462d60: Ok (3) with a name -> 2, empty -> stays; Abbrechen (4) -> nothing
      if (id == 3) { if (!sub_->input.empty()) closeSub(2); }
      else if (id == 4) { sub_->input.clear(); closeSub(0); }
      break;
    case 3: if (id == 3 || id == 4) closeSub(id); break;  // FUN_00462be0: result = button id
    case 4: if (id == 1 || id == 2) closeSub(id); break;  // FUN_00462f20
    case kSubReport:  // FUN_004e5980 0x1D: OK (2) / Abbrechen (3)
      if (id == 2) reportOk();
      else if (id == 3) endSub();
      break;
    case kSubReportDone: if (id == 2) endSub(); break;  // FUN_004e5240 0x1D
    case kSubLogDone: if (id == 2) endSub(); break;     // FUN_004e6030 0x1D: KEYDIAL, the dialog ends
    default: break;
  }
}

void FrontEnd::openOptionsAtSea() {  // FUN_00479fe0
  saveOptions();  // FUN_004274b0 Cfg_Save (FUN_00427660 before: the current settings into DAT_0060f288)
  optionsAtSea_ = true;
  optionsPage_ = 0;
  enter(State::Options);
}

std::string FrontEnd::helpTopic() const {  // FUN_0047a500, top dialog FUN_00430ef0, its id +0x20
  const int id = sub_ ? sub_->view.dlg.id : licence_ ? licence_->dlg.id : view_ ? view_->dlg.id : -1;
  switch (id) {
    case 10: {  // city: name of the docked city (+0x3CC <= 4: city +0x140, a copy of +0x120), else "PIRATE%i"
      if (currentCity < 0) return "";
      if (currentCity > 4) return "PIRATE" + std::to_string(currentCity - 4);
      std::string n = cityName(currentCity);
      for (char& c : n) c = char(std::toupper(uint8_t(c)));
      return n;
    }
    case 0x28: return "DRYDOCK";
    case 0x29: return "CSHIP";
    case 0x2A: return "SUPLSHOP";
    case 0x30: return "PURCUPGR";
    case 0x32: return "CARGOBAY";
    case 0x33: return "MONEY";
    case 0x36: return "PLPLDOCK";
    case 0x46: return "AUTOPIL";
    case 0x47: return "DORMANT";
    case 0x48: return "CAMERA";
    case 0x4A: return "TELEPORT";
    case 100: return "MANPLANT";
    case 0x65: case 0x66: return "REFOWNBR";
    case 0x67: return "REFOWNMS";
    case 0x68: return "REFOWNWH";
    case 0x69: return "REFCUSTS";
    case 0x6A: return "REFOWN";
    default: return "";  // 0x14 radio (MRADIO* / PCLUB*) and 0x96..0x9A lobby: network
  }
}

bool FrontEnd::openHelp(const std::string& topic, const std::vector<uint16_t>& screen) {
  if (topic.empty() || helpOpen()) return false;
  const std::string dlg = "DLG\\HELP\\" + topic + ".DLG";
  auto d = loadDialog(vfs_, dlg);
  if (!d) return false;
  // FUN_0047ad10: the screen at half size (FUN_00576e8a, every second pixel and row) as DLG\HELP\IMAGES\<topic>
  if (screen.size() == size_t(kScreenW) * kScreenH) {
    Image img;
    img.width = kScreenW / 2;
    img.height = kScreenH / 2;
    img.pixels16.resize(size_t(img.width) * img.height);
    for (int y = 0; y < img.height; ++y)
      for (int x = 0; x < img.width; ++x)
        img.pixels16[size_t(y) * img.width + x] = screen[size_t(y * 2) * kScreenW + x * 2];
    img.updateKeyed();
    ui_.setImage("DLG\\HELP\\IMAGES\\" + topic, std::move(img));
  }
  openSub(dlg.c_str(), kSubHelp);
  return helpOpen();
}

void FrontEnd::drawSub(Framebuffer& fb) {
  subRestore();
  if (!sub_) return;
  // the stack from the bottom; with the OK box open the dialogs pushed over it follow it
  const bool split = !okBox_.empty();
  for (const auto& s : subBelow_)
    if (!split || !s->overOk) drawSubDialog(fb, *s, false);
  if (!split || !sub_->overOk) drawSubDialog(fb, *sub_, true);
}

void FrontEnd::drawSubOverOk(Framebuffer& fb) {
  if (okBox_.empty() || !sub_) return;
  for (const auto& s : subBelow_)
    if (s->overOk) drawSubDialog(fb, *s, false);
  if (sub_->overOk) drawSubDialog(fb, *sub_, true);
}

void FrontEnd::drawSubDialog(Framebuffer& fb, const SubDialog& s, bool top) {
  const DialogView& v = s.view;
  int dark = 0;
  for (const Widget& w : v.dlg.widgets)
    if (w.tag == 'o' && !w.fields.empty()) dark = w.fields[0] * 4;
  for (int y = std::max(0, v.dlg.y); y < std::min(kScreenH, v.dlg.y + v.dlg.h); ++y)
    for (int x = std::max(0, v.dlg.x); x < std::min(kScreenW, v.dlg.x + v.dlg.w); ++x) {
      uint16_t& p = fb.px[size_t(y) * kScreenW + x];
      const int r = std::max(0, ((p >> 11) << 3) - dark), g = std::max(0, (((p >> 5) & 63) << 2) - dark),
                b = std::max(0, ((p & 31) << 3) - dark);
      p = uint16_t((r >> 3) << 11 | (g >> 2) << 5 | (b >> 3));
    }
  drawSubFrame(fb, s);
  ui_.drawDialog(fb, v, top ? mx_ : -1, top ? my_ : -1, now_);
}

// FUN_00479730 (before FUN_004796e0 / FUN_004797e0 open their dialog): area = widget 996 of the open dialog, else the
// dialog's own rectangle; 1 x 1 keeps the previous values (CHAT_PRV / CHAT_EPC carry such a 996); no dialog: all 0
void FrontEnd::chatAreaUpdate() {
  // the top of the dialog stack (FUN_00430ef0): an open sub dialog, else the screen (dialogs stack)
  if (!sub_ && !view_) { chatArea_[0] = chatArea_[1] = chatArea_[2] = chatArea_[3] = 0; return; }
  const DialogView& v = sub_ ? sub_->view : *view_;
  int a[4] = {v.dlg.x, v.dlg.y, v.dlg.w, v.dlg.h};
  for (const Widget& w : v.dlg.widgets)
    if (w.id == 996) { a[0] = v.dlg.x + w.x; a[1] = v.dlg.y + w.y; a[2] = w.w; a[3] = w.h; break; }
  if (a[2] == 1 && a[3] == 1) return;
  for (int i = 0; i < 4; ++i) chatArea_[i] = a[i];
}

// size of a widget as the original object has it: text buttons ('b'/'c', DLG size 0) take their picture's
bool FrontEnd::widgetSize(const DialogView& v, int id, int& w, int& h) {
  for (const Widget& x : v.dlg.widgets) {
    if (x.id != id) continue;
    w = x.w;
    h = x.h;
    if ((x.tag == 'b' || x.tag == 'c') && !x.texts.empty()) {
      const Image* img = ui_.image(x.texts[0] + "1D");
      if (!img) img = ui_.image(x.texts[0]);
      if (img) { w = img->width; h = img->height; }
    }
    return true;
  }
  return false;
}

// FUN_00560c20: ((width - text width) / width of " ") / 2 spaces in front of the text, in the widget's font
std::string FrontEnd::centredBySpaces(const DialogView& v, int id, const std::string& text) {
  for (const Widget& x : v.dlg.widgets) {
    if (x.id != id) continue;
    const Font* f = ui_.fontId(x.fontHeight ? x.fontHeight : 21);
    if (!f) return text;
    const int sw = f->textWidth(" ");
    if (sw <= 0) return text;
    const int n = ((x.w - f->textWidth(text)) / sw) / 2;
    return n > 0 ? std::string(size_t(n), ' ') + text : text;
  }
  return text;
}

void FrontEnd::placeChatBlock(DialogView& v, int right, int bottom, const std::vector<int>& moved,
                              const std::vector<int>& centred) {
  int rw = 0, rh = 0, bw = 0, bh = 0;
  int rx = 0, by = 0;
  for (const Widget& x : v.dlg.widgets) {
    if (x.id == right) rx = x.x;
    if (x.id == bottom) by = x.y;
  }
  widgetSize(v, right, rw, rh);
  widgetSize(v, bottom, bw, bh);
  const int w = rx + rw, h = by + bh;
  int ox, oy;
  if (chatArea_[2] < w || chatArea_[3] < h) {  // asm 0x4e4ca9: does not fit -> centred on the screen
    ox = (kScreenW - w) / 2;
    oy = (kScreenH - h) / 2;
  } else {
    ox = (chatArea_[2] - w) / 2 + chatArea_[0];
    oy = (chatArea_[3] - h) / 2 + chatArea_[1];
  }
  for (int id : centred) {
    std::string t;
    for (const Widget& x : v.dlg.widgets)
      if (x.id == id && !x.texts.empty()) t = x.texts[0];
    if (auto it = v.textOverride.find(id); it != v.textOverride.end()) t = it->second;
    v.textOverride[id] = centredBySpaces(v, id, t);
  }
  for (Widget& x : v.dlg.widgets)
    if (std::find(moved.begin(), moved.end(), x.id) != moved.end()) { x.x += ox; x.y += oy; }
}

// event 0x11 (asm 0x4e4e82..0x4e4fa0): FUN_00483700 fills (x - 10, y - 10) (W + 20) x (H + 20) in (4,4,4), then four
// 1-pixel lines in (8,172,16) round (x - 5, y - 5) .. (x + W + 5, y + H + 5); x = widget frameX, y = widget frameY,
// W = width of frameX, H = bottom of frameBottom - y
void FrontEnd::drawSubFrame(Framebuffer& fb, const SubDialog& s) {
  if (!s.frameX) return;
  const DialogView& v = s.view;
  int x = 0, y = 0, by = 0, W = 0, h0 = 0, bw = 0, bh = 0;
  for (const Widget& w : v.dlg.widgets) {
    if (w.id == s.frameX) x = v.dlg.x + w.x;
    if (w.id == s.frameY) y = v.dlg.y + w.y;
    if (w.id == s.frameBottom) by = v.dlg.y + w.y;
  }
  widgetSize(v, s.frameX, W, h0);
  widgetSize(v, s.frameBottom, bw, bh);
  const int H = by + bh - y;
  auto rgb = [](int R, int G, int B) { return uint16_t(((R & 0xf8) << 8) | ((G & 0xfc) << 3) | (B >> 3)); };
  auto fill = [&](int x0, int y0, int w, int h, uint16_t c) {
    for (int yy = std::max(0, y0); yy < std::min(kScreenH, y0 + h); ++yy)
      for (int xx = std::max(0, x0); xx < std::min(kScreenW, x0 + w); ++xx) fb.px[size_t(yy) * kScreenW + xx] = c;
  };
  fill(x - 10, y - 10, W + 20, H + 20, rgb(4, 4, 4));
  const uint16_t g = rgb(8, 172, 16);
  fill(x - 5, y - 5, W + 11, 1, g);
  fill(x - 5, y + H + 5, W + 11, 1, g);
  fill(x - 5, y - 5, 1, H + 11, g);
  fill(x + W + 5, y - 5, 1, H + 11, g);
}

bool FrontEnd::subClick(int x, int y) {
  if (!sub_) return false;
  if (sub_->kind == kSubHelp) {  // FUN_004cc140: event 0x1D (a button) / 4 / 0x31 -> 0, the dialog ends
    if (scrollPress(x, y)) { scrollRelease(x, y); return true; }
    const int id = ui_.hitTest(sub_->view, x, y);
    for (const Widget& w : sub_->view.dlg.widgets)
      if (w.id == id && id > 0 && (w.tag == 'd' || w.tag == 'g' || w.tag == 'b' || w.tag == 'c')) { closeSub(0); break; }
    return true;
  }
  if (sub_->kind == kSubPrivWait || sub_->kind == kSubPrivInvite) {
    const int id = ui_.hitTest(sub_->view, x, y);
    PrivateChat* p = radioLink_.priv;
    if (sub_->kind == kSubPrivWait && id == 3 && !sub_->view.hidden.count(3)) {  // 0x1D: the dialog ends
      endSub();
      if (p) p->closeWait();
    } else if (sub_->kind == kSubPrivInvite && (id == 2 || id == 3)) {  // 0x1D -> DAT_0062009c; 0x15: 2 -> FUN_0041e910
      endSub();
      if (p) p->answer(id == 2);
    }
    return true;
  }
  if (sub_->kind == kSubPrivLeft) {  // FUN_004e41c0 0x1D: KEYDIAL, the dialog ends (only OK 3 is a button)
    if (ui_.hitTest(sub_->view, x, y) == 3) endSub();
    return true;
  }
  if (sub_->kind == kSubReport) {
    const int id = ui_.hitTest(sub_->view, x, y);
    if (id == 2 || id == 3) subButton(id);  // Abbrechen: DAT_0062009c = 3, nothing sent
    else reportRowClick(ui_.textBoxLineAt(sub_->view, 1, x, y));
    return true;
  }
  if (sub_->kind == kSubReportDone || sub_->kind == kSubLogDone) {  // FUN_004e5240 / FUN_004e6030 0x1D: OK (2)
    if (ui_.hitTest(sub_->view, x, y) == 2) endSub();
    return true;
  }
  if (sub_->kind == kSubRadioMenu) {  // FUN_004e3c80 (jump table 0x4e40a0 / 0x4e40c0): a click (LIST_BOX 0x26) only
    // marks the row (default case, the menu stays); beside the rows nothing happens. The choice: double click 0x28
    // (doubleClick) or Return 0x16
    ui_.listClick(sub_->view, 1, x, y);
    return true;
  }
  const int id = ui_.hitTest(sub_->view, x, y);
  if (id > 0)
    for (const Widget& w : sub_->view.dlg.widgets)
      if (w.id == id && w.tag == 'd') { subButton(id); break; }
  return true;  // modal
}

int FrontEnd::comboLine(int id) const {
  if (state_ == State::CodeName && id == 20) return std::clamp(arena, 1, 10) - 1;
  if (optionsPage_ == 2 && id == 16) return audio.filter;
  if (optionsPage_ == 4 && id == 2) return keyScheme_ - 1;
  if (optionsPage_ == 3) {  // FUN_004ce070: FUN_00567650((detail != 0) + 1) / (resolution)
    if (id == 2) return graphics.detail != 0;
    if (id == 20) {
      if (!graphics.screen.empty())  // A316: lines after the three stages
        for (size_t i = 0; i < screenChoices.size(); ++i)
          if (screenChoices[i].value == graphics.screen) return 3 + int(i);
      return graphics.resolution - 1;
    }
  }
  return 0;
}

void FrontEnd::comboChoose(int id, int line) {
  if (state_ == State::CodeName) {  // FUN_004c5cd0 event 0x15: DAT_005ddce0 = cursor (1-based)
    if (id == 20) arena = line + 1;
    return;
  }
  if (optionsPage_ == 4 && id == 2) { keySetChoose(line); return; }
  if (optionsPage_ == 2 && id == 16) {  // FUN_004ccd80 case 0x26: DAT_0060f2a8 = cursor - 1
    audio.filter = line;
    applyAudio();
  }
  if (optionsPage_ == 3) {
    if (id == 2) setDetail(line != 0);       // case 0x26: detail = (cursor != 1), preset
    if (id == 20 && line < 3) {  // case 0x26: DAT_0060f2a6 = cursor
      graphics.resolution = line + 1;
      graphics.screen.clear();
    } else if (id == 20 && size_t(line - 3) < screenChoices.size()) {  // A316: another size, drawn at full stage
      graphics.resolution = 1;
      graphics.screen = screenChoices[size_t(line - 3)].value;
    }
  }
}

DialogView FrontEnd::comboListView(const Widget& w) const {
  // the list (-3) is a LIST_BOX of the box fields (from field 24, FUN_005632d0) below the label, with its scroller
  DialogView v;
  Widget b;
  const ComboGeo g = comboGeo(w);
  b.tag = 'i';
  b.id = w.id;
  b.x = w.x;
  b.y = w.y + g.lh + g.gap;
  b.w = g.lw;
  if (w.fields.size() > 24) b.fields.assign(w.fields.begin() + 24, w.fields.end());
  auto fld = [&](size_t i) { return i < b.fields.size() ? b.fields[i] : 0; };
  b.fontHeight = fld(2) ? fld(2) : 13;
  b.color = {uint8_t(fld(3)), uint8_t(fld(4)), uint8_t(fld(5))};
  b.scrollFields = w.scrollFields;
  b.scrollImages = w.scrollImages;
  v.dlg.widgets.push_back(b);
  if (w.texts.size() > 2) v.linesOverride[w.id].assign(w.texts.begin() + 2, w.texts.end());
  else v.linesOverride[w.id] = {};
  v.lineScroll[w.id] = comboFirst_;
  v.lineHighlight[w.id] = comboCursor_;
  return v;
}

int FrontEnd::comboRows(const Widget& w) { return w.fields.size() > 24 ? std::max(1, w.fields[24]) : 1; }

void FrontEnd::comboShowCursor(const Widget& w) {  // keep the cursor row in the window (FUN_00564cb0)
  const int rows = comboRows(w);
  if (comboCursor_ < comboFirst_) comboFirst_ = comboCursor_;
  if (comboCursor_ >= comboFirst_ + rows) comboFirst_ = comboCursor_ - rows + 1;
  comboFirst_ = std::max(0, comboFirst_);
}

void FrontEnd::comboOpenList(int id) {  // FUN_00567850 event 0x1D on the arrow (-2), list with >= 2 lines
  if (!view_) return;
  comboOpen_ = id;
  comboCursor_ = comboLine(id);
  comboFirst_ = 0;
  for (const Widget& w : view_->dlg.widgets)
    if (w.id == id && w.tag == 'j') comboShowCursor(w);
  comboHidden_ = view_->hidden;
  for (const Widget& w : view_->dlg.widgets)
    if (w.id != id) view_->hidden.insert(w.id);
}

void FrontEnd::comboCloseList() {  // FUN_00567760
  if (view_ && comboOpen_) view_->hidden = comboHidden_;
  comboOpen_ = 0;
  comboDrag_ = false;
}

bool FrontEnd::comboClick(int x, int y) {
  if (!view_) return false;
  const Font* f = ui_.font(13);
  for (const Widget& w : view_->dlg.widgets) {
    if (w.tag != 'j' || view_->hidden.count(w.id)) continue;
    const ComboGeo g = comboGeo(w);
    const Image* a = w.texts.size() > 1 ? ui_.image(w.texts[1] + "1D") : nullptr;
    const int ax = w.x + g.lw + g.gap, aw = a ? a->width : 20, ah = a ? a->height : g.lh;
    const bool onArrow = x >= ax && x < ax + aw && y >= w.y && y < w.y + ah;
    const bool onLabel = x >= w.x && x < w.x + g.lw && y >= w.y && y < w.y + g.lh;
    const int lines = int(w.texts.size()) - 2;
    if (comboOpen_ == w.id) {
      DialogView lv = comboListView(w);
      if (const auto sb = ui_.scrollBar(lv, w.id)) {  // the list's scroller (FUN_0055f990)
        const auto part = sb->partAt(x, y);
        // arrows step at once; the track pages only on timer ticks (period +0x30 = 0 here: never); the slider is
        // held (0x1A: +0x78 = 1, old value +0x60) and follows the mouse (event 7) until the release
        if (part == Ui::ScrollBar::Up) comboFirst_ = std::max(0, sb->val - sb->step - 1);
        else if (part == Ui::ScrollBar::Down) comboFirst_ = std::min(sb->hi, sb->val + sb->step) - 1;
        else if (part == Ui::ScrollBar::Thumb) { comboDrag_ = true; comboDragOld_ = comboFirst_; }
        if (part != Ui::ScrollBar::None) return true;
      }
      if (const int l = ui_.textBoxLineAt(lv, w.id, x, y); l >= 0) {  // list (-3): event 0x26 with the cursor
        comboCursor_ = l;
        const int id = w.id, line = comboCursor_;
        comboCloseList();
        comboChoose(id, line);
        return true;
      }
      if (onArrow || onLabel) { comboCloseList(); return true; }  // 0x1D on the arrow / 1 on the label: close
      return true;  // everything else is hidden
    }
    if (onArrow && lines >= 2 && !comboOpen_) { comboOpenList(w.id); return true; }
  }
  return comboOpen_ != 0;
}

std::optional<Ui::ScrollBar> FrontEnd::comboScrollBar() {
  if (!view_ || !comboOpen_) return std::nullopt;
  for (const Widget& w : view_->dlg.widgets)
    if (w.id == comboOpen_ && w.tag == 'j') return ui_.scrollBar(comboListView(w), w.id);
  return std::nullopt;
}

void FrontEnd::comboDragMove(int y) {  // FUN_0055f990 event 7 with +0x78: value at the mouse (FUN_00560380/410)
  if (const auto sb = comboScrollBar()) comboFirst_ = std::clamp(sb->valueAt(y), sb->lo, sb->hi) - 1;
}

void FrontEnd::comboDragRelease(int x, int y) {
  // FUN_0055f990: over the slider 0x1B takes the mouse position; afterwards the release broadcast (2, 0) ends a drag
  // still on: over the arrows minimum / maximum, anywhere else the value from before the drag (+0x60) - as scroller
  comboDrag_ = false;
  const auto sb = comboScrollBar();
  if (!sb) return;
  switch (sb->partAt(x, y)) {
    case Ui::ScrollBar::Thumb: comboFirst_ = std::clamp(sb->valueAt(y), sb->lo, sb->hi) - 1; break;
    case Ui::ScrollBar::Up: comboFirst_ = sb->lo - 1; break;
    case Ui::ScrollBar::Down: comboFirst_ = sb->hi - 1; break;
    default: comboFirst_ = comboDragOld_; break;
  }
}

bool FrontEnd::comboKey(int k) {
  if (!comboOpen_ || !view_) return false;
  int lines = 0;
  for (const Widget& w : view_->dlg.widgets)
    if (w.id == comboOpen_) lines = int(w.texts.size()) - 2;
  if (k == 0x40000052 || k == 0x40000050) comboCursor_ = std::max(0, comboCursor_ - 1);  // FUN_00566cd0
  else if (k == 0x40000051 || k == 0x4000004F) comboCursor_ = std::min(lines - 1, comboCursor_ + 1);  // FUN_00566dc0
  for (const Widget& w : view_->dlg.widgets)
    if (w.id == comboOpen_ && w.tag == 'j') comboShowCursor(w);
  if (k == kKeyReturn) {  // 0x0D -> event 0x26 with the cursor
    const int id = comboOpen_, line = comboCursor_;
    comboCloseList();
    comboChoose(id, line);
  } else if (k == kKeyEscape) {
    // FUN_00567850 0x56787f: FUN_0055bd50 with ECX = 0 = keyboard focus to nobody (FUN_0055bd10); the combo box gets
    // event 0x19 (focus lost) and closes the open list (FUN_00567760) - nothing else (A140, confirmed)
    comboCloseList();
  }
  return true;
}
}  // namespace sarac
