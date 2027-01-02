#include "server/police.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <cmath>

#include "game/police.h"
#include "net/game_bridge.h"
#include "server/visibility.h"

namespace sarac::server {

bool PoliceRules::load(const std::string& dir, std::string* err) {
  const std::filesystem::path path = std::filesystem::path(dir) / "police.cfg";
  std::ifstream in(path);
  if (!in) {
    if (err) *err = "police rules missing: " + path.string();
    return false;
  }
  PoliceRules rules;
  std::string line;
  while (std::getline(in, line)) {
    if (const size_t comment = line.find(';'); comment != std::string::npos) line.resize(comment);
    std::istringstream ss(line);
    std::string key;
    int value = 0;
    if (!(ss >> key >> value)) continue;
    if (key == "MaxMaatDamage") rules.maxDamage = value;
    else if (key == "MaxHitDamage") rules.maxHitDamage = value;
    else if (key == "MaxMineDamage") rules.maxMineDamage = value;
    else if (key == "ImmuneMs") rules.immuneMs = value;
    else if (key == "HitAfterShotSeconds") rules.hitAfterShotSeconds = value;
    else if (key == "HitsPerShot") rules.hitsPerShot = value;
    else if (key == "Reach") rules.reach = value;
    else if (key == "BlastSeconds") rules.blastSeconds = value;
    else if (key == "BlastReach") rules.blastReach = value;
  }
  if (rules.maxDamage <= 0 || rules.maxHitDamage <= 0 || rules.maxHitDamage > 255 || rules.maxMineDamage <= 0 ||
      rules.maxMineDamage > 255 || rules.immuneMs < 0 || rules.hitAfterShotSeconds <= 0 || rules.hitsPerShot <= 0 ||
      rules.reach <= 0 || rules.blastSeconds <= 0 || rules.blastReach <= 0) {
    if (err) *err = "police rules incomplete: " + path.string();
    return false;
  }
  *this = rules;
  return true;
}

bool PoliceBoard::addDamage(int city, int boat, int damage, int maxDamage, int immuneMs, int64_t nowMs) {
  PoliceRecord& record = at(city, boat);
  if (record.state == 4 && nowMs - record.destroyedMs < immuneMs) return false;
  ++changes_;
  record.damage += damage;
  if (record.damage < maxDamage) return false;
  record.damage = 0;
  record.state = 4;
  record.time = nowMs;
  record.destroyedMs = nowMs;
  record.target = 0;
  record.mines.clear();
  return true;
}

int PoliceBoard::freeTarget(uint16_t station, int64_t nowMs) {
  int count = 0;
  for (auto& city : boats_)
    for (PoliceRecord& boat : city)
      if (station && boat.target == station) {
        boat.target = 0;
        boat.state = 3;
        boat.time = nowMs;
        ++count;
      }
  if (count) ++changes_;
  return count;
}

bool loadPolice(db::Connection& conn, PoliceBoard& board) {
  bool any = false;
  auto st = conn.prepare("SELECT City, Boat, Damage FROM PoliceBoats");
  while (st->step()) {
    const int city = static_cast<int>(st->integer(0)), boat = static_cast<int>(st->integer(1));
    if (city < 1 || city > 4 || boat < 0 || boat > 7) continue;
    board.at(city, boat).damage = static_cast<int>(std::clamp<int64_t>(st->integer(2), 0, 65535));
    any = true;
  }
  return any;
}

void savePolice(db::Connection& conn, const PoliceBoard& board) {
  db::Transaction transaction(conn);
  conn.exec("DELETE FROM PoliceBoats");
  auto ins = conn.prepare("INSERT INTO PoliceBoats (City, Boat, Damage) VALUES (?, ?, ?)");
  for (int city = 1; city <= 4; ++city)
    for (int boat = 0; boat < 8; ++boat) {
      ins->bind(1, int64_t{city});
      ins->bind(2, int64_t{boat});
      ins->bind(3, int64_t{board.at(city, boat).damage});
      ins->step();
      ins->reset();
    }
  transaction.commit();
}

bool escortBound(const int32_t from[3], int64_t dtMs, int32_t to[3], const EscortTolerance& tol) {
  const double dt = double(std::max<int64_t>(dtMs, 0)) / 1000.0;
  const double maxHorizontalCm = double(kPoliceChaseFast) * dt * (100 + tol.percent) / 100.0 + tol.slackCm;
  const double maxVerticalCm = double(kPoliceClimb) * dt * (100 + tol.percent) / 100.0 + tol.slackCm + tol.liftCm;
  const double dx = double(wrapDelta(from[0], to[0])), dz = double(wrapDelta(from[2], to[2]));
  const double dy = double(to[1]) - from[1];
  const double hd = std::sqrt(dx * dx + dz * dz);
  bool fixed = false;
  if (hd > maxHorizontalCm) {
    const double scale = maxHorizontalCm / hd;
    to[0] = net::wrapWorld(float(from[0] + dx * scale));
    to[2] = net::wrapWorld(float(from[2] + dz * scale));
    fixed = true;
  }
  if (std::abs(dy) > maxVerticalCm) {
    to[1] = int32_t(from[1] + (dy > 0 ? maxVerticalCm : -maxVerticalCm));
    fixed = true;
  }
  return fixed;
}

}  // namespace sarac::server
