// The type number of a moving weapon: what the station report carries for each of its weapons (stepInfo entry), what
// the receivers' copies and the server's weapon tracks keep, and what WeaponEnded names. The numbers are those of the
// original's weapon objects (vtable +0x60, FUN_00533be0) and stay the same on the wire. docs/gameplay/07_weapons.md
#pragma once
#include <cstdint>

namespace sarac {

enum class WeaponType : uint8_t {
  None = 0,             // not reported (a weapon of the own world that is not in the station report)
  LightTorpedo = 1,     // light launcher, magazine type 0
  HeavyTorpedo = 2,     // heavy launcher, magazine type 4 (heavy.ob)
  Harpoon = 3,          // harpoon launcher, magazine type 6 (harpoon.ob)
  NetPackage = 0x0E,    // the net launcher's package on its way (packnet.ob, FUN_00557eb0)
  Net = 0x0F,           // the opened net (net.ob)
  ShockTorpedo = 0x13,  // shock launcher, magazine type 2: drains the target's energy (FUN_00555ee0)
};

// the three torpedo kinds (bubble trail, explosion on the ground, sight checks of the server)
constexpr bool isTorpedo(WeaponType type) {
  return type == WeaponType::LightTorpedo || type == WeaponType::HeavyTorpedo || type == WeaponType::ShockTorpedo;
}
// the two stages of the net (the package becomes the net under the same running number)
constexpr bool isNetStage(WeaponType type) { return type == WeaponType::NetPackage || type == WeaponType::Net; }
// the byte on the wire and in the keys of the server's maps
constexpr uint8_t toByte(WeaponType type) { return static_cast<uint8_t>(type); }

}  // namespace sarac
