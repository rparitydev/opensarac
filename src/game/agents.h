// Agent meeting point ("Agententreff") on DLG\CHAT\CHAT_CIT.DLG. Original: React5.cpp FUN_004e8ad0 (opened by
// FUN_004795e0), docs/gameplay/10_cities.md. In the original this is the network chat (VCNCNET): four subscribed
// channels (widgets 1..4 text / 11..14 number, select 81..84), tabs Funk/Kanaele/Teilnehmer (lists 30/31/32,
// headings 33/34/35, tab images 37..39 released / 40..42 pressed, FUN_004e7b50), input line 50 (only on channels
// != 0, FUN_004e8980), 43 save log (chat.log), 44 subscribe, 45 end private chat, 46 exit, 47 private chat,
// 100 = current city name. OpenSARAC has no network: tabs, city label and exit work, everything else is inactive.
#pragma once
#include <string>

#include "game/ui.h"

namespace sarac {

class AgentMeet {
 public:
  void attach(DialogView& v, const std::string& cityName);
  bool click(DialogView& v, int widget);  // true if consumed
  int tab() const { return tab_; }        // 0 Funk (DAT_00643318 = 0x1E), 1 Kanaele (0x1F), 2 Teilnehmer (0x20)

 private:
  void setTab(DialogView& v, int t);
  int tab_ = 0;
};

}  // namespace sarac
