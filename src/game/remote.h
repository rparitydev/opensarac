// Submarines of other players, SDL- and network-free. The original keeps the last report of every foreign
// station (Net_PlayerObjectUpdate FUN_004a2580: position and rows set from the report without smoothing, velocity
// +0x160..+0x168 from the shorts +0x1D.., receive time +0x210) and moves the proxy on in its tick (vtable +0x14
// FUN_00526660): fixed 20 ms steps, pos += trunc(vel * 20 / 1000) per axis, no limit until the next report; a towed
// proxy (status +0x10 bit 7) has velocity 0 and follows its tower (FUN_0051eb30, World::towTick). docs/protocol.md
#pragma once
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <optional>
#include <vector>

#include "game/weapon_type.h"
#include "render/raster.h"

namespace sarac {

// One moving weapon of a submarine as the others see it: the original status message carries up to 12 such "stepInfo"
// entries (Weapon_NetStepInfo FUN_00521820 -> Net_StatusAddWeapon FUN_004ab140); the receivers keep copies that only
// show the weapon (Net_PlayerObjectUpdate caller FUN_004a28a0 -> FUN_00534fa0). docs/protocol.md
struct WeaponStep {
  // the type number of the weapon object (vtable +0x60, FUN_00533be0 / FUN_00534fa0)
  WeaponType type = WeaponType::None;
  uint8_t id = 0;   // +0x146: running number 1..63 of the owner (FUN_004a21d0)
  Vec3 pos, dir;    // cm, unit direction (+0x80)
  int speed = 0, maxSpeed = 0;  // cm/s (+0x154 / +0x158)
  // the side row +0x98 as its turn about dir against the horizontal side (radians, World::rowsFromRoll)
  float roll = 0;
};
constexpr size_t kMaxWeaponSteps = 12;  // "Too many weapons in stepInfo packet"
// A weapon of the owner that ended (original 0x0F from the projectile destructor FUN_00523190 and the mine ticks):
// the copies explode there
struct WeaponGone {
  uint16_t station = 0;
  WeaponType type = WeaponType::None;
  uint8_t id = 0;
  Vec3 pos;
};

// The winch's kingpin with its cable (original stepInfo entry 0xFF: Net_StatusAddKingpin FUN_004ab220 from the kingpin's
// vtable +0x5C FUN_00525a50). It carries no position: the receivers hang the copy at the owner (FUN_005290e0: owner -
// up * distance). Running number +0x146, tow target = station of the object at DAT_00643994 (+0x20E, 0 = none), speed
// +0x154, cable distance +0x214, rows +0x80 (forward) and +0x98 (side), 1024 long.
struct KingpinStep {
  uint8_t id = 0;
  uint16_t target = 0;
  int speed = 0, dist = 0;
  int fwd[3] = {0, 0, 1024}, side[3] = {1024, 0, 0};
};

struct RemoteReport {
  uint16_t station = 0;
  int64_t netTime = 0;  // network time of the report (ms)
  Vec3 pos, vel;        // cm, cm/s
  float yaw = 0, pitch = 0, roll = 0;  // radians as Submarine
  int shipClass = 0;    // index into TRN\PLAYER.GXT
  bool teleported = false;
  uint16_t towedBy = 0;
  int noise = 0;        // Player +0x178 of the sender
  // status byte +0x12 (Net_BuildOwnStatus FUN_004ab440): bit 0 +0x400 sonar artifact (proxy +0x278: not on the sonar),
  // bit 6 +0x28C docking device (proxy +0x274), bit 7 +0x388 escape capsule (proxy made from escape.ob, +0x270)
  bool quiet = false, dockDevice = false, capsule = false;
  bool throttle = false;  // +0x15C != 0 (status byte +0x10 bits 0..6 - 10): the tow checks (FUN_00521e30)
  bool jammer = false;    // status byte +0x14 bit 7: jammer running (proxy +0x2C0)
  // FUN_004ab440 -> FUN_004a2580: artifacts +0x404 sight / +0x408 copy / +0x414 shield / +0x418 blind /
  // +0x41C chaff (status byte +0x12 bits 1..5), damper active (+7 bit 28), engines (+0x19C, byte +0x14 bit 5),
  // turning (+0x1A8, bit 6), outpost gun flags per city 1..4 (+0x17C..+0x188, byte +0x13 bits 4..7), remain
  // (+7 bits 20..26 -> proxy +0x2C4)
  bool sight = false, copy = false, shield = false, blind = false, chaff = false, damper = false;
  bool engine = false, turning = false;
  uint8_t guns = 0;
  int remain = 100;
  int throttlePct = 0, light = 0;  // v47: Player +0x15C, +0x210 - the server's life support
  bool silent = false, relief = false;  // v48: +0x270, FUN_004be720 - the server computes the noise
  bool autopilot = false;  // v50: +0x30C - the server's crash check skips it
  std::vector<WeaponStep> weapons;  // stepInfo entries
  std::optional<KingpinStep> kingpin;  // stepInfo entry 0xFF
};

class RemoteSubs {
public:
  static constexpr int64_t kStepMs = 20;     // FUN_00526660: accumulator +0x1B4 in 20 ms steps
  static constexpr int64_t kFreshMs = 4000;  // NetSub_TakeDamage FUN_00526350: a hit is forwarded only while younger
  // **assumption** A209: the original client removes a proxy only on the server's 0x01 (Net_RecvDeleteSubmarine
  // FUN_004a33c0) - a station the server stops reporting (sum distance > 99999, the original server) drifts on there without
  // limit. OpenSARAC drops a station without report for this long instead (own rule, same as the freshness kFreshMs;
  // the transport's pruneOthers forgets the station after 4000 ms as well, so a proxy could not be kept updated anyway)
  static constexpr int64_t kDropMs = 4000;

  struct View {
    uint16_t station = 0;
    Vec3 pos;
    float yaw = 0, pitch = 0, roll = 0;
    int shipClass = 0;
    bool fresh = false;
    // Net_RecvPlayerInfo FUN_004a2e90 -> NetSub_SetInfo FUN_00526b00: name +0x125, rank +0x2BF (0x11 byte 0x23 >> 2)
    std::string name;
    int rank = 0;
    int city = 0;  // team / home city 1..6 of the player (PlayerInfo), 0 = none: friend test of mines (vtable +0x80)
    int noise = 0;                    // +0x178 from the report: sonar range of the others (FUN_00528af0)
    int cityFlags = 0, beaconFlags = 0;  // PlayerInfo +0x2BE / +0x2BD (sonar colour FUN_00526c50)
    bool quiet = false, dockDevice = false, capsule = false;  // proxy +0x278 / +0x274 / +0x270
    Vec3 vel;                         // reported velocity: speed +0x154 = |vel| (FUN_004a2580)
    uint16_t towedBy = 0;             // status +0x10 bit 7 / +0x1D: towed by this station (proxy +0x1BC)
    bool throttle = false;            // proxy +0x15C != 0
    bool jammer = false;              // proxy +0x2C0 (FUN_004a2580 from status byte +0x14 bit 7)
    // FUN_004ab440 -> FUN_004a2580: artifacts +0x404 sight / +0x408 copy / +0x414 shield / +0x418 blind /
    // +0x41C chaff (status byte +0x12 bits 1..5), damper active (+7 bit 28), engines (+0x19C, byte +0x14 bit 5),
    // turning (+0x1A8, bit 6), outpost gun flags per city 1..4 (+0x17C..+0x188, byte +0x13 bits 4..7), remain
    // (+7 bits 20..26 -> proxy +0x2C4)
    bool sight = false, copy = false, shield = false, blind = false, chaff = false, damper = false;
    bool engine = false, turning = false;
    uint8_t guns = 0;
    int remain = 100;
    bool stepped = false;  // pos already carries the per-step ground / ceiling correction (update with a corrector)
  };
  // FUN_00526660 per 20 ms step after the move: vtable +0x38 FUN_00527050 (ground lift) or the ceiling; gets the
  // report (class, angles) and the moved position, returns the corrected one (World::remoteGroundStep)
  using Corrector = std::function<Vec3(const RemoteReport&, const Vec3&)>;

  // A report older than or as old as the last one of its station is ignored (+0x214 packet stamp); the proxy jumps to
  // the reported pose, nowNet is its receive time (+0x210)
  void report(const RemoteReport& r, int64_t nowNet);
  // Computes the views at network time nowNet; stations without report for longer than dropMs are removed (own rule).
  // With a corrector (A209) the proxy is moved on step by step from its last place and corrected after each
  // step like the original, so a lift stays (the position +0x74.. is the proxy's state); without one it is predicted
  // from the report alone (tests, no terrain).
  void update(int64_t nowNet, int64_t dropMs = kDropMs, const Corrector& correct = {});
  const std::vector<View>& views() const { return views_; }
  // A223: raises the proxy's place by dy until its next report (the lift of the own towed SARAC)
  void lift(uint16_t station, float dy);
  void clear() { subs_.clear(); views_.clear(); }
  size_t size() const { return subs_.size(); }

private:
  struct Sub {
    RemoteReport r;
    int64_t receivedNet = 0;  // +0x210
    Vec3 cur;                 // +0x74.. after the steps done so far (corrector path)
    int64_t steps = 0;        // whole 20 ms steps done since receivedNet
    float lift = 0;           // lifts since the report (the path without corrector)
  };
  static Vec3 predict(const RemoteReport& r, int64_t receivedNet, int64_t t);
  std::map<uint16_t, Sub> subs_;
  std::vector<View> views_;
};

// Net_RecvPlayerInfo FUN_004a2e90 (asm 0x4a2f28..0x4a2f4e) -> NetSub_SetInfo FUN_00526b00 (asm 0x526b48..0x526b78): the
// proxy takes the player record's fields of 0x11 with masks - home city byte 0x24 & 7 (+0x2BC), rank byte 0x23 >> 2
// & 0xF (+0x2BF), city flags byte 0x25 & 0xF (+0x2BE, the bans of the cities 1..4), beacon flags byte 0x26 & 0x1F
// (+0x2BD). The server fills them from the record like the original server (A219).
inline void setProxyInfo(RemoteSubs::View& v, const std::string& name, int city, int rank, int cityFlags,
                         int beaconFlags) {
  v.name = name;
  v.city = city & 7;
  v.rank = rank & 0xF;
  v.cityFlags = cityFlags & 0xF;
  v.beaconFlags = beaconFlags & 0x1F;
}

// GameSound_Poll FUN_00459830 (asm 0x4599ec..0x459a89) walks every mover (DAT_006439b8): engine flag +0x19C ->
// looping sound code 3 (ENGIN2C), turning flag +0x1A8 -> code 4 (ENGINE22), both through GameSnd_PlaySubmarine
// FUN_00459690 at the mover's position +0x74 with its velocity +0x160 (channels +0x1A0/+0x1A4, +0x1AC/+0x1B0); a
// channel is stopped (FUN_00495f10) once its flag drops. For the foreign SARAC proxies the flags come from 0x0A.
struct RemoteVoice {
  uint16_t station = 0;
  int code = 0;  // sound table index (0x5B2028): 3 engine, 4 turning
  Vec3 pos, vel;
};
std::vector<RemoteVoice> remoteSubVoices(const std::vector<RemoteSubs::View>& views);
// The loop codes of one mover from its flags (the same rule for the own player, which FUN_005330c0 also puts into
// DAT_006439b8: callers 0x4b5bd1 / 0x5323ed; FUN_00459690 has no other callers than this poll)
inline std::vector<int> subVoiceCodes(bool engine, bool turning) {
  std::vector<int> c;
  if (engine) c.push_back(3);   // +0x19C -> ENGIN2C
  if (turning) c.push_back(4);  // +0x1A8 -> ENGINE22
  return c;
}

}  // namespace sarac
