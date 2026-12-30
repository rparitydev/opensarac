// The world's side of the refineries (game/refineries.h holds the data and the rules shared with the server): the
// object instances, the lift of the main object (FUN_00514300 / FUN_00513b80), the docking gates, the attack times
// for the city news, the outgoing messages (A262) and the sale question at sea (FUN_00518d50).
#pragma once
#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "game/refineries.h"
#include "render/raster.h"

namespace sarac {

// A251: online the refineries are the server's - launched / arrived control units (0x4F / 0x51) and hits of own
// weapons on them (0x53) go out, the server's state comes back (0x4B / 0x54). kind 0 launch, 1 arrival, 2 hit (units
// and towers, level 1 for a tower), 3 repair request (0x64 / 0x66)
struct RefineryNet { int kind = 0, refinery = 0, place = 0, level = 0, damage = 0; };

// the main object between top + 1000 (lowered) and top + 2000 (raised); the change takes 10000 ms
struct RefineryLift {
  int top = 0;
  bool raised = false, anim = false;
  double start = 0;
  // FUN_00514300(raised, animate, now): restarts / reverses the animation (+0x7C); true = no animation, the height is
  // to be set at once (nothing happens when the state does not change: false)
  bool set(bool up, bool animate, double nowMs);
  // FUN_00513b80(animate, now): the height (+0x2C) at nowMs; ends the animation after 10000 ms
  float y(double nowMs, bool animate);
};

// FUN_00518d50: the effective level of a refinery is watched after a unit change (+0x164 / +0x168 / +0x16C); when it
// rises from below 4 while 4 or more are built and the home city may buy it, a question is asked (window kind 4, 10 s)
struct RefLevelCheck { bool on = false; long long s = 0; bool ask = false; };
struct RefinerySellWatch {
  std::vector<RefLevelCheck> checks;
  long long lastS = -1;
  int open = -1;      // refinery of the open question (DAT_00643724)
  double endMs = 0;
  std::string text;
  // tail of FUN_00516e90 / FUN_005148d0: watch refinery ri from now on when its effective level is not the built one
  void note(const std::vector<Refinery>& refs, int ri, long long nowS);
  // per tick: closes an expired question; returns the refineries to ask now (in order; the last one stays open)
  std::vector<int> tick(const std::vector<Refinery>& refs, int homeSel, long long nowS, double clockMs);
  void ask(int ri, const std::string& question, double clockMs);
  int answer();  // the refinery of the open question (-1 none); the question is closed
  // another message replaced the question: closed
  void replacedBy(const std::string& message) { if (open >= 0 && !message.empty() && message != text) open = -1; }
};

struct RefineryLinks {
  std::vector<std::vector<int>> placeInst;  // instance index per place
  std::vector<int> mainInst;                // instance of MAIN_REFINERY_OBJECT per refinery
  std::vector<RefineryLift> lift;
  std::vector<std::array<Vec3, 4>> gates;   // docking gates (FUN_00513050, local (+-491, -197, +-459))
  std::vector<int64_t> attackedMs;          // +0x160 (0x8E): time of the last attack, 0 = never
  std::vector<std::string> fileNames;       // REFINERY.TX$ names (setRefineryName)
  std::vector<RefineryNet> out;
  RefinerySellWatch sell;
};

}  // namespace sarac
