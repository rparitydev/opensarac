// The joystick / gamepad of the program through SDL: polling in the winmm form of the original, the buttons as key
// events, force feedback as SDL haptic effects or mixed into rumble motors (docs/gameplay/17_input.md)
#include "platform/joystick_sdl.h"

#include <algorithm>
#include <cstdlib>
#include <iterator>

#include "platform/keys_sdl.h"

namespace sarac {

SdlJoystick::~SdlJoystick() { close(); }

void SdlJoystick::close() {
  if (haptic) SDL_CloseHaptic(haptic);
  if (gamepad) SDL_CloseGamepad(gamepad);
  else if (joystick) SDL_CloseJoystick(joystick);
  haptic = nullptr;
  gamepad = nullptr;
  joystick = nullptr;
}

SdlJoystick::Caps SdlJoystick::open() {
  Caps caps;
  // joystick: the first device (FUN_0048e3b0 joyGetDevCapsA(0)); axes X, Y, Z (throttle), R (rudder) in the winmm
  // order and range 0..65535 (**assumption** A180: SDL axis 0..3 = X, Y, Z, R), POV = hat 0 in degrees
  {
    int n = 0;
    if (SDL_JoystickID* ids = SDL_GetJoysticks(&n)) {
      if (n > 0) {
        if (SDL_IsGamepad(ids[0])) gamepad = SDL_OpenGamepad(ids[0]);
        joystick = gamepad ? SDL_GetGamepadJoystick(gamepad) : SDL_OpenJoystick(ids[0]);
      }
      SDL_free(ids);
    }
    if (joystick) {
      const int axes = gamepad ? 4 : SDL_GetNumJoystickAxes(joystick);
      caps.present = true;
      caps.throttle = axes >= 3;  // JOYCAPS_HASZ -> 0x100
      caps.rudder = axes >= 4;    // JOYCAPS_HASR -> 0x80
    }
  }
  // force feedback (docs/gameplay/17_input.md): the 14 DirectInput effects of the table 0x5C3A18 (FUN_0044cf70 periodic,
  // 0x44c7c0.. custom forces) as SDL haptic effects - **approximation** A183: times us -> ms, levels 0..10000 ->
  // 0..32767, polar directions kept; A184: missing wave forms become a sine, custom forces (SDL: unsigned samples)
  // take the magnitudes with the direction turned by 180 degrees for negative samples, without custom support a
  // constant force of the largest sample. DAT_0063a7d8 (device ready) = at least one effect created.
  haptic = joystick ? SDL_OpenHapticFromJoystick(joystick) : nullptr;
  std::fill(std::begin(ffIds), std::end(ffIds), -1);
  if (haptic) {
    const Uint32 feat = SDL_GetHapticFeatures(haptic);
    auto level = [](int v) { return int(int64_t(std::clamp(v, -10000, 10000)) * 32767 / 10000); };
    for (int i = 0; i < 14; ++i) {
      const joy::FfEffect& f = joy::ffEffects()[i];
      SDL_HapticEffect& e = ffEff[i];
      SDL_zero(e);
      SDL_HapticDirection dir;
      SDL_zero(dir);
      dir.type = SDL_HAPTIC_POLAR;
      dir.dir[0] = f.direction;
      const Uint32 len = f.durationUs < 0 ? SDL_HAPTIC_INFINITY : Uint32(f.durationUs / 1000);
      if (f.kind != joy::FfEffect::Custom) {
        Uint16 type = f.kind == joy::FfEffect::Sine ? SDL_HAPTIC_SINE
                      : f.kind == joy::FfEffect::Square ? SDL_HAPTIC_SQUARE : SDL_HAPTIC_SAWTOOTHUP;
        if (!(feat & type)) type = SDL_HAPTIC_SINE;
        if (!(feat & type)) continue;
        e.periodic.type = type;
        e.periodic.direction = dir;
        e.periodic.length = len;
        e.periodic.period = Uint16(f.periodUs / 1000);
        e.periodic.magnitude = Sint16(level(f.magnitude));
        e.periodic.offset = Sint16(level(f.offset));
        e.periodic.attack_length = Uint16(f.attackUs / 1000);
        e.periodic.attack_level = Uint16(level(f.attackLevel));
        e.periodic.fade_length = Uint16(f.fadeUs / 1000);
        e.periodic.fade_level = Uint16(level(f.fadeLevel));
      } else {
        int peak = 0;
        for (int k = 0; k < f.sampleCount; ++k)
          if (std::abs(f.samples[k]) > std::abs(peak)) peak = f.samples[k];
        if (peak < 0) dir.dir[0] = (f.direction + 18000) % 36000;
        if (feat & SDL_HAPTIC_CUSTOM) {
          for (int k = 0; k < f.sampleCount; ++k) ffData[i][k] = Uint16(std::abs(level(f.samples[k])));
          e.custom.type = SDL_HAPTIC_CUSTOM;
          e.custom.direction = dir;
          e.custom.length = len;
          e.custom.channels = 1;
          e.custom.period = Uint16(f.periodUs / 1000);
          e.custom.samples = Uint16(f.sampleCount);
          e.custom.data = ffData[i];
        } else if (feat & SDL_HAPTIC_CONSTANT) {
          e.constant.type = SDL_HAPTIC_CONSTANT;
          e.constant.direction = dir;
          e.constant.length = len;
          e.constant.level = Sint16(std::abs(level(peak)));
        } else {
          continue;
        }
      }
      ffIds[i] = SDL_CreateHapticEffect(haptic, &e);
      if (ffIds[i] >= 0) ffReady_ = true;
    }
  }
  // FUN_0048d4b0 with force feedback: auto-centre off (DIPROP_AUTOCENTER = 0) and the spring of FUN_0044cb00 on X
  // and Y (joy::kFfSpring); only if it is created is the device ready (else the effects are released, FUN_0048d700).
  // It runs while the option is on (the original rebuilds the device on a change, A184)
  if (haptic && ffReady_) {
    ffReady_ = false;
    if (SDL_GetHapticFeatures(haptic) & SDL_HAPTIC_SPRING) {
      SDL_HapticEffect sp;
      SDL_zero(sp);
      sp.condition.type = SDL_HAPTIC_SPRING;
      sp.condition.direction.type = SDL_HAPTIC_CARTESIAN;
      sp.condition.length = SDL_HAPTIC_INFINITY;
      for (int a = 0; a < 2; ++a) {  // DICONDITION: offset, +/- coefficient, +/- saturation, dead band
        const Uint16 sat = Uint16(int64_t(joy::kFfSpring.saturation) * 65535 / 10000);
        const Sint16 k = Sint16(int64_t(joy::kFfSpring.coefficient) * 32767 / 10000);
        sp.condition.right_sat[a] = sp.condition.left_sat[a] = sat;
        sp.condition.right_coeff[a] = sp.condition.left_coeff[a] = k;
        sp.condition.deadband[a] = Uint16(joy::kFfSpring.deadBand);
        sp.condition.center[a] = Sint16(joy::kFfSpring.offset);
      }
      ffSpring = SDL_CreateHapticEffect(haptic, &sp);
      ffReady_ = ffSpring >= 0;
    }
    if (!ffReady_) {
      for (int& id : ffIds)
        if (id >= 0) { SDL_DestroyHapticEffect(haptic, id); id = -1; }
    }
  }
  // own addition (A184): pads without haptic but with rumble motors get the effects mixed into two motor levels
  rumble = !ffReady_ && joystick &&
                      SDL_GetBooleanProperty(SDL_GetJoystickProperties(joystick), SDL_PROP_JOYSTICK_CAP_RUMBLE_BOOLEAN, false);
  if (rumble) ffReady_ = true;
  caps.ff = ffReady_;  // FUN_0048d490: 0x40 (force feedback)
  return caps;
}

// option on: auto-centre off and the spring; off: the device's auto-centre again
void SdlJoystick::setSpring(bool on) {
  if (ffSpring < 0 || on == springOn) return;
  springOn = on;
  if (SDL_GetHapticFeatures(haptic) & SDL_HAPTIC_AUTOCENTER) SDL_SetHapticAutocenter(haptic, on ? 0 : 100);
  if (on) SDL_RunHapticEffect(haptic, ffSpring, SDL_HAPTIC_INFINITY);
  else SDL_StopHapticEffect(haptic, ffSpring);
}

// own addition A184: the mixed motor levels, refreshed before the 200-ms rumble runs out
void SdlJoystick::rumbleTick(bool ffOption) {
  if (!rumble) return;
  const uint64_t now = SDL_GetTicks();
  uint16_t lo = 0, hi = 0;
  if (ffOption) rumbleMix.levels(int64_t(now), lo, hi);
  else rumbleMix.stopAll();
  if (lo != rumbleLow || hi != rumbleHigh || ((lo || hi) && now - rumbleAt >= 100)) {
    SDL_RumbleJoystick(joystick, lo, hi, 200);
    rumbleLow = lo;
    rumbleHigh = hi;
    rumbleAt = now;
  }
}

// FUN_0048df80 (ECX bit, EDX 1/2), FUN_0048e030 (direction first, FUN_0044cea0), FUN_0048e160 (mode 0: all off)
void SdlJoystick::runForceFeedback(const std::vector<World::FfCmd>& cmds) {
  if (rumble) {  // FUN_0048df80 / FUN_0048e160 on the rumble mix
    const int64_t now = int64_t(SDL_GetTicks());
    for (const World::FfCmd& c : cmds) {
      if (c.mode == 0) rumbleMix.stopAll();
      else if (c.mode == 1) rumbleMix.start(c.bit, now);
      else if (c.mode == 2) rumbleMix.stop(c.bit);
    }
    ffRunning_ = 0;
    for (const joy::FfEffect* e = joy::ffEffects(); e != joy::ffEffects() + 14; ++e)
      if (e->continuous && rumbleMix.running(e->bit)) ffRunning_ |= e->bit;
    return;
  }
  for (const World::FfCmd& c : cmds) {
    if (c.mode == 0) {
      if (haptic) SDL_StopHapticEffects(haptic);
      ffRunning_ = 0;
      continue;
    }
    int i = 0;
    while (i < 14 && joy::ffEffects()[i].bit != c.bit) ++i;
    if (i == 14 || ffIds[i] < 0) continue;
    if (joy::ffEffects()[i].continuous) {
      if (c.mode == 1 && !(ffRunning_ & c.bit)) {
        SDL_RunHapticEffect(haptic, ffIds[i], 1);
        ffRunning_ |= c.bit;
      } else if (c.mode == 2 && (ffRunning_ & c.bit)) {
        SDL_StopHapticEffect(haptic, ffIds[i]);
        ffRunning_ &= ~c.bit;
      }
    } else if (c.mode == 1) {
      if (c.dir >= 0 && ffEff[i].type != SDL_HAPTIC_CUSTOM && ffEff[i].type != SDL_HAPTIC_CONSTANT) {
        ffEff[i].periodic.direction.dir[0] = c.dir;
        SDL_UpdateHapticEffect(haptic, ffIds[i], &ffEff[i]);
      }
      SDL_RunHapticEffect(haptic, ffIds[i], 1);
    }
  }
}

// FUN_0048d7c0 / joyGetPosEx (FUN_0048e200)
void SdlJoystick::poll() {
  joy::Raw r;
  if (gamepad && SDL_GamepadConnected(gamepad)) {
    joy::Pad p;
    p.lx = SDL_GetGamepadAxis(gamepad, SDL_GAMEPAD_AXIS_LEFTX);
    p.ly = SDL_GetGamepadAxis(gamepad, SDL_GAMEPAD_AXIS_LEFTY);
    p.rx = SDL_GetGamepadAxis(gamepad, SDL_GAMEPAD_AXIS_RIGHTX);
    p.ry = SDL_GetGamepadAxis(gamepad, SDL_GAMEPAD_AXIS_RIGHTY);
    p.lt = SDL_GetGamepadAxis(gamepad, SDL_GAMEPAD_AXIS_LEFT_TRIGGER);
    p.rt = SDL_GetGamepadAxis(gamepad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER);
    p.up = SDL_GetGamepadButton(gamepad, SDL_GAMEPAD_BUTTON_DPAD_UP);
    p.down = SDL_GetGamepadButton(gamepad, SDL_GAMEPAD_BUTTON_DPAD_DOWN);
    p.left = SDL_GetGamepadButton(gamepad, SDL_GAMEPAD_BUTTON_DPAD_LEFT);
    p.right = SDL_GetGamepadButton(gamepad, SDL_GAMEPAD_BUTTON_DPAD_RIGHT);
    static constexpr SDL_GamepadButton kButtons[10] = {
        SDL_GAMEPAD_BUTTON_SOUTH, SDL_GAMEPAD_BUTTON_EAST, SDL_GAMEPAD_BUTTON_WEST, SDL_GAMEPAD_BUTTON_NORTH,
        SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, SDL_GAMEPAD_BUTTON_BACK,
        SDL_GAMEPAD_BUTTON_START, SDL_GAMEPAD_BUTTON_LEFT_STICK, SDL_GAMEPAD_BUTTON_RIGHT_STICK};
    for (int i = 0; i < 10; ++i) p.button[i] = SDL_GetGamepadButton(gamepad, kButtons[i]);
    r = joy::fromPad(p);
  } else if (joystick && SDL_JoystickConnected(joystick)) {
    r.ok = true;
    const int axes = SDL_GetNumJoystickAxes(joystick);
    auto ax = [&](int i) { return i < axes ? int(SDL_GetJoystickAxis(joystick, i)) + 32768 : 32767; };
    r.x = ax(0); r.y = ax(1); r.z = ax(2); r.r = ax(3);
    if (SDL_GetNumJoystickHats(joystick) > 0) {
      switch (SDL_GetJoystickHat(joystick, 0)) {
        case SDL_HAT_UP: r.pov = 0; break;
        case SDL_HAT_RIGHTUP: r.pov = 45; break;
        case SDL_HAT_RIGHT: r.pov = 90; break;
        case SDL_HAT_RIGHTDOWN: r.pov = 135; break;
        case SDL_HAT_DOWN: r.pov = 180; break;
        case SDL_HAT_LEFTDOWN: r.pov = 225; break;
        case SDL_HAT_LEFT: r.pov = 270; break;
        case SDL_HAT_LEFTUP: r.pov = 315; break;
        default: r.pov = -1; break;
      }
    }
    const int buttons = std::min(10, SDL_GetNumJoystickButtons(joystick));
    for (int i = 0; i < buttons; ++i)
      if (SDL_GetJoystickButton(joystick, i)) r.buttons |= 1u << i;
  }
  // FUN_0048e200: a POV change (DAT_005c3a0c) keeps the old buttons and marks a button change of the same poll
  // (DAT_0063a7c4 / a7c0); it stays ignored while the POV is held with these buttons (hats that also report buttons)
  if (r.ok) {
    const uint32_t now = r.buttons;
    if (r.pov != povLast) {
      r.buttons = raw_.buttons;
      pending = now != raw_.buttons;
      pendingButtons = now;
      povLast = r.pov;
    } else if (pending && r.pov != -1 && pendingButtons == now) {
      r.buttons = raw_.buttons;
    } else {
      pending = false;
    }
  }
  // a changed button bit i -> key event 100 + i (press type 0 / release type 1, DAT_0063a7e8 = the old bits)
  for (int i = 0; i < 10; ++i)
    if (((r.buttons ^ raw_.buttons) >> i) & 1) {
      SDL_Event e{};
      e.type = (r.buttons >> i & 1) ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
      e.key.timestamp = SDL_GetTicksNS();
      e.key.scancode = SDL_Scancode(kJoyScancode + i);
      e.key.key = SDLK_UNKNOWN;
      e.key.mod = SDL_GetModState();
      e.key.down = e.type == SDL_EVENT_KEY_DOWN;
      SDL_PushEvent(&e);
    }
  raw_ = r;
}

}  // namespace sarac
