// Smoke and sparks (FUN_004bac10 own SARAC in the cabin views, FUN_00521c60 the movers): the own SARAC smokes for
// 1000 ms after the sonic emitter (+0x1F8 / +0x1FC, FUN_00533850) and sparks for 3000 ms after an anti-artefact
// weapon (+0x200 / +0x204, FUN_00535790); animals, police boats and transport ships in the emitter's reach smoke too.
// The places of the puffs and the sprites are the world's.
#pragma once
#include <vector>

namespace sarac {

constexpr int kSmokeMs = 1000, kSparkMs = 3000;

// the clock of a puff trail: time left and the time to the next puff
struct PuffClock {
  int ms = 0, next = 0;
  void start(int forMs) {
    ms = forMs;
    next = 0;
  }
  // one 20-ms tick while it runs; true when a puff is due (the caller makes it and sets `next`: smoke rand(30, 60),
  // sparks rand(20, 30))
  bool tick() {
    if (ms <= 0) return false;
    ms -= 20;
    next -= 20;
    return next < 1;
  }
};

// another object smoking: an animal index, a police boat index or a transport ship (Transport::id, 0 none)
struct Smoker {
  int animal = -1, boat = -1, transport = 0;
  PuffClock clock;
  bool over() const { return clock.ms <= 0; }
};

struct SmokeTrails {
  PuffClock smoke, sparks;      // the own SARAC
  std::vector<Smoker> smokers;  // other objects
  void startSmoke() { smoke.start(kSmokeMs); }
  void startSparks() { sparks.start(kSparkMs); }
  void smokeAnimal(int index) { smokers.push_back({index, -1, 0, {kSmokeMs, 0}}); }
  void smokeBoat(int index) { smokers.push_back({-1, index, 0, {kSmokeMs, 0}}); }
  void smokeTransport(int id) { smokers.push_back({-1, -1, id, {kSmokeMs, 0}}); }
};

}  // namespace sarac
