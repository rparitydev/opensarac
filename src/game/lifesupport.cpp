#include "game/lifesupport.h"

#include <cmath>
#include <cstdlib>
#include "game/tick.h"

namespace sarac {
namespace {
constexpr double kPerTick = 0.0003333333333333333;  // 20 ms / 60000 ms (per-minute values -> per tick)
constexpr double kBase = 0.1, kEngine = 0.1, kLight1 = 0.1, kLight2 = 0.05;  // DAT_005ac3c0 / 3d8 / 3c8 / 3d0
}  // namespace

double LifeSupport::energyPerMinute(const ShipClass& cls, const Input& in) {
  double e = 0;
  if (!in.docked) {
    e += kBase;
    if (in.engines) e += std::abs(double(in.throttlePct)) * cls.powerThrustPerMin / 100.0 + kEngine;
  }
  if (in.lightMode == 1) e += kLight1;
  else if (in.lightMode == 2) e += kLight2;
  e += 3.0 * in.artifacts;  // FUN_00418d20: group 10 (artifacts) installed, +0xC0 = 3.0 (FUN_004074f0 parameter)
  return e + in.extraPerMin;
}

void LifeSupport::tick(ShipSystems& ship, const ShipClass& cls, const Input& in) {
  const int n = int(ship.slots().size());
  // oxygen: FUN_0042ca50 on the first installed balloon with oxygen, else the reserve FUN_0042cac0
  const double o2 = cls.oxygenPerMin > 0 ? 20.0 / (60000.0 / cls.oxygenPerMin) : 0;
  bool used = false;
  for (int s = 0; s < n && !used; ++s)
    if (ShipSystems::Tank* t = ship.tank(s); t && t->kind == 0 && t->fill > 0) {
      o2Acc_ += o2;
      if (o2Acc_ >= 1.0) {
        o2Acc_ -= 1.0;
        --t->fill;
      }
      used = true;
    }
  if (!used && o2Acc_ <= 1.0) o2Acc_ += o2;
  // energy: FUN_0042cd90 on the first storage with energy, else FUN_0042ced0
  const double e = energyPerMinute(cls, in) * kPerTick;
  used = false;
  for (int s = 0; s < n && !used; ++s)
    if (ShipSystems::Tank* t = ship.tank(s); t && t->kind == 1 && t->fill > 0) {
      powerAcc_ += e;
      if (powerAcc_ >= 1.0) {
        powerAcc_ -= 1.0;
        --t->fill;
      }
      used = true;
    }
  if (!used && powerAcc_ <= 1.0) powerAcc_ += e;
  // leaking of damaged containers (FUN_0042c980 / FUN_0042ccc0, > 80 % damage) - tanks take no damage yet
}

int LifeSupport::dueTicks(float dt) {
  int ticks = 0;
  tickAcc_ += dt;
  while (tickAcc_ >= kTickSeconds) {
    tickAcc_ -= kTickSeconds;
    ++ticks;
  }
  return ticks;
}

void LifeSupport::update(ShipSystems& ship, const ShipClass& cls, const Input& in, float dt) {
  for (int ticks = dueTicks(dt); ticks > 0; --ticks) tick(ship, cls, in);
}

int LifeSupport::oxygenUnits(const ShipSystems& ship) const {
  int u = 0;
  for (int s = 0; s < int(ship.slots().size()); ++s)
    if (const ShipSystems::Tank* t = ship.tank(s); t && t->kind == 0) u += t->fill;
  return u;
}
int LifeSupport::energyUnits(const ShipSystems& ship) const {
  int u = 0;
  for (int s = 0; s < int(ship.slots().size()); ++s)
    if (const ShipSystems::Tank* t = ship.tank(s); t && t->kind == 1) u += t->fill;
  return u;
}

int LifeSupport::oxygenMinutes(const ShipSystems& ship, const ShipClass& cls) const {
  if (cls.oxygenPerMin <= 0) return 999;
  // FUN_0042cb00 per balloon: fill / (1 / msPerUnit) (undamaged) + reserve FUN_0042cbb0 while the accumulator < 1
  const double ms = (oxygenUnits(ship) + (o2Acc_ < 1.0 ? 1.0 - o2Acc_ : 0.0)) * 60000.0 / cls.oxygenPerMin;
  return int(ms / 60000.0);
}
int LifeSupport::energyMinutes(const ShipSystems& ship, const ShipClass& cls, const Input& in) const {
  const double perMin = energyPerMinute(cls, in);
  if (perMin <= 0) return -1;  // nothing consumes: "999" (FUN_00417060 -> -1)
  const double units = energyUnits(ship) + (powerAcc_ < 1.0 ? 1.0 - powerAcc_ : 0.0);
  return int(units / perMin);
}

}  // namespace sarac
