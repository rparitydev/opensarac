#include "server/refinery_board.h"

#include <algorithm>
#include <cctype>

#include <filesystem>
#include <fstream>
#include <sstream>

namespace sarac::server {

bool RefineryRules::load(const std::string& dir, std::string* err) {
  const std::filesystem::path path = std::filesystem::path(dir) / "refinery.cfg";
  std::ifstream in(path);
  if (!in) {
    if (err) *err = "refinery rules missing: " + path.string();
    return false;
  }
  RefineryRules rules;
  bool boxes = false;
  std::string line;
  while (std::getline(in, line)) {
    if (const size_t comment = line.find(';'); comment != std::string::npos) line.resize(comment);
    std::istringstream ss(line);
    std::string key;
    if (!(ss >> key)) continue;
    if (key == "MaxBoxDamages") {
      boxes = true;
      for (int& limit : rules.maxBoxDamage) boxes = boxes && static_cast<bool>(ss >> limit) && limit > 0;
    } else {
      int value = 0;
      if (!(ss >> value)) continue;
      if (key == "MaxTorpedoTowerDamage") rules.maxTowerDamage = value;
      else if (key == "MaxTransportDamage") rules.maxTransportDamage = value;
      else if (key == "BoxReach") rules.boxReach = value;
      else if (key == "BoxFlightSeconds") rules.boxFlightSeconds = value;
      else if (key == "BoxStoppedSpeed") rules.boxStoppedSpeed = value;
      else if (key == "MaxHitDamage") rules.maxHitDamage = value;
      else if (key == "HitAfterShotSeconds") rules.hitAfterShotSeconds = value;
      else if (key == "HitReach") rules.hitReach = value;
      else if (key == "HitsPerShot") rules.hitsPerShot = value;
      else if (key == "AlarmSeconds") rules.alarmSeconds = value;
      else if (key == "MailboxLines") rules.mailboxLines = value;
      else if (key == "MailboxSeconds") rules.mailboxSeconds = value;
      else if (key == "MaxVisitors") rules.maxVisitors = value;
      else if (key == "VisitReach") rules.visitReach = value;
      else if (key == "TowerShots") rules.towerShots = value;
      else if (key == "TowerFireSeconds") rules.towerFireSeconds = value;
      else if (key == "TowerShotSeconds") rules.towerShotSeconds = value;
      else if (key == "TowerReach") rules.towerReach = value;
      else if (key == "AggressorSeconds") rules.aggressorSeconds = value;
      else if (key == "TowerKillSeconds") rules.towerKillSeconds = value;
      else if (key == "TowerReportSeconds") rules.towerReportSeconds = value;
    }
  }
  if (!boxes || rules.maxTowerDamage <= 0 || rules.boxReach <= 0 || rules.boxFlightSeconds <= 0 ||
      rules.boxStoppedSpeed <= 0 || rules.maxHitDamage <= 0 || rules.hitAfterShotSeconds <= 0 || rules.hitReach <= 0 ||
      rules.hitsPerShot <= 0 || rules.alarmSeconds <= 0 || rules.mailboxLines <= 0 || rules.mailboxSeconds < 0 ||
      rules.maxVisitors <= 0 || rules.visitReach <= 0 || rules.towerShots <= 0 || rules.towerFireSeconds <= 0 ||
      rules.towerShotSeconds <= 0 || rules.towerReach <= 0 || rules.aggressorSeconds <= 0 ||
      rules.towerKillSeconds <= 0 || rules.towerReportSeconds <= 0) {
    if (err) *err = "refinery rules incomplete: " + path.string();
    return false;
  }
  *this = rules;
  return true;
}

void RefineryBoard::init(const RefineryData& data) {
  refs_ = data.refineries;
  owners_.assign(refs_.size(), RefineryOwner{});
  notes_.assign(refs_.size(), {});
  eco_.assign(refs_.size(), {});
  for (Refinery& rf : refs_)
    for (RefineryPlace& slot : rf.places)
      if (slot.torpedo && slot.level) slot.ammo = towerShots_;  // a tower of the refinery file starts full
  for (int r = 0; r < count(); ++r) syncState(r);
  ++changes_;
}

void RefineryBoard::syncState(int refineryIndex) {
  const RefineryOwner& ownerRecord = owners_[size_t(refineryIndex)];
  Refinery& rf = refs_[size_t(refineryIndex)];
  rf.state = ownerRecord.cityOwned ? 3 : ownerRecord.player ? 1 : 0;
  rf.ownerCity = ownerRecord.cityOwned ? ownerRecord.city : 0;
}

int RefineryBoard::stateFor(int refineryIndex, uint32_t player) const {
  const RefineryOwner& ownerRecord = owners_[size_t(refineryIndex)];
  if (ownerRecord.cityOwned) return 3;
  if (!ownerRecord.player) return 0;
  return ownerRecord.player == player ? 1 : 2;
}

int RefineryBoard::check(int refineryIndex, int place, int level, uint32_t player) const {
  if (refineryIndex < 0 || refineryIndex >= count()) return 216;
  Refinery trial = refs_[size_t(refineryIndex)];
  trial.state = stateFor(refineryIndex, player);
  return placeRefineryBox(trial, place, level, true);
}

int RefineryBoard::setBox(int refineryIndex, int place, int level, int damage, const RefineryOwner& who, int64_t nowS,
                          bool* claimed) {
  if (claimed) *claimed = false;
  if (refineryIndex < 0 || refineryIndex >= count()) return 216;
  Refinery& rf = refs_[size_t(refineryIndex)];
  rf.state = stateFor(refineryIndex, who.player);
  bool cl = false;
  const int rc = placeRefineryBox(rf, place, level, true, &cl, nowS);
  if (rc == 0) {
    rf.places[size_t(place)].damage = damage;
    if (cl) {
      // a new owner (as in the original server): only the owner; name, stock, store, mailbox stay as the
      // loss left them (A255/A256: the new owner inherits raw goods and produced pieces). The account of a
      // free refinery is 0 (cleared with the loss).
      RefineryOwner& ownerRecord = owners_[size_t(refineryIndex)];
      ownerRecord.player = who.player;
      ownerRecord.name = who.name;
      ownerRecord.city = who.city;
      ownerRecord.cityOwned = who.cityOwned;
      ownerRecord.account = 0;
      ownerRecord.upgradePrices = defaultPrices_;  // = city (set again with the loss; the first claim needs it)
    }
    ++changes_;
  }
  syncState(refineryIndex);
  if (claimed) *claimed = cl;
  return rc;
}

int RefineryBoard::addDamage(int refineryIndex, int place, int points, int maxPoints, RefineryOwner* lost) {
  if (lost) *lost = RefineryOwner{};
  if (refineryIndex < 0 || refineryIndex >= count()) return 0;
  Refinery& rf = refs_[size_t(refineryIndex)];
  if (place < 0 || place >= int(rf.places.size()) || !rf.places[size_t(place)].level) return 0;
  if (rf.places[size_t(place)].torpedo) {  // the tower is removed when the maximum is reached
    ++changes_;
    return damageTower(rf, place, points, maxPoints) ? 2 : 1;
  }
  const bool first = rf.places[size_t(place)].level == 1;
  const bool gone = damageBox(rf, place, points, nullptr, maxPoints);
  ++changes_;
  if (gone) {  // the original server: any unit destroyed -> automatic production, queue
    eco_[size_t(refineryIndex)].queue.clear();
    owners_[size_t(refineryIndex)].autoProduction = false;
  }
  if (gone && first) {
    // level 1 destroyed -> the refinery is free: owner, account (paid out by the caller), regulators, automatic
    // transport, visitors, mailbox (memset 0x39d0), upgrade prices = city. Kept: raw
    // goods, produced store, leftover points and the name (A255/A256)
    if (lost) *lost = owners_[size_t(refineryIndex)];
    RefineryOwner& ownerRecord = owners_[size_t(refineryIndex)];
    const std::string name = ownerRecord.refName;
    ownerRecord = RefineryOwner{};
    ownerRecord.refName = name;
    ownerRecord.upgradePrices = defaultPrices_;
    notes_[size_t(refineryIndex)].clear();
  }
  syncState(refineryIndex);
  return gone ? 2 : 1;
}

void RefineryBoard::saleToCity(int refineryIndex, RefineryOwner* was) {
  if (was) *was = RefineryOwner{};
  if (refineryIndex < 0 || refineryIndex >= count()) return;
  RefineryOwner& ownerRecord = owners_[size_t(refineryIndex)];
  if (was) *was = ownerRecord;
  // a city as owner (as in the original server): the city of the owner, account 0, regulators 0, automatic transport on (the city's
  // transports); name, automatic production, stock, store, mailbox and queue stay (A256)
  const int city = ownerRecord.city;
  const std::string name = ownerRecord.refName;
  const bool autoProd = ownerRecord.autoProduction;
  ownerRecord = RefineryOwner{};
  ownerRecord.city = city;
  ownerRecord.cityOwned = true;
  ownerRecord.autoTransport = true;
  ownerRecord.refName = name;
  ownerRecord.autoProduction = autoProd;
  ownerRecord.upgradePrices = defaultPrices_;
  syncState(refineryIndex);
  sellToCity(refs_[size_t(refineryIndex)], city);
  syncState(refineryIndex);
  ++changes_;
}

void RefineryBoard::setRegulators(int refineryIndex, const std::array<int, 4>& regulators) {
  if (refineryIndex < 0 || refineryIndex >= count()) return;
  for (int i = 0; i < 4; ++i)
    owners_[size_t(refineryIndex)].regulators[size_t(i)] = std::clamp(regulators[size_t(i)], -100, 999);
  ++changes_;
}

void RefineryBoard::setAutoTransport(int refineryIndex, bool on) {
  if (refineryIndex < 0 || refineryIndex >= count() || owners_[size_t(refineryIndex)].autoTransport == on) return;
  owners_[size_t(refineryIndex)].autoTransport = on;
  ++changes_;
}

void RefineryBoard::addNote(int refineryIndex, const RefineryNote& note, int keep) {
  if (refineryIndex < 0 || refineryIndex >= count() || keep <= 0) return;
  auto& notes = notes_[size_t(refineryIndex)];
  notes.push_back(note);
  if (int(notes.size()) > keep) notes.erase(notes.begin(), notes.begin() + (long(notes.size()) - keep));
  ++changes_;
}

int RefineryBoard::checkTower(int refineryIndex, int place, uint32_t player) const {
  if (refineryIndex < 0 || refineryIndex >= count()) return 240;
  Refinery trial = refs_[size_t(refineryIndex)];
  trial.state = stateFor(refineryIndex, player);
  return placeTorpedoTower(trial, place, true);
}

bool RefineryBoard::setTower(int refineryIndex, int place, int damagePoints, uint32_t player, int upgrades) {
  if (refineryIndex < 0 || refineryIndex >= count()) return false;
  Refinery& rf = refs_[size_t(refineryIndex)];
  rf.state = stateFor(refineryIndex, player);
  const bool ok = towerArrived(rf, place, damagePoints);  // only on the owner's refinery, platform free
  syncState(refineryIndex);
  if (ok) {
    rf.places[size_t(place)].ammo = towerShots_;  // *pcVar2 = '$'
    rf.places[size_t(place)].upgrades = upgrades & 0x3F;
    ++changes_;
  }
  return ok;
}

bool RefineryBoard::fireTower(int refineryIndex, int place, bool* last) {
  if (last) *last = false;
  if (refineryIndex < 0 || refineryIndex >= count() || place < 0 ||
      place >= int(refs_[size_t(refineryIndex)].places.size()))
    return false;
  RefineryPlace& slot = refs_[size_t(refineryIndex)].places[size_t(place)];
  if (!slot.torpedo || !slot.level || slot.ammo <= 0) return false;
  if (--slot.ammo == 0) {  // the record is cleared: the tower is gone (byte 4 bit 7 of the answer)
    slot.level = 0;
    slot.damage = 0;
    slot.upgrades = 0;
    if (last) *last = true;
  }
  ++changes_;
  return true;
}

void RefineryBoard::setRefName(int refineryIndex, const std::string& name) {
  if (refineryIndex < 0 || refineryIndex >= count()) return;
  owners_[size_t(refineryIndex)].refName = name.substr(0, 31);
  ++changes_;
}

void RefineryBoard::setUpgradePrices(int refineryIndex, const std::array<int, 6>& prices) {
  if (refineryIndex < 0 || refineryIndex >= count()) return;
  owners_[size_t(refineryIndex)].upgradePrices = prices;
  ++changes_;
}

std::string RefineryBoard::nameOf(int refineryIndex) const {
  if (refineryIndex < 0 || refineryIndex >= count()) return {};
  return owners_[size_t(refineryIndex)].refName.empty() ? refs_[size_t(refineryIndex)].name
                                                        : owners_[size_t(refineryIndex)].refName;
}

bool RefineryBoard::nameUsed(int refineryIndex, const std::string& name) const {
  auto lower = [](std::string text) {
    for (char& ch : text) ch = char(std::tolower(static_cast<unsigned char>(ch)));
    return text;
  };
  const std::string wanted = lower(name);
  for (int i = 0; i < count(); ++i)
    if (i != refineryIndex && lower(nameOf(i)) == wanted) return true;
  return false;
}

bool RefineryBoard::repair(int refineryIndex, int place) {
  if (refineryIndex < 0 || refineryIndex >= count() || place < 0 ||
      place >= int(refs_[size_t(refineryIndex)].places.size()))
    return false;
  RefineryPlace& slot = refs_[size_t(refineryIndex)].places[size_t(place)];
  if (!slot.level || !slot.damage) return false;
  slot.damage = 0;
  ++changes_;
  return true;
}

int RefineryBoard::ownedBy(uint32_t player) const {
  int count = 0;
  for (const RefineryOwner& ownerRecord : owners_)
    count += player && !ownerRecord.cityOwned && ownerRecord.player == player;
  return count;
}

bool RefineryBoard::changeAccount(int refineryIndex, int64_t change) {
  if (refineryIndex < 0 || refineryIndex >= count()) return false;
  RefineryOwner& ownerRecord = owners_[size_t(refineryIndex)];
  if (ownerRecord.account + change < 0) return false;
  ownerRecord.account += change;
  ++changes_;
  return true;
}

int RefineryBoard::activeCount() const {
  int count = 0;
  for (const RefineryOwner& ownerRecord : owners_) count += ownerRecord.player != 0 || ownerRecord.cityOwned;
  return count;
}

int RefineryBoard::cityCount(int city) const {
  int count = 0;
  for (const RefineryOwner& ownerRecord : owners_)
    count += city > 0 && ownerRecord.player != 0 && !ownerRecord.cityOwned && ownerRecord.city == city;
  return count;
}

void RefineryBoard::restore(int refineryIndex, const RefineryOwner& savedOwner,
                            const std::vector<RefineryPlace>& places) {
  if (refineryIndex < 0 || refineryIndex >= count()) return;
  Refinery& rf = refs_[size_t(refineryIndex)];
  for (size_t k = 0; k < rf.places.size() && k < places.size(); ++k) {
    rf.places[k].level = places[k].level;
    rf.places[k].damage = places[k].damage;
    rf.places[k].placedS = places[k].placedS;
    rf.places[k].ammo = places[k].ammo < 0 ? towerShots_ : places[k].ammo;  // stored before schema 11: full
    rf.places[k].upgrades = places[k].upgrades;
  }
  owners_[size_t(refineryIndex)] = savedOwner;
  syncState(refineryIndex);
}

}  // namespace sarac::server
