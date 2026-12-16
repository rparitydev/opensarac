#include "server/outposts.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>

namespace sarac::server {

bool OutpostRules::load(const std::string& dir, std::string* err) {
  const std::filesystem::path p = std::filesystem::path(dir) / "outpost.cfg";
  std::ifstream in(p);
  if (!in) {
    if (err) *err = "outpost rules missing: " + p.string();
    return false;
  }
  OutpostRules r;
  bool homes = false;
  std::string line;
  while (std::getline(in, line)) {
    if (const size_t c = line.find(';'); c != std::string::npos) line.resize(c);
    std::istringstream ss(line);
    std::string key;
    if (!(ss >> key)) continue;
    if (key == "HomeCities") {
      homes = true;
      for (int& v : r.homes) homes = homes && static_cast<bool>(ss >> v) && v >= 0 && v <= 4;
      continue;
    }
    int v = 0;
    if (!(ss >> v)) continue;
    if (key == "MaxBoxDamage") r.maxBoxDamage = v;
    else if (key == "MaxHitDamage") r.maxHitDamage = v;
    else if (key == "AlarmSeconds") r.alarmSeconds = v;
    else if (key == "BoxReach") r.boxReach = v;
    else if (key == "BoxFlightSeconds") r.boxFlightSeconds = v;
    else if (key == "HitAfterShotSeconds") r.hitAfterShotSeconds = v;
    else if (key == "HitReach") r.hitReach = v;
    else if (key == "HitsPerShot") r.hitsPerShot = v;
    else if (key == "TradeReach") r.tradeReach = v;
  }
  if (!homes || r.maxBoxDamage <= 0 || r.maxBoxDamage > 255 || r.maxHitDamage <= 0 || r.maxHitDamage > 255 ||
      r.alarmSeconds < 0 || r.boxReach <= 0 || r.boxFlightSeconds <= 0 || r.hitAfterShotSeconds <= 0 || r.hitReach <= 0 ||
      r.hitsPerShot <= 0 || r.tradeReach <= 0) {
    if (err) *err = "outpost rules incomplete: " + p.string();
    return false;
  }
  *this = r;
  return true;
}

void OutpostBoard::init(const std::vector<Outpost>& layout, const OutpostRules& rules) {
  layout_ = layout;
  states_.assign(layout.size(), {});
  for (size_t i = 0; i < layout.size(); ++i) {
    OutpostState& s = states_[i];
    s.home = i < rules.homes.size() ? rules.homes[i] : 0;
    s.owner = s.home;
    s.slots.assign(layout[i].platforms.size(), {});
    for (OutpostSlot& k : s.slots) k.box = s.home;
  }
  ++changes_;
}

void OutpostBoard::addBox(int i, int k, int city, int damage, uint32_t player, uint16_t station, int playerCity,
                          int rank, const std::string& name) {
  OutpostState& s = states_[size_t(i)];
  OutpostSlot& slot = s.slots[size_t(k)];
  slot = {};
  slot.box = city;
  slot.damage = damage;
  slot.player = player;
  slot.station = station;
  slot.playerCity = playerCity;
  slot.rank = rank;
  slot.name = name.substr(0, 32);
  if (std::all_of(s.slots.begin(), s.slots.end(), [&](const OutpostSlot& o) { return o.box == city; })) s.owner = city;
  ++changes_;
}

bool OutpostBoard::addDamage(int i, int k, int damage, int maxDamage, OutpostSlot* lost) {
  OutpostSlot& slot = states_[size_t(i)].slots[size_t(k)];
  ++changes_;
  if (slot.damage + damage < maxDamage) {
    slot.damage += damage;
    return false;
  }
  if (lost) *lost = slot;
  slot = {};
  states_[size_t(i)].owner = 0;
  return true;
}

std::vector<int> OutpostBoard::boxes(int i) const {
  std::vector<int> v;
  for (const OutpostSlot& k : states_[size_t(i)].slots) v.push_back(k.box);
  return v;
}

void OutpostBoard::playerEnter(uint32_t player, uint16_t station) {
  for (OutpostState& s : states_)
    for (OutpostSlot& k : s.slots)
      if (k.box && k.player == player) k.station = station;
}

void OutpostBoard::playerExit(uint16_t station) {
  for (OutpostState& s : states_)
    for (OutpostSlot& k : s.slots)
      if (k.station == station) k.station = 0;
}

int64_t OutpostBoard::takeIncome(uint32_t player) {
  int64_t sum = 0;
  for (OutpostState& s : states_)
    for (OutpostSlot& k : s.slots)
      if (k.player == player && k.income) {
        sum += k.income;
        k.income = 0;
        ++changes_;
      }
  return sum;
}

void OutpostBoard::restore(std::vector<OutpostState> states) {
  for (size_t i = 0; i < states.size() && i < states_.size(); ++i) {
    OutpostState& s = states_[i];
    const OutpostState& o = states[i];
    s.owner = o.owner;
    s.home = o.home;
    s.recapture = o.recapture;
    s.conquest = o.conquest;
    for (size_t k = 0; k < s.slots.size() && k < o.slots.size(); ++k) {
      s.slots[k] = o.slots[k];
      s.slots[k].station = 0;  // the original server: nobody is online yet
    }
  }
  ++changes_;
}

bool loadOutposts(db::Connection& c, OutpostBoard& board) {
  std::vector<OutpostState> v;
  for (int i = 0; i < board.count(); ++i) v.push_back(board.state(i));
  bool any = false;
  auto st = c.prepare("SELECT OutpostIndex, Owner, Home, Recapture, Conquest FROM Outposts");
  while (st->step()) {
    const int i = static_cast<int>(st->integer(0));
    if (i < 0 || i >= int(v.size())) continue;
    auto city = [&](int col, int max) { return static_cast<int>(std::clamp<int64_t>(st->integer(col), 0, max)); };
    v[size_t(i)].owner = city(1, 6);
    v[size_t(i)].home = city(2, 4);
    v[size_t(i)].recapture = city(3, 4);
    v[size_t(i)].conquest = city(4, 4);
    any = true;
  }
  auto ps = c.prepare("SELECT OutpostIndex, Platform, Box, Damage, Income, PlayerIndex, PlayerCity, Rank, Name "
                      "FROM OutpostPlatforms");
  while (ps->step()) {
    const int i = static_cast<int>(ps->integer(0)), k = static_cast<int>(ps->integer(1));
    if (i < 0 || i >= int(v.size()) || k < 0 || k >= int(v[size_t(i)].slots.size())) continue;
    OutpostSlot& s = v[size_t(i)].slots[size_t(k)];
    s.box = static_cast<int>(std::clamp<int64_t>(ps->integer(2), 0, 6));
    s.damage = static_cast<int>(std::clamp<int64_t>(ps->integer(3), 0, 255));
    s.income = std::max<int64_t>(ps->integer(4), 0);
    s.player = static_cast<uint32_t>(ps->integer(5));
    s.playerCity = static_cast<int>(std::clamp<int64_t>(ps->integer(6), 0, 6));
    s.rank = static_cast<int>(std::clamp<int64_t>(ps->integer(7), 0, 255));
    s.name = ps->text(8).substr(0, 32);
    any = true;
  }
  if (any) board.restore(std::move(v));
  return any;
}

void saveOutposts(db::Connection& c, const OutpostBoard& board, int only) {
  db::Transaction t(c);
  auto del = c.prepare("DELETE FROM Outposts WHERE OutpostIndex = ?");
  auto delp = c.prepare("DELETE FROM OutpostPlatforms WHERE OutpostIndex = ?");
  auto ins = c.prepare("INSERT INTO Outposts (OutpostIndex, Owner, Home, Recapture, Conquest) VALUES (?, ?, ?, ?, ?)");
  auto insp = c.prepare("INSERT INTO OutpostPlatforms (OutpostIndex, Platform, Box, Damage, Income, PlayerIndex, "
                        "PlayerCity, Rank, Name) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)");
  for (int i = 0; i < board.count(); ++i) {
    if (only >= 0 && i != only) continue;
    for (auto* s : {del.get(), delp.get()}) {
      s->bind(1, int64_t{i});
      s->step();
      s->reset();
    }
    const OutpostState& o = board.state(i);
    const std::vector<db::Value> v = {int64_t{i}, int64_t{o.owner}, int64_t{o.home}, int64_t{o.recapture},
                                      int64_t{o.conquest}};
    for (size_t j = 0; j < v.size(); ++j) ins->bind(int(j) + 1, v[j]);
    ins->step();
    ins->reset();
    for (size_t k = 0; k < o.slots.size(); ++k) {
      const OutpostSlot& s = o.slots[k];
      const std::vector<db::Value> w = {int64_t{i}, int64_t(k), int64_t{s.box}, int64_t{s.damage}, s.income,
                                        int64_t{s.player}, int64_t{s.playerCity}, int64_t{s.rank}, s.name};
      for (size_t j = 0; j < w.size(); ++j) insp->bind(int(j) + 1, w[j]);
      insp->step();
      insp->reset();
    }
  }
  t.commit();
}

}  // namespace sarac::server
