// The chase of an attacking animal and its contact with a SARAC, shared by the client (World::updateAnimals,
// World::insideAnimal / animalCollision) and the multiplayer server's referee of animal collisions (A283).
// docs/gameplay/08_animals.md, docs/server.md
#pragma once
#include <functional>

#include "core/fixmath.h"
#include "core/object.h"
#include "game/animals.h"

namespace sarac::chase {

using Ground = std::function<float(float, float)>;

// FUN_00403660 state 1 (one 20-ms tick): FpCoor +0xA2 turns towards the target T (at most 0.0062831852 rad per tick),
// moves 400 cm/s (200 when the angle exceeds acos(pi/4)), y >= ground(+0x26) + 100; +0x26 / +0x32 = ftol of FpCoor
void step(Animal& an, const int T[3], const Ground& ground);

// The ten collision test points of a SARAC (FUN_0054a240 via Submarine::testPoints): box = maxX minX maxY minY maxZ
// minZ of the ship model, rows 1024 long (side, up, forward)
void subPoints(const int pos[3], const int side[3], const int up[3], const int fwd[3], const int box[6], int out[10][3]);

// A point in the animal's model (FUN_004b0fd0 frame FUN_00402b60: forward = +0x32, up (0, 1024, 0), side = up x
// forward): the model box and its box list (World::insideAnimal); margin > 0 widens, < 0 shrinks the box on every side
bool inAnimalBox(const int p[3], const int apos[3], const int adir[3], const ObModel& ob, int margin);

// The face of the animal box the SARAC hit (FUN_00520650 for World::animalCollision): segment from the centre to the
// SARAC moved back by 2 radii along its forward row; 1 front, 2 back, 3 top, 4 bottom, 5 left, 6 right, 0 inside
int hitFace(const int subPos[3], const int subFwd[3], const int apos[3], const int adir[3], const ObModel& ob);

}  // namespace sarac::chase
