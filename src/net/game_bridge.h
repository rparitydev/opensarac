// Conversion between the game's view of a submarine (game/remote.h) and the network state (net/protocol.h).
// Header-only so that sarac_game stays free of networking. docs/protocol.md
#pragma once
#include <algorithm>
#include <cmath>

#include "game/inventory.h"
#include "game/remote.h"
#include "net/protocol.h"

namespace sarac::net {

inline int32_t wrapWorld(float coord) {
  const int64_t wrapped = std::llround(static_cast<double>(coord)) % kWorldSize;
  return static_cast<int32_t>(wrapped < 0 ? wrapped + kWorldSize : wrapped);
}
inline int16_t clampVel(float velocity) {
  return static_cast<int16_t>(std::clamp(std::lround(velocity), -32767L, 32767L));
}

inline uint16_t clampSpeed(int speed) { return static_cast<uint16_t>(std::clamp(speed, 0, 65535)); }

inline WeaponEntry toEntry(const WeaponStep& step) {
  WeaponEntry entry;
  entry.type = step.type;
  entry.id = step.id;
  entry.pos[0] = wrapWorld(step.pos.x);
  entry.pos[1] = static_cast<int32_t>(std::lround(step.pos.y));
  entry.pos[2] = wrapWorld(step.pos.z);
  entry.yaw = packAngle(std::atan2(step.dir.x, step.dir.z));
  entry.pitch = packAngle(std::asin(std::clamp(step.dir.y, -1.0f, 1.0f)));
  entry.speed = clampSpeed(step.speed);
  entry.maxSpeed = clampSpeed(step.maxSpeed);
  entry.roll = packAngle(step.roll);  // side row +0x98
  return entry;
}
inline WeaponStep toStep(const WeaponEntry& entry) {
  WeaponStep step;
  step.type = entry.type;
  step.id = entry.id;
  step.pos = {float(entry.pos[0]), float(entry.pos[1]), float(entry.pos[2])};
  const float yaw = unpackAngle(entry.yaw), pitch = unpackAngle(entry.pitch);
  step.dir = {std::sin(yaw) * std::cos(pitch), std::sin(pitch), std::cos(yaw) * std::cos(pitch)};
  step.speed = entry.speed;
  step.maxSpeed = entry.maxSpeed;
  step.roll = unpackAngle(entry.roll);
  return step;
}

inline SubState toSubState(const RemoteReport& report) {
  SubState state;
  state.netTime = report.netTime;
  state.pos[0] = wrapWorld(report.pos.x);
  state.pos[1] = static_cast<int32_t>(std::lround(report.pos.y));
  state.pos[2] = wrapWorld(report.pos.z);
  state.yaw = packAngle(report.yaw);
  state.pitch = packAngle(report.pitch);
  state.roll = packAngle(report.roll);
  state.vel[0] = clampVel(report.vel.x);
  state.vel[1] = clampVel(report.vel.y);
  state.vel[2] = clampVel(report.vel.z);
  state.shipType = static_cast<uint8_t>(std::clamp(report.shipClass, 0, 255));
  state.flags = (report.teleported ? SubState::Teleported : 0u) | (report.quiet ? SubState::Quiet : 0u) |
                (report.dockDevice ? SubState::DockDevice : 0u) | (report.capsule ? SubState::Capsule : 0u) |
                (report.throttle ? SubState::Throttle : 0u) | (report.jammer ? SubState::Jammer : 0u) |
                (report.sight ? SubState::Sight : 0u) | (report.copy ? SubState::Copy : 0u) |
                (report.shield ? SubState::Shield : 0u) | (report.blind ? SubState::Blind : 0u) |
                (report.chaff ? SubState::Chaff : 0u) | (report.damper ? SubState::Damper : 0u) |
                (report.engine ? SubState::Engine : 0u) | (report.turning ? SubState::Turning : 0u) |
                (uint32_t(report.guns & 0xF) << 16) | (report.silent ? SubState::Silent : 0u) |
                (report.relief ? SubState::Relief : 0u) | (report.autopilot ? SubState::Autopilot : 0u);
  state.remain = static_cast<uint8_t>(std::clamp(report.remain, 0, 100));
  state.throttlePct = static_cast<int8_t>(std::clamp(report.throttlePct, -10, 100));
  state.light = static_cast<uint8_t>(std::clamp(report.light, 0, 3));
  state.towedBy = report.towedBy;
  state.noise = static_cast<uint8_t>(std::clamp(report.noise, 0, 255));
  for (size_t i = 0; i < report.weapons.size() && i < kMaxWeaponEntries; ++i)
    state.weapons.push_back(toEntry(report.weapons[i]));
  if (const auto& kingpin = report.kingpin) {
    KingpinEntry entry;
    entry.id = kingpin->id;
    entry.target = kingpin->target;
    entry.speed = static_cast<int16_t>(std::clamp(kingpin->speed, -1000, 1000));
    entry.dist = static_cast<uint16_t>(std::clamp(kingpin->dist, 0, 65535));
    for (int i = 0; i < 3; ++i) {
      entry.fwd[i] = static_cast<int16_t>(std::clamp(kingpin->fwd[i], -1024, 1024));
      entry.side[i] = static_cast<int16_t>(std::clamp(kingpin->side[i], -1024, 1024));
    }
    state.kingpin = entry;
  }
  return state;
}

inline RemoteReport toReport(uint16_t station, const SubState& state) {
  RemoteReport report;
  report.station = station;
  report.netTime = state.netTime;
  report.pos = {float(state.pos[0]), float(state.pos[1]), float(state.pos[2])};
  report.vel = {float(state.vel[0]), float(state.vel[1]), float(state.vel[2])};
  report.yaw = unpackAngle(state.yaw);
  report.pitch = unpackAngle(state.pitch);
  report.roll = unpackAngle(state.roll);
  report.shipClass = state.shipType;
  report.teleported = (state.flags & SubState::Teleported) != 0;
  report.quiet = (state.flags & SubState::Quiet) != 0;
  report.dockDevice = (state.flags & SubState::DockDevice) != 0;
  report.capsule = (state.flags & SubState::Capsule) != 0;
  report.throttle = (state.flags & SubState::Throttle) != 0;
  report.jammer = (state.flags & SubState::Jammer) != 0;
  report.sight = (state.flags & SubState::Sight) != 0;
  report.copy = (state.flags & SubState::Copy) != 0;
  report.shield = (state.flags & SubState::Shield) != 0;
  report.blind = (state.flags & SubState::Blind) != 0;
  report.chaff = (state.flags & SubState::Chaff) != 0;
  report.damper = (state.flags & SubState::Damper) != 0;
  report.engine = (state.flags & SubState::Engine) != 0;
  report.turning = (state.flags & SubState::Turning) != 0;
  report.silent = (state.flags & SubState::Silent) != 0;
  report.relief = (state.flags & SubState::Relief) != 0;
  report.autopilot = (state.flags & SubState::Autopilot) != 0;
  report.guns = static_cast<uint8_t>((state.flags >> 16) & 0xF);
  report.remain = state.remain;
  report.throttlePct = state.throttlePct;
  report.light = state.light;
  report.towedBy = state.towedBy;
  report.noise = state.noise;
  for (const WeaponEntry& weapon : state.weapons) report.weapons.push_back(toStep(weapon));
  if (const auto& kingpin = state.kingpin) {
    KingpinStep step;
    step.id = kingpin->id;
    step.target = kingpin->target;
    step.speed = kingpin->speed;
    step.dist = kingpin->dist;
    for (int i = 0; i < 3; ++i) {
      step.fwd[i] = kingpin->fwd[i];
      step.side[i] = kingpin->side[i];
    }
    report.kingpin = step;
  }
  return report;
}

// Positions are wrapped into [0, kWorldSize) for the network; a foreign submarine is shown on the side of the world
// nearest to the viewer.
inline Vec3 nearestImage(Vec3 pos, const Vec3& viewer) {
  const float worldSize = static_cast<float>(kWorldSize);
  pos.x += std::round((viewer.x - pos.x) / worldSize) * worldSize;
  pos.z += std::round((viewer.z - pos.z) / worldSize) * worldSize;
  return pos;
}

// inventory items <-> CargoState; out-of-range values are clamped, the receiver checks them
inline CargoState toCargo(int credits, int shipClass, const inv::Items& items) {
  CargoState cargo;
  cargo.credits = credits;
  cargo.shipClass = static_cast<uint8_t>(std::clamp(shipClass, 0, 255));
  for (const inv::Item& item : items)
    cargo.items.push_back(
        {static_cast<uint8_t>(std::clamp(item.bay, 0, 255)), static_cast<uint8_t>(std::clamp(item.state, 0, 2)),
         static_cast<int16_t>(std::clamp(item.id, 0, 32767)), static_cast<int16_t>(std::clamp(item.ammo, -1, 32767)),
         item.fill, item.damage, item.packed, static_cast<uint16_t>(std::clamp(item.upgrades, 0, 65535))});
  return cargo;
}
// a remote camera of the client (Player::Camera) in the camera message and back (yaw / pitch x 100)
inline CameraEntry toCameraEntry(const Player::Camera& camera) {
  CameraEntry entry;
  entry.name = camera.name.substr(0, 30);
  entry.x = static_cast<int32_t>(std::lround(camera.x));
  entry.y = static_cast<int32_t>(std::lround(camera.y));
  entry.z = static_cast<int32_t>(std::lround(camera.z));
  entry.yaw = static_cast<int16_t>(std::clamp(std::lround(camera.yaw * 100.0f), -32767L, 32767L));
  entry.pitch = static_cast<int16_t>(std::clamp(std::lround(camera.pitch * 100.0f), -32767L, 32767L));
  for (int k = 0; k < 3; ++k) {
    entry.rows[k] = static_cast<int16_t>(camera.f[k]);
    entry.rows[3 + k] = static_cast<int16_t>(camera.u[k]);
    entry.rows[6 + k] = static_cast<int16_t>(camera.s[k]);
  }
  return entry;
}
inline Player::Camera fromCameraEntry(const CameraEntry& entry) {
  Player::Camera camera;
  camera.name = entry.name;
  camera.x = float(entry.x);
  camera.y = float(entry.y);
  camera.z = float(entry.z);
  camera.yaw = entry.yaw / 100.0f;
  camera.pitch = entry.pitch / 100.0f;
  for (int k = 0; k < 3; ++k) {
    camera.f[k] = entry.rows[k];
    camera.u[k] = entry.rows[3 + k];
    camera.s[k] = entry.rows[6 + k];
  }
  return camera;
}

// the ship's parts in CargoState
inline std::vector<ShipPartEntry> toShipEntries(const inv::Ship& ship) {
  std::vector<ShipPartEntry> out;
  for (const inv::ShipPart& part : ship)
    out.push_back({static_cast<uint8_t>(std::clamp(part.kind, 0, 2)),
                   static_cast<uint8_t>(std::clamp(part.slot, 0, 255)),
                   static_cast<int16_t>(std::clamp(part.id, -1, 32767)), part.damage, part.fill,
                   static_cast<uint8_t>(std::clamp(part.upgrades, 0, 255))});
  return out;
}
inline inv::Ship fromShipEntries(const std::vector<ShipPartEntry>& entries) {
  inv::Ship out;
  for (const ShipPartEntry& entry : entries)
    out.push_back({entry.kind, entry.slot, entry.id, entry.damage, entry.fill, entry.upgrades});
  return out;
}
inline CargoState toCargo(int credits, int shipClass, const inv::Items& items, const inv::Ship& ship) {
  CargoState cargo = toCargo(credits, shipClass, items);
  cargo.hasShip = true;
  cargo.ship = toShipEntries(ship);
  return cargo;
}

inline inv::Items fromCargo(const CargoState& cargo) {
  inv::Items out;
  for (const CargoItem& item : cargo.items)
    out.push_back({item.bay, item.id, item.state, item.fill, item.ammo, item.damage, item.upgrades, item.packed});
  return out;
}

}  // namespace sarac::net
