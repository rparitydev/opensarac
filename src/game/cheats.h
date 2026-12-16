// Cheat words (docs/gameplay/17_input.md): FUN_004730e0 registers 26 words (FUN_004648e0, list DAT_0063522c, handler
// DAT_00635230 = FUN_00473800); every typed character (WM_CHAR, event type 2) goes through FUN_00464880 - in the
// sea view (FUN_0048f2b0 / FUN_0048f560) and in every dialog (FUN_00434760). SDL-free.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace sarac {

class Vfs;
struct Catalog;

class CheatWords {
 public:
  // handler cases of FUN_00473800 (the word ids of FUN_004648e0)
  enum Id {
    kWitchOn = 1, kWitchOff = 2,             // DAT_005b3114 = 1 / 0 (never read)
    kHitFirst = 3, kHitLast = 9,             // gfvf a/f/k/t/b/l/r: 100 damage points on face 0..6 (debug flag)
    kDebug = 0xB,                            // text 615: switches the debug flag DAT_006036f8 +0x530
    kDormantNow = 0xE,                       // zzzz: dormant mode at once (DAT_00643be4 = 3)
    kInvulnerable = 0x10,                    // wryipxvn: DAT_00639764 (FUN_004bf7b0 takes no damage)
    kRefineryFast = 0x12,                    // vfgf: unit level delays 60 s / 3, 6, 12, 24 h (FUN_005143b0)
    kFillCargo = 0x14,                       // gggvvv: every free place of the cargo gets goods id 0x28
    kNetLost = 0x15,                         // fffvvv: "connection lost" screen (network)
    kDestroy = 0x16,                         // gggaaa: Player +0x190 = 1 (destroyed)
    kNetRefinery = 0x17,                     // aaafff: network message for the own refinery
    kCredits = 0x1A,                         // fffwww: credits = 50000000
  };
  // FUN_004730e0: the words from the EXE (DAT_005b7b50..) and text 615 of the catalogue, in registration order
  void load(const Vfs& vfs, const Catalog& cat);
  // FUN_00464880 / FUN_00464970: one typed character at time `nowMs` (DAT_00640e74); returns the ids of the words it
  // completes. Per word: more than 2000 ms since its last character -> start again; a wrong character starts again
  // (and counts when it is the first one of the word). Character 0 is ignored.
  std::vector<int> feed(char c, uint32_t nowMs);
  size_t size() const { return words_.size(); }
  const std::string& word(size_t i) const { return words_[i].text; }
  int id(size_t i) const { return words_[i].id; }

 private:
  struct Word {
    std::string text;
    int id = 0;
    size_t pos = 0;     // +0x10 - +0xC
    uint32_t last = 0;  // +0x18 (0 after FUN_004648e0)
  };
  std::vector<Word> words_;
};

}  // namespace sarac
