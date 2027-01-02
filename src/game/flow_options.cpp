// FrontEnd (game/flow.h), options: sound, detail, graphics, key schemes, peripherals and joystick calibration.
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


float FrontEnd::soundGain() const {
  const float m = audio.on[2] ? audio.level[2] / 16.0f : 0.0f;
  return audio.on[0] ? audio.level[0] / 16.0f * m : 0.0f;
}

float FrontEnd::musicGain() const {
  const float m = audio.on[2] ? audio.level[2] / 16.0f : 0.0f;
  return audio.on[1] ? audio.level[1] / 16.0f * m : 0.0f;
}

void FrontEnd::applyAudio() {
  if (mixer_) {
    mixer_->masterVolume = 0.8f * soundGain();
    mixer_->filter = audio.filter;
  }
  if (onMusicVolume) onMusicVolume(musicGain());
}

// sarac.cfh = the 0x9B bytes at DAT_0060f288 (FUN_00427390(1) reads them when the file has exactly 0x9B bytes, else
// FUN_004274b0 writes the current values). FUN_004271c0 (defaults): +0/+1 video mode 3, +2 Detailstufe 1, +6/+A/+E/
// +12/+16 ground / object textures, lights, visual effects, explosions 1, +1A mapping 0, +1E resolution 1 (byte), +1F
// size 5 (byte), +20 0, +21/+25/+29 sound / music / master on 1, +2D/+31/+35 levels 12, +39..+55 0, +59/+5D 1,
// +61 25000, +65/+8B 0, +97 1.7f (all int32 little endian unless noted).
std::array<uint8_t, 0x9B> FrontEnd::defaultConfig() {
  std::array<uint8_t, 0x9B> c{};
  auto put = [&](int o, uint32_t v) { for (int k = 0; k < 4; ++k) c[size_t(o + k)] = uint8_t(v >> (8 * k)); };
  c[0] = 3;
  c[1] = 3;
  for (int o : {2, 6, 0xA, 0xE, 0x12, 0x16}) put(o, 1);
  c[0x1E] = 1;
  c[0x1F] = 5;
  for (int o : {0x21, 0x25, 0x29}) put(o, 1);
  for (int o : {0x2D, 0x31, 0x35}) put(o, 12);
  put(0x59, 1);
  put(0x5D, 1);
  put(0x61, 25000);
  put(0x97, 0x3FD9999A);
  return c;
}

void FrontEnd::loadOptions() {
  if (saveDir.empty()) { applyAudio(); return; }
  std::array<uint8_t, 0x9B> c = defaultConfig();
  std::ifstream f(saveDir / "sarac.cfh", std::ios::binary);
  const bool have = f && f.read(reinterpret_cast<char*>(c.data()), std::streamsize(c.size())) &&
                    f.peek() == std::char_traits<char>::eof();
  if (!have) c = defaultConfig();  // FUN_00427390: another size -> the defaults stay (and are written)
  cfg_ = c;
  auto get = [&](int o) { return int32_t(uint32_t(c[size_t(o)]) | uint32_t(c[size_t(o + 1)]) << 8 |
                                         uint32_t(c[size_t(o + 2)]) << 16 | uint32_t(c[size_t(o + 3)]) << 24); };
  for (int i = 0; i < 3; ++i) {
    audio.on[i] = get(0x21 + 4 * i) != 0;
    audio.level[i] = std::clamp(get(0x2D + 4 * i), 0, 16);
  }
  audio.filter = std::clamp(int(c[0x20]), 0, 2);  // DAT_0060f2a8 (byte)
  GraphicOptions g;
  g.detail = get(2) != 0;
  g.ground = get(6) != 0;
  g.objects = get(0xA) != 0;
  g.lights = get(0xE) != 0;
  g.visual = get(0x12) != 0;
  g.explosions = get(0x16) != 0;
  g.mapping = get(0x1A) != 0;
  g.resolution = std::clamp(int(c[0x1E]), 1, 3);
  g.size = std::clamp(int(c[0x1F]), 1, 5);
  g.screen = graphics.screen;  // A316: not in sarac.cfh (the platform keeps it)
  graphics = g;
  // key scheme (FUN_004719c0): name DAT_0060f2ed = +0x65 (up to +0x97); with +0x5D (DAT_0060f2e5, set in the
  // defaults) GAME.KBD + FUN_00471950, else "<dir><name>.kbdv" - unreadable (e.g. "Default") keeps the linked table.
  // Afterwards +0x5D = 0 and the file is written (FUN_004274b0)
  keySchemeName_.clear();
  for (size_t i = 0x65; i < 0x97 && c[i]; ++i) keySchemeName_ += char(c[i]);
  // joystick flags (FUN_004719c0 0x471a..): +0x5D (first start) switches on what the device offers; else the flags the
  // device cannot serve are cleared. DAT_0063a7c8 (DirectInput ready) is taken as set (**assumption** A181): +0x4D 0,
  // force feedback = device bit 0x40. Afterwards sarac.cfh and periph.cfh are written (FUN_004274b0 / FUN_00427660).
  joyOpts.stick = get(0x3D) != 0;
  joyOpts.rudder = get(0x41) != 0;
  joyOpts.throttle = get(0x45) != 0;
  joyOpts.ff = get(0x49) != 0;
  joyOpts.di = get(0x4D) != 0;
  loadJoyCalib();
  if (get(0x5D) != 0) {
    if (!joyCaps.present) {
      joyOpts.di = joyOpts.ff = joyOpts.stick = false;
    } else {
      joyOpts.stick = true;
      joyOpts.di = false;
      joyOpts.ff = joyCaps.ff;
    }
    joyOpts.rudder = joyCaps.rudder;
    joyOpts.throttle = joyCaps.throttle;
  } else {
    if (joyOpts.stick) {
      if (!joyCaps.present) joyOpts.stick = joyOpts.ff = joyOpts.di = false;
      else if (!joyCaps.ff) joyOpts.ff = false;
    }
    if (joyOpts.rudder && !joyCaps.rudder) joyOpts.rudder = false;
    if (joyOpts.throttle && !joyCaps.throttle) joyOpts.throttle = false;
  }
  if (get(0x5D) != 0) {
    keymap.resetDefaults();
  } else {
    keymap.resetBuiltIn();
    keymap.loadScheme(keySchemeFile(keySchemeName_));
  }
  for (int k = 0; k < 4; ++k) cfg_[size_t(0x5D + k)] = 0;
  saveOptions();
  saveJoyCalib();
  applyAudio();
}

void FrontEnd::toggleDetail() { setDetail(!graphics.detail); }  // key Shift+F1 FUN_004606b0

void FrontEnd::setDetail(int d) {  // dialog case 0x26 (detail = cursor != 1) / FUN_004606b0: the presets
  graphics.detail = d;
  const bool hi = graphics.detail != 0;
  graphics.ground = true;
  graphics.size = 5;
  graphics.objects = graphics.lights = graphics.visual = graphics.explosions = hi;
  graphics.mapping = hi ? 0 : 1;
  graphics.resolution = hi ? 1 : 2;
}

void FrontEnd::lowerResolution() {  // key Shift+F8 FUN_00530570: 1 -> 2 (only at full size) -> 3 -> 1
  if (graphics.resolution == 1 && graphics.size != 5) return;
  if (!graphics.screen.empty()) return;  // A316: the stages belong to 640x480
  graphics.resolution = graphics.resolution % 3 + 1;
}

void FrontEnd::reloadSchemeName() {  // FUN_00427390(1): DAT_0060f288 from sarac.cfh, another size -> written
  if (saveDir.empty()) return;
  std::array<uint8_t, 0x9B> c{};
  std::ifstream f(saveDir / "sarac.cfh", std::ios::binary);
  if (!(f && f.read(reinterpret_cast<char*>(c.data()), std::streamsize(c.size())) &&
        f.peek() == std::char_traits<char>::eof())) {
    saveOptions();
    return;
  }
  keySchemeName_.clear();
  for (size_t i = 0x65; i < 0x97 && c[i]; ++i) keySchemeName_ += char(c[i]);
}

bool FrontEnd::saveOptions() const {
  if (saveDir.empty()) return false;
  std::array<uint8_t, 0x9B> c = cfg_;
  auto put = [&](int o, int32_t v) { for (int k = 0; k < 4; ++k) c[size_t(o + k)] = uint8_t(uint32_t(v) >> (8 * k)); };
  for (int i = 0; i < 3; ++i) {
    put(0x21 + 4 * i, audio.on[i] ? 1 : 0);
    put(0x2D + 4 * i, audio.level[i]);
  }
  put(2, graphics.detail);
  put(6, graphics.ground);
  put(0xA, graphics.objects);
  put(0xE, graphics.lights);
  put(0x12, graphics.visual);
  put(0x16, graphics.explosions);
  put(0x1A, graphics.mapping);
  c[0x1E] = uint8_t(graphics.resolution);
  c[0x1F] = uint8_t(graphics.size);
  c[0x20] = uint8_t(audio.filter);
  put(0x3D, joyOpts.stick);
  put(0x41, joyOpts.rudder);
  put(0x45, joyOpts.throttle);
  put(0x49, joyOpts.ff);
  put(0x4D, joyOpts.di);
  for (size_t i = 0x65; i < 0x97; ++i) c[i] = 0;  // DAT_0060f2ed (50 bytes up to the next field +0x97)
  for (size_t i = 0; i < keySchemeName_.size() && i < 0x97 - 0x65 - 1; ++i) c[0x65 + i] = uint8_t(keySchemeName_[i]);
  std::ofstream f(saveDir / "sarac.cfh", std::ios::binary);
  f.write(reinterpret_cast<const char*>(c.data()), std::streamsize(c.size()));
  return bool(f);
}

bool FrontEnd::optionsClick(int x, int y) {
  if (state_ == State::CodeName && view_ && !view_->hidden.count(20) && comboClick(x, y)) return true;  // arena
  if (state_ == State::Options && optionsPage_ == 1 && view_) return periphClick(x, y);
  if (state_ == State::Options && optionsPage_ == 3 && view_) return graphicsClick(x, y);
  if (state_ == State::Options && optionsPage_ == 4 && view_) return keySetClick(x, y);
  if (state_ != State::Options || optionsPage_ != 2 || !view_) return false;
  if (comboClick(x, y)) return true;
  for (const Widget& w : view_->dlg.widgets) {
    const bool in = x >= w.x && x < w.x + std::max(w.w, 20) && y >= w.y && y < w.y + std::max(w.h, 20);
    if (!in) continue;
    for (int i = 0; i < 3; ++i) {
      const int box = 17 + 17 * i;
      if (w.tag == 'k' && w.id == box) {  // FUN_004ccd80 case 0x2b/0x2c: check box
        audio.on[i] = !audio.on[i];
        applyAudio();
        return true;
      }
      if (w.tag == 'a' && w.id > box && w.id <= box + 16 && audio.on[i]) {  // case 0x1a: bar button
        audio.level[i] = w.id - box;
        applyAudio();
        return true;
      }
    }
  }
  return false;
}

namespace {
bool sameText(const std::string& a, const std::string& b) {  // _strcmpi
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i)
    if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i]))) return false;
  return true;
}
}  // namespace

std::filesystem::path FrontEnd::keySchemeFile(const std::string& name) const {
  // the original's file names are case-insensitive (Windows) - an existing file of another spelling is the
  // same scheme (case-sensitive file systems: Linux)
  std::error_code ec;
  for (const auto& e : std::filesystem::directory_iterator(saveDir, ec)) {
    const std::filesystem::path& p = e.path();
    if (sameText(p.extension().string(), ".kbdv") && sameText(p.stem().string(), name)) return p;
  }
  return saveDir / (name + ".kbdv");  // "%s%s.kbdv" with the player directory DAT_0060e5e8
}

void FrontEnd::keySetRow(int row) {  // FUN_004641a0: "%s" of the name, then both bindings (FUN_0048fea0)
  if (!view_ || row < 0 || row >= int(keyRows_.size())) return;
  const KeyCommand& c = keymap.commands()[size_t(keyRows_[size_t(row)])];
  auto& lines = view_->linesOverride[kKeyList];
  if (int(lines.size()) <= row) lines.resize(size_t(row) + 1);
  lines[size_t(row)] = catalog_.text(c.text) + "\t" + keymap.keyName(c.bind[0]) + "\t" + keymap.keyName(c.bind[1]);
}

void FrontEnd::keySetRows() {
  for (int r = 0; r < int(keyRows_.size()); ++r) keySetRow(r);
}

void FrontEnd::keySetLoad() {  // FUN_00463dc0: Default = GAME.KBD + FUN_00471950, else "<dir><name>.kbdv"
  if (keyScheme_ == 0) return;
  if (keyScheme_ == 1) keymap.resetDefaults();
  else if (size_t(keyScheme_ - 1) < keySchemes_.size()) keymap.loadScheme(keySchemeFile(keySchemes_[size_t(keyScheme_ - 1)]));
  keySetRows();
}

void FrontEnd::keySetCombo(bool init) {  // FUN_00463f90 (ECX = init)
  keySchemes_ = {keymap.defaultSchemeName()};
  if (init) keyScheme_ = sameText(keymap.defaultSchemeName(), keySchemeName_) ? 1 : 0;
  // _findfirst("<dir>*.kbdv"): files of version DAT_006351f8 = 1 (FUN_0048fb40), name without the extension.
  // **assumption** (A171): the directory order of the era's FAT file systems = creation order (oldest first; a
  // rewritten file keeps its slot) - taken from the birth time where the file system has one, else the write time
  auto created = [](const std::filesystem::path& p, std::error_code& ec) -> long long {
#if defined(_WIN32)
    struct _stat64 st{};  // NTFS / FAT: st_ctime is the creation time
    (void)ec;
    if (::_wstat64(p.c_str(), &st) != 0) return 0;
    return (long long)st.st_ctime * 1000000000LL;
#else
    struct stat st{};
    if (::stat(p.c_str(), &st) != 0) return 0;
#ifdef __APPLE__
    (void)ec;
    return (long long)st.st_birthtimespec.tv_sec * 1000000000LL + st.st_birthtimespec.tv_nsec;
#else
    (void)ec;
    return (long long)st.st_mtim.tv_sec * 1000000000LL + st.st_mtim.tv_nsec;
#endif
#endif
  };
  std::vector<std::pair<long long, std::string>> files;
  std::error_code ec;
  if (!saveDir.empty())
    for (const auto& e : std::filesystem::directory_iterator(saveDir, ec)) {
      const auto p = e.path();
      if (!e.is_regular_file() || !sameText(p.extension().string(), ".kbdv")) continue;
      if (Keymap::schemeVersion(p) != 1) continue;
      files.push_back({created(p, ec), p.stem().string()});
    }
  std::stable_sort(files.begin(), files.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
  for (const auto& f : files) {
    keySchemes_.push_back(f.second);
    if (init && keyScheme_ == 0 && sameText(f.second, keySchemeName_)) keyScheme_ = int(keySchemes_.size());
  }
  if (init && keyScheme_ == 0) {
    keyScheme_ = 1;
    keySetLoad();
  }
  if (!view_) return;
  for (Widget& w : view_->dlg.widgets)
    if (w.id == kKeyCombo && w.tag == 'j') {
      w.texts.resize(2);
      w.texts.insert(w.texts.end(), keySchemes_.begin(), keySchemes_.end());
    }
}

void FrontEnd::keySetComboRefill() {  // FUN_00464130: refill, the selection at most the last line, reload it
  keySetCombo(false);
  if (int(keySchemes_.size()) < keyScheme_) --keyScheme_;
  keySetLoad();
}

void FrontEnd::keySetButtons() {  // FUN_00464500: 4 Lösche / 5 Widerrufe only for a scheme file (vtable +0x18)
  if (!view_) return;
  const bool on = keyScheme_ > 1;
  const uint16_t col = on ? uint16_t(0x17FB) : uint16_t((150 >> 3) << 11 | (150 >> 2) << 5 | (150 >> 3));
  for (int id : {4, 5}) {
    view_->textColor[id] = col;
    if (on) view_->disabled.erase(id);
    else view_->disabled.insert(id);
  }
}

void FrontEnd::keySetOpen() {  // FUN_00462fb0 event 0x0D
  if (!view_) return;
  view_->textOverride[10] = catalog_.text(88);  // DAT_006351e0[DAT_006351fc], title 0 of SetupKeyboard
  keyRows_.clear();
  view_->linesOverride[kKeyList].clear();
  for (size_t i = 0; i < keymap.commands().size(); ++i)
    if (keymap.commands()[i].context & 4) keyRows_.push_back(int(i));
  keySetRows();
  view_->lineScroll[kKeyList] = 0;
  view_->lineHighlight.erase(kKeyList);
  view_->cellCursor[kKeyList] = 0;
  view_->cellColumns[kKeyList] = {2, 3};  // FUN_00563dd0(2, 1) / (3, 1)
  view_->cellCursorColour = uint16_t((192 >> 3) << 11 | (192 >> 2) << 5 | (192 >> 3));  // +0x54 = Gfx_Rgb(0xC0..)
  keySetCombo(true);
  keySetButtons();
  keyCap_ = {};
  keyNewThenCapture_ = false;
  // event 0x11 (drawn under the widgets): darkening 20 around the scheme row (list x - 5, Neu y - 5, list width
  // + 10, Neu height + 10) and around headings + list (list x - 5, heading 40 y - 5, list width + 10, list height
  // + 0x23); a 1 px line (16, 252, 220) of list width + 11 at (list x - 5, list y - 5). List width includes the
  // scroller (in_ECX[5] += its width, FUN_005632d0)
  keySetBg_.assign(size_t(kScreenW) * kScreenH, 0);
  if (const Image* bg = ui_.image(view_->dlg.background); bg && bg->bpp == 2)
    for (int y = 0; y < std::min(kScreenH, bg->height); ++y)
      for (int x = 0; x < std::min(kScreenW, bg->width); ++x)
        keySetBg_[size_t(y) * kScreenW + x] = bg->pixels16[size_t(y) * bg->width + x];
  int lx = 0, ly = 0, lw = 0, lh = 0, nx = 0, ny = 0, nw = 0, nh = 0, hx = 0, hy = 0, hw = 0, hh = 0;
  debugWidgetRect(kKeyList, lx, ly, lw, lh);
  debugWidgetRect(3, nx, ny, nw, nh);
  debugWidgetRect(40, hx, hy, hw, hh);
  if (const auto sb = ui_.scrollBar(*view_, kKeyList)) lw += sb->width();
  const Font* f = ui_.font(13);
  const int rows = 17, sp = 3;  // fields 0 / 15 of list 1
  const int boxH = (f ? f->height : 13) * rows + (rows + 1) * sp;
  auto darken = [&](int x0, int y0, int w, int h, int amount) {
    for (int y = std::max(0, y0); y < std::min(kScreenH, y0 + h); ++y)
      for (int x = std::max(0, x0); x < std::min(kScreenW, x0 + w); ++x) {
        uint16_t& p = keySetBg_[size_t(y) * kScreenW + x];
        const int d = amount * 4;
        const int r = std::max(0, ((p >> 11) << 3) - d), g = std::max(0, (((p >> 5) & 63) << 2) - d),
                  b = std::max(0, ((p & 31) << 3) - d);
        p = uint16_t((r >> 3) << 11 | (g >> 2) << 5 | (b >> 3));
      }
  };
  darken(lx - 5, ny - 5, lw + 10, nh + 10, 20);
  darken(lx - 5, hy - 5, lw + 10, boxH + 0x23, 20);
  for (int x = lx - 5; x < lx - 5 + lw + 11; ++x)
    if (x >= 0 && x < kScreenW && ly - 5 >= 0) keySetBg_[size_t(ly - 5) * kScreenW + x] = 0x17FB;
  view_->externalBackground = &keySetBg_;
}

void FrontEnd::keySetDoubleClick() {  // FUN_00462fb0 case 1, event 0x28
  const auto hl = view_->lineHighlight.find(kKeyList);
  const int col = view_->cellCursor[kKeyList];
  if (keyCap_.active || hl == view_->lineHighlight.end() || col <= 1) return;
  if (keyScheme_ == 1) {  // Default cannot be changed: first a new scheme (DAT_0063521c = 1, FUN_004644a0)
    keyNewThenCapture_ = true;
    subName_.clear();
    openSub("DLG\\OPTIONS\\KEY_SET\\NEW_KEY.DLG", 1);
    return;
  }
  // FUN_00462a00 overlay, old binding kept (DAT_00635210 / DAT_00635214), FUN_0048fe40 starts FUN_0048fb90
  const int cmd = keyRows_[size_t(hl->second)];
  keyCap_ = {true, cmd, col - 2, 0, keymap.commands()[size_t(cmd)].bind[size_t(col - 2)]};
}

void FrontEnd::captureKey(int dik, int mods) {  // FUN_0048fb90: key down
  (void)mods;
  if (!keyCap_.active) return;
  if (dik == 0x01) { keySetCaptured(true); return; }                     // Esc: cancelled
  if (dik == 0x1D || dik == 0x2A || dik == 0x36 || dik == 0x38) return;  // modifiers alone: still waiting
  if (dik > 0 && dik < 0x80) keyCap_.pending = dik;
}

void FrontEnd::captureKeyUp(int dik, int mods) {  // FUN_0048fb90 takes the key on its release
  if (!keyCap_.active || !keyCap_.pending || dik != keyCap_.pending) return;
  KeyCommand& c = keymap.commands()[size_t(keyCap_.cmd)];
  KeyBinding& b = c.bind[size_t(keyCap_.col)];
  // new modifier bits = held Ctrl/Shift/Alt | the one-press bit 8 of the old binding (of the other one when this
  // one was empty)
  const int once = (b.key == 0x7F ? c.bind[size_t(1 - keyCap_.col)].mod : b.mod) & 8;
  b = KeyBinding{(mods & 7) | once, dik};
  keySetCaptured(false);
}

void FrontEnd::keySetCaptured(bool cancelled) {  // FUN_00464290
  const int cmd = keyCap_.cmd, col = keyCap_.col;
  keyCap_.active = false;
  if (cancelled) {
    // a cancelled capture right after NEW_KEY replays the delete answer (DAT_00635220 = 2, event 0x2E): with the last
    // yes/no box answered "Ja" (DAT_006200b0 == 1) the new scheme is deleted again
    if (keyNewThenCapture_) {
      keyNewThenCapture_ = false;
      if (lastAnswer_ == 1 && keyScheme_ > 1) {
        std::error_code ec;
        std::filesystem::remove(keySchemeFile(keySchemes_[size_t(keyScheme_ - 1)]), ec);
        keySetComboRefill();
        keySetButtons();
      }
    }
    return;
  }
  for (int r = 0; r < int(keyRows_.size()); ++r)
    if (keyRows_[size_t(r)] == cmd) { keySetRow(r); break; }
  keyNewThenCapture_ = false;
  const KeyBinding nb = keymap.commands()[size_t(cmd)].bind[size_t(col)];
  if (nb.key == 0x7F) return;
  // another command (context bit 0 set, bit 1 clear) with the same key and Ctrl/Shift/Alt bits -> BUG_KEY.DLG
  for (size_t i = 0; i < keymap.commands().size(); ++i) {
    const KeyCommand& o = keymap.commands()[i];
    if (int(i) == cmd || !(o.context & 1) || (o.context & 2)) continue;
    for (int k = 0; k < 2; ++k)
      if (o.bind[size_t(k)].key == nb.key && ((o.bind[size_t(k)].mod ^ nb.mod) & 7) == 0) {
        keyOther_ = int(i);
        keyOtherCol_ = k;
        keyCap_.cmd = cmd;
        keyCap_.col = col;
        subName_ = catalog_.text(o.text);
        openSub("DLG\\OPTIONS\\KEY_SET\\BUG_KEY.DLG", 3);
        if (sub_) sub_->view.textOverride[2] = subName_;  // FUN_00462be0 0x0D: STATIC_TEXT 2
        return;
      }
  }
}

void FrontEnd::keySetChoose(int line) {  // combo 2 event 0x26: save the scheme left, load the chosen one
  if (keyScheme_ > 1 && size_t(keyScheme_ - 1) < keySchemes_.size())
    keymap.save(keySchemeFile(keySchemes_[size_t(keyScheme_ - 1)]));
  keyScheme_ = line + 1;
  keySetLoad();
  keySetButtons();
}

void FrontEnd::keySetButton(int id) {
  if (view_ && view_->disabled.count(id)) return;
  switch (id) {
    case 3:  // Neu
      subName_.clear();
      openSub("DLG\\OPTIONS\\KEY_SET\\NEW_KEY.DLG", 1);
      break;
    case 4:  // Lösche: question 85 (FUN_004351c0 font 13, darkening 50, pads 0x2D / 0x23, (200, 0, 0), no frame)
      if (keyScheme_ > 1)
        showQuestion(catalog_.text(85), [this](bool yes) {
          if (!yes) { keyNewThenCapture_ = false; return; }
          std::error_code ec;
          std::filesystem::remove(keySchemeFile(keySchemes_[size_t(keyScheme_ - 1)]), ec);
          keySetComboRefill();
          keySetButtons();
        }, QuestionStyle{13, 50, 100, 0x2D, 0x23, uint16_t(200 >> 3 << 11), false});
      break;
    case 5:  // Widerrufe Änderungen
      keySetLoad();
      keyNewThenCapture_ = false;
      break;
    case 6:  // Ok: the selected scheme becomes the setting (DAT_00635200), a file scheme is saved
      if (keyScheme_ > 0) {
        keySchemeName_ = keySchemes_[size_t(keyScheme_ - 1)];
        if (keyScheme_ > 1) keymap.save(keySchemeFile(keySchemeName_));
      }
      // FUN_00462fb0 case 6: the name goes to DAT_0060f2ed (sarac.cfh +0x65) in memory only; PERIPH Ok (0x3C) writes
      // it (FUN_004274b0), PERIPH Abbrechen (0x3D) reads the file again (FUN_00427390(1)) - the table stays loaded
      optionsPage_ = 1;
      enter(State::Options);
      break;
    case 7:  // Abbrechen: the selected scheme again
      keySetLoad();
      optionsPage_ = 1;
      enter(State::Options);
      break;
    default: break;
  }
}

void FrontEnd::keySetNewName() {  // FUN_00462fb0 event 0x2E, DAT_00635220 = 1
  std::string name = subName_;
  // FUN_0045f480: spaces around removed; empty or with one of / * ? " < > | -> refused
  const size_t a = name.find_first_not_of(' '), e = name.find_last_not_of(' ');
  name = a == std::string::npos ? std::string() : name.substr(a, e - a + 1);
  if (name.empty() || name.find_first_of("/*?\"<>|") != std::string::npos) { keyNewThenCapture_ = false; return; }
  // an extension other than ".kbdv" is cut off
  if (const size_t dot = name.rfind('.'); dot != std::string::npos && !sameText(name.substr(dot), ".kbdv"))
    name.erase(dot);
  if (name.empty()) { keyNewThenCapture_ = false; return; }
  subName_ = name;
  for (size_t i = 0; i < keySchemes_.size(); ++i)
    if (sameText(keySchemes_[i], name)) {
      if (i == 0) {  // "Default": select it (DAT_0063521c stays)
        keyScheme_ = 1;
        keySetLoad();
        keySetButtons();
        return;
      }
      openSub("DLG\\OPTIONS\\KEY_SET\\SCH_EXI.DLG", 4);
      return;
    }
  keymap.save(keySchemeFile(name));
  keyScheme_ = int(keySchemes_.size()) + 1;  // the new last line
  keySetComboRefill();
  keySetButtons();
  if (keyNewThenCapture_) keySetDoubleClick();  // the double click again (ECX 0x28), now on the file scheme
}

void FrontEnd::keySetOverwrite() {  // DAT_00635220 = 4, Ok (1) of SCH_EXI
  std::string name = subName_;
  if (const size_t dot = name.rfind('.'); dot != std::string::npos && !sameText(name.substr(dot), ".kbdv"))
    name.erase(dot);
  for (size_t i = 0; i < keySchemes_.size(); ++i)
    if (sameText(keySchemes_[i], name)) { keyScheme_ = int(i) + 1; break; }
  keymap.save(keySchemeFile(name));
  keySetComboRefill();
  keySetButtons();
  if (keyNewThenCapture_) keySetDoubleClick();
}

bool FrontEnd::keySetClick(int x, int y) {
  if (!okBox_.empty()) return false;
  if (keyCap_.active) { keySetCaptured(true); return true; }  // FUN_0048fb90: a mouse click cancels
  if (comboClick(x, y)) return true;
  if (comboOpen_) return true;
  return ui_.listClick(*view_, kKeyList, x, y);  // event 1 -> row / column cursor (0x26: nothing to do)
}

bool FrontEnd::keySetKey(int k) {  // LIST_BOX keys (SDL keycodes -> DIK), others as event 0x16 to the dialog
  int dik = 0;
  switch (k) {
    case 0x40000052: dik = 0x48; break;  // up
    case 0x40000051: dik = 0x50; break;  // down
    case 0x4000004B: dik = 0x49; break;  // page up
    case 0x4000004E: dik = 0x51; break;  // page down
    case 0x40000050: dik = 0x4B; break;  // left
    case 0x4000004F: dik = 0x4D; break;  // right
    case 0x7F: dik = 0x53; break;        // Entf
    default: return false;
  }
  if (ui_.listKey(*view_, kKeyList, dik)) return true;
  if (dik == 0x53) {  // event 0x16 -0x53: clear the binding under the column cursor of a file scheme
    const auto hl = view_->lineHighlight.find(kKeyList);
    const int col = view_->cellCursor[kKeyList];
    if (keyScheme_ > 1 && hl != view_->lineHighlight.end() && col > 1) {
      KeyBinding& b = keymap.commands()[size_t(keyRows_[size_t(hl->second)])].bind[size_t(col - 2)];
      b.key = 0x7F;
      b.mod &= 0xF8;
      keySetRow(hl->second);
    }
    return true;
  }
  return false;
}

void FrontEnd::drawKeySet(Framebuffer& fb) {  // FUN_00462a00: centred black box with texts 86 / 87 in white
  if (!keyCap_.active) return;
  const Font* f = ui_.fontId(21);
  if (!f) return;
  const std::string t1 = catalog_.text(86), t2 = catalog_.text(87);
  const int w = std::max(f->textWidth(t1), f->textWidth(t2)) + 30, h = 2 * f->height + 30;
  const int x = (kScreenW - w) / 2, y = (kScreenH - h) / 2;
  for (int iy = std::max(0, y); iy < std::min(kScreenH, y + h); ++iy)
    for (int ix = std::max(0, x); ix < std::min(kScreenW, x + w); ++ix) fb.set(ix, iy, 0);
  ui_.drawText(fb, *f, x + (w - f->textWidth(t1)) / 2, y + 10, t1, 0xFFFF);
  ui_.drawText(fb, *f, x + (w - f->textWidth(t2)) / 2, y + f->height + 20, t2, 0xFFFF);
}

// ---- joystick: PERIPH.DLG (FUN_004cf520) and the calibration screens (docs/gameplay/17_input.md) ----
void FrontEnd::loadJoyCalib() {
  if (!saveDir.empty()) joy::loadCalib(saveDir / "periph.cfh", joyCalib);
}

bool FrontEnd::saveJoyCalib() const {
  return !saveDir.empty() && joy::saveCalib(saveDir / "periph.cfh", joyCalib);
}

void FrontEnd::applyJoyCaps() {  // FUN_004cf520 0x15 (also after 0x3C Ok / 0x3D Abbrechen)
  if (!joyCaps.present) joyOpts.stick = false;
  if (!joyCaps.rudder) joyOpts.rudder = false;
  if (!joyCaps.throttle) joyOpts.throttle = false;
  if (!joyCaps.ff) joyOpts.ff = false;
}

void FrontEnd::periphCheck(int id, bool on) { if (view_) view_->checks[id] = on; }

void FrontEnd::periphSetButton(int id, bool on) {  // vtable +0x18(on), +0x4C..+0x4E
  if (!view_) return;
  view_->textColor[id] = on ? uint16_t(0x17FB) : rgb565(150, 150, 150);
  if (on) view_->disabled.erase(id);
  else view_->disabled.insert(id);
}

void FrontEnd::periphOpen() {  // FUN_004cf520 0x0D
  if (!view_) return;
  joyBackup_ = joyOpts;
  const uint16_t grey = rgb565(150, 150, 150);
  periphCheck(20, joyOpts.stick);
  periphCheck(30, joyOpts.rudder);
  periphCheck(40, joyOpts.throttle);
  periphCheck(70, joyOpts.ff);
  if (!joyCaps.ff) {  // label 71 (150,150,170), check box 70 (150,150,150) and off
    view_->textColor[71] = rgb565(150, 150, 170);
    view_->textColor[70] = grey;
    view_->disabled.insert(70);
  }
  if (!joyOpts.stick) view_->disabled.insert(70);
  periphSetButton(21, joyOpts.stick);
  periphSetButton(31, joyOpts.rudder);
  periphSetButton(41, joyOpts.throttle);
  if (!joyCaps.present) {  // DAT_0063a358 == 0: everything off and grey
    joyOpts.rudder = joyOpts.throttle = joyOpts.ff = joyOpts.di = false;
    for (int id : {20, 30, 40}) {
      view_->disabled.insert(id);
      periphCheck(id, false);
      view_->textColor[id] = grey;
      periphSetButton(id + 1, false);
      view_->textColor[id + 2] = grey;
    }
  }
  for (int id : {30, 40})  // no rudder (bit 0x80) / throttle (0x100): check box off, button and label grey
    if (!(id == 30 ? joyCaps.rudder : joyCaps.throttle)) {
      view_->disabled.insert(id);
      view_->textColor[id] = grey;
      view_->textColor[id + 1] = grey;
      view_->textColor[id + 2] = grey;
    }
}

bool FrontEnd::periphClick(int x, int y) {  // CHECK_BOX toggles, then 0x2B (on) / 0x2C (off)
  for (const Widget& w : view_->dlg.widgets) {
    if (w.tag != 'k' || view_->hidden.count(w.id) || view_->disabled.count(w.id)) continue;
    if (x < w.x || x >= w.x + 16 || y < w.y || y >= w.y + 16) continue;
    const bool on = !view_->checks[w.id];
    periphCheck(w.id, on);
    auto stickOn = [&] {  // FUN_004cf3b0
      joyOpts.stick = true;
      periphSetButton(21, true);
      periphCheck(20, true);
      if (joyCaps.ff) view_->disabled.erase(70);
    };
    switch (w.id) {
      case 20:
        joyOpts.stick = on;
        periphSetButton(21, on);
        if (!on) {
          joyOpts.rudder = joyOpts.throttle = joyOpts.ff = joyOpts.di = false;
          for (int c : {30, 40})
            if (view_->checks[c]) { periphCheck(c, false); periphSetButton(c + 1, false); }
          periphCheck(70, false);
          view_->disabled.insert(70);
        } else if (joyCaps.ff) {
          view_->disabled.erase(70);
          view_->textColor[71] = 0x17FB;  // (16,252,220)
        }
        break;
      case 30: case 40:
        if (!joyCaps.present) break;
        (w.id == 30 ? joyOpts.rudder : joyOpts.throttle) = on;
        periphSetButton(w.id + 1, on);
        if (on && !joyOpts.stick) stickOn();
        break;
      case 70:
        if (joyCaps.present && joyOpts.stick) joyOpts.ff = on;
        break;
      default: break;
    }
    return true;
  }
  return false;
}

// FUN_0040d3c0 / FUN_0040d7e0 / FUN_0040db50 with ECX 0: start (stick: poll FUN_0048d7c0 ok, rudder DAT_0063a348,
// throttle DAT_0063a34c; not while another one runs, DAT_006030d0). The frame handler DAT_0063514c is replaced; a
// window 610 x 200 centred (darkening 50, font 21) shows two texts in (16,252,220) at +40 / +120.
void FrontEnd::calibStart(int kind) {
  if (calib_.kind != 0) return;
  if ((kind == 1 && !joyRaw.ok) || (kind == 2 && !joyCaps.rudder) || (kind == 3 && !joyCaps.throttle)) return;
  calib_ = CalibState{kind, 0, false};
}

namespace {
// texts of the steps (DAT_0060e914..e938 = TEXTS 73..82)
int calibText(int kind, int step, int line) {
  if (kind == 1) return line == 0 ? 73 + step : 74;
  if (kind == 2) return line == 0 ? (step == 0 ? 77 : step == 1 ? 79 : 80) : 78;
  return line == 0 ? 81 + step : 78;
}
}  // namespace

void FrontEnd::calibKey(int sdlKeycode) {
  if (calib_.kind == 0) return;
  joy::Calib& c = joyCalib;
  auto finish = [&](bool ok, int errText) {  // ECX 100 / 0x65: check, then FUN_00427660 or the box + FUN_00427570
    calib_ = CalibState{};
    if (ok) { saveJoyCalib(); return; }
    loadJoyCalib();
    // FUN_004351c0(font 21, darkening 50, pads 30 / 35, white text FUN_00426e90, frame, one text button 84 "O.K."
    // of width 100)
    QuestionStyle st{21, 50, 100, 30, 35, 0xFFFF, true};
    st.buttons = 1;
    st.text1 = 84;
    showQuestion(catalog_.text(errText), [](bool) {}, st);
  };
  if (calib_.kind == 1) {  // FUN_0040d210..: a character event (FUN_0045afc0, types 2/3) -> ECX 100: ends, no save
    // A182: characters, F1..F12, navigation keys (not modifiers)
    if (joy::calibAbortKey(sdlKeycode)) calib_ = CalibState{};
    return;
  }
  if (sdlKeycode == kKeyEscape) {  // FUN_0048f560 == 0x1B -> ECX 100: the check with the current values
    if (calib_.kind == 2) finish(c.rMin < c.rC && c.rC < c.rMax, 605);
    else finish(c.zMin < c.zMax, 606);
    return;
  }
  if (sdlKeycode != kKeyReturn || !joyRaw.ok) return;  // 0x0D with a successful poll (FUN_0048d7c0)
  if (calib_.kind == 2) {
    if (calib_.step == 0) c.rMin = joyRaw.r;        // FUN_0040d6a0: a310
    else if (calib_.step == 1) c.rMax = joyRaw.r;   // FUN_0040d710: a324
    else c.rC = joyRaw.r;                           // FUN_0040d780: a2dc
    if (++calib_.step == 3) finish(c.rMin < c.rC && c.rC < c.rMax, 605);
  } else {
    if (calib_.step == 0) c.zMax = joyRaw.z;        // FUN_0040da80: a314 ("Gashebel komplett zurückziehen")
    else c.zMin = joyRaw.z;                         // FUN_0040daf0: a33c
    if (++calib_.step == 2) finish(c.zMin < c.zMax, 606);
  }
}

void FrontEnd::calibFrame() {  // FUN_0040d210 / FUN_0040d2a0 / FUN_0040d330: buttons 1..4 (DAT_0063a7e4 & 0xF)
  if (calib_.kind != 1 || !joyRaw.ok) return;
  joy::Calib& c = joyCalib;
  const bool b = (joyRaw.buttons & 0xF) != 0;
  if (!calib_.pressed) {
    if (!b) return;
    if (calib_.step == 0) { c.xMin = joyRaw.x; c.yMin = joyRaw.y; }       // a334 / a32c
    else if (calib_.step == 1) { c.xMax = joyRaw.x; c.yMax = joyRaw.y; }  // a2e8 / a2f0
    else { c.xC = joyRaw.x; c.yC = joyRaw.y; }                            // a318 / a300
    calib_.pressed = true;
  } else if (!b) {  // released: next step; after the centre ECX 0x65 checks min < max on both axes
    calib_.pressed = false;
    if (++calib_.step < 3) return;
    calib_ = CalibState{};
    if (c.xMin < c.xMax && c.yMin < c.yMax) { saveJoyCalib(); return; }
    loadJoyCalib();
    QuestionStyle st{21, 50, 100, 30, 35, 0xFFFF, true};
    st.buttons = 1;
    st.text1 = 84;
    showQuestion(catalog_.text(83), [](bool) {}, st);
  }
}

void FrontEnd::drawCalib(Framebuffer& fb) {
  if (calib_.kind == 0) return;
  const int bx = (kScreenW - 0x262) / 2, by = (kScreenH - 200) / 2;
  for (int y = by; y < by + 200; ++y)  // FUN_00484e80(0x262, 200, 50): 4 per unit and 8-bit channel
    for (int x = bx; x < bx + 0x262; ++x) {
      uint16_t& p = fb.px[size_t(y) * kScreenW + x];
      const int r = std::max(0, ((p >> 11) << 3) - 200), g = std::max(0, (((p >> 5) & 63) << 2) - 200),
                b = std::max(0, ((p & 31) << 3) - 200);
      p = rgb565(r, g, b);
    }
  const Font* f = ui_.fontId(21);  // FUN_00488fa0(0x15)
  if (!f) return;
  for (int line = 0; line < 2; ++line) {  // Fnt_PrintAt at x + (610 - width) / 2, y + 0x28 / + 0x78
    const std::string t = catalog_.text(calibText(calib_.kind, calib_.step, line));
    ui_.drawText(fb, *f, bx + (0x262 - f->textWidth(t)) / 2, by + (line == 0 ? 0x28 : 0x78), t, 0x17FB);
  }
}

bool FrontEnd::graphicsClick(int x, int y) {
  if (comboClick(x, y)) return true;
  bool* box[5] = {&graphics.ground, &graphics.objects, &graphics.lights, &graphics.visual, &graphics.explosions};
  for (const Widget& w : view_->dlg.widgets) {
    if (view_->hidden.count(w.id)) continue;
    if (w.tag == 'k' && w.id >= 4 && w.id <= 12 && w.id % 2 == 0 && x >= w.x && x < w.x + 16 && y >= w.y && y < w.y + 16) {
      bool& b = *box[(w.id - 4) / 2];  // case 0x2B / 0x2C
      b = !b;
      return true;
    }
    if (w.tag == 'a' && w.id >= 31 && w.id <= 35 && x >= w.x && x < w.x + w.w && y >= w.y && y < w.y + w.h) {
      if (graphics.resolution == 1 && graphics.screen.empty()) graphics.size = w.id - 30;  // case 0x1A (only at 640x480)
      return true;
    }
  }
  return false;
}

void FrontEnd::drawCombo(Framebuffer& fb, const Widget& w) {
  // FUN_005671c0: label w x h with the chosen line in a frame (FUN_00560e00: x-1..x+w, y-1..y+h in the frame colour,
  // label bytes 7..9 = fields 10..12), arrow button DLG\arrdd right of it; texts: label, arrow image, list lines.
  // Font 13, text colour = label bytes 1..3 (fields 4..6)
  const Font* f = ui_.font(13);
  auto fld = [&](size_t i) { return i < w.fields.size() ? w.fields[i] : 0; };
  auto c565 = [&](size_t i) { return uint16_t((fld(i) >> 3) << 11 | (fld(i + 1) >> 2) << 5 | (fld(i + 2) >> 3)); };
  const uint16_t col = c565(4), frame = c565(10);
  const ComboGeo g = comboGeo(w);
  const int sel = comboLine(w.id);
  const size_t li = size_t(sel) + 2;
  const std::string t = sel >= 0 && li < w.texts.size() ? w.texts[li] : "";
  if (g.gap) {
    for (int ix = w.x - 1; ix <= w.x + g.lw; ++ix) { fb.set(ix, w.y - 1, frame); fb.set(ix, w.y + g.lh, frame); }
    for (int iy = w.y - 1; iy <= w.y + g.lh; ++iy) { fb.set(w.x - 1, iy, frame); fb.set(w.x + g.lw, iy, frame); }
  }
  if (f) ui_.drawText(fb, *f, w.x + 4, w.y + (g.lh - f->height) / 2, t, col);
  if (w.texts.size() > 1)
    if (const Image* a = ui_.image(w.texts[1] + "1D")) ui_.drawImage(fb, *a, w.x + g.lw + g.gap, w.y, true);
  if (comboOpen_ == w.id && f) {
    // list (-3): LIST_BOX of the box fields - rows of the font after the gap, background (8, 8, 8) (fields 30..32)
    // filled, the cursor row inverted, the scroller of the box (FUN_005632d0 / FUN_005659c0 / FUN_0055fd90)
    const DialogView lv = comboListView(w);
    ui_.drawDialog(fb, lv, mx_, my_, now_);
  }
}

void FrontEnd::drawGraphicOptions(Framebuffer& fb) {
  const bool box[5] = {graphics.ground, graphics.objects, graphics.lights, graphics.visual, graphics.explosions};
  const Image* bar[3] = {ui_.image("DLG\\OPTIONS\\BAR0"), ui_.image("DLG\\OPTIONS\\BAR1"), ui_.image("DLG\\OPTIONS\\BAR2")};
  const Font* f = ui_.font(13);
  const uint16_t col = uint16_t((16 >> 3) << 11 | (252 >> 2) << 5 | (220 >> 3));
  for (const Widget& w : view_->dlg.widgets) {
    if (view_->hidden.count(w.id)) continue;
    if (w.tag == 'k' && w.id >= 4 && w.id <= 12 && w.id % 2 == 0) {
      const bool on = box[(w.id - 4) / 2];
      for (int k = 0; k < 16; ++k) {
        fb.set(w.x + k, w.y, col); fb.set(w.x + k, w.y + 15, col);
        fb.set(w.x, w.y + k, col); fb.set(w.x + 15, w.y + k, col);
        if (on && k > 2 && k < 13) { fb.set(w.x + k, w.y + k, col); fb.set(w.x + 15 - k, w.y + k, col); }
      }
    } else if (w.tag == 'j' && (w.id == 2 || w.id == 20)) {
      drawCombo(fb, w);
    } else if (w.tag == 'a' && w.id >= 31 && w.id <= 35) {  // FUN_004cd300(size, enabled = 640x480)
      const Image* img = w.id - 30 <= graphics.size ? bar[graphics.resolution == 1 && graphics.screen.empty() ? 1 : 2] : bar[0];
      if (img) ui_.drawImage(fb, *img, w.x, w.y, true);
    }
  }
}

void FrontEnd::drawOptions(Framebuffer& fb) {
  if (state_ == State::CodeName && view_) {  // arena combo box 20
    for (const Widget& w : view_->dlg.widgets)
      if (w.tag == 'j' && w.id == 20 && !view_->hidden.count(w.id)) drawCombo(fb, w);
    return;
  }
  if (state_ == State::Options && optionsPage_ == 3 && view_) { drawGraphicOptions(fb); return; }
  if (state_ == State::Options && optionsPage_ == 4 && view_) {
    for (const Widget& w : view_->dlg.widgets)
      if (w.tag == 'j' && w.id == 2 && !view_->hidden.count(w.id)) drawCombo(fb, w);  // schemes
    drawKeySet(fb);
    return;
  }
  if (state_ != State::Options || optionsPage_ != 2 || !view_) return;
  const Image* bar[3] = {ui_.image("DLG\\OPTIONS\\BAR0"), ui_.image("DLG\\OPTIONS\\BAR1"), ui_.image("DLG\\OPTIONS\\BAR2")};
  for (const Widget& w : view_->dlg.widgets)
    if (w.tag == 'j' && w.id == 16 && !view_->hidden.count(w.id)) drawCombo(fb, w);  // sound setting
  for (const Widget& w : view_->dlg.widgets)
    for (int i = 0; i < 3 && !view_->hidden.count(w.id); ++i) {
      const int box = 17 + 17 * i;
      if (w.tag == 'a' && w.id > box && w.id <= box + 16) {  // FUN_004cd300: BAR1/BAR2 below the level, BAR0 above
        const Image* img = w.id - box <= audio.level[i] ? bar[audio.on[i] ? 1 : 2] : bar[0];
        if (img) ui_.drawImage(fb, *img, w.x, w.y, true);
      } else if (w.tag == 'k' && w.id == box) {  // check box (FUN_00567c40): frame + cross when on
        for (int k = 0; k < 16; ++k) {
          fb.set(w.x + k, w.y, 0x07E0); fb.set(w.x + k, w.y + 15, 0x07E0);
          fb.set(w.x, w.y + k, 0x07E0); fb.set(w.x + 15, w.y + k, 0x07E0);
          if (audio.on[i] && k > 2 && k < 13) { fb.set(w.x + k, w.y + k, 0x07E0); fb.set(w.x + 15 - k, w.y + k, 0x07E0); }
        }
      }
    }
}
}  // namespace sarac
