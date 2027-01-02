#pragma once
// Copies of the weapons of other players (original stepInfo copies, FUN_004a28a0 -> FUN_00534fa0): torpedoes, harpoon,
// net package and net, and the kingpin with its cable. They only show the weapon: they move on by themselves between
// the owner's reports, hide on contact and never deal damage (the owner does). The world gives the collision test,
// the pictures (bubbles, explosions), the models and the kingpin's place through the hooks.

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>
#include "game/remote.h"
#include "game/world_context.h"

namespace sarac {

struct WeaponCopy {
  uint16_t station = 0;
  WeaponType type = WeaponType::None;
  uint8_t id = 0;
  Vec3 pos, dir;
  int speed = 0, maxSpeed = 0;
  bool hidden = false;  // +0x224: hit something locally, shown again with the next report
  double seenMs = 0;    // world clock of the last stepInfo entry (emergency end, kCopyLostMs)
  const SceneModel* model = nullptr;
  // 0xAE copy (FUN_00529b90, vtable 0x595564): launched (+0x98: warning bit 1 within 50000 unless stealthed +0x148),
  // aimed at the own SARAC (+0x244 -> +0x9C: warning bit 2)
  bool launched = false, aimed = false, stealth = false;
  // a net copy (0x0F, FUN_00534fa0 -> FUN_0052a4a0, vtable 0x5956f4) runs its own state machine in its
  // tick FUN_0052a550 from its creation: +0x22C phase 0..4, +0x230 time, +0x234 distance to the owner's front point
  // (set at the first tick), +0x154 / +0x158 reel speed (0 / 1000); radius FUN_0052ad30 as the own net
  int netPhase = 0, netT = 0, netDist = 0, netSpeed = 0;
  // A215: torpedo copies (FUN_00529840) count +0x22C += 20 per tick and leave a cloud.bi bubble every 100 ms;
  // the package copy (FUN_0052a140) hangs at the owner's front point at its own distance +0x22C (grows by speed)
  int bubbleMs = 0, pkgDist = 0;
  float roll = 0;  // side row +0x98 from the entry (World::rowsFromRoll)
};

// copy of a foreign kingpin with its cable (FUN_00529030, class 0x4E29): one per owner station
struct KingpinCopy {
  uint16_t station = 0, target = 0;
  uint8_t id = 0;
  int speed = 0, dist = 0;
  int fwd[3] = {0, 0, 1024}, up[3] = {0, 1024, 0}, side[3] = {1024, 0, 0};
  Vec3 pos;
  bool shown = false;  // owner in sight
  std::shared_ptr<MoveState> moves;
};

// Weapons of other players (original stepInfo copies, FUN_004a28a0 -> FUN_00534fa0): per station the steps of its
// latest report and the age of that report (ms); copies of stations not listed are removed. The copies only show the
// weapon: they move on by themselves, hide on contact (vtable +0xBC) and never deal damage (the owner does).
struct RemoteWeapons {
  uint16_t station = 0;
  int64_t netTime = 0;
  int ageMs = 0;
  std::vector<WeaponStep> steps;
  std::optional<KingpinStep> kingpin;
};

struct LaunchMark {
  uint16_t station = 0;
  WeaponType type = WeaponType::None;
  uint8_t id = 0;
  bool aimed = false, stealth = false;
  double ms = 0;
};

class WeaponCopies {
 public:
  struct Hooks {
    std::function<const SceneModel*(const std::string&)> model;  // object file -> model (loaded once)
    std::function<std::shared_ptr<MoveState>()> kingpinMoves;     // move groups of a new kingpin copy
    std::function<bool(const WeaponCopy&)> touches;  // Object_CollideObjects FUN_0054a240 without the owner's proxy
    std::function<void(const Vec3&)> bubble;          // the cloud.bi of a torpedo copy's trail
    std::function<void(WeaponType type, const Vec3&)> explosion;  // expl.bi / blexpl.bi (shock torpedo)
    std::function<void(KingpinCopy&)> placeKingpin;   // FUN_005290e0 at the owner (or the tow target)
  };
  WeaponCopies(const WorldContext& ctx, Hooks hooks) : ctx_(ctx), hooks_(std::move(hooks)) {}

  // A215, own: a copy ends with 0x0F (WeaponEnded) or when its owner stops reporting, as in the original;
  // one missing from its owner's reports for this long is dropped anyway (a lost end; any flight ends earlier)
  static constexpr double kLostMs = 20000;
  static constexpr int kPackageMaxSpeed = 2000;  // +0x158 of the package copy (FUN_0052a0e0, exe constant)

  std::vector<WeaponCopy> list;
  std::vector<KingpinCopy> kingpins;
  std::vector<LaunchMark> marks;        // 0xAE received before the copy exists (kept 3000 ms)
  std::map<uint16_t, int64_t> lastNet;  // network time of the last report applied per station
  int bubbles = 0, explosions = 0;      // bubble clouds / explosions of torpedo copies so far (tests)

  void sync(const std::vector<RemoteWeapons>& reports);
  void update();  // one 20 ms tick of every copy and kingpin copy
  void ownerLeft(uint16_t station);  // 0x01: the owner's copies explode and are gone
  void clear();
  void launcherShotFrom(uint16_t station, WeaponType type, uint8_t id, bool atMe, bool stealth);
  void ended(uint16_t station, WeaponType type, uint8_t id, const Vec3& pos);  // 0x0F
  // stepInfo type number of a launcher (vtable +0x60 = +0x20C from its launch function): light 1 (FUN_00555790),
  // shock 0x13 (FUN_00555ee0), heavy 2 (FUN_00556670), harpoon 3 (FUN_00556c00)
  static WeaponType launcherNetType(int ammoType);
  static void crossNormalized(const int a[3], const int b[3], int out[3]);  // FUN_00553370: n(a x b), 1024 long
  static void kingpinTick(KingpinCopy& k);
  bool tick(WeaponCopy& c);             // FUN_00529840 / FUN_00528e70 / FUN_0052a140 (20 ms); false = gone
  void netPhase(WeaponCopy& c) const;   // FUN_0052a550: the net copy's phase / time / distance (20 ms)
  void explode(const WeaponCopy& c, const Vec3& at);  // FUN_00529840 with +0x146 = 0: the explosion picture

 private:
  const WorldContext& ctx_;
  Hooks hooks_;
};

}  // namespace sarac
