// Transport ships of the refineries on the server (original TRANSPORT / ONE_TRANSPORT and
// the original server): the ships in flight with their cargo, stored in
// the database (table Transports, schema v10) so a restarted server lets them arrive and pays the owner.
// Rules: config/server/transport.cfg (own keys plus the original's numbers, A260). docs/server.md
#pragma once
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "server/db/database.h"

namespace sarac::server {

struct TransportRules {
  int autoAmount = 0;           // the original server: an automatic transport needs more than 0x53C9 units in stock
  int noticeSeconds = 0;        // 0x9F (attacked) at most every 110 s per ship
  int maxHit = 0;               // own: damage points of one hit report (0x6B carries a byte)
  int maxMineDamage = 0;        // the original server: GetDamage <= 0x2D
  int reach = 0;                // own: cm between a reporting SARAC and the route refinery -> city
  int speed = 0;                // own estimate of the way time: cm/s over the distance (the ship: 1805)
  int fixedMs = 0;              // ... plus the phases at the refinery and the city gate
  int wayMinPercent = 0, wayMaxPercent = 0;  // own: the reported way time (0x6F) within these % of the estimate
  int arrivalSlackSeconds = 0;  // own: an arrival report (0x7A) this much before the way time is still accepted
  int wreckItem = 0;            // the container a destroyed ship drops (client FUN_00510090: packed goods 152)
  bool load(const std::string& dir, std::string* err = nullptr);
};

// ONE_TRANSPORT (0x254 bytes): +8 ident, start, way time, city / flags, refinery, damage,
// goods, owner station, owner index, owner name, last 0x9F, mines
struct ShipTransport {
  uint16_t id = 0;
  int refinery = 0, city = 0;    // city: SEL_CITY 1..4 (the target)
  bool automatic = false;        // 0x6A flag 0x20
  bool cityOwned = false;        // flag 0x80: no owner to pay
  uint32_t owner = 0;            // PlayerRecord::index, 0 = a city's refinery
  std::string name;              // the owner's name
  int64_t start = 0;             // wall clock seconds (the original: server ms)
  int32_t wayMs = 0;             //: estimate of the server until the ordering client reports the route
  bool wayReported = false;      // own: 0x6F accepted once
  int damage = 0;                //
  int64_t notice = 0;            // (wall seconds)
  std::vector<std::pair<int, int>> goods;  // catalogue id, units
  uint16_t asker = 0;            // own, not stored: the station that got the 0x6E
  bool operator==(const ShipTransport& other) const {
    return id == other.id && refinery == other.refinery && city == other.city && automatic == other.automatic &&
           cityOwned == other.cityOwned && owner == other.owner && name == other.name && start == other.start &&
           wayMs == other.wayMs && wayReported == other.wayReported && damage == other.damage &&
           notice == other.notice && goods == other.goods;
  }
};

class TransportBoard {
 public:
  // TRANSPORT0C: the next ident (16 bit, 0 skipped; the original starts at 1 after -1)
  ShipTransport& add(ShipTransport transport);
  ShipTransport* find(uint16_t id);
  void remove(uint16_t id);
  const std::vector<ShipTransport>& all() const { return list_; }
  void restore(std::vector<ShipTransport> transports);
  void changed() { ++changes_; }
  uint64_t changes() const { return changes_; }

 private:
  std::vector<ShipTransport> list_;
  uint16_t next_ = 1;
  uint64_t changes_ = 0;
};

void loadTransports(db::Connection& conn, TransportBoard& board);
void saveTransports(db::Connection& conn, const TransportBoard& board);  // replaces the table (one transaction)

}  // namespace sarac::server
