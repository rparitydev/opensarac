#include "server/animals.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace sarac::server {

bool AnimalRules::load(const std::string& dir, std::string* err) {
  const std::filesystem::path p = std::filesystem::path(dir) / "animals.cfg";
  std::ifstream in(p);
  if (!in) {
    if (err) *err = "animal rules missing: " + p.string();
    return false;
  }
  AnimalRules r;
  std::string line;
  while (std::getline(in, line)) {
    if (const size_t c = line.find(';'); c != std::string::npos) line.resize(c);
    std::istringstream ss(line);
    std::string key;
    int v = 0;
    if (!(ss >> key >> v)) continue;
    if (key == "ForgetSeconds") r.forgetSeconds = v;
    else if (key == "Reach") r.reach = v;
    else if (key == "KillAfterShotSeconds") r.killAfterShotSeconds = v;
    else if (key == "SecondaryWindowSeconds") r.secondaryWindowSeconds = v;
    else if (key == "NetHoldSeconds") r.netHoldSeconds = v;
    else if (key == "ChaseStartSlackCm") r.chaseStartSlackCm = v;
    else if (key == "ContactMarginCm") r.contactMarginCm = v;
    else if (key == "ContactGraceMs") r.contactGraceMs = v;
    else if (key == "AttackMaxMs") r.attackMaxMs = v;
    else if (key == "AttackReturnCm") r.attackReturnCm = v;
  }
  if (r.forgetSeconds <= 0 || r.forgetSeconds > 65535 || r.reach <= 0 || r.killAfterShotSeconds <= 0 ||
      r.secondaryWindowSeconds <= 0 || r.netHoldSeconds <= 0 || r.chaseStartSlackCm < 0 || r.contactMarginCm < 0 ||
      r.contactGraceMs <= 0 || r.attackMaxMs <= 0 || r.attackReturnCm <= 0) {
    if (err) *err = "animal rules incomplete: " + p.string();
    return false;
  }
  *this = r;
  return true;
}

void AnimalBoard::expire(AnimalRecord& r, int64_t nowMs, int64_t forgetMs) {
  if (r.time != AnimalRecord::kNone && nowMs - r.time > forgetMs) {
    const bool was = r.killed || r.station;
    r.time = AnimalRecord::kNone;
    r.killed = false;
    r.station = 0;
    if (was) ++changes_;
  }
}

bool AnimalBoard::request(int id, uint16_t station, int64_t nowMs, int64_t forgetMs) {
  if (!valid(id) || !station) return false;
  AnimalRecord& r = a_[size_t(id)];
  expire(r, nowMs, forgetMs);
  if (r.station || (r.time != AnimalRecord::kNone && nowMs - r.time < forgetMs)) return false;
  r.time = nowMs;
  r.station = station;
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
  AnimalRecord& r = a_[size_t(id)];
  expire(r, nowMs, forgetMs);
  if (r.killed) return false;
  r.station = 0;
  r.time = nowMs;
  r.killed = true;
  ++changes_;
  return true;
}

bool AnimalBoard::secondary(int id, uint16_t station, int64_t nowMs) {
  if (!valid(id) || !station) return false;
  AnimalRecord& r = a_[size_t(id)];
  if (r.killed || r.station != station) return false;
  r.time = nowMs;
  ++changes_;
  return true;
}

int AnimalBoard::freeStation(uint16_t station) {
  int n = 0;
  for (AnimalRecord& r : a_)
    if (station && r.station == station) {
      r.station = 0;
      ++n;
    }
  if (n) ++changes_;
  return n;
}

bool AnimalBoard::dead(int id, int64_t nowMs, int64_t forgetMs) const {
  if (!valid(id)) return false;
  const AnimalRecord& r = a_[size_t(id)];
  return r.killed && nowMs - r.time <= forgetMs;
}

std::vector<uint16_t> AnimalBoard::ages(int first, int n, int64_t nowMs, int64_t forgetMs) {
  std::vector<uint16_t> v(size_t(std::max(n, 0)), 0);
  for (int i = 0; i < n; ++i) {
    if (!valid(first + i)) continue;
    AnimalRecord& r = a_[size_t(first + i)];
    expire(r, nowMs, forgetMs);
    if (r.killed) v[size_t(i)] = uint16_t(std::clamp<int64_t>((nowMs - r.time) / 1000, 1, 65535));
  }
  return v;
}

bool loadAnimals(db::Connection& c, AnimalBoard& board, int64_t nowMs) {
  bool any = false;
  auto st = c.prepare("SELECT Id, AgeMs FROM Animals");
  while (st->step()) {
    const int64_t id = st->integer(0), age = st->integer(1);
    if (id < 0 || id >= int64_t(board.size()) || age < 0) continue;
    // the board is only written here and by the handlers: rebuild the record through kill
    board.kill(int(id), nowMs - age, INT64_MAX / 4);
    any = true;
  }
  return any;
}

void saveAnimals(db::Connection& c, const AnimalBoard& board, int64_t nowMs, int64_t forgetMs) {
  db::Transaction t(c);
  c.exec("DELETE FROM Animals");
  auto ins = c.prepare("INSERT INTO Animals (Id, AgeMs) VALUES (?, ?)");
  for (size_t i = 0; i < board.size(); ++i) {
    const AnimalRecord& r = board.at(int(i));
    if (!r.killed || nowMs - r.time > forgetMs) continue;
    ins->bind(1, int64_t(i));
    ins->bind(2, std::max<int64_t>(nowMs - r.time, 0));
    ins->step();
    ins->reset();
  }
  t.commit();
}

}  // namespace sarac::server
