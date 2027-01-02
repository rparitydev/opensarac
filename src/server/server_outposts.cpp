// The server: outposts and police boats.
#include "opensarac_version.h"
#include "game/blast_rules.h"
#include "game/animal_chase.h"
#include "game/ram_sim.h"
#include "server/server.h"

#include "game/move_rules.h"
#include "game/police.h"
#include "game/weapons.h"

#include "game/cargo.h"
#include "game/radio.h"
#include "game/drydock.h"
#include "game/refinery_ui.h"
#include "game/teleport.h"

#include <algorithm>
#include <functional>
#include <limits>
#include <cmath>

#include "net/game_bridge.h"
#include "net/protocol.h"
#include "server/ram_check.h"
#include "server/db/schema.h"
#include "server/economy_store.h"
#include "server/mine_store.h"
#include "server/refinery_store.h"
#include "server/visibility.h"

#include "server/server_internal.h"

namespace sarac::server {

using namespace sarac::net;

int64_t Server::outpostDistance(int outpost, int platform, const int32_t pos[3]) const {
  const OutpostPart& part = outposts_.layout(outpost).platforms[size_t(platform)];
  return std::abs(int64_t{wrapDelta(wrapWorld(float(part.x)), pos[0])}) +
         std::abs(int64_t{wrapDelta(wrapWorld(float(part.z)), pos[2])});
}

bool Server::nearOutpost(const Session& session, int outpost) const {
  if (!session.hasState) return false;
  const Outpost& layout = outposts_.layout(outpost);
  const int64_t reach = outpostRules_.tradeReach;
  // the rectangle (FUN_0051ca80) grown by TradeReach, wrapping like the positions
  const int64_t dx = wrapDelta(wrapWorld(float(layout.x + layout.sizeX / 2)), session.state.pos[0]);
  const int64_t dz = wrapDelta(wrapWorld(float(layout.z + layout.sizeZ / 2)), session.state.pos[2]);
  return std::abs(dx) <= layout.sizeX / 2 + reach && std::abs(dz) <= layout.sizeZ / 2 + reach;
}

void Server::saveOutpost(int outpost) {
  try {
    saveOutposts(db_, outposts_, outpost);
  } catch (const db::Error&) {
    // kept in memory, written with the next change
  }
}

bool Server::setWar(int cityA, int cityB, bool war) {
  if (cityA < 1 || cityA > 4 || cityB < 1 || cityB > 4 || cityA == cityB || !economy_.loaded()) return false;
  economy_.city(cityA).war[size_t(cityB - 1)] = war;
  economy_.city(cityB).war[size_t(cityA - 1)] = war;
  economy_.changed();
  saveEconomy();
  sendToAll(encode(warFlags()));  // 0x26 (0x27 bytes) to all
  return true;
}

net::OutpostInfo Server::outpostInfo(int outpost) const {
  const OutpostState& st = outposts_.state(outpost);
  OutpostInfo info;
  info.outpost = uint8_t(outpost);
  info.owner = uint8_t(std::clamp(st.owner, 0, 6));
  info.home = uint8_t(std::clamp(st.home, 0, 6));
  for (const OutpostSlot& slot : st.slots) {
    if (info.platforms.size() >= kOutpostPlatforms) break;
    info.platforms.push_back({uint8_t(std::clamp(slot.box, 0, 6)), uint8_t(std::clamp(slot.damage, 0, 255)),
                              uint8_t(std::clamp(slot.playerCity, 0, 6)), uint8_t(std::clamp(slot.rank, 0, 255)),
                              slot.name});
  }
  return info;
}

void Server::sendOutposts(Session& session) {
  for (int i = 0; i < outposts_.count(); ++i) t_.send(session.conn, encode(outpostInfo(i)), Delivery::Reliable);
  sendOutpostMissions(session);
}

// the original server: every running recapture and conquest mission as 0x73
void Server::sendOutpostMissions(Session& session) {
  if (cfg_.combat()) return;
  for (int i = 0; i < outposts_.count(); ++i)
    for (int city : {outposts_.state(i).recapture, outposts_.state(i).conquest})
      if (city >= 1 && city <= 4)
        t_.send(session.conn, encode(OutpostMission{uint8_t(i), uint8_t(city), true}), Delivery::Reliable);
}

// the original server: 0x41 of that outpost to the asker (the original client never asks)
void Server::onOutpostInfo(Session& sender, const std::vector<uint8_t>& data) {
  auto msg = decodeOutpostInfo(data);
  if (!msg || !msg->request || cfg_.combat() || msg->outpost >= outposts_.count()) {
    ++refusedOutposts_;
    return;
  }
  t_.send(sender.conn, encode(outpostInfo(msg->outpost)), Delivery::Reliable);
}

// 0x42: a free platform -> the launch to all (the launcher's client fires, the others
// fly a copy), else 0x43 to the launcher. Own (A262): the CITY_<city>_CONTROL_BOX in the server's inventory (taken
// with its damage), the platform within BoxReach of the launcher. 0x44: a free platform
// -> AddRSBox with the setter's index, station, city, rank and name, 0x44 to all; owner != home -> war between them;
// missions; saved. Else 0x45 (the box is lost, like the original client). Own: only a box this player launched to this
// platform within BoxFlightSeconds, its damage from the server's device; the points of FUN_004a5ea0 from the server.
void Server::onOutpostBox(Session& sender, const std::vector<uint8_t>& data, int64_t nowMs) {
  auto msg = decodeOutpostBox(data);
  if (!msg) return reject(sender, static_cast<int>(RejectReason::BadMessage), "malformed outpost box");
  auto refuse = [&] {
    ++refusedOutposts_;
    OutpostBox answer = *msg;
    answer.refused = true;
    answer.station = sender.station;
    t_.send(sender.conn, encode(answer), Delivery::Reliable);
  };
  const int outpost = msg->outpost, platform = msg->platform, city = msg->city;
  if (cfg_.combat() || !sender.started || !sender.hasState || msg->refused || outpost >= outposts_.count() ||
      platform >= int(outposts_.state(outpost).slots.size()))
    return refuse();
  const int64_t flightMs = int64_t{outpostRules_.boxFlightSeconds} * 1000;
  std::erase_if(sender.outpostFlights,
                [&](const Session::OutpostFlight& flight) { return nowMs - flight.ms > flightMs; });
  OutpostSlot& slot = outposts_.state(outpost).slots[size_t(platform)];
  if (msg->stage == 0) {
    if (slot.box != 0 || outpostDistance(outpost, platform, sender.state.pos) > outpostRules_.boxReach) return refuse();
    const std::string key = "CITY_" + std::to_string(city) + "_CONTROL_BOX";
    auto it = std::find_if(sender.items.begin(), sender.items.end(), [&](const inv::Item& item) {
      const CatalogItem* catalogItem = game_.catalog().find(item.id);
      return catalogItem && catalogItem->keyword == key;
    });
    if (it == sender.items.end()) return refuse();
    sender.outpostFlights.push_back({outpost, platform, city, std::clamp(it->damage / 10000, 0, 255), nowMs});  //
    sender.items.erase(it);
    saveCargo(sender);
    OutpostBox answer = *msg;
    answer.station = sender.station;
    answer.damage = uint8_t(sender.outpostFlights.back().damage);
    answer.name.clear();
    sendToAll(encode(answer));  // the original server: the launcher too
    return;
  }
  auto flight = std::find_if(sender.outpostFlights.begin(), sender.outpostFlights.end(),
                             [&](const Session::OutpostFlight& entry) {
                               return entry.outpost == outpost && entry.platform == platform && entry.city == city;
                             });
  if (flight == sender.outpostFlights.end()) return refuse();
  const int damage = flight->damage;
  sender.outpostFlights.erase(flight);
  if (slot.box != 0) return refuse();  // 0x45: the box is lost
  OutpostState& st = outposts_.state(outpost);
  // FUN_004a5ea0 at the setter: own city's box -> 0x12 / 0x19 at the home, 0x10 / 0x18 elsewhere (missions before)
  const int ev = outpostPlacePoints(sender.player.city, city, st.home, st.recapture != 0, st.conquest != 0);
  outposts_.addBox(outpost, platform, city, damage, sender.player.index, sender.station, sender.player.city,
                   sender.player.rank, sender.player.name);
  if (st.owner && st.home && st.owner != st.home) setWar(st.home, st.owner, true);
  OutpostBox answer = *msg;
  answer.station = sender.station;
  answer.damage = uint8_t(damage);
  answer.playerCity = uint8_t(std::clamp(sender.player.city, 0, 6));
  answer.rank = uint8_t(std::clamp(sender.player.rank, 0, 255));
  answer.name = sender.player.name.substr(0, 32);
  sendToAll(encode(answer));
  if (ev >= 0) addScore(sender, ev, 0, false);
  outpostMissions(outpost);
  saveOutpost(outpost);
}

// 0x46 (GetDamage <= 0x82). Own (A262): a box on the platform, an own shot not
// long ago, the platform within HitReach, at most HitsPerShot reports per shot.
void Server::onOutpostDamage(Session& sender, const std::vector<uint8_t>& data, int64_t nowMs) {
  auto msg = decodeOutpostDamage(data);
  if (!msg) return reject(sender, static_cast<int>(RejectReason::BadMessage), "malformed outpost damage");
  const int outpost = msg->outpost, platform = msg->platform;
  bool ok = !cfg_.combat() && sender.started && sender.hasState && !msg->destroyed && msg->damage > 0 &&
            msg->damage <= outpostRules_.maxHitDamage && outpost < outposts_.count() &&
            platform < int(outposts_.state(outpost).slots.size());
  ok = ok && outposts_.state(outpost).slots[size_t(platform)].box != 0 &&
       nowMs - sender.lastShotMs <= int64_t{outpostRules_.hitAfterShotSeconds} * 1000 &&
       outpostDistance(outpost, platform, sender.state.pos) <= outpostRules_.hitReach;
  if (ok && sender.outpostHitShotMs != sender.lastShotMs) {
    sender.outpostHitShotMs = sender.lastShotMs;
    sender.outpostHitsOnShot = 0;
  }
  if (!ok || ++sender.outpostHitsOnShot > outpostRules_.hitsPerShot) {
    ++refusedOutposts_;
    return;
  }
  // FUN_0051bcfd: the hit platform's city flags the shooter for its guns (A272)
  if (const int boxCity = outposts_.state(outpost).slots[size_t(platform)].box; boxCity >= 1 && boxCity <= 4)
    sender.outpostAttacked |= 1 << (boxCity - 1);
  applyOutpostDamage(outpost, platform, msg->damage, &sender, nowMs);
}

// FUN_004c39f0 (Player_OutpostGunFlags) for the server: in the gun zone of an outpost (FUN_0051d0d0 on the reported
// position, wrapping like the positions) and not in the capsule, the cities 1..4 at war with his home (economy) or that
// banned him (cityFlags) without their beacon in his inventory, plus the cities whose boxes he hit (outpostAttacked);
// otherwise none, and the attack flags are cleared - also by an accepted jump (FUN_00521e70). Bit c - 1 = city c.
int Server::outpostGunBits(Session& session, const SubState& state) {
  bool zone = false;
  if (!(state.flags & SubState::Capsule))
    for (int i = 0; i < outposts_.count() && !zone; ++i) {
      const Outpost& layout = outposts_.layout(i);
      const int64_t cx = layout.x + layout.sizeX / 2, cz = layout.z + layout.sizeZ / 2;
      zone = sarac::inOutpostGunZone(layout, double(cx + wrapDelta(wrapWorld(float(cx)), state.pos[0])),
                                     double(cz + wrapDelta(wrapWorld(float(cz)), state.pos[2])));
    }
  if (!zone || (state.flags & SubState::Teleported)) session.outpostAttacked = 0;
  if (!zone) return 0;
  int war = 0;
  const int home = session.player.city;
  if (home >= 1 && home <= 6 && economy_.loaded())
    for (int c = 1; c <= 4; ++c)
      if (c != home && economy_.city(home).war[size_t(c - 1)]) war |= 1 << (c - 1);
  const int banned = session.player.cityFlags & 0xF;
  int beacons = 0;
  if (war | banned) {  // Player_CarriesBeaconOf FUN_004bfc60 from the server's inventory
    Player player = game_.emptyPlayer(session.player.saracType);
    if (inv::apply(player, game_.catalog(), session.items)) beacons = cargo::beaconCityMask(player, game_.catalog());
  }
  return sarac::outpostGunCities(war, banned, beacons) | (session.outpostAttacked & 0xF);
}

void Server::applyOutpostDamage(int outpost, int platform, int damage, Session* shooter, int64_t nowMs) {
  OutpostState& st = outposts_.state(outpost);
  const int owner0 = st.owner;
  OutpostSlot lost;
  const bool gone = outposts_.addDamage(outpost, platform, damage, outpostRules_.maxBoxDamage, &lost);
  if (gone) {
    // the setter's income: offline (station 0) to his account in the database; online it is lost like the original
    if (!lost.station && lost.player && lost.income > 0) {
      const uint32_t setter = lost.player;
      const int32_t income = int32_t(std::min<int64_t>(lost.income, INT32_MAX));
      store("outpost income of player " + std::to_string(setter), Retry::Booking,
            [this, setter, income] { players_.addAccount(setter, income); });
    }
    if (owner0 && st.home && owner0 != st.home) setWar(st.home, owner0, false);  // cease-fire
  }
  // 0x8F at most every AlarmSeconds while the outpost has an owner
  if (st.owner && nowMs - st.alarmMs > int64_t{outpostRules_.alarmSeconds} * 1000) {
    st.alarmMs = nowMs;
    sendToAll(encode(OutpostAlarm{uint8_t(outpost)}));
  }
  const int dmg = std::clamp(st.slots[size_t(platform)].damage, 0, 255);
  sendToAll(encode(OutpostDamage{uint8_t(outpost), uint8_t(platform), uint8_t(gone ? 0 : dmg), gone,
                                 uint16_t(gone && shooter ? shooter->station : 0)}));
  if (gone && shooter) {  // FUN_004c3e40 at the destroyer
    bool expel = false;
    const int ev = outpostDestroyPoints(shooter->player.city, lost.box, st.home, &expel);
    addScore(*shooter, ev, 0, expel);
  }
  if (gone) outpostMissions(outpost);
  saveOutpost(outpost);
}

void Server::outpostMissions(int outpost) {
  OutpostState& st = outposts_.state(outpost);
  for (const OutpostMissionEvent& event :
       checkOutpostMissions(outposts_.boxes(outpost), st.home, st.recapture, st.conquest))
    if (event.city >= 1 && event.city <= 4)
      sendToAll(encode(OutpostMission{uint8_t(outpost), uint8_t(event.city), event.start}));
  outposts_.changed();
}

void Server::outpostPlayerChanged(Session& session) {
  if (cfg_.combat()) return;
  for (int i = 0; i < outposts_.count(); ++i) {
    bool changed = false;
    for (int k = 0; k < int(outposts_.state(i).slots.size()); ++k) {
      OutpostSlot& slot = outposts_.state(i).slots[size_t(k)];
      if (!slot.box || slot.player != session.player.index) continue;
      slot.playerCity = session.player.city;
      slot.rank = session.player.rank;
      changed = true;
      sendToAll(encode(OutpostPlayer{uint8_t(i), uint8_t(k), uint8_t(std::clamp(session.player.city, 0, 6)),
                                     uint8_t(std::clamp(session.player.rank, 0, 255))}));
    }
    if (changed) saveOutpost(i);
  }
}

// ---- A263: police boats ----

bool Server::policeNear(const int32_t pos[3], int city) const {
  int x = 0, z = 0, width = 0, depth = 0;
  if (!game_.cityArea(city, x, z, width, depth)) return false;
  const int64_t dx = wrapDelta(wrapWorld(float(x + width / 2)), pos[0]),
                dz = wrapDelta(wrapWorld(float(z + depth / 2)), pos[2]);
  const int64_t reach = policeRules_.reach;
  return std::abs(dx) <= width / 2 + reach && std::abs(dz) <= depth / 2 + reach;
}

void Server::savePoliceBoats() {
  if (police_.changes() == policeSaved_) return;
  store("police boats", Retry::NoRetry, [this] {  // not saved: the counter stays behind, saved again later
    savePolice(db_, police_);
    policeSaved_ = police_.changes();
  });
}

net::PoliceBoatState Server::policeState(int city, int boat, uint8_t kind) const {
  const PoliceRecord& record = police_.at(city, boat);
  PoliceBoatState boatState;
  boatState.kind = kind;
  boatState.city = uint8_t(city);
  boatState.boat = uint8_t(boat);
  boatState.state = uint8_t(std::clamp(record.state, 0, 4));
  boatState.target = record.target;
  for (int i = 0; i < 3; ++i) {
    boatState.pos[i] = record.pos[i];
    boatState.dir[i] = record.dir[i];
  }
  boatState.time = record.time;
  return boatState;
}

void Server::sendStateOf(Session& to, uint16_t st, int64_t nowMs) {
  const Session* subject = st && st != to.station ? station(st) : nullptr;
  if (!subject || !subject->hasState) return;
  if (auto it = to.sent.find(st); it != to.sent.end() && it->second.version == subject->stateVersion) return;
  Sightings out;
  out.subs.push_back({st, subject->state});
  to.sent[st] = {subject->stateVersion, nowMs};
  t_.send(to.conn, encode(out), Delivery::Reliable);
}

void Server::sendToObservers(int city, int boat, const std::vector<uint8_t>& msg, const Session* sender, bool withSender) {
  const uint32_t bit = 1u << ((city - 1) * 8 + boat);
  const uint16_t target = police_.at(city, boat).target;
  for (auto& [conn, observer] : sessions_) {
    if (!observer.loggedIn || !(observer.policeObserved & bit)) continue;
    if (!withSender && sender && observer.station == sender->station) continue;
    sendStateOf(observer, target, lastNowMs_);
    t_.send(observer.conn, msg, Delivery::Reliable);
  }
  if (withSender && sender && !(sender->policeObserved & bit))  // the attacker hears his own report like the original
    t_.send(sender->conn, msg, Delivery::Reliable);
}

// 0x27 / 0x9A: the stored state of each boat (with the attacked player's state
// first) and the asker observes them (the original: one city per station; OpenSARAC every city)
void Server::onPoliceRequest(Session& sender, const std::vector<uint8_t>& data) {
  auto msg = decodePoliceRequest(data);
  if (!msg || cfg_.combat()) {
    ++refusedPolice_;
    return;
  }
  for (int b = 0; b < 8; ++b) {
    if (!(msg->mask >> b & 1)) continue;
    sender.policeObserved |= 1u << ((msg->city - 1) * 8 + b);
    sendStateOf(sender, police_.at(msg->city, b).target, lastNowMs_);
    t_.send(sender.conn, encode(policeState(msg->city, b, 0)), Delivery::Reliable);
  }
}

// 0x29 (state 2, the record from the message, to the observers and the sender) / 0x2A
// the original server (state 3, target 0). Own (A263): the attacked player is the sender (the original client only
// reports its own player), the boat within Reach of its city and of the sender, not just destroyed (immunity), the
// time within TimeSlack of the server's; an end only from the player the boat attacks
void Server::onPoliceState(Session& sender, const std::vector<uint8_t>& data, int64_t nowMs) {
  auto msg = decodePoliceBoatState(data);
  if (!msg) return reject(sender, static_cast<int>(RejectReason::BadMessage), "malformed police state");
  PoliceRecord& record = police_.at(msg->city, msg->boat);
  const bool ok = !cfg_.combat() && sender.hasState && !sender.destroyed && msg->kind != 0 &&
                  policeNear(msg->pos, msg->city) && sumDistance(msg->pos, sender.state.pos) <= policeRules_.reach &&
                  (msg->kind == 1 ? !(record.state == 4 && nowMs - record.destroyedMs < policeRules_.immuneMs)
                                  : record.target == sender.station);
  if (!ok) {
    ++refusedPolice_;
    return;
  }
  const int bi = (msg->city - 1) * 8 + msg->boat;
  if (msg->kind == 2 && cfg_.runPolice && policeAggroSure(sender, bi)) {
    // A293: the client's attack rule surely holds (enemy, in the sector by the margin, low enough) - the
    // stop is refused, the boat goes on (state 2 to him again)
    ++policeStopsRefused_;
    ++refusedPolice_;
    t_.send(sender.conn, encode(policeState(msg->city, msg->boat, 0)), Delivery::Reliable);
    return;
  }
  if (msg->kind == 1 && cfg_.runPolice) startChase(sender, bi, msg->pos, msg->dir);
  record.state = msg->kind == 1 ? 2 : 3;
  record.target = msg->kind == 1 ? sender.station : 0;
  for (int i = 0; i < 3; ++i) {
    record.pos[i] = msg->pos[i];
    record.dir[i] = msg->dir[i];
  }
  record.time = nowMs;  // the server's clock (the client's time is not taken)
  police_.changed();
  sendToObservers(msg->city, msg->boat, encode(policeState(msg->city, msg->boat, msg->kind)), &sender, true);
}

// 0x2B
void Server::onPoliceLeave(Session& sender, const std::vector<uint8_t>& data) {
  auto msg = decodePoliceLeave(data);
  if (!msg) return reject(sender, static_cast<int>(RejectReason::BadMessage), "malformed police leave");
  sender.policeObserved &= ~(1u << ((msg->city - 1) * 8 + msg->boat));
}

// 0x39 (<= 0x82) / 0x98 (<= 0x2D, each mine once per boat): the damage adds up
// to MaxMaatDamage -> state 4, 0x3A to all (0x80 for a mine), 15 s no damage. Own (A263): a hit needs an own shot not
// long ago (HitsPerShot per shot) and the shooter near the boat's city; a mine report names a blast of the server's
// mines of the last BlastSeconds within BlastReach of the reporter, the damage is the server's (band of the blast);
// the points of FUN_004c3a80 come from the server (the original shooter's client: only for direct hits)
void Server::onPoliceDamage(Session& sender, const std::vector<uint8_t>& data, int64_t nowMs) {
  auto msg = decodePoliceDamage(data);
  if (!msg) return reject(sender, static_cast<int>(RejectReason::BadMessage), "malformed police damage");
  auto refuse = [&] { ++refusedPolice_; };
  if (cfg_.combat() || !sender.hasState || !policeNear(sender.state.pos, msg->city)) return refuse();
  PoliceRecord& record = police_.at(msg->city, msg->boat);
  int damage = 0;
  if (!msg->mine) {
    if (msg->damage == 0 || msg->damage > policeRules_.maxHitDamage ||
        nowMs - sender.lastShotMs > int64_t{policeRules_.hitAfterShotSeconds} * 1000)
      return refuse();
    if (sender.policeHitShotMs != sender.lastShotMs) {
      sender.policeHitShotMs = sender.lastShotMs;
      sender.policeHitsOnShot = 0;
    }
    if (++sender.policeHitsOnShot > policeRules_.hitsPerShot) return refuse();
    damage = msg->damage;
    sender.policeAttacker |= uint8_t(1u << (msg->city - 1));  // FUN_004c39a0(city, 1) - hits other than mines
  } else {
    auto blast = std::find_if(blasts_.begin(), blasts_.end(), [&](const Blast& x) { return x.id == msg->mineId; });
    if (blast == blasts_.end() || sumDistance(blast->pos, sender.state.pos) > policeRules_.blastReach ||
        std::find(record.mines.begin(), record.mines.end(), msg->mineId) != record.mines.end())
      return refuse();
    record.mines.push_back(msg->mineId);
    // the band is 0..2 (decodePoliceDamage): the shared bands of a blast (game/blast_rules.h)
    damage = std::min(blast_rules::share(blast->damage, msg->band), policeRules_.maxMineDamage);
    if (damage <= 0) return;
  }
  if (police_.addDamage(msg->city, msg->boat, damage, policeRules_.maxDamage, policeRules_.immuneMs, nowMs)) {
    ++policeKills_;
    sendToAll(encode(PoliceDestroyed{msg->city, msg->boat, msg->mine, sender.station, nowMs}));
    if (!msg->mine) {  // FUN_004a5030 -> FUN_004c3a80 at the shooter
      const int home = sender.player.city;
      const bool banned = (sender.player.cityFlags >> (msg->city - 1)) & 1;
      const bool war = home >= 1 && home <= 4 && economy_.loaded() && economy_.city(home).war[size_t(msg->city - 1)];
      bool expel = false;
      const int ev = sarac::policeKillPoints(home, msg->city, {.atWar = war, .banned = banned}, &expel);
      addScore(sender, ev, 0, expel);
    }
  }
  savePoliceBoats();
}

// the original server (destroyed / left): the boats attacking him return (state 3) from where his last escort
// entry had them, to their observers as 0x2A
void Server::freePolice(Session& session, int64_t nowMs) {
  if (cfg_.combat() || !session.station) return;
  for (int city = 1; city <= 4; ++city)
    for (int b = 0; b < 8; ++b) {
      PoliceRecord& record = police_.at(city, b);
      if (record.target != session.station) continue;
      record.target = 0;
      record.state = 3;
      record.time = nowMs;
      police_.changed();
      sendToObservers(city, b, encode(policeState(city, b, 2)), &session, false);
    }
}

// own (A263): stepInfo 0x40 only for boats the server knows attack the reporter; they move the record
void Server::filterEscorts(Session& session, SubState& state, int64_t nowMs) {
  const size_t n0 = state.escorts.size();
  std::erase_if(state.escorts, [&](const PoliceEscort& escort) {
    const PoliceRecord& record = police_.at(escort.city, escort.boat);
    return cfg_.combat() || record.state != 2 || record.target != session.station ||
           !policeNear(escort.pos, escort.city);
  });
  if (state.escorts.size() != n0) ++correctedEscorts_;
  for (PoliceEscort& escort : state.escorts) {
    PoliceRecord& record = police_.at(escort.city, escort.boat);
    // A289: the path within the client's attack movement since the boat's last place (the attack start
    // 0x29 or the last escort entry), on the server's clock
    if (cfg_.checkEscorts &&
        escortBound(record.pos, nowMs - record.time, escort.pos,
                    EscortTolerance{cfg_.escortTolerancePercent, cfg_.escortSlackCm, cfg_.escortLiftCm}))
      ++correctedEscortPaths_;
    for (int i = 0; i < 3; ++i) {
      record.pos[i] = escort.pos[i];
      record.dir[i] = escort.dir[i];
    }
    record.time = nowMs;
    escort.time = nowMs;
  }
}

}  // namespace sarac::server
