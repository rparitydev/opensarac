#include "server/animals.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace sarac::server {

bool AnimalRules::load(const std::string& dir, std::string* err) {
  const std::filesystem::path path = std::filesystem::path(dir) / "animals.cfg";
  std::ifstream in(path);
  if (!in) {
    if (err) *err = "animal rules missing: " + path.string();
    return false;
  }
  AnimalRules rules;
  std::string line;
  while (std::getline(in, line)) {
    if (const size_t comment = line.find(';'); comment != std::string::npos) line.resize(comment);
    std::istringstream ss(line);
    std::string key;
    int value = 0;
    if (!(ss >> key >> value)) continue;
    if (key == "ForgetSeconds") rules.forgetSeconds = value;
    else if (key == "Reach") rules.reach = value;
    else if (key == "KillAfterShotSeconds") rules.killAfterShotSeconds = value;
    else if (key == "SecondaryWindowSeconds") rules.secondaryWindowSeconds = value;
    else if (key == "NetHoldSeconds") rules.netHoldSeconds = value;
    else if (key == "ChaseStartSlackCm") rules.chaseStartSlackCm = value;
    else if (key == "ContactMarginCm") rules.contactMarginCm = value;
    else if (key == "ContactGraceMs") rules.contactGraceMs = value;
    else if (key == "AttackMaxMs") rules.attackMaxMs = value;
    else if (key == "AttackReturnCm") rules.attackReturnCm = value;
  }
  if (rules.forgetSeconds <= 0 || rules.forgetSeconds > 65535 || rules.reach <= 0 || rules.killAfterShotSeconds <= 0 ||
      rules.secondaryWindowSeconds <= 0 || rules.netHoldSeconds <= 0 || rules.chaseStartSlackCm < 0 ||
      rules.contactMarginCm < 0 || rules.contactGraceMs <= 0 || rules.attackMaxMs <= 0 || rules.attackReturnCm <= 0) {
    if (err) *err = "animal rules incomplete: " + path.string();
    return false;
  }
  *this = rules;
  return true;
}

void AnimalBoard::expire(AnimalRecord& record, int64_t nowMs, int64_t forgetMs) {
  if (record.time != AnimalRecord::kNone && nowMs - record.time > forgetMs) {
    const bool was = record.killed || record.station;
    record.time = AnimalRecord::kNone;
    record.killed = false;
    record.station = 0;
    if (was) ++changes_;
  }
}

bool AnimalBoard::request(int id, uint16_t station, int64_t nowMs, int64_t forgetMs) {
  if (!valid(id) || !station) return false;
  AnimalRecord& record = a_[size_t(id)];
  expire(record, nowMs, forgetMs);
  if (record.station || (record.time != AnimalRecord::kNone && nowMs - record.time < forgetMs)) return false;
  record.time = nowMs;
  record.station = station;
  ++changes_;
  return true;
}

bool AnimalBoard::done(int id, uint16_t station) {
  if (!valid(id) || !station || a_[size_t(id)].station != station) return false;
  a_[size_t(id)].station = 0;
  ++changes_;
  return true;
}

bool AnimalBoard::kill(int id, int64_t nowMs, int64_t forgetMs) {
  if (!valid(id)) return false;
  AnimalRecord& record = a_[size_t(id)];
  expire(record, nowMs, forgetMs);
  if (record.killed) return false;
  record.station = 0;
  record.time = nowMs;
  record.killed = true;
  ++changes_;
  return true;
}

bool AnimalBoard::secondary(int id, uint16_t station, int64_t nowMs) {
  if (!valid(id) || !station) return false;
  AnimalRecord& record = a_[size_t(id)];
  if (record.killed || record.station != station) return false;
  record.time = nowMs;
  ++changes_;
  return true;
}

int AnimalBoard::freeStation(uint16_t station) {
  int count = 0;
  for (AnimalRecord& record : a_)
    if (station && record.station == station) {
      record.station = 0;
      ++count;
    }
  if (count) ++changes_;
  return count;
}

bool AnimalBoard::dead(int id, int64_t nowMs, int64_t forgetMs) const {
  if (!valid(id)) return false;
  const AnimalRecord& record = a_[size_t(id)];
  return record.killed && nowMs - record.time <= forgetMs;
}

std::vector<uint16_t> AnimalBoard::ages(int first, int count, int64_t nowMs, int64_t forgetMs) {
  std::vector<uint16_t> ages(size_t(std::max(count, 0)), 0);
  for (int i = 0; i < count; ++i) {
    if (!valid(first + i)) continue;
    AnimalRecord& record = a_[size_t(first + i)];
    expire(record, nowMs, forgetMs);
    if (record.killed) ages[size_t(i)] = uint16_t(std::clamp<int64_t>((nowMs - record.time) / 1000, 1, 65535));
  }
  return ages;
}

bool loadAnimals(db::Connection& conn, AnimalBoard& board, int64_t nowMs) {
  bool any = false;
  auto st = conn.prepare("SELECT Id, AgeMs FROM Animals");
  while (st->step()) {
    const int64_t id = st->integer(0), age = st->integer(1);
    if (id < 0 || id >= int64_t(board.size()) || age < 0) continue;
    // the board is only written here and by the handlers: rebuild the record through kill
    board.kill(int(id), nowMs - age, INT64_MAX / 4);
    any = true;
  }
  return any;
}

void saveAnimals(db::Connection& conn, const AnimalBoard& board, int64_t nowMs, int64_t forgetMs) {
  db::Transaction transaction(conn);
  conn.exec("DELETE FROM Animals");
  auto ins = conn.prepare("INSERT INTO Animals (Id, AgeMs) VALUES (?, ?)");
  for (size_t i = 0; i < board.size(); ++i) {
    const AnimalRecord& record = board.at(int(i));
    if (!record.killed || nowMs - record.time > forgetMs) continue;
    ins->bind(1, int64_t(i));
    ins->bind(2, std::max<int64_t>(nowMs - record.time, 0));
    ins->step();
    ins->reset();
  }
  transaction.commit();
}

}  // namespace sarac::server
