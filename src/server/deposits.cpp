#include "server/deposits.h"

#include <algorithm>
#include <cstdlib>

namespace sarac::server {

const Deposits::Entry& Deposits::add(const std::string& owner, const inv::Item& item, const std::array<int32_t, 3>& pos,
                                     int64_t nowS, int kept, std::vector<uint32_t>* dropped) {
  Entry e;
  e.id = next_++;
  e.owner = owner;
  e.item = item;
  e.pos = pos;
  e.atS = nowS;
  v_.push_back(e);
  ++changes_;
  int n = 0;
  for (const Entry& x : v_) n += x.owner == owner;
  for (auto it = v_.begin(); n > kept && it != v_.end();) {  // oldest first (v_ keeps the order of the losses)
    if (it->owner == owner) {
      if (dropped) dropped->push_back(it->id);
      it = v_.erase(it);
      --n;
    } else {
      ++it;
    }
  }
  return v_.back();
}

std::vector<uint32_t> Deposits::expire(int64_t nowS, int64_t lifeS) {
  std::vector<uint32_t> ids;
  std::erase_if(v_, [&](const Entry& e) {
    if (nowS - e.atS <= lifeS) return false;
    ids.push_back(e.id);
    return true;
  });
  if (!ids.empty()) ++changes_;
  return ids;
}

Deposits::Entry* Deposits::find(uint32_t id) {
  auto it = std::find_if(v_.begin(), v_.end(), [&](const Entry& e) { return e.id == id; });
  return it == v_.end() ? nullptr : &*it;
}

bool Deposits::remove(uint32_t id) {
  const size_t n = v_.size();
  std::erase_if(v_, [&](const Entry& e) { return e.id == id; });
  if (v_.size() == n) return false;
  ++changes_;
  return true;
}

void Deposits::put(const Entry& e) {
  v_.push_back(e);
  next_ = std::max(next_, e.id + 1);
}

void Deposits::addPool(const Pool& p) {
  if (p.count <= 0) return;
  pools_.push_back(p);
  ++changes_;
}

bool Deposits::takeFromPool(int kind, int item, const int32_t pos[3], int64_t reach) {
  Pool* best = nullptr;
  int64_t bd = reach + 1;
  for (Pool& p : pools_) {
    if (p.kind != kind || p.item != item || p.count <= 0) continue;
    int64_t d = 0;
    for (int k = 0; k < 3; ++k) d += std::llabs(int64_t{p.pos[size_t(k)]} - pos[k]);
    if (d < bd) {
      bd = d;
      best = &p;
    }
  }
  if (!best) return false;
  --best->count;
  std::erase_if(pools_, [](const Pool& p) { return p.count <= 0; });
  ++changes_;
  return true;
}

void Deposits::expirePools(int64_t nowS, int64_t lifeS) {
  if (std::erase_if(pools_, [&](const Pool& p) { return nowS - p.atS > lifeS; })) ++changes_;
}

void loadDeposits(db::Connection& c, Deposits& d) {
  auto st = c.prepare("SELECT Id, Owner, Item, X, Y, Z, LostAt FROM Deposits ORDER BY LostAt, Id");
  while (st->step()) {
    Deposits::Entry e;
    e.id = static_cast<uint32_t>(st->integer(0));
    e.owner = st->text(1);
    inv::Items it;
    if (!inv::fromText(st->text(2), it) || it.size() != 1) continue;
    e.item = it[0];
    for (int k = 0; k < 3; ++k) e.pos[size_t(k)] = static_cast<int32_t>(st->integer(3 + k));
    e.atS = st->integer(6);
    d.put(e);
  }
  // A271: the pools (schema v17)
  auto sp = c.prepare("SELECT Kind, Item, Count, X, Y, Z, CreatedAt FROM SalvagePools ORDER BY CreatedAt");
  while (sp->step()) {
    Deposits::Pool p;
    p.kind = static_cast<int>(sp->integer(0));
    p.item = static_cast<int>(sp->integer(1));
    p.count = static_cast<int>(sp->integer(2));
    for (int k = 0; k < 3; ++k) p.pos[size_t(k)] = static_cast<int32_t>(sp->integer(3 + k));
    p.atS = sp->integer(6);
    if (p.count > 0) d.putPool(p);
  }
}

void saveDeposits(db::Connection& c, const Deposits& d) {
  db::Transaction tr(c);
  c.exec("DELETE FROM Deposits");
  auto ins = c.prepare("INSERT INTO Deposits (Id, Owner, Item, X, Y, Z, LostAt) VALUES (?, ?, ?, ?, ?, ?, ?)");
  for (const Deposits::Entry& e : d.all()) {
    ins->bind(1, int64_t{e.id});
    ins->bind(2, e.owner);
    ins->bind(3, inv::toText({e.item}));
    for (int k = 0; k < 3; ++k) ins->bind(4 + k, int64_t{e.pos[size_t(k)]});
    ins->bind(7, e.atS);
    ins->step();
    ins->reset();
  }
  c.exec("DELETE FROM SalvagePools");
  auto ip = c.prepare("INSERT INTO SalvagePools (Kind, Item, Count, X, Y, Z, CreatedAt) VALUES (?, ?, ?, ?, ?, ?, ?)");
  for (const Deposits::Pool& p : d.pools()) {
    ip->bind(1, int64_t{p.kind});
    ip->bind(2, int64_t{p.item});
    ip->bind(3, int64_t{p.count});
    for (int k = 0; k < 3; ++k) ip->bind(4 + k, int64_t{p.pos[size_t(k)]});
    ip->bind(7, p.atS);
    ip->step();
    ip->reset();
  }
  tr.commit();
}

}  // namespace sarac::server
