// The joystick / gamepad of the program through SDL (docs/gameplay/17_input.md): the first device (FUN_0048e3b0), polled
// like joyGetPosEx (FUN_0048d7c0 / FUN_0048e200), its buttons queued as key events (kJoyScancode), the 14 force-feedback
// effects as SDL haptic effects or mixed into rumble motors (A183, A184)
#pragma once

#include <SDL3/SDL.h>

#include <cstdint>
#include <vector>

#include "game/joystick.h"
#include "game/world.h"

namespace sarac {

class SdlJoystick {
 public:
  struct Caps { bool present = false, rudder = false, throttle = false, ff = false; };  // FrontEnd::JoyCaps

  SdlJoystick() = default;
  ~SdlJoystick();
  SdlJoystick(const SdlJoystick&) = delete;
  SdlJoystick& operator=(const SdlJoystick&) = delete;

  Caps open();   // the first device, its force-feedback effects and spring
  void close();
  void poll();   // one poll: raw() and the changed buttons as SDL key events
  const joy::Raw& raw() const { return raw_; }
  bool ffReady() const { return ffReady_; }      // DAT_0063a7d8
  uint32_t ffRunning() const { return ffRunning_; }  // DAT_0063a7dc
  // FUN_0048df80 (ECX bit, EDX 1/2), FUN_0048e030 (direction first, FUN_0044cea0), FUN_0048e160 (mode 0: all off)
  void runForceFeedback(const std::vector<World::FfCmd>& cmds);
  void setSpring(bool on);       // FUN_0048d4b0 EDX: the spring belongs to the force-feedback device
  void rumbleTick(bool ffOption);  // rumble pads: refresh the motor levels

 private:
  SDL_Joystick* joystick = nullptr;
  SDL_Gamepad* gamepad = nullptr;  // a known gamepad: the XInput layout of joy::fromPad (A180)
  SDL_Haptic* haptic = nullptr;
  SDL_HapticEffect ffEff[14] = {};
  int ffIds[14] = {-1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1};
  Uint16 ffData[14][5] = {};
  uint32_t ffRunning_ = 0;  // DAT_0063a7dc: running continuous effects
  bool ffReady_ = false;
  int ffSpring = -1;
  bool springOn = false;
  bool rumble = false;  // own addition (A184): pads without haptic but with rumble motors
  joy::Rumble rumbleMix;
  uint16_t rumbleLow = 0, rumbleHigh = 0;
  uint64_t rumbleAt = 0;
  joy::Raw raw_;
  // FUN_0048e200: a POV change keeps the old buttons (DAT_005c3a0c, DAT_0063a7c4 / a7c0)
  int povLast = -1;
  bool pending = false;
  uint32_t pendingButtons = 0;
};

}  // namespace sarac
