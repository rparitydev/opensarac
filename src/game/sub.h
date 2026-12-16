// Player submarine (SARAC) movement - integer re-implementation of the original 50 Hz model
// (docs/gameplay/03_submarine.md): throttle/speed FUN_004be120.. / FUN_004bc190 / FUN_004bc3f0 / FUN_004bc490,
// four vertical engines -> pitch/roll/ballast FUN_004bca30, yaw FUN_004bda90, integration in FUN_004b66a0.
// Parameters from TRN\PLAYER.GX$ (parser FUN_004b4700), stored like the original (integers).
#pragma once
#include <cmath>
#include <array>
#include <functional>
#include <string>
#include <vector>

#include "render/raster.h"

namespace sarac {
class Vfs;

struct ShipClass {
  std::string model;      // e.g. "object\\sarac\\yellow\\sarac.ob"
  std::string name;       // "Barracuda_(handelsschiff)" (class +0x50; underscores become spaces except in Japanese)
  std::string type;       // "Standard" (+0x40)
  int cost = 0;           // Cost (+0x70)
  std::string durability, manoeuvre;  // display words (+0x74 / +0x84)
  int cargoType = 1;      // CargoType (+0x94): slot table 0..3; bays FUN_004b46d0: 0 -> 12, 1 -> 24, else 36
  int minRank = 0;        // MinPlayerRank (+0x98)
  int noisePercent = 100; // NoisePercent (+0xBC), shipyard shows *500/100 m "Bereich der Basenerfassung"
  int sensitivityPercent = 100;  // SensitivityPercent (+0xC0), FUN_004bfab0
  int hitPointsFactor = 100;  // HitPointsFactor (+0xC4): device durability factor % (FUN_00416580)
  double powerThrustPerMin = 0;  // PowerUnitsThrustMaxPerMinute (+0xA60, FUN_0042cc70)
  double oxygenPerMin = 0;       // OxygenUnitsPerMinute (+0xA68, FUN_0042c530 = 60000 / value ms per unit)
  int bays() const { return cargoType == 0 ? 12 : cargoType == 1 ? 24 : 36; }
  // LightArmor_f.. / MediumArmor_.. / HardArmor_.. icons (class +0x560.., FUN_00558150): [type][side f k r l t b]
  std::array<std::array<std::string, 6>, 3> armorIcons;
  // ActiveAccelDucts / ActiveStealthDucts (class +0x9E0 / +0xA20, FUN_00558610 / FUN_00558760): installed duct icons
  std::array<std::string, 2> ductIcons;
  float maxSpeed = 2222;  // units/s  (MaxSpeed km/h *1000/36, integer in the original: class+0x9C)
  float maxVertSpeed = 1388;
  float pitchMin = -45, pitchMax = 45, rollMin = -45, rollMax = 45;  // degrees
  float rollPitchRate = 150, yawRate = 150;                           // raw file values
  // original integer forms (FUN_004b4700): angles deg*4096/45, RollPitchRate (v<<5)/100
  int maxSpeedI = 2222, maxVertSpeedI = 1388, pitchMinI = -4096, pitchMaxI = 4096, rollMinI = -4096,
      rollMaxI = 4096, rollPitchRateI = 48, yawRateI = 150;
  std::string shopDialog = "dlg\\buysell\\shop24.dlg", repairDialog = "dlg\\buysell\\rep24.dlg";
  std::string shopPirateDialog = "dlg\\buysell\\shop24_p.dlg", repairPirateDialog = "dlg\\buysell\\rep24_p.dlg";  // +0x3E0 / +0x460
  std::string cargoDialog = "dlg\\cargo\\cargo24.dlg";
  std::string transferDialog = "dlg\\cargo\\transf24.dlg";  // +0x360 (trade with a docked SARAC, React6)
  std::string refOwnerDialog = "dlg\\manpl\\rfown24.dlg", refCustomerDialog = "dlg\\manpl\\rfcus24.dlg";
  std::string refManPlantDialog = "dlg\\manpl\\rfmpow24.dlg";  // RefManPlantOwnerDialog (storage, class +0x148*4)
  std::string damageBmp = "cabin\\damage24";  // DamageBmpName (class +0x2E0): Socrates status silhouette
  // DockingCoord (x,y,z): docking attach point (nose); the original copies z to Player+0xC8 and docks within
  // z + 800 of a gate (FUN_00420e20).
  float dockingReach = 805 + 800;
  std::array<int, 3> dockingCoord{0, 0, 805};  // class +0xD8..+0xE0 (FUN_004c0330: nose to nose with another SARAC)
  // DockingOn a b c d (class +200 = +0x32..+0x35 ints, FUN_004b4700): targets of the MovedThings 1..4 of the model
  // when the docking device is on (list ends at the first 0, FUN_004bef40)
  std::array<int, 4> dockingOn{};
  // LightCone mask file (x,y,z) (dx,dy,dz) (FUN_004b4700 "LightCone" -> class +0x114, 5 entries of 0x5C: mask, name
  // +4, position +0x44, direction +0x50; FUN_005219b0 creates them until the first mask 0)
  struct LightCone { int mask = 0; std::string file; std::array<int, 3> pos{}, dir{}; };
  std::vector<LightCone> lightCones;
  // EnginesForward / EnginesBackward (x,y,z) (x,y,z) (class +0xE4 / +0xFC, FUN_004b4700 -> object +0x1C8 / +0x1E0 by
  // FUN_00525f30): engine points for the bubble trail FUN_00520a20
  std::array<std::array<int, 3>, 2> enginesForward{}, enginesBackward{};
};

std::vector<ShipClass> loadShipClasses(const Vfs& vfs);  // TRN\PLAYER.GXT
// Orientation rows (1024 = 1) of a submarine from its angles: integer angles (yaw 4096 = full turn, pitch/roll 4096 =
// 45 degrees) as Submarine::axes, or radians as Submarine::setAngles converts them.
void subAxes(int yawI, int pitchI, int rollI, int side[3], int up[3], int fwd[3]);
void subAxesRad(float yaw, float pitch, float roll, int side[3], int up[3], int fwd[3]);
// FUN_004c59a0: arcsine table 0x5C8308 (trunc(asin(c / 1024) * 4096 / 2pi), c <= 0 -> -table[-c]) in 4096ths of a turn
int asin4096(int c);
// FUN_0051e890 (vtable "angles from the rows"): a1 = asin(forward.y) (+0x16C), a2 = asin(side.y) (+0x170), a3 = heading
// from the forward row in x / z normalised (asin of x, z < 0 -> 0x800 - it, < 0 -> + 0x1000; +0x174), all in 4096ths of
// a turn. The player's override FUN_004bc060 shifts a1 / a2 left by 3 (its pitch / roll fields count 32768 per turn).
void anglesFromRows(const int side[3], const int fwd[3], int& a1, int& a2, int& a3);

// Control actions. Original key table @0x5B50C8 (scancode, handler, text id; docs/gameplay/03_submarine.md):
// held keys call their handler every frame with the frame time in ms.
enum class SubAction {
  ThrottleUp, ThrottleDown, Reverse, Stop, EngineToggle, YawLeft, YawRight, NoseDown, NoseUp, Level,
  RollLeft, RollRight, Sink, Climb, Count
};

// Environment for the collision step (FUN_004b66a0): terrain height and "point inside an obstacle".
// Autopilot (FUN_004c0fb0): obstacle = solid FACETED_OBJECT of the cell lists (not the movers of DAT_006439b8 with type
// >= 10000, FUN_00533290) with its position +0x74, rows +0x98 / +0x8C / +0x80 and box +0xB8..+0xCC
struct ApObstacle { int pos[3]; int side[3], up[3], fwd[3]; int box[6]; };  // box: maxX minX maxY minY maxZ minZ
struct AutopilotEnv {
  int target[3] = {0, 0, 0};             // +0x314..+0x31C
  int seaLevel = 0;                      // terrain +0x5C
  int worldW = 0, worldD = 0;            // DAT_00644f7c / DAT_006494c0 (the world wraps in x and z)
  std::function<int(int, int)> ground;   // terrain vtable +0x6C
  std::function<void(std::vector<ApObstacle>&)> obstacles;  // candidates near the SARAC (filtered by the rays)
};

// FUN_00512ed0: the four pillars under a main refinery (MAIN_REFINERY_DYNAMIC_FACETED_OBJECT), vertical segments
// from the refinery y + lowest model y (+0xC4) down to the terrain height (vtable +0x6C) at the pillar
struct RefineryPillars {
  float cx = 0, cz = 0;  // refinery position (+0x74 / +0x7C)
  Vec3 top[4], bottom[4];
  // the terrain cells holding the refinery (Terrain_InsertCells FUN_0054c6f0 -> FUN_0054c390, object type 4: x / z
  // +- radius +0x18, cell = coordinate >> shift): floor(coordinate / cellSize) in [x0, x1] x [z0, z1]
  float cellSize = 0;
  int x0 = 0, x1 = -1, z0 = 0, z1 = -1;
  bool holds(const Vec3& p) const {
    if (cellSize <= 0) return true;
    const int x = int(std::floor(p.x / cellSize)), z = int(std::floor(p.z / cellSize));
    return x >= x0 && x <= x1 && z >= z0 && z <= z1;
  }
};

struct CollisionEnv {
  std::function<float(float, float)> ground;    // terrain height at (x, z)
  std::function<Vec3(float, float)> groundNormal;  // FUN_0054a040 (may be empty: finite differences)
  std::function<bool(const Vec3&)> solid;       // point inside a static object (may be empty)
  std::vector<RefineryPillars> refineries;      // main refineries (pillar test FUN_00512ed0, A192)
  const AutopilotEnv* autopilot = nullptr;  // set while the autopilot is on (+0x30C)
  // the point that hit belongs to a foreign SARAC (FUN_00533290: a mover): called with the test point index and the
  // speed +0x154 at the contact; true = the caller deals the damage (relative speed, FUN_004b66a0 0x4b7552..), the
  // push back stays here
  std::function<bool(int point, int speed)> moverHit;
};

class Submarine {
 public:
  void setClass(const ShipClass& c) { cls_ = c; }
  const ShipClass& shipClass() const { return cls_; }
  // ageMs: time since the key event (FUN_0048f2b0: clock - event time, FUN_0048edd0 clamps it to 0..20000)
  void setAction(SubAction a, bool down, int ageMs = 0);
  bool held(SubAction a) const { return held_[int(a)]; }
  void update(float dt, const CollisionEnv& env);
  // Object box (+0xB8..+0xCC) from the ship model's vertex bounds.
  // FUN_004b5bf0 also sets +0x228 = FUN_00575f4b(sum of the six squared box values) / 400 (divisor of the object push)
  void setBox(int maxX, int minX, int maxY, int minY, int maxZ, int minZ);
  bool segmentHitsBox(const Vec3& a, const Vec3& b) const;  // vtable +0x18 = FUN_004b1240 (own model box)
  int pushDivisor() const { return pushDiv_; }
  // The 10 collision test points (8 box corners, nose, centre) in world space (FUN_004b92c0 / FUN_0054a240).
  void testPoints(Vec3 out[10], int lower = 0) const;  // lower: +0xC4 reaches that much lower (towing)
  // object frame (+0x98 side, +0x8C up, +0x80 forward) and the box test FUN_004b0fd0 (point in object coordinates)
  void frame(double r[3], double u[3], double f[3]) const;
  // FUN_004b66a0 (0x4b9...): every tick side (1024,0,0), up (0,1024,0), forward (0,0,1024) rotated by the absolute
  // angles: FUN_0051e920(+0x16C >> 3) pitch, FUN_0051e9c0(+0x170 >> 3) roll, FUN_0051ea60(+0x174) yaw (table sin/cos
  // FUN_004c5900 / FUN_004c58b0, FUN_00553290(10), FUN_00553370) - rows +0x98 / +0x8C / +0x80 (1024 long)
  void axes(int side[3], int up[3], int fwd[3]) const;
  // the stored matrix (rows +0x98 / +0x8C / +0x80): rebuilt at the start of every tick and by setAngles; used by the
  // test points, the box tests and the drawing
  const int* sideRow() const { return mSide_; }
  const int* upRow() const { return mUp_; }
  const int* fwdRow() const { return mFwd_; }
  void updateMatrix() { axes(mSide_, mUp_, mFwd_); }
  bool insideBox(const Vec3& p) const;
  // vtable +0x44 = FUN_00520650: face of the box (1 front, 2 back, 3 top, 4 bottom, 5 left, 6 right, 0 none) that the
  // segment centre -> (other - otherDir * 2 * radius) crosses (FUN_004b15a0)
  int hitFace(const Vec3& other, const Vec3& otherDir, int radius) const;
  // mine trigger (FUN_005494d0 lying mines / FUN_00522a90 depth charges): p = (rows +0x98 / +0x8C / +0x80 . (m - pos))
  // >> 10; inside the box +0xA8 (FUN_004b1550) -> 0; else the entry point E of the segment p -> 0 into the box
  // (FUN_004b15a0) and |p - E| (FUN_00575e72); -1 = the segment misses the box
  // FUN_005494d0 gap of a point p (object space) to a box (maxX minX maxY minY maxZ minZ): 0 inside, else the length
  // from p to the box surface on the way to the centre (FUN_004b15a0), -1 when the segment misses it
  static int boxGap(const int box[6], const int p[3]);
  // FUN_004b15a0 itself: first crossing e of the segment p -> q with the box (maxX minX maxY minY maxZ minZ)
  static bool clipSegment(const int box[6], const int p[3], const int q[3], int e[3]);
  int mineGap(const Vec3& m) const;
  int radius() const { return radius_; }
  void setRadius(int r) { radius_ = r; }
  // Player vtable +0x3C (FUN_004b9f50): max over the 10 test points of ground + 1 - y (< 0: above the ground)
  int groundGap(const CollisionEnv& env) const;

  // Collision damage events (amounts as passed to Player vtable +0x48 = FUN_004bf7b0, type 10). World hands them
  // to ShipSystems::takeDamage (FUN_00410f60); damageTotal is only a statistic.
  // point: the object test point (DAT_006449e0, 0..9) of an object hit, -1 for the ground
  struct Hit { int amount; int part; bool ground; int point = -1; };
  std::vector<Hit> hits;               // since the last takeHits()
  bool blocked = false;                // stopped by an object this tick (FUN_004b66a0 branch 0x4b7a4b)
  int damageTotal = 0;
  std::vector<Hit> takeHits() { auto h = std::move(hits); hits.clear(); return h; }
  bool groundContact = false;          // last tick lifted by the terrain
  void setAngles(float yawRad, float pitchRad, float rollRad);
  void resetMotion();  // engines neutral, speed/throttle 0 (after undocking / teleport)
  // FUN_004be620(0): engines off (+0x19C), throttle (+0x15C), quick stop (+0x268), yaw input (+0x22C), steering timers
  // and flags (+0x1A8, +0x2AC..+0x2E0, +0x2F4/+0x2F8) cleared, level roll (+0x300 = 1, +0x304 = 0); speeds stay
  void stopControls();
  bool steerOk();  // FUN_004bdce0
  // FUN_004bc9f0: at once speed (+0x154, +0x238/+0x23C), velocity (+0x160..), throttle and engines (+0x19C) and the
  // yaw flag (+0x1A8) to 0
  void halt();
  // +0x2E8 / +0x2C8: sink with half range, held for 20 ms per call (FUN_004b66a0 dormant state 1 / no energy).
  // unitRate: rate factor 1.0 instead of the vertical efficiency (DAT_00643be4 == 1, e <= 1/32 or no energy +0x380)
  bool climbState() const { return fClimb_; }  // +0x2EC
  bool sinkState() const { return fSink_; }    // +0x2F0
  void holdHalfSink(bool unitRate) { fHalfSink_ = true; tHalfSink_ = 0x14; halfSinkUnit_ = unitRate; }

  // Derived float views (updated every tick) - the integer state below is authoritative.
  Vec3 pos;
  float yaw = 0, pitch = 0, roll = 0;  // radians (pitch > 0 = nose up, roll > 0 = right)
  float throttle = 0;                  // -0.1 .. 1.0 (original percent -10..100, Player+0x15C)
  float speed = 0;                     // cm/s along heading (Player+0x154)
  float vertSpeed = 0;                 // cm/s (Player+0x21C)
  // Player+0x1A8: set by FUN_004bda90 for the ticks in which the yaw keys act (+0x2FC on entry), GameSound_Poll
  // FUN_00459830 code 4 (turning sound), status 0x0A Turning bit
  bool turning = false;
  bool engines = false;                // Player+0x19C: 0 after FUN_004b61b0 -> FUN_004be620(1); E switches (FUN_004be330)
  double throttleSpeed(int t) const;  // FUN_004bc370: cm/s at throttle t (0..100, negative = reverse)
  // the same with given maximum speeds, and FUN_004bc490 (speed * 1000 after one tick) - the server's bound
  // of the reported throttle (move_rules.h)
  static double throttleSpeedOf(int t, int vmax, int vrev);
  static double speedStepOf(double v, int t, int vmax, int vrev);
  int throttlePercent() const { return throttlePct_; }  // +0x15C (max +0x230 = 100)
  int speedInt() const { return speedI_; }              // +0x154 cm/s
  Vec3 velocity() const { return {float(velI_[0]), float(velI_[1]), float(velI_[2])}; }  // +0x160.. (cm/s)

  // Device efficiencies 0..1 (BASE_DEVICE vtable +0x10C = FUN_00430020): main engines slots 1/2, yaw
  // engines 3/4, vertical engines 11..14, steering slot 15. No damage model yet -> all 1.0.
  double efficiency[16] = {1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1};
  double relaxSpeed = 1.0;             // product of KLP_RELAX_SPEED_DEVICE factors (FUN_00411620)
  bool afterburner = false;            // Player +0x40C (AFTERBURNER_ARTIFACT): max speeds x1.5 (FUN_004bc190)
  bool hasEnergy = true;               // Player +0x380 != 0 (energy time left, FUN_00410000)
  bool autopilot = false;              // Player +0x30C (FUN_004c5830)
  int apPhase = 0;                     // +0x310: 1 start, 2 wait, 3 turn, 4 travel, 5 arrive, 6 height
  int apEnded = 0;                     // FUN_004c3f20(2) in this update: target reached (World: text 397, +0x308 = 0)
  int dormantState = 0;                // DAT_00643be4 (set by the world): 1 sinking, 2 countdown
  bool silentRunning = false;          // Player +0x270 (Schleichfahrt)
  // FUN_004bdce0 (every steering handler): not destroyed (+0x190), no +0x290, not docking (DAT_006439c0), no +0x3E8 -
  // set by the world -; then silent running refuses with text 118 + 125 (FUN_004bdca0, silentRefused for the world)
  // and without energy (+0x380) nothing happens
  bool steerBase = true;
  bool silentRefused = false;
  bool dockDevice = false;             // Player +0x28C: 11th object test point at the docking nose (FUN_0054a240)
  // FUN_0054a240 with +0x394 / +0x398 (a towed SARAC hooked): the object test points reach 400 lower
  // (+0xC4 - 400) and the radius is 400 larger - the towed SARAC hangs there
  bool towHooked = false;
  // FUN_004bc190 with +0x394 (towing): -1 = none, else the winch damage in percent (device 0x1D layer 0:
  // +0x28 * 100 / max) -> max speeds (100 - p) * v / 400
  int towLoad = -1;
  // FUN_0051eb30 (towed): the pose is the tower's - position, angles, velocity +0x160.. and speed +0x154
  void towPose(const Vec3& p, float yawRad, float pitchRad, float rollRad, const Vec3& vel);
  // the raw angle fields (+0x174 yaw 4096 / turn, +0x16C pitch and +0x170 roll 32768 / turn)
  void angleFields(int& yawI, int& pitchI, int& rollI) const { yawI = yawI_; pitchI = pitchI_; rollI = rollI_; }
  // Player vtable +0x64 FUN_004bc060 (from FUN_0051f060 when unhooked): the angle fields anew from the rows
  // (FUN_0051e890) with pitch / roll << 3; asin(side.y) is the negative roll of the rows, so the roll changes sign
  void anglesFromOwnRows();
  void debugMaxSpeeds(int& vmax, int& vrev) const { maxSpeeds(vmax, vrev); }  // tests
  bool dormantGround = false;          // state 1 reached the ground (vtable +0x38 lift, or no energy and +0x3C >= -300)
  bool noEnergyTick = false;           // last tick ran the energy-failure block (0x4b7205..)
  // joystick of the player tick (FUN_004b66a0 0x4b7185, after the matrix, with the options DAT_0060f2c5 / c9 / cd):
  // stick x / y (FUN_004624a9, signed +-0x200), rudder r (FUN_00462689), a new throttle target (FUN_00462749, set
  // once per throttle change by the world; kNoThrottle = none). joyApOff: a handler called FUN_004c3ec0(1)
  static constexpr int kNoThrottle = -1000;
  struct JoyTick { bool stick = false; int x = 0, y = 0; bool rudder = false; int r = 0; int throttle = kNoThrottle; };
  JoyTick joy;
  bool joyApOff = false;
  // per 20-ms tick of the last update: contact flag (ground lift with vertical engines / object stop) and speed
  // +0x154 for FUN_004bbd50 (force feedback, World::ffTick)
  struct TickInfo { bool contact; int speed; };
  std::vector<TickInfo> tickLog;

 private:
  void frameInput(int ms);             // key handlers (dispatcher FUN_0048f2b0, once per frame)
  void heldHandler(SubAction a, int ms);  // the handler of a held command with ECX = ms
  bool tickContact_ = false;
  void joyTick();                      // FUN_004624a9 / FUN_00462689 / FUN_00462749 with the values of joy
  void joyAutopilotOff();
  bool joyThrottleOk() const;          // FUN_004bf3e0 / FUN_004bf4a0 / FUN_004bf540 common checks
  void joyThrottleUp(int n);           // FUN_004bf3e0
  void joyReverse(int n);              // FUN_004bf4a0
  void joyThrottleDown(int n);         // FUN_004bf540
  void tick(const CollisionEnv& env);  // one 20 ms physics step
  void engineModel();                  // FUN_004bca30
  void yawModel();                     // FUN_004bda90
  void speedModel();                   // FUN_004bc190 + FUN_004bc3f0
  void maxSpeeds(int& vmax, int& vrev) const;  // FUN_004bc190 (+0x320 / +0x324)
public:
  // FUN_004bc190 on given values (shared with the server's movement check, game/move_rules.h)
  static void maxSpeedsOf(const ShipClass& c, double relax, double eMain, int towLoad, bool afterburner, int& vmax,
                          int& vrev);
private:
  double speedStep(double v, int t) const;  // FUN_004bc490 (speed * 1000 after one tick at throttle t)
  int brakeDistance() const;           // FUN_004bc6a0: cm until the speed is 0 without thrust
  int timeToCover(int dist, int t) const;  // FUN_004bc7e0: ms to travel dist at throttle t
  int climbRate() const;               // FUN_004bc8c0
  int sinkRate() const;                // FUN_004bc940
  void autopilotTick(const AutopilotEnv& ap, const CollisionEnv& env);  // FUN_004c0fb0
  bool apSteer(int dx, int dz);        // FUN_004c0fb0 phases 3 / 4: true = aligned (acos <= 0x32)
  int apDistance(const ApObstacle& o, const AutopilotEnv& ap) const;  // FUN_004c2830
  void apObstacles(const AutopilotEnv& ap, std::vector<ApObstacle>& out) const;  // FUN_0054b580
  void syncFloats();
  ShipClass cls_;
  bool held_[int(SubAction::Count)] = {};
  bool pressed_[int(SubAction::Count)] = {};  // press not dispatched yet (FUN_0048edd0 runs in the next frame)
  int pressAge_[int(SubAction::Count)] = {};
  int pressSeq_[int(SubAction::Count)] = {};  // order of the presses (held list DAT_0063dc00: newest first)
  int pressCounter_ = 0;
  float acc_ = 0;
  // ---- original player fields (offsets in Player = DAT_00642d94)
  int throttlePct_ = 0;                // +0x15C
  int speedI_ = 0;                     // +0x154 cm/s
  double speedMilli_ = 0;              // +0x238 (cm/s * 1000)
  bool quickStop_ = false;             // +0x268
  int pitchI_ = 0, rollI_ = 0;         // +0x16C/+0x170, 4096 = 45 deg
  int yawI_ = 0;                       // +0x174, 4096 = 360 deg
  int mSide_[3] = {1024, 0, 0}, mUp_[3] = {0, 1024, 0}, mFwd_[3] = {0, 0, 1024};
  int yawInput_ = 0;                   // +0x22C (-256..256)
  int yawTimerR_ = 0, yawTimerL_ = 0;  // +0x2AC/+0x2B0
  bool yawActive_ = false;             // +0x2FC
  int eng_[4] = {6400, 6400, 6400, 6400};  // +0x240..+0x24C vertical engines, neutral +0x264 = 0x1900
  static constexpr int kNeutral = 0x1900;
  int vSpeedI_ = 0;                    // +0x21C
  // control flags/timers: pitch down/up (+0x2D4/+0x2D8, timers +0x2B4/+0x2B8), roll left/right (+0x2DC/+0x2E0,
  // +0x2BC/+0x2C0), climb/sink (+0x2EC/+0x2F0, +0x2CC/+0x2D0), level pitch/roll (+0x304/+0x300),
  // key-held-this-frame pitch/roll (+0x2F4/+0x2F8)
  bool fPitchDown_ = false, fPitchUp_ = false, fRollLeft_ = false, fRollRight_ = false;
  bool fClimb_ = false, fSink_ = false, fLevelPitch_ = false, fLevelRoll_ = false;
  bool fHalfSink_ = false, halfSinkUnit_ = false;
  int tHalfSink_ = 0;
  int tPitchDown_ = 0, tPitchUp_ = 0, tRollLeft_ = 0, tRollRight_ = 0, tClimb_ = 0, tSink_ = 0;
  bool pitchKey_ = false, rollKey_ = false;
  int box_[6] = {380, -380, 120, -200, 805, -700};
  int pushDiv_ = 3;                    // +0x228 (setBox)
  int radius_ = 1100;  // object +0x18 (model radius, set with the class)  // maxX minX maxY minY maxZ minZ (overwritten by setBox)
  int groundDamageCooldown_ = 0;       // DAT_00642d98 (ms)
  int velI_[3] = {0, 0, 0};            // +0x160 velocity cm/s
};

}  // namespace sarac
