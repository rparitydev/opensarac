#include "game/cheats.h"

#include <algorithm>

#include "core/catalog.h"
#include "core/vfs.h"

namespace sarac {

namespace {
std::string exeString(const Vfs& vfs, uint32_t va) {
  std::string out;
  char c;
  while (out.size() < 64 && vfs.readExe(va + uint32_t(out.size()), &c, 1) && c) out += c;
  return out;
}
}  // namespace

void CheatWords::load(const Vfs& vfs, const Catalog& cat) {
  // FUN_004730e0: FUN_004648e0(word, id) + FUN_004256b0 (puts it at the head of DAT_0063522c)
  struct Reg { uint32_t va; int id; };
  static const Reg kRegs[] = {
      {0x5b7b50, 1}, {0x5b7b58, 2}, {0, 0xB}, {0x5b7b64, 0xE}, {0x5b7b6c, 0x10}, {0x5b7b78, 0x12},
      {0x5b7b80, 3}, {0x5b7b88, 4}, {0x5b7b90, 5}, {0x5b7b98, 6}, {0x5b7ba0, 7}, {0x5b7ba8, 8}, {0x5b7bb0, 9},
      {0x5b7bb8, 10}, {0x5b7bc0, 0xC}, {0x5b7bc8, 0xD}, {0x5b7bd0, 0xF}, {0x5b7bd8, 0x11}, {0x5b7be0, 0x13},
      {0x5b7be8, 0x14}, {0x5b7bf0, 0x15}, {0x5b7bf8, 0x16}, {0x5b7c00, 0x17}, {0x5b7c08, 0x18}, {0x5b7c10, 0x19},
      {0x5b7c18, 0x1A}};
  words_.clear();
  for (const Reg& r : kRegs) {
    Word w;
    w.text = r.va ? exeString(vfs, r.va) : cat.text(615);  // DAT_0060f18c = text 615
    w.id = r.id;
    if (!w.text.empty()) words_.push_back(w);
  }
  std::reverse(words_.begin(), words_.end());  // the list runs from the last registered word
}

std::vector<int> CheatWords::feed(char c, uint32_t nowMs) {
  std::vector<int> out;
  if (c == 0) return out;  // FUN_00464880: (char)ECX != 0; DAT_005b66f4 = 1
  for (Word& w : words_) {
    // FUN_00464970
    if (uint32_t(nowMs - w.last) > 2000) w.pos = 0;
    w.last = nowMs;
    if (c != w.text[w.pos]) {
      if (w.pos == 0) continue;
      w.pos = 0;
      if (c != w.text[0]) continue;
    }
    if (++w.pos == w.text.size()) {
      w.pos = 0;
      out.push_back(w.id);
    }
  }
  return out;
}

}  // namespace sarac
