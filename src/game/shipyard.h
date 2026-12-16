// Shipyard ("Werft") on the original dialog DLG\BUYSELL\SARAC.DLG. Original handler React0.cpp FUN_004ca3f0
// (opened by FUN_0047a370 with mode DAT_005c9b6c = 0), docs/gameplay/10_cities.md:
//   lists 500 (hull, 5 rows) / 501 (variant, 3 rows): class index = (row500 - 1) * 3 + row501 (1-based, DAT_00642ed8),
//   arrows 239/240 (list 500 up/down) and 241/242 (list 501), 224 buy, 228 exit, 453 credits,
//   info 600..606 + 608 (FUN_004cb190), 510 price "Kaufpreis: %ld credits" (text 287),
//   831/832 "Du mußt einen höheren Rang haben ..." (shown and buy hidden when the rank is too low, FUN_004cb8d0).
// Price = Cost (0 for the own class) + repair price of all damaged devices (FUN_004167d0). Buying: own class -> 394,
// too few credits -> 235, cargo does not fit -> "349 350", else credits -= price, new class, all devices repaired
// with the new HitPointsFactor (FUN_00416580), text 393.
// Start choice of the combat games (DLG\BUYSELL\CSARAC.DLG, Combat_ChooseSarac FUN_0047a4d0 -> Combat_SaracDialog
// FUN_004cbad0, DAT_005c9b6c = 2): same lists and info 600..606, ShowClass/UpdateButtons with EDX = 1 -> no price,
// no rank lock, no exit; 224 takes the class for free (Player_ChangeClass FUN_004b5b10, Cargo_ConvertSpace
// FUN_00418020, Cargo_ApplyHitPointsFactor FUN_00416580, FUN_004adc20 net sync) and closes the dialog
// -> State_EnterWorldLoading FUN_00472180.
#pragma once
#include <functional>
#include <string>
#include <vector>

#include "core/catalog.h"
#include "game/shop.h"
#include "game/sub.h"
#include "game/ui.h"

namespace sarac {
class Vfs;

// CITY\RANKS.GX$ (FUN_004c4d00): 13 ranks "<name> <points> ..." (table DAT_00642a70, 0x30 bytes per rank).
struct Rank {
  std::string name;  // underscores -> spaces (FUN_004c4d00, confirmed; a trailing '_' stays a space)
  long points = 0;   // minimum points (Player +0x3C4)
};
std::vector<Rank> loadRanks(const Vfs& vfs);
int rankFor(const std::vector<Rank>& ranks, long points);  // FUN_004c5230

class ShipYard {
 public:
  ShipYard(const Vfs& vfs, const Catalog& cat, Player& player, const std::vector<ShipClass>& classes,
           const std::vector<Rank>& ranks)
      : vfs_(vfs), cat_(cat), player_(player), classes_(classes), ranks_(ranks) {}
  void attach(DialogView& v, const std::string& cityName, bool foreign);
  void attachStart(DialogView& v);       // CSARAC.DLG (combat games)
  bool chosen() const { return chosen_; }  // start choice taken (224) -> the dialog closes
  bool click(Ui& ui, DialogView& v, int x, int y, int widget);
  int selected() const { return sel_; }  // 0-based class index
  int price() const;                     // FUN_004cb190 result (DAT_00642ee4)
  void select(DialogView& v, int cls);
  void redraw(DialogView& v) { refresh(v); }  // event 0x22 (new city prices online)
  std::string message;                   // last OK-dialog text (shown in widget 600 - **own choice**)
  // money record (0x4caadf: city, text 348 "Neues SARAC", kind 0, unit 1, amount 0, price when > 0)
  std::function<void(const std::string&, const std::string&, int, int, int, int)> onMoney;
  // a purchase without the dialog, shared by the button and the server's check (A258): rank of the class
  // (the button is hidden below it, FUN_004cb8d0), credits, room for the goods; true = changed
  void setPlace(bool foreign) { foreign_ = foreign; start_ = false; }
  bool buyClass(int cls);
  std::vector<int> bought;  // classes bought in the dialog (online: to the server)

 private:
  void refresh(DialogView& v);
  bool buy();
  bool change(bool free);
  const Vfs& vfs_;
  const Catalog& cat_;
  Player& player_;
  const std::vector<ShipClass>& classes_;
  const std::vector<Rank>& ranks_;
  bool foreign_ = false;
  bool start_ = false;   // DAT_005c9b6c = 2 with FUN_004cbad0
  bool chosen_ = false;
  int sel_ = 0;
  std::string city_;
};

}  // namespace sarac
