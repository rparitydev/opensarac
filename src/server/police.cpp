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
  const std::filesystem::path p = std::filesystem::path(dir) / "police.cfg";
  std::ifstream in(p);
  if (!in) {
    if (err) *err = "police rules missing: " + p.string();
    return false;
  }
  PoliceRules r;
  std::string line;
  while (std::getline(in, line)) {
    if (const size_t c = line.find(';'); c != std::string::npos) line.resize(c);
    std::istringstream ss(line);
    std::string key;
    int v = 0;
    if (!(ss >> key >> v)) continue;
    if (key == "MaxMaatDamage") r.maxDamage = v;
    else if (key == "MaxHitDamage") r.maxHitDamage = v;
    else if (key == "MaxMineDamage") r.maxMineDamage = v;
    else if (key == "ImmuneMs") r.immuneMs = v;
    else if (key == "HitAfterShotSeconds") r.hitAfterShotSeconds = v;
    else if (key == "HitsPerShot") r.hitsPerShot = v;
    else if (key == "Reach") r.reach = v;
    else if (key == "BlastSeconds") r.blastSeconds = v;
    else if (key == "BlastReach") r.blastReach = v;
  }
  if (r.maxDamage <= 0 || r.maxHitDamage <= 0 || r.maxHitDamage > 255 || r.maxMineDamage <= 0 ||
      r.maxMineDamage > 255 || r.immuneMs < 0 || r.hitAfterShotSeconds <= 0 || r.hitsPerShot <= 0 || r.reach <= 0 ||
      r.blastSeconds <= 0 || r.blastReach <= 0) {
    if (err) *err = "police rules incomplete: " + p.string();
    return false;
  }
  *this = r;
  return true;
}

bool PoliceBoard::addDamage(int city, int boat, int damage, int maxDamage, int immuneMs, int64_t nowMs) {
  PoliceRecord& b = at(city, boat);
  if (b.state == 4 && nowMs - b.destroyedMs < immuneMs) return false;
  ++changes_;
  b.damage += damage;
  if (b.damage < maxDamage) return false;
  b.damage = 0;
  b.state = 4;
  b.time = nowMs;
  b.destroyedMs = nowMs;
  b.target = 0;
  b.mines.clear();
  return true;
}

int PoliceBoard::freeTarget(uint16_t station, int64_t nowMs) {
  int n = 0;
  for (auto& city : boats_)
    for (PoliceRecord& b : city)
      if (station && b.target == station) {
        b.target = 0;
        b.state = 3;
        b.time = nowMs;
        ++n;
      }
  if (n) ++changes_;
  return n;
}

bool loadPolice(db::Connection& c, PoliceBoard& board) {
  bool any = false;
  auto st = c.prepare("SELECT City, Boat, Damage FROM PoliceBoats");
  while (st->step()) {
    const int city = static_cast<int>(st->integer(0)), boat = static_cast<int>(st->integer(1));
    if (city < 1 || city > 4 || boat < 0 || boat > 7) continue;
    board.at(city, boat).damage = static_cast<int>(std::clamp<int64_t>(st->integer(2), 0, 65535));
    any = true;
  }
  return any;
}

void savePolice(db::Connection& c, const PoliceBoard& board) {
  db::Transaction t(c);
  c.exec("DELETE FROM PoliceBoats");
  auto ins = c.prepare("INSERT INTO PoliceBoats (City, Boat, Damage) VALUES (?, ?, ?)");
  for (int city = 1; city <= 4; ++city)
    for (int boat = 0; boat < 8; ++boat) {
      ins->bind(1, int64_t{city});
      ins->bind(2, int64_t{boat});
      ins->bind(3, int64_t{board.at(city, boat).damage});
      ins->step();
      ins->reset();
    }
  t.commit();
}

bool escortBound(const int32_t from[3], int64_t dtMs, int32_t to[3], const EscortTolerance& tol) {
  const double dt = double(std::max<int64_t>(dtMs, 0)) / 1000.0;
  const double h = double(kPoliceChaseFast) * dt * (100 + tol.percent) / 100.0 + tol.slackCm;
  const double v = double(kPoliceClimb) * dt * (100 + tol.percent) / 100.0 + tol.slackCm + tol.liftCm;
  const double dx = double(wrapDelta(from[0], to[0])), dz = double(wrapDelta(from[2], to[2]));
  const double dy = double(to[1]) - from[1];
  const double hd = std::sqrt(dx * dx + dz * dz);
  bool fixed = false;
  if (hd > h) {
    const double f = h / hd;
    to[0] = net::wrapWorld(float(from[0] + dx * f));
    to[2] = net::wrapWorld(float(from[2] + dz * f));
    fixed = true;
  }
  if (std::abs(dy) > v) {
    to[1] = int32_t(from[1] + (dy > 0 ? v : -v));
    fixed = true;
  }
  return fixed;
}

}  // namespace sarac::server
