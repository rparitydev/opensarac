// Conversion between the game's view of a submarine (game/remote.h) and the network state (net/protocol.h).
// Header-only so that sarac_game stays free of networking. docs/protocol.md
#pragma once
#include <algorithm>
#include <cmath>

#include "game/inventory.h"
#include "game/remote.h"
#include "net/protocol.h"

namespace sarac::net {

inline int32_t wrapWorld(float v) {
  const int64_t i = std::llround(static_cast<double>(v)) % kWorldSize;
  return static_cast<int32_t>(i < 0 ? i + kWorldSize : i);
}
inline int16_t clampVel(float v) { return static_cast<int16_t>(std::clamp(std::lround(v), -32767L, 32767L)); }

inline uint16_t clampSpeed(int v) { return static_cast<uint16_t>(std::clamp(v, 0, 65535)); }

inline WeaponEntry toEntry(const WeaponStep& w) {
  WeaponEntry e;
  e.type = w.type;
  e.id = w.id;
  e.pos[0] = wrapWorld(w.pos.x);
  e.pos[1] = static_cast<int32_t>(std::lround(w.pos.y));
  e.pos[2] = wrapWorld(w.pos.z);
  e.yaw = packAngle(std::atan2(w.dir.x, w.dir.z));
  e.pitch = packAngle(std::asin(std::clamp(w.dir.y, -1.0f, 1.0f)));
  e.speed = clampSpeed(w.speed);
  e.maxSpeed = clampSpeed(w.maxSpeed);
  e.roll = packAngle(w.roll);  // side row +0x98
  return e;
}
inline WeaponStep toStep(const WeaponEntry& e) {
  WeaponStep w;
  w.type = e.type;
  w.id = e.id;
  w.pos = {float(e.pos[0]), float(e.pos[1]), float(e.pos[2])};
  const float y = unpackAngle(e.yaw), p = unpackAngle(e.pitch);
  w.dir = {std::sin(y) * std::cos(p), std::sin(p), std::cos(y) * std::cos(p)};
  w.speed = e.speed;
  w.maxSpeed = e.maxSpeed;
  w.roll = unpackAngle(e.roll);
  return w;
}

inline SubState toSubState(const RemoteReport& r) {
  SubState s;
  s.netTime = r.netTime;
  s.pos[0] = wrapWorld(r.pos.x);
  s.pos[1] = static_cast<int32_t>(std::lround(r.pos.y));
  s.pos[2] = wrapWorld(r.pos.z);
  s.yaw = packAngle(r.yaw);
  s.pitch = packAngle(r.pitch);
  s.roll = packAngle(r.roll);
  s.vel[0] = clampVel(r.vel.x);
  s.vel[1] = clampVel(r.vel.y);
  s.vel[2] = clampVel(r.vel.z);
  s.shipType = static_cast<uint8_t>(std::clamp(r.shipClass, 0, 255));
  s.flags = (r.teleported ? SubState::Teleported : 0u) | (r.quiet ? SubState::Quiet : 0u) |
            (r.dockDevice ? SubState::DockDevice : 0u) | (r.capsule ? SubState::Capsule : 0u) |
            (r.throttle ? SubState::Throttle : 0u) | (r.jammer ? SubState::Jammer : 0u) |
            (r.sight ? SubState::Sight : 0u) | (r.copy ? SubState::Copy : 0u) | (r.shield ? SubState::Shield : 0u) |
            (r.blind ? SubState::Blind : 0u) | (r.chaff ? SubState::Chaff : 0u) | (r.damper ? SubState::Damper : 0u) |
            (r.engine ? SubState::Engine : 0u) | (r.turning ? SubState::Turning : 0u) | (uint32_t(r.guns & 0xF) << 16) |
            (r.silent ? SubState::Silent : 0u) | (r.relief ? SubState::Relief : 0u) |
            (r.autopilot ? SubState::Autopilot : 0u);
  s.remain = static_cast<uint8_t>(std::clamp(r.remain, 0, 100));
  s.throttlePct = static_cast<int8_t>(std::clamp(r.throttlePct, -10, 100));
  s.light = static_cast<uint8_t>(std::clamp(r.light, 0, 3));
  s.towedBy = r.towedBy;
  s.noise = static_cast<uint8_t>(std::clamp(r.noise, 0, 255));
  for (size_t i = 0; i < r.weapons.size() && i < kMaxWeaponEntries; ++i) s.weapons.push_back(toEntry(r.weapons[i]));
  if (const auto& k = r.kingpin) {
    KingpinEntry e;
    e.id = k->id;
    e.target = k->target;
    e.speed = static_cast<int16_t>(std::clamp(k->speed, -1000, 1000));
    e.dist = static_cast<uint16_t>(std::clamp(k->dist, 0, 65535));
    for (int i = 0; i < 3; ++i) {
      e.fwd[i] = static_cast<int16_t>(std::clamp(k->fwd[i], -1024, 1024));
      e.side[i] = static_cast<int16_t>(std::clamp(k->side[i], -1024, 1024));
    }
    s.kingpin = e;
  }
  return s;
}

inline RemoteReport toReport(uint16_t station, const SubState& s) {
  RemoteReport r;
  r.station = station;
  r.netTime = s.netTime;
  r.pos = {float(s.pos[0]), float(s.pos[1]), float(s.pos[2])};
  r.vel = {float(s.vel[0]), float(s.vel[1]), float(s.vel[2])};
  r.yaw = unpackAngle(s.yaw);
  r.pitch = unpackAngle(s.pitch);
  r.roll = unpackAngle(s.roll);
  r.shipClass = s.shipType;
  r.teleported = (s.flags & SubState::Teleported) != 0;
  r.quiet = (s.flags & SubState::Quiet) != 0;
  r.dockDevice = (s.flags & SubState::DockDevice) != 0;
  r.capsule = (s.flags & SubState::Capsule) != 0;
  r.throttle = (s.flags & SubState::Throttle) != 0;
  r.jammer = (s.flags & SubState::Jammer) != 0;
  r.sight = (s.flags & SubState::Sight) != 0;
  r.copy = (s.flags & SubState::Copy) != 0;
  r.shield = (s.flags & SubState::Shield) != 0;
  r.blind = (s.flags & SubState::Blind) != 0;
  r.chaff = (s.flags & SubState::Chaff) != 0;
  r.damper = (s.flags & SubState::Damper) != 0;
  r.engine = (s.flags & SubState::Engine) != 0;
  r.turning = (s.flags & SubState::Turning) != 0;
  r.silent = (s.flags & SubState::Silent) != 0;
  r.relief = (s.flags & SubState::Relief) != 0;
  r.autopilot = (s.flags & SubState::Autopilot) != 0;
  r.guns = static_cast<uint8_t>((s.flags >> 16) & 0xF);
  r.remain = s.remain;
  r.throttlePct = s.throttlePct;
  r.light = s.light;
  r.towedBy = s.towedBy;
  r.noise = s.noise;
  for (const WeaponEntry& e : s.weapons) r.weapons.push_back(toStep(e));
  if (const auto& e = s.kingpin) {
    KingpinStep k;
    k.id = e->id;
    k.target = e->target;
    k.speed = e->speed;
    k.dist = e->dist;
    for (int i = 0; i < 3; ++i) {
      k.fwd[i] = e->fwd[i];
      k.side[i] = e->side[i];
    }
    r.kingpin = k;
  }
  return r;
}

// Positions are wrapped into [0, kWorldSize) for the network; a foreign submarine is shown on the side of the world
// nearest to the viewer.
inline Vec3 nearestImage(Vec3 p, const Vec3& viewer) {
  const float w = static_cast<float>(kWorldSize);
  p.x += std::round((viewer.x - p.x) / w) * w;
  p.z += std::round((viewer.z - p.z) / w) * w;
  return p;
}

// inventory items <-> CargoState; out-of-range values are clamped, the receiver checks them
inline CargoState toCargo(int credits, int shipClass, const inv::Items& items) {
  CargoState m;
  m.credits = credits;
  m.shipClass = static_cast<uint8_t>(std::clamp(shipClass, 0, 255));
  for (const inv::Item& e : items)
    m.items.push_back({static_cast<uint8_t>(std::clamp(e.bay, 0, 255)), static_cast<uint8_t>(std::clamp(e.state, 0, 2)),
                       static_cast<int16_t>(std::clamp(e.id, 0, 32767)), static_cast<int16_t>(std::clamp(e.ammo, -1, 32767)),
                       e.fill, e.damage, e.packed, static_cast<uint16_t>(std::clamp(e.upgrades, 0, 65535))});
  return m;
}
// a remote camera of the client (Player::Camera) in the camera message and back (yaw / pitch x 100)
inline CameraEntry toCameraEntry(const Player::Camera& c) {
  CameraEntry e;
  e.name = c.name.substr(0, 30);
  e.x = static_cast<int32_t>(std::lround(c.x));
  e.y = static_cast<int32_t>(std::lround(c.y));
  e.z = static_cast<int32_t>(std::lround(c.z));
  e.yaw = static_cast<int16_t>(std::clamp(std::lround(c.yaw * 100.0f), -32767L, 32767L));
  e.pitch = static_cast<int16_t>(std::clamp(std::lround(c.pitch * 100.0f), -32767L, 32767L));
  for (int k = 0; k < 3; ++k) {
    e.rows[k] = static_cast<int16_t>(c.f[k]);
    e.rows[3 + k] = static_cast<int16_t>(c.u[k]);
    e.rows[6 + k] = static_cast<int16_t>(c.s[k]);
  }
  return e;
}
inline Player::Camera fromCameraEntry(const CameraEntry& e) {
  Player::Camera c;
  c.name = e.name;
  c.x = float(e.x);
  c.y = float(e.y);
  c.z = float(e.z);
  c.yaw = e.yaw / 100.0f;
  c.pitch = e.pitch / 100.0f;
  for (int k = 0; k < 3; ++k) {
    c.f[k] = e.rows[k];
    c.u[k] = e.rows[3 + k];
    c.s[k] = e.rows[6 + k];
  }
  return c;
}

// the ship's parts in CargoState
inline std::vector<ShipPartEntry> toShipEntries(const inv::Ship& ship) {
  std::vector<ShipPartEntry> out;
  for (const inv::ShipPart& e : ship)
    out.push_back({static_cast<uint8_t>(std::clamp(e.kind, 0, 2)), static_cast<uint8_t>(std::clamp(e.slot, 0, 255)),
                   static_cast<int16_t>(std::clamp(e.id, -1, 32767)), e.damage, e.fill,
                   static_cast<uint8_t>(std::clamp(e.upgrades, 0, 255))});
  return out;
}
inline inv::Ship fromShipEntries(const std::vector<ShipPartEntry>& v) {
  inv::Ship out;
  for (const ShipPartEntry& e : v) out.push_back({e.kind, e.slot, e.id, e.damage, e.fill, e.upgrades});
  return out;
}
inline CargoState toCargo(int credits, int shipClass, const inv::Items& items, const inv::Ship& ship) {
  CargoState m = toCargo(credits, shipClass, items);
  m.hasShip = true;
  m.ship = toShipEntries(ship);
  return m;
}

inline inv::Items fromCargo(const CargoState& m) {
  inv::Items out;
  for (const CargoItem& e : m.items) out.push_back({e.bay, e.id, e.state, e.fill, e.ammo, e.damage, e.upgrades, e.packed});
  return out;
}

}  // namespace sarac::net
