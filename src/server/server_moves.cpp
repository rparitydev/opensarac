// The server: movement reports: limits, the movement and jump checks, sub states.
#include "opensarac_version.h"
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

// the original server: at most one report per 250 ms, older time stamps dropped, then the answer
// A276: back at sea - the original clears with exit code 2 (the original server case 2); here with
// the first position report after the city (the client reports only at sea), saved in CurrentCity
void Server::leftCity(Session& s) {
  s.inCity = 0;
  if (s.player.currentCity == 0) return;
  s.player.currentCity = 0;
  try {
    players_.update(s.player);
  } catch (const db::Error&) {
  }
}

// with the nearby stations. Own (A208): reports from the future and implausible moves are refused and
// answered with a Correction carrying the last accepted state.
// A282: a report against the client's own movement model (game/move_rules.h). Speeds: FUN_004bc190 for the
// server's copy of ship and cargo (its damage is at most the client's, so its engines are at least as good), x1.5 with
// an afterburner artifact installed; checked from the newest report at least MoveWindowMs old (or the oldest kept) with
// MoveTolerancePercent, MoveSlackCm and MovePushCm (one collision push). Not while towing / towed (the tow rule), docked
// or jumping. Position: not below the seabed (GroundSlackCm), not above the surface (FUN_004bc140: sea + 29500), the
// centre not inside a static object for two reports in a row (one may graze it, measured in moveHonest).
int Server::moveVerdict(Session& s, const net::SubState& m, int64_t nowMs) {
  const float x = float(m.pos[0]), y = float(m.pos[1]), z = float(m.pos[2]);
  if (y < game_.groundHeight(x, z) - float(cfg_.groundSlackCm)) return 2;
  if (y > game_.seaLevel() + 29500.0f + float(cfg_.groundSlackCm)) return 2;
  if (m.flags & SubState::Teleported) return 0;
  if (game_.insideObjectNet(x, y, z) && s.insideRun >= 1 && !s.dockedWith) return 3;
  const bool tow = s.towing || s.towedBy || nowMs - s.towEndedMs < cfg_.towReportSlackMs + 1000 ||
                   nowMs - s.towedSinceMs < cfg_.towReportSlackMs + 1000;
  if (tow || s.dockedWith || s.moveHist.empty()) return 0;
  const int cls = m.shipType;
  if (cls < 0 || cls >= int(game_.classes().size())) return 0;
  moveLimits(s, cls, nowMs);
  const Session::MovePoint* a = &s.moveHist.front();
  for (const Session::MovePoint& h : s.moveHist)
    if (h.t <= m.netTime - cfg_.moveWindowMs) a = &h;
  const move::Tolerance tol{cfg_.moveTolerancePercent, cfg_.moveSlackCm + cfg_.movePushCm};
  const double dx = wrapDelta(a->pos[0], m.pos[0]), dz = wrapDelta(a->pos[2], m.pos[2]);
  const double dy = double(m.pos[1]) - a->pos[1];
  return move::plausible(dx, dy, dz, m.netTime - a->t, s.moveVmax, s.moveVert, tol) ? 0 : 1;
}

// A289: the launch values of an entry from the server's inventory of the station (weapons::baseShot of
// the cartridge type with upgrade 2 = range / max speed of any installed launcher of it, upgrade 4 = guided); a type 1
// started by a tower the server fired: the tower's best values (FUN_00515a70: upgrade bit 4 -> 9000 / 40000, bit
// 0x10 guided)
WeaponLimits Server::weaponLimits(const Session& s, uint8_t type, bool tower) const {
  return weaponLimitsOf(s.items, game_.catalog(), type, tower);
}

void Server::weaponFlights(Session& s, net::SubState& m, int64_t nowMs) {
  const ShipInfo* si = mines_.ship(m.shipType);
  const int radius = si ? si->radius : 1000;
  const int vv[3] = {m.vel[0], m.vel[1], m.vel[2]};
  const int subSpeed = netSpeed(vv);
  const WeaponTolerance tol{cfg_.weaponLaunchSlackCm, cfg_.weaponLaunchMs, cfg_.weaponPosSlackCm,
                            cfg_.weaponSpeedSlack,    cfg_.weaponTurnSlackMrad, cfg_.weaponRangeSlackCm,
                            cfg_.weaponHoldSlackMs};
  if (m.flags & SubState::Teleported) s.weaponTracks.clear();
  std::erase_if(s.towerLaunches, [&](int64_t t) { return nowMs - t > cfg_.weaponTowerMs; });
  std::map<uint8_t, WeaponTrack> next;
  const size_t n0 = m.weapons.size();
  std::erase_if(m.weapons, [&](WeaponEntry& e) {
    auto it = s.weaponTracks.find(e.id);
    WeaponVerdict v;
    WeaponTrack tr;
    if (it != s.weaponTracks.end() && (it->second.type == e.type || (it->second.type == 0x0E && e.type == 0x0F))) {
      tr = it->second;
      v = weaponStep(tr, e, m.pos, radius, subSpeed, m.netTime, tol);
    } else {
      bool tower = false;
      WeaponLimits lim = weaponLimits(s, e.type, false);
      v = weaponLaunch(e, m.pos, radius, subSpeed, m.netTime, lim, tol, false, tr);
      if (v == WeaponVerdict::Launch && e.type == 1) {  // a tower the server fired at this station (TowerFire)
        const auto shots = std::count_if(s.towerShots.begin(), s.towerShots.end(), [&](const Session::TowerShot& t) {
          return nowMs - t.ms <= cfg_.weaponTowerMs;
        });
        if (int64_t(s.towerLaunches.size()) < shots) {
          tower = true;
          v = weaponLaunch(e, m.pos, radius, subSpeed, m.netTime, weaponLimits(s, e.type, true), tol, true, tr);
        }
      }
      if (v == WeaponVerdict::Ok && tower) s.towerLaunches.push_back(nowMs);
    }
    if (v != WeaponVerdict::Ok) {
      ++weaponVerdicts_[size_t(v)];
      return true;
    }
    e.maxSpeed = static_cast<uint16_t>(std::min<int>(e.maxSpeed, tr.lim.maxSpeed));  // the receivers' dead reckoning
    next[e.id] = tr;
    return false;
  });
  refusedWeaponFlights_ += static_cast<int>(n0 - m.weapons.size());
  s.weaponTracks.swap(next);
}

std::vector<RamTrace> Server::ramTraces(const Session& s) const {
  std::vector<RamTrace> out;
  for (const Session::MovePoint& h : s.moveHist) out.push_back({h.pos, h.vel, h.t});
  return out;
}

// the ship's speeds from the server's copy (afterburner artifact, plates / ducts, engine damage), at most once a second
void Server::moveLimits(Session& s, int cls, int64_t nowMs) {
  if (cls == s.moveClass && nowMs - s.moveLimitsMs < 1000) return;
  Player& p = s.limitsPlayer;  // also the ducts of the noise
  if (!game_.playerOf(cls, s.items, s.ship, p)) p = game_.emptyPlayer(cls);
  const bool ab = inv::artifactInstalled(s.items, game_.catalog(), CatalogItem::Artifact::Afterburner);
  const ShipClass& sc = game_.classes()[size_t(cls)];
  move::maxSpeeds(sc, p, game_.catalog(), ab, s.moveFwd, s.moveRev);
  s.moveVmax = std::max(s.moveFwd, s.moveRev);
  s.moveVert = move::maxVertSpeed(sc);
  s.moveClass = cls;
  s.moveLimitsMs = nowMs;
}

// A286: the reported throttle against the way the SARAC went - the client's speed integration with the
// higher throttle of two reports (move::SpeedBound) gives the farthest way; farther over MoveWindowMs (with the
// movement check's tolerance and push slack) = the throttle was reported too low. Not with a jump, towing or docked.
bool Server::throttleSuspect(Session& s, const net::SubState& m, int64_t nowMs) {
  const int cls = m.shipType;
  if (!s.hasState || (m.flags & SubState::Teleported) || cls < 0 || cls >= int(game_.classes().size())) {
    s.speedBound.reset();
    return false;
  }
  moveLimits(s, cls, nowMs);
  s.speedBound.step(m.netTime - s.state.netTime, s.state.throttlePct, m.throttlePct, s.moveFwd, s.moveRev);
  const bool tow = s.towing || s.towedBy || nowMs - s.towEndedMs < cfg_.towReportSlackMs + 1000 ||
                   nowMs - s.towedSinceMs < cfg_.towReportSlackMs + 1000;
  if (tow || s.dockedWith || s.moveHist.empty()) return false;
  const Session::MovePoint* a = &s.moveHist.front();
  for (const Session::MovePoint& h : s.moveHist)
    if (h.t <= m.netTime - cfg_.moveWindowMs) a = &h;
  const double d = std::hypot(wrapDelta(a->pos[0], m.pos[0]), wrapDelta(a->pos[2], m.pos[2]));
  const double allow = (s.speedBound.reach - a->reach) * (100.0 + cfg_.moveTolerancePercent) / 100.0 +
                       cfg_.moveSlackCm + cfg_.movePushCm;
  return d > allow;
}

// an accepted report: the window of reports (a jump starts it anew), the inside run and the last free position;
// the pressure damage (FUN_004bf650 every 20 ms: World::depthDamageRate, 6000 -> damageShip(6, 0)) from the depths of
// both reports - only when both lie in the same harmful band (the way between may cross a safe depth), at the lower
// rate; dealt as a server hit (station 0, type 10) through the damage book
void Server::moveAccepted(Session& s, const net::SubState& before, bool hadState, const net::SubState& m, int64_t nowMs) {
  if (!hadState || (m.flags & SubState::Teleported)) {
    s.moveHist.clear();
    s.insideRun = 0;
    s.hasFree = false;  // never back out of a wall to the place before a jump
    s.depthAcc = 0;
  }
  s.moveHist.push_back({{m.pos[0], m.pos[1], m.pos[2]}, m.netTime, s.speedBound.reach, {m.vel[0], m.vel[1], m.vel[2]}});
  while (s.moveHist.size() > 2 && s.moveHist[1].t <= m.netTime - cfg_.moveWindowMs) s.moveHist.pop_front();
  if (s.moveHist.size() > 64) s.moveHist.pop_front();
  if (game_.insideObjectNet(float(m.pos[0]), float(m.pos[1]), float(m.pos[2]))) {
    ++s.insideRun;
  } else {
    s.insideRun = 0;
    s.hasFree = true;
    s.freePos = {m.pos[0], m.pos[1], m.pos[2]};
  }
  if (!cfg_.checkMoves || !hadState || (m.flags & SubState::Teleported) || cfg_.combat() || s.destroyed ||
      (m.flags & SubState::Capsule))
    return;
  const auto depthOf = [&](int32_t y) { return std::max(500, int(game_.seaLevel() - float(y)) + 30000); };
  const int d1 = depthOf(before.pos[1]), d2 = depthOf(m.pos[1]);
  const bool shallow = d1 < 5000 && d2 < 5000, deep = d1 >= 5000 && d2 >= 5000;
  if (!shallow && !deep) return;
  const bool hull = inv::artifactInstalled(s.items, game_.catalog(), CatalogItem::Artifact::DeepHull) &&
                    !(m.flags & SubState::Damper);
  const int rate = std::min(GameData::depthDamageRate(d1, hull), GameData::depthDamageRate(d2, hull));
  if (rate <= 0) return;
  const int64_t ticks = std::clamp<int64_t>(m.netTime - before.netTime, 0, 1000) / 20;
  s.depthAcc += int(rate * ticks);
  std::vector<HitEntry> hits;
  while (s.depthAcc > 6000 && hits.size() < 8) {
    s.depthAcc -= 6000;
    hits.push_back({10, 0, 0, 6});
  }
  if (hits.empty()) return;
  depthHits_ += int(hits.size());
  deliverHits(s, 0, hits, nowMs);
}

// A321: a report with the jump bit whose position is out of reach without the jump (the same check as below);
// repeats of a jump already taken lie at the accepted position and stay ignored
bool Server::earlyJump(const Session& s, const net::SubState& m) const {
  if (!(m.flags & SubState::Teleported)) return false;
  net::SubState plain = m;
  plain.flags &= ~SubState::Teleported;
  return !plausibleMove(s.state, plain, moveLimit(s));
}

int Server::moveLimit(const Session& s) const {
  return (s.towing || s.towedBy) ? std::max(1, cfg_.maxSpeedCmPerS * cfg_.towSpeedPercent / 100) : cfg_.maxSpeedCmPerS;
}

void Server::onSubState(Session& s, const std::vector<uint8_t>& data, int64_t nowMs) {
  auto m = decodeSubState(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed state");
  // I23: the first report of a session at the start city's (chosen) gate, else back there (not taken)
  if (int32_t to[3]; !s.hasState && !startPlaceOk(s, *m, to)) {
    ++refusedStarts_;
    ++s.refused;
    SubState back = *m;
    std::copy(to, to + 3, back.pos);
    back.weapons.clear();
    back.kingpin.reset();
    t_.send(s.conn, encodeCorrection(back), Delivery::Reliable);
    return;
  }
  if (!s.hasState) s.exitSel = 0;  // the chosen gate is used
  const bool fromCity = s.inCity != 0;
  if (s.inCity) leftCity(s);  // A54: a position report means the station is at sea again
  // too early: ignored, no answer (original). **own addition** A321: not a jump report that the speed check would refuse
  // without the jump - the client drops the jump bit with the next answer, which may be the answer to its report
  // before the jump; dropped here, the jump would come back as an impossible move and be refused
  if (s.hasState && nowMs - s.lastAcceptMs < kMinReportMs && !earlyJump(s, *m)) return;
  if (s.hasState && m->netTime <= s.state.netTime) return;           // older than the last one (original)
  if (s.hasState && (m->flags & SubState::Teleported) && !jumpAllowed(s, *m)) {
    m->flags &= ~SubState::Teleported;  // an unknown jump: the speed check decides
    ++refusedJumps_;
  }
  // A223: a tower and its towed one only at the towing speed (FUN_004bc190)
  const int vmax = moveLimit(s);
  if (m->netTime > nowMs + cfg_.futureSlackMs || (s.hasState && !plausibleMove(s.state, *m, vmax))) {
    if (s.hasState && vmax != cfg_.maxSpeedCmPerS && plausibleMove(s.state, *m, cfg_.maxSpeedCmPerS)) ++refusedTows_;
    else if (m->netTime > nowMs + cfg_.futureSlackMs) ++futureReports_;
    else ++refusedSpeed_;
    ++s.refused;
    if (s.hasState) t_.send(s.conn, encodeCorrection(s.state), Delivery::Reliable);
    return;
  }
  // A282: the ship's own speeds over a window of reports, the seabed and the surface, static objects
  if (const int why = s.hasState && cfg_.checkMoves ? moveVerdict(s, *m, nowMs) : 0) {
    ++refusedMoves_;
    if (why == 3) ++refusedInside_;
    ++s.refused;
    if (why == 3 && s.hasFree) std::copy(s.freePos.begin(), s.freePos.end(), s.state.pos);  // back out of the wall
    t_.send(s.conn, encodeCorrection(s.state), Delivery::Reliable);
    return;
  }
  // own (A215): weapons farther than the sight range from their submarine are dropped (the original
  // relays the stepInfo entries unchecked)
  const size_t nw = m->weapons.size();
  std::erase_if(m->weapons, [&](const WeaponEntry& e) { return sumDistance(e.pos, m->pos) > kSightRange; });
  droppedWeapons_ += static_cast<int>(nw - m->weapons.size());
  // A215: a new entry of the shock torpedo (0x13), the heavy torpedo (2), the harpoon (3) or the net package /
  // net (0x0E / 0x0F) needs that launcher installed in the server's inventory (the original relays unchecked); type 1
  // is also the player's refinery torpedo tower (FUN_00515a70) and stays free
  const size_t nl = m->weapons.size();
  std::erase_if(m->weapons, [&](const WeaponEntry& e) {
    const int ammo = inv::launcherAmmoFor(e.type);
    if (ammo < 0) return false;
    const bool known = s.hasState && std::any_of(s.state.weapons.begin(), s.state.weapons.end(), [&](const WeaponEntry& o) {
                         return o.id == e.id && (o.type == e.type || (o.type == 0x0E && e.type == 0x0F));
                       });
    return !known && !inv::launcherInstalled(s.items, game_.catalog(), ammo);
  });
  refusedWeapons_ += static_cast<int>(nl - m->weapons.size());
  // A289: every entry flies by the client's rules (game/weapon_rules.h) - start, speed, way, turn, range
  if (cfg_.checkWeapons) weaponFlights(s, *m, nowMs);
  // A286: the throttle bit ( != 0, the tow checks) follows the reported throttle
  if (((m->flags & SubState::Throttle) != 0) != (m->throttlePct != 0)) {
    m->flags ^= SubState::Throttle;
    ++correctedStates_;
  }
  // own (A241): the jammer (key J FUN_0045fdc0) does not exist in the combat games (mode 0x80)
  if ((m->flags & SubState::Jammer) && cfg_.combat()) {
    m->flags &= ~SubState::Jammer;
    ++correctedStates_;
  }
  // own (A220): the values the others' sonar and collision use are checked like the client computes them;
  // the noise (noiseCheck, after the life support), the capsule bit only after a destruction
  // own (A221): a new weapon entry, a new kingpin or a mine launch is a shot - the sonar artifact then
  // stays silent for 60000 ms (FUN_00407890); the quiet bit needs the artifact in the server's inventory
  for (const WeaponEntry& e : m->weapons)
    if (!s.hasState || std::none_of(s.state.weapons.begin(), s.state.weapons.end(),
                                    [&](const WeaponEntry& o) { return o.id == e.id && o.type == e.type; }))
      s.lastShotMs = nowMs;
  if (m->kingpin && (!s.hasState || !s.state.kingpin || s.state.kingpin->id != m->kingpin->id)) s.lastShotMs = nowMs;
  // A272: the other artifact bits (sight, copy, shield, blind, chaff) and the damper bit only with that
  // artifact installed in the server's inventory (FUN_00407840: no damper; sight 60000 ms after a shot, FUN_004078f0)
  {
    using AK = CatalogItem::Artifact;
    const int since = static_cast<int>(std::min<int64_t>(nowMs - s.lastShotMs + 1000, 1 << 30));
    const std::pair<uint32_t, AK> arts[] = {{SubState::Sight, AK::Sight}, {SubState::Copy, AK::Copy},
                                            {SubState::Shield, AK::Shield}, {SubState::Blind, AK::Blind},
                                            {SubState::Chaff, AK::Chaff}, {SubState::Damper, AK::Damper}};
    for (const auto& [bit, kind] : arts)
      if ((m->flags & bit) && !inv::artifactPossible(s.items, game_.catalog(), kind, since)) {
        m->flags &= ~bit;
        ++correctedStates_;
      }
  }
  if (m->flags & SubState::Quiet) {
    // the client's timer starts at its shot, the server sees it with the next report (up to kMinReportMs + transport)
    if (!inv::quietPossible(s.items, game_.catalog(), static_cast<int>(std::min<int64_t>(nowMs - s.lastShotMs + 1000, 1 << 30)))) {
      m->flags &= ~SubState::Quiet;
      ++correctedStates_;
    }  // its used time: artifactTick (every artifact)
  }
  if (m->flags & SubState::Teleported) {
    // A275: the arena respawn of a destroyed combat SARAC renews its start equipment (FUN_00532b90)
    if (cfg_.combat() && s.destroyed) s.combatRenewUntilMs = nowMs + salvage_.combatRenewMs;
    s.destroyed = false;
    s.forcedDestroyed = false;
  }
  if ((m->flags & SubState::Capsule) && !s.destroyed) {
    m->flags &= ~SubState::Capsule;
    ++correctedStates_;
  }
  // A272: the outpost gun bits (status byte bits 4..7) from the server's own state like
  // FUN_004c39f0 - the others' clients aim their outpost guns by them
  if (const uint32_t want = static_cast<uint32_t>(outpostGunBits(s, *m)) << 16; (m->flags & SubState::kGunFlags) != want) {
    m->flags = (m->flags & ~SubState::kGunFlags) | want;
    ++correctedStates_;
  }
  // A223: "towed by" (status bit 7) only within a pair the server knows; reported free = the towed one
  // unhooked itself (a throttle set, vtable); out of the cable's reach of its tower = the pair ends
  // A278: the honest client sets when it accepts (FUN_004c30f0) and sends the answer reliably, its
  // reports unreliably - a report from before the acceptance may come after the answer (still free: not an unhook),
  // and one from after it before the answer (towed by the asker: not a correction, the server's pair decides); likewise a
// report still naming the tower of a pair the server ended (release, city entry, logout) before the client heard of it
  if (m->towedBy != s.towedBy) {
    const Session* asker = m->towedBy ? sessionOf(m->towedBy) : nullptr;
    if (m->towedBy == 0 && m->netTime <= s.towedSinceMs + int64_t{cfg_.towReportSlackMs}) {
      m->towedBy = s.towedBy;
    } else if (m->towedBy == 0) {
      if (Session* a = sessionOf(s.towedBy); a && a->towing == s.station) a->towing = 0;
      s.towedBy = 0;
    } else {
      const bool ended = m->towedBy == s.towEndedBy && m->netTime <= s.towEndedMs + int64_t{cfg_.towReportSlackMs};
      if ((!asker || asker->towAsked != s.station) && !ended) ++correctedStates_;
      m->towedBy = s.towedBy;
    }
  }
  if (s.towedBy) {
    Session* a = sessionOf(s.towedBy);
    const ShipInfo* bi = mines_.ship(m->shipType);
    if (!a || !a->hasState || !bi || !towHolds(a->state, *m, *bi)) {
      ++refusedTows_;
      if (a && a->towing == s.station) a->towing = 0;
      t_.send(s.conn, encode(TowRelease{s.towedBy}), Delivery::Reliable);  // as if the tower unhooked (0x2D)
      s.towEndedBy = s.towedBy;
      s.towEndedMs = nowMs;
      s.towedBy = 0;
      m->towedBy = 0;
    }
  }
  // A249: the time at sea between accepted reports counts for the salary (full game, member of a main city;
  // the client's Salary_Pay FUN_004c4590 runs only then); gaps longer than kSalaryGapMs count as kSalaryGapMs
  if (s.hasState && !cfg_.combat() && s.player.city >= 1 && s.player.city <= 4)
    s.salaryMs += std::clamp<int64_t>(nowMs - s.lastAcceptMs, 0, kSalaryGapMs);
  lifeReport(s, *m, fromCity, nowMs);  // oxygen and energy of the server's copy
  artifactTick(s, *m, fromCity, nowMs);  // the artifacts' used time
  noiseCheck(s, *m, nowMs);              // the noise the others' sonar hears
  filterEscorts(s, *m, nowMs);  // stepInfo 0x40 only for boats attacking him
  moveAccepted(s, s.state, s.hasState, *m, nowMs);
  if (cfg_.checkCrashes && s.hasState && !fromCity && !(m->flags & SubState::Teleported))
    crashCheck(s, s.state, *m, nowMs);  // collision damage proven from the two reports
  s.state = *m;
  // A215: where each own weapon was last reported (for its end 0x0F); entries older than a minute go
  for (const WeaponEntry& e : m->weapons)
    s.weaponsSeen[uint16_t(e.type << 8 | e.id)] = {{e.pos[0], e.pos[1], e.pos[2]}, e.maxSpeed, nowMs};
  std::erase_if(s.weaponsSeen, [&](const auto& w) { return nowMs - w.second.atMs > kWeaponSeenMs; });
  // a docked SARAC stands still (FUN_004b66a0 ends its tick before the movement): moving away ends the pair
  if (s.dockedWith && sumDistance(s.state.pos, s.dockPos) > 2000) undockPair(s);
  s.hasState = true;
  ++s.stateVersion;
  s.lastAcceptMs = nowMs;
  if (cfg_.runPolice && !cfg_.combat()) policeTick(s, nowMs);  // the boats attacking him, their shots
  if (!s.towerSims.empty()) towerFlights(s, nowMs);  // the tower torpedoes up to this report
  // answer: nearby stations with a new state since the last transmission to this one
  std::vector<Candidate> cands;
  for (size_t i = 0; i < stations_.size(); ++i) {
    if (!stations_[i] || stations_[i] == s.conn) continue;
    auto it = sessions_.find(stations_[i]);
    if (it == sessions_.end() || !it->second.hasState) continue;
    const Session& o = it->second;
    const auto st = static_cast<uint16_t>(i + 1);
    auto sent = s.sent.find(st);
    Candidate c;
    c.station = st;
    c.pos = o.state.pos;
    c.newForReceiver = sent == s.sent.end() || sent->second.version != o.stateVersion;
    c.lastSentMs = sent == s.sent.end() ? 0 : sent->second.atMs;
    cands.push_back(c);
  }
  const int64_t dt = s.lastAnswerMs ? nowMs - s.lastAnswerMs : kMinReportMs;
  Sightings out;
  for (uint16_t st : selectVisible(s.state.pos, cands, answerBudget(dt, cfg_.bandwidthBytesPerSec))) {
    const Session* o = station(st);
    out.subs.push_back({st, o->state});
    s.sent[st] = {o->stateVersion, nowMs};
    if (s.weaponsShown.size() > kMaxWeaponsShown) s.weaponsShown.clear();  // ends that never came
    for (const WeaponEntry& e : o->state.weapons) s.weaponsShown.insert(uint32_t(st) << 16 | uint32_t(e.type) << 8 | e.id);
  }
  // the original server: the attacked players of the boats he observes, when he has not got their state yet
  for (int b = 0; b < 32 && !cfg_.combat(); ++b) {
    if (!(s.policeObserved >> b & 1)) continue;
    const uint16_t t = police_.at(b / 8 + 1, b % 8).target;
    const Session* o = t && t != s.station ? station(t) : nullptr;
    if (!o || !o->hasState || out.subs.size() >= kMaxSightings) continue;
    if (std::any_of(out.subs.begin(), out.subs.end(), [&](const Sighting& x) { return x.station == t; })) continue;
    if (auto it = s.sent.find(t); it != s.sent.end() && it->second.version == o->stateVersion) continue;
    out.subs.push_back({t, o->state});
    s.sent[t] = {o->stateVersion, nowMs};
  }
  s.lastAnswerMs = nowMs;
  t_.send(s.conn, encode(out), Delivery::Unreliable);
  sendMines(s);
}

}  // namespace sarac::server
