// Key commands (Key_set.cpp, docs/gameplay/17_input.md). The command table DAT_005b50c8 in SARAC.EXE holds 108 entries of
// 0x20 bytes: handler, binding 1 (mod, DIK scan code), binding 2 (mod, code), text id (name), group (1..9), context
// mask; terminated by handler 0. DLG\OPTIONS\GAME.KBD = version 1 + per command (mod1, key1, mod2, key2) as u32 - the
// default bindings (identical to the table; FUN_00464670 SetupKeyboard(DAT_0060f2ed, "DLG\OPTIONS\GAME.KBD", 0, 1)).
// Modifier bits: 1 Ctrl (DIK 0x1D), 2 Shift (0x2A/0x36), 4 Alt (0x38) - FUN_0048f2b0 @0x48f383 keeps them in
// DAT_0063dc3c; 8 = one press (without: active while held). Codes are scan codes < 0x80 without the extended bit
// (window procedure FUN_0045bb60 takes lParam bits 16..23 only: arrows = numpad keys). 0x7F = none, 0x64..0x6D =
// joystick buttons "Button 1".."Button 10" (name table FUN_00490040, joyGetPosEx FUN_0048e200).
// Lookup FUN_004565c0 (editor): binding 1 needs the same modifier bits, binding 2 ignores them. Dispatch
// FUN_0048edd0: exact modifier bits, else (modifiers held) the bindings without modifiers.
#pragma once
#include <array>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace sarac {
class Vfs;

struct KeyBinding {
  int mod = 0, key = 0x7F;
  bool none() const { return key == 0x7F || key == 0; }
  bool held() const { return !(mod & 8); }
};

struct KeyCommand {
  uint32_t handler = 0;  // original handler (identifies the command)
  std::array<KeyBinding, 2> bind;
  int text = 0;          // TEXTS index of the name
  int group = 0;         // 1 drive, 2 views, 3 camera, 4 devices/weapons, 5 radio, 6 screens, 7 settings, 8/9 debug
  // +0x1C mask: bit 0 = dispatched (FUN_0048edd0/FUN_0048f2b0), bit 1 = only after the world was entered
  // (DAT_0063dc1c, set by FUN_00471f70 and never cleared), bit 2 = listed in KEY_SET (FUN_00462fb0); bit 3 = listed
  // in the F1 overview (FUN_00460e5b), bit 4 = also listed there in the combat modes (DAT_0063971c & 0x80)
  int context = 0;
};

// command indices used by OpenSARAC (order of the table)
enum KeyCmd {
  kCmdThrottleUp = 0, kCmdThrottleDown, kCmdReverse, kCmdYawLeft, kCmdYawRight, kCmdPitchUp, kCmdPitchDown,
  kCmdRollRight, kCmdRollLeft, kCmdClimb, kCmdSink, kCmdNoBubbles, kCmdEngine, kCmdQuickStop, kCmdSilent, kCmdLights,
  kCmdViewCabin, kCmdViewOutside, kCmdLookFront, kCmdLookPort, kCmdLookAft, kCmdLookStarboard, kCmdLookUp,
  kCmdLookDown, kCmdSeraphim, kCmdCamCw, kCmdCamCcw, kCmdCamZoomIn, kCmdCamZoomOut, kCmdCamUp, kCmdCamDown,
  kCmdSonarRange, kCmdMiniSonar, kCmdSonarView, kCmdCockpitNext, kCmdCockpitPrev, kCmdDocking, kCmdTow, kCmdBeam,
  kCmdHarvestAll, kCmdBeamLeft, kCmdBeamRight, kCmdBeamBack, kCmdBeamFwd, kCmdCapsule, kCmdAutopilot, kCmdSlot1,
  kCmdSlot2, kCmdSlot3, kCmdSlot4, kCmdSlotNext, kCmdFire, kCmdEmitter, kCmdDetonate, kCmdNextTarget, kCmdRowUp,
  kCmdRowDown, kCmdCategoryPrev, kCmdCategoryNext, kCmdYes, kCmdNo, kCmdChat, kCmdRadioMain, kCmdRadioScroll,
  kCmdJammer, kCmdEndChat, kCmdCargoScreen, kCmdMapScreen, kCmdCameraScreen, kCmdRadioScreen, kCmdOptionsScreen,
  kCmdExit, kCmdMainCommands, kCmdHelp, kCmdRefineryScreen, kCmdShrink, kCmdEnlarge, kCmdMusicDown, kCmdMusicUp,
  kCmdSoundDown, kCmdSoundUp, kCmdDetail, kCmdGroundTex, kCmdObjectTex, kCmdLightFx, kCmdVisualFx, kCmdExplosions,
  kCmdMapping, kCmdLowRes, kCmdD3dLighter, kCmdD3dDarker,
  // group 9 "Debug-Funktionen" 91..96 / 98..107 (most need the debug flag DAT_006036f8 +0x530); 97 Strg Z screenshot
  kCmdDebugCtrlF12 = 91, kCmdDebugCtrlAltF1, kCmdDebugCtrlAltF2, kCmdDebugCtrlAltF3, kCmdDebugCtrlAltF4, kCmdDebugCtrlL,
  kCmdScreenshot = 97, kCmdDebugStats = 98, kCmdDebugCtrlTab, kCmdDebugAltR, kCmdDebugCtrlP, kCmdDebugCtrlE,
  kCmdDebugCtrlT, kCmdDebugCtrlB, kCmdDebugAltB, kCmdDebugShiftJ, kCmdDebugAltM,
};

// FUN_004ec240 event 0x16 (cargo screen at sea): FUN_004567b0 = table 0x5b5080 (the views FUN_0045fae0..FUN_0045fb60 =
// cabin .. Seraphim) runs at once and ends the screen; FUN_004567c0 = table 0x5b50a8 (B FUN_00460320, M FUN_00460390,
// camera FUN_004603e0, radio FUN_0045fd40, refinery owner FUN_00460350) ends it and runs after Flow_BackToSea
// (DAT_00643cd4, FUN_00479d10 case 0xB); any other command leaves the screen open
enum class SeaDialogCmd { None, Now, AfterSea };
inline SeaDialogCmd seaDialogCommand(int cmd) {
  if (cmd >= kCmdViewCabin && cmd <= kCmdSeraphim) return SeaDialogCmd::Now;
  if (cmd == kCmdCargoScreen || cmd == kCmdMapScreen || cmd == kCmdCameraScreen || cmd == kCmdRadioScreen ||
      cmd == kCmdRefineryScreen)
    return SeaDialogCmd::AfterSea;
  return SeaDialogCmd::None;
}

class Keymap {
 public:
  // command table from the EXE + GAME.KBD defaults; language 0 English, 1 Japanese, 2 German (DAT_00639754) for the
  // remapping FUN_00471950 that follows every load of the default scheme
  bool load(const Vfs& vfs, int language = -1);  // -1: the edition of the data (vfs.edition())
  const std::vector<KeyCommand>& commands() const { return cmds_; }
  std::vector<KeyCommand>& commands() { return cmds_; }
  // FUN_004565c0: command whose binding matches (DIK code, Shift/Ctrl/Alt bits); -1 = none
  int find(int dik, int mods) const;
  // FUN_0048edd0: command for a key event in the world - exact modifier bits on either binding (context bit 0), else
  // with modifiers held the bindings without modifier
  int dispatch(int dik, int mods) const;
  // GAME.KBD + FUN_00471950 (the "Default" scheme)
  void resetDefaults() { for (size_t i = 0; i < cmds_.size() && i < defaults_.size(); ++i) cmds_[i].bind = defaults_[i]; }
  // the table as linked in the EXE (no language remapping)
  void resetBuiltIn() { for (size_t i = 0; i < cmds_.size() && i < builtin_.size(); ++i) cmds_[i].bind = builtin_[i]; }
  const std::string& defaultSchemeName() const { return defaultName_; }  // "Default" (EXE string 0x5b6164)
  static int schemeVersion(const std::filesystem::path& file);
  // own scheme files (original: <name>.kbdv next to the player file, FUN_00462fb0; same layout as GAME.KBD)
  bool save(const std::filesystem::path& file) const;
  bool loadScheme(const std::filesystem::path& file);
  // FUN_0048fea0 (modifier prefix by language) + key name table FUN_00490040, e.g. "Alt P", "Umschalt Tab"
  std::string keyName(const KeyBinding& b) const;
  std::string dikName(int dik) const { return dik >= 0 && dik < 128 ? names_[size_t(dik)] : std::string(); }  // FUN_00490d90

 private:
  std::vector<KeyCommand> cmds_;
  std::vector<std::array<KeyBinding, 2>> defaults_, builtin_;
  std::string defaultName_;
  std::array<std::string, 128> names_;  // DAT_0063dc44, filled by FUN_00490040
  int lang_ = 2;
};

}  // namespace sarac
