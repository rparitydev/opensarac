#include "server/transports.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace sarac::server {

bool TransportRules::load(const std::string& dir, std::string* err) {
  const std::filesystem::path path = std::filesystem::path(dir) / "transport.cfg";
  std::ifstream in(path);
  if (!in) {
    if (err) *err = "transport rules missing: " + path.string();
    return false;
  }
  TransportRules rules;
  std::string line;
  while (std::getline(in, line)) {
    if (const size_t comment = line.find(';'); comment != std::string::npos) line.resize(comment);
    std::istringstream ss(line);
    std::string key;
    int value = 0;
    if (!(ss >> key >> value)) continue;
    if (key == "AutoAmount") rules.autoAmount = value;
    else if (key == "NoticeSeconds") rules.noticeSeconds = value;
    else if (key == "MaxHit") rules.maxHit = value;
    else if (key == "MaxMineDamage") rules.maxMineDamage = value;
    else if (key == "Reach") rules.reach = value;
    else if (key == "Speed") rules.speed = value;
    else if (key == "FixedMs") rules.fixedMs = value;
    else if (key == "WayPercent") {
      rules.wayMinPercent = value;
      ss >> rules.wayMaxPercent;
    } else if (key == "ArrivalSlackSeconds") rules.arrivalSlackSeconds = value;
    else if (key == "WreckItem") rules.wreckItem = value;
  }
  if (rules.autoAmount <= 0 || rules.noticeSeconds < 0 || rules.maxHit <= 0 || rules.maxMineDamage <= 0 ||
      rules.reach <= 0 || rules.speed <= 0 || rules.fixedMs < 0 || rules.wayMinPercent <= 0 ||
      rules.wayMaxPercent < rules.wayMinPercent || rules.arrivalSlackSeconds < 0 || rules.wreckItem <= 0) {
    if (err) *err = "transport rules incomplete: " + path.string();
    return false;
  }
  *this = rules;
  return true;
}

ShipTransport& TransportBoard::add(ShipTransport transport) {
  // the 16-bit ident counts on and skips 0 and idents still in flight
  for (int n = 0; n < 0x10000 && (next_ == 0 || find(next_)); ++n) ++next_;
  transport.id = next_++;
  list_.push_back(std::move(transport));
  ++changes_;
  return list_.back();
}

ShipTransport* TransportBoard::find(uint16_t id) {
  for (ShipTransport& transport : list_)
    if (transport.id == id) return &transport;
  return nullptr;
}

void TransportBoard::remove(uint16_t id) {
  const auto it =
      std::find_if(list_.begin(), list_.end(), [&](const ShipTransport& transport) { return transport.id == id; });
  if (it == list_.end()) return;
  list_.erase(it);
  ++changes_;
}

void TransportBoard::restore(std::vector<ShipTransport> transports) {
  list_ = std::move(transports);
  next_ = 1;
  for (const ShipTransport& transport : list_) next_ = std::max<uint16_t>(next_, uint16_t(transport.id + 1));
}

namespace {
std::string goodsText(const std::vector<std::pair<int, int>>& goods) {
  std::string text;
  for (const auto& [id, units] : goods)
    text += (text.empty() ? "" : " ") + std::to_string(id) + ":" + std::to_string(units);
  return text;
}
std::vector<std::pair<int, int>> goodsOf(const std::string& text) {
  std::vector<std::pair<int, int>> goods;
  std::istringstream ss(text);
  std::string word;
  while (ss >> word) {
    int id = 0, units = 0;
    char colon = 0;
    std::istringstream ws(word);
    if (ws >> id >> colon >> units && colon == ':' && id > 0 && id < 0x10000 && units > 0 && units < 0x10000)
      goods.push_back({id, units});
  }
  return goods;
}
}  // namespace

void loadTransports(db::Connection& conn, TransportBoard& board) {
  std::vector<ShipTransport> transports;
  auto st = conn.prepare(
      "SELECT Ident, RefineryIndex, City, Flags, OwnerIndex, OwnerName, StartTime, WayTime, Damage, "
      "Notice, Goods FROM Transports ORDER BY Ident");
  while (st->step()) {
    ShipTransport transport;
    transport.id = static_cast<uint16_t>(st->integer(0));
    transport.refinery = static_cast<int>(st->integer(1));
    transport.city = static_cast<int>(st->integer(2));
    const int64_t flagBits = st->integer(3);
    transport.automatic = (flagBits & 1) != 0;
    transport.cityOwned = (flagBits & 2) != 0;
    transport.wayReported = (flagBits & 4) != 0;
    transport.owner = static_cast<uint32_t>(st->integer(4));
    transport.name = st->text(5);
    transport.start = st->integer(6);
    transport.wayMs = static_cast<int32_t>(std::max<int64_t>(st->integer(7), 0));
    transport.damage = static_cast<int>(std::max<int64_t>(st->integer(8), 0));
    transport.notice = st->integer(9);
    transport.goods = goodsOf(st->text(10));
    if (transport.id != 0 && transport.city >= 1 && transport.city <= 4) transports.push_back(std::move(transport));
  }
  board.restore(std::move(transports));
}

void saveTransports(db::Connection& conn, const TransportBoard& board) {
  db::Transaction tr(conn);
  conn.exec("DELETE FROM Transports");
  auto ins = conn.prepare(
      "INSERT INTO Transports (Ident, RefineryIndex, City, Flags, OwnerIndex, OwnerName, StartTime, "
      "WayTime, Damage, Notice, Goods) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)");
  for (const ShipTransport& transport : board.all()) {
    const int64_t flags =
        (transport.automatic ? 1 : 0) | (transport.cityOwned ? 2 : 0) | (transport.wayReported ? 4 : 0);
    const std::vector<db::Value> values = {int64_t{transport.id},     int64_t{transport.refinery},
                                           int64_t{transport.city},   flags,
                                           int64_t{transport.owner},  transport.name,
                                           int64_t{transport.start},  int64_t{transport.wayMs},
                                           int64_t{transport.damage}, int64_t{transport.notice},
                                           goodsText(transport.goods)};
    for (size_t i = 0; i < values.size(); ++i) ins->bind(int(i) + 1, values[i]);
    ins->step();
    ins->reset();
  }
  tr.commit();
}

}  // namespace sarac::server
