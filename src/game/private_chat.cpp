#include "game/private_chat.h"

#include <cstdio>

namespace sarac {

namespace {
std::string fmt1(const std::string& f, const std::string& a) {
  std::string s = f;
  if (const size_t p = s.find("%s"); p != std::string::npos) s.replace(p, 2, a);
  return s;
}
}  // namespace

bool PrivateChat::open(int station, int64_t nowMs, bool jammed) {
  // asm 0x4e4b02: a station with bit 15 is a lobby station (kind 0x83); not in the full game
  radio_.findOrAddPerson(station);  // FUN_0041c620
  if (jammed) return false;
  if (const Radio::Person* p = radio_.person(station); p && p->busy) return false;
  deadline_ = nowMs + 10000;  // FUN_0041efd0: now + 10 000, FUN_004997a0(1000) ticks every second
  out_.push_back({station, 3, radio_.privateChannel()});
  wait_ = 9;  // CHAT_PRS opened: text 1 = 19 "Ruf Deine Party zusammen", OK hidden; first tick shows the seconds
  return true;
}

void PrivateChat::clearInvite() {
  deadline_ = 0;
  inviter_ = inviteRoom_ = 0;
  inviteName_.clear();
  inviteDialog_ = cockpitQuestion_ = false;
}

void PrivateChat::receive(int station, int kind, int room, const std::string& name, int64_t nowMs, bool dialogOpen,
                          bool jammed, bool atSea, bool atOutpost) {
  // asm 0x41ebb9: an invitation while another one is shown (dialog 0x19) is ignored; while waiting (0x18) the running
  // timer keeps it out as well
  if (kind == 3 && (inviteDialog_ || (wait_ >= 0 && deadline_ != 0))) return;
  if (kind == 3 && wait_ >= 0) wait_ = -1;  // a finished waiting dialog closes (+0x6C = 0)
  deadline_ = 0;  // FUN_00499830: timer off
  switch (kind) {
    case 0:  // accepted: waiting dialog closes, enter the room (FUN_0041e910 with 1)
      wait_ = -1;
      inviter_ = 0;
      inviteRoom_ = room;
      answer(true);
      break;
    case 1:
      if (wait_ >= 0) wait_ = kUnreachable;
      break;
    case 2:
      if (wait_ >= 0) wait_ = kNoAnswer;
      break;
    case 4:
      if (wait_ >= 0) wait_ = kFull;
      break;
    case 3: {  // invitation (asm 0x41ed29)
      if (radio_.privateChannel() != 0 || atOutpost || (jammed && atSea)) {
        out_.push_back({station, 2, 0});
        return;
      }
      if (const Radio::Person* p = radio_.person(station); p && (p->flags & 2)) {
        out_.push_back({station, 2, 0});  // blocked inviter (DL still 2 at 0x41ede4)
        return;
      }
      inviter_ = station;
      inviteRoom_ = room;
      inviteName_ = name.substr(0, 31);
      deadline_ = nowMs + 10000;  // FUN_0041efd0
      if (dialogOpen) {  // FUN_004796e0: CHAT_PRV, handler FUN_004e4c10
        inviteDialog_ = true;
        inviteSecs_ = 9;
      } else {  // FUN_0043a880(4, 10000, name, 25 "lädt Dich zu einem privaten Chat ein", "%s / %s" 30 / 31, 0x41e910)
        cockpitQuestion_ = true;
        notice_ = {inviteName_ + "\n" + text_(25) + "\n" + text_(30) + " / " + text_(31), 10000, true};
      }
      break;
    }
    case 5:  // the party left: leave as well (FUN_0041eab0 sends 5 too), then FUN_004797e0 / cockpit 23 + 24 (3 s)
      leave(station);
      if (!dialogOpen) notice_ = {text_(23) + "\n" + text_(24), 3000, false};
      else leftDialog_ = true;  // FUN_004797e0: CHAT_EPC.DLG with handler FUN_004e41c0 over the open dialog
      break;
    case 6:  // asm 0x41ef03: room 0 (Player_DockRequested FUN_004c0130 locally) -> 0x17 kind 6 room 0 to the partner;
             // else the trade room (FUN_0041c160, 0x16 memory 5); the trade dialog 0x36 is refreshed (FUN_004ed820)
      if (room == 0) out_.push_back({station, 6, 0});
      else radio_.enterTrade(room);
      break;
    case 7:  // asm 0x41ef79: memory 5 = 0 (0x16), channel +0xC = 0, FUN_0041c2f0
      radio_.leaveTrade();
      break;
    default:
      break;
  }
}

void PrivateChat::answer(bool accept) {
  if (accept) {
    // asm 0x41e922: kind 0 with the inviter's room (0: the server opens one), unless we are in that room already
    const int own = radio_.privateChannel();
    if (inviter_ != 0 && (own == 0 || own != inviteRoom_)) out_.push_back({inviter_, 0, inviteRoom_});
    if (inviteRoom_ != 0) radio_.enterPrivate(inviteRoom_);  // FUN_0041e9a0
  }
  clearInvite();
}

void PrivateChat::leave(int ownStation) {
  const int room = radio_.privateChannel();
  if (room == 0) return;
  // FUN_0041eab0: 0x17 kind 5 with the room (ECX = DAT_006427d8), slot 4 = 0 (0x16), every +0x38 = 0, channel dropped
  out_.push_back({ownStation, 5, room});
  radio_.leavePrivate();
}

void PrivateChat::leaveTrade(int partner) {
  const int room = radio_.tradeChannel();
  if (room == 0) return;
  out_.push_back({partner, 7, room});
  radio_.leaveTrade();
}

void PrivateChat::member(int station, const std::string& name, bool joined, int64_t nowMs) {
  const int room = radio_.privateChannel();
  // FUN_004a9230 / FUN_004a92a0: only with a private chat (DAT_00603724) and without a trade room (DAT_00603728)
  if (room == 0 || radio_.tradeChannel() != 0) return;
  // FUN_004a9230 / FUN_004a92a0: Chat_AddMessage(0xFFFE, room) with the formatted text. Person 0xFFFE takes its name
  // from DAT_00603b84 (Radio_Init asm 0x41badb), which nothing writes (.bss): the line shows without "Name: " prefix
  // (FUN_0041da70 / FUN_004e6d10 add it only for a non-empty name), as here
  radio_.addMessage(room, Radio::Sender::System, "", fmt1(text_(joined ? 593 : 26), name), nowMs);
  radio_.findOrAddPerson(station);
  radio_.setPersonBusy(station, joined);
}

void PrivateChat::tick(int64_t nowMs) {
  if (deadline_ == 0) return;
  if (nowMs < deadline_) {  // seconds left: waiting dialog 0x26 n, invitation dialog 0x27 n (field 7 = n + 1)
    const int n = int((deadline_ - nowMs) / 1000);
    if (wait_ >= 0 && wait_ < 10) wait_ = n;
    if (inviteDialog_) inviteSecs_ = n;
    return;
  }
  // expired: waiting dialog "Keine Antwort", invitation closed (code 0x19 >= 10)
  if (wait_ >= 0) wait_ = kNoAnswer;
  clearInvite();
}

}  // namespace sarac
