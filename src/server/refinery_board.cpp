#include "server/refinery_board.h"

#include <algorithm>
#include <cctype>

#include <filesystem>
#include <fstream>
#include <sstream>

namespace sarac::server {

bool RefineryRules::load(const std::string& dir, std::string* err) {
  const std::filesystem::path p = std::filesystem::path(dir) / "refinery.cfg";
  std::ifstream in(p);
  if (!in) {
    if (err) *err = "refinery rules missing: " + p.string();
    return false;
  }
  RefineryRules r;
  bool boxes = false;
  std::string line;
  while (std::getline(in, line)) {
    if (const size_t c = line.find(';'); c != std::string::npos) line.resize(c);
    std::istringstream ss(line);
    std::string key;
    if (!(ss >> key)) continue;
    if (key == "MaxBoxDamages") {
      boxes = true;
      for (int& v : r.maxBoxDamage) boxes = boxes && static_cast<bool>(ss >> v) && v > 0;
    } else {
      int v = 0;
      if (!(ss >> v)) continue;
      if (key == "MaxTorpedoTowerDamage") r.maxTowerDamage = v;
      else if (key == "MaxTransportDamage") r.maxTransportDamage = v;
      else if (key == "BoxReach") r.boxReach = v;
      else if (key == "BoxFlightSeconds") r.boxFlightSeconds = v;
      else if (key == "BoxStoppedSpeed") r.boxStoppedSpeed = v;
      else if (key == "MaxHitDamage") r.maxHitDamage = v;
      else if (key == "HitAfterShotSeconds") r.hitAfterShotSeconds = v;
      else if (key == "HitReach") r.hitReach = v;
      else if (key == "HitsPerShot") r.hitsPerShot = v;
      else if (key == "AlarmSeconds") r.alarmSeconds = v;
      else if (key == "MailboxLines") r.mailboxLines = v;
      else if (key == "MailboxSeconds") r.mailboxSeconds = v;
      else if (key == "MaxVisitors") r.maxVisitors = v;
      else if (key == "VisitReach") r.visitReach = v;
      else if (key == "TowerShots") r.towerShots = v;
      else if (key == "TowerFireSeconds") r.towerFireSeconds = v;
      else if (key == "TowerShotSeconds") r.towerShotSeconds = v;
      else if (key == "TowerReach") r.towerReach = v;
      else if (key == "AggressorSeconds") r.aggressorSeconds = v;
      else if (key == "TowerKillSeconds") r.towerKillSeconds = v;
      else if (key == "TowerReportSeconds") r.towerReportSeconds = v;
    }
  }
  if (!boxes || r.maxTowerDamage <= 0 || r.boxReach <= 0 || r.boxFlightSeconds <= 0 || r.boxStoppedSpeed <= 0 ||
      r.maxHitDamage <= 0 ||
      r.hitAfterShotSeconds <= 0 || r.hitReach <= 0 || r.hitsPerShot <= 0 || r.alarmSeconds <= 0 || r.mailboxLines <= 0 ||
      r.mailboxSeconds < 0 || r.maxVisitors <= 0 || r.visitReach <= 0 || r.towerShots <= 0 || r.towerFireSeconds <= 0 ||
      r.towerShotSeconds <= 0 || r.towerReach <= 0 || r.aggressorSeconds <= 0 || r.towerKillSeconds <= 0 ||
      r.towerReportSeconds <= 0) {
    if (err) *err = "refinery rules incomplete: " + p.string();
    return false;
  }
  *this = r;
  return true;
}

void RefineryBoard::init(const RefineryData& d) {
  refs_ = d.refineries;
  owners_.assign(refs_.size(), RefineryOwner{});
  notes_.assign(refs_.size(), {});
  eco_.assign(refs_.size(), {});
  for (Refinery& rf : refs_)
    for (RefineryPlace& p : rf.places)
      if (p.torpedo && p.level) p.ammo = towerShots_;  // a tower of the refinery file starts full
  for (int r = 0; r < count(); ++r) syncState(r);
  ++changes_;
}

void RefineryBoard::syncState(int r) {
  const RefineryOwner& o = owners_[size_t(r)];
  Refinery& rf = refs_[size_t(r)];
  rf.state = o.cityOwned ? 3 : o.player ? 1 : 0;
  rf.ownerCity = o.cityOwned ? o.city : 0;
}

int RefineryBoard::stateFor(int r, uint32_t player) const {
  const RefineryOwner& o = owners_[size_t(r)];
  if (o.cityOwned) return 3;
  if (!o.player) return 0;
  return o.player == player ? 1 : 2;
}

int RefineryBoard::check(int r, int place, int level, uint32_t player) const {
  if (r < 0 || r >= count()) return 216;
  Refinery trial = refs_[size_t(r)];
  trial.state = stateFor(r, player);
  return placeRefineryBox(trial, place, level, true);
}

int RefineryBoard::setBox(int r, int place, int level, int damage, const RefineryOwner& who, int64_t nowS, bool* claimed) {
  if (claimed) *claimed = false;
  if (r < 0 || r >= count()) return 216;
  Refinery& rf = refs_[size_t(r)];
  rf.state = stateFor(r, who.player);
  bool cl = false;
  const int rc = placeRefineryBox(rf, place, level, true, &cl, nowS);
  if (rc == 0) {
    rf.places[size_t(place)].damage = damage;
    if (cl) {
      // a new owner (as in the original server): only the owner; name, stock, store, mailbox stay as the
      // loss left them (A255/A256: the new owner inherits raw goods and produced pieces). The account of a
      // free refinery is 0 (cleared with the loss).
      RefineryOwner& o = owners_[size_t(r)];
      o.player = who.player;
      o.name = who.name;
      o.city = who.city;
      o.cityOwned = who.cityOwned;
      o.account = 0;
      o.upgradePrices = defaultPrices_;  // = city (set again with the loss; the first claim needs it)
    }
    ++changes_;
  }
  syncState(r);
  if (claimed) *claimed = cl;
  return rc;
}

int RefineryBoard::addDamage(int r, int place, int points, int maxPoints, RefineryOwner* lost) {
  if (lost) *lost = RefineryOwner{};
  if (r < 0 || r >= count()) return 0;
  Refinery& rf = refs_[size_t(r)];
  if (place < 0 || place >= int(rf.places.size()) || !rf.places[size_t(place)].level) return 0;
  if (rf.places[size_t(place)].torpedo) {  // the tower is removed when the maximum is reached
    ++changes_;
    return damageTower(rf, place, points, maxPoints) ? 2 : 1;
  }
  const bool first = rf.places[size_t(place)].level == 1;
  const bool gone = damageBox(rf, place, points, nullptr, maxPoints);
  ++changes_;
  if (gone) {  // the original server: any unit destroyed -> automatic production, queue
    eco_[size_t(r)].queue.clear();
    owners_[size_t(r)].autoProduction = false;
  }
  if (gone && first) {
    // level 1 destroyed -> the refinery is free: owner, account (paid out by the caller), regulators, automatic
    // transport, visitors, mailbox (memset 0x39d0), upgrade prices = city. Kept: raw
    // goods, produced store, leftover points and the name (A255/A256)
    if (lost) *lost = owners_[size_t(r)];
    RefineryOwner& o = owners_[size_t(r)];
    const std::string name = o.refName;
    o = RefineryOwner{};
    o.refName = name;
    o.upgradePrices = defaultPrices_;
    notes_[size_t(r)].clear();
  }
  syncState(r);
  return gone ? 2 : 1;
}

void RefineryBoard::saleToCity(int r, RefineryOwner* was) {
  if (was) *was = RefineryOwner{};
  if (r < 0 || r >= count()) return;
  RefineryOwner& o = owners_[size_t(r)];
  if (was) *was = o;
  // a city as owner (as in the original server): the city of the owner, account 0, regulators 0, automatic transport on (the city's
  // transports); name, automatic production, stock, store, mailbox and queue stay (A256)
  const int city = o.city;
  const std::string name = o.refName;
  const bool autoProd = o.autoProduction;
  o = RefineryOwner{};
  o.city = city;
  o.cityOwned = true;
  o.autoTransport = true;
  o.refName = name;
  o.autoProduction = autoProd;
  o.upgradePrices = defaultPrices_;
  syncState(r);
  sellToCity(refs_[size_t(r)], city);
  syncState(r);
  ++changes_;
}

void RefineryBoard::setRegulators(int r, const std::array<int, 4>& v) {
  if (r < 0 || r >= count()) return;
  for (int i = 0; i < 4; ++i) owners_[size_t(r)].regulators[size_t(i)] = std::clamp(v[size_t(i)], -100, 999);
  ++changes_;
}

void RefineryBoard::setAutoTransport(int r, bool on) {
  if (r < 0 || r >= count() || owners_[size_t(r)].autoTransport == on) return;
  owners_[size_t(r)].autoTransport = on;
  ++changes_;
}

void RefineryBoard::addNote(int r, const RefineryNote& n, int keep) {
  if (r < 0 || r >= count() || keep <= 0) return;
  auto& v = notes_[size_t(r)];
  v.push_back(n);
  if (int(v.size()) > keep) v.erase(v.begin(), v.begin() + (long(v.size()) - keep));
  ++changes_;
}

int RefineryBoard::checkTower(int r, int place, uint32_t player) const {
  if (r < 0 || r >= count()) return 240;
  Refinery trial = refs_[size_t(r)];
  trial.state = stateFor(r, player);
  return placeTorpedoTower(trial, place, true);
}

bool RefineryBoard::setTower(int r, int place, int damagePoints, uint32_t player, int upgrades) {
  if (r < 0 || r >= count()) return false;
  Refinery& rf = refs_[size_t(r)];
  rf.state = stateFor(r, player);
  const bool ok = towerArrived(rf, place, damagePoints);  // only on the owner's refinery, platform free
  syncState(r);
  if (ok) {
    rf.places[size_t(place)].ammo = towerShots_;  // *pcVar2 = '$'
    rf.places[size_t(place)].upgrades = upgrades & 0x3F;
    ++changes_;
  }
  return ok;
}

bool RefineryBoard::fireTower(int r, int place, bool* last) {
  if (last) *last = false;
  if (r < 0 || r >= count() || place < 0 || place >= int(refs_[size_t(r)].places.size())) return false;
  RefineryPlace& p = refs_[size_t(r)].places[size_t(place)];
  if (!p.torpedo || !p.level || p.ammo <= 0) return false;
  if (--p.ammo == 0) {  // the record is cleared: the tower is gone (byte 4 bit 7 of the answer)
    p.level = 0;
    p.damage = 0;
    p.upgrades = 0;
    if (last) *last = true;
  }
  ++changes_;
  return true;
}

void RefineryBoard::setRefName(int r, const std::string& name) {
  if (r < 0 || r >= count()) return;
  owners_[size_t(r)].refName = name.substr(0, 31);
  ++changes_;
}

void RefineryBoard::setUpgradePrices(int r, const std::array<int, 6>& prices) {
  if (r < 0 || r >= count()) return;
  owners_[size_t(r)].upgradePrices = prices;
  ++changes_;
}

std::string RefineryBoard::nameOf(int r) const {
  if (r < 0 || r >= count()) return {};
  return owners_[size_t(r)].refName.empty() ? refs_[size_t(r)].name : owners_[size_t(r)].refName;
}

bool RefineryBoard::nameUsed(int r, const std::string& name) const {
  auto lower = [](std::string v) {
    for (char& c : v) c = char(std::tolower(static_cast<unsigned char>(c)));
    return v;
  };
  const std::string n = lower(name);
  for (int i = 0; i < count(); ++i)
    if (i != r && lower(nameOf(i)) == n) return true;
  return false;
}

bool RefineryBoard::repair(int r, int place) {
  if (r < 0 || r >= count() || place < 0 || place >= int(refs_[size_t(r)].places.size())) return false;
  RefineryPlace& p = refs_[size_t(r)].places[size_t(place)];
  if (!p.level || !p.damage) return false;
  p.damage = 0;
  ++changes_;
  return true;
}

int RefineryBoard::ownedBy(uint32_t player) const {
  int n = 0;
  for (const RefineryOwner& o : owners_) n += player && !o.cityOwned && o.player == player;
  return n;
}

bool RefineryBoard::changeAccount(int r, int64_t change) {
  if (r < 0 || r >= count()) return false;
  RefineryOwner& o = owners_[size_t(r)];
  if (o.account + change < 0) return false;
  o.account += change;
  ++changes_;
  return true;
}

int RefineryBoard::activeCount() const {
  int n = 0;
  for (const RefineryOwner& o : owners_) n += o.player != 0 || o.cityOwned;
  return n;
}

int RefineryBoard::cityCount(int city) const {
  int n = 0;
  for (const RefineryOwner& o : owners_) n += city > 0 && o.player != 0 && !o.cityOwned && o.city == city;
  return n;
}

void RefineryBoard::restore(int r, const RefineryOwner& o, const std::vector<RefineryPlace>& places) {
  if (r < 0 || r >= count()) return;
  Refinery& rf = refs_[size_t(r)];
  for (size_t k = 0; k < rf.places.size() && k < places.size(); ++k) {
    rf.places[k].level = places[k].level;
    rf.places[k].damage = places[k].damage;
    rf.places[k].placedS = places[k].placedS;
    rf.places[k].ammo = places[k].ammo < 0 ? towerShots_ : places[k].ammo;  // stored before schema 11: full
    rf.places[k].upgrades = places[k].upgrades;
  }
  owners_[size_t(r)] = o;
  syncState(r);
}

}  // namespace sarac::server
