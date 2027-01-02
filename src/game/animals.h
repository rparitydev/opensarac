// Animals (ANIMAL_MANAGER, Mngr_anm.cpp; SMALL_ANIMAL Animal1.cpp; SMALL_ATTACK_ANIMAL Animal2.cpp), docs/gameplay/08_animals.md.
// OBJECT\ANIMALS\ANIMALS.TX$ (ANIMALSD.TX$ in game mode 4): "Animal" / "GroupAnimals" (FUN_00482270 / FUN_00482a30),
// "Movement" patterns (FUN_00481a50). Distribution FUN_0047ffe0: 32 x 32 squares of 2^17 cm, 25 tries per square,
// type by weighted Probability among the types whose depth range / distance to cities fit; not within 110000 cm of a
// city. Path FUN_00401f50: Lissajous terms per axis, rotated by Angle (1024 = 360 deg), time in ms.
#pragma once
#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "game/damage_kind.h"

namespace sarac {
class Vfs;

struct AnimalType {           // 0x78 bytes (defaults FUN_004014f0)
  std::string model;          // NameObject
  bool group = false;         // GroupAnimals
  int divideSpeed = 1, multiplySpeed = 1;  // +4 / +8
  int trupIndex = -1;         // +0xC: catalogue id of the carcass (Trup)
  int attackDistance = 20000; // +0x10 (x100)
  int maxDamageLevel = 0;     // +0x14 (hit points x10000, FUN_00402dd0)
  int damagePts = 0;          // +0x18
  int maxDepth = -1, minDepth = -1;  // +0x1C / +0x20 (MinMaxDepth x100)
  int minDistCity = -1, maxDistCity = -1;  // +0x24 / +0x28 (x100)
  int deltaHeight = 0, deltaHeight2 = 0;   // +0x2E / +0x2C (DeltaHeightOverTerrain a [b])
  bool attack = false, attackOnce = false, attackSecondary = false;  // +0x30 / +0x34 / +0x38
  int timeSecondary = 0;      // +0x3C (x1000)
  int probability = 50;       // +0x40
  double zigzag[2] = {0, 0}, fluct[2] = {0, 0}, yfluct[2] = {0, 0};  // +0x44.. / +0x54.. / +0x64..
  int maxAttackDamagePerc = 101;  // +0x74
  // GroupAnimals (0x18): Count min-max, DistDir, DistRight, DistUp, FaceOrientation
  int countMin = 1, countMax = 1, distDir = 0, distRight = 0, distUp = 0;
  bool faceOrientation = false;
};

struct AnimalMovement {       // 0x74 bytes
  double angle = 0;           // +0 (1024 = 360 deg)
  int xBase = 0;              // +8
  double x[4] = {0, 0, 0, 0}; // +0xC amp1, +0x14 freq1, +0x1C amp2, +0x24 freq2
  int yBase = 0;              // +0x2C
  double y[4] = {0, 0, 0, 0}; // +0x30 ..
  int zBase = 0;              // +0x50
  double z[4] = {0, 0, 0, 0}; // +0x54 ..
};

struct Animal {
  int type = 0, movement = 0;
  float cx = 0, cz = 0;       // centre (+8 / +0xC)
  double phase = 0;           // path time = game clock DAT_00640e5c (system timer based): common offset of all animals
  int hp = 0;                 // +0x4A (MaxDamageLevel * 10000)
  int damage = 0;             // +0x4E
  bool dead = false;
  bool shredded = false;      // +0x42: damage >= MaxDamageLevel + 30 (no carcass)
  // GroupAnimals (SMALL_GROUP_ANIMAL, FUN_00404e80, vtable 0x58A5AC): ONE object with the count +0x3E (Count min, or
  // FUN_0047b1f0(min, max)) and per member a short triple +0x40 (FUN_00404fa0 / FUN_00404da0): rand(-D/2, D/2) of
  // DistDir (+8), DistUp (+0xC), DistRight (+0x10) of the group type
  int count = 1;
  std::vector<std::array<int, 3>> offsets;
  int height = 0;             // +0x10: metres over the ground (FUN_0047ffe0, from DeltaHeightOverTerrain)
  // state +0x22. SMALL_ATTACK_ANIMAL (Animal2.cpp, vtable 0x58A514; transitions vtable +0x24 = 0x403CD0, movement +0x18
  // = FUN_00403660, direction +0x1C = 0x403C00): 0 path, 1 attack (chase), 5 turn to the return point, 2 straight
  // return, 3 turn to the path direction, 4 path at double time until it has caught up, 6 network wait.
  // SMALL_ANIMAL (vtable 0x58A46C): 8 hit (path time 3x for 20 s, then 1/2 until caught up, FUN_00402f20).
  // SMALL_GROUP_ANIMAL: 7 in a net (FUN_00406670, multiplayer 0x2C: the net of another station, +0x46 its start).
  int state = 0;
  int pos[3] = {0, 0, 0}, dir[3] = {0, 0, 1024};  // +0x26 / +0x32 (dir 1024 long)
  double fp[6] = {0, 0, 0, 0, 0, 1024};            // +0xA2 FpCoor of the chase: position, direction
  int ret[3] = {0, 0, 0}, pathDir[3] = {0, 0, 1024};  // +0x5A return point, +0x66 path direction there
  int from[3] = {0, 0, 0};                         // +0x72 start of the straight return
  int back[3] = {0, 0, 1024};                      // +0x7E direction to the return point
  int turnFrom[3] = {0, 0, 1024};                  // +0x8A direction at the start of a turn
  uint32_t t46 = 0, t52 = 0, t56 = 0, t96 = 0, t9a = 0;  // +0x46 hit, +0x52 attack start, +0x56, +0x96, +0x9A
  bool noAttack = false;                           // +0x9E (another SARAC nearer - multiplayer)
  uint16_t target = 0;                             // +0xA6: the attacked foreign SARAC (station; 0 = own player)
};

class Animals {
 public:
  bool load(const Vfs& vfs, bool mode4 = false);
  // FUN_0047ffe0 distribution; cities = world positions of the city centres, seaLevel for the square depths
  using Ground = std::function<float(float, float)>;  // world x, z -> ground height
  // Keep-out data of FUN_0047ffe0: city rectangles DAT_00639700 (corner x, z, width, depth in cm), refinery
  // (DAT_0064372c, +0x10/+0x14) and outpost positions (DAT_00643964, +0x10/+0x14)
  struct KeepOut {
    std::vector<std::array<float, 4>> cityRects;
    std::vector<std::pair<float, float>> refineries, outposts;
  };
  // squareDepth(sx, sz): terrain table +0x2DD4 / +0x2DD8 of the square with x index sx and z index sz (from -x / -z)
  using SquareDepth = std::function<std::array<int, 2>(int, int)>;
  void distribute(const Ground& ground, float worldSize, const std::vector<std::pair<float, float>>& cities,
                  const SquareDepth& squareDepth, unsigned seed, const KeepOut& keepOut = {}, double clockBase = 0);
  // position / heading of an animal at time ms (FUN_00401ba0 / FUN_00401f50 on the path time, or +0x26 / +0x32 off
  // the path in the attack states 1, 2, 3, 5); dir (optional) = the 3D direction (length 1)
  void position(const Animal& a, double ms, const Ground& ground, float& x, float& y, float& z, float& yaw,
                float* dir = nullptr) const;
  // path time of the states 0 / 4 / 8 (plus the phase): 4 = +0x52 + 2 (t - +0x56) (0x403c3a); 8 = +0x46 + 3e for
  // e <= 20000, else +0x46 + 60000 + (e - 20000) / 2 (0x402f46, e = t - +0x46, back to 0 after 100000 ms)
  double pathTime(const Animal& a, uint32_t t) const;
  // the path point (FUN_00401ba0) and direction (FUN_00401f50: derivative of the path, FUN_00553290(10)) as integers
  void pathPose(const Animal& a, double pathMs, const Ground& ground, int pos[3], int dir[3]) const;
  // FUN_00406960 -> FUN_00406ad0 per member: group position + FUN_004053c0 (direction * off[0] + up * off[1] + side *
  // off[2], >> 10; up (0,1024,0), side = up x dir, up = dir x side) + FUN_00405630 (y += DistUp * cos1024(((t / DistUp) -
  // 28 * member) * 8 & 0x3FF) >> 11, t = game clock ms); single animals: the one position
  struct Member { float x, y, z; };
  void members(const Animal& a, double ms, const Ground& ground, std::vector<Member>& out, float& yaw) const;
  const std::vector<AnimalType>& types() const { return types_; }
  const std::vector<AnimalMovement>& movements() const { return moves_; }
  std::vector<Animal>& animals() { return animals_; }
  // FUN_00402870 / FUN_00402e50: damage types 0xE / 0xF / 10 are ignored; MaxDamageLevel 0 = invulnerable;
  // returns true when the animal died
  bool damage(Animal& a, int amount, DamageKind kind = DamageKind::Silent) const;
  const std::vector<Animal>& animals() const { return animals_; }

 private:
  void localPath(const Animal& a, double t, double& x, double& y, double& z) const;
  void localPathDeriv(const Animal& a, double t, double& x, double& y, double& z) const;  // d/dt of localPath
  std::vector<AnimalType> types_;
  std::vector<AnimalMovement> moves_;
  std::vector<Animal> animals_;
};

}  // namespace sarac
