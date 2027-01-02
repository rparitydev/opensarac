#include "server/outposts.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>

namespace sarac::server {

bool OutpostRules::load(const std::string& dir, std::string* err) {
  const std::filesystem::path path = std::filesystem::path(dir) / "outpost.cfg";
  std::ifstream in(path);
  if (!in) {
    if (err) *err = "outpost rules missing: " + path.string();
    return false;
  }
  OutpostRules rules;
  bool homes = false;
  std::string line;
  while (std::getline(in, line)) {
    if (const size_t comment = line.find(';'); comment != std::string::npos) line.resize(comment);
    std::istringstream ss(line);
    std::string key;
    if (!(ss >> key)) continue;
    if (key == "HomeCities") {
      homes = true;
      for (int& home : rules.homes) homes = homes && static_cast<bool>(ss >> home) && home >= 0 && home <= 4;
      continue;
    }
    int value = 0;
    if (!(ss >> value)) continue;
    if (key == "MaxBoxDamage") rules.maxBoxDamage = value;
    else if (key == "MaxHitDamage") rules.maxHitDamage = value;
    else if (key == "AlarmSeconds") rules.alarmSeconds = value;
    else if (key == "BoxReach") rules.boxReach = value;
    else if (key == "BoxFlightSeconds") rules.boxFlightSeconds = value;
    else if (key == "HitAfterShotSeconds") rules.hitAfterShotSeconds = value;
    else if (key == "HitReach") rules.hitReach = value;
    else if (key == "HitsPerShot") rules.hitsPerShot = value;
    else if (key == "TradeReach") rules.tradeReach = value;
  }
  if (!homes || rules.maxBoxDamage <= 0 || rules.maxBoxDamage > 255 || rules.maxHitDamage <= 0 ||
      rules.maxHitDamage > 255 || rules.alarmSeconds < 0 || rules.boxReach <= 0 || rules.boxFlightSeconds <= 0 ||
      rules.hitAfterShotSeconds <= 0 || rules.hitReach <= 0 || rules.hitsPerShot <= 0 || rules.tradeReach <= 0) {
    if (err) *err = "outpost rules incomplete: " + path.string();
    return false;
  }
  *this = rules;
  return true;
}

void OutpostBoard::init(const std::vector<Outpost>& layout, const OutpostRules& rules) {
  layout_ = layout;
  states_.assign(layout.size(), {});
  for (size_t i = 0; i < layout.size(); ++i) {
    OutpostState& state = states_[i];
    state.home = i < rules.homes.size() ? rules.homes[i] : 0;
    state.owner = state.home;
    state.slots.assign(layout[i].platforms.size(), {});
    for (OutpostSlot& slot : state.slots) slot.box = state.home;
  }
  ++changes_;
}

void OutpostBoard::addBox(int outpost, int slotIndex, int city, int damage, uint32_t player, uint16_t station,
                          int playerCity, int rank, const std::string& name) {
  OutpostState& state = states_[size_t(outpost)];
  OutpostSlot& slot = state.slots[size_t(slotIndex)];
  slot = {};
  slot.box = city;
  slot.damage = damage;
  slot.player = player;
  slot.station = station;
  slot.playerCity = playerCity;
  slot.rank = rank;
  slot.name = name.substr(0, 32);
  if (std::all_of(state.slots.begin(), state.slots.end(),
                  [&](const OutpostSlot& anySlot) { return anySlot.box == city; }))
    state.owner = city;
  ++changes_;
}

bool OutpostBoard::addDamage(int outpost, int slotIndex, int damage, int maxDamage, OutpostSlot* lost) {
  OutpostSlot& slot = states_[size_t(outpost)].slots[size_t(slotIndex)];
  ++changes_;
  if (slot.damage + damage < maxDamage) {
    slot.damage += damage;
    return false;
  }
  if (lost) *lost = slot;
  slot = {};
  states_[size_t(outpost)].owner = 0;
  return true;
}

std::vector<int> OutpostBoard::boxes(int outpost) const {
  std::vector<int> boxList;
  for (const OutpostSlot& slot : states_[size_t(outpost)].slots) boxList.push_back(slot.box);
  return boxList;
}

void OutpostBoard::playerEnter(uint32_t player, uint16_t station) {
  for (OutpostState& state : states_)
    for (OutpostSlot& slot : state.slots)
      if (slot.box && slot.player == player) slot.station = station;
}

void OutpostBoard::playerExit(uint16_t station) {
  for (OutpostState& state : states_)
    for (OutpostSlot& slot : state.slots)
      if (slot.station == station) slot.station = 0;
}

int64_t OutpostBoard::takeIncome(uint32_t player) {
  int64_t sum = 0;
  for (OutpostState& state : states_)
    for (OutpostSlot& slot : state.slots)
      if (slot.player == player && slot.income) {
        sum += slot.income;
        slot.income = 0;
        ++changes_;
      }
  return sum;
}

void OutpostBoard::restore(std::vector<OutpostState> states) {
  for (size_t i = 0; i < states.size() && i < states_.size(); ++i) {
    OutpostState& state = states_[i];
    const OutpostState& saved = states[i];
    state.owner = saved.owner;
    state.home = saved.home;
    state.recapture = saved.recapture;
    state.conquest = saved.conquest;
    for (size_t k = 0; k < state.slots.size() && k < saved.slots.size(); ++k) {
      state.slots[k] = saved.slots[k];
      state.slots[k].station = 0;  // the original server: nobody is online yet
    }
  }
  ++changes_;
}

bool loadOutposts(db::Connection& conn, OutpostBoard& board) {
  std::vector<OutpostState> states;
  for (int i = 0; i < board.count(); ++i) states.push_back(board.state(i));
  bool any = false;
  auto st = conn.prepare("SELECT OutpostIndex, Owner, Home, Recapture, Conquest FROM Outposts");
  while (st->step()) {
    const int outpost = static_cast<int>(st->integer(0));
    if (outpost < 0 || outpost >= int(states.size())) continue;
    auto city = [&](int col, int max) { return static_cast<int>(std::clamp<int64_t>(st->integer(col), 0, max)); };
    states[size_t(outpost)].owner = city(1, 6);
    states[size_t(outpost)].home = city(2, 4);
    states[size_t(outpost)].recapture = city(3, 4);
    states[size_t(outpost)].conquest = city(4, 4);
    any = true;
  }
  auto ps = conn.prepare(
      "SELECT OutpostIndex, Platform, Box, Damage, Income, PlayerIndex, PlayerCity, Rank, Name "
      "FROM OutpostPlatforms");
  while (ps->step()) {
    const int outpost = static_cast<int>(ps->integer(0)), slotIndex = static_cast<int>(ps->integer(1));
    if (outpost < 0 || outpost >= int(states.size()) || slotIndex < 0 ||
        slotIndex >= int(states[size_t(outpost)].slots.size()))
      continue;
    OutpostSlot& slot = states[size_t(outpost)].slots[size_t(slotIndex)];
    slot.box = static_cast<int>(std::clamp<int64_t>(ps->integer(2), 0, 6));
    slot.damage = static_cast<int>(std::clamp<int64_t>(ps->integer(3), 0, 255));
    slot.income = std::max<int64_t>(ps->integer(4), 0);
    slot.player = static_cast<uint32_t>(ps->integer(5));
    slot.playerCity = static_cast<int>(std::clamp<int64_t>(ps->integer(6), 0, 6));
    slot.rank = static_cast<int>(std::clamp<int64_t>(ps->integer(7), 0, 255));
    slot.name = ps->text(8).substr(0, 32);
    any = true;
  }
  if (any) board.restore(std::move(states));
  return any;
}

void saveOutposts(db::Connection& conn, const OutpostBoard& board, int only) {
  db::Transaction transaction(conn);
  auto del = conn.prepare("DELETE FROM Outposts WHERE OutpostIndex = ?");
  auto delp = conn.prepare("DELETE FROM OutpostPlatforms WHERE OutpostIndex = ?");
  auto ins =
      conn.prepare("INSERT INTO Outposts (OutpostIndex, Owner, Home, Recapture, Conquest) VALUES (?, ?, ?, ?, ?)");
  auto insp = conn.prepare(
      "INSERT INTO OutpostPlatforms (OutpostIndex, Platform, Box, Damage, Income, PlayerIndex, "
      "PlayerCity, Rank, Name) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)");
  for (int i = 0; i < board.count(); ++i) {
    if (only >= 0 && i != only) continue;
    for (auto* stmt : {del.get(), delp.get()}) {
      stmt->bind(1, int64_t{i});
      stmt->step();
      stmt->reset();
    }
    const OutpostState& state = board.state(i);
    const std::vector<db::Value> values = {int64_t{i}, int64_t{state.owner}, int64_t{state.home},
                                           int64_t{state.recapture}, int64_t{state.conquest}};
    for (size_t j = 0; j < values.size(); ++j) ins->bind(int(j) + 1, values[j]);
    ins->step();
    ins->reset();
    for (size_t k = 0; k < state.slots.size(); ++k) {
      const OutpostSlot& slot = state.slots[k];
      const std::vector<db::Value> slotValues = {
          int64_t{i},  int64_t(k),           int64_t{slot.box},        int64_t{slot.damage},
          slot.income, int64_t{slot.player}, int64_t{slot.playerCity}, int64_t{slot.rank},
          slot.name};
      for (size_t j = 0; j < slotValues.size(); ++j) insp->bind(int(j) + 1, slotValues[j]);
      insp->step();
      insp->reset();
    }
  }
  transaction.commit();
}

}  // namespace sarac::server
