// FrontEnd (game/flow.h), radio screen, private rooms, reports and scores.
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


void FrontEnd::radioPrivatePoll() {
  subRestore();
  // CHAT_EPC: the timer 0x4e4190 (10000 ms, FUN_004997a0 in event 0xD) ends the dialog while it is on top (id 0x16)
  if (sub_ && sub_->kind == kSubPrivLeft && now_ - sub_->openedMs >= 10000) endSub();
  // the waiting / invitation dialogs stand over any open dialog: FUN_004796e0 / FUN_004797e0 -> FUN_00435070 pushes
  // them on the dialog stack (A237); the OK box is on the same stack (FUN_004357a0 -> FUN_00434de0 ->
  // FUN_00430f50), so they open over it too
  if (!privateDialogOpen() || !radioLink_.priv || !radioLink_.radio) return;
  PrivateChat& p = *radioLink_.priv;
  const uint16_t red = uint16_t((200 >> 3) << 11);
  // waiting dialog (FUN_004e45a0): open -> 1 = 19 "Ruf Deine Party zusammen", OK 3 hidden; 0x26 n < 10 -> 2 = n;
  // n > 10 -> 1 = 20 / 21 / 22 in (200,0,0), 2 = "", OK shown
  const int w = p.waitCode();
  if (w >= 0) {
    // Chat_OpenPrivate FUN_004e4b00: CHAT_PRS at sea, CHAT_PRC with DAT_005dbd44 (a city)
    if (!findSub(kSubPrivWait))
      pushSub(radioAtSea() ? "DLG\\CHAT\\CHAT_PRS.DLG" : "DLG\\CHAT\\CHAT_PRC.DLG", kSubPrivWait);
    if (SubDialog* s = findSub(kSubPrivWait)) {
      DialogView& v = s->view;
      if (w < 10) {
        v.textOverride[1] = catalog_.text(19);
        v.textColor.erase(1);
        v.textOverride[2] = std::to_string(w);
        v.hidden.insert(3);
      } else {
        v.textOverride[1] = catalog_.text(w < 20 ? 20 : w < 30 ? 21 : 22);
        v.textColor[1] = red;
        v.textOverride[2] = "";
        v.hidden.erase(3);
      }
    }
  } else {
    dropSub(kSubPrivWait);
  }
  // FUN_004796e0 / FUN_004797e0: with the radio screen on top (id 0x14 / DAT_005dbd40 & 2) Chat_Handler(ECX = 0, arg
  // 0x29) -> Ui_SetFocus(0) (asm 0x4796f0, 0x4e8b27): the input field loses the focus before the dialog opens
  auto radioUnfocus = [&] {
    if (!sub_ && state_ == State::RadioScreen && view_) view_->focusInput = -1;
  };
  // invitation (FUN_004796e0 -> CHAT_PRV, FUN_004e4c10): 0xD 4 = the inviter's name, 4..7 centred by spaces, the block
  // of 2..7 centred in the area of the open dialog (FUN_00479730); 0x11 dark box with a frame; 0x27 7 = seconds + 1
  if (p.inviteDialog()) {
    if (!findSub(kSubPrivInvite)) {
      radioUnfocus();
      chatAreaUpdate();
      pushSub("DLG\\CHAT\\CHAT_PRV.DLG", kSubPrivInvite);
      if (sub_ && sub_->kind == kSubPrivInvite) {
        sub_->view.textOverride[4] = p.inviterName();
        placeChatBlock(sub_->view, 4, 2, {2, 3, 4, 5, 6, 7}, {4, 5, 6, 7});
        sub_->frameX = sub_->frameY = 4;
        sub_->frameBottom = 2;
        sub_->openedMs = now_;
      }
    }
    if (SubDialog* s = findSub(kSubPrivInvite))
      s->view.textOverride[7] = centredBySpaces(s->view, 7, std::to_string(p.inviteSeconds() + 1));
  } else {
    dropSub(kSubPrivInvite);
  }
  // party left (FUN_004797e0 -> CHAT_EPC, FUN_004e41c0): 0xD 1 and 2 centred, block of 1..3 centred like CHAT_PRV,
  // 10-s timer 0x4e4190 ends it while it is on top; 0x11 frame from 2 (left, width), 1 (top), 3 (bottom)
  if (p.partyLeftDialog() && !findSub(kSubPrivLeft)) {
    p.partyLeftShown();
    radioUnfocus();
    chatAreaUpdate();
    pushSub("DLG\\CHAT\\CHAT_EPC.DLG", kSubPrivLeft);
    if (sub_ && sub_->kind == kSubPrivLeft) {
      placeChatBlock(sub_->view, 2, 3, {1, 2, 3}, {1, 2});
      sub_->frameX = 2;
      sub_->frameY = 1;
      sub_->frameBottom = 3;
      sub_->openedMs = now_;
    }
  }
  // entering a room: Chat_Handler 0x2E with DAT_00642f20 == 100 -> Chat_SetTab(0x1E)
  if (state_ != State::RadioScreen) return;
  const int room = radioLink_.radio->privateChannel();
  if (room != radioPrivSeen_) {
    radioPrivSeen_ = room;
    if (room) radioPageSet(30);
    else radioRefresh();
  }
}

void FrontEnd::openRadioScreen(const RadioLink& l) {
  radioLink_ = l;
  radioPage_ = 30;
  enter(State::RadioScreen);
}

// FUN_004e8ad0 0x2E / 0x15 (DAT_0062009c = 0x2E): the screen ends; at sea (DAT_005dbd44 == 0) back to the sea, in a
// city the department dialog SEL_DEP takes over again (A54)
void FrontEnd::radioLeave() {
  if (radioLink_.inCity) {
    radioLink_.inCity = false;
    enter(State::City);  // like leaveDepartment
    return;
  }
  enter(State::World);
}

// FUN_004e7b50: the old page's list / head / pressed picture go, the new page's come; animated title 1..3 per page
void FrontEnd::radioPageSet(int page) {
  if (!view_) return;
  radioPage_ = page;
  for (int q = 30; q <= 32; ++q) {
    const bool on = q == page;
    const int k = q - 30;
    for (int id : {q, 33 + k, 40 + k}) {
      if (on) view_->hidden.erase(id);
      else view_->hidden.insert(id);
    }
    if (on) view_->hidden.insert(37 + k);
    else view_->hidden.erase(37 + k);
    if (on) view_->hiddenFlicks.erase(k + 1);
    else view_->hiddenFlicks.insert(k + 1);
  }
  // search (EDIT 60 name, LIST_BOX 61 "Suche Agenten") belongs to the "Teilnehmer" page; FUN_004e7b50 shows and
  // enables both there (+0x14 / +0x18 1), hides and locks them elsewhere
  for (int id : {60, 61}) {
    if (page == 32) { view_->hidden.erase(id); view_->disabled.erase(id); }
    else { view_->hidden.insert(id); view_->disabled.insert(id); }
  }
  if (page != 32 && view_->focusInput == 60) view_->focusInput = 50;
  radioRefresh();
}

// FUN_004e8ad0 0x16 / 0x32 on page 0x20: button 61 (8,172,16) and enabled with a name in 60, else (150,150,150) locked
void FrontEnd::radioSearchEdited() {
  if (!view_) return;
  view_->textOverride[60] = radioSearch_;
  const auto rgb = [](int R, int G, int B) { return uint16_t(((R & 0xf8) << 8) | ((G & 0xfc) << 3) | (B >> 3)); };
  if (radioSearch_.empty()) { view_->textColor[61] = rgb(150, 150, 150); view_->disabled.insert(61); }
  else { view_->textColor[61] = rgb(8, 172, 16); view_->disabled.erase(61); }
}

// FUN_004e8ad0 0x1D 0x3D (and 0x25 on 0x3C): the name (FUN_00472b10) goes out as 0xB3 when online and not empty;
// 61 grey and locked until the field changes or the page is entered again; offline the answer "not found" (event 0x2A
// with 0) follows at once
void FrontEnd::radioSearchStart() {
  if (!view_) return;
  if (radioLink_.find && !radioSearch_.empty()) radioLink_.find(radioSearch_);
  view_->textColor[61] = uint16_t(((150 & 0xf8) << 8) | ((150 & 0xfc) << 3) | (150 >> 3));
  view_->disabled.insert(61);
  if (!radioLink_.find) radioSearchAnswer(0, false);
}

// FUN_004a9310 / FUN_004a9360 -> FUN_004e8ad0 case 0 event 0x2A (FUN_004a9360 first: -1 -> -2, busy -> -3)
void FrontEnd::radioSearchAnswer(int station, bool busy) {
  if (state_ != State::RadioScreen || !view_) return;
  if (busy) radioSearchState_ = -3;
  else if (station == 0 && radioSearchState_ == -1) radioSearchState_ = -2;
  const std::string name = radioSearch_;
  auto clearField = [&] {  // FUN_00561270(empty) on 60
    radioSearch_.clear();
    view_->textOverride[60] = "";
  };
  if (radioSearchState_ == 0) {
    if (station == 0) {  // Text 594 "Agent %s nicht gefunden" with the name ("%s", DAT_005d284c), DLG\G_OK
      std::string t = catalog_.text(594);
      if (const size_t p = t.find("%s"); p != std::string::npos) t.replace(p, 2, name);
      clearField();
      showOkBox(t);
    } else {  // "%s %s\n%s": name, 596 "nimmt gerade am Spiel teil.", 597 "Willst Du ihn ... einladen?"; OK / Cancel
      clearField();
      radioSearchState_ = station;
      showOkCancel(name + " " + catalog_.text(596) + "\n" + catalog_.text(597), [this](bool ok) {
        // 0x2E: DAT_00643320 >= 1 and OK (DAT_006200b0 == 1) -> FUN_004e4b00 (private chat with the station)
        if (ok && radioSearchState_ > 0) {
          radioInvite_ = radioSearchState_;
          if (radioLink_.invite) radioLink_.invite(radioInvite_);
        }
        radioSearchState_ = 0;
      });
    }
  } else if (radioSearchState_ == -2) {  // Text 21 "Keine Antwort"
    radioSearchState_ = 0;
    showOkBox(catalog_.text(21));
  } else if (radioSearchState_ == -3) {  // Text 20 "Deine Party ist nicht greifbar" (format without %s)
    radioSearchState_ = 0;
    clearField();
    showOkBox(catalog_.text(20));
  }
}

// FUN_004e7180 / FUN_004e6d10 / FUN_004e6820: memories, switch, head and list of the page
void FrontEnd::radioRefresh() {
  if (!view_ || state_ != State::RadioScreen || !radioLink_.radio) return;
  const Radio& r = *radioLink_.radio;
  auto rgb = [](int R, int G, int B) { return uint16_t(((R & 0xf8) << 8) | ((G & 0xfc) << 3) | (B >> 3)); };
  const std::string sep = " : ";  // DAT_005d21ec
  for (int k = 0; k < 4; ++k) {
    const int ch = r.slotChannel(k);
    if (k > 0 && 11 + k != radioMemEdit_) view_->textOverride[11 + k] = ch < 1000 ? std::to_string(ch) : std::string();
    std::string t;
    // A237: FUN_004e6d10 sets the colour (FUN_00560970) only for a message with a sender name; without one
    // (and without a message) the STATIC_TEXT keeps the colour it had (-1 = unchanged)
    int col = -1;
    if (radioJam() && ch != 3 && ch != 0) {
      t = catalog_.text(radioLink_.ownJammer ? 198 : 177);
      col = rgb(200, 0, 0);
    } else {
      const auto ms = r.messagesOf(ch);
      if (!ms.empty()) {  // the newest message, coloured by its sender (only with a name: person +0x10)
        const Radio::Message& m = *ms.back();
        t = (m.sender.empty() ? std::string() : m.sender + sep) + m.text;
        const Radio::Sender mk = r.kindOf(m);
        if (!m.sender.empty())
          col = mk == Radio::Sender::Friend ? rgb(0, 200, 200) : mk == Radio::Sender::Own ? rgb(200, 0, 0)
              : mk == Radio::Sender::System ? rgb(0, 200, 0) : rgb(200, 200, 200);
      }
      if (r.scrambled(ch, radioLink_.descrambler)) { t = catalog_.text(196); col = rgb(200, 0, 0); }
      if (ch >= 990 && ch <= 993 && ch - 990 + 1 == radioLink_.ownCity) { t = r.channelName(ch); col = rgb(0, 200, 0); }
    }
    view_->textOverride[1 + k] = t;
    if (col >= 0) view_->textColor[1 + k] = uint16_t(col);
    // FUN_004e6d10 end (FUN_00560a00): background (100,100,100) for the active memory (DAT_00603b4c) without a private
    // chat (DAT_00603724 == 0), otherwise (8,8,8) (A237)
    view_->textBg[1 + k] = k == r.currentSlot() && r.privateChannel() == 0 ? rgb(100, 100, 100) : rgb(8, 8, 8);
  }
  // FUN_004e7180: "Speichere Nachrichten" 43 with messages on the channel (FUN_004258b0) and not jammed (except 3 / 0),
  // otherwise the grey picture 53
  {
    const int cc = r.currentChannel();
    const bool canLog = !r.messagesOf(cc).empty() && (!radioJam() || cc == 3 || cc == 0);
    if (canLog) { view_->hidden.erase(43); view_->hidden.insert(53); }
    else { view_->hidden.insert(43); view_->hidden.erase(53); }
  }
  // FUN_004e7180 (asm 0x4e7765..0x4e77df): in a private chat (DAT_00603724) and not jammed (DAT_00603b64), in a city
  // (DAT_005dbd44) or on channel 3 / 0: 45 "Beende privaten Chat" and switch 80 state 4 (SWITCH05); otherwise the grey
  // 55 and state DAT_00603b4c (the active memory 0..3, SWITCH01..04 - the images in DLG order, FUN_0055cee0)
  {
    const int cc = r.currentChannel();
    const bool priv = r.privateChannel() != 0 && (!radioJam() || cc == 3 || cc == 0);
    if (priv) { view_->hidden.erase(45); view_->hidden.insert(55); }
    else { view_->hidden.insert(45); view_->hidden.erase(55); }
    view_->imageOverride[80] = "DLG\\CHAT\\SUB\\SWITCH0" + std::to_string((priv ? 4 : r.currentSlot()) + 1);
  }
  // Chat_UpdateInput FUN_004e8980: field 50 active only where sending is allowed (FUN_0041cc80 rules: not channel 0,
  // no news / foreign city channel, 783 only for pirates) and, when jammed, only on channel 3
  {
    const int cc = r.currentChannel();
    if (Radio::maySend(cc, r.ownCity()) && !(radioJam() && cc != 3)) {
      view_->disabled.erase(50);
      if (radioMemEdit_ < 0 && view_->focusInput != 60) view_->focusInput = 50;
    } else {
      view_->disabled.insert(50);
      if (radioMemEdit_ < 0 && view_->focusInput != 60) view_->focusInput = -1;
    }
    // "Buche Kanal" (asm 0x4e76e3): locked when jammed (except 3 / 0), from 1000 on or already booked; grey 54 then
    const Radio::Channel* rc = r.channel(cc);
    const bool locked = (radioJam() && cc != 3 && cc != 0) || cc >= 1000 || (rc && rc->listed);
    if (locked) { view_->hidden.insert(44); view_->hidden.erase(54); }
    else { view_->hidden.erase(44); view_->hidden.insert(54); }
  }
  const int ch = r.currentChannel();
  if (radioPage_ == 30) {  // FUN_004e6820: head "%i \"%s\"" / "\"%s\"", list "%s : %s" wrapped to width - 20
    view_->textOverride[33] = ch < 1000 ? std::to_string(ch) + " \"" + r.channelName(ch) + "\"" : "\"" + r.channelName(ch) + "\"";
    std::vector<std::string> rows;
    view_->lineColor[30].clear();
    const Widget* list = nullptr;
    for (const Widget& w : view_->dlg.widgets)
      if (w.id == 30 && w.tag == 'i') list = &w;
    const Font* f = ui_.fontId(list && list->fontHeight ? list->fontHeight : 13);
    const int width = (list ? list->w : 418) - 20;
    auto wrapped = [&](const std::string& t) {  // FUN_00503510
      return f ? wrapRows(*f, t, width) : std::vector<std::string>{t};
    };
    if (radioJam() && ch != 3 && ch != 0) {
      view_->lineColor[30][0] = rgb(0, 200, 0);
      rows.push_back(catalog_.text(radioLink_.ownJammer ? 198 : 177));
    } else if (r.scrambled(ch, radioLink_.descrambler)) {
      view_->lineColor[30][0] = rgb(0, 200, 0);
      rows.push_back(catalog_.text(196));
    } else {
      for (const Radio::Message* m : r.messagesOf(ch)) {
        const Radio::Sender mk = r.kindOf(*m);
        const uint16_t col = mk == Radio::Sender::Friend ? rgb(0, 200, 200) : mk == Radio::Sender::Own ? rgb(200, 0, 0)
                           : mk == Radio::Sender::System ? rgb(0, 200, 0) : rgb(200, 200, 200);
        for (const std::string& s : wrapped(m->sender.empty() ? m->text : m->sender + sep + m->text)) {
          view_->lineColor[30][int(rows.size())] = col;
          rows.push_back(s);
        }
      }
    }
    const int vis = list && !list->fields.empty() ? std::max(1, list->fields[0]) : 18;
    // FUN_004e6820: the reading position is kept unless the scroller stood at its end (then to the end, FUN_00566400)
    const auto old = view_->linesOverride.find(30);
    const auto oldTop = view_->lineScroll.find(30);
    const int oldRows = old != view_->linesOverride.end() ? int(old->second.size()) : 0;
    const int top = oldTop != view_->lineScroll.end() ? oldTop->second : 0;
    view_->linesOverride[30] = rows;
    view_->lineScroll[30] = listRefreshTop(top, oldRows, int(rows.size()), vis);
    // A229: FUN_00564400 clears the selection (+0x88 = 0); at the end FUN_00566400(rows) selects the last row
    // (+0x88 = rows, its +0x24 set: drawn with swapped colours, Fnt_SelectedRow)
    if (top == std::max(0, oldRows - vis) && !rows.empty()) view_->lineHighlight[30] = int(rows.size()) - 1;
    else view_->lineHighlight.erase(30);
  } else if (radioPage_ == 31) {  // FUN_004e6530: booked channels 1..999, "Status Nummer Name"
    std::vector<std::string> rows;
    radioChannelRows_.clear();
    for (const Radio::Channel& c : r.channels()) {
      if (!c.listed || c.freq == 0 || c.freq >= 1000) continue;
      std::string status;  // the memories 1..3 holding the channel (0x603718..0x603724), as digits
      for (int k = 1; k < 4; ++k)
        if (r.slotChannel(k) == c.freq) status += std::to_string(k);
      rows.push_back(status + "\t" + std::to_string(c.freq) + "\t\"" + c.name + "\"");  // "%i" / "\"%s\"" (0x5d2084/88)
      radioChannelRows_.push_back(c.freq);
    }
    view_->linesOverride[31] = rows;
  } else {  // FUN_004e6160: persons but "Du" (0) and the own name (0xFFFE), with a name
    std::vector<std::string> rows;
    radioPersonRows_.clear();
    view_->lineColor[32].clear();
    for (const Radio::Person& p : r.persons()) {
      if (p.id == 0 || p.id == 0xFFFE || p.name.empty()) continue;
      // city +0x32: 0 -> text 144 "nicht ausgerichtet", else the city name; rank +0x31 by FUN_004c5210 (0x1D chars);
      // "F" friend (+0x3C bit 0), "J" ("G" in German, DAT_00639754 == 2) blocked (bit 1), else " " (0x5d1f88..90)
      const std::string city = p.city == 0 ? catalog_.text(144) : cityNameBySel(p.city);
      std::string rank = p.rank >= 0 && size_t(p.rank) < ranks_.size() ? ranks_[size_t(p.rank)].name : std::string();
      if (rank.size() > 0x1D) rank.resize(0x1D);
      const std::string fr = (p.flags & 1) ? "F" : " ";
      const std::string bl = (p.flags & 2) ? (vfs_.edition() == Edition::German ? "G" : "J") : " ";
      // a person without a message in the memories' channels is grey (150,150,150) (FUN_00563e80 flag 1)
      if (!r.hasMessage(p.id)) view_->lineColor[32][int(rows.size())] = rgb(150, 150, 150);
      rows.push_back(p.name + "\t" + city + "\t" + rank + "\t" + fr + "\t" + bl);
      radioPersonRows_.push_back(p.id);
    }
    view_->linesOverride[32] = rows;
  }
}

std::string FrontEnd::radioSaveLog() {
  if (!radioLink_.radio) return {};
  const Radio& r = *radioLink_.radio;
  const int ch = r.currentChannel();
  if (radioJam() && ch != 3 && ch != 0) return {};
  // "%s %d \"%s\"  %s %c,%i,%i  %d-%02d-%02d  %d:%02d:%02d\n" (0x5ab0b8): text 33 "Kanal", number, name, text 34
  // "Standort", map square, month-day-year % 100, time; then "%s : %s\n" (0x5ab0f0) per message and "\n"
  const std::time_t now = std::time(nullptr);
  const std::tm lt = localTime(now);
  const std::string& sq = radioLink_.square;
  char head[512];
  const int citySel = currentCitySel();
  if (radioLink_.inCity && citySel >= 1 && citySel <= 6) {
    // A54: docked in a city (+0x3CC != 0) "%s %d \"%s\"  %s: %s  %d-%02d-%02d  %d:%02d:%02d\n" (0x5ab088):
    // text 107 "Stadt" (DAT_0060e99c) and the city's name (+0x120) instead of the map square
    std::snprintf(head, sizeof head, "%s %d \"%s\"  %s: %s  %d-%02d-%02d  %d:%02d:%02d\n", catalog_.text(33).c_str(), ch,
                  r.channelName(ch).c_str(), catalog_.text(107).c_str(), cityNameBySel(citySel).c_str(), lt.tm_mon + 1,
                  lt.tm_mday, lt.tm_year % 100, lt.tm_hour, lt.tm_min, lt.tm_sec);
  } else {
    std::snprintf(head, sizeof head, "%s %d \"%s\"  %s %c,%i,%i  %d-%02d-%02d  %d:%02d:%02d\n", catalog_.text(33).c_str(),
                  ch, r.channelName(ch).c_str(), catalog_.text(34).c_str(), sq.size() > 0 ? sq[0] : 'A',
                  sq.size() > 1 ? sq[1] - '0' : 1, sq.size() > 2 ? sq[2] - '0' : 1, lt.tm_mon + 1, lt.tm_mday,
                  lt.tm_year % 100, lt.tm_hour, lt.tm_min, lt.tm_sec);
  }
  std::string out = head;
  for (const Radio::Message* m : r.messagesOf(ch)) out += m->sender + " : " + m->text + "\n";
  out += "\n";
  if (!saveDir.empty()) {
    std::error_code ec;
    std::filesystem::create_directories(saveDir.parent_path(), ec);
    if (FILE* fp = std::fopen((saveDir.parent_path() / "chat.log").string().c_str(), "at")) {
      std::fwrite(out.data(), 1, out.size(), fp);
      std::fclose(fp);
    }
  }
  return out;
}

// FUN_004e8ad0 event 0x25 on the fields 11..19: Esc restores the number; a number > 0 or "0" sets the memory
// (Radio_SetSlot) and makes it the active one (DAT_00603b4c = id - 11, switch 80), anything else restores the number
void FrontEnd::radioMemCommit(bool cancel) {
  if (radioMemEdit_ < 0 || !radioLink_.radio) { radioMemEdit_ = -1; return; }
  Radio& r = *radioLink_.radio;
  const int slot = radioMemEdit_ - 11;
  const std::string s = radioMemText_;
  radioMemEdit_ = -1;
  if (!cancel && !s.empty() && (std::atoi(s.c_str()) > 0 || s == "0")) {
    r.setSlot(slot, std::atoi(s.c_str()));
    r.setCurrent(slot);
  }
  radioRefresh();
}

// FUN_004e8580 (page "Kanäle", DAT_005c9b10 = menu line): 0..2 "Definiere als Kanal n" -> Radio_SetSlot(n + 1),
// 3 "Streiche Kanal" -> unbooked, dropped unless memory 1..3 holds it; 4 "Abbrechen" / -1 nothing
void FrontEnd::radioMenuChoice(int line) {
  if (!radioLink_.radio) return;
  Radio& r = *radioLink_.radio;
  if (radioMenuPerson_ >= 0) {  // page "Teilnehmer" (FUN_004e8580 0x20): greyed lines do nothing
    const int id = radioMenuPerson_;
    radioMenuPerson_ = -1;
    if (line >= 0 && !radioMenuGrey_.count(line)) {
      if (line == 0) r.toggleFriend(id);
      else if (line == 1) r.toggleBlocked(id);
      else if (line == 4) r.removePerson(id);  // FUN_0041c6e0
      else if (line == 2) {  // FUN_004e4b00 (AOL: FUN_004e51f0) for a person online (not saved) and not busy
        const Radio::Person* p = r.person(id);
        if (p && !p->saved && !p->busy && radioLink_.invite) radioLink_.invite(id);
      }
    }
    radioRefresh();
    if (line == 3 && !radioMenuGrey_.count(3)) openReport(id);  // 0x4e86f9: DAT_00603738 = person +0xC, FUN_004e5fa0
    return;
  }
  if (radioMenuFreq_ < 0) return;
  if (line >= 0 && line < 3) r.setSlot(line + 1, radioMenuFreq_);
  else if (line == 3) r.strike(radioMenuFreq_);
  radioMenuFreq_ = -1;
  radioRefresh();
}

// FUN_004e5fa0: CHAT_R_S.DLG at sea (DAT_005dbd44 == 0), CHAT_R_C.DLG in a city; FUN_004e5980 event 0xD: widget 10 =
// the channel header, list box 1 = the reported player's messages (FUN_004e5530), DAT_00642ee8 = -1.
// The dialog follows RadioLink::inCity (OpenSARAC opens the radio screen only at sea, so CHAT_R_S in play).
// FUN_004e5530 (asm 0x4e564e..0x4e56ba): every message is wrapped by FUN_00503510 (text + 1, list font +0x84, width
// +0x14 - 20) over as many rows as needed, all with the same item data (0x80000000 + entry index)
void FrontEnd::openReport(int station) {
  if (!radioLink_.radio) return;
  report_.open(*radioLink_.radio, station, playerName, catalog_.text(33));
  reportRow_ = -1;
  openSub(radioLink_.inCity ? "DLG\\CHAT\\CHAT_R_C.DLG" : "DLG\\CHAT\\CHAT_R_S.DLG", kSubReport);
  if (!sub_) return;
  DialogView& v = sub_->view;
  v.textOverride[10] = report_.header();
  const Widget* list = nullptr;
  for (const Widget& w : v.dlg.widgets)
    if (w.id == 1 && w.tag == 'i') list = &w;
  const Font* f = ui_.fontId(list && list->fontHeight ? list->fontHeight : 13);
  const int width = (list ? list->w : 418) - 20;
  std::vector<std::string> rows;
  reportLines_.clear();
  for (size_t r = 0; r < report_.rows().size(); ++r) {
    std::vector<std::string> parts = f ? wrapRows(*f, report_.rowText(int(r)), width) : std::vector<std::string>{report_.rowText(int(r))};
    for (std::string& p : parts) {
      rows.push_back(std::move(p));
      reportLines_.push_back(int(r));
    }
  }
  v.linesOverride[1] = rows;
  v.textOverride[53] = "";
  v.focusInput = 53;
}

// FUN_004e5980 0x26: a click on the list row clicked before flips it (FUN_004e56d0), another row is remembered; 0x28
// (double click) flips at once. FUN_004e56d0 flips every row of that message (the run of rows with the same item data
// around DAT_00642ee8). Colours of FUN_005648f0: marked (200,0,0), unmarked (0,200,0)
void FrontEnd::reportRowClick(int line) {
  if (!sub_ || sub_->kind != kSubReport || line < 0 || size_t(line) >= reportLines_.size()) return;
  sub_->view.lineHighlight[1] = line;
  if (line != reportRow_) {
    reportRow_ = line;
    return;
  }
  const int row = reportLines_[size_t(line)];
  report_.toggle(row);
  const auto rgb = [](int r, int g, int b) { return uint16_t(((r & 0xf8) << 8) | ((g & 0xfc) << 3) | (b >> 3)); };
  for (size_t i = 0; i < reportLines_.size(); ++i)
    if (reportLines_[i] == row) sub_->view.lineColor[1][int(i)] = report_.marked(row) ? rgb(200, 0, 0) : rgb(0, 200, 0);
}

// FUN_004e5980 0x1D OK (DAT_0062009c = 2): online FUN_004e5810 (widget 10 + EDIT 53 + list 1) -> 0x93 / 0x94; in any
// case DAT_005c9b10 = 0x78 -> on closing FUN_004e8580 opens CHAT_RSS.DLG "Meldung wurde übertragen" (FUN_004e54a0)
void FrontEnd::reportOk() {
  const std::string subject = sub_ ? sub_->input : std::string();
  sub_.reset();
  if (radioLink_.report)
    if (auto o = report_.build(subject)) radioLink_.report(*o);
  // FUN_004e54a0: CHAT_RSS at sea, CHAT_RSC with DAT_005dbd44
  openSub(radioLink_.inCity ? "DLG\\CHAT\\CHAT_RSC.DLG" : "DLG\\CHAT\\CHAT_RSS.DLG", kSubReportDone);
}

void FrontEnd::openScores(bool online, const std::array<int, 3>& own, const std::array<std::array<int, 3>, 4>& teams) {
  // FUN_00479e40: the own entry (name +0x3A0, rank of +0x3C4, +0x3D0 downed, +0x3D2 kills, +0x3D4 crashes)
  scoreList_.clear();
  scoreList_.push_back({playerName, rankFor(ranks_, player.points), own[0], own[1], own[2], player.points});
  scoreTeams_ = teams;
  // **approximation** A227: the original waits at sea for the count (FUN_00479f70) and opens the dialog with "Lade..."
  // until every 0x11 entry is in; OpenSARAC opens it at once and shows "Lade..." until the one answer (ScoreList)
  scoresPending_ = online;
  scoresRequest_ = online;
  enter(State::Scores);
}

void FrontEnd::scoresReceived(const std::vector<ScoreEntry>& others) {
  for (const ScoreEntry& e : others) scoreList_.insert(scoreList_.begin(), e);  // FUN_004c4c10 -> List_Prepend
  scoresPending_ = false;
  if (state_ == State::Scores) refreshScores();  // FUN_004c9d50 event 0x36
}

void FrontEnd::refreshScores() {
  if (!view_) return;
  // FUN_004c9d50 case 0xD / event 0x36: while entries are missing labels 100 "Lade..." and 101 (count) show, 1..10 not
  if (scoresPending_) {
    for (int id = 1; id <= 10; ++id) view_->hidden.insert(id);
    view_->hidden.erase(100);
    view_->hidden.erase(101);
    return;
  }
  view_->hidden.insert(100);
  view_->hidden.insert(101);
  for (int id = 1; id <= 10; ++id) view_->hidden.erase(id);
  std::vector<std::string> rows;
  // FUN_004ca1d0: name, rank name (FUN_004c5210), +0x12 kills, +0x10 downed, +0x14 crashes in the default colours
  for (const ScoreEntry& e : scoreList_) {
    const std::string rank = e.rank >= 0 && size_t(e.rank) < ranks_.size() ? ranks_[size_t(e.rank)].name : "";
    rows.push_back(e.name + "\t" + rank + "\t" + std::to_string(e.kills) + "\t" + std::to_string(e.downed) + "\t" +
                   std::to_string(e.crashes));
  }
  view_->lineColor[1].clear();
  if (mode == GameMode::TeamCombat) {  // FUN_004ca2a0: the four cities (+0x120, +0x174, +0x170, +0x178) in (0,200,0)
    for (int t = 0; t < 4; ++t) {
      view_->lineColor[1][int(rows.size())] = uint16_t(((200 & 0xfc) << 3));
      rows.push_back(cityNameBySel(t + 1) + "\t\t" + std::to_string(scoreTeams_[size_t(t)][0]) + "\t" +
                     std::to_string(scoreTeams_[size_t(t)][1]) + "\t" + std::to_string(scoreTeams_[size_t(t)][2]));
    }
  }
  view_->linesOverride[1] = rows;
}

std::vector<std::string> FrontEnd::debugScoreLines() const {
  if (!view_ || view_->hidden.count(1)) return {};
  auto it = view_->linesOverride.find(1);
  return it == view_->linesOverride.end() ? std::vector<std::string>{} : it->second;
}
}  // namespace sarac
