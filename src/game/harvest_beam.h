#pragma once
// The harvest beam (FUN_00534ba0 on / off, FUN_00536850 per frame): its lock on an object, "Ernte alles" and the
// caught object flying to the SARAC; the two movement steps of the original (pull of the beam point, flight of the
// caught object). The world decides with its services (ground objects, cargo, messages, mouse) and draws the beam.

#include <vector>
#include "core/catalog.h"
#include "game/carcass.h"
#include "game/world_objects.h"

namespace sarac {

// "Ernte alles" (FUN_00535150 start, FUN_00535430 next object, FUN_005355a0 end, FUN_00536850 phases):
// DAT_00643cf0 phase (1 pull the beam point, 2 hold, 3 done), list DAT_00643b98 (keys), DAT_00643cf8 current
// object, in_ECX[9..11] beam point, DAT_00643cf4 start of the hold, DAT_006439cc "no space" seen
struct HarvestAllRun { int phase = 0; std::vector<long long> list; long long cur = 0; bool hasCur = false;
                       Vec3 point; double start = 0; bool noSpace = false; };

// caught object on its way to the SARAC (DAT_0064ea88, FUN_0054d230 "used ground object"; moved in FUN_00533d40)
struct CaughtFlyer { bool on = false; long long key = 0; const CatalogItem* item = nullptr;
                     const SceneModel* model = nullptr; Vec3 pos; bool carcass = false; Carcass data{}; };

// FUN_00536850 without "Ernte alles" (once per drawn frame from FUN_005327d0): in_ECX[6] lock, [0..2] locked
// position, [3]/[5] beam coordinates (sideways / forward) at locking, [7]/[8] mouse, +0x54 target (DAT_00643cd8),
// +0x58 / +0x5C / +0x64 selected box place / torpedo place / outpost platform of the previous frame
struct BeamLock { bool on = false; Vec3 obj; float lu = 0, lf = 0; int mx = 0, my = 0; bool target = false;
                  bool box = false, torp = false, outpost = false; };

struct HarvestBeam {
  bool on = false;            // DAT_00643ccc
  bool click = false;         // a left click queued for the next frame
  bool moveHeld[4] = {};      // Alt + arrows held: 0 left, 1 right, 2 back, 3 forward
  BeamLock lock;
  HarvestAllRun all;
  CaughtFlyer flyer;
};

// FUN_00536850 phase 1: the beam point moves towards the object by d * 40000 / 1000 >> 10 in x / z (the world puts it
// on the ground); true (point unchanged) when it is closer than 300 (FUN_00576028 before the step)
bool beamPullStep(Vec3& point, const Vec3& object);
// FUN_00533d40 0x5340f0..: target = SARAC + 200 forward (row f) - 200 up (row u); the object moves by
// (T - P) * 20 >> 9 per 20-ms tick; true when it is closer than 200 to the target (FUN_00575e72) after the step
bool flyerStep(Vec3& p, const Vec3& subPos, const int* f, const int* u);

}  // namespace sarac
