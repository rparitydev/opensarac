// Objects players lost into the sea, for every player (A267; original: a falling carcass piece / dropped
// object lands, becomes a cell object and goes as 0x18 with +1 to the server, FUN_00543460 -> Terrain_CellChange ->
// FUN_004ac320, so the others get it with the next 0x19). The server never sees the drop itself: it keeps what left a
// player's cargo without a server action (Server::noteLost) at the last reported place; anyone near catches it once.
// Table Deposits (schema v16), rules config/server/salvage.cfg (LostKept per owner, LostSeconds).
#pragma once
#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "game/inventory.h"
#include "server/db/database.h"

namespace sarac::server {

class Deposits {
 public:
  struct Entry {
    uint32_t id = 0;
    std::string owner;  // player name (LostKept counts per owner)
    inv::Item item;
    std::array<int32_t, 3> pos{};
    int64_t atS = 0;    // Unix time of the loss
  };
  // a new deposit; the owner's oldest beyond `kept` are dropped (their ids land in `dropped`)
  const Entry& add(const std::string& owner, const inv::Item& item, const std::array<int32_t, 3>& pos, int64_t nowS,
                   int kept, std::vector<uint32_t>* dropped = nullptr);
  // entries older than lifeS are removed; returns their ids
  std::vector<uint32_t> expire(int64_t nowS, int64_t lifeS);
  Entry* find(uint32_t id);
  bool remove(uint32_t id);
  std::vector<Entry>& all() { return v_; }
  const std::vector<Entry>& all() const { return v_; }
  uint64_t changes() const { return changes_; }
  void touch() { ++changes_; }
  void put(const Entry& entry);  // loading

  // A271: objects every client creates itself at an event the server knows - the containers of a
  // destroyed transport ship (kind 0, FUN_00510aa0) and the meat of a killed animal (kind 1, FUN_00543750): `count`
  // catchable ones of `item` near `pos` until LostSeconds. No Deposit message (the clients have them already).
  struct Pool {
    int kind = 0, item = 0, count = 0;
    std::array<int32_t, 3> pos{};
    int64_t atS = 0;
    bool operator==(const Pool&) const = default;
  };
  void addPool(const Pool& pool);
  // the nearest pool of `item` within `reach` (|dx|+|dy|+|dz|) gives one object; false = none
  bool takeFromPool(int kind, int item, const int32_t pos[3], int64_t reach);
  void expirePools(int64_t nowS, int64_t lifeS);
  const std::vector<Pool>& pools() const { return pools_; }
  void putPool(const Pool& pool) { pools_.push_back(pool); }  // loading

 private:
  std::vector<Entry> v_;
  std::vector<Pool> pools_;
  uint32_t next_ = 1;
  uint64_t changes_ = 0;
};

void loadDeposits(db::Connection& conn, Deposits& deposits);
void saveDeposits(db::Connection& conn, const Deposits& deposits);

}  // namespace sarac::server
