// Private chat of the radio (Cabina module FUN_0041e910..FUN_0041f010, dialogs CHAT_PRS / CHAT_PRV, React5.cpp;
// docs/gameplay/24_multiplayer.md "Privatchat"). SDL-free: the platform carries the 0x17 messages, the front end polls the dialog state.
#pragma once
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "game/radio.h"

namespace sarac {

// Where the receiver of a private chat message is (the state FUN_0041ebb0 reads besides the message)
struct ChatSituation {
  bool dialogOpen = false;  // a dialog is open (FUN_00430ef0 != 0; here the radio screen)
  bool jammed = false;      // the radio is jammed (DAT_00603b64)
  bool atSea = false;       // the radio is used at sea
  bool atOutpost = false;   // the radio is used at an outpost (+0x3CD: every invitation refused with kind 2)
};

class PrivateChat {
 public:
  // 0x17 (FUN_004ac2d0): station = receiver (the server puts the sender there), kind, room (u16 at +4); kind 3 carries
  // the inviter's name, written by the server. Kinds: 0 accepted / join, 1 not reachable, 2 refused / jammed, 3
  // invitation, 4 room full, 5 left, 6 trade room of a docked pair (room 0: asks the server for one), 7 trade room closed
  struct Out { int station = 0, kind = 0, room = 0; };
  // codes of the waiting dialog CHAT_PRS (FUN_004e45a0 event 0x26): 0..9 seconds left, then the red texts
  static constexpr int kUnreachable = 15, kNoAnswer = 25, kFull = 35;  // texts 20 / 21 / 22

  PrivateChat(Radio& radio, std::function<std::string(int)> text) : radio_(radio), text_(std::move(text)) {}

  // Chat_OpenPrivate FUN_004e4b00 (station ECX): nothing when jammed (DAT_00603b64) or the person is in a private chat
  // (+0x38); else 0x17 kind 3 with the own room (DAT_00603724 +0x10, 0 none), 10-s timer, waiting dialog
  bool open(int station, int64_t nowMs, bool jammed);
  // FUN_0041ebb0 (0x17 received from station); without an open dialog the cockpit shows the invitation / the "party
  // left" message
  void receive(int station, int kind, int room, const std::string& name, int64_t nowMs, const ChatSituation& here);
  // FUN_0041e910: accept (1) -> kind 0 to the inviter with his room unless it is ours, enter the room; both: the pending
  // invitation and the timer end
  void answer(bool accept);
  // FUN_0041eab0 (button 45 "Beende privaten Chat", kind 5 received): kind 5 with the room, leave the room locally
  void leave(int ownStation);
  // Player_ToggleDockingDevice FUN_004bef40 (device in, asm 0x4bf0bf): with a trade room kind 7 with it to the partner
  // (+0x294), then FUN_0041ebb0 case 7 locally
  void leaveTrade(int partner);
  // 0xB1 / 0xB2 (FUN_004a9230 / FUN_004a92a0): system line 593 "%s nimmt am privaten Chat teil" / 26 "%s hat den
  // privaten Chat verlassen" on the room channel (not while in a trade room DAT_00603728), person +0x38 = 1 / 0
  void member(int station, const std::string& name, bool joined, int64_t nowMs);
  void tick(int64_t nowMs);  // FUN_0041f010 (once per second while the timer runs)

  std::vector<Out> takeOut() { auto o = std::move(out_); out_.clear(); return o; }
  // dialogs: -1 no waiting dialog; 0..9 seconds / kUnreachable / kNoAnswer / kFull
  int waitCode() const { return wait_; }
  void closeWait() { wait_ = -1; }  // OK of CHAT_PRS (0x1D) or the dialog closed
  // CHAT_PRV (dialog 0x19): open while an invitation waits in a dialog; seconds shown in field 7 (FUN_004e4c10 0x27)
  bool inviteDialog() const { return inviteDialog_; }
  int inviteSeconds() const { return inviteSecs_; }
  const std::string& inviterName() const { return inviteName_; }
  // cockpit (no dialog): FUN_0043a880 kind 4 (question, 10 s, Y/N answer) or kind 1 (3 s); empty: none new
  struct Notice { std::string text; int ms = 0; bool question = false; };
  Notice takeNotice() { Notice n = std::move(notice_); notice_ = {}; return n; }
  bool cockpitQuestion() const { return cockpitQuestion_; }
  // "party left" over an open dialog (FUN_004797e0 -> CHAT_EPC.DLG, handler FUN_004e41c0): set by kind 5, taken by the
  // front end when it opens the dialog
  bool partyLeftDialog() const { return leftDialog_; }
  void partyLeftShown() { leftDialog_ = false; }
  bool pending() const { return inviter_ != 0; }

 private:
  Radio& radio_;
  std::function<std::string(int)> text_;
  std::vector<Out> out_;
  int inviter_ = 0, inviteRoom_ = 0;  // DAT_00603b50 / DAT_00603b54
  std::string inviteName_;            // DAT_00603b58
  int64_t deadline_ = 0;              // DAT_00603b5c (0: no timer)
  int wait_ = -1;
  bool inviteDialog_ = false, cockpitQuestion_ = false, leftDialog_ = false;
  int inviteSecs_ = 9;
  Notice notice_;
  void clearInvite();
};

}  // namespace sarac
