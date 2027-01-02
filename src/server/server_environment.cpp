// The server: environment damage, crashes, the police chase, tower torpedoes.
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

// the damage the client dealt itself (EnvHit), booked on the server's copy like a confirmed hit (inv::applyDamage);
// the next cargo report must hold it
void Server::bookOwnDamage(Session& session, int amount, int zone, DamageKind kind, int64_t nowMs) {
  Player player;
  if (!game_.playerOf(session.player.saracType, session.items, session.ship, player)) return;
  inv::applyDamage(player, game_.catalog(), amount, zone, kind, cfg_.hitKlpPad + int(session.granted.size()));
  session.items = inv::itemsOf(player);
  if (session.shipKnown) session.ship = inv::shipOf(player);
  // FUN_004bf7b0: the client destroys itself and reports it (else the server does)
  if (player.ship.destroyed() && session.killDueMs < 0) {
    session.killDueMs = nowMs + cfg_.hitKillGraceMs;
    session.killShooter = 0;
    session.lifeKill = false;
    session.pendingHits.clear();
  }
  session.envCheckDue = true;
  saveCargo(session);
}

// A292: a collision damage the server proved - matched with the client's report (EnvHit) of the same
// source (own ram: same station) if it came already, else expected until EnvHitAckMs
void Server::expectEnv(Session& session, int source, int ref, int zone, int amount, int64_t nowMs) {
  ++crashesProven_;
  if (source == 4) session.lastGroundMs = std::max(session.lastGroundMs, nowMs);
  for (auto it = session.envReports.begin(); it != session.envReports.end(); ++it)
    if (it->source == source && (source != 3 || it->refinery == ref) && nowMs - it->ms <= 2 * cfg_.envHitAckMs) {
      if (amount > it->amount) {
        ++crashShortfalls_;
        bookOwnDamage(session, amount - it->amount, zone, DamageKind::Collision, nowMs);
      }
      ++crashesConfirmed_;
      session.envReports.erase(it);
      return;
    }
  session.envExpects.push_back({source, ref, zone, amount, nowMs + cfg_.envHitAckMs});
}

// proven collision damage nobody reported: delivered as a hit from station 0 (type 10, the damage book)
void Server::envTick(Session& session, int64_t nowMs) {
  for (auto it = session.envExpects.begin(); it != session.envExpects.end();) {
    if (nowMs >= it->dueMs) {
      ++crashesForced_;
      deliverHits(session, 0,
                  {HitEntry{DamageKind::Collision, 0, uint8_t(it->zone), uint8_t(std::clamp(it->amount, 0, 255))}},
                  nowMs);
      it = session.envExpects.erase(it);
    } else {
      ++it;
    }
  }
}

// A292: collision damage proven from the last two accepted reports (server/crash_check.h) - not while
// towing / towed / docked, in a city, out of energy, after an animal contact or with police boats attacking (they
// stop a SARAC too), or with another SARAC near
void Server::crashCheck(Session& session, const net::SubState& before, const net::SubState& after, int64_t nowMs) {
  if (session.towing || session.towedBy || session.dockedWith || session.inCity || session.destroyed ||
      session.energyOut || cfg_.combat() || nowMs - session.animalMs < 3000 || nowMs - session.towEndedMs < 3000 ||
      session.visiting >= 0)
    return;
  const ShipInfo* si = mines_.ship(after.shipType);
  if (!si || before.shipType != after.shipType || after.shipType >= game_.classes().size()) return;
  for (const auto& [conn, other] : sessions_)
    if (&other != &session && other.loggedIn && other.hasState && !other.inCity &&
        sumDistance(other.state.pos, after.pos) < 6000)
      return;
  for (int city = 1; city <= 4; ++city)
    for (int b = 0; b < 8; ++b)
      if (police_.at(city, b).target == session.station) return;
  CrashTolerance tol{cfg_.crashStopSlack, cfg_.crashContactCm, cfg_.crashGapMs, cfg_.crashVelChange, cfg_.crashGroundCm};
  CrashEnv env;
  env.solid = [&](const Vec3& point) { return game_.insideObjectNet(point.x, point.y, point.z); };
  env.ground = [&](float x, float z) { return game_.groundHeight(x, z); };
  env.normal = [&](float x, float z) { return game_.groundNormal(x, z); };
  auto rep = [](const net::SubState& x) {
    CrashReport report;
    report.pos = {x.pos[0], x.pos[1], x.pos[2]};
    report.vel = {x.vel[0], x.vel[1], x.vel[2]};
    report.yaw = unpackAngle(x.yaw);
    report.pitch = unpackAngle(x.pitch);
    report.roll = unpackAngle(x.roll);
    report.t = x.netTime;
    report.flags = x.flags;
    return report;
  };
  const CrashReport reportBefore = rep(before), reportAfter = rep(after);
  moveLimits(session, after.shipType, nowMs);
  const int vmax = std::max(session.moveFwd, session.moveVmax), vrev = std::max(session.moveRev, 1);
  if (const int damage = objectCrashLower(reportBefore, reportAfter, si->box, vmax, vrev, env, tol); damage > 0)
    expectEnv(session, 2, 0, 1, damage, nowMs);
  if (const int damage = groundCrashLower(reportBefore, reportAfter, si->box, env, tol, session.lastGroundMs);
      damage > 0)
    expectEnv(session, 4, 0, 4, damage, nowMs);
}

// ---- A293: the police run by the server ----

const PoliceBoat* Server::policeGeo(int boat) const {
  if (policeGeo_.empty()) {
    policeGeo_.resize(32);
    for (int i = 0; i < 32; ++i)
      if (!game_.policeBoat(i, policeGeo_[size_t(i)])) {
        policeGeo_.clear();
        return nullptr;
      }
  }
  return boat >= 0 && boat < 32 ? &policeGeo_[size_t(boat)] : nullptr;
}


// FUN_0046f530 / FUN_00470c00 as far as the server surely knows them: an enemy of the boat's city (attacked it - a
// hit the server accepted, banned there without being at home or carrying its beacon), not destroyed / capsule /
// towing / towed / docked / in a city, no sight artefact (the cloak needs it), at most kPoliceMaxAbove - margin above
// the ground and inside the boat's sector even PoliceSectorMarginCm away. **approximation**: wars are left out (the
// single player has none; online they only add attacks).
bool Server::policeAggroSure(const Session& session, int boat) const {
  if (cfg_.combat() || !session.hasState || session.destroyed || session.inCity || session.towing || session.towedBy ||
      session.dockedWith)
    return false;
  if (session.state.flags & (SubState::Capsule | SubState::Sight)) return false;
  const PoliceBoat* boatGeo = policeGeo(boat);
  if (!boatGeo || !netInWorld(session.state.pos)) return false;
  const int city = boat / 8 + 1;
  bool enemy = (session.policeAttacker >> (city - 1)) & 1;
  if (!enemy && session.player.city != city && ((session.player.cityFlags >> (city - 1)) & 1)) {
    Player player = game_.emptyPlayer(session.player.saracType);
    enemy = !(inv::apply(player, game_.catalog(), session.items) &&
              (cargo::beaconCityMask(player, game_.catalog()) >> (city - 1) & 1));
  }
  if (!enemy) return false;
  const Vec3 subPos = worldOfNet(session.state.pos);
  const float margin = float(cfg_.policeSectorMarginCm);
  if (subPos.y - game_.groundHeight(subPos.x, subPos.z) > kPoliceMaxAbove - margin) return false;
  for (const Vec3& offset :
       {Vec3{0, 0, 0}, Vec3{margin, 0, 0}, Vec3{-margin, 0, 0}, Vec3{0, 0, margin}, Vec3{0, 0, -margin}})
    if (!boatGeo->inSector(subPos + offset)) return false;
  return true;
}

void Server::startChase(Session& session, int boat, const int32_t pos[3], const int16_t dir[3]) {
  const PoliceBoat* boatGeo = policeGeo(boat);
  if (!boatGeo || !netInWorld(pos)) return;
  std::erase_if(session.policeChases, [&](const PoliceChase& chase) { return chase.boat == boat; });
  PoliceChase chase;
  chase.boat = boat;
  chase.b = *boatGeo;
  chase.b.pos = worldOfNet(pos);
  Vec3 heading{dir[0] / 1024.0f, dir[1] / 1024.0f, dir[2] / 1024.0f};
  const float length = std::sqrt(heading.x * heading.x + heading.y * heading.y + heading.z * heading.z);
  chase.b.dir = length > 0.1f ? heading * (1.0f / length) : Vec3{0, 0, 1};
  chase.b.state = 2;
  chase.b.pitch = std::asin(std::clamp(chase.b.dir.y, -1.0f, 1.0f));
  chase.b.lastShotMs = -1e12;
  chase.b.aiming = false;
  chase.t = session.hasState ? session.state.netTime : 0;
  session.policeChases.push_back(chase);
}

// after each accepted report: the server's boats attacking him follow it and shoot (PoliceFire, a flight of its own);
// an attack the client's rule surely calls for starts after PoliceStartGraceMs without his 0x29; the attacker bits
// end where he is near none of the city's boats (FUN_00491a20)
void Server::policeTick(Session& session, int64_t nowMs) {
  if (!policeGeo(0) || session.destroyed || session.inCity || !netInWorld(session.state.pos)) return;
  std::erase_if(session.policeChases, [&](const PoliceChase& chase) {
    const PoliceRecord& record = police_.at(chase.boat / 8 + 1, chase.boat % 8);
    return record.state != 2 || record.target != session.station;
  });
  for (int bi = 0; bi < 32; ++bi) {  // attacks without a copy (a restart): from the record
    const PoliceRecord& record = police_.at(bi / 8 + 1, bi % 8);
    if (record.state == 2 && record.target == session.station &&
        std::none_of(session.policeChases.begin(), session.policeChases.end(),
                     [&](const PoliceChase& chase) { return chase.boat == bi; }))
      startChase(session, bi, record.pos, record.dir);
  }
  std::vector<VictimPoint> trace;
  for (const Session::MovePoint& point : session.moveHist) trace.push_back({point.pos, point.t});
  const TowerTolerance tol = towerTolerance();
  const auto chase = [&](PoliceBoat& chasingBoat, const Vec3& targetPos) { game_.policeChase(chasingBoat, targetPos); };
  for (PoliceChase& pursuit : session.policeChases) {
    const bool inFlight =
        std::any_of(session.towerSims.begin(), session.towerSims.end(), [&](const sarac::server::TowerShot& shot) {
          return shot.police == pursuit.boat && shot.result == TowerResult::Flying;
        });
    Vec3 fp, fd;
    int64_t ft = 0;
    if (!policeChaseAdvance(pursuit, trace, inFlight, chase, tol.maxGapMs, fp, fd, ft)) continue;
    PoliceFire fire;
    fire.city = uint8_t(pursuit.boat / 8 + 1);
    fire.boat = uint8_t(pursuit.boat % 8);
    fire.target = session.station;
    fire.pos[0] = wrapWorld(fp.x);
    fire.pos[1] = int32_t(std::lround(fp.y));
    fire.pos[2] = wrapWorld(fp.z);
    for (int k = 0; k < 3; ++k) fire.dir[k] = int16_t(std::lround((k == 0 ? fd.x : k == 1 ? fd.y : fd.z) * 1024));
    t_.send(session.conn, encode(fire), Delivery::Reliable);
    ++policeShotsFired_;
    session.policeShots.push_back({pursuit.boat, nowMs});
    if (cfg_.checkTowerHits) {
      PoliceBoat at = pursuit.b;
      at.pos = fp;
      at.dir = fd;
      session.towerSims.push_back(policeShot(pursuit.boat, at, nowMs, tol));
    }
  }
  const Vec3 subPos = worldOfNet(session.state.pos);
  for (int c = 0; c < 4; ++c) {  // FUN_00491a20: near none of the city's boats -> the attacker flag ends
    bool near = false;
    for (int n = 0; n < 8 && !near; ++n) near = policeGeo(c * 8 + n)->nearZone(subPos);
    if (!near) session.policeAttacker &= uint8_t(~(1u << c));
  }
  for (int bi = 0; bi < 32; ++bi) {
    PoliceRecord& record = police_.at(bi / 8 + 1, bi % 8);
    int64_t& due = session.policeDueMs[size_t(bi)];
    const bool free =
        record.state != 2 && !(record.state == 4 && nowMs - record.time < 60000) && (session.policeObserved >> bi & 1);
    if (!free || !policeAggroSure(session, bi)) {
      due = -1;
      continue;
    }
    if (due < 0) due = nowMs;
    if (nowMs - due < cfg_.policeStartGraceMs) continue;
    // the client should have reported the attack (0x29) - the server starts it on the boat's patrol line next to
    // him (**approximation**: the patrol place of the client's clock is not known), heading at him
    due = -1;
    const PoliceBoat& boatGeo = *policeGeo(bi);
    float along = 0, across = 0;
    boatGeo.toLocal(subPos.x, subPos.z, along, across);
    Vec3 at = boatGeo.toWorld(std::clamp(along, -boatGeo.len / 2, boatGeo.len / 2), boatGeo.offset);
    at.y = game_.groundHeight(at.x, at.z) + 500;
    Vec3 heading = subPos - at;
    const float dl = std::sqrt(heading.x * heading.x + heading.z * heading.z);
    heading = dl > 1 ? Vec3{heading.x / dl, 0, heading.z / dl} : Vec3{0, 0, 1};
    record.state = 2;
    record.target = session.station;
    record.pos[0] = wrapWorld(at.x);
    record.pos[1] = int32_t(std::lround(at.y));
    record.pos[2] = wrapWorld(at.z);
    record.dir[0] = int16_t(std::lround(heading.x * 1024));
    record.dir[1] = 0;
    record.dir[2] = int16_t(std::lround(heading.z * 1024));
    record.time = nowMs;
    police_.changed();
    ++policeForcedStarts_;
    sendToObservers(bi / 8 + 1, bi % 8, encode(policeState(bi / 8 + 1, bi % 8, 0)), &session, true);
    startChase(session, bi, record.pos, record.dir);
  }
}

// ---- A291: tower torpedoes flown by the server, environment hits of the clients ----

// EnvHit: the client's world dealt damage to its own SARAC (source 1: a tower torpedo of refinery ref). Taken only for
// a shot the server fired at this station within TowerKillSeconds, once per shot, with that shot's damage and type
// 0x11; booked on the server's copy at once (inv::applyDamage, like a confirmed hit) - the next cargo report must
// hold it. A sure hit of the server's flight is matched by it.
void Server::onEnvHit(Session& sender, const std::vector<uint8_t>& data, int64_t nowMs) {
  auto msg = decodeEnvHit(data);
  if (!msg) return reject(sender, static_cast<int>(RejectReason::BadMessage), "malformed environment hit");
  if (msg->source >= 2 && msg->source <= 4) {
    // A292: collision damage (2 object, 3 own ram damage at station ref, 4 ground) - type 10, the zone of
    // the client's hit (objects / ram: 1 or 2 by the point, ground 4); booked at once (it only costs the sender),
    // matched with a damage the server proved (a shortfall is booked on top)
    const bool zoneOk = msg->source == 4 ? msg->zone == 4 : (msg->zone == 1 || msg->zone == 2);
    if (!sender.hasState || sender.destroyed || sender.inCity || sender.killDueMs >= 0 ||
        msg->kind != DamageKind::Collision || !zoneOk || msg->amount == 0) {
      ++refusedEnvHits_;
      return;
    }
    bookOwnDamage(sender, msg->amount, msg->zone, msg->kind, nowMs);
    ++envHitsBooked_;
    if (msg->source == 4) sender.lastGroundMs = nowMs;
    std::erase_if(sender.envReports, [&](const Session::EnvReport& report) {
      return report.source != 1 && nowMs - report.ms > 2 * cfg_.envHitAckMs;
    });
    for (auto it = sender.envExpects.begin(); it != sender.envExpects.end(); ++it)
      if (it->source == msg->source && (msg->source != 3 || it->ref == msg->ref)) {
        if (it->amount > msg->amount) {
          ++crashShortfalls_;
          bookOwnDamage(sender, it->amount - msg->amount, it->zone, DamageKind::Collision, nowMs);
        }
        ++crashesConfirmed_;
        sender.envExpects.erase(it);
        return;
      }
    sender.envReports.push_back({msg->ref, nowMs, msg->source, msg->amount});
    return;
  }
  if (msg->source == 5) {
    // A293: a police torpedo (ref = boat (city - 1) * 8 + n): a shot of that boat at him within
    // PoliceHitWindowMs, once per shot, type 2, damage 100; booked and matched with the server's flight
    const int64_t pw = cfg_.policeHitWindowMs;
    std::erase_if(sender.policeShots, [&](const Session::PoliceShotRec& shot) { return nowMs - shot.ms > pw; });
    std::erase_if(sender.policeUsed, [&](const Session::PoliceShotRec& shot) { return nowMs - shot.ms > pw; });
    std::erase_if(sender.envReports,
                  [&](const Session::EnvReport& report) { return report.source == 5 && nowMs - report.ms > pw; });
    const int boat = msg->ref;
    const auto shots = std::count_if(sender.policeShots.begin(), sender.policeShots.end(),
                                     [&](const auto& shot) { return shot.boat == boat; });
    const auto used = std::count_if(sender.policeUsed.begin(), sender.policeUsed.end(),
                                    [&](const auto& shot) { return shot.boat == boat; });
    const bool ok = !cfg_.combat() && sender.hasState && !sender.destroyed && !sender.inCity && sender.killDueMs < 0 &&
                    boat < 32 && msg->kind == kPoliceTorpedoType && msg->zone <= 6 &&
                    msg->amount == kPoliceTorpedoDamage && shots > used;
    if (!ok) {
      ++refusedEnvHits_;
      return;
    }
    bookOwnDamage(sender, msg->amount, msg->zone, msg->kind, nowMs);
    ++envHitsBooked_;
    sender.policeUsed.push_back({boat, nowMs});
    for (auto it = sender.towerSims.begin(); it != sender.towerSims.end(); ++it)
      if (it->police == boat && it->result == TowerResult::Hit) {
        sender.towerSims.erase(it);
        ++policeHitsConfirmed_;
        return;
      }
    sender.envReports.push_back({boat, nowMs, 5, msg->amount});
    return;
  }
  const int64_t window = int64_t{refRules_.towerKillSeconds} * 1000;
  std::erase_if(sender.envUsed, [&](const Session::EnvReport& report) { return nowMs - report.ms > window; });
  std::erase_if(sender.envReports,
                [&](const Session::EnvReport& report) { return report.source == 1 && nowMs - report.ms > window; });
  const int refinery = msg->ref;
  int shots = 0, damage = -1;
  for (const Session::TowerShot& shot : sender.towerShots)
    if (shot.refinery == refinery && nowMs - shot.ms <= window) {
      ++shots;
      damage = shot.damage;
    }
  const auto used = std::count_if(sender.envUsed.begin(), sender.envUsed.end(),
                                  [&](const Session::EnvReport& report) { return report.refinery == refinery; });
  const bool ok = !cfg_.combat() && msg->source == 1 && sender.hasState && !sender.destroyed && !sender.inCity &&
                  sender.killDueMs < 0 && msg->kind == DamageKind::Tower && msg->zone <= 6 && shots > used &&
                  msg->amount == damage;
  if (!ok) {
    ++refusedEnvHits_;
    return;
  }
  bookOwnDamage(sender, msg->amount, msg->zone, msg->kind, nowMs);
  ++envHitsBooked_;
  sender.envUsed.push_back({refinery, nowMs});
  // a sure hit of the server's flight waiting for this report
  for (auto it = sender.towerSims.begin(); it != sender.towerSims.end(); ++it)
    if (it->refinery == refinery && it->result == TowerResult::Hit) {
      sender.towerSims.erase(it);
      ++towerHitsConfirmed_;
      return;
    }
  sender.envReports.push_back({refinery, nowMs});
}

// the flights of the tower torpedoes at s up to its newest accepted report
void Server::towerFlights(Session& session, int64_t nowMs) {
  const ShipInfo* si = mines_.ship(session.state.shipType);
  if (!si || session.destroyed || session.inCity || (session.state.flags & SubState::Capsule)) {
    towerSimUnsure_ += int(session.towerSims.size());
    session.towerSims.clear();
    return;
  }
  std::vector<VictimPoint> trace;
  for (const Session::MovePoint& point : session.moveHist) trace.push_back({point.pos, point.t});
  const TowerTolerance tol = towerTolerance();
  TowerEnv env;
  env.launch = [&](int refinery, int place, int up, const Vec3& target, torpedo_sim::Flight& flight, int& dmg) {
    return game_.towerLaunch(refinery, place, up, target, flight, dmg);
  };
  env.probe = [&](const torpedo_sim::Flight& flight, Vec3 pts[10], bool obj[10], bool& ground) {
    return game_.torpedoProbe(flight, pts, obj, ground);
  };
  env.chase = [&](PoliceBoat& chasingBoat, const Vec3& targetPos) { game_.policeChase(chasingBoat, targetPos); };
  env.othersNear = [&](const Vec3& point) {
    const int32_t netPos[3] = {wrapWorld(point.x), int32_t(std::lround(point.y)), wrapWorld(point.z)};
    for (const auto& [conn, other] : sessions_)
      if (&other != &session && other.loggedIn && other.hasState && !other.destroyed && !other.inCity &&
          sumDistance(other.state.pos, netPos) < tol.othersCm)
        return true;
    return false;
  };
  const float yaw = unpackAngle(session.state.yaw), pitch = unpackAngle(session.state.pitch),
              roll = unpackAngle(session.state.roll);
  // a decoy of the victim (WeaponEffect kind 0, BURST_EMITTER) after the shot may draw the torpedo
  for (auto it = session.towerSims.begin(); it != session.towerSims.end();) {
    sarac::server::TowerShot& shot = *it;
    if (shot.result == TowerResult::Flying && session.effectMs[0] >= shot.fireMs) shot.result = TowerResult::Unsure;
    const TowerResult before = shot.result;
    towerAdvance(shot, trace, yaw, pitch, roll, session.state.flags, *si, env, tol);
    if (shot.result == TowerResult::Hit && before != TowerResult::Hit) {
      const bool pol = shot.police >= 0;  // a police shot (EnvHit 5, ref = boat)
      ++(pol ? policeSureHits_ : towerSureHits_);
      shot.sureMs = nowMs;
      auto rep =
          std::find_if(session.envReports.begin(), session.envReports.end(), [&](const Session::EnvReport& report) {
            return pol ? report.source == 5 && report.refinery == shot.police
                       : report.source == 1 && report.refinery == shot.refinery;
          });
      if (rep != session.envReports.end()) {  // the victim reported it already
        session.envReports.erase(rep);
        ++(pol ? policeHitsConfirmed_ : towerHitsConfirmed_);
        it = session.towerSims.erase(it);
        continue;
      }
    }
    if (shot.result == TowerResult::Miss || shot.result == TowerResult::Unsure) {
      ++(shot.result == TowerResult::Miss ? towerSimMisses_ : towerSimUnsure_);
      it = session.towerSims.erase(it);
      continue;
    }
    ++it;
  }
}

// a sure hit not reported within TowerHitAckMs: the server delivers it (a hit from station 0, type 0x11, origin
// torpedo / guided torpedo) through the damage book - the client applies it (World::applyRemoteHit); flights without a
// report for a minute end
void Server::towerHitTick(Session& session, int64_t nowMs) {
  for (auto it = session.towerSims.begin(); it != session.towerSims.end();) {
    if (it->result == TowerResult::Hit && it->sureMs >= 0 && nowMs - it->sureMs >= cfg_.towerHitAckMs) {
      const bool pol = it->police >= 0;  // a police torpedo hits with type 2 (heavy.ob)
      ++(pol ? policeHitsForced_ : towerHitsForced_);
      const DamageKind kind = pol ? kPoliceTorpedoType : DamageKind::Tower;
      deliverHits(session, 0, {HitEntry{kind, uint8_t(it->guided ? 2 : 1), uint8_t(it->face), uint8_t(it->damage)}},
                  nowMs);
      it = session.towerSims.erase(it);
    } else if (nowMs - it->fireMs > 60000) {
      ++towerSimUnsure_;
      it = session.towerSims.erase(it);
    } else {
      ++it;
    }
  }
}

// ---- refineries (the original server*) ----

}  // namespace sarac::server
