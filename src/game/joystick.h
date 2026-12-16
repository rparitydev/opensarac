// Joystick (Periph.cpp / React1.cpp, docs/gameplay/17_input.md): calibration periph.cfh, the derived axis values
// (FUN_0048dab0) and the per-tick input rules of the player (FUN_004624a9 stick + POV, FUN_00462689 rudder,
// FUN_00462749 throttle). SDL-free: the platform supplies the raw values in the winmm ranges.
#pragma once
#include <cstdint>
#include <filesystem>

namespace sarac::joy {

// periph.cfh: exactly 0x2C bytes = 11 int32 (FUN_00427570 load / FUN_00427660 save) in this order
struct Calib {
  int xMin = 0, xC = 32767, xMax = 65535;   // DAT_0063a334 / a318 / a2e8
  int yMin = 0, yC = 32767, yMax = 65535;   // a32c / a300 / a2f0
  int rMin = 0, rC = 32767, rMax = 65535;   // a310 / a2dc / a324
  int zMin = 0, zMax = 65535;               // a33c / a314
};
bool loadCalib(const std::filesystem::path& file, Calib& c);  // false: missing or not 0x2C bytes (values unchanged)
bool saveCalib(const std::filesystem::path& file, const Calib& c);

// FUN_0048dab0
struct Derived {
  int dead = 0;            // DAT_0063a340 = (Xmax - Xmin) / 16 (also used for Y; the Y value a31c is unused)
  int sxNeg = 1, sxPos = 1;  // a2f8 / a330 = (Xc - Xmin - dead) * 2 / 3, (Xmax - Xc - dead) * 2 / 3
  int syNeg = 1, syPos = 1;  // a304 / a30c with the Y deadzone a31c
  int rDead = 0;           // a320 = |Rmax - Rmin| / 16
  int srNeg = 1, srPos = 1;  // a2ec = |Rc - Rmin| - rDead, a2fc = |Rmax - Rc| - rDead
  int z1 = 0, z5 = 0, z13 = 0, z19 = 0;  // a2d0 / a338 / a308 / a2d8 = Zmin + (Zmax - Zmin) * k / 20 (z5 unused)
};
Derived derive(const Calib& c);

// raw device state of one poll (FUN_0048d7c0 / joyGetPosEx FUN_0048e200)
struct Raw {
  bool ok = false;     // DAT_00635198: the poll succeeded
  int x = 0, y = 0, z = 0, r = 0;  // DAT_0063a2d4 / a2f4 / a2e4 / a328
  int pov = -1;        // DAT_005c3afc: degrees, -1 = centred
  uint32_t buttons = 0;  // DAT_0063a7e4 (bit i = button i + 1)
};

// FUN_004624a9: signed stick value of one axis (|v - c| < dead -> 0, else +-0x200 * (distance - dead) / scale)
int stickAxis(int v, int c, int dead, int sNeg, int sPos);
// FUN_00462689: signed rudder value (inverted axes Rmax < Rmin swap the scales and the sign)
int rudderAxis(int r, const Calib& c, const Derived& d);
// the handlers' rates: FUN_004bf160.. v * 20 / 700, FUN_004bf2e0 / FUN_004bf360 v * 20 / 450 (capped at 20 by them)
inline int stickRate(int v) { return v * 20 / 700 > 20 ? 20 : v * 20 / 700; }
inline int rudderRate(int v) { return v * 20 / 450 > 20 ? 20 : v * 20 / 450; }

// FUN_00462749: target throttle for a new throttle position. last = DAT_005b6114 (0x8fffffff before the first call,
// which only stores the value); a change below |Zmax - Zmin| / 25 is ignored. Returns false when nothing happens,
// else the target in percent (100 .. 0, -10 = full reverse).
constexpr int kThrottleUnset = int(0x8fffffff);
bool throttleTarget(int z, const Calib& c, const Derived& d, int& last, int& target);

// POV views of FUN_004624a9 (FUN_00458b40 with ECX): 0 -> 8 up, 90 -> 7 starboard, 180 -> 6 aft, 270 -> 5 port,
// -1 -> the view saved at the first press (DAT_00635180); other angles change nothing (0 here)
int povView(int pov);

// Force feedback (DirectInput, docs/gameplay/17_input.md): the 14 effects of the table 0x5C3A18 (bit, mode -1 = runs
// until stopped / 0 = once, effect, creator). Creators 0x44c590..0x44c780 call FUN_0044cf70(type, duration, period,
// direction, magnitude, offset, attack time, attack level, fade time, fade level) - DIPERIODIC with an envelope;
// 0x44c7c0..0x44ca30 build GUID_CustomForce (one channel, 100-ms samples). Times in microseconds (-1 = INFINITE),
// levels 0..10000, directions in 1/100 degree (polar, 0 = north).
struct FfEffect {
  uint32_t bit;
  bool continuous;     // table mode -1: FUN_0048df80 EDX 1 starts (once), 2 stops; else EDX 1 plays it
  enum Kind { Sine, Square, SawUp, Custom } kind;
  int durationUs, periodUs, direction, magnitude, offset, attackUs, attackLevel, fadeUs, fadeLevel;
  int samples[5];      // custom force (signed, DirectInput clips to +-10000)
  int sampleCount;
};
const FfEffect* ffEffects();  // 14 entries
const FfEffect* ffEffect(uint32_t bit);
// FUN_004bf7b0: direction of a hit by the face (1 front 0, 2 back 18000, 3 top 4500, 4 bottom 13500, 5 left 27000,
// 6 right 9000, else 4500) for FUN_0048e030; damage <= 50 -> effect 0x100, else 0x200
int ffHitDirection(int face);

// Calibration abort (FUN_0045afc0: an event of type 2 or 3 in the key ring). Wnd_InputMessage FUN_0045bb60 (jump
// table 0x45c0c8 / 0x45c0e8): WM_CHAR -> type 2 (the character), WM_KEYDOWN / WM_SYSKEYDOWN -> type 0 and, when the
// scancode table 0x5B2F10 / 0x5B3010 (FUN_0045af90) has a code, type 2 (F1..F12, cursor and navigation keys, keypad
// 5), WM_IME_COMPOSITION -> type 3. So every key with a character or one of those codes ends the calibration;
// modifiers, Caps / Num / Scroll Lock, Pause, Print and the system keys do not, nor do joystick buttons (type 0/1).
// sdlKeycode: an SDL3 keycode (printable keys = their character, others = scancode | 0x40000000).
bool calibAbortKey(int sdlKeycode);

// Gamepads (SDL_Gamepad) in the layout winmm / DirectInput report for an XInput pad (**assumption** A180): X / Y =
// left stick, Z (throttle) = both triggers on one axis (rest 32767, left trigger towards 65535, right towards 0),
// R (rudder) = right stick X; buttons 1..10 = A, B, X, Y, LB, RB, Back, Start, LS, RS; POV = D-pad in degrees.
// Inputs in the SDL ranges (sticks -32768..32767, triggers 0..32767).
struct Pad {
  int lx = 0, ly = 0, rx = 0, ry = 0, lt = 0, rt = 0;
  bool up = false, down = false, left = false, right = false;
  bool button[10] = {};  // in the order above
};
Raw fromPad(const Pad& p);

// FUN_0044cb00 / FUN_0044d220 / FUN_0044d260 (case 0xB): when DirectInput opens a force-feedback device with the
// option on (FUN_0048d4b0 EDX != 0), the auto-centre is switched off (SetProperty DIPROP_AUTOCENTER = 0) and a spring
// condition runs on X and Y instead: infinite, coefficient 1000 (both sides), saturation 10000, dead band 0, offset 0.
// The device counts as force-feedback ready only if this spring started (else the effects are released).
struct FfSpring { int coefficient = 1000, saturation = 10000, deadBand = 0, offset = 0; };
constexpr FfSpring kFfSpring{};

// Rumble (own addition, **approximation** A184: devices without SDL haptic but with rumble motors): the running
// effects of the table mixed into two motor levels 0..65535 - custom forces, square and saw-tooth waves on the low
// (strong) motor, sine waves on the high one; the level of an effect follows its envelope (attack from the attack
// level to the magnitude + |offset|, fade to the fade level at the end of a finite effect) or the custom samples
// (linear between the 100-ms points, magnitudes); several effects on one motor -> the strongest.
class Rumble {
 public:
  void start(uint32_t bit, int64_t nowMs);  // FUN_0048df80 EDX 1 (continuous: only when not running)
  void stop(uint32_t bit);                  // EDX 2
  void stopAll() { n_ = 0; }                // FUN_0048e160
  bool running(uint32_t bit) const;
  void levels(int64_t nowMs, uint16_t& low, uint16_t& high);  // also drops finished one-shot effects
 private:
  struct Run { uint32_t bit; int64_t at; };
  Run runs_[14] = {};
  int n_ = 0;
};
// level 0..10000 of one effect `ms` milliseconds after its start (-1: finished)
int rumbleLevel(const FfEffect& e, int64_t ms);

}  // namespace sarac::joy
