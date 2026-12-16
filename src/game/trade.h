// Trade between two docked SARACs (React6 FUN_004ed820, dialog transf24.dlg of the ship class +0x360, messages
// 0x2F..0x34; docs/gameplay/24_multiplayer.md). SDL-free: the platform carries the messages, the dialog drives the own side.
//
// Original wire (relayed by the server to the station in the message, unchecked):
//   0x2F FUN_004aca40 offer an item (6 bytes, vtable +0x140)     -> FUN_004ecee0: shown as the partner's item
//   0x30 FUN_004aca80 offer credits (u32)                          -> FUN_004ed7b0: shown as the partner's credits
//   0x31 FUN_004acab0 offer withdrawn                              -> FUN_004ece70: nothing shown
//   0x32 FUN_004acad0 give the item (6 bytes + clock)              -> FUN_004ed4b0: placed (0x34 1) or no room (0x34 2)
//   0x33 FUN_004acb10 give the credits (u32 + clock)               -> FUN_004ed6c0: credits += n, 0x34 4
//   0x34 FUN_004acb50 answer (u8: 1 item taken, 2 no room, 4 credits taken, 8 too late) -> FUN_004ecf50
// OpenSARAC carries them as net::Trade kinds 0..5 (own format, A243).
#pragma once
#include <cstdint>
#include <functional>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "game/inventory.h"

namespace sarac {

struct Catalog;
struct Player;

class Trade {
 public:
  enum Kind { OfferItem = 0, OfferCredits = 1, Withdraw = 2, GiveItem = 3, GiveCredits = 4, Answer = 5 };
  enum Reply { Taken = 1, NoRoom = 2, CreditsTaken = 4, TooLate = 8 };
  struct Msg { int kind = 0, answer = 0, amount = 0; inv::Item item; };

  explicit Trade(const Catalog& cat) : cat_(cat) {}

  // Event 0xD (dialog opened): the partner +0x294; everything cleared. close: event 0x15.
  void open(int partner);
  void close();
  bool isOpen() const { return partner_ != 0; }
  int partner() const { return partner_; }

  // Own side (event 0x1B / 0x1D of FUN_004ed820; nothing while waiting DAT_0064339c)
  // A cargo item clicked: held for the offer (FUN_0040e9d0) -> 0x2F with it; the credits offer ends
  bool offerItem(const Player& p, int bay);
  // Credits typed in the money dialog (FUN_004efc50 GMONEY): above the own credits -> text 235; 0x30
  int offerCredits(const Player& p, int amount);  // 0 = offered, else the text id of the refusal
  void withdraw();                                 // 0x31 (deselected / item put back)
  // Mark button (DAT_005d32ec, vtable +0x13C(1)): the held item goes into the list sent by "Senden"; the credits
  // offer is marked (DAT_0064334c)
  void mark();
  bool marked(int bay) const { return marked_.count(bay) != 0; }
  bool creditsMarked() const { return creditsMarked_; }
  // 242 "Transfer" (DAT_005d32e4, online): the held item (0x32) or the held credits (0x33) - offered already -
  // waiting (DAT_0064339c) with the clock (DAT_00643390)
  bool transfer(const Player& p, int64_t nowMs);
  // 243 "Kompl. Transfer" (DAT_005d32e8, online): the held item, else the first marked one, else the marked credits:
  // offer + give (0x2F + 0x32 / 0x30 + 0x33), then the next one after each answer (DAT_00643380)
  bool sendAll(const Player& p, int64_t nowMs);

  // Partner's messages (0x2F..0x34)
  void receive(Player& p, const Msg& m, int64_t nowMs);
  // FUN_004ed820 prologue: waiting longer than 12000 ms (0x2EE1) -> text 290 "Fehler: Vorgang hat Zeit überschreiten"
  void tick(int64_t nowMs);

  std::vector<Msg> takeOut() { auto o = std::move(out_); out_.clear(); return o; }
  int takeMessage() { const int t = message_; message_ = 0; return t; }  // text id for DLG_G_OK, 0 none
  bool waiting() const { return waiting_; }
  int heldBay() const { return held_; }
  int credits() const { return credits_; }  // own credits offered (DAT_00643384)
  const std::optional<inv::Item>& partnerItem() const { return partnerItem_; }  // DAT_0064335c
  int partnerCredits() const { return partnerCredits_; }                        // DAT_006433e4

  // money.dat (FUN_004c3430): kind 3 "Senden" / 4 "Empfangen"; a = partner name, b = item name or text 96 "Geld"
  std::function<void(const std::string& b, int kind, int unit, int qty, int sum)> onMoney;
  // FUN_004ec220 / FUN_004eb7f0: the dialog is redrawn
  bool takeChanged() { const bool c = changed_; changed_ = false; return c; }

 private:
  const Catalog& cat_;
  int partner_ = 0;
  int held_ = -1;                     // DAT_006036f8 +4 (anchor bay of the held item)
  std::set<int> marked_;              // items with vtable +0x138 (marked for sending)
  int credits_ = 0;                   // DAT_00643384
  bool creditsHeld_ = false;          // DAT_00643354 (credits offer shown)
  bool creditsMarked_ = false;        // DAT_0064334c
  bool waiting_ = false;              // DAT_0064339c
  bool sending_ = false;              // DAT_00643380 (a send run over the marked items)
  int64_t sentMs_ = 0;                // DAT_00643390
  std::optional<inv::Item> giving_;   // the item given and not yet answered
  std::optional<inv::Item> partnerItem_;
  int partnerCredits_ = 0;
  std::vector<Msg> out_;
  int message_ = 0;
  bool changed_ = false;
  bool sendNext(const Player& p, int64_t nowMs);
  void logItem(const inv::Item& it, int kind);
};

}  // namespace sarac
