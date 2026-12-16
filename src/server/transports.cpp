#include "server/transports.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace sarac::server {

bool TransportRules::load(const std::string& dir, std::string* err) {
  const std::filesystem::path p = std::filesystem::path(dir) / "transport.cfg";
  std::ifstream in(p);
  if (!in) {
    if (err) *err = "transport rules missing: " + p.string();
    return false;
  }
  TransportRules r;
  std::string line;
  while (std::getline(in, line)) {
    if (const size_t c = line.find(';'); c != std::string::npos) line.resize(c);
    std::istringstream ss(line);
    std::string key;
    int v = 0;
    if (!(ss >> key >> v)) continue;
    if (key == "AutoAmount") r.autoAmount = v;
    else if (key == "NoticeSeconds") r.noticeSeconds = v;
    else if (key == "MaxHit") r.maxHit = v;
    else if (key == "MaxMineDamage") r.maxMineDamage = v;
    else if (key == "Reach") r.reach = v;
    else if (key == "Speed") r.speed = v;
    else if (key == "FixedMs") r.fixedMs = v;
    else if (key == "WayPercent") {
      r.wayMinPercent = v;
      ss >> r.wayMaxPercent;
    } else if (key == "ArrivalSlackSeconds") r.arrivalSlackSeconds = v;
    else if (key == "WreckItem") r.wreckItem = v;
  }
  if (r.autoAmount <= 0 || r.noticeSeconds < 0 || r.maxHit <= 0 || r.maxMineDamage <= 0 || r.reach <= 0 ||
      r.speed <= 0 || r.fixedMs < 0 || r.wayMinPercent <= 0 || r.wayMaxPercent < r.wayMinPercent ||
      r.arrivalSlackSeconds < 0 || r.wreckItem <= 0) {
    if (err) *err = "transport rules incomplete: " + p.string();
    return false;
  }
  *this = r;
  return true;
}

ShipTransport& TransportBoard::add(ShipTransport t) {
  // the 16-bit ident counts on and skips 0 and idents still in flight
  for (int n = 0; n < 0x10000 && (next_ == 0 || find(next_)); ++n) ++next_;
  t.id = next_++;
  list_.push_back(std::move(t));
  ++changes_;
  return list_.back();
}

ShipTransport* TransportBoard::find(uint16_t id) {
  for (ShipTransport& t : list_)
    if (t.id == id) return &t;
  return nullptr;
}

void TransportBoard::remove(uint16_t id) {
  const auto it = std::find_if(list_.begin(), list_.end(), [&](const ShipTransport& t) { return t.id == id; });
  if (it == list_.end()) return;
  list_.erase(it);
  ++changes_;
}

void TransportBoard::restore(std::vector<ShipTransport> v) {
  list_ = std::move(v);
  next_ = 1;
  for (const ShipTransport& t : list_) next_ = std::max<uint16_t>(next_, uint16_t(t.id + 1));
}

namespace {
std::string goodsText(const std::vector<std::pair<int, int>>& g) {
  std::string s;
  for (const auto& [id, units] : g) s += (s.empty() ? "" : " ") + std::to_string(id) + ":" + std::to_string(units);
  return s;
}
std::vector<std::pair<int, int>> goodsOf(const std::string& s) {
  std::vector<std::pair<int, int>> g;
  std::istringstream ss(s);
  std::string w;
  while (ss >> w) {
    int id = 0, units = 0;
    char colon = 0;
    std::istringstream ws(w);
    if (ws >> id >> colon >> units && colon == ':' && id > 0 && id < 0x10000 && units > 0 && units < 0x10000)
      g.push_back({id, units});
  }
  return g;
}
}  // namespace

void loadTransports(db::Connection& c, TransportBoard& b) {
  std::vector<ShipTransport> v;
  auto st = c.prepare("SELECT Ident, RefineryIndex, City, Flags, OwnerIndex, OwnerName, StartTime, WayTime, Damage, "
                      "Notice, Goods FROM Transports ORDER BY Ident");
  while (st->step()) {
    ShipTransport t;
    t.id = static_cast<uint16_t>(st->integer(0));
    t.refinery = static_cast<int>(st->integer(1));
    t.city = static_cast<int>(st->integer(2));
    const int64_t f = st->integer(3);
    t.automatic = (f & 1) != 0;
    t.cityOwned = (f & 2) != 0;
    t.wayReported = (f & 4) != 0;
    t.owner = static_cast<uint32_t>(st->integer(4));
    t.name = st->text(5);
    t.start = st->integer(6);
    t.wayMs = static_cast<int32_t>(std::max<int64_t>(st->integer(7), 0));
    t.damage = static_cast<int>(std::max<int64_t>(st->integer(8), 0));
    t.notice = st->integer(9);
    t.goods = goodsOf(st->text(10));
    if (t.id != 0 && t.city >= 1 && t.city <= 4) v.push_back(std::move(t));
  }
  b.restore(std::move(v));
}

void saveTransports(db::Connection& c, const TransportBoard& b) {
  db::Transaction tr(c);
  c.exec("DELETE FROM Transports");
  auto ins = c.prepare("INSERT INTO Transports (Ident, RefineryIndex, City, Flags, OwnerIndex, OwnerName, StartTime, "
                       "WayTime, Damage, Notice, Goods) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)");
  for (const ShipTransport& t : b.all()) {
    const int64_t flags = (t.automatic ? 1 : 0) | (t.cityOwned ? 2 : 0) | (t.wayReported ? 4 : 0);
    const std::vector<db::Value> v = {int64_t{t.id},    int64_t{t.refinery}, int64_t{t.city},  flags,
                                      int64_t{t.owner}, t.name,              int64_t{t.start}, int64_t{t.wayMs},
                                      int64_t{t.damage}, int64_t{t.notice},  goodsText(t.goods)};
    for (size_t i = 0; i < v.size(); ++i) ins->bind(int(i) + 1, v[i]);
    ins->step();
    ins->reset();
  }
  tr.commit();
}

}  // namespace sarac::server
