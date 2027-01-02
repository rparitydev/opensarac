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
void Server::leftCity(Session& session) {
  session.inCity = 0;
  if (session.player.currentCity == 0) return;
  session.player.currentCity = 0;
  savePlayerNow(session.player.index);
}

// with the nearby stations. Own (A208): reports from the future and implausible moves are refused and
// answered with a Correction carrying the last accepted state.
// A282: a report against the client's own movement model (game/move_rules.h). Speeds: FUN_004bc190 for the
// server's copy of ship and cargo (its damage is at most the client's, so its engines are at least as good), x1.5 with
// an afterburner artifact installed; checked from the newest report at least MoveWindowMs old (or the oldest kept) with
// MoveTolerancePercent, MoveSlackCm and MovePushCm (one collision push). Not while towing / towed (the tow rule), docked
// or jumping. Position: not below the seabed (GroundSlackCm), not above the surface (FUN_004bc140: sea + 29500), the
// centre not inside a static object for two reports in a row (one may graze it, measured in moveHonest).
int Server::moveVerdict(Session& session, const net::SubState& report, int64_t nowMs) {
  const float x = float(report.pos[0]), y = float(report.pos[1]), z = float(report.pos[2]);
  if (y < game_.groundHeight(x, z) - float(cfg_.groundSlackCm)) return 2;
  if (y > game_.seaLevel() + 29500.0f + float(cfg_.groundSlackCm)) return 2;
  if (report.flags & SubState::Teleported) return 0;
  if (game_.insideObjectNet(x, y, z) && session.insideRun >= 1 && !session.dockedWith) return 3;
  const bool tow = session.towing || session.towedBy || nowMs - session.towEndedMs < cfg_.towReportSlackMs + 1000 ||
                   nowMs - session.towedSinceMs < cfg_.towReportSlackMs + 1000;
  if (tow || session.dockedWith || session.moveHist.empty()) return 0;
  const int cls = report.shipType;
  if (cls < 0 || cls >= int(game_.classes().size())) return 0;
  moveLimits(session, cls, nowMs);
  const Session::MovePoint* windowStart = &session.moveHist.front();
  for (const Session::MovePoint& point : session.moveHist)
    if (point.t <= report.netTime - cfg_.moveWindowMs) windowStart = &point;
  const move::Tolerance tol{cfg_.moveTolerancePercent, cfg_.moveSlackCm + cfg_.movePushCm};
  const double dx = wrapDelta(windowStart->pos[0], report.pos[0]), dz = wrapDelta(windowStart->pos[2], report.pos[2]);
  const double dy = double(report.pos[1]) - windowStart->pos[1];
  return move::plausible(dx, dy, dz, report.netTime - windowStart->t, session.moveVmax, session.moveVert, tol) ? 0 : 1;
}

// A289: the launch values of an entry from the server's inventory of the station (weapons::baseShot of
// the cartridge type with upgrade 2 = range / max speed of any installed launcher of it, upgrade 4 = guided); a type 1
// started by a tower the server fired: the tower's best values (FUN_00515a70: upgrade bit 4 -> 9000 / 40000, bit
// 0x10 guided)
WeaponLimits Server::weaponLimits(const Session& session, WeaponType type, bool tower) const {
  return weaponLimitsOf(session.items, game_.catalog(), type, tower);
}

void Server::weaponFlights(Session& session, net::SubState& report, int64_t nowMs) {
  const ShipInfo* si = mines_.ship(report.shipType);
  const int radius = si ? si->radius : 1000;
  const int vv[3] = {report.vel[0], report.vel[1], report.vel[2]};
  const int subSpeed = netSpeed(vv);
  const WeaponTolerance tol{cfg_.weaponLaunchSlackCm, cfg_.weaponLaunchMs, cfg_.weaponPosSlackCm,
                            cfg_.weaponSpeedSlack,    cfg_.weaponTurnSlackMrad, cfg_.weaponRangeSlackCm,
                            cfg_.weaponHoldSlackMs};
  if (report.flags & SubState::Teleported) session.weaponTracks.clear();
  std::erase_if(session.towerLaunches, [&](int64_t launchMs) { return nowMs - launchMs > cfg_.weaponTowerMs; });
  std::map<uint8_t, WeaponTrack> next;
  const size_t n0 = report.weapons.size();
  std::erase_if(report.weapons, [&](WeaponEntry& weapon) {
    auto it = session.weaponTracks.find(weapon.id);
    WeaponVerdict verdict;
    WeaponTrack tr;
    // the package becomes the net under the same running number
    const bool sameWeapon = it != session.weaponTracks.end() &&
                            (it->second.type == weapon.type ||
                             (it->second.type == WeaponType::NetPackage && weapon.type == WeaponType::Net));
    if (sameWeapon) {
      tr = it->second;
      verdict = weaponStep(tr, weapon, report.pos, radius, subSpeed, report.netTime, tol);
    } else {
      bool tower = false;
      WeaponLimits lim = weaponLimits(session, weapon.type, false);
      verdict = weaponLaunch(weapon, report.pos, radius, subSpeed, report.netTime, lim, tol, false, tr);
      // a tower the server fired at this station (TowerFire)
      if (verdict == WeaponVerdict::Launch && weapon.type == WeaponType::LightTorpedo) {
        const auto shots =
            std::count_if(session.towerShots.begin(), session.towerShots.end(),
                          [&](const Session::TowerShot& shot) { return nowMs - shot.ms <= cfg_.weaponTowerMs; });
        if (int64_t(session.towerLaunches.size()) < shots) {
          tower = true;
          verdict = weaponLaunch(weapon, report.pos, radius, subSpeed, report.netTime,
                                 weaponLimits(session, weapon.type, true), tol, true, tr);
        }
      }
      if (verdict == WeaponVerdict::Ok && tower) session.towerLaunches.push_back(nowMs);
    }
    if (verdict != WeaponVerdict::Ok) {
      ++weaponVerdicts_[size_t(verdict)];
      return true;
    }
    // the receivers' dead reckoning
    weapon.maxSpeed = static_cast<uint16_t>(std::min<int>(weapon.maxSpeed, tr.lim.maxSpeed));
    next[weapon.id] = tr;
    return false;
  });
  refusedWeaponFlights_ += static_cast<int>(n0 - report.weapons.size());
  session.weaponTracks.swap(next);
}

std::vector<RamTrace> Server::ramTraces(const Session& session) const {
  std::vector<RamTrace> out;
  for (const Session::MovePoint& point : session.moveHist) out.push_back({point.pos, point.vel, point.t});
  return out;
}

// the ship's speeds from the server's copy (afterburner artifact, plates / ducts, engine damage), at most once a second
void Server::moveLimits(Session& session, int cls, int64_t nowMs) {
  if (cls == session.moveClass && nowMs - session.moveLimitsMs < 1000) return;
  Player& player = session.limitsPlayer;  // also the ducts of the noise
  if (!game_.playerOf(cls, session.items, session.ship, player)) player = game_.emptyPlayer(cls);
  const bool ab = inv::artifactInstalled(session.items, game_.catalog(), CatalogItem::Artifact::Afterburner);
  const ShipClass& sc = game_.classes()[size_t(cls)];
  move::maxSpeeds(sc, player, game_.catalog(), ab, session.moveFwd, session.moveRev);
  session.moveVmax = std::max(session.moveFwd, session.moveRev);
  session.moveVert = move::maxVertSpeed(sc);
  session.moveClass = cls;
  session.moveLimitsMs = nowMs;
}

// A286: the reported throttle against the way the SARAC went - the client's speed integration with the
// higher throttle of two reports (move::SpeedBound) gives the farthest way; farther over MoveWindowMs (with the
// movement check's tolerance and push slack) = the throttle was reported too low. Not with a jump, towing or docked.
bool Server::throttleSuspect(Session& session, const net::SubState& report, int64_t nowMs) {
  const int cls = report.shipType;
  if (!session.hasState || (report.flags & SubState::Teleported) || cls < 0 || cls >= int(game_.classes().size())) {
    session.speedBound.reset();
    return false;
  }
  moveLimits(session, cls, nowMs);
  session.speedBound.step(report.netTime - session.state.netTime, session.state.throttlePct, report.throttlePct,
                          session.moveFwd, session.moveRev);
  const bool tow = session.towing || session.towedBy || nowMs - session.towEndedMs < cfg_.towReportSlackMs + 1000 ||
                   nowMs - session.towedSinceMs < cfg_.towReportSlackMs + 1000;
  if (tow || session.dockedWith || session.moveHist.empty()) return false;
  const Session::MovePoint* windowStart = &session.moveHist.front();
  for (const Session::MovePoint& point : session.moveHist)
    if (point.t <= report.netTime - cfg_.moveWindowMs) windowStart = &point;
  const double distance =
      std::hypot(wrapDelta(windowStart->pos[0], report.pos[0]), wrapDelta(windowStart->pos[2], report.pos[2]));
  const double allow = (session.speedBound.reach - windowStart->reach) * (100.0 + cfg_.moveTolerancePercent) / 100.0 +
                       cfg_.moveSlackCm + cfg_.movePushCm;
  return distance > allow;
}

// an accepted report: the window of reports (a jump starts it anew), the inside run and the last free position;
// the pressure damage (FUN_004bf650 every 20 ms: World::depthDamageRate, 6000 -> damageShip(6, 0)) from the depths of
// both reports - only when both lie in the same harmful band (the way between may cross a safe depth), at the lower
// rate; dealt as a server hit (station 0, type 10) through the damage book
void Server::moveAccepted(Session& session, const net::SubState& before, bool hadState, const net::SubState& after,
                          int64_t nowMs) {
  if (!hadState || (after.flags & SubState::Teleported)) {
    session.moveHist.clear();
    session.insideRun = 0;
    session.hasFree = false;  // never back out of a wall to the place before a jump
    session.depthAcc = 0;
  }
  session.moveHist.push_back({{after.pos[0], after.pos[1], after.pos[2]}, after.netTime, session.speedBound.reach,
                              {after.vel[0], after.vel[1], after.vel[2]}});
  while (session.moveHist.size() > 2 && session.moveHist[1].t <= after.netTime - cfg_.moveWindowMs)
    session.moveHist.pop_front();
  if (session.moveHist.size() > 64) session.moveHist.pop_front();
  if (game_.insideObjectNet(float(after.pos[0]), float(after.pos[1]), float(after.pos[2]))) {
    ++session.insideRun;
  } else {
    session.insideRun = 0;
    session.hasFree = true;
    session.freePos = {after.pos[0], after.pos[1], after.pos[2]};
  }
  if (!cfg_.checkMoves || !hadState || (after.flags & SubState::Teleported) || cfg_.combat() || session.destroyed ||
      (after.flags & SubState::Capsule))
    return;
  const auto depthOf = [&](int32_t y) { return std::max(500, int(game_.seaLevel() - float(y)) + 30000); };
  const int d1 = depthOf(before.pos[1]), d2 = depthOf(after.pos[1]);
  const bool shallow = d1 < 5000 && d2 < 5000, deep = d1 >= 5000 && d2 >= 5000;
  if (!shallow && !deep) return;
  const bool hull = inv::artifactInstalled(session.items, game_.catalog(), CatalogItem::Artifact::DeepHull) &&
                    !(after.flags & SubState::Damper);
  const int rate = std::min(GameData::depthDamageRate(d1, hull), GameData::depthDamageRate(d2, hull));
  if (rate <= 0) return;
  const int64_t ticks = std::clamp<int64_t>(after.netTime - before.netTime, 0, 1000) / 20;
  session.depthAcc += int(rate * ticks);
  std::vector<HitEntry> hits;
  while (session.depthAcc > 6000 && hits.size() < 8) {
    session.depthAcc -= 6000;
    hits.push_back({DamageKind::Collision, 0, 0, 6});  // the pressure: kind 10, zone 0 (A282)
  }
  if (hits.empty()) return;
  depthHits_ += int(hits.size());
  deliverHits(session, 0, hits, nowMs);
}

// A321: a report with the jump bit whose position is out of reach without the jump (the same check as below);
// repeats of a jump already taken lie at the accepted position and stay ignored
bool Server::earlyJump(const Session& session, const net::SubState& report) const {
  if (!(report.flags & SubState::Teleported)) return false;
  net::SubState plain = report;
  plain.flags &= ~SubState::Teleported;
  return !plausibleMove(session.state, plain, moveLimit(session));
}

int Server::moveLimit(const Session& session) const {
  return (session.towing || session.towedBy) ? std::max(1, cfg_.maxSpeedCmPerS * cfg_.towSpeedPercent / 100)
                                             : cfg_.maxSpeedCmPerS;
}

void Server::onSubState(Session& sender, const std::vector<uint8_t>& data, int64_t nowMs) {
  auto msg = decodeSubState(data);
  if (!msg) return reject(sender, static_cast<int>(RejectReason::BadMessage), "malformed state");
  // A307: the first report of a session at the start city's (chosen) gate, else back there (not taken)
  if (int32_t to[3]; !sender.hasState && !startPlaceOk(sender, *msg, to)) {
    ++refusedStarts_;
    ++sender.refused;
    SubState back = *msg;
    std::copy(to, to + 3, back.pos);
    back.weapons.clear();
    back.kingpin.reset();
    t_.send(sender.conn, encodeCorrection(back), Delivery::Reliable);
    return;
  }
  if (!sender.hasState) sender.exitSel = 0;  // the chosen gate is used
  const bool fromCity = sender.inCity != 0;
  if (sender.inCity) leftCity(sender);  // A54: a position report means the station is at sea again
  // too early: ignored, no answer (original). **own addition** A321: not a jump report that the speed check would refuse
  // without the jump - the client drops the jump bit with the next answer, which may be the answer to its report
  // before the jump; dropped here, the jump would come back as an impossible move and be refused
  if (sender.hasState && nowMs - sender.lastAcceptMs < kMinReportMs && !earlyJump(sender, *msg)) return;
  if (sender.hasState && msg->netTime <= sender.state.netTime) return;  // older than the last one (original)
  if (sender.hasState && (msg->flags & SubState::Teleported) && !jumpAllowed(sender, *msg)) {
    msg->flags &= ~SubState::Teleported;  // an unknown jump: the speed check decides
    ++refusedJumps_;
  }
  // A223: a tower and its towed one only at the towing speed (FUN_004bc190)
  const int vmax = moveLimit(sender);
  if (msg->netTime > nowMs + cfg_.futureSlackMs || (sender.hasState && !plausibleMove(sender.state, *msg, vmax))) {
    if (sender.hasState && vmax != cfg_.maxSpeedCmPerS && plausibleMove(sender.state, *msg, cfg_.maxSpeedCmPerS))
      ++refusedTows_;
    else if (msg->netTime > nowMs + cfg_.futureSlackMs) ++futureReports_;
    else ++refusedSpeed_;
    ++sender.refused;
    if (sender.hasState) t_.send(sender.conn, encodeCorrection(sender.state), Delivery::Reliable);
    return;
  }
  // A282: the ship's own speeds over a window of reports, the seabed and the surface, static objects
  if (const int why = sender.hasState && cfg_.checkMoves ? moveVerdict(sender, *msg, nowMs) : 0) {
    ++refusedMoves_;
    if (why == 3) ++refusedInside_;
    ++sender.refused;
    if (why == 3 && sender.hasFree)  // back out of the wall
      std::copy(sender.freePos.begin(), sender.freePos.end(), sender.state.pos);
    t_.send(sender.conn, encodeCorrection(sender.state), Delivery::Reliable);
    return;
  }
  // own (A215): weapons farther than the sight range from their submarine are dropped (the original
  // relays the stepInfo entries unchecked)
  const size_t nw = msg->weapons.size();
  std::erase_if(msg->weapons,
                [&](const WeaponEntry& weapon) { return sumDistance(weapon.pos, msg->pos) > kSightRange; });
  droppedWeapons_ += static_cast<int>(nw - msg->weapons.size());
  // A215: a new entry of the shock torpedo (0x13), the heavy torpedo (2), the harpoon (3) or the net package /
  // net (0x0E / 0x0F) needs that launcher installed in the server's inventory (the original relays unchecked); type 1
  // is also the player's refinery torpedo tower (FUN_00515a70) and stays free
  const size_t nl = msg->weapons.size();
  std::erase_if(msg->weapons, [&](const WeaponEntry& weapon) {
    const int ammo = inv::launcherAmmoFor(weapon.type);
    if (ammo < 0) return false;
    const bool known =
        sender.hasState &&
        std::any_of(sender.state.weapons.begin(), sender.state.weapons.end(), [&](const WeaponEntry& previous) {
          return previous.id == weapon.id &&
                 (previous.type == weapon.type ||
                  (previous.type == WeaponType::NetPackage && weapon.type == WeaponType::Net));
        });
    return !known && !inv::launcherInstalled(sender.items, game_.catalog(), ammo);
  });
  refusedWeapons_ += static_cast<int>(nl - msg->weapons.size());
  // A289: every entry flies by the client's rules (game/weapon_rules.h) - start, speed, way, turn, range
  if (cfg_.checkWeapons) weaponFlights(sender, *msg, nowMs);
  // A286: the throttle bit ( != 0, the tow checks) follows the reported throttle
  if (((msg->flags & SubState::Throttle) != 0) != (msg->throttlePct != 0)) {
    msg->flags ^= SubState::Throttle;
    ++correctedStates_;
  }
  // own (A241): the jammer (key J FUN_0045fdc0) does not exist in the combat games (mode 0x80)
  if ((msg->flags & SubState::Jammer) && cfg_.combat()) {
    msg->flags &= ~SubState::Jammer;
    ++correctedStates_;
  }
  // own (A220): the values the others' sonar and collision use are checked like the client computes them;
  // the noise (noiseCheck, after the life support), the capsule bit only after a destruction
  // own (A221): a new weapon entry, a new kingpin or a mine launch is a shot - the sonar artifact then
  // stays silent for 60000 ms (FUN_00407890); the quiet bit needs the artifact in the server's inventory
  for (const WeaponEntry& weapon : msg->weapons)
    if (!sender.hasState ||
        std::none_of(sender.state.weapons.begin(), sender.state.weapons.end(), [&](const WeaponEntry& previous) {
          return previous.id == weapon.id && previous.type == weapon.type;
        }))
      sender.lastShotMs = nowMs;
  if (msg->kingpin && (!sender.hasState || !sender.state.kingpin || sender.state.kingpin->id != msg->kingpin->id))
    sender.lastShotMs = nowMs;
  // A272: the other artifact bits (sight, copy, shield, blind, chaff) and the damper bit only with that
  // artifact installed in the server's inventory (FUN_00407840: no damper; sight 60000 ms after a shot, FUN_004078f0)
  {
    using AK = CatalogItem::Artifact;
    const int since = static_cast<int>(std::min<int64_t>(nowMs - sender.lastShotMs + 1000, 1 << 30));
    const std::pair<uint32_t, AK> arts[] = {{SubState::Sight, AK::Sight}, {SubState::Copy, AK::Copy},
                                            {SubState::Shield, AK::Shield}, {SubState::Blind, AK::Blind},
                                            {SubState::Chaff, AK::Chaff}, {SubState::Damper, AK::Damper}};
    for (const auto& [bit, kind] : arts)
      if ((msg->flags & bit) && !inv::artifactPossible(sender.items, game_.catalog(), kind, since)) {
        msg->flags &= ~bit;
        ++correctedStates_;
      }
  }
  if (msg->flags & SubState::Quiet) {
    // the client's timer starts at its shot, the server sees it with the next report (up to kMinReportMs + transport)
    if (!inv::quietPossible(sender.items, game_.catalog(),
                            static_cast<int>(std::min<int64_t>(nowMs - sender.lastShotMs + 1000, 1 << 30)))) {
      msg->flags &= ~SubState::Quiet;
      ++correctedStates_;
    }  // its used time: artifactTick (every artifact)
  }
  if (msg->flags & SubState::Teleported) {
    // A275: the arena respawn of a destroyed combat SARAC renews its start equipment (FUN_00532b90)
    if (cfg_.combat() && sender.destroyed) sender.combatRenewUntilMs = nowMs + salvage_.combatRenewMs;
    sender.destroyed = false;
    sender.forcedDestroyed = false;
  }
  if ((msg->flags & SubState::Capsule) && !sender.destroyed) {
    msg->flags &= ~SubState::Capsule;
    ++correctedStates_;
  }
  // A272: the outpost gun bits (status byte bits 4..7) from the server's own state like
  // FUN_004c39f0 - the others' clients aim their outpost guns by them
  if (const uint32_t want = static_cast<uint32_t>(outpostGunBits(sender, *msg)) << 16;
      (msg->flags & SubState::kGunFlags) != want) {
    msg->flags = (msg->flags & ~SubState::kGunFlags) | want;
    ++correctedStates_;
  }
  // A223: "towed by" (status bit 7) only within a pair the server knows; reported free = the towed one
  // unhooked itself (a throttle set, vtable); out of the cable's reach of its tower = the pair ends
  // A278: the honest client sets when it accepts (FUN_004c30f0) and sends the answer reliably, its
  // reports unreliably - a report from before the acceptance may come after the answer (still free: not an unhook),
  // and one from after it before the answer (towed by the asker: not a correction, the server's pair decides); likewise a
// report still naming the tower of a pair the server ended (release, city entry, logout) before the client heard of it
  if (msg->towedBy != sender.towedBy) {
    const Session* asker = msg->towedBy ? sessionOf(msg->towedBy) : nullptr;
    if (msg->towedBy == 0 && msg->netTime <= sender.towedSinceMs + int64_t{cfg_.towReportSlackMs}) {
      msg->towedBy = sender.towedBy;
    } else if (msg->towedBy == 0) {
      if (Session* tower = sessionOf(sender.towedBy); tower && tower->towing == sender.station) tower->towing = 0;
      sender.towedBy = 0;
    } else {
      const bool ended =
          msg->towedBy == sender.towEndedBy && msg->netTime <= sender.towEndedMs + int64_t{cfg_.towReportSlackMs};
      if ((!asker || asker->towAsked != sender.station) && !ended) ++correctedStates_;
      msg->towedBy = sender.towedBy;
    }
  }
  if (sender.towedBy) {
    Session* tower = sessionOf(sender.towedBy);
    const ShipInfo* bi = mines_.ship(msg->shipType);
    if (!tower || !tower->hasState || !bi || !towHolds(tower->state, *msg, *bi)) {
      ++refusedTows_;
      if (tower && tower->towing == sender.station) tower->towing = 0;
      t_.send(sender.conn, encode(TowRelease{sender.towedBy}), Delivery::Reliable);  // as if the tower unhooked (0x2D)
      sender.towEndedBy = sender.towedBy;
      sender.towEndedMs = nowMs;
      sender.towedBy = 0;
      msg->towedBy = 0;
    }
  }
  // A249: the time at sea between accepted reports counts for the salary (full game, member of a main city;
  // the client's Salary_Pay FUN_004c4590 runs only then); gaps longer than kSalaryGapMs count as kSalaryGapMs
  if (sender.hasState && !cfg_.combat() && sender.player.city >= 1 && sender.player.city <= 4)
    sender.salaryMs += std::clamp<int64_t>(nowMs - sender.lastAcceptMs, 0, kSalaryGapMs);
  lifeReport(sender, *msg, fromCity, nowMs);  // oxygen and energy of the server's copy
  artifactTick(sender, *msg, fromCity, nowMs);  // the artifacts' used time
  noiseCheck(sender, *msg, nowMs);  // the noise the others' sonar hears
  filterEscorts(sender, *msg, nowMs);  // stepInfo 0x40 only for boats attacking him
  moveAccepted(sender, sender.state, sender.hasState, *msg, nowMs);
  if (cfg_.checkCrashes && sender.hasState && !fromCity && !(msg->flags & SubState::Teleported))
    crashCheck(sender, sender.state, *msg, nowMs);  // collision damage proven from the two reports
  sender.state = *msg;
  // A215: where each own weapon was last reported (for its end 0x0F); entries older than a minute go
  for (const WeaponEntry& weapon : msg->weapons)
    sender.weaponsSeen[uint16_t(toByte(weapon.type) << 8 | weapon.id)] = {
        {weapon.pos[0], weapon.pos[1], weapon.pos[2]}, weapon.maxSpeed, nowMs};
  std::erase_if(sender.weaponsSeen, [&](const auto& entry) { return nowMs - entry.second.atMs > kWeaponSeenMs; });
  // a docked SARAC stands still (FUN_004b66a0 ends its tick before the movement): moving away ends the pair
  if (sender.dockedWith && sumDistance(sender.state.pos, sender.dockPos) > 2000) undockPair(sender);
  sender.hasState = true;
  ++sender.stateVersion;
  sender.lastAcceptMs = nowMs;
  if (cfg_.runPolice && !cfg_.combat()) policeTick(sender, nowMs);  // the boats attacking him, their shots
  if (!sender.towerSims.empty()) towerFlights(sender, nowMs);  // the tower torpedoes up to this report
  // answer: nearby stations with a new state since the last transmission to this one
  std::vector<Candidate> cands;
  for (size_t i = 0; i < stations_.size(); ++i) {
    if (!stations_[i] || stations_[i] == sender.conn) continue;
    auto it = sessions_.find(stations_[i]);
    if (it == sessions_.end() || !it->second.hasState) continue;
    const Session& other = it->second;
    const auto st = static_cast<uint16_t>(i + 1);
    auto sent = sender.sent.find(st);
    Candidate candidate;
    candidate.station = st;
    candidate.pos = other.state.pos;
    candidate.newForReceiver = sent == sender.sent.end() || sent->second.version != other.stateVersion;
    candidate.lastSentMs = sent == sender.sent.end() ? 0 : sent->second.atMs;
    cands.push_back(candidate);
  }
  const int64_t dt = sender.lastAnswerMs ? nowMs - sender.lastAnswerMs : kMinReportMs;
  Sightings out;
  for (uint16_t st : selectVisible(sender.state.pos, cands, answerBudget(dt, cfg_.bandwidthBytesPerSec))) {
    const Session* visible = station(st);
    out.subs.push_back({st, visible->state});
    sender.sent[st] = {visible->stateVersion, nowMs};
    if (sender.weaponsShown.size() > kMaxWeaponsShown) sender.weaponsShown.clear();  // ends that never came
    for (const WeaponEntry& weapon : visible->state.weapons)
      sender.weaponsShown.insert(uint32_t(st) << 16 | uint32_t(weapon.type) << 8 | weapon.id);
  }
  // the original server: the attacked players of the boats he observes, when he has not got their state yet
  for (int b = 0; b < 32 && !cfg_.combat(); ++b) {
    if (!(sender.policeObserved >> b & 1)) continue;
    const uint16_t target = police_.at(b / 8 + 1, b % 8).target;
    const Session* targetSession = target && target != sender.station ? station(target) : nullptr;
    if (!targetSession || !targetSession->hasState || out.subs.size() >= kMaxSightings) continue;
    if (std::any_of(out.subs.begin(), out.subs.end(), [&](const Sighting& x) { return x.station == target; })) continue;
    if (auto it = sender.sent.find(target);
        it != sender.sent.end() && it->second.version == targetSession->stateVersion)
      continue;
    out.subs.push_back({target, targetSession->state});
    sender.sent[target] = {targetSession->stateVersion, nowMs};
  }
  sender.lastAnswerMs = nowMs;
  t_.send(sender.conn, encode(out), Delivery::Unreliable);
  sendMines(sender);
}

}  // namespace sarac::server
