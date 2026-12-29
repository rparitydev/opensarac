// Life support: oxygen and energy consumption, docs/gameplay/05_life_support.md. Original CARGO_SPACE FUN_00415f30 (called
// every 20 ms tick from the player update FUN_004b66a0) and the container functions of OXYGEN_BALLOON /
// POWER_STORAGE (FUN_0042ca50 / FUN_0042cac0, FUN_0042cd90 / FUN_0042ced0). The accumulators are globals there
// (DAT_0061fe10 oxygen, DAT_0061fe18 energy).
//   oxygen per tick: 20 / (60000 / OxygenUnitsPerMinute); at >= 1 the first installed non-empty balloon loses 1 unit.
//     Without oxygen the accumulator still runs up to 1.0 (reserve, FUN_0042cac0).
//   energy per tick, everything "per minute" / 3000: 0.1 base (Player+0x1BC == 0: not towed, A73), engine on: |throttle| * rate / 100
//     + 0.1, light mode 1: 0.1, 2: 0.05, plus active devices of type 10 (+0xC0); at >= 1 one unit from a storage.
//   Remaining time (status +0x37C / +0x380, HUD "%3d" minutes, FUN_0043f510): fill * 60000 / rate (+ reserve).
//   Oxygen 0 -> Player+0x190 (destroyed, escape capsule), energy 0 -> text 200 "Deine Energie ist zu Ende", engines off.
#pragma once
#include "game/ship.h"
#include "game/sub.h"

namespace sarac {

class LifeSupport {
 public:
  struct Input {
    bool engines = false;
    int throttlePct = 0;   // Player+0x15C (max +0x230 = 100)
    int lightMode = 0;     // Player+0x210 (lights not modelled: 0)
    bool docked = false;   // Player+0x1BC: towed by another SARAC (only the network handler writes it, A73)
    int artifacts = 0;     // FUN_00418d20: installed objects of group 10 (artifacts), +0xC0 = 3.0 per minute each
    // A285: the server's lower bound of the action costs the client takes in whole units (ShipSystems::
    // usePower) - a running jammer kJammerPerMin; the client keeps 0 (it pays the units itself)
    double extraPerMin = 0;
  };
  // FUN_0045fdc0 / FUN_0041f3e0: a running jammer costs 2 units at switching on and 2 every 10000 ms
  static constexpr double kJammerPerMin = 12.0;
  // advances whole 20 ms ticks; returns true while the state changed (fill levels)
  void update(ShipSystems& ship, const ShipClass& cls, const Input& in, float dt);
  // the number of whole 20 ms ticks due after dt seconds (the accumulator keeps the rest); update() runs that many
  // tick() calls - World uses it to run the tank leaks in the same ticks
  int dueTicks(float dt);
  void tick(ShipSystems& ship, const ShipClass& cls, const Input& in);  // one 20 ms step
  static double energyPerMinute(const ShipClass& cls, const Input& in);
  int oxygenUnits(const ShipSystems& ship) const;
  int energyUnits(const ShipSystems& ship) const;
  // remaining minutes as shown in the HUD (FUN_00416fd0 / FUN_00417060 totals / 60000); energy -1 = no storage ("999")
  int oxygenMinutes(const ShipSystems& ship, const ShipClass& cls) const;
  int energyMinutes(const ShipSystems& ship, const ShipClass& cls, const Input& in) const;
  bool outOfOxygen(const ShipSystems& ship) const { return oxygenUnits(ship) == 0 && o2Acc_ >= 1.0; }
  bool outOfEnergy(const ShipSystems& ship) const { return energyUnits(ship) == 0 && powerAcc_ >= 1.0; }
  void debugEmptyReserve() { powerAcc_ = 1.0; }  // tests
  void reset() { o2Acc_ = powerAcc_ = 0; tickAcc_ = 0; }
  // A285: the server follows a unit the client reported used up - its own accumulator starts again there
  void restartOxygen() { o2Acc_ = 0; }
  void restartEnergy() { powerAcc_ = 0; }

 private:
  double o2Acc_ = 0, powerAcc_ = 0;  // DAT_0061fe10 / DAT_0061fe18
  float tickAcc_ = 0;
};

}  // namespace sarac
