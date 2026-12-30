#pragma once
// The two movable views of the world besides the cockpit: the orbit camera of the external view (F4) and the view copy
// of a stored remote camera (View::Photo). Own state only; the world gives the time, the object radius and the stored
// camera, and places the render camera from them (World::updateCamera).

#include "game/shop.h"

namespace sarac {

// F4 orbit camera (view mode 3; keys 1..6 with group 4 in the key table, FUN_0045fb70..FUN_0045fc60): yaw offset
// DAT_00634458 (1024 = 360 deg, -/+ ms/4), pitch DAT_005b2000 (start 0x37, -/+ ms/4), distance DAT_005b2004 (start
// 2000, -/+ 4 cm per ms, max 20000, min 1.4 x object radius in FUN_00456d00). index 0..5 = keys 1..6.
struct OrbitCamera {
  bool held[6] = {};
  int yaw = 0, pitch = 0x37, dist = 2000;  // DAT_00634458 / DAT_005b2000 / DAT_005b2004
  void setKey(int index, bool down) { if (index >= 0 && index < 6) held[index] = down; }
  // one frame of ms milliseconds in the external view; objectRadius = SARAC object +0x18
  void step(int ms, int objectRadius);
};

// Camera view controls (mode 0xC, FUN_00531580 key queue, scancodes 0x4B/0x4D/0x48/0x50/0x4C): the view copy
// (DAT_006429e0) turns its forward row towards the side/up row by elapsed_ms/1024 (FUN_004b4410/44b0/4550/45f0,
// ~56 deg/s); 5 restores the stored camera (DAT_00642960). The stored camera itself does not change.
struct PhotoView {
  enum Key { PhotoLeft, PhotoRight, PhotoUp, PhotoDown };
  int cam = -1;  // camera shown in View::Photo
  int f[3] = {0, 0, 1024}, u[3] = {0, 1024, 0}, s[3] = {1024, 0, 0};  // view copy rows
  double lastMs = 0;  // DAT_00642a68
  // key 5: FUN_004b3e60(stored camera); c = nullptr: no valid camera (only the key time is cleared)
  void reset(const Player::Camera* c);
  // one key event (also the system key repeat, FUN_0045afc0): turn by t = clockMs - last event (0 for the first)
  void key(Key k, double clockMs);
  void otherKey() { lastMs = 0; }  // other keys: DAT_00642a68 = 0
};

}  // namespace sarac
