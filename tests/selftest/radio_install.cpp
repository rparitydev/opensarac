// Self test: radio, combat mode, installation
#include "selftest/common.h"

void runRadioInstall() {
  // radio (Funk) after the original radio module - channel table, memories per game mode, Shift+R, the
  // Enter rules of FUN_0041cc80, input FUN_0041cef0, log with 300-s expiry, scrambled city channels, server rules
  if (section({"radio"})) {
    auto tx = [&](int id) { return "T" + std::to_string(id); };
    const std::array<std::string, 5> cities{"Passage", "Gabriel", "Janus", "Demeter", "Pirat"};
    Radio r;
    r.init(Radio::Mode::TeamCombat, 2, tx, cities);
    const bool tc = r.slotChannel(0) == 0 && r.slotChannel(1) == 20 && r.slotChannel(2) == 995 && r.slotChannel(3) == 995 &&
                    r.currentSlot() == 2 && r.header() == "995 \"Gabriel T107\"" && r.channelName(992) == "Janus T195" &&
                    r.channelName(783) == "Pirat" && r.channelName(20) == "T9" && r.channels().size() == 23;
    std::vector<int> cyc;
    for (int i = 0; i < 4; ++i) { r.cycle(); cyc.push_back(r.currentSlot()); }
    const bool tcCycle = cyc == std::vector<int>{3, 0, 1, 2};
    // Enter rules: channel 0 / news / foreign city / 783 -> text 279, jammed -> nothing, own city channel -> input
    r.cycle();  // slot 3 = 995
    const int own = r.beginInput(false);
    r.typeChar(' ');
    r.typeChar('H');
    r.typeChar('i');
    r.typeChar('x');
    r.backspace();
    const auto sent = r.commit();
    const bool enterOk = own == 0 && sent && *sent == "Hi" && !r.typing() && r.beginInput(true) == -1;
    r.setSlot(3, 994);
    const int foreign = r.beginInput(false);
    r.setSlot(3, 991);
    const int news = r.beginInput(false);
    r.setSlot(3, 783);
    const int pirate = r.beginInput(false);
    r.cycle();  // slot 0 = channel 0
    const int zero = r.beginInput(false);
    r.beginInput(false);
    const bool rules = foreign == 279 && news == 279 && pirate == 279 && zero == 279 && !r.typing() &&
                       Radio::maySend(995, 2) && !Radio::maySend(995, 3) && Radio::maySend(783, 5) &&
                       !Radio::maySend(990, 1) && Radio::maySend(20, 0);
    // key filter FUN_0041cec0 (table DAT_005c3b04): Esc, letters, digits, space taken while typing; Ctrl,
    // Shift, F1, keypad, arrows and every release go on to the game
    const bool keyFilter = Radio::keyTaken(1, true) && Radio::keyTaken(0x10, true) && Radio::keyTaken(0x02, true) &&
                           Radio::keyTaken(0x39, true) && Radio::keyTaken(0x1C, true) && !Radio::keyTaken(0x1D, true) &&
                           !Radio::keyTaken(0x2A, true) && !Radio::keyTaken(0x36, true) && !Radio::keyTaken(0x3B, true) &&
                           !Radio::keyTaken(0x48, true) && !Radio::keyTaken(0xC8, true) && !Radio::keyTaken(0x10, false);
    // log: only subscribed channels; city news are system messages and stay, others go after 300 s
    r.setSlot(3, 990);
    const bool logged = r.addMessage(20, Radio::Sender::Other, "Bob", "a", 1000) &&
                        !r.addMessage(21, Radio::Sender::Other, "Bob", "b", 1000) &&
                        r.addMessage(990, Radio::Sender::Other, "", "c", 1000) &&
                        r.messagesOf(990)[0]->kind == Radio::Sender::System;
    r.expire(301001);
    const bool expired = r.messagesOf(20).empty() && r.messagesOf(990).size() == 1;
    const bool scr = r.scrambled(994, false) && !r.scrambled(995, false) && !r.scrambled(994, true) &&
                     !r.scrambled(991, false) && r.scrambled(990, false) && r.scrambled(783, false) && !r.scrambled(20, false);
    const bool reach = Radio::reaches(995, 2, 2, false, false) && !Radio::reaches(995, 2, 3, true, false) &&
                       Radio::reaches(995, 2, 3, true, true) && !Radio::reaches(995, 0, 0, true, false) &&
                       !Radio::reaches(1, 2, 2, false, false) && Radio::reaches(1, 2, 3, true, false) &&
                       Radio::reaches(20, 1, 2, false, false);
    // free for all: slot 1 (20) current, Shift+R toggles 0 / 1; full game with city 3: 1 = 996, 3 = 992 (news)
    Radio f;
    f.init(Radio::Mode::FreeForAll, 0, tx, cities);
    const int f0 = f.currentChannel();
    f.cycle();
    const int f1 = f.currentSlot();
    f.cycle();
    const bool ffa = f0 == 20 && f1 == 0 && f.currentSlot() == 1;
    Radio g;
    g.init(Radio::Mode::Full, 3, tx, cities);
    const bool full = g.slotChannel(1) == 996 && g.slotChannel(2) == 20 && g.slotChannel(3) == 992 && g.currentSlot() == 2;
    // codec
    using namespace sarac::net;
    auto cc = decodeChatChannel(encode(ChatChannel{5, 995}));
    auto cs = decodeChatSay(encode(ChatSay{20, "Hallo"}));
    auto cr = decodeChatRelay(encode(ChatRelay{20, 3, "Bob", "Hallo"}));
    const bool codec = cc && cc->slot == 5 && cc->channel == 995 && !decodeChatChannel(encode(ChatChannel{6, 1})) && cs &&
                       cs->text == "Hallo" && !decodeChatSay(encode(ChatSay{20, ""})) && cr && cr->station == 3 &&
                       cr->name == "Bob" && decodeChatFind(encode(ChatFind{"Ada"})) &&
                       decodeChatFind(encode(ChatFind{"Ada"}))->name == "Ada" && !decodeChatFind(encode(ChatFind{""})) &&
                       decodeChatFound(encode(ChatFound{7}))->station == 7 && !decodeChatFound(encode(ChatFound{0})) &&
                       decodeChatNotFound(encode(ChatNotFound{1}))->busy == 1 &&
                       !decodeChatNotFound(encode(ChatNotFound{2})) &&
                       decodeChatPrivate(encode(ChatPrivate{4, 3, 1001, "Ada"}))->name == "Ada" &&
                       decodeChatPrivate(encode(ChatPrivate{4, 3, 1001, "Ada"}))->room == 1001 &&
                       !decodeChatPrivate(encode(ChatPrivate{4, 8, 0, ""})) &&
                       decodeChatMember(encode(ChatMember{5, 1, "Bob"}))->joined == 1 &&
                       decodeReportPlayer(encode(ReportPlayer{3, "Bob", "Thema", {"Kanal 20", ">Bob : x"}}))->lines[1] ==
                           ">Bob : x" &&
                       !decodeReportPlayer(encode(ReportPlayer{3, "Bob", std::string(65, 'x'), {}})) &&
                       !decodeReportPlayer(encode(ReportPlayer{3, "Bob", "", std::vector<std::string>(401, "a")}));
    // radio screen Strg+R (CHAT_SUB.DLG, Chat_Handler FUN_004e8ad0): memories 11..14 / 1..4, page "Funk"
    // with head 33 and list 30, input 50 -> say, memory switch 81..84, page "Kanäle" 31, chat.log FUN_0041e700, exit 46
    bool screen = false;
    {
      FrontEnd fe(*vfs);
      Radio fr;
      fr.init(Radio::Mode::Full, 2, tx, cities);
      fr.addMessage(20, Radio::Sender::Other, "Bob", "a", 0);
      fr.addMessage(20, Radio::Sender::Friend, "Cid", "b", 0);
      std::vector<std::string> said;
      FrontEnd::RadioLink l;
      l.radio = &fr;
      l.ownCity = 2;
      l.square = "B37";
      l.say = [&](const std::string& t) { said.push_back(t); };
      fe.openRadioScreen(l);
      const bool opened = fe.state() == FrontEnd::State::RadioScreen && fe.radioPage() == 30 && !fe.debugHidden(30) &&
                          fe.debugHidden(31) && fe.debugHidden(37) && !fe.debugHidden(40) && fe.debugText(12) == "995" &&
                          fe.debugText(13) == "20" && fe.debugText(14) == "991" && fe.debugText(3) == "Cid : b" &&
                          fe.debugText(4) == "Gabriel T195" && fe.debugText(33) == "20 \"T9\"" &&
                          fe.debugLines(30) == std::vector<std::string>{"Bob : a", "Cid : b"} && !fe.debugHidden(43) &&
                          fe.debugLineColor(30, 0) == 0xce59 && fe.debugLineColor(30, 1) == 0x0659 &&
                          fe.debugHidden(45);
      bool drawn = false;
      {
        Framebuffer dfb;
        fe.draw(dfb);
        int cy = 0, gr = 0;
        for (int y = 170; y < 230; ++y)
          for (int x = 30; x < 200; ++x) { cy += dfb.px[size_t(y) * 640 + x] == 0x0659; gr += dfb.px[size_t(y) * 640 + x] == 0xce59; }
        drawn = cy > 0 && gr > 0;  // per-row colours reach the screen
      }
      fe.text("Hi");
      fe.key(13);
      const bool typed = said == std::vector<std::string>{"Hi"} && fe.debugText(50).empty();
      const std::string log = fe.radioSaveLog();
      const bool logOk = log.rfind("Kanal 20 \"T9\"  Standort B,3,7  ", 0) == 0 && log.find("\nBob : a\nCid : b\n\n") != std::string::npos;
      fe.pressButton(84);
      fe.text("x");  // news channel: field 50 off (Chat_UpdateInput FUN_004e8980)
      const bool switched = fr.currentSlot() == 3 && fe.debugText(33) == "991 \"Gabriel T195\"" && fe.debugHidden(43) &&
                            fe.debugDisabled(50) && fe.debugText(50).empty();
      fe.pressButton(38);
      const bool page = fe.radioPage() == 31 && fe.debugHidden(30) && !fe.debugHidden(31) && !fe.debugHidden(37) &&
                        fe.debugLines(31).size() == 22;  // table 1..997 without 0
      fe.pressButton(46);
      screen = CK(opened) && CK(drawn) && CK(typed) && CK(logOk) && CK(switched) && CK(page) && CK(fe.state() == FrontEnd::State::World);
      l.combat = true;  // DAT_0063971c & 0x80: no "Kanäle" page
      fe.openRadioScreen(l);
      fe.pressButton(38);
      screen = screen && CK(fe.radioPage() == 30);
    }
    // channel objects (Radio_FindOrAddChannel FUN_0041c160: "%i" up to 1000, "privat" above), Radio_SetSlot
    // drops the old channel (FUN_0041c2f0), R number input (0x41d440), booking / striking, chatchn.dat
    bool chans = false;
    {
      Radio q;
      q.init(Radio::Mode::Full, 2, tx, cities);
      const bool names = q.findOrAdd(77, false).name == "77" && q.findOrAdd(1500, false).name == "T28" &&
                         q.findOrAdd(9, false).name == "T7" && q.channel(77) && !q.channel(77)->listed;
      q.setCurrent(0);
      const bool zero = q.beginNumber() == 276 && !q.typing();
      q.setCurrent(2);
      q.addMessage(20, Radio::Sender::Other, "Bob", "x", 0);
      const bool numStart = q.beginNumber() == 0 && q.numberInput() && !q.textInput();
      for (unsigned char ch : std::string("4a51")) q.typeChar(ch);
      const bool digits = q.input() == "451";
      q.backspace();
      q.commit();
      // memory 2 was the only holder of 20: its messages go, the booked table channel stays
      const bool numSet = q.slotChannel(2) == 45 && !q.typing() && q.channel(45) && !q.channel(45)->listed &&
                          q.messagesOf(20).empty() && q.channel(20);
      q.beginNumber();
      q.typeChar('0');
      q.typeChar('0');
      q.commit();
      const bool badZero = q.slotChannel(2) == 45;
      const bool booked = q.book() && q.channel(45)->listed && q.bookedOwn() == std::vector<int>{45} && !q.book();
      q.strike(45);  // still in memory 2: unbooked, kept
      const bool struck = q.channel(45) && !q.channel(45)->listed;
      q.setSlot(2, 22);  // memory 2 leaves 45 -> gone
      const bool dropped = !q.channel(45) && q.channel(22);
      const auto store = tmpDir() / "sarac_selftest_chatchn.dat";
      std::filesystem::remove(store);
      q.setStore(store);
      q.setSlot(2, 333);
      q.book();
      Radio q2;
      q2.setStore(store);
      q2.init(Radio::Mode::Full, 2, tx, cities);
      const bool stored = q2.channel(333) && q2.channel(333)->listed && q2.bookedOwn() == std::vector<int>{333};
      std::filesystem::remove(store);
      chans = CK(names) && CK(zero) && CK(numStart) && CK(digits) && CK(numSet) && CK(badZero) && CK(booked) &&
              CK(struck) && CK(dropped) && CK(stored);
    }
    // radio screen: page "Kanäle" (FUN_004e6530: booked 1..999, status = memories), "Buche Kanal" 44,
    // memory number fields 12..14, menu CHAT_CHM.DLG on a double click (FUN_004e8580)
    bool chanPage = false;
    {
      FrontEnd fe(*vfs);
      Radio fr;
      fr.init(Radio::Mode::Full, 2, tx, cities);
      FrontEnd::RadioLink l;
      l.radio = &fr;
      l.ownCity = 2;
      fe.openRadioScreen(l);
      const bool bookOff = fe.debugHidden(44) && !fe.debugHidden(54);  // channel 20 is a table channel
      fe.pressButton(13);  // memory 2: "20" -> "77"
      fe.key(8);
      fe.key(8);
      fe.text("77");
      fe.key(13);
      const bool memSet = fr.slotChannel(2) == 77 && fr.currentSlot() == 2 && fe.debugText(13) == "77" &&
                          !fe.debugHidden(44) && fe.debugHidden(54);
      fe.pressButton(44);
      const bool bookedUi = fr.channel(77) && fr.channel(77)->listed && fe.debugHidden(44);
      fe.pressButton(38);
      const auto rows = fe.debugLines(31);
      bool row77 = false, row20 = false;
      int idx77 = -1;
      for (size_t i = 0; i < rows.size(); ++i) {
        if (rows[i] == "2\t77\t\"77\"") { row77 = true; idx77 = int(i); }
        // memory 1 = 995 (city channel), 3 = 991 (news); 20 left memory 2
        if (rows[i] == "\t20\t\"T9\"" && rows[i + 1] == "\t21\t\"T10\"") row20 = true;
      }
      const bool page = rows.size() == 23 && row77 && row20 && rows[0] == "\t1\t\"T5\"" &&
                        std::find(rows.begin(), rows.end(), "1\t995\t\"Gabriel T107\"") != rows.end() &&
                        std::find(rows.begin(), rows.end(), "3\t991\t\"Gabriel T195\"") != rows.end();
      // double click on the 77 row -> menu; "Definiere als Kanal 3" (line 2)
      int menuAt = -1;
      for (int y = 175; y < 440 && menuAt < 0; ++y)
        if (fe.debugLineAt(31, 100, y) == idx77) {
          fe.doubleClick(100, y);
          if (fe.debugSubKind() == FrontEnd::kSubRadioMenu) menuAt = y;
        }
      int sx = 0, sy = 0;
      fe.debugSubKind(&sx, &sy);
      bool chosen = false;
      for (int y = sy; y < sy + 85 && !chosen; ++y)
        if (fe.debugSubLineAt(sx + 80, y) == 2) { fe.click(sx + 80, y); fe.doubleClick(sx + 80, y); chosen = true; }
      const bool menu = idx77 >= 0 && menuAt >= 0 && chosen && fe.debugSubKind() == 0 && fr.slotChannel(3) == 77;
      chanPage = CK(bookOff) && CK(memSet) && CK(bookedUi) && CK(page) && CK(menu);
    }
    // player list (FUN_0041c620 / FUN_0041c440), friend / blocked flags, removal FUN_0041c6e0, chatmpl.dat
    bool persons = false;
    {
      Radio q;
      q.init(Radio::Mode::Full, 2, tx, cities);
      q.addMessage(20, Radio::Sender::Other, "Zed", "hi", 0, 7);
      q.setPersonInfo(7, "Zed", 3, 2);
      q.findOrAddPerson(5);
      q.setPersonInfo(5, "Amy", 0, 1);
      const bool sorted = q.persons().size() == 2 && q.persons()[0].name == "Amy" && q.persons()[1].name == "Zed" &&
                          q.person(7)->city == 3 && q.person(7)->rank == 2 && q.hasMessage(7) && !q.hasMessage(5);
      q.toggleFriend(7);
      const bool friendC = q.kindOf(*q.messagesOf(20)[0]) == Radio::Sender::Friend;
      q.toggleBlocked(7);
      const bool blocked = !q.addMessage(20, Radio::Sender::Other, "Zed", "spam", 0, 7) && q.messagesOf(20).size() == 1;
      const bool removal = !q.removePerson(7) && q.removePerson(5) && !q.person(5);
      const auto store = tmpDir() / "sarac_selftest_chatmpl.dat";
      std::filesystem::remove(store);
      q.setPersonStore(store);
      q.toggleBlocked(7);  // flags 1 again -> written
      const bool written = std::filesystem::exists(store) && std::filesystem::file_size(store) == 0x40;
      Radio q2;
      q2.setPersonStore(store);
      q2.init(Radio::Mode::FreeForAll, 0, tx, cities);
      const bool loaded = q2.persons().size() == 1 && q2.persons()[0].id == Radio::kSavedId && q2.persons()[0].saved &&
                          q2.persons()[0].name == "Zed" && q2.persons()[0].flags == 1 && q2.persons()[0].city == 3;
      q2.addMessage(1, Radio::Sender::Other, "Zed", "x", 0, 12);  // channel 1 not held in free for all -> dropped
      q2.findOrAddPerson(12);
      q2.setPersonInfo(12, "Zed", 4, 3);  // takes the saved entry over
      const Radio::Person* z = q2.person(12);
      const bool merged = q2.persons().size() == 1 && z && !z->saved && z->flags == 1 && z->city == 4;
      std::filesystem::remove(store);
      persons = CK(sorted) && CK(friendC) && CK(blocked) && CK(removal) && CK(written) && CK(loaded) && CK(merged);
    }
    // radio screen: page "Teilnehmer" (FUN_004e6160) and the menu CHAT_PLM.DLG
    bool peoplePage = false;
    {
      FrontEnd fe(*vfs);
      Radio fr;
      fr.init(Radio::Mode::Full, 2, tx, cities);
      fr.addMessage(20, Radio::Sender::Other, "Zed", "hi", 0, 7);
      fr.setPersonInfo(7, "Zed", 3, 0);
      fr.findOrAddPerson(5);
      fr.setPersonInfo(5, "Amy", 0, 0);
      FrontEnd::RadioLink l;
      l.radio = &fr;
      l.ownCity = 2;
      fe.openRadioScreen(l);
      fe.pressButton(39);
      const auto rows = fe.debugLines(32);
      const bool page = fe.radioPage() == 32 && rows.size() == 2 && rows[0].rfind("Amy\t" + fe.catalog().text(144) + "\t", 0) == 0 &&
                        rows[1].rfind("Zed\t", 0) == 0 && rows[1].substr(rows[1].size() - 4) == "\t \t " &&
                        fe.debugLineColor(32, 0) == 0x94b2 && fe.debugLineColor(32, 1) == -1;
      int menuAt = -1;
      for (int y = 175; y < 440 && menuAt < 0; ++y)
        if (fe.debugLineAt(32, 100, y) == 1) {
          fe.doubleClick(100, y);
          if (fe.debugSubKind() == FrontEnd::kSubRadioMenu) menuAt = y;
        }
      int sx = 0, sy = 0;
      fe.debugSubKind(&sx, &sy);
      bool chosen = false;
      for (int y = sy; y < sy + 100 && !chosen; ++y)
        if (fe.debugSubLineAt(sx + 80, y) == 0) { fe.click(sx + 80, y); fe.doubleClick(sx + 80, y); chosen = true; }
      const auto rows2 = fe.debugLines(32);
      const bool menu = menuAt >= 0 && chosen && (fr.person(7)->flags & 1) && rows2.size() == 2 &&
                        rows2[1].substr(rows2[1].size() - 4) == "\tF\t ";
      // "Suche Agenten" (EDIT 60, button 61, FUN_004e8ad0 0x1D 0x3D / 0x2A): offline "not found" at once
      fe.pressButton(60);
      const bool focus = fe.debugFocus() == 60;
      fe.text("Zed");
      const bool armed = !fe.debugDisabled(61);
      fe.key(13);
      std::string nf = fe.catalog().text(594);
      nf.replace(nf.find("%s"), 2, "Zed");
      const bool offline = fe.okBox() == nf && fe.debugDisabled(61);
      fe.key(13);  // closes the box
      // online: the name goes to the callback; found -> invitation question, busy -> text 20
      std::vector<std::string> asked;
      FrontEnd::RadioLink lo = l;
      lo.find = [&](const std::string& n) { asked.push_back(n); };
      fe.openRadioScreen(lo);
      fe.pressButton(39);
      fe.pressButton(60);
      fe.text("Bob");
      fe.pressButton(61);
      const bool sent = asked.size() == 1 && asked[0] == "Bob" && fe.okBox().empty();
      fe.radioSearchAnswer(4, false);
      const bool invite = fe.questionOpen() &&
                          fe.okBox() == "Bob " + fe.catalog().text(596) + "\n" + fe.catalog().text(597);
      fe.answerQuestion(true);
      const bool accepted = fe.radioInvite() == 4 && fe.okBox().empty();
      fe.text("Cy");
      fe.pressButton(61);
      fe.radioSearchAnswer(0, true);
      const bool busy = fe.okBox() == fe.catalog().text(20);
      peoplePage = CK(page) && CK(menu) && CK(focus) && CK(armed) && CK(offline) && CK(sent) && CK(invite) &&
                   CK(accepted) && CK(busy);
    }
    // private chat (FUN_004e4b00, FUN_0041ebb0, FUN_0041e910, FUN_0041e9a0, FUN_0041eab0, FUN_0041f010)
    bool privChat = false;
    {
      Radio q;
      q.init(Radio::Mode::Full, 2, tx, cities);
      PrivateChat pc(q, tx);
      using O = PrivateChat::Out;
      auto same = [](const std::vector<O>& o, std::vector<O> e) {
        if (o.size() != e.size()) return false;
        for (size_t i = 0; i < o.size(); ++i)
          if (o[i].station != e[i].station || o[i].kind != e[i].kind || o[i].room != e[i].room) return false;
        return true;
      };
      // inviting: kind 3 with room 0, waiting dialog counts down, "Keine Antwort" (kind 2)
      const bool opened = pc.open(7, 0, false) && same(pc.takeOut(), {{7, 3, 0}}) && pc.waitCode() == 9;
      pc.tick(3500);
      const bool counting = pc.waitCode() == 6;
      pc.receive(7, 2, 0, "", 4000, {.dialogOpen = true, .atSea = true});
      const bool refused = pc.waitCode() == PrivateChat::kNoAnswer;
      pc.closeWait();
      pc.open(7, 5000, false);
      pc.takeOut();
      pc.tick(15000);
      const bool timeout = pc.waitCode() == PrivateChat::kNoAnswer;
      pc.closeWait();
      const bool jammedNo = !pc.open(7, 16000, true) && pc.takeOut().empty();
      // invited in the radio screen: dialog, accept -> kind 0 room 0; the server's kind 0 with the room enters it
      pc.receive(5, 3, 0, "Bob", 20000, {.dialogOpen = true, .atSea = true});
      const bool dialog = pc.inviteDialog() && pc.inviterName() == "Bob" && pc.inviteSeconds() == 9;
      pc.answer(true);
      const bool acc = same(pc.takeOut(), {{5, 0, 0}}) && q.privateChannel() == 0 && !pc.inviteDialog();
      pc.receive(5, 0, 1001, "", 20500, {.dialogOpen = true, .atSea = true});
      const bool entered = q.privateChannel() == 1001 && q.currentChannel() == 1001 && q.slotChannel(4) == 1001 &&
                           q.channelName(1001) == tx(28) && q.beginNumber() == -1;
      pc.member(5, "Bob", true, 21000);
      const std::string joinTxt = tx(593);  // test texts "T593" have no "%s"
      const auto pm = q.messagesOf(1001);
      const bool joined = pm.size() == 1 && pm[0]->text == joinTxt && q.person(5) && q.person(5)->busy;
      const bool keep = q.addMessage(1001, Radio::Sender::Other, "Bob", "hi", 21500, 5) && q.messagesOf(1001).size() == 2;
      // a second invitation while in a room is refused (kind 2)
      pc.receive(9, 3, 0, "Cy", 22000, {.dialogOpen = true, .atSea = true});
      const bool second = same(pc.takeOut(), {{9, 2, 0}}) && !pc.inviteDialog();
      // the party leaves: kind 5 -> leave too (kind 5 back), cockpit "Deine Party hat den / privaten Chat verlassen"
      pc.receive(5, 5, 1001, "", 23000, {.atSea = true});
      const auto n5 = pc.takeNotice();
      const bool left = q.privateChannel() == 0 && same(pc.takeOut(), {{5, 5, 1001}}) && !q.person(5)->busy &&
                        q.messagesOf(1001).empty() && n5.ms == 3000 && n5.text == tx(23) + "\n" + tx(24);
      // cockpit invitation (no dialog): question 10 s, "Name / 25 / Ja / Nein"; expires; a blocked inviter is refused
      pc.receive(6, 3, 1002, "Dee", 30000, {.atSea = true});
      const auto nq = pc.takeNotice();
      const bool cockpit = pc.cockpitQuestion() && nq.question && nq.ms == 10000 &&
                           nq.text == "Dee\n" + tx(25) + "\n" + tx(30) + " / " + tx(31);
      pc.tick(41000);
      const bool expired = !pc.cockpitQuestion() && !pc.pending();
      q.findOrAddPerson(6);
      q.toggleBlocked(6);
      pc.receive(6, 3, 0, "Dee", 42000, {.dialogOpen = true, .atSea = true});
      const bool blockedNo = same(pc.takeOut(), {{6, 2, 0}}) && !pc.inviteDialog();
      // joining a room (inviter already in 1003): accept sends kind 0 with 1003 and enters at once
      pc.receive(8, 3, 1003, "Eve", 43000, {.dialogOpen = true, .atSea = true});
      pc.answer(true);
      const bool join = same(pc.takeOut(), {{8, 0, 1003}}) && q.privateChannel() == 1003;
      pc.leave(1);
      const bool own = same(pc.takeOut(), {{1, 5, 1003}}) && q.privateChannel() == 0;
      // trade room of a docked pair - case 6 room 0 asks (kind 6 to the partner), the server's room goes into
      // memory 5; messages of a blocked sender count there; 0xB1 is not shown; device in -> kind 7, memory 5 = 0
      pc.receive(6, 6, 0, "", 50000, {.atSea = true});
      const bool tradeAsk = same(pc.takeOut(), {{6, 6, 0}}) && q.slotChannel(5) == 0;
      pc.receive(6, 6, 1010, "", 50100, {.atSea = true});
      const bool tradeIn = q.tradeChannel() == 1010 && q.slotChannel(5) == 1010 && q.currentChannel() != 1010 &&
                           q.addMessage(1010, Radio::Sender::Other, "Dee", "Ware?", 50200, 6) && pc.takeOut().empty();
      pc.member(6, "Dee", true, 50300);
      const bool tradeNoJoin = q.messagesOf(1010).size() == 1;
      pc.leaveTrade(6);
      const bool tradeOut = same(pc.takeOut(), {{6, 7, 1010}}) && q.slotChannel(5) == 0 && q.messagesOf(1010).empty();
      pc.receive(6, 6, 1011, "", 51000, {.atSea = true});
      pc.receive(6, 7, 1011, "", 51100, {.atSea = true});
      const bool tradeClosed = q.tradeChannel() == 0 && pc.takeOut().empty() && !q.channel(1011);
      privChat = CK(tradeAsk) && CK(tradeIn) && CK(tradeNoJoin) && CK(tradeOut) && CK(tradeClosed) && CK(opened) && CK(counting) && CK(refused) && CK(timeout) && CK(jammedNo) && CK(dialog) && CK(acc) &&
                 CK(entered) && CK(joined) && CK(keep) && CK(second) && CK(left) && CK(cockpit) && CK(expired) &&
                 CK(blockedNo) && CK(join) && CK(own);
    }
    // radio screen: waiting dialog CHAT_PRS, invitation CHAT_PRV, room -> page "Funk", button 45
    bool privScreen = false;
    {
      FrontEnd fe(*vfs);
      Radio fr;
      fr.init(Radio::Mode::Full, 2, tx, cities);
      PrivateChat pc(fr, tx);
      fr.addMessage(20, Radio::Sender::Other, "Zed", "hi", 0, 7);
      fr.setPersonInfo(7, "Zed", 3, 0);
      FrontEnd::RadioLink l;
      l.radio = &fr;
      l.ownCity = 2;
      l.priv = &pc;
      l.ownStation = 1;
      l.invite = [&](int st) { pc.open(st, 0, false); };
      fe.openRadioScreen(l);
      fe.pressButton(39);
      for (int y = 175; y < 440; ++y)
        if (fe.debugLineAt(32, 100, y) == 0) { fe.doubleClick(100, y); break; }
      int sx = 0, sy = 0;
      fe.debugSubKind(&sx, &sy);
      for (int y = sy; y < sy + 100; ++y)
        if (fe.debugSubLineAt(sx + 80, y) == 2) { fe.click(sx + 80, y); fe.doubleClick(sx + 80, y); break; }  // "Privater Chat"
      fe.radioPrivatePoll();
      const bool waiting = fe.debugSubKind() == FrontEnd::kSubPrivWait;
      pc.takeOut();
      pc.receive(7, 0, 1001, "", 1000, {.dialogOpen = true, .atSea = true});
      fe.radioPrivatePoll();
      const bool inRoom = fe.debugSubKind() == 0 && fe.radioPage() == 30 && !fe.debugHidden(45) && fe.debugHidden(55);
      fe.pressButton(45);
      const auto o = pc.takeOut();
      const bool ended = o.size() == 1 && o[0].kind == 5 && o[0].room == 1001 && fr.privateChannel() == 0 &&
                         fe.debugHidden(45);
      pc.receive(7, 3, 0, "Zed", 2000, {.dialogOpen = true, .atSea = true});
      fe.radioPrivatePoll();
      const bool asked = fe.debugSubKind() == FrontEnd::kSubPrivInvite;
      fe.key('y');
      const auto o2 = pc.takeOut();
      const bool yes = fe.debugSubKind() == 0 && o2.size() == 1 && o2[0].kind == 0 && o2[0].station == 7;
      // A237: CHAT_PRV after FUN_004e4c10 0xD / 0x11 - block of widgets 2..7 (165 wide up to the bottom of
      // OK 2) centred in widget 996 of CHAT_SUB (30,154,436,265), texts 4..7 centred by spaces, dark box + frame
      pc.receive(7, 3, 0, "Zed", 3000, {.dialogOpen = true, .atSea = true});
      fe.radioPrivatePoll();
      int x4 = 0, y4 = 0, x2 = 0, y2 = 0, x3 = 0, y3 = 0;
      const bool inv = fe.debugSubKind() == FrontEnd::kSubPrivInvite && fe.debugSubWidget(4, x4, y4) &&
                       fe.debugSubWidget(2, x2, y2) && fe.debugSubWidget(3, x3, y3);
      int hOk = 0, wOk = 0;  // OK picture DLG\g_ok1D (the text button's size)
      Ui okUi(*vfs);
      if (const Image* ok = okUi.image("DLG\\g_ok1D")) { wOk = ok->width; hOk = ok->height; }
      const bool invPlace = x4 == 30 + (436 - 165) / 2 && y4 == 154 + (265 - (100 + hOk)) / 2 && x2 == x4 + 10 &&
                            y2 == y4 + 100 && x3 == x4 + 120 && y3 == y2 && hOk > 0 && wOk > 0;
      const std::string t4 = fe.debugSubText(4), t5 = fe.debugSubText(5), t7 = fe.debugSubText(7);
      const bool invText = t4.size() > 3 && t4.substr(t4.find_first_not_of(' ')) == "Zed" && t4[0] == ' ' &&
                           t5.size() > 1 && t5[0] == ' ' && t7.size() > 2 && t7[0] == ' ' &&
                           t7.substr(t7.find_first_not_of(' ')) == "10";
      Framebuffer ffb;
      fe.drawSub(ffb);
      const auto c565 = [](int R, int G, int B) { return uint16_t(((R & 0xf8) << 8) | ((G & 0xfc) << 3) | (B >> 3)); };
      const auto px = [&](int x, int y) { return ffb.px[size_t(y) * kScreenW + size_t(x)]; };
      const int hBlk = y2 + hOk - y4;
      const bool invFrame = px(x4 - 10, y4 - 10) == c565(4, 4, 4) && px(x4 - 7, y4 - 7) == c565(4, 4, 4) &&
                            px(x4 - 5, y4 - 5) == c565(8, 172, 16) && px(x4 + 165 + 5, y4 + 3) == c565(8, 172, 16) &&
                            px(x4 + 40, y4 + hBlk + 5) == c565(8, 172, 16) && px(x4 - 5, y4 + 40) == c565(8, 172, 16) &&
                            px(x4 + 165 + 9, y4 + hBlk + 9) == c565(4, 4, 4);
      fe.key('n');
      pc.takeOut();
      // "party left" over the radio screen: FUN_004797e0 -> CHAT_EPC (FUN_004e41c0) instead of an OK box, block of 1..3
      // (150 wide) centred the same way, 10-s timer 0x4e4190 ends it; Return ends it as well
      fr.enterPrivate(1002);
      pc.receive(7, 5, 1002, "", 4000, {.dialogOpen = true, .atSea = true});
      const bool noNotice = pc.takeNotice().text.empty() && pc.partyLeftDialog();
      fe.update(20000);
      int e1x = 0, e1y = 0, e2x = 0, e2y = 0;
      const bool epc = fe.debugSubKind() == FrontEnd::kSubPrivLeft && !pc.partyLeftDialog() &&
                       fe.debugSubWidget(1, e1x, e1y) && fe.debugSubWidget(2, e2x, e2y) &&
                       e1x == 30 + (436 - 150) / 2 && e2x == e1x && e2y == e1y + 30 &&
                       fe.debugSubText(1).size() > 1 && fe.debugSubText(1)[0] == ' ' && fe.debugSubText(2)[0] == ' ';
      fe.update(29999);
      const bool epcStays = fe.debugSubKind() == FrontEnd::kSubPrivLeft;
      fe.update(30000);
      const bool epcTimer = fe.debugSubKind() == 0;
      fr.enterPrivate(1003);
      pc.receive(7, 5, 1003, "", 5000, {.dialogOpen = true, .atSea = true});
      fe.update(31000);
      const bool epcAgain = fe.debugSubKind() == FrontEnd::kSubPrivLeft;
      fe.key(13);  // Return
      const bool epcReturn = fe.debugSubKind() == 0;
      privScreen = CK(waiting) && CK(inRoom) && CK(ended) && CK(asked) && CK(yes) && CK(inv) && CK(invPlace) &&
                   CK(invText) && CK(invFrame) && CK(noNotice) && CK(epc) && CK(epcStays) && CK(epcTimer) &&
                   CK(epcAgain) && CK(epcReturn);
    }
    // "Melde Spieler" (FUN_004e5530 / FUN_004e56d0 / FUN_004e5810): the reported player's messages listed and
    // marked, windows of 5 around them, header first; the report store in the original format (the original server)
    bool report = false;
    {
      Radio rr;
      rr.init(Radio::Mode::Full, 2, tx, cities);
      rr.findOrAddPerson(3);
      rr.findOrAddPerson(7);
      rr.setPersonInfo(3, "Bob", 1, 0);
      rr.setPersonInfo(7, "Zed", 1, 0);
      for (int i = 0; i < 12; ++i)
        rr.addMessage(20, i == 5 ? Radio::Sender::Own : Radio::Sender::Other, "x", "m" + std::to_string(i), i,
                      i == 0 || i == 8 ? 3 : i == 5 ? 0 : 7);
      PlayerReport pr;
      pr.open(rr, 3, "Ich", "Kanal");
      const auto b1 = pr.build("Thema");
      const bool listed = pr.rows() == std::vector<int>{0, 8} && pr.rowText(0) == "Bob : m0" && pr.marked(1) &&
                          pr.header().rfind("Kanal 20 \"", 0) == 0 && pr.about() == "Bob";
      const bool windows = b1 && b1->lines.size() == 13 && b1->lines[0] == pr.header() && b1->lines[1] == ">Bob : m0" &&
                           b1->lines[6] == "Ich : m5" && b1->lines[9] == ">Bob : m8" && b1->lines[12] == "Zed : m11" &&
                           b1->subject == "Thema" && b1->station == 3;
      pr.toggle(0);
      const auto b2 = pr.build("");
      const bool one = !pr.marked(0) && b2 && b2->lines.size() == 10 && b2->lines[1] == "Zed : m3" &&
                       b2->lines[6] == ">Bob : m8" && b2->subject.empty();
      pr.toggle(1);
      const bool none = !pr.build("x");
      const auto dir = tmpDir() / "opensarac_reports";
      std::filesystem::remove_all(dir);
      sarac::server::ReportStore st(dir);
      const bool w1 = st.write("Ada", "Bob", "", {"Kanal 20", ">Bob : m0", "Zed : m1"}, 1765000000);
      std::string f2;
      const bool w2 = st.write("Ada", "Bob", "Spam", {"x"}, 1765000000, &f2);
      const auto hs = st.headers();
      std::ifstream in(dir / "65000000a.rep");
      std::stringstream ss;
      ss << in.rdbuf();
      const bool stored = w1 && w2 && hs.size() == 2 && hs[0].reporter == "Ada" && hs[0].about == "Bob" &&
                          hs[0].subject == "None" && hs[0].file == "65000000a" && hs[1].file == "65000000b" &&
                          hs[1].subject == "Spam" && hs[0].time == 1765000000 &&
                          std::filesystem::file_size(dir / "sarac.rep") == 2 * 0xA0 &&
                          ss.str() == "Report from player \"Ada\" about player \"Bob\"\nSubject : None\n Kanal 20\n"
                                      ">Bob : m0\n Zed : m1\n\n";
      std::filesystem::remove_all(dir);
      // front end: Teilnehmer -> menu line 3 -> CHAT_R_S.DLG; subject typed, OK -> the report, CHAT_RSS.DLG
      FrontEnd fe(*vfs);
      std::vector<PlayerReport::Out> sent;
      FrontEnd::RadioLink l;
      l.radio = &rr;
      l.ownCity = 2;
      l.report = [&](const PlayerReport::Out& o) { sent.push_back(o); };
      fe.openRadioScreen(l);
      fe.pressButton(39);
      for (int y = 175; y < 440; ++y)
        if (fe.debugLineAt(32, 100, y) == 0) { fe.doubleClick(100, y); break; }
      fe.debugMenuChoice(3);
      const bool dialog = fe.debugSubKind() == FrontEnd::kSubReport && fe.debugSubText(10) == pr.header() &&
                          fe.debugReport().rows().size() == 2;
      fe.text("Spam");
      fe.reportRowClick(1);
      fe.reportRowClick(1);  // second click on the same row: unmarked
      fe.subClickId(2);
      const bool okSent = sent.size() == 1 && sent[0].subject == "Spam" && sent[0].station == 3 &&
                          sent[0].lines.size() == 7 && sent[0].lines[1] == ">Bob : m0" &&
                          fe.debugSubKind() == FrontEnd::kSubReportDone;
      fe.key(13);
      report = CK(listed) && CK(windows) && CK(one) && CK(none) && CK(stored) && CK(dialog) && CK(okSent) &&
               fe.debugSubKind() == 0;
    }
    // city news (Radio_FillNews FUN_0041f8a0 and its sources) in the original order; filled when a memory
    // gets 990..993, rebuilt 120 s after the newest shown attack (FUN_0041ca70 -> FUN_0041f9f0)
    bool cityNewsOk = false;
    {
      CityNewsInput in;
      in.text = [](int id) -> std::string {
        switch (id) {
          case 270: return "beacon %s %i";
          case 259: return "need %i kg %s";
          case 392: return "outpost (%c%i%i)";
          case 263: return "strat (%c%i%i)";
          case 264: return "%i P";
          case 261: return "struct (%c%i%i)";
          case 262: return "%i p";
          case 391: return "ref (%c%i%i)";
          case 556: return "transport (%c%i%i)";
          case 268: return "kill %s in (%c%i%i) %i";
          default: return "?";
        }
      };
      in.cityName = {"", "Passage", "Gabriel", "Janus", "Demeter", "Pirat", "X"};
      in.atWar = [](int a, int b) { return (a == 3 && b == 2) || (a == 2 && b == 3); };
      in.beaconPrize = 10000;
      in.structurePrize = 7;
      in.strategicPrize = 8;
      in.transportPrize = 9;
      in.nowMs = 1000000;
      in.missions = {{2, "Erz", 500}, {1, "x", 1}};
      in.outposts = {{2, "A12", 999000, 0, 2}, {2, "B11", 800000, 2, 0}};
      in.refineries = {{2, "C33", 995000}, {3, "C34", 999999}};
      in.transports = {{2, "D44", 999990, true}, {3, "E55", 0, true}, {3, "F66", 0, false}};
      const CityNews cn = cityNews(2, in);
      const bool lines = cn.lines == std::vector<std::string>{"beacon Janus 10000", "need 500 kg Erz", "outpost (A12)",
                                                               "struct (A12)", "7 p", "strat (B11)", "8 P", "ref (C33)",
                                                               "transport (D44)", "kill Janus in (E55) 9"} &&
                         cn.newestAttackMs == 999990 && cityNews(5, in).lines.empty();
      Radio rn;
      rn.init(Radio::Mode::Full, 2, tx, cities);
      int calls = 0;
      rn.setNewsSource([&](int city) {
        ++calls;
        return Radio::News{{"news " + std::to_string(city)}, calls == 1 ? 100 : 0};
      });
      rn.refreshNews();
      const auto m1 = rn.messagesOf(991);
      const bool filled = rn.slotChannel(3) == 991 && m1.size() == 1 && m1[0]->text == "news 2" &&
                          m1[0]->kind == Radio::Sender::System && calls == 1;
      rn.expire(100000);
      const bool kept = calls == 1;
      rn.expire(120200);
      const bool rebuilt = calls == 2 && rn.messagesOf(991).size() == 1;
      rn.setSlot(2, 993);
      const bool onSlot = calls == 3 && rn.messagesOf(993).size() == 1 && rn.messagesOf(993)[0]->text == "news 4";
      cityNewsOk = CK(lines) && CK(filled) && CK(kept) && CK(rebuilt) && CK(onSlot);
    }
    radioOk = CK(tc) && CK(tcCycle) && CK(enterOk) && CK(rules) && CK(keyFilter) && CK(logged) && CK(expired) && CK(scr) && CK(reach) &&
              CK(ffa) && CK(full) && CK(codec) && CK(screen) && CK(chans) && CK(chanPage) && CK(persons) &&
              CK(peoplePage) && CK(privChat) && CK(privScreen) && CK(report) && CK(cityNewsOk);
    std::printf("radio: %zu channels, team memory 995, rules, log, codec %s\n", r.channels().size(), radioOk ? "ok" : "FAIL");
  }
  // A229, A233, A237, A239: radio screen switch 80, channel/person menu events, private chat over any dialog,
  // report dialog of the city
  if (section({"radioUi"})) {
    auto tx = [&](int id) { return "T" + std::to_string(id); };
    const std::array<std::string, 5> cities{"Passage", "Gabriel", "Janus", "Demeter", "Pirat"};
    // 1. FUN_004e7180 (asm 0x4e7765..0x4e77df): switch 80 = SWITCH0<memory + 1>; private chat (not jammed, or in a
    // city) -> state 4 = SWITCH05 and 45; jammed at sea -> the memory and the grey 55
    bool sw = false;
    {
      FrontEnd fe(*vfs);
      Radio fr;
      fr.init(Radio::Mode::Full, 2, tx, cities);
      FrontEnd::RadioLink l;
      l.radio = &fr;
      l.ownCity = 2;
      fe.openRadioScreen(l);
      const std::string base = "DLG\\CHAT\\SUB\\SWITCH0";
      const bool mem = fe.debugImageOverride(80) == base + std::to_string(fr.currentSlot() + 1);
      fe.pressButton(84);
      const bool mem4 = fr.currentSlot() == 3 && fe.debugImageOverride(80) == base + "4";
      fr.enterPrivate(1001);
      fe.radioRefresh();
      const bool priv = fe.debugImageOverride(80) == base + "5" && !fe.debugHidden(45) && fe.debugHidden(55);
      l.jammed = true;
      fe.openRadioScreen(l);
      const bool jam = fe.debugImageOverride(80) == base + "4" && fe.debugHidden(45) && !fe.debugHidden(55);
      l.inCity = true;
      fe.openRadioScreen(l);
      const bool city = fe.debugImageOverride(80) == base + "5" && !fe.debugHidden(45);
      sw = CK(mem) && CK(mem4) && CK(priv) && CK(jam) && CK(city);
    }
    // 2. FUN_004e3c80 (jump table 0x4e40c0): click (0x26) only marks, beside the rows nothing, double click (0x28) on
    // a grey row (+0x14) keeps the menu, Return (0x16) takes the marked row without the grey test
    bool menu = false;
    {
      FrontEnd fe(*vfs);
      Radio fr;
      fr.init(Radio::Mode::Full, 2, tx, cities);
      fr.addMessage(20, Radio::Sender::Other, "Zed", "hi", 0, 7);
      fr.setPersonInfo(7, "Zed", 3, 0);
      FrontEnd::RadioLink l;
      l.radio = &fr;
      l.ownCity = 2;
      l.jammed = true;  // rows 2 and 3 grey (DAT_00642ee8 | 0xC)
      fe.openRadioScreen(l);
      fe.pressButton(39);
      for (int y = 175; y < 440; ++y)
        if (fe.debugLineAt(32, 100, y) == 0) { fe.doubleClick(100, y); break; }
      int sx = 0, sy = 0;
      const bool opened = fe.debugSubKind(&sx, &sy) == FrontEnd::kSubRadioMenu;
      int y0 = -1, y2 = -1;
      for (int y = sy; y < sy + 100; ++y) {
        if (y0 < 0 && fe.debugSubLineAt(sx + 80, y) == 0) y0 = y;
        if (y2 < 0 && fe.debugSubLineAt(sx + 80, y) == 2) y2 = y;
      }
      fe.click(sx + 80, y0);
      const bool clickStays = fe.debugSubKind() == FrontEnd::kSubRadioMenu && !(fr.person(7)->flags & 1);
      fe.click(sx + 2, sy + 2);  // beside the rows
      const bool besideStays = fe.debugSubKind() == FrontEnd::kSubRadioMenu;
      fe.click(sx + 80, y2);
      fe.doubleClick(sx + 80, y2);
      const bool greyStays = y2 >= 0 && fe.debugSubKind() == FrontEnd::kSubRadioMenu;
      fe.key(13);  // Return on the marked grey row: the menu ends, FUN_004e8580 does nothing for it
      const bool returnEnds = fe.debugSubKind() == 0 && !(fr.person(7)->flags & 1);
      for (int y = 175; y < 440; ++y)
        if (fe.debugLineAt(32, 100, y) == 0) { fe.doubleClick(100, y); break; }
      fe.click(sx + 80, y0);
      fe.doubleClick(sx + 80, y0);
      const bool chosen = fe.debugSubKind() == 0 && (fr.person(7)->flags & 1);
      menu = CK(opened) && CK(y0 >= 0) && CK(clickStays) && CK(besideStays) && CK(greyStays) && CK(returnEnds) &&
             CK(chosen);
    }
    // 3. FUN_0041ebb0 with FUN_00430ef0: in a city department the invitation opens CHAT_PRV over the dialog; at an
    // outpost (+0x3CD) it is refused with kind 2; in the cockpit (no dialog) the cockpit question
    bool inv = false;
    {
      FrontEnd fe(*vfs);
      Radio fr;
      fr.init(Radio::Mode::Full, 2, tx, cities);
      PrivateChat pc(fr, tx);
      fe.setPrivateChat(&fr, &pc);
      const bool cockpit = !fe.privateDialogOpen() && fe.radioAtSea() && !fe.radioAtOutpost();
      fe.enterCity(0);
      const bool cityCtx = fe.privateDialogOpen() && !fe.radioAtSea() && !fe.radioAtOutpost();
      pc.receive(7, 3, 0, "Zed", 1000,
                 {.dialogOpen = fe.privateDialogOpen(),
                  .jammed = true,
                  .atSea = fe.radioAtSea(),
                  .atOutpost = fe.radioAtOutpost()});
      fe.radioPrivatePoll();
      const bool cityDialog = pc.takeOut().empty() && fe.debugSubKind() == FrontEnd::kSubPrivInvite;  // jammed, not at sea
      fe.key('n');
      const auto no = pc.takeOut();
      const bool declined = fe.debugSubKind() == 0 && no.empty() && !pc.pending();  // FUN_0041e910(0): nothing sent
      fe.enterOutpost(0, 0, 2);
      const bool outCtx = fe.radioAtOutpost();
      pc.receive(7, 3, 0, "Zed", 3000,
                 {.dialogOpen = fe.privateDialogOpen(), .atSea = fe.radioAtSea(), .atOutpost = fe.radioAtOutpost()});
      const auto o = pc.takeOut();
      const bool outRefused = o.size() == 1 && o[0].kind == 2 && o[0].station == 7 && !pc.pending();
      inv = CK(cockpit) && CK(cityCtx) && CK(cityDialog) && CK(declined) && CK(outCtx) && CK(outRefused);
    }
    // 4. FUN_004e5fa0: CHAT_R_C.DLG (70,165) in a city, CHAT_R_S.DLG (28,152) at sea
    bool rep = false;
    {
      FrontEnd fe(*vfs);
      Radio fr;
      fr.init(Radio::Mode::Full, 2, tx, cities);
      fr.addMessage(20, Radio::Sender::Other, "Zed", "hi", 0, 7);
      fr.setPersonInfo(7, "Zed", 3, 0);
      FrontEnd::RadioLink l;
      l.radio = &fr;
      l.ownCity = 2;
      fe.openRadioScreen(l);
      fe.debugOpenReport(7);
      int x1 = 0, y1 = 0, x2 = 0, y2 = 0;
      const bool sea = fe.debugSubKind(&x1, &y1) == FrontEnd::kSubReport && x1 == 28 && y1 == 152;
      l.inCity = true;
      fe.openRadioScreen(l);
      fe.debugOpenReport(7);
      const bool city = fe.debugSubKind(&x2, &y2) == FrontEnd::kSubReport && x2 == 70 && y2 == 165;
      rep = CK(sea) && CK(city);
    }
    // 5. A229: FUN_004e6820 keeps the reading position of list 30 (+0x78) unless the scroller stood at its
    // end (+0x5C == +0x4C) - then to the end (FUN_00566400); FUN_00564cb0 pulls a window reaching past the end up
    bool keep = false;
    {
      const bool fn = sarac::listRefreshTop(0, 0, 5, 18) == 0 && sarac::listRefreshTop(0, 5, 30, 18) == 12 &&
                      sarac::listRefreshTop(12, 30, 31, 18) == 13 && sarac::listRefreshTop(3, 30, 31, 18) == 3 &&
                      sarac::listRefreshTop(13, 31, 20, 18) == 2 && sarac::listRefreshTop(40, 50, 10, 18) == 9 &&
                      sarac::listRefreshTop(25, 50, 20, 5) == 19 && sarac::listRefreshTop(10, 50, 20, 5) == 10 &&
                      sarac::listRefreshTop(17, 50, 20, 5) == 15;
      FrontEnd fe(*vfs);
      Radio fr;
      fr.init(Radio::Mode::Full, 2, tx, cities);
      const int ch = fr.currentChannel();
      for (int i = 0; i < 40; ++i) fr.addMessage(ch, Radio::Sender::Other, "Zed", "m" + std::to_string(i), i, 7);
      FrontEnd::RadioLink l;
      l.radio = &fr;
      l.ownCity = 2;
      fe.openRadioScreen(l);
      const int rows = int(fe.debugLines(30).size());
      const int endTop = fe.debugLineScroll(30);
      const bool atEnd = rows > 5 && endTop > 0;
      fr.addMessage(ch, Radio::Sender::Other, "Zed", "neu", 41, 7);
      fe.radioRefresh();
      const bool follows = fe.debugLineScroll(30) == endTop + int(fe.debugLines(30).size()) - rows;
      fe.debugSetLineScroll(30, 2);  // the reader scrolled up
      fr.addMessage(ch, Radio::Sender::Other, "Zed", "noch", 42, 7);
      fe.radioRefresh();
      const bool held = fe.debugLineScroll(30) == 2;
      keep = CK(fn) && CK(atEnd) && CK(follows) && CK(held);
    }
    // 6. A239: FUN_004e5530 wraps a long message over several list rows with the same item data; a click on
    // any of them flips the whole message (FUN_004e56d0); FUN_004e5810 for index 4 before any window starts at -1:
    // FUN_00425990(-1) = the first entry, sent twice
    bool wrap = false;
    {
      Radio fr;
      fr.init(Radio::Mode::Full, 2, tx, cities);
      fr.findOrAddPerson(7);
      fr.setPersonInfo(7, "Zed", 3, 0);
      std::string longText;
      for (int i = 0; i < 40; ++i) longText += "wort" + std::to_string(i) + " ";
      fr.addMessage(20, Radio::Sender::Other, "Zed", longText, 0, 7);
      fr.addMessage(20, Radio::Sender::Other, "Zed", "kurz", 1, 7);
      FrontEnd fe(*vfs);
      std::vector<PlayerReport::Out> sent;
      FrontEnd::RadioLink l;
      l.radio = &fr;
      l.ownCity = 2;
      l.report = [&](const PlayerReport::Out& o) { sent.push_back(o); };
      fe.openRadioScreen(l);
      fe.debugOpenReport(7);
      const int lines = fe.debugReportLines();
      const bool several = fe.debugReport().rows().size() == 2 && lines >= 3;
      fe.reportRowClick(1);  // second row of the first message: remembered
      fe.reportRowClick(1);  // flips message 0 (all its rows)
      const bool flipped = !fe.debugReport().marked(0) && fe.debugReport().marked(1);
      fe.subClickId(2);
      const bool sentOne = sent.size() == 1 && sent[0].lines.size() == 3 && sent[0].lines[2] == ">Zed : kurz";
      Radio r4;
      r4.init(Radio::Mode::Full, 2, tx, cities);
      r4.findOrAddPerson(3);
      r4.setPersonInfo(3, "Bob", 1, 0);
      for (int i = 0; i < 7; ++i) r4.addMessage(20, Radio::Sender::Other, "x", "m" + std::to_string(i), i, i == 4 ? 3 : 7);
      PlayerReport p4;
      p4.open(r4, 3, "Ich", "Kanal");
      const auto b4 = p4.build("");
      const bool minus1 = b4 && b4->lines.size() == 9 && b4->lines[1] == "m0" && b4->lines[2] == "m0" &&
                          b4->lines[3] == "m1" && b4->lines[6] == ">Bob : m4" && b4->lines[8] == "m6";
      wrap = CK(several) && CK(flipped) && CK(sentOne) && CK(minus1);
    }
    // 7. A228: the cursors flip per drawing (DAT_00603b7c / DAT_00603b80, 0 at the start); channel 1 from a
    // proxy farther than 100000 is dropped (FUN_0041c740); a new home moves only the city / news memories (FUN_0041f830)
    bool blink = false, far1 = false, home = false;
    {
      TestWorld world(*vfs);
      world.setHomeCity("Gabriel", 2);
      Ui hui(*vfs);
      if (const Font* f4 = hui.fontId(4)) {
        (void)world.radioMut().beginInput(false);
        RadioCursor cur;
        auto green = [&](const Framebuffer& fb) {
          int n = 0;
          for (uint16_t c : fb.px) n += c == rgb565(0, 200, 0);
          return n;
        };
        Framebuffer a, b, c;
        drawRadioDisplay(a, hui, *f4, world, 176, 326, 292, 140, cur);
        drawRadioDisplay(b, hui, *f4, world, 176, 326, 292, 140, cur);
        drawRadioDisplay(c, hui, *f4, world, 176, 326, 292, 140, cur);
        blink = CK(world.radio().textInput()) && CK(green(b) - green(a) == f4->height - 1) && CK(green(c) == green(a));
      }
      world.radioMut().setSlot(1, 1);
      const Vec3 me = world.subPos();
      RemoteSubs::View vfar, vnear;
      vfar.station = 7;
      vfar.pos = {me.x + 150000.0f, me.y, me.z};
      vnear.station = 8;
      vnear.pos = {me.x + 60000.0f, me.y, me.z};
      world.setRemoteSubs({vfar, vnear});
      const bool dropped = !world.radioReceive(1, "Zed", "fern", 7);
      const bool kept = world.radioReceive(1, "Ann", "nah", 8) && world.radioReceive(1, "Cid", "ohne", 9) &&
                        world.radioReceive(20, "Zed", "anderer Kanal", 7);
      far1 = CK(dropped) && CK(kept);
      Radio hr;
      hr.init(Radio::Mode::Full, 2, tx, cities);
      hr.addMessage(20, Radio::Sender::Other, "Zed", "bleibt", 0, 7);
      const bool start = hr.slotChannel(1) == 0x3E3 && hr.slotChannel(3) == 0x3DF;
      hr.changeHome(3);
      const bool moved = hr.slotChannel(1) == 0x3E4 && hr.slotChannel(2) == 20 && hr.slotChannel(3) == 0x3E0 &&
                         hr.ownCity() == 3 && hr.messagesOf(20).size() == 1;
      hr.changeHome(5);  // pirates: the city channel becomes 0x30F, news 0x3DD + 5
      const bool pirate = hr.slotChannel(1) == 0x30F && hr.slotChannel(3) == 0x3E2;
      world.radioMut().addMessage(20, Radio::Sender::Other, "Zed", "bleibt", 0, 7);
      const size_t before = world.radio().messagesOf(20).size();
      world.setHomeCity("Janus", 3);
      const bool worldMoved = world.radio().slotChannel(1) == 1 && world.radio().slotChannel(3) == 0x3E0 &&
                              world.radio().messagesOf(20).size() == before && before > 0;
      world.setHomeCity("", 0);  // expulsion: memories stay, only +0x3C1
      const bool expel = world.radio().slotChannel(3) == 0x3E0 && world.radio().ownCity() == 0;
      home = CK(start) && CK(moved) && CK(pirate) && CK(worldMoved) && CK(expel);
    }
    // 8. A54: online the Agententreff of a city is the radio screen with CHAT_CIT / CHAT_PIR (FUN_004795e0,
    // Chat_Handler FUN_004e8ad0 with DAT_005dbd44 != 0): 47 off, 100 = city name, no mini sonar, the jammer has no
    // effect, the city variants of the dialogs, no key commands; 46 / Esc back to SEL_DEP; offline the AgentMeet
    bool cityRoom = false;
    {
      TestWorld world(*vfs);
      world.setHomeCity("Gabriel", 2);
      Radio fr;
      fr.init(Radio::Mode::Full, 2, tx, cities);
      fr.addMessage(20, Radio::Sender::Other, "Zed", "hallo", 0, 7);
      std::vector<std::string> said;
      FrontEnd fe(*vfs);
      fe.homeCity = 2;
      fe.cityRadio = [&](FrontEnd::RadioLink& l) {
        l.radio = &fr;
        l.ownCity = 2;
        l.jammed = true;  // the last value from the sea (DAT_00603b64 is not updated in a city)
        l.ownJammer = true;
        l.say = [&](const std::string& t) { said.push_back(t); };
        return true;
      };
      fe.enterCity(0);  // Gabriel (SEL 2)
      fe.pressButton(21);
      const std::string bg = fe.debugBackground();
      const bool opened = fe.state() == FrontEnd::State::RadioScreen && fe.radioInCity() && !fe.radioAtSea() &&
                          !fe.seaWidgets() && fe.debugHidden(47) && fe.debugDisabled(47) &&
                          fe.debugText(100).find("Gabriel") != std::string::npos;
      // jammed at sea: memory heads show text 198 / the input is locked; in the city the newest message and input 50
      fr.setSlot(fr.currentSlot(), 20);
      fe.radioRefresh();
      const bool noJam = fe.debugText(1 + fr.currentSlot()).find("hallo") != std::string::npos &&
                         !fe.debugDisabled(50);
      int bx = 0, by = 0;
      fe.showOkBox("x");
      const auto box = fe.debugBox();
      bx = box[0], by = box[1];
      fe.key(13);  // closes the OK box
      const bool area = by > 170 && by < 170 + 275 && bx > 70 && bx < 70 + 370;
      fe.key(27);
      const bool back = fe.state() == FrontEnd::State::City && !fe.radioInCity();
      fe.pressButton(21);
      fe.pressButton(46);
      const bool back46 = fe.state() == FrontEnd::State::City;
      // pirate city (SEL 5): CHAT_PIR (another background)
      FrontEnd fp(*vfs);
      fp.homeCity = 2;
      fp.cityRadio = fe.cityRadio;
      fp.enterCity(4);
      fp.pressButton(21);
      const bool pirate = fp.state() == FrontEnd::State::RadioScreen && fp.debugBackground() != bg;
      // offline: no link -> the AgentMeet department
      FrontEnd fo(*vfs);
      fo.homeCity = 2;
      fo.enterCity(0);
      fo.pressButton(21);
      const bool offline = fo.state() == FrontEnd::State::Department && !fo.radioInCity();
      // World::radioSay: a jammed SARAC may talk in a city (FUN_0041cc80 with DAT_005dbd44), not at sea
      FrontEnd fj(*vfs);
      fj.newPlayer();
      fj.installStartTanks();
      world.setPlayer(&fj.player);
      world.setShip(&fj.player.ship);
      world.setCargo(&fj.player.cargo);
      world.setPose(300.5f, 300.5f, 1500, 0, 0);
      world.setNetChat(true);
      world.toggleJammer();
      world.radioMut().setSlot(world.radio().currentSlot(), 20);
      const bool jamming = world.jammed();
      world.radioSay("auf See");
      const bool seaBlocked = world.takeRadioOut().empty();
      world.setRadioInCity(true);
      world.radioSay("in der Stadt");
      const auto out = world.takeRadioOut();
      const bool citySent = out.size() == 1 && out[0].second == "in der Stadt";
      cityRoom = CK(opened) && CK(noJam) && CK(area) && CK(back) && CK(back46) && CK(pirate) && CK(offline) &&
                 CK(jamming) && CK(seaBlocked) && CK(citySent);
    }
    // 9. (A54) "Speichere Nachrichten" 43 -> FUN_004e60d0 CHAT_LOS (28,154) at sea / CHAT_LOC (70,170) in the
    // city's room, FUN_004e6030 ends it with Return / a key / OK 2; Chat_Handler 0x11 draws the green line (8,172,16)
    // at (30,170) 431 wide; (A229) FUN_00566400 selects the last row of list 30 when the list follows its end; (A237)
    // CHAT_PRV opens over the channel menu (dialog stack), the menu is the top again afterwards, the input field loses
    // the focus (Chat_Handler 0 / 0x29 -> Ui_SetFocus(0)); memory rows without a sender name keep their colour
    bool t255 = false;
    {
      FrontEnd fe(*vfs);
      Radio fr;
      fr.init(Radio::Mode::Full, 2, tx, cities);
      const int ch = fr.currentChannel();
      for (int i = 0; i < 30; ++i) fr.addMessage(ch, Radio::Sender::Other, "Zed", "m" + std::to_string(i), i, 7);
      fr.setPersonInfo(7, "Zed", 3, 0);
      FrontEnd::RadioLink l;
      l.radio = &fr;
      l.ownCity = 2;
      fe.openRadioScreen(l);
      const int rows = int(fe.debugLines(30).size());
      const bool lastRow = rows > 0 && fe.debugLineHighlight(30) == rows - 1;
      fe.debugSetLineScroll(30, 0);  // the reader scrolled up: FUN_00564400 cleared the selection, no FUN_00566400
      fr.addMessage(ch, Radio::Sender::Other, "Zed", "neu", 31, 7);
      fe.radioRefresh();
      const bool noRow = fe.debugLineHighlight(30) == -1;
      Framebuffer fb;
      fe.draw(fb);
      const uint16_t green = uint16_t(((8 & 0xf8) << 8) | ((172 & 0xfc) << 3) | (16 >> 3));
      const bool line = fb.px[size_t(170) * kScreenW + 30] == green && fb.px[size_t(170) * kScreenW + 460] == green &&
                        fb.px[size_t(170) * kScreenW + 461] != green;
      fe.pressButton(43);
      int lx = 0, ly = 0;
      const bool logSea = fe.debugSubKind(&lx, &ly) == FrontEnd::kSubLogDone && lx == 28 && ly == 154;
      fe.key(13);
      const bool logReturn = fe.debugSubKind() == 0;
      fe.pressButton(43);
      fe.key('x');  // any other key ends it too (0x4e6057)
      const bool logKey = fe.debugSubKind() == 0;
      l.inCity = true;
      fe.openRadioScreen(l);
      fe.pressButton(43);
      const bool logCity = fe.debugSubKind(&lx, &ly) == FrontEnd::kSubLogDone && lx == 70 && ly == 170;
      fe.subClickId(2);
      const bool logOk = fe.debugSubKind() == 0;
      // memory row 1 + slot: a message without a sender keeps the colour of the row
      l.inCity = false;
      fe.openRadioScreen(l);
      const int slot = fr.currentSlot();
      const int before = fe.debugTextColor(1 + slot);
      fr.addMessage(ch, Radio::Sender::System, "", "ohne Namen", 40, 0xFFFE);
      fe.radioRefresh();
      const bool keepColour = before >= 0 && fe.debugTextColor(1 + slot) == before &&
                              fe.debugText(1 + slot).find("ohne Namen") != std::string::npos;
      // the invitation over the channel menu
      PrivateChat pc(fr, tx);
      fe.setPrivateChat(&fr, &pc);
      fe.pressButton(39);
      for (int y = 175; y < 440; ++y)
        if (fe.debugLineAt(32, 100, y) == 0) { fe.doubleClick(100, y); break; }
      const bool menuOpen = fe.debugSubKind() == FrontEnd::kSubRadioMenu;
      pc.receive(9, 3, 0, "Ann", 1000,
                 {.dialogOpen = fe.privateDialogOpen(), .atSea = fe.radioAtSea(), .atOutpost = fe.radioAtOutpost()});
      fe.radioPrivatePoll();
      const auto below = fe.debugSubsBelow();
      const bool stacked = fe.debugSubKind() == FrontEnd::kSubPrivInvite && below.size() == 1 &&
                           below[0] == FrontEnd::kSubRadioMenu;
      fe.key('n');
      (void)pc.takeOut();
      const bool restored = fe.debugSubKind() == FrontEnd::kSubRadioMenu && fe.debugSubsBelow().empty();
      fe.key(27);
      const bool menuEnds = fe.debugSubKind() == 0;
      // without a sub dialog the radio screen is on top: the input field loses its focus before CHAT_PRV opens
      fe.pressButton(37);  // page 30 (the messages): input 50 focused
      const bool focused = fe.debugFocus() == 50;
      pc.receive(9, 3, 0, "Ann", 5000,
                 {.dialogOpen = fe.privateDialogOpen(), .atSea = fe.radioAtSea(), .atOutpost = fe.radioAtOutpost()});
      fe.radioPrivatePoll();
      const bool unfocus = fe.debugSubKind() == FrontEnd::kSubPrivInvite && fe.debugFocus() == -1;
      t255 = CK(lastRow) && CK(noRow) && CK(line) && CK(logSea) && CK(logReturn) && CK(logKey) && CK(logCity) &&
             CK(logOk) && CK(keepColour) && CK(menuOpen) && CK(stacked) && CK(restored) && CK(menuEnds) &&
             CK(focused) && CK(unfocus);
    }
    // 10. A237: FUN_004e6d10 -> FUN_00560a00 background of the memory rows: (100,100,100) for the active
    // memory without a private chat, otherwise (8,8,8); STATIC_TEXT FUN_00560e00 fills the widget with it. The OK box
    // (FUN_004357a0 -> FUN_00434de0 -> FUN_00430f50) is on the dialog stack: CHAT_PRV opens over it and gets the keys,
    // drawn after the box; the box is on top again afterwards
    bool t256 = false;
    {
      FrontEnd fe(*vfs);
      Radio fr;
      fr.init(Radio::Mode::Full, 2, tx, cities);
      FrontEnd::RadioLink l;
      l.radio = &fr;
      l.ownCity = 2;
      fe.openRadioScreen(l);
      fe.radioRefresh();
      const int slot = fr.currentSlot(), other = (slot + 1) % 4;
      auto rgb = [](int R, int G, int B) { return int(((R & 0xf8) << 8) | ((G & 0xfc) << 3) | (B >> 3)); };
      const bool bgActive = fe.debugTextBg(1 + slot) == rgb(100, 100, 100);
      const bool bgOther = fe.debugTextBg(1 + other) == rgb(8, 8, 8);
      int rx = 0, ry = 0, rw = 0, rh = 0;
      Framebuffer fb;
      fe.draw(fb);
      const bool bgDrawn = fe.debugWidgetRect(1 + slot, rx, ry, rw, rh) && rw > 4 &&
                           fb.px[size_t(ry + rh - 1) * kScreenW + rx + rw - 2] == uint16_t(rgb(100, 100, 100));
      PrivateChat pc(fr, tx);
      fe.setPrivateChat(&fr, &pc);
      fe.showOkBox("Box");
      pc.receive(9, 3, 0, "Ann", 1000,
                 {.dialogOpen = fe.privateDialogOpen(), .atSea = fe.radioAtSea(), .atOutpost = fe.radioAtOutpost()});
      fe.radioPrivatePoll();
      const bool overOk = fe.debugSubKind() == FrontEnd::kSubPrivInvite && fe.debugSubOverOk() && !fe.okBox().empty();
      Framebuffer fb2;
      fe.draw(fb2);  // the invitation's dark box (4,4,4) lies over the OK box
      fe.key('n');   // the invitation takes the key, the OK box stays
      (void)pc.takeOut();
      const bool boxStays = fe.debugSubKind() == 0 && !fe.okBox().empty();
      fe.key(13);
      const bool boxEnds = fe.okBox().empty();
      t256 = CK(bgActive) && CK(bgOther) && CK(bgDrawn) && CK(overOk) && CK(boxStays) && CK(boxEnds);
    }
    radioUiOk = CK(sw) && CK(menu) && CK(inv) && CK(rep) && CK(keep) && CK(wrap) && CK(blink) && CK(far1) && CK(home) &&
                CK(cityRoom) && CK(t255) && CK(t256);
    std::printf("radioUi: switch 80, menu events, invitation over dialogs, report dialog, list position, wrap, cursor, "
                "channel 1, home, agents' room, log dialog, dialog stack %s\n", radioUiOk ? "ok" : "FAIL");
  }
  if (section({"combatMode"})) {
    // combat game: arena 1 from the server (+-1000 m around the world centre), border, no docking/capsule, revival
    TestWorld world(*vfs);
    FrontEnd fa(*vfs);
    fa.newPlayer();
    world.setCargo(&fa.player.cargo);
    world.setPlayer(&fa.player);
    world.setShip(&fa.player.ship);
    world.setPose(512.5f, 512.5f, 1500, 0, 0);
    world.update(0.02f);
    const int x0 = 0x200000 - 100000, z0 = 0x200000 - 100000, d = 200000;
    const int toolsFull = world.debugSpawnKind(12, "Tool");
    world.setCombatArena(x0, z0, d, d);
    world.placeInArena();
    const int toolsCombat = world.debugSpawnKind(12, "Tool");
    const bool objects = toolsFull == 0 && toolsCombat > 0;  // SARACC00.GLP: weapons/armour/artifacts on the ground
    // war table after Game_StartMode: free for all all at war; team combat (own team 3): peace with 1 and 2, war with
    // 4..6; teams 1 and 2 at war with 3 (pair i > j: 0 only if i == own - 1)
    world.setCombatWars(1, 3);
    const bool team = !world.atWar(3, 1) && !world.atWar(3, 2) && world.atWar(3, 4) && world.atWar(3, 6) &&
                      world.atWar(1, 2) && !world.atWar(1, 3) && !world.atWar(0, 4);
    // team combat cockpit: cabin\saraccg.cbn -> mode buttons SCORG1..5, Tab cycles 1 2 3 4 6 (FUN_005329a0),
    // mode 6 = scores (FUN_00442b00) with "Du" and the four teams, own team marked
    std::vector<uint16_t> tcButton;
    if (const Image* b = world.debugModeButton(4)) tcButton = b->pixels16;
    std::vector<int> tcModes;
    world.setCockpitMode(1);
    for (int i = 0; i < 5; ++i) {
      world.cycleCockpitMode(1);
      tcModes.push_back(world.cockpitMode());
    }
    world.cycleCockpitMode(-1);
    const int tcBack = world.cockpitMode();  // 6 -> 4 (5 skipped backwards too)
    world.setTeamScores({{{1, 2, 3}, {4, 5, 6}, {7, 8, 9}, {10, 11, 12}}});
    // FUN_004ab7e0: only the victim counts; foreign shooter of team 1: 0x10 -> own +0x3D0, own team
    // downed, team 1 kills; 0x0F -> own +0x3D0, both teams crashes; own crash 0x0E -> +0x3D4 and own team crashes
    world.setOwnCounters(0, 0, 0);
    world.noteKillNotice(0x10, true, true, false, 3);  // I shot somebody: nothing (kills come with the record)
    world.noteKillNotice(0x10, true, false, true, 1);  // team 1 shot me
    world.noteKillNotice(0x0F, true, false, true, 1);  // mutual with team 1
    world.noteKillNotice(0x0E, false, false, true);  // I crashed
    world.noteKillNotice(0x10, true, false, false, 1);  // others: nothing
    const int ownT = world.homeSelId();
    const auto rows = world.scoreRows();
    auto tv = [&](int t, int k) {  // expected team value from the base {1..12}
      int v = (t - 1) * 3 + k + 1;
      if (world.teamCombat()) {
        if (t == 1 && k == 0) ++v;          // 0x10: shooter's team kills
        if (t == 1 && k == 2) ++v;          // 0x0F: shooter's team crashes
        if (t == ownT && k == 1) ++v;       // 0x10: own team downed
        if (t == ownT && k == 2) v += 2;    // 0x0F + 0x0E: own team crashes
      }
      return v;
    };
    bool teamsOk = rows.size() == 5;
    for (int t = 1; teamsOk && t <= 4; ++t)
      teamsOk = rows[size_t(t)].kills == tv(t, 0) && rows[size_t(t)].downed == tv(t, 1) && rows[size_t(t)].crashes == tv(t, 2);
    const bool scores = CK(rows.size() == 5) && CK(rows[0].name == world.text(29)) && CK(rows[0].own) &&
                        CK(rows[0].kills == 0) && CK(rows[0].downed == 2) && CK(rows[0].crashes == 1) && CK(teamsOk) &&
                        CK(world.teamCombat()) && CK(rows[3].own == (world.homeSelId() == 3)) && CK(!rows[1].own);
    const bool tcCockpit = tcModes == std::vector<int>{2, 3, 4, 6, 1} && tcBack == 6 && scores;
    // radio in team combat (team = home city of the world): memory 2 = 0x3E1 + team, Enter only in mode 3,
    // offline the own message goes into the log as "Du"
    const int rTeam = 3;  // setCombatWars(1, 3) above
    world.setView(World::View::Cockpit);
    world.setCockpitMode(1);
    const bool noEnter = !world.radioEnter();
    world.setCockpitMode(3);
    const bool radioSlot = rTeam < 1 || world.radio().currentChannel() == 0x3E1 + rTeam;
    const bool entered = rTeam < 1 || world.radioEnter();
    world.radioText("Hallo");
    world.radioKey(0x0D);
    const auto said = world.radio().messagesOf(world.radio().currentChannel());
    const bool noMain = !world.radioMainChannel();  // R FUN_0045fd70: not in a combat game
    const bool radioWorld = CK(noEnter) && CK(radioSlot) && CK(entered) && CK(noMain) &&
                            CK(rTeam < 1 || (said.size() == 1 && said[0]->text == "Hallo" &&
                                             said[0]->kind == Radio::Sender::Own && !world.radioTyping()));
    world.setCombatWars(2, 3);
    std::vector<uint16_t> ffaButton;
    if (const Image* b = world.debugModeButton(4)) ffaButton = b->pixels16;
    std::vector<int> ffaModes;
    world.setCockpitMode(1);
    for (int i = 0; i < 4; ++i) {
      world.cycleCockpitMode(1);
      ffaModes.push_back(world.cockpitMode());
    }
    const bool ffaCockpit = ffaModes == std::vector<int>{2, 3, 4, 1} && !tcButton.empty() && !ffaButton.empty() &&
                            tcButton != ffaButton;  // SCORG5 vs BUTTG5
    const bool ffa = world.atWar(3, 1) && world.atWar(3, 3) && world.atWar(1, 2) &&
                     world.cityNewsFor(1).lines.size() == 6 &&
                     world.cityNewsFor(1).lines[0].rfind("Berge Signalfeuer von ", 0) == 0;  // beacon prize
    const bool wars = team && ffa;
    auto inside = [&](const Vec3& p) { return p.x >= x0 && p.x <= x0 + d && p.z >= z0 && p.z <= z0 + d; };
    bool placed = true;
    for (int i = 0; i < 5; ++i) {
      world.placeInArena();
      placed =
          placed && inside(world.subPos()) && world.subPos().y > world.groundHeight(world.subPos().x, world.subPos().z);
    }
    const bool locked = world.combat() && !world.canDock() && !world.releaseCapsule() && world.teleportPadEntered() < 0;
    world.popMessage();
    world.setPose(600.5f, 512.5f, 1500, 0, 0);  // outside the arena
    world.update(0.02f);
    const Vec3 b = world.subPos();
    const std::string borderMsg = world.popMessage();
    const int borderMs = world.messageMs();
    // two lines 211 / 321 for 2000 ms, set again on every tick at the border (FUN_0043a880 extends)
    world.setPose(600.5f, 512.5f, 1500, 0, 0);
    world.update(0.02f);
    const std::string borderAgain = world.popMessage();
    // A226: counters of the record at the login (World::setOwnCounters, FUN_004a2380) in the score rows
    world.setOwnCounters(3, 2, 1);
    const auto rowsRec = world.scoreRows();
    const bool recCounters = rowsRec[0].kills == 3 && rowsRec[0].downed == 2 && rowsRec[0].crashes == 1;
    const bool border = CK((std::fabs(b.x - float(x0 + d)) < 1.0f || std::fabs(b.x - float(x0)) < 1.0f) && inside(b)) &&
                        CK(borderMsg == world.text(211) + "\n" + world.text(321)) && CK(borderMs == 2000) &&
                        CK(borderAgain == borderMsg) && CK(recCounters);
    for (int i = 0; i < 200 && !world.destroyed(); ++i)
      world.applyRemoteHit(9, "Gegner", DamageKind::Collision, 1 + i % 6, 255);
    const bool killed = world.destroyed();
    float tRevive = -1;
    for (int i = 0; i < 20 * 50 && tRevive < 0; ++i) {
      world.update(0.02f);
      if (!world.destroyed() && !world.inCapsule()) tRevive = float(i + 1) * 0.02f;
    }
    // Player_Revive FUN_00532b90 -> Cargo_StartEquipment FUN_004169f0(1): two main tanks each, light launcher bay 0
    auto tankKind = [&](int sl) { const ShipSystems::Tank* t = fa.player.ship.tank(sl); return t ? t->kind : -1; };
    const CatalogItem* lt = nullptr;
    for (const auto& it : fa.catalog().items)
      if (it.keyword == "LIGHT_TORPEDO_LAUNCHER") lt = &it;
    const bool equipped = tankKind(0x10) == 0 && tankKind(0x11) == 0 && tankKind(0x12) == 1 && tankKind(0x13) == 1 && lt &&
                          !fa.player.cargo.empty() && fa.player.cargo[0] == lt->id;
    const bool revived = killed && tRevive >= World::kReviveSeconds - 1.0f && tRevive <= World::kReviveSeconds + 1.0f &&
                         inside(world.subPos()) && world.lifePercent() == 100 && equipped;
    combatModeOk = CK(placed) && CK(locked) && CK(border) && CK(revived) && CK(objects) && CK(wars) && CK(tcCockpit) &&
                   CK(ffaCockpit) && radioWorld;
    std::printf("combatMode: tools %d -> %d, border x %.0f, revived after %.2f s %s\n", toolsFull, toolsCombat, b.x,
                tRevive, combatModeOk ? "ok" : "FAIL");
  }
  // the user's installation (core/game_install.h) - config line, CRC-32, search order, missing files;
  // with the game data: the known release is recognised
  if (section({"install"})) {
    namespace fs = std::filesystem;
    const fs::path tmp = tmpDir() / ("opensarac_install_" + std::to_string(sysPid()));
    fs::create_directories(tmp / "empty");
    {
      std::ofstream f(tmp / "a.cfg");
      f << "; comment\n  gamedir =  \"/games/the sarac\"  ; trailing\nGameDir /second\n";
    }
    const auto fromCfg = install::gameDirFromConfig(tmp / "a.cfg");
    const bool cfgOk = fromCfg && fromCfg->generic_string() == "/games/the sarac" &&
                       !install::gameDirFromConfig(tmp / "missing.cfg");
    const bool crcOk = install::crc32("123456789", 9) == 0xCBF43926u &&
                       install::crc32("6789", 4, install::crc32("12345", 5)) == 0xCBF43926u;
    const install::Located cli = install::locate((tmp / "empty").string(), nullptr);
    const install::Check none = install::check(cli.dir);
    const bool missingOk = cli.source == "command line" && !none.ok && none.missing.size() == 2 &&
                           install::howTo(cli, none).find("OPENSARAC_DATA") != std::string::npos;
    bool realOk = true;
    if (!gNoData) {
      const install::Check real = install::check(vfs->gameDir());
      realOk = real.ok && !real.version.empty();
      std::printf("install: %s, notes %zu\n", real.version.c_str(), real.notes.size());
    }
    // user configuration: stored values, everything else untouched
    auto slurp = [](const fs::path& p) {
      std::ifstream f(p, std::ios::binary);
      return std::string(std::istreambuf_iterator<char>(f), {});
    };
    auto put = [](const fs::path& p, const std::string& s) { std::ofstream(p, std::ios::binary) << s; };
    const fs::path uc = tmp / "new dir" / "opensarac.cfg";
    bool storeOk = CK(install::setConfigValue(uc, "Server", "a.example:1")) && CK(slurp(uc) == "Server = a.example:1\n");
    put(uc, "; mine\r\nGameDir = C:\\x ; here\r\nserver=old;note\r\nServer = second\r\nLanguage = de");
    storeOk = storeOk && CK(install::setConfigValue(uc, "Server", "new")) && CK(install::setConfigValue(uc, "Name", "Nemo")) &&
              CK(slurp(uc) == "; mine\r\nGameDir = C:\\x ; here\r\nServer = new  ;note\r\nServer = second\r\n"
                              "Language = de\r\nName = Nemo\r\n");
    for (const char* n : {"a;b", "\"q\"", "x\"y;", "J\xC3\xBCrgen", "=", "a=b", "\""})
      storeOk = storeOk && CK(install::setConfigValue(uc, "Name", n)) && CK(install::valueFromConfig(uc, "name") == std::string(n));
    const std::string before = slurp(uc);
    for (const char* n : {"a\nServer = evil", "a\" ;b", "x \"y\" ;z"})
      storeOk = storeOk && CK(!install::setConfigValue(uc, "Name", n)) && CK(slurp(uc) == before);
    {  // A309: an empty value takes the key out (both Server lines), the rest stays; a missing file stays missing
      std::string want = before;
      for (const std::string l : {"Server = new  ;note\r\n", "Server = second\r\n"}) want.erase(want.find(l), l.size());
      storeOk = storeOk && CK(install::setConfigValue(uc, "Server", "")) && CK(slurp(uc) == want) &&
                CK(!install::valueFromConfig(uc, "Server")) && CK(install::setConfigValue(tmp / "none.cfg", "Server", "")) &&
                CK(!fs::exists(tmp / "none.cfg"));
      put(uc, before);
    }
    storeOk = storeOk && CK(!install::setConfigValue(tmp / "a.cfg" / "x.cfg", "Name", "Nemo"));  // below a file
    // command line first and stored, the file when nothing is given, --offline touches nothing
    const fs::path oc = tmp / "online.cfg";
    auto o = install::chooseOnline("", "", false, oc);
    bool onlineOk = CK(o.server.empty() && !fs::exists(oc));
    o = install::chooseOnline("one", "Nemo", false, oc);
    onlineOk = onlineOk && CK(o.server == "one" && o.name == "Nemo" && !o.serverFromConfig);
    o = install::chooseOnline("", "", false, oc);
    onlineOk = onlineOk && CK(o.server == "one" && o.name == "Nemo" && o.serverFromConfig);
    o = install::chooseOnline("two:5", "", false, oc);
    onlineOk = onlineOk && CK(o.server == "two:5" && o.name == "Nemo");
    o = install::chooseOnline("", "Ada", false, oc);
    onlineOk = onlineOk && CK(o.server == "two:5" && o.name == "Ada");
    const std::string stored = slurp(oc);
    o = install::chooseOnline("", "Bea", true, oc);
    onlineOk = onlineOk && CK(o.server.empty() && slurp(oc) == stored) && CK(stored == "Server = two:5\nName = Ada\n");
    // A311: the setup finds the game in the picked folder or below it and stores it
    bool setupOk = true;
    {
      const fs::path root = tmp / "picked";
      auto game = [&](const fs::path& d, const char* exe) {
        fs::create_directories(d);
        put(d / exe, "x");
        put(d / "Data.All", "x");
      };
      game(root / "Games" / "zz" / "Sarac", "sarac.exe");     // depth 3, found
      game(root / "Games" / "aa" / "x" / "deep", "SARAC.EXE");  // depth 4, too deep
      game(root / ".hidden", "SARAC.EXE");                      // skipped
      fs::create_directories(root / "Games" / "aa" / "only exe");
      put(root / "Games" / "aa" / "only exe" / "SARAC.EXE", "x");
      const auto f1 = install::findGameIn(root);
      setupOk = CK(f1 && *f1 == root / "Games" / "zz" / "Sarac") && CK(install::findGameIn(f1->parent_path()) == f1) &&
                CK(install::findGameIn(*f1, 0) == f1) && CK(!install::findGameIn(root, 2)) &&
                CK(!install::findGameIn(root / "Games" / "aa", 1)) &&  // "only exe" has no DATA.ALL, "deep" is 2 down
                CK(install::findGameIn(root / "Games" / "aa" / "x") == root / "Games" / "aa" / "x" / "deep") &&
                CK(!install::findGameIn(tmp / "nowhere")) && CK(!install::findGameIn(root / ".hidden" / "SARAC.EXE")) &&
                CK(!install::findGameIn(root, 3, 3));  // the folder limit
      const fs::path sc = tmp / "setup" / "opensarac.cfg";
      std::string err;
      const auto adopted = install::adoptGameDir(root, sc, &err);
      setupOk = setupOk && CK(adopted == fs::absolute(*f1).lexically_normal()) && CK(install::gameDirFromConfig(sc) == adopted) &&
                CK(!install::adoptGameDir(root / "Games" / "aa" / "only exe", sc, &err)) && CK(!err.empty()) &&
                CK(install::gameDirFromConfig(sc) == adopted);
      setupOk = setupOk && CK(install::setupLanguage("", {"de-DE", "en"}) == "de") &&
                CK(install::setupLanguage("english", {"de"}) == "en") && CK(install::setupLanguage("ja", {"de"}) == "en") &&
                CK(install::setupLanguage("Deutsch", {}) == "de") && CK(install::setupLanguage("klingon", {"fr", "en_US"}) == "en") &&
                CK(install::setupLanguage("", {"fr"}) == "en") && CK(install::setupLanguage("", {}) == "en");
    }
    installOk = CK(storeOk) && CK(onlineOk) && CK(cfgOk) && CK(crcOk) && CK(missingOk) && CK(realOk) && CK(setupOk);
    std::printf("install: config %d crc %d missing %d (%s) %s\n", int(cfgOk), int(crcOk), int(missingOk),
                none.missing.empty() ? "" : none.missing[0].c_str(), installOk ? "ok" : "FAIL");
    std::error_code ec;
    fs::remove_all(tmp, ec);
  }
}
