#include "game/keymap.h"

#include <cstring>
#include <fstream>
#include <sstream>

#include "core/vfs.h"

namespace sarac {
namespace {

constexpr uint32_t kTableVa = 0x5b50c8;  // DAT_005b50c8
constexpr int kMaxCommands = 128;

uint32_t le32(const uint8_t* p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24; }

// C string at a virtual address of the EXE
std::string exeString(const Vfs& vfs, uint32_t va) {
  std::string out;
  char c;
  while (out.size() < 64 && vfs.readExe(va + uint32_t(out.size()), &c, 1) && c) out += c;
  return out;
}

bool readBindings(std::istream& f, std::vector<std::array<KeyBinding, 2>>& out, size_t n) {
  uint8_t h[4];
  // FUN_0048fa80: version -1 or the expected 1 (DAT_006351f8)
  if (!f.read(reinterpret_cast<char*>(h), 4) || (le32(h) != 1 && le32(h) != 0xFFFFFFFFu)) return false;
  out.clear();
  uint8_t e[16];
  while (out.size() < n && f.read(reinterpret_cast<char*>(e), 16))
    out.push_back({KeyBinding{int(le32(e)), int(le32(e + 4))}, KeyBinding{int(le32(e + 8)), int(le32(e + 12))}});
  return !out.empty();
}

}  // namespace

bool Keymap::load(const Vfs& vfs, int language) {
  if (language < 0) language = int(vfs.edition());
  lang_ = language;
  // key names by language (FUN_00490d90): English FUN_00490040 -> DAT_0063dc44, Japanese FUN_004904b0 ->
  // DAT_0063de44, German FUN_00490930 -> DAT_0063e044; each a straight list of "mov eax, [src]" (A1, the "???"
  // pointer), "mov [dst], imm32" (C7 05) and "mov [dst], eax" (A3), ended by ret
  names_.fill("???");
  {
    static const uint32_t kFns[3][2] = {{0x490040, 0x63dc44}, {0x4904b0, 0x63de44}, {0x490930, 0x63e044}};
    const int l = language >= 0 && language <= 2 ? language : 0;
    const uint32_t kFn = kFns[l][0], kTable = kFns[l][1], kLen = 0x470;
    std::vector<uint8_t> code(kLen);
    if (vfs.readExe(kFn, code.data(), kLen)) {
      std::string eax;
      for (size_t p = 0; p < kLen;) {
        const uint8_t op = code[p];
        if (op == 0xA1 && p + 5 <= kLen) {
          uint8_t ptr[4];
          if (vfs.readExe(le32(&code[p + 1]), ptr, 4)) eax = exeString(vfs, le32(ptr));
          p += 5;
        } else if (op == 0xC7 && p + 10 <= kLen && code[p + 1] == 0x05) {
          const uint32_t dst = le32(&code[p + 2]);
          if (dst >= kTable && dst < kTable + 128 * 4) names_[(dst - kTable) / 4] = exeString(vfs, le32(&code[p + 6]));
          p += 10;
        } else if (op == 0xA3 && p + 5 <= kLen) {
          const uint32_t dst = le32(&code[p + 1]);
          if (dst >= kTable && dst < kTable + 128 * 4) names_[(dst - kTable) / 4] = eax;
          p += 5;
        } else {
          break;  // ret
        }
      }
    }
  }
  cmds_.clear();
  for (int i = 0; i < kMaxCommands; ++i) {
    uint8_t e[0x20];
    if (!vfs.readExe(kTableVa + uint32_t(i) * 0x20, e, sizeof e)) return false;
    KeyCommand c;
    c.handler = le32(e);
    if (c.handler == 0) break;
    c.bind[0] = {int(le32(e + 4)), int(le32(e + 8))};
    c.bind[1] = {int(le32(e + 12)), int(le32(e + 16))};
    c.text = int(le32(e + 20));
    c.group = int(le32(e + 24));
    c.context = int(le32(e + 28));
    cmds_.push_back(c);
  }
  defaults_.clear();
  for (const KeyCommand& c : cmds_) defaults_.push_back(c.bind);
  builtin_ = defaults_;  // the table as linked (FUN_004719c0 keeps it when <name>.kbdv cannot be read)
  defaultName_ = exeString(vfs, 0x5b6164);  // PTR_s_Default_005b6154: first line of the scheme combo
  if (auto d = vfs.read("DLG\\OPTIONS\\GAME.KBD")) {  // the defaults file (equal to the table in the release)
    std::string s(d->begin(), d->end());
    std::istringstream in(s);
    std::vector<std::array<KeyBinding, 2>> b;
    if (readBindings(in, b, cmds_.size()) && b.size() == cmds_.size()) defaults_ = b;
  }
  // FUN_00471950 (after FUN_0048fa80 loads GAME.KBD, 0x471d2e / 0x4629ef / 0x463df2): key 1 (+8) by language -
  // text 563 "Feuere Sprengwellen-Emitter ab": Japanese DIK 6 ("5"), else 0x29; 456 "Ja-Taste": German 0x24 ("J"),
  // else 0x15; 461 "Schalte Störsender ein/aus": German 0x22 ("G"), else 0x24
  for (size_t i = 0; i < cmds_.size() && i < defaults_.size(); ++i) {
    const int t = cmds_[i].text;
    if (t == 0x233) defaults_[i][0].key = language == 1 ? 6 : 0x29;
    else if (t == 0x1C8) defaults_[i][0].key = language == 2 ? 0x24 : 0x15;
    else if (t == 0x1CD) defaults_[i][0].key = language == 2 ? 0x22 : 0x24;
    // **own addition** A194 (user decision): Page Down sinks (original 0x51 = Roll right), Home / End roll left /
    // right (original Home = Sink 0x47, End = Roll left 0x4F); Page Up stays Climb. Numpad twins: Num 3 sinks,
    // Num 7 / Num 1 roll left / right
    else if (t == 409) defaults_[i][0].key = 0x4F;  // "Rolle rechts": End (original Page Down)
    else if (t == 410) defaults_[i][0].key = 0x47;  // "Rolle links": Home (original End)
    else if (t == 412) defaults_[i][0].key = 0x51;  // "Sinken": Page Down (original Home)
  }
  resetDefaults();
  return !cmds_.empty();
}

int Keymap::find(int dik, int mods) const {
  for (size_t i = 0; i < cmds_.size(); ++i) {  // binding 1 with Shift/Ctrl/Alt (FUN_004565c0(mods, 1))
    const KeyBinding& b = cmds_[i].bind[0];
    if (!b.none() && b.key == dik && ((b.mod ^ mods) & 7) == 0) return int(i);
  }
  for (size_t i = 0; i < cmds_.size(); ++i) {  // binding 2 without modifiers (FUN_004565c0(0, 0))
    const KeyBinding& b = cmds_[i].bind[1];
    if (!b.none() && b.key == dik && (b.key >= 0x64 || ((b.mod ^ mods) & 7) == 0)) return int(i);
  }
  return -1;
}

int Keymap::dispatch(int dik, int mods) const {
  for (int pass = 0; pass < 2; ++pass) {
    const int want = pass == 0 ? (mods & 7) : 0;
    if (pass == 1 && (mods & 7) == 0) break;
    for (size_t i = 0; i < cmds_.size(); ++i) {
      if (!(cmds_[i].context & 1)) continue;  // bit 1 (world entered) always holds here
      for (const KeyBinding& b : cmds_[i].bind)
        if (!b.none() && b.key == dik && (b.mod & 7) == want) return int(i);
    }
  }
  return -1;
}

bool Keymap::save(const std::filesystem::path& file) const {
  std::ofstream f(file, std::ios::binary);
  auto put = [&](uint32_t v) { const uint8_t b[4] = {uint8_t(v), uint8_t(v >> 8), uint8_t(v >> 16), uint8_t(v >> 24)}; f.write(reinterpret_cast<const char*>(b), 4); };
  put(1);
  for (const KeyCommand& c : cmds_) { put(uint32_t(c.bind[0].mod)); put(uint32_t(c.bind[0].key)); put(uint32_t(c.bind[1].mod)); put(uint32_t(c.bind[1].key)); }
  return bool(f);
}

int Keymap::schemeVersion(const std::filesystem::path& file) {  // FUN_0048fb40: first u32 of the file, 0 = none
  std::ifstream f(file, std::ios::binary);
  uint8_t h[4];
  return f.read(reinterpret_cast<char*>(h), 4) ? int(le32(h)) : 0;
}

bool Keymap::loadScheme(const std::filesystem::path& file) {
  std::ifstream f(file, std::ios::binary);
  std::vector<std::array<KeyBinding, 2>> b;
  if (!f || !readBindings(f, b, cmds_.size())) return false;
  for (size_t i = 0; i < b.size() && i < cmds_.size(); ++i) cmds_[i].bind = b[i];
  return true;
}

std::string Keymap::keyName(const KeyBinding& b) const {
  if (b.none()) return "";
  // FUN_0048fea0: bit 0, 1, 2 -> English "Ctrl " "Shift " "Alt ", Japanese "Ctrl+" "Shift+" "Alt+",
  // German "Strg " "Umschalt " "Alt " (strings 0x5c433c..0x5c4380)
  static const char* const kPre[3][3] = {{"Ctrl ", "Shift ", "Alt "}, {"Ctrl+", "Shift+", "Alt+"},
                                         {"Strg ", "Umschalt ", "Alt "}};
  const int l = lang_ >= 0 && lang_ <= 2 ? lang_ : 0;
  std::string s;
  for (int i = 0; i < 3; ++i)
    if (b.mod & (1 << i)) s += kPre[l][i];
  return s + (b.key >= 0 && b.key < 128 ? names_[size_t(b.key)] : std::string("???"));
}

}  // namespace sarac
