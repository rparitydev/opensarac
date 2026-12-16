// Refineries on the server: owner and control units of every refinery, changed only with the client's
// own rules (game/refineries placeRefineryBox / damageBox) and stored in the database (table Refineries /
// RefineryPlaces, schema v5). Rules and limits from config/server/refinery.cfg (A251). docs/server.md
#pragma once
#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "game/refineries.h"

namespace sarac::server {

struct RefineryRules {
  std::array<int, 5> maxBoxDamage{};  // MaxBoxDamages: hit points of the units of level 1..5
  int maxTowerDamage = 0, maxTransportDamage = 0;
  // own keys (anti-manipulation, A251)
  int boxReach = 0;             // cm, |dx| + |dz| between the launching SARAC and the place
  int boxFlightSeconds = 0;     // a unit must arrive within this time after its launch
  int boxStoppedSpeed = 0;      // cm/s of the last report at most at a launch (Player == 0, text 140)
  int maxHitDamage = 0;         // original check of 0x53: damage <= 130
  int hitAfterShotSeconds = 0;  // a hit needs an own launch at most this long ago
  int hitReach = 0;             // cm, |dx| + |dz| between the shooter and the place
  int hitsPerShot = 0;          // unit hits per launch (an explosion hits several places)
  int alarmSeconds = 0;         // 0x8E at most every this many seconds per refinery (original 110 s)
  int mailboxLines = 0;         // REFINERY: lines kept in the mailbox ring (original 0x32)
  int mailboxSeconds = 0;       // own: at most one line per player and this time
  int maxVisitors = 0;          // REFINERY: customers docked at once (original 4)
  int visitReach = 0;           // own: cm, |dx| + |dz| between a visitor and the nearest place
  // torpedo towers fire (A261): shots per tower ('$' in the original server), the original
  // server's 3 s between two shots of a tower, own: one torpedo of a tower in flight (seconds), the client's range
  // (DAT_005d9940, cm from the refinery's centre), an attacker of the refinery stays a target this long, a kill
  // report (0x8D) needs a shot at the victim this long before, a target reports at most this long ago (at sea)
  int towerShots = 0, towerFireSeconds = 0, towerShotSeconds = 0, towerReach = 0, aggressorSeconds = 0;
  int towerKillSeconds = 0, towerReportSeconds = 0;
  bool load(const std::string& dir, std::string* err = nullptr);
};

// REFINERY: who owns it (player index, name, his home city; a city: bit 7)
struct RefineryOwner {
  uint32_t player = 0;  // PlayerRecord::index, 0 = none
  std::string name;
  int city = 0;          // the owner's home city / the owning city (SEL_CITY id)
  bool cityOwned = false;
  int64_t account = 0;   // refinery account (the original server: 0)
  bool autoTransport = false;  // the original server
  std::array<int, 4> regulators{};  // price regulators in % (the original server)
  bool autoProduction = false;      // the original server
  std::string refName = {};         // the name given by the owner, empty = file name
  std::array<int, 6> upgradePrices{};  // the original server
  bool operator==(const RefineryOwner&) const = default;
};

// REFINERY (0x128 bytes each): time, sender name (0x21), text
struct RefineryNote {
  int64_t time = 0;
  std::string name, text;
  bool operator==(const RefineryNote&) const = default;
};

class RefineryBoard {
public:
  // the refineries of the game data (REFINERY.TX$, the same layout as the clients'), all free
  void init(const RefineryData& d);
  int count() const { return int(refs_.size()); }
  const Refinery& refinery(int r) const { return refs_[size_t(r)]; }
  const RefineryOwner& owner(int r) const { return owners_[size_t(r)]; }
  // seen by `player`: 0 free, 1 his, 2 another player's, 3 a city's (Refinery::state on his client)
  int stateFor(int r, uint32_t player) const;
  // the checks of FUN_00511590 / the original server for `player` (stopped assumed): 0 or the client's text code
  int check(int r, int place, int level, uint32_t player) const;
  // FUN_0051a110 / the original server: the unit is set with its damage; level 1 makes `who` the owner (claimed)
  int setBox(int r, int place, int level, int damage, const RefineryOwner& who, int64_t nowS, bool* claimed = nullptr);
  // the original server: 0 nothing (no unit / tower), 1 damaged, 2 destroyed; a
  // destroyed level-1 unit frees the refinery, its former owner in *lost
  int addDamage(int r, int place, int points, int maxPoints, RefineryOwner* lost = nullptr);
  // torpedo towers: FUN_00559990 / the original server checks for `player` (0 or the text
  // code of placeTorpedoTower), as in the original server (owner's tower, damage points), the tower
  // hit (through addDamage) and the repairs
  int checkTower(int r, int place, uint32_t player) const;
  bool setTower(int r, int place, int damagePoints, uint32_t player, int upgrades = 0);
  // the original server: one shot of the tower (shots left - 1); the last shot removes the tower (its
  // record is cleared). false = no tower or no shot left; *last = the tower is gone now
  bool fireTower(int r, int place, bool* last = nullptr);
  // the original server (owner checked by the caller)
  void setRefName(int r, const std::string& name);
  void setUpgradePrices(int r, const std::array<int, 6>& prices);
  // the name shown for refinery r (the owner's or REFINERY.TX$); nameUsed: another refinery has it (strcasecmp)
  std::string nameOf(int r) const;
  bool nameUsed(int r, const std::string& name) const;
  // the original server sets the upgrade prices to prices.cfg UpgradePrices (a new owner starts with them)
  void setDefaultUpgradePrices(const std::array<int, 6>& p) { defaultPrices_ = p; }
  void setTowerShots(int n) { towerShots_ = n; }
  bool repair(int r, int place);  // damage 0 (a unit or tower must be there)
  int ownedBy(uint32_t player) const;  // refineries of a player (Player)
  // the original server: the owner's refinery goes to his home city (the client's
  // sellToCity: units of level 5 removed); the former owner in *was
  void saleToCity(int r, RefineryOwner* was = nullptr);
  void setAutoTransport(int r, bool on);
  // the original server: a line into the ring of `keep` lines; mailbox(r) oldest first
  void addNote(int r, const RefineryNote& n, int keep);
  const std::vector<RefineryNote>& mailbox(int r) const { return notes_[size_t(r)]; }
  void restoreNotes(int r, std::vector<RefineryNote> v) { notes_[size_t(r)] = std::move(v); }
  // raw goods (the original server): the RefineryEconomy of the clients
  // (goods only; production follows with the factory)
  RefineryEconomy& stock(int r) { ++changes_; return eco_[size_t(r)]; }
  const RefineryEconomy& stockOf(int r) const { return eco_[size_t(r)]; }
  void setRegulators(int r, const std::array<int, 4>& v);
  void setAutoProduction(int r, bool on) { if (r >= 0 && r < count()) { owners_[size_t(r)].autoProduction = on; ++changes_; } }
  // the original server: the account changes by `change` unless it would become negative
  bool changeAccount(int r, int64_t change);
  // the original server: refineries with an owner ( != 0: a player - with or without a
  // home city - or a city)
  int activeCount() const;
  // CITY: refineries owned by players of home city `city` (the original counts on SetHost / loss, A252)
  int cityCount(int city) const;
  uint64_t changes() const { return changes_; }
  // persistence (refinery_store)
  void restore(int r, const RefineryOwner& o, const std::vector<RefineryPlace>& places);

private:
  void syncState(int r);  // Refinery::state from the owner (0 free, 1 a player's, 3 a city's)
  std::vector<Refinery> refs_;
  std::vector<RefineryOwner> owners_;
  std::vector<std::vector<RefineryNote>> notes_;
  std::vector<RefineryEconomy> eco_;
  std::array<int, 6> defaultPrices_{};
  int towerShots_ = 36;
  uint64_t changes_ = 0;
};

}  // namespace sarac::server
