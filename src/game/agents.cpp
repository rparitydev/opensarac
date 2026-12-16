#include "game/agents.h"

namespace sarac {
namespace {
void show(DialogView& v, int id, bool on) {
  if (on) v.hidden.erase(id);
  else v.hidden.insert(id);
}
}  // namespace

void AgentMeet::attach(DialogView& v, const std::string& cityName) {
  // FUN_004e8ad0 event 0xD: lists 31/32 + headings 34/35 off, tab images 37/41/42 off, search 60/61 off, then the
  // radio tab (FUN_004e7b50(0x1E)); in a city widget 100 = name of the current city (Player +0x3CC)
  v.textOverride[100] = cityName;
  show(v, 47, false);  // "Privater Chat": hidden in the city (DAT_005dbd44 != 0)
  // FUN_004e7180 (asm 0x4e76bd..0x4e77b4): 45 "Beende privaten Chat" only with a private chat partner
  // (DAT_00603724), otherwise the grey bitmap 55; 43 "Speichere Nachrichten" only if the channel's message list is
  // not empty (offline: always empty -> grey 53); 44 "Buche Kanal" while the channel (< 1000) is not subscribed
  show(v, 45, false);
  show(v, 43, false);
  // input line 50: FUN_004e8980 enables it only for a channel number != 0; the only (default) channel is 0
  show(v, 50, false);  // **simplification**: hidden instead of disabled
  setTab(v, 0);
}

// FUN_004e7b50: the active tab shows its list, heading and pressed image; the others their released image
void AgentMeet::setTab(DialogView& v, int t) {
  tab_ = t;
  for (int k = 0; k < 3; ++k) {
    show(v, 30 + k, k == t);
    show(v, 33 + k, k == t);
    show(v, 40 + k, k == t);
    show(v, 37 + k, k != t);
  }
  show(v, 60, t == 2);  // "Suche Agenten" (search): shown/enabled only in the participants tab (FUN_004e7b50 0x20)
  show(v, 61, t == 2);
}

bool AgentMeet::click(DialogView& v, int widget) {
  if (widget >= 37 && widget <= 39) {  // event 0x1A, widgets 0x25..0x27
    setTab(v, widget - 37);
    return true;
  }
  // 43 log, 44 subscribe, 45/47 private chat, 81..84 channel slots: network functions (not available offline)
  return widget == 43 || widget == 44 || widget == 45 || widget == 47 || (widget >= 81 && widget <= 84);
}

}  // namespace sarac
