#include "server/deposits.h"

#include <algorithm>
#include <cstdlib>

namespace sarac::server {

const Deposits::Entry& Deposits::add(const std::string& owner, const inv::Item& item, const std::array<int32_t, 3>& pos,
                                     int64_t nowS, int kept, std::vector<uint32_t>* dropped) {
  Entry entry;
  entry.id = next_++;
  entry.owner = owner;
  entry.item = item;
  entry.pos = pos;
  entry.atS = nowS;
  v_.push_back(entry);
  ++changes_;
  int count = 0;
  for (const Entry& x : v_) count += x.owner == owner;
  for (auto it = v_.begin(); count > kept && it != v_.end();) {  // oldest first (v_ keeps the order of the losses)
    if (it->owner == owner) {
      if (dropped) dropped->push_back(it->id);
      it = v_.erase(it);
      --count;
    } else {
      ++it;
    }
  }
  return v_.back();
}

std::vector<uint32_t> Deposits::expire(int64_t nowS, int64_t lifeS) {
  std::vector<uint32_t> ids;
  std::erase_if(v_, [&](const Entry& entry) {
    if (nowS - entry.atS <= lifeS) return false;
    ids.push_back(entry.id);
    return true;
  });
  if (!ids.empty()) ++changes_;
  return ids;
}

Deposits::Entry* Deposits::find(uint32_t id) {
  auto it = std::find_if(v_.begin(), v_.end(), [&](const Entry& entry) { return entry.id == id; });
  return it == v_.end() ? nullptr : &*it;
}

bool Deposits::remove(uint32_t id) {
  const size_t before = v_.size();
  std::erase_if(v_, [&](const Entry& entry) { return entry.id == id; });
  if (v_.size() == before) return false;
  ++changes_;
  return true;
}

void Deposits::put(const Entry& entry) {
  v_.push_back(entry);
  next_ = std::max(next_, entry.id + 1);
}

void Deposits::addPool(const Pool& pool) {
  if (pool.count <= 0) return;
  pools_.push_back(pool);
  ++changes_;
}

bool Deposits::takeFromPool(int kind, int item, const int32_t pos[3], int64_t reach) {
  Pool* best = nullptr;
  int64_t bd = reach + 1;
  for (Pool& pool : pools_) {
    if (pool.kind != kind || pool.item != item || pool.count <= 0) continue;
    int64_t distance = 0;
    for (int k = 0; k < 3; ++k) distance += std::llabs(int64_t{pool.pos[size_t(k)]} - pos[k]);
    if (distance < bd) {
      bd = distance;
      best = &pool;
    }
  }
  if (!best) return false;
  --best->count;
  std::erase_if(pools_, [](const Pool& pool) { return pool.count <= 0; });
  ++changes_;
  return true;
}

void Deposits::expirePools(int64_t nowS, int64_t lifeS) {
  if (std::erase_if(pools_, [&](const Pool& pool) { return nowS - pool.atS > lifeS; })) ++changes_;
}

void loadDeposits(db::Connection& conn, Deposits& deposits) {
  auto st = conn.prepare("SELECT Id, Owner, Item, X, Y, Z, LostAt FROM Deposits ORDER BY LostAt, Id");
  while (st->step()) {
    Deposits::Entry entry;
    entry.id = static_cast<uint32_t>(st->integer(0));
    entry.owner = st->text(1);
    inv::Items it;
    if (!inv::fromText(st->text(2), it) || it.size() != 1) continue;
    entry.item = it[0];
    for (int k = 0; k < 3; ++k) entry.pos[size_t(k)] = static_cast<int32_t>(st->integer(3 + k));
    entry.atS = st->integer(6);
    deposits.put(entry);
  }
  // A271: the pools (schema v17)
  auto sp = conn.prepare("SELECT Kind, Item, Count, X, Y, Z, CreatedAt FROM SalvagePools ORDER BY CreatedAt");
  while (sp->step()) {
    Deposits::Pool pool;
    pool.kind = static_cast<int>(sp->integer(0));
    pool.item = static_cast<int>(sp->integer(1));
    pool.count = static_cast<int>(sp->integer(2));
    for (int k = 0; k < 3; ++k) pool.pos[size_t(k)] = static_cast<int32_t>(sp->integer(3 + k));
    pool.atS = sp->integer(6);
    if (pool.count > 0) deposits.putPool(pool);
  }
}

void saveDeposits(db::Connection& conn, const Deposits& deposits) {
  db::Transaction tr(conn);
  conn.exec("DELETE FROM Deposits");
  auto ins = conn.prepare("INSERT INTO Deposits (Id, Owner, Item, X, Y, Z, LostAt) VALUES (?, ?, ?, ?, ?, ?, ?)");
  for (const Deposits::Entry& entry : deposits.all()) {
    ins->bind(1, int64_t{entry.id});
    ins->bind(2, entry.owner);
    ins->bind(3, inv::toText({entry.item}));
    for (int k = 0; k < 3; ++k) ins->bind(4 + k, int64_t{entry.pos[size_t(k)]});
    ins->bind(7, entry.atS);
    ins->step();
    ins->reset();
  }
  conn.exec("DELETE FROM SalvagePools");
  auto ip =
      conn.prepare("INSERT INTO SalvagePools (Kind, Item, Count, X, Y, Z, CreatedAt) VALUES (?, ?, ?, ?, ?, ?, ?)");
  for (const Deposits::Pool& pool : deposits.pools()) {
    ip->bind(1, int64_t{pool.kind});
    ip->bind(2, int64_t{pool.item});
    ip->bind(3, int64_t{pool.count});
    for (int k = 0; k < 3; ++k) ip->bind(4 + k, int64_t{pool.pos[size_t(k)]});
    ip->bind(7, pool.atS);
    ip->step();
    ip->reset();
  }
  tr.commit();
}

}  // namespace sarac::server
