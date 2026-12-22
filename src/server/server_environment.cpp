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
void Server::bookOwnDamage(Session& s, int amount, int zone, int kind, int64_t nowMs) {
  Player p;
  if (!game_.playerOf(s.player.saracType, s.items, s.ship, p)) return;
  inv::applyDamage(p, game_.catalog(), amount, zone, kind, cfg_.hitKlpPad + int(s.granted.size()));
  s.items = inv::itemsOf(p);
  if (s.shipKnown) s.ship = inv::shipOf(p);
  if (p.ship.destroyed() && s.killDueMs < 0) {  // FUN_004bf7b0: the client destroys itself and reports it (else the server does)
    s.killDueMs = nowMs + cfg_.hitKillGraceMs;
    s.killShooter = 0;
    s.lifeKill = false;
    s.pendingHits.clear();
  }
  s.envCheckDue = true;
  saveCargo(s);
}

// A292: a collision damage the server proved - matched with the client's report (EnvHit) of the same
// source (own ram: same station) if it came already, else expected until EnvHitAckMs
void Server::expectEnv(Session& s, int source, int ref, int zone, int amount, int64_t nowMs) {
  ++crashesProven_;
  if (source == 4) s.lastGroundMs = std::max(s.lastGroundMs, nowMs);
  for (auto it = s.envReports.begin(); it != s.envReports.end(); ++it)
    if (it->source == source && (source != 3 || it->refinery == ref) && nowMs - it->ms <= 2 * cfg_.envHitAckMs) {
      if (amount > it->amount) {
        ++crashShortfalls_;
        bookOwnDamage(s, amount - it->amount, zone, 10, nowMs);
      }
      ++crashesConfirmed_;
      s.envReports.erase(it);
      return;
    }
  s.envExpects.push_back({source, ref, zone, amount, nowMs + cfg_.envHitAckMs});
}

// proven collision damage nobody reported: delivered as a hit from station 0 (type 10, the damage book)
void Server::envTick(Session& s, int64_t nowMs) {
  for (auto it = s.envExpects.begin(); it != s.envExpects.end();) {
    if (nowMs >= it->dueMs) {
      ++crashesForced_;
      deliverHits(s, 0, {HitEntry{10, 0, uint8_t(it->zone), uint8_t(std::clamp(it->amount, 0, 255))}}, nowMs);
      it = s.envExpects.erase(it);
    } else {
      ++it;
    }
  }
}

// A292: collision damage proven from the last two accepted reports (server/crash_check.h) - not while
// towing / towed / docked, in a city, out of energy, after an animal contact or with police boats attacking (they
// stop a SARAC too), or with another SARAC near
void Server::crashCheck(Session& s, const net::SubState& before, const net::SubState& m, int64_t nowMs) {
  if (s.towing || s.towedBy || s.dockedWith || s.inCity || s.destroyed || s.energyOut || cfg_.combat() ||
      nowMs - s.animalMs < 3000 || nowMs - s.towEndedMs < 3000 || s.visiting >= 0)
    return;
  const ShipInfo* si = mines_.ship(m.shipType);
  if (!si || before.shipType != m.shipType || m.shipType >= game_.classes().size()) return;
  for (const auto& [c, v] : sessions_)
    if (&v != &s && v.loggedIn && v.hasState && !v.inCity && sumDistance(v.state.pos, m.pos) < 6000) return;
  for (int city = 1; city <= 4; ++city)
    for (int b = 0; b < 8; ++b)
      if (police_.at(city, b).target == s.station) return;
  CrashTolerance tol{cfg_.crashStopSlack, cfg_.crashContactCm, cfg_.crashGapMs, cfg_.crashVelChange, cfg_.crashGroundCm};
  CrashEnv env;
  env.solid = [&](const Vec3& p) { return game_.insideObjectNet(p.x, p.y, p.z); };
  env.ground = [&](float x, float z) { return game_.groundHeight(x, z); };
  env.normal = [&](float x, float z) { return game_.groundNormal(x, z); };
  auto rep = [](const net::SubState& x) {
    CrashReport r;
    r.pos = {x.pos[0], x.pos[1], x.pos[2]};
    r.vel = {x.vel[0], x.vel[1], x.vel[2]};
    r.yaw = unpackAngle(x.yaw);
    r.pitch = unpackAngle(x.pitch);
    r.roll = unpackAngle(x.roll);
    r.t = x.netTime;
    r.flags = x.flags;
    return r;
  };
  const CrashReport a = rep(before), b = rep(m);
  moveLimits(s, m.shipType, nowMs);
  const int vmax = std::max(s.moveFwd, s.moveVmax), vrev = std::max(s.moveRev, 1);
  if (const int d = objectCrashLower(a, b, si->box, vmax, vrev, env, tol); d > 0) expectEnv(s, 2, 0, 1, d, nowMs);
  if (const int d = groundCrashLower(a, b, si->box, env, tol, s.lastGroundMs); d > 0)
    expectEnv(s, 4, 0, 4, d, nowMs);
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
bool Server::policeAggroSure(const Session& s, int boat) const {
  if (cfg_.combat() || !s.hasState || s.destroyed || s.inCity || s.towing || s.towedBy || s.dockedWith) return false;
  if (s.state.flags & (SubState::Capsule | SubState::Sight)) return false;
  const PoliceBoat* b = policeGeo(boat);
  if (!b || !netInWorld(s.state.pos)) return false;
  const int c = boat / 8 + 1;
  bool enemy = (s.policeAttacker >> (c - 1)) & 1;
  if (!enemy && s.player.city != c && ((s.player.cityFlags >> (c - 1)) & 1)) {
    Player p = game_.emptyPlayer(s.player.saracType);
    enemy = !(inv::apply(p, game_.catalog(), s.items) && (cargo::beaconCityMask(p, game_.catalog()) >> (c - 1) & 1));
  }
  if (!enemy) return false;
  const Vec3 v = worldOfNet(s.state.pos);
  const float m = float(cfg_.policeSectorMarginCm);
  if (v.y - game_.groundHeight(v.x, v.z) > kPoliceMaxAbove - m) return false;
  for (const Vec3& d : {Vec3{0, 0, 0}, Vec3{m, 0, 0}, Vec3{-m, 0, 0}, Vec3{0, 0, m}, Vec3{0, 0, -m}})
    if (!b->inSector(v + d)) return false;
  return true;
}

void Server::startChase(Session& s, int boat, const int32_t pos[3], const int16_t dir[3]) {
  const PoliceBoat* g = policeGeo(boat);
  if (!g || !netInWorld(pos)) return;
  std::erase_if(s.policeChases, [&](const PoliceChase& c) { return c.boat == boat; });
  PoliceChase c;
  c.boat = boat;
  c.b = *g;
  c.b.pos = worldOfNet(pos);
  Vec3 d{dir[0] / 1024.0f, dir[1] / 1024.0f, dir[2] / 1024.0f};
  const float l = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
  c.b.dir = l > 0.1f ? d * (1.0f / l) : Vec3{0, 0, 1};
  c.b.state = 2;
  c.b.pitch = std::asin(std::clamp(c.b.dir.y, -1.0f, 1.0f));
  c.b.lastShotMs = -1e12;
  c.b.aiming = false;
  c.t = s.hasState ? s.state.netTime : 0;
  s.policeChases.push_back(c);
}

// after each accepted report: the server's boats attacking him follow it and shoot (PoliceFire, a flight of its own);
// an attack the client's rule surely calls for starts after PoliceStartGraceMs without his 0x29; the attacker bits
// end where he is near none of the city's boats (FUN_00491a20)
void Server::policeTick(Session& s, int64_t nowMs) {
  if (!policeGeo(0) || s.destroyed || s.inCity || !netInWorld(s.state.pos)) return;
  std::erase_if(s.policeChases, [&](const PoliceChase& c) {
    const PoliceRecord& r = police_.at(c.boat / 8 + 1, c.boat % 8);
    return r.state != 2 || r.target != s.station;
  });
  for (int bi = 0; bi < 32; ++bi) {  // attacks without a copy (a restart): from the record
    const PoliceRecord& r = police_.at(bi / 8 + 1, bi % 8);
    if (r.state == 2 && r.target == s.station &&
        std::none_of(s.policeChases.begin(), s.policeChases.end(), [&](const PoliceChase& c) { return c.boat == bi; }))
      startChase(s, bi, r.pos, r.dir);
  }
  std::vector<VictimPoint> trace;
  for (const Session::MovePoint& h : s.moveHist) trace.push_back({h.pos, h.t});
  const TowerTolerance tol = towerTolerance();
  const auto chase = [&](PoliceBoat& b, const Vec3& v) { game_.policeChase(b, v); };
  for (PoliceChase& c : s.policeChases) {
    const bool inFlight = std::any_of(s.towerSims.begin(), s.towerSims.end(), [&](const sarac::server::TowerShot& t) {
      return t.police == c.boat && t.result == TowerResult::Flying;
    });
    Vec3 fp, fd;
    int64_t ft = 0;
    if (!policeChaseAdvance(c, trace, inFlight, chase, tol.maxGapMs, fp, fd, ft)) continue;
    PoliceFire m;
    m.city = uint8_t(c.boat / 8 + 1);
    m.boat = uint8_t(c.boat % 8);
    m.target = s.station;
    m.pos[0] = wrapWorld(fp.x);
    m.pos[1] = int32_t(std::lround(fp.y));
    m.pos[2] = wrapWorld(fp.z);
    for (int k = 0; k < 3; ++k)
      m.dir[k] = int16_t(std::lround((k == 0 ? fd.x : k == 1 ? fd.y : fd.z) * 1024));
    t_.send(s.conn, encode(m), Delivery::Reliable);
    ++policeShotsFired_;
    s.policeShots.push_back({c.boat, nowMs});
    if (cfg_.checkTowerHits) {
      PoliceBoat at = c.b;
      at.pos = fp;
      at.dir = fd;
      s.towerSims.push_back(policeShot(c.boat, at, nowMs, tol));
    }
  }
  const Vec3 v = worldOfNet(s.state.pos);
  for (int c = 0; c < 4; ++c) {  // FUN_00491a20: near none of the city's boats -> the attacker flag ends
    bool near = false;
    for (int n = 0; n < 8 && !near; ++n) near = policeGeo(c * 8 + n)->nearZone(v);
    if (!near) s.policeAttacker &= uint8_t(~(1u << c));
  }
  for (int bi = 0; bi < 32; ++bi) {
    PoliceRecord& r = police_.at(bi / 8 + 1, bi % 8);
    int64_t& due = s.policeDueMs[size_t(bi)];
    const bool free = r.state != 2 && !(r.state == 4 && nowMs - r.time < 60000) && (s.policeObserved >> bi & 1);
    if (!free || !policeAggroSure(s, bi)) {
      due = -1;
      continue;
    }
    if (due < 0) due = nowMs;
    if (nowMs - due < cfg_.policeStartGraceMs) continue;
    // the client should have reported the attack (0x29) - the server starts it on the boat's patrol line next to
    // him (**approximation**: the patrol place of the client's clock is not known), heading at him
    due = -1;
    const PoliceBoat& g = *policeGeo(bi);
    float u = 0, w = 0;
    g.toLocal(v.x, v.z, u, w);
    Vec3 at = g.toWorld(std::clamp(u, -g.len / 2, g.len / 2), g.offset);
    at.y = game_.groundHeight(at.x, at.z) + 500;
    Vec3 d = v - at;
    const float dl = std::sqrt(d.x * d.x + d.z * d.z);
    d = dl > 1 ? Vec3{d.x / dl, 0, d.z / dl} : Vec3{0, 0, 1};
    r.state = 2;
    r.target = s.station;
    r.pos[0] = wrapWorld(at.x);
    r.pos[1] = int32_t(std::lround(at.y));
    r.pos[2] = wrapWorld(at.z);
    r.dir[0] = int16_t(std::lround(d.x * 1024));
    r.dir[1] = 0;
    r.dir[2] = int16_t(std::lround(d.z * 1024));
    r.time = nowMs;
    police_.changed();
    ++policeForcedStarts_;
    sendToObservers(bi / 8 + 1, bi % 8, encode(policeState(bi / 8 + 1, bi % 8, 0)), &s, true);
    startChase(s, bi, r.pos, r.dir);
  }
}

// ---- A291: tower torpedoes flown by the server, environment hits of the clients ----

// EnvHit: the client's world dealt damage to its own SARAC (source 1: a tower torpedo of refinery ref). Taken only for
// a shot the server fired at this station within TowerKillSeconds, once per shot, with that shot's damage and type
// 0x11; booked on the server's copy at once (inv::applyDamage, like a confirmed hit) - the next cargo report must
// hold it. A sure hit of the server's flight is matched by it.
void Server::onEnvHit(Session& s, const std::vector<uint8_t>& data, int64_t nowMs) {
  auto m = decodeEnvHit(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed environment hit");
  if (m->source >= 2 && m->source <= 4) {
    // A292: collision damage (2 object, 3 own ram damage at station ref, 4 ground) - type 10, the zone of
    // the client's hit (objects / ram: 1 or 2 by the point, ground 4); booked at once (it only costs the sender),
    // matched with a damage the server proved (a shortfall is booked on top)
    const bool zoneOk = m->source == 4 ? m->zone == 4 : (m->zone == 1 || m->zone == 2);
    if (!s.hasState || s.destroyed || s.inCity || s.killDueMs >= 0 || m->kind != 10 || !zoneOk || m->amount == 0) {
      ++refusedEnvHits_;
      return;
    }
    bookOwnDamage(s, m->amount, m->zone, m->kind, nowMs);
    ++envHitsBooked_;
    if (m->source == 4) s.lastGroundMs = nowMs;
    std::erase_if(s.envReports, [&](const Session::EnvReport& e) { return e.source != 1 && nowMs - e.ms > 2 * cfg_.envHitAckMs; });
    for (auto it = s.envExpects.begin(); it != s.envExpects.end(); ++it)
      if (it->source == m->source && (m->source != 3 || it->ref == m->ref)) {
        if (it->amount > m->amount) {
          ++crashShortfalls_;
          bookOwnDamage(s, it->amount - m->amount, it->zone, 10, nowMs);
        }
        ++crashesConfirmed_;
        s.envExpects.erase(it);
        return;
      }
    s.envReports.push_back({m->ref, nowMs, m->source, m->amount});
    return;
  }
  if (m->source == 5) {
    // A293: a police torpedo (ref = boat (city - 1) * 8 + n): a shot of that boat at him within
    // PoliceHitWindowMs, once per shot, type 2, damage 100; booked and matched with the server's flight
    const int64_t pw = cfg_.policeHitWindowMs;
    std::erase_if(s.policeShots, [&](const Session::PoliceShotRec& e) { return nowMs - e.ms > pw; });
    std::erase_if(s.policeUsed, [&](const Session::PoliceShotRec& e) { return nowMs - e.ms > pw; });
    std::erase_if(s.envReports, [&](const Session::EnvReport& e) { return e.source == 5 && nowMs - e.ms > pw; });
    const int b = m->ref;
    const auto shots = std::count_if(s.policeShots.begin(), s.policeShots.end(), [&](const auto& e) { return e.boat == b; });
    const auto used = std::count_if(s.policeUsed.begin(), s.policeUsed.end(), [&](const auto& e) { return e.boat == b; });
    const bool ok = !cfg_.combat() && s.hasState && !s.destroyed && !s.inCity && s.killDueMs < 0 && b < 32 &&
                    m->kind == kPoliceTorpedoType && m->zone <= 6 && m->amount == kPoliceTorpedoDamage && shots > used;
    if (!ok) {
      ++refusedEnvHits_;
      return;
    }
    bookOwnDamage(s, m->amount, m->zone, m->kind, nowMs);
    ++envHitsBooked_;
    s.policeUsed.push_back({b, nowMs});
    for (auto it = s.towerSims.begin(); it != s.towerSims.end(); ++it)
      if (it->police == b && it->result == TowerResult::Hit) {
        s.towerSims.erase(it);
        ++policeHitsConfirmed_;
        return;
      }
    s.envReports.push_back({b, nowMs, 5, m->amount});
    return;
  }
  const int64_t window = int64_t{refRules_.towerKillSeconds} * 1000;
  std::erase_if(s.envUsed, [&](const Session::EnvReport& e) { return nowMs - e.ms > window; });
  std::erase_if(s.envReports, [&](const Session::EnvReport& e) { return e.source == 1 && nowMs - e.ms > window; });
  const int r = m->ref;
  int shots = 0, damage = -1;
  for (const Session::TowerShot& t : s.towerShots)
    if (t.refinery == r && nowMs - t.ms <= window) {
      ++shots;
      damage = t.damage;
    }
  const auto used = std::count_if(s.envUsed.begin(), s.envUsed.end(), [&](const Session::EnvReport& e) { return e.refinery == r; });
  const bool ok = !cfg_.combat() && m->source == 1 && s.hasState && !s.destroyed && !s.inCity && s.killDueMs < 0 &&
                  m->kind == 0x11 && m->zone <= 6 && shots > used && m->amount == damage;
  if (!ok) {
    ++refusedEnvHits_;
    return;
  }
  bookOwnDamage(s, m->amount, m->zone, m->kind, nowMs);
  ++envHitsBooked_;
  s.envUsed.push_back({r, nowMs});
  // a sure hit of the server's flight waiting for this report
  for (auto it = s.towerSims.begin(); it != s.towerSims.end(); ++it)
    if (it->refinery == r && it->result == TowerResult::Hit) {
      s.towerSims.erase(it);
      ++towerHitsConfirmed_;
      return;
    }
  s.envReports.push_back({r, nowMs});
}

// the flights of the tower torpedoes at s up to its newest accepted report
void Server::towerFlights(Session& s, int64_t nowMs) {
  const ShipInfo* si = mines_.ship(s.state.shipType);
  if (!si || s.destroyed || s.inCity || (s.state.flags & SubState::Capsule)) {
    towerSimUnsure_ += int(s.towerSims.size());
    s.towerSims.clear();
    return;
  }
  std::vector<VictimPoint> trace;
  for (const Session::MovePoint& h : s.moveHist) trace.push_back({h.pos, h.t});
  const TowerTolerance tol = towerTolerance();
  TowerEnv env;
  env.launch = [&](int r, int k, int up, const Vec3& target, torpedo_sim::Flight& f, int& dmg) {
    return game_.towerLaunch(r, k, up, target, f, dmg);
  };
  env.probe = [&](const torpedo_sim::Flight& f, Vec3 pts[10], bool obj[10], bool& ground) {
    return game_.torpedoProbe(f, pts, obj, ground);
  };
  env.chase = [&](PoliceBoat& b, const Vec3& v) { game_.policeChase(b, v); };
  env.othersNear = [&](const Vec3& p) {
    const int32_t q[3] = {wrapWorld(p.x), int32_t(std::lround(p.y)), wrapWorld(p.z)};
    for (const auto& [c, v] : sessions_)
      if (&v != &s && v.loggedIn && v.hasState && !v.destroyed && !v.inCity && sumDistance(v.state.pos, q) < tol.othersCm)
        return true;
    return false;
  };
  const float yaw = unpackAngle(s.state.yaw), pitch = unpackAngle(s.state.pitch), roll = unpackAngle(s.state.roll);
  // a decoy of the victim (WeaponEffect kind 0, BURST_EMITTER) after the shot may draw the torpedo
  for (auto it = s.towerSims.begin(); it != s.towerSims.end();) {
    sarac::server::TowerShot& t = *it;
    if (t.result == TowerResult::Flying && s.effectMs[0] >= t.fireMs) t.result = TowerResult::Unsure;
    const TowerResult before = t.result;
    towerAdvance(t, trace, yaw, pitch, roll, s.state.flags, *si, env, tol);
    if (t.result == TowerResult::Hit && before != TowerResult::Hit) {
      const bool pol = t.police >= 0;  // a police shot (EnvHit 5, ref = boat)
      ++(pol ? policeSureHits_ : towerSureHits_);
      t.sureMs = nowMs;
      auto rep = std::find_if(s.envReports.begin(), s.envReports.end(), [&](const Session::EnvReport& e) {
        return pol ? e.source == 5 && e.refinery == t.police : e.source == 1 && e.refinery == t.refinery;
      });
      if (rep != s.envReports.end()) {  // the victim reported it already
        s.envReports.erase(rep);
        ++(pol ? policeHitsConfirmed_ : towerHitsConfirmed_);
        it = s.towerSims.erase(it);
        continue;
      }
    }
    if (t.result == TowerResult::Miss || t.result == TowerResult::Unsure) {
      ++(t.result == TowerResult::Miss ? towerSimMisses_ : towerSimUnsure_);
      it = s.towerSims.erase(it);
      continue;
    }
    ++it;
  }
}

// a sure hit not reported within TowerHitAckMs: the server delivers it (a hit from station 0, type 0x11, origin
// torpedo / guided torpedo) through the damage book - the client applies it (World::applyRemoteHit); flights without a
// report for a minute end
void Server::towerHitTick(Session& s, int64_t nowMs) {
  for (auto it = s.towerSims.begin(); it != s.towerSims.end();) {
    if (it->result == TowerResult::Hit && it->sureMs >= 0 && nowMs - it->sureMs >= cfg_.towerHitAckMs) {
      const bool pol = it->police >= 0;  // a police torpedo hits with type 2 (heavy.ob)
      ++(pol ? policeHitsForced_ : towerHitsForced_);
      deliverHits(s, 0, {HitEntry{uint8_t(pol ? kPoliceTorpedoType : 0x11), uint8_t(it->guided ? 2 : 1), uint8_t(it->face),
                                  uint8_t(it->damage)}}, nowMs);
      it = s.towerSims.erase(it);
    } else if (nowMs - it->fireMs > 60000) {
      ++towerSimUnsure_;
      it = s.towerSims.erase(it);
    } else {
      ++it;
    }
  }
}

// ---- refineries (the original server*) ----

}  // namespace sarac::server
