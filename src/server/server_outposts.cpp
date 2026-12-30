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

int64_t Server::outpostDistance(int i, int k, const int32_t pos[3]) const {
  const OutpostPart& p = outposts_.layout(i).platforms[size_t(k)];
  return std::abs(int64_t{wrapDelta(wrapWorld(float(p.x)), pos[0])}) +
         std::abs(int64_t{wrapDelta(wrapWorld(float(p.z)), pos[2])});
}

bool Server::nearOutpost(const Session& s, int i) const {
  if (!s.hasState) return false;
  const Outpost& o = outposts_.layout(i);
  const int64_t r = outpostRules_.tradeReach;
  // the rectangle (FUN_0051ca80) grown by TradeReach, wrapping like the positions
  const int64_t dx = wrapDelta(wrapWorld(float(o.x + o.sizeX / 2)), s.state.pos[0]);
  const int64_t dz = wrapDelta(wrapWorld(float(o.z + o.sizeZ / 2)), s.state.pos[2]);
  return std::abs(dx) <= o.sizeX / 2 + r && std::abs(dz) <= o.sizeZ / 2 + r;
}

void Server::saveOutpost(int i) {
  try {
    saveOutposts(db_, outposts_, i);
  } catch (const db::Error&) {
    // kept in memory, written with the next change
  }
}

bool Server::setWar(int a, int b, bool war) {
  if (a < 1 || a > 4 || b < 1 || b > 4 || a == b || !economy_.loaded()) return false;
  economy_.city(a).war[size_t(b - 1)] = war;
  economy_.city(b).war[size_t(a - 1)] = war;
  economy_.changed();
  saveEconomy();
  sendToAll(encode(warFlags()));  // 0x26 (0x27 bytes) to all
  return true;
}

net::OutpostInfo Server::outpostInfo(int i) const {
  const OutpostState& st = outposts_.state(i);
  OutpostInfo m;
  m.outpost = uint8_t(i);
  m.owner = uint8_t(std::clamp(st.owner, 0, 6));
  m.home = uint8_t(std::clamp(st.home, 0, 6));
  for (const OutpostSlot& k : st.slots) {
    if (m.platforms.size() >= kOutpostPlatforms) break;
    m.platforms.push_back({uint8_t(std::clamp(k.box, 0, 6)), uint8_t(std::clamp(k.damage, 0, 255)),
                           uint8_t(std::clamp(k.playerCity, 0, 6)), uint8_t(std::clamp(k.rank, 0, 255)), k.name});
  }
  return m;
}

void Server::sendOutposts(Session& s) {
  for (int i = 0; i < outposts_.count(); ++i) t_.send(s.conn, encode(outpostInfo(i)), Delivery::Reliable);
  sendOutpostMissions(s);
}

// the original server: every running recapture and conquest mission as 0x73
void Server::sendOutpostMissions(Session& s) {
  if (cfg_.combat()) return;
  for (int i = 0; i < outposts_.count(); ++i)
    for (int c : {outposts_.state(i).recapture, outposts_.state(i).conquest})
      if (c >= 1 && c <= 4) t_.send(s.conn, encode(OutpostMission{uint8_t(i), uint8_t(c), true}), Delivery::Reliable);
}

// the original server: 0x41 of that outpost to the asker (the original client never asks)
void Server::onOutpostInfo(Session& s, const std::vector<uint8_t>& data) {
  auto m = decodeOutpostInfo(data);
  if (!m || !m->request || cfg_.combat() || m->outpost >= outposts_.count()) {
    ++refusedOutposts_;
    return;
  }
  t_.send(s.conn, encode(outpostInfo(m->outpost)), Delivery::Reliable);
}

// 0x42: a free platform -> the launch to all (the launcher's client fires, the others
// fly a copy), else 0x43 to the launcher. Own (A262): the CITY_<city>_CONTROL_BOX in the server's inventory (taken
// with its damage), the platform within BoxReach of the launcher. 0x44: a free platform
// -> AddRSBox with the setter's index, station, city, rank and name, 0x44 to all; owner != home -> war between them;
// missions; saved. Else 0x45 (the box is lost, like the original client). Own: only a box this player launched to this
// platform within BoxFlightSeconds, its damage from the server's device; the points of FUN_004a5ea0 from the server.
void Server::onOutpostBox(Session& s, const std::vector<uint8_t>& data, int64_t nowMs) {
  auto m = decodeOutpostBox(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed outpost box");
  auto refuse = [&] {
    ++refusedOutposts_;
    OutpostBox a = *m;
    a.refused = true;
    a.station = s.station;
    t_.send(s.conn, encode(a), Delivery::Reliable);
  };
  const int i = m->outpost, k = m->platform, city = m->city;
  if (cfg_.combat() || !s.started || !s.hasState || m->refused || i >= outposts_.count() ||
      k >= int(outposts_.state(i).slots.size()))
    return refuse();
  const int64_t flightMs = int64_t{outpostRules_.boxFlightSeconds} * 1000;
  std::erase_if(s.outpostFlights, [&](const Session::OutpostFlight& f) { return nowMs - f.ms > flightMs; });
  OutpostSlot& slot = outposts_.state(i).slots[size_t(k)];
  if (m->stage == 0) {
    if (slot.box != 0 || outpostDistance(i, k, s.state.pos) > outpostRules_.boxReach) return refuse();
    const std::string key = "CITY_" + std::to_string(city) + "_CONTROL_BOX";
    auto it = std::find_if(s.items.begin(), s.items.end(), [&](const inv::Item& e) {
      const CatalogItem* c = game_.catalog().find(e.id);
      return c && c->keyword == key;
    });
    if (it == s.items.end()) return refuse();
    s.outpostFlights.push_back({i, k, city, std::clamp(it->damage / 10000, 0, 255), nowMs});  //
    s.items.erase(it);
    saveCargo(s);
    OutpostBox a = *m;
    a.station = s.station;
    a.damage = uint8_t(s.outpostFlights.back().damage);
    a.name.clear();
    sendToAll(encode(a));  // the original server: the launcher too
    return;
  }
  auto f = std::find_if(s.outpostFlights.begin(), s.outpostFlights.end(), [&](const Session::OutpostFlight& b) {
    return b.outpost == i && b.platform == k && b.city == city;
  });
  if (f == s.outpostFlights.end()) return refuse();
  const int damage = f->damage;
  s.outpostFlights.erase(f);
  if (slot.box != 0) return refuse();  // 0x45: the box is lost
  OutpostState& st = outposts_.state(i);
  // FUN_004a5ea0 at the setter: own city's box -> 0x12 / 0x19 at the home, 0x10 / 0x18 elsewhere (missions before)
  const int ev = outpostPlacePoints(s.player.city, city, st.home, st.recapture != 0, st.conquest != 0);
  outposts_.addBox(i, k, city, damage, s.player.index, s.station, s.player.city, s.player.rank, s.player.name);
  if (st.owner && st.home && st.owner != st.home) setWar(st.home, st.owner, true);
  OutpostBox a = *m;
  a.station = s.station;
  a.damage = uint8_t(damage);
  a.playerCity = uint8_t(std::clamp(s.player.city, 0, 6));
  a.rank = uint8_t(std::clamp(s.player.rank, 0, 255));
  a.name = s.player.name.substr(0, 32);
  sendToAll(encode(a));
  if (ev >= 0) addScore(s, ev, 0, false);
  outpostMissions(i);
  saveOutpost(i);
}

// 0x46 (GetDamage <= 0x82). Own (A262): a box on the platform, an own shot not
// long ago, the platform within HitReach, at most HitsPerShot reports per shot.
void Server::onOutpostDamage(Session& s, const std::vector<uint8_t>& data, int64_t nowMs) {
  auto m = decodeOutpostDamage(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed outpost damage");
  const int i = m->outpost, k = m->platform;
  bool ok = !cfg_.combat() && s.started && s.hasState && !m->destroyed && m->damage > 0 &&
            m->damage <= outpostRules_.maxHitDamage && i < outposts_.count() &&
            k < int(outposts_.state(i).slots.size());
  ok = ok && outposts_.state(i).slots[size_t(k)].box != 0 &&
       nowMs - s.lastShotMs <= int64_t{outpostRules_.hitAfterShotSeconds} * 1000 &&
       outpostDistance(i, k, s.state.pos) <= outpostRules_.hitReach;
  if (ok && s.outpostHitShotMs != s.lastShotMs) {
    s.outpostHitShotMs = s.lastShotMs;
    s.outpostHitsOnShot = 0;
  }
  if (!ok || ++s.outpostHitsOnShot > outpostRules_.hitsPerShot) {
    ++refusedOutposts_;
    return;
  }
  // FUN_0051bcfd: the hit platform's city flags the shooter for its guns (A272)
  if (const int c = outposts_.state(i).slots[size_t(k)].box; c >= 1 && c <= 4) s.outpostAttacked |= 1 << (c - 1);
  applyOutpostDamage(i, k, m->damage, &s, nowMs);
}

// FUN_004c39f0 (Player_OutpostGunFlags) for the server: in the gun zone of an outpost (FUN_0051d0d0 on the reported
// position, wrapping like the positions) and not in the capsule, the cities 1..4 at war with his home (economy) or that
// banned him (cityFlags) without their beacon in his inventory, plus the cities whose boxes he hit (outpostAttacked);
// otherwise none, and the attack flags are cleared - also by an accepted jump (FUN_00521e70). Bit c - 1 = city c.
int Server::outpostGunBits(Session& s, const SubState& m) {
  bool zone = false;
  if (!(m.flags & SubState::Capsule))
    for (int i = 0; i < outposts_.count() && !zone; ++i) {
      const Outpost& o = outposts_.layout(i);
      const int64_t cx = o.x + o.sizeX / 2, cz = o.z + o.sizeZ / 2;
      zone = sarac::inOutpostGunZone(o, double(cx + wrapDelta(wrapWorld(float(cx)), m.pos[0])),
                                     double(cz + wrapDelta(wrapWorld(float(cz)), m.pos[2])));
    }
  if (!zone || (m.flags & SubState::Teleported)) s.outpostAttacked = 0;
  if (!zone) return 0;
  int war = 0;
  const int home = s.player.city;
  if (home >= 1 && home <= 6 && economy_.loaded())
    for (int c = 1; c <= 4; ++c)
      if (c != home && economy_.city(home).war[size_t(c - 1)]) war |= 1 << (c - 1);
  const int banned = s.player.cityFlags & 0xF;
  int beacons = 0;
  if (war | banned) {  // Player_CarriesBeaconOf FUN_004bfc60 from the server's inventory
    Player p = game_.emptyPlayer(s.player.saracType);
    if (inv::apply(p, game_.catalog(), s.items)) beacons = cargo::beaconCityMask(p, game_.catalog());
  }
  return sarac::outpostGunCities(war, banned, beacons) | (s.outpostAttacked & 0xF);
}

void Server::applyOutpostDamage(int i, int k, int damage, Session* shooter, int64_t nowMs) {
  OutpostState& st = outposts_.state(i);
  const int owner0 = st.owner;
  OutpostSlot lost;
  const bool gone = outposts_.addDamage(i, k, damage, outpostRules_.maxBoxDamage, &lost);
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
    sendToAll(encode(OutpostAlarm{uint8_t(i)}));
  }
  const int dmg = std::clamp(st.slots[size_t(k)].damage, 0, 255);
  sendToAll(encode(OutpostDamage{uint8_t(i), uint8_t(k), uint8_t(gone ? 0 : dmg), gone,
                                 uint16_t(gone && shooter ? shooter->station : 0)}));
  if (gone && shooter) {  // FUN_004c3e40 at the destroyer
    bool expel = false;
    const int ev = outpostDestroyPoints(shooter->player.city, lost.box, st.home, &expel);
    addScore(*shooter, ev, 0, expel);
  }
  if (gone) outpostMissions(i);
  saveOutpost(i);
}

void Server::outpostMissions(int i) {
  OutpostState& st = outposts_.state(i);
  for (const OutpostMissionEvent& e : checkOutpostMissions(outposts_.boxes(i), st.home, st.recapture, st.conquest))
    if (e.city >= 1 && e.city <= 4) sendToAll(encode(OutpostMission{uint8_t(i), uint8_t(e.city), e.start}));
  outposts_.changed();
}

void Server::outpostPlayerChanged(Session& s) {
  if (cfg_.combat()) return;
  for (int i = 0; i < outposts_.count(); ++i) {
    bool changed = false;
    for (int k = 0; k < int(outposts_.state(i).slots.size()); ++k) {
      OutpostSlot& slot = outposts_.state(i).slots[size_t(k)];
      if (!slot.box || slot.player != s.player.index) continue;
      slot.playerCity = s.player.city;
      slot.rank = s.player.rank;
      changed = true;
      sendToAll(encode(OutpostPlayer{uint8_t(i), uint8_t(k), uint8_t(std::clamp(s.player.city, 0, 6)),
                                     uint8_t(std::clamp(s.player.rank, 0, 255))}));
    }
    if (changed) saveOutpost(i);
  }
}

// ---- A263: police boats ----

bool Server::policeNear(const int32_t pos[3], int city) const {
  int x = 0, z = 0, w = 0, d = 0;
  if (!game_.cityArea(city, x, z, w, d)) return false;
  const int64_t dx = wrapDelta(wrapWorld(float(x + w / 2)), pos[0]), dz = wrapDelta(wrapWorld(float(z + d / 2)), pos[2]);
  const int64_t r = policeRules_.reach;
  return std::abs(dx) <= w / 2 + r && std::abs(dz) <= d / 2 + r;
}

void Server::savePoliceBoats() {
  if (police_.changes() == policeSaved_) return;
  store("police boats", Retry::NoRetry, [this] {  // not saved: the counter stays behind, saved again later
    savePolice(db_, police_);
    policeSaved_ = police_.changes();
  });
}

net::PoliceBoatState Server::policeState(int city, int boat, uint8_t kind) const {
  const PoliceRecord& r = police_.at(city, boat);
  PoliceBoatState m;
  m.kind = kind;
  m.city = uint8_t(city);
  m.boat = uint8_t(boat);
  m.state = uint8_t(std::clamp(r.state, 0, 4));
  m.target = r.target;
  for (int i = 0; i < 3; ++i) {
    m.pos[i] = r.pos[i];
    m.dir[i] = r.dir[i];
  }
  m.time = r.time;
  return m;
}

void Server::sendStateOf(Session& to, uint16_t st, int64_t nowMs) {
  const Session* o = st && st != to.station ? station(st) : nullptr;
  if (!o || !o->hasState) return;
  if (auto it = to.sent.find(st); it != to.sent.end() && it->second.version == o->stateVersion) return;
  Sightings out;
  out.subs.push_back({st, o->state});
  to.sent[st] = {o->stateVersion, nowMs};
  t_.send(to.conn, encode(out), Delivery::Reliable);
}

void Server::sendToObservers(int city, int boat, const std::vector<uint8_t>& msg, const Session* sender, bool withSender) {
  const uint32_t bit = 1u << ((city - 1) * 8 + boat);
  const uint16_t target = police_.at(city, boat).target;
  for (auto& [c, o] : sessions_) {
    if (!o.loggedIn || !(o.policeObserved & bit)) continue;
    if (!withSender && sender && o.station == sender->station) continue;
    sendStateOf(o, target, lastNowMs_);
    t_.send(o.conn, msg, Delivery::Reliable);
  }
  if (withSender && sender && !(sender->policeObserved & bit))  // the attacker hears his own report like the original
    t_.send(sender->conn, msg, Delivery::Reliable);
}

// 0x27 / 0x9A: the stored state of each boat (with the attacked player's state
// first) and the asker observes them (the original: one city per station; OpenSARAC every city)
void Server::onPoliceRequest(Session& s, const std::vector<uint8_t>& data) {
  auto m = decodePoliceRequest(data);
  if (!m || cfg_.combat()) {
    ++refusedPolice_;
    return;
  }
  for (int b = 0; b < 8; ++b) {
    if (!(m->mask >> b & 1)) continue;
    s.policeObserved |= 1u << ((m->city - 1) * 8 + b);
    sendStateOf(s, police_.at(m->city, b).target, lastNowMs_);
    t_.send(s.conn, encode(policeState(m->city, b, 0)), Delivery::Reliable);
  }
}

// 0x29 (state 2, the record from the message, to the observers and the sender) / 0x2A
// the original server (state 3, target 0). Own (A263): the attacked player is the sender (the original client only
// reports its own player), the boat within Reach of its city and of the sender, not just destroyed (immunity), the
// time within TimeSlack of the server's; an end only from the player the boat attacks
void Server::onPoliceState(Session& s, const std::vector<uint8_t>& data, int64_t nowMs) {
  auto m = decodePoliceBoatState(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed police state");
  PoliceRecord& r = police_.at(m->city, m->boat);
  const bool ok = !cfg_.combat() && s.hasState && !s.destroyed && m->kind != 0 && policeNear(m->pos, m->city) &&
                  sumDistance(m->pos, s.state.pos) <= policeRules_.reach &&
                  (m->kind == 1 ? !(r.state == 4 && nowMs - r.destroyedMs < policeRules_.immuneMs)
                                : r.target == s.station);
  if (!ok) {
    ++refusedPolice_;
    return;
  }
  const int bi = (m->city - 1) * 8 + m->boat;
  if (m->kind == 2 && cfg_.runPolice && policeAggroSure(s, bi)) {
    // A293: the client's attack rule surely holds (enemy, in the sector by the margin, low enough) - the
    // stop is refused, the boat goes on (state 2 to him again)
    ++policeStopsRefused_;
    ++refusedPolice_;
    t_.send(s.conn, encode(policeState(m->city, m->boat, 0)), Delivery::Reliable);
    return;
  }
  if (m->kind == 1 && cfg_.runPolice) startChase(s, bi, m->pos, m->dir);
  r.state = m->kind == 1 ? 2 : 3;
  r.target = m->kind == 1 ? s.station : 0;
  for (int i = 0; i < 3; ++i) {
    r.pos[i] = m->pos[i];
    r.dir[i] = m->dir[i];
  }
  r.time = nowMs;  // the server's clock (the client's time is not taken)
  police_.changed();
  sendToObservers(m->city, m->boat, encode(policeState(m->city, m->boat, m->kind)), &s, true);
}

// 0x2B
void Server::onPoliceLeave(Session& s, const std::vector<uint8_t>& data) {
  auto m = decodePoliceLeave(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed police leave");
  s.policeObserved &= ~(1u << ((m->city - 1) * 8 + m->boat));
}

// 0x39 (<= 0x82) / 0x98 (<= 0x2D, each mine once per boat): the damage adds up
// to MaxMaatDamage -> state 4, 0x3A to all (0x80 for a mine), 15 s no damage. Own (A263): a hit needs an own shot not
// long ago (HitsPerShot per shot) and the shooter near the boat's city; a mine report names a blast of the server's
// mines of the last BlastSeconds within BlastReach of the reporter, the damage is the server's (band of the blast);
// the points of FUN_004c3a80 come from the server (the original shooter's client: only for direct hits)
void Server::onPoliceDamage(Session& s, const std::vector<uint8_t>& data, int64_t nowMs) {
  auto m = decodePoliceDamage(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed police damage");
  auto refuse = [&] { ++refusedPolice_; };
  if (cfg_.combat() || !s.hasState || !policeNear(s.state.pos, m->city)) return refuse();
  PoliceRecord& r = police_.at(m->city, m->boat);
  int damage = 0;
  if (!m->mine) {
    if (m->damage == 0 || m->damage > policeRules_.maxHitDamage ||
        nowMs - s.lastShotMs > int64_t{policeRules_.hitAfterShotSeconds} * 1000)
      return refuse();
    if (s.policeHitShotMs != s.lastShotMs) {
      s.policeHitShotMs = s.lastShotMs;
      s.policeHitsOnShot = 0;
    }
    if (++s.policeHitsOnShot > policeRules_.hitsPerShot) return refuse();
    damage = m->damage;
    s.policeAttacker |= uint8_t(1u << (m->city - 1));  // FUN_004c39a0(city, 1) - hits other than mines
  } else {
    auto b = std::find_if(blasts_.begin(), blasts_.end(), [&](const Blast& x) { return x.id == m->mineId; });
    if (b == blasts_.end() || sumDistance(b->pos, s.state.pos) > policeRules_.blastReach ||
        std::find(r.mines.begin(), r.mines.end(), m->mineId) != r.mines.end())
      return refuse();
    r.mines.push_back(m->mineId);
    // the band is 0..2 (decodePoliceDamage): the shared bands of a blast (game/blast_rules.h)
    damage = std::min(blast_rules::share(b->damage, m->band), policeRules_.maxMineDamage);
    if (damage <= 0) return;
  }
  if (police_.addDamage(m->city, m->boat, damage, policeRules_.maxDamage, policeRules_.immuneMs, nowMs)) {
    ++policeKills_;
    sendToAll(encode(PoliceDestroyed{m->city, m->boat, m->mine, s.station, nowMs}));
    if (!m->mine) {  // FUN_004a5030 -> FUN_004c3a80 at the shooter
      const int home = s.player.city;
      const bool banned = (s.player.cityFlags >> (m->city - 1)) & 1;
      const bool war = home >= 1 && home <= 4 && economy_.loaded() && economy_.city(home).war[size_t(m->city - 1)];
      bool expel = false;
      const int ev = sarac::policeKillPoints(home, m->city, banned, war, &expel);
      addScore(s, ev, 0, expel);
    }
  }
  savePoliceBoats();
}

// the original server (destroyed / left): the boats attacking him return (state 3) from where his last escort
// entry had them, to their observers as 0x2A
void Server::freePolice(Session& s, int64_t nowMs) {
  if (cfg_.combat() || !s.station) return;
  for (int city = 1; city <= 4; ++city)
    for (int b = 0; b < 8; ++b) {
      PoliceRecord& r = police_.at(city, b);
      if (r.target != s.station) continue;
      r.target = 0;
      r.state = 3;
      r.time = nowMs;
      police_.changed();
      sendToObservers(city, b, encode(policeState(city, b, 2)), &s, false);
    }
}

// own (A263): stepInfo 0x40 only for boats the server knows attack the reporter; they move the record
void Server::filterEscorts(Session& s, SubState& m, int64_t nowMs) {
  const size_t n0 = m.escorts.size();
  std::erase_if(m.escorts, [&](const PoliceEscort& e) {
    const PoliceRecord& r = police_.at(e.city, e.boat);
    return cfg_.combat() || r.state != 2 || r.target != s.station || !policeNear(e.pos, e.city);
  });
  if (m.escorts.size() != n0) ++correctedEscorts_;
  for (PoliceEscort& e : m.escorts) {
    PoliceRecord& r = police_.at(e.city, e.boat);
    // A289: the path within the client's attack movement since the boat's last place (the attack start
    // 0x29 or the last escort entry), on the server's clock
    if (cfg_.checkEscorts &&
        escortBound(r.pos, nowMs - r.time, e.pos,
                    EscortTolerance{cfg_.escortTolerancePercent, cfg_.escortSlackCm, cfg_.escortLiftCm}))
      ++correctedEscortPaths_;
    for (int i = 0; i < 3; ++i) {
      r.pos[i] = e.pos[i];
      r.dir[i] = e.dir[i];
    }
    r.time = nowMs;
    e.time = nowMs;
  }
}

}  // namespace sarac::server
