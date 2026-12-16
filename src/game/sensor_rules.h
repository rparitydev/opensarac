// Noise and sensitivity of a SARAC (FUN_004bfab0 / FUN_00415a10), shared by the client (World::sensorValues) and the
// multiplayer server (A288): the noise the others' sonar hears is computed by the server from the
// reported throttle, silent running and relief sonar and its own copy of the ducts instead of being taken as reported.
#pragma once
#include "game/ship.h"
#include "game/sub.h"

namespace sarac {

struct SensorValues { int noise = 0, sensitivity = 0; };

// silent: silent running (+0x270, key Q); relief: the relief sonar active (FUN_004be720 - the caller checks capsule,
// silent running, dormancy and energy); throttle: +0x15C; ship: the ducts (slot 27 tanks of kind 2), may be null
inline SensorValues sensorValuesOf(const ShipClass& c, bool silent, int throttle, bool relief, const ShipSystems* ship) {
  SensorValues r;
  if (silent) {
    r.noise = c.noisePercent * 25 / 100;
    r.sensitivity = c.sensitivityPercent * 150 / 100;
    return r;
  }
  if (!relief) {
    r.noise = 50; r.sensitivity = 125;
    if (throttle > 50) { r.noise = throttle; r.sensitivity = 175 - throttle; }
  } else {
    r.noise = 100; r.sensitivity = 100;
    if (throttle > 75) { r.noise = throttle + 25; r.sensitivity = 175 - throttle; }
  }
  if (ship)  // FUN_00415a10: ducts in slot 27, vtable +0x24C / +0x250, ftol(f * v + 0.4)
    for (int s = 0; s < int(ship->slots().size()); ++s)
      if (const ShipSystems::Tank* t = ship->tank(s); t && t->kind == 2) {
        double fn = 1.2, fs = 0.8;  // ACCELERATING_DUCTS FUN_0055aec0 / FUN_0055aed0
        if (t->speedFactor < 1.0) {  // STEALTH_DUCTS FUN_0055afd0 / FUN_0055aff0 with the efficiency FUN_00430020
          const int d = ship->tankDamagePercent(s);
          const double e = d <= 50 ? 1.0 : d >= 100 ? 0.0 : (100 - d) * 0.02;
          fn = 1.0 - e * 0.2; fs = 1.0 + e * 0.2;
        }
        r.noise = int(fn * r.noise + 0.4);
        r.sensitivity = int(fs * r.sensitivity + 0.4);
      }
  r.noise = c.noisePercent * r.noise / 100;
  r.sensitivity = c.sensitivityPercent * r.sensitivity / 100;
  return r;
}

}  // namespace sarac
