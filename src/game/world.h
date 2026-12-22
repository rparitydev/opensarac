// 3D world view: terrain + city objects around the camera, free-flight camera.
// Uses the original world coordinate system (docs/formats/terrain.md): x/z in world units,
// origin at the map centre, cell = 4096 units, row index grows with decreasing z, y up.
// SDL-free; platform forwards held keys via setKey().
#pragma once
#include <utility>
#include <ctime>
#include <functional>
#include <optional>
#include <array>
#include <map>
#include <set>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "core/sprite.h"
#include "game/sensor_rules.h"
#include "game/private_chat.h"
#include "game/trade.h"
#include "game/radio.h"
#include "game/hud.h"
#include "game/moves.h"
#include "game/debris.h"
#include "core/catalog.h"
#include "game/lifesupport.h"
#include "game/shop.h"
#include "game/animals.h"
#include "game/outposts.h"
#include "game/points.h"
#include "game/police.h"
#include "game/mine_sim.h"
#include "game/ram_sim.h"
#include "game/remote.h"
#include "game/torpedo_sim.h"
#include "game/refineries.h"
#include "core/city.h"
#include "core/image.h"
#include "core/object.h"
#include "core/terrain.h"
#include "game/audio.h"
#include "game/ship.h"
#include "game/joystick.h"
#include "game/sub.h"
#include "render/raster.h"

namespace sarac {
class OwnTexts;
class Vfs;

// Start of the animal path clock (DAT_00640e5c offset); < 0 = system timer as in the original, >= 0 fixed (selftest:
// reproducible animal positions)
inline double g_worldClockStart = -1;

class World {
 public:
  void debugGateNormals(int& count, int& flips) const { count = gateCount_; flips = gateFlips_; }
  int debugDocksWithoutGate() const {  // docking points without their k-th StoreFacet (fallback in dockState)
    int n = 0;
    for (const Instance& in : instances_)
      if (in.hasDock && in.docks.size() > in.gates.size()) n += int(in.docks.size() - in.gates.size());
    return n;
  }
  struct DebugGate { int inst, gate, city; Vec3 centre, normal; };
  std::vector<DebugGate> debugCityGates() const {  // every gate of every city building (not the outposts)
    std::vector<DebugGate> v;
    for (size_t i = 0; i < instances_.size(); ++i)
      if (instances_[i].outpost < 0)
        for (size_t g = 0; g < instances_[i].gates.size(); ++g)
          v.push_back({int(i), int(g), instances_[i].city, instances_[i].gates[g].centre, instances_[i].gates[g].normal});
    return v;
  }
  bool debugInsideModelBox(const Vec3& p, int city) const {  // the model box alone (without the tag 0x88 list)
    for (const Instance& in : instances_) {
      if (in.city != city || !in.model) continue;
      const ObModel& b = in.model->ob;
      const Vec3 l = in.toLocal(Vec3{p.x - in.pos.x, p.y - in.pos.y, p.z - in.pos.z});
      if (l.x >= b.minX && l.x <= b.maxX && l.y >= b.minY && l.y <= b.maxY && l.z >= b.minZ && l.z <= b.maxZ) return true;
    }
    return false;
  }
  const Image* debugTexture(const std::string& dir, const std::string& name) { return texture(dir, name); }
  const Image* debugGroundTexture(size_t i) const { return i < textures_.size() ? textures_[i].get() : nullptr; }
  int debugDockGate() const { return dock_.gate; }
  void debugSetBackfaceCulling(bool on) { cullBackfaces_ = on; }
  int debugDockInst() const { return dock_.inst; }
 public:
  // Tractor beam point (FUN_00536850): follows the mouse in the cabin views (DAT_00634450 2 / 4): lateral
  // u = (mx * 4000 + W/2) / (W - 1) - 2000, forward f = ((H - my - 1) * 6000 + H/2) / (H - 1) + 1500 (cm, heading
  // vector without pitch), on the ground (terrain vtable +0x6C). Catch FUN_00537e60 -> FUN_0054b470 / FUN_004b0f80:
  // objects with |dx| + |dy| + |dz| < 2 * radius (+0x18) around the point.
  void setMouse(int x, int y) { mouseX_ = x; mouseY_ = y; }
  bool beamPoint(Vec3& p) const;   // false outside the cabin views
  bool beamCatches(const Vec3& objPos, float radius) const;
  bool aimBeamAt(const Vec3& target);
  // "Ernte alles" running (DAT_00643cf0) or a caught object on its way to the SARAC (DAT_0064ea88)
  bool catching() const { return harvestAll_.phase != 0 || flyer_.on; }
  bool harvestAllOn() const { return harvestAll_.phase != 0; }
  const std::vector<long long>& harvestAllList() const { return harvestAll_.list; }  // (tests) DAT_00643b98
  int terrainWidth() const { return terrain_ ? terrain_->width : 0; }
  const Catalog& catalogRef() const { return catalog_; }
  bool flyerPos(Vec3& p) const { if (flyer_.on) p = flyer_.pos; return flyer_.on; }
  // FUN_00492070 SetMousePosition requested by the beam (FUN_00536700); the platform layer warps the cursor
  bool takeMouseWarp(int& x, int& y) { if (!mouseWarp_) return false; mouseWarp_ = false; x = mouseX_; y = mouseY_; return true; }
  // tests: SARAC 40 m before the target (heading +z, 3 m above the ground), cabin view, beam aimed at it
  bool debugAimBeam(const Vec3& t) {
    setPose(worldToCellX(t.x), worldToCellZ(t.z - 4000), 300, 0, 0);
    view_ = View::Cockpit;
    return aimBeamAt(t);
  }
 public:
  // GRAPHIC.DLG (FUN_004ce070): 4 Bodentexturen DAT_0060f28e (off: one colour per ground texture, FUN_00546c30 case 2),
  // 6 Objekttexturen DAT_0060f292 (off: only bitmap facets of plain-colour decoration objects drawn flat, FUN_00446d70), 10 Visuelle Effekte DAT_0060f29a ->
  // DAT_005dbd3c (off: no decoration, FUN_00542390), Bildschirmgroesse DAT_0060f2a7 1..5 (FUN_00471320: 5 - n steps of
  // x+32 / y+24 / w-64 / h-48 while w > 384). The city view (FUN_00545d20) always uses the textures.
  // 12 Explosionen DAT_0060f29e (off: lowexpl.bi instead of expl.bi in FUN_00542d20 / FUN_00542ef0 / FUN_005223e0 /
  // FUN_005244d0 / FUN_00549210 / FUN_00529840 / FUN_004be760 / FUN_004a8150; blexpl.bi and the shredded animal
  // FUN_0052ba40 stay).
  // 8 Lichteffekte DAT_0060f296: point lights of the explosion sprites (docs/gameplay/18_world_rendering.md; the LMASK screen mask is
  // not done yet A140)
  struct Graphics { bool groundTextures = true, objectTextures = true, visualEffects = true; int screenSize = 5;
                    bool explosions = true, lights = true;
                    // "Auflösung" DAT_005dbd50 (FUN_00530570): 1 full, 2 scene 640x240 (rows doubled, FUN_0056d140),
                    // 3 scene 320x240 (2x2 pixels, FUN_0056d09d); only with the full screen size
                    int resolution = 1; };
  void setGraphics(const Graphics& g) { gfx_ = g; }
  const Graphics& graphics() const { return gfx_; }
  static void viewRect(int screenSize, int& x, int& y, int& w, int& h);  // FUN_004712c0 + n x FUN_00471320
  // the cells of the terrain walk FUN_00544ca0 -> FUN_00544f80 in visiting order (A140): view square DAT_00643f08
  // around the camera (cam x / z, forward row fx / fy / fz at scale 1024, half side range = DAT_00620378 *
  // DAT_006202b0), row extents by FUN_00538b00, rows and row parts as the original; cells as (x >> shift, z >> shift)
  static std::vector<std::array<int, 2>> terrainScan(int camX, int camZ, int fx, int fy, int fz, int range, int shift);
  // FUN_00548290: the rectangle DAT_006494b8 < x < DAT_006494b0, DAT_006494bc < z < DAT_006494b4 (bounding box of
  // the camera and the four far corners of the view at depth range, world positions from the caller, each pulled to
  // y = 0 by FUN_00548220); map size in world units; returns {minX, minZ, maxX, maxZ}
  static std::array<int, 4> scanCullRect(const std::array<std::array<int, 3>, 5>& pts, const std::array<int, 3>& cam,
                                         int mapW, int mapD);
  static bool facetHasBlocks(const ObModel& ob, int facet);                      // +0x44 != 0 (A198)
  static bool backFacingInCamera(const Vec3& p0, const Vec3& p1, const Vec3& p2);  // FUN_004b0b20 winding (A198)
 public:
  enum Key { Forward, Back, Left, Right, Up, Down, PitchUp, PitchDown, Fast, KeyCount };  // free camera (F11)
  // F2 (2), F4 (3), F5 (4), F11 (10), remote camera (12); look directions F6 port (5), F7 aft (6), F8 starboard (7),
  // F9 up (8), F10 down (9) - FUN_00458b40, cameras in FUN_00457990 (table 0x458b08)
  enum class View { Cockpit, External, Forward, Seraphim, Photo, Port, Aft, Starboard, Up, Down };

  explicit World(const Vfs& vfs);
  bool ok() const { return terrain_ != nullptr; }
  const std::string& error() const { return error_; }

  void placeAtCity(int cityIndex);        // 0 Gabriel, 1 Janus, 2 Demeter, 3 Passage
  void setPose(float cellX, float cellZ, float heightAboveGround, float yawDeg, float pitchDeg);
  void setKey(Key k, bool down) { keys_[k] = down; }
  // F4 orbit camera (view mode 3; keys 1..6 with group 4 in the key table, FUN_0045fb70..FUN_0045fc60): yaw offset
  // DAT_00634458 (1024 = 360 deg, -/+ ms/4), pitch DAT_005b2000 (start 0x37, -/+ ms/4), distance DAT_005b2004 (start
  // 2000, -/+ 4 cm per ms, max 20000, min 1.4 x object radius in FUN_00456d00). index 0..5 = keys 1..6.
  void setOrbitKey(int index, bool down) { if (index >= 0 && index < 6) orbitHeld_[index] = down; }
  int orbitYaw() const { return orbitYaw_; }
  int orbitPitch() const { return orbitPitch_; }
  int orbitDist() const { return orbitDist_; }
  int objectRadius() const { return int(subRadius()); }  // tests: SARAC object +0x18
  // joystick (docs/gameplay/17_input.md): options DAT_0060f2c5 / c9 / cd, calibration periph.cfh; called once per frame
  // before update() with the poll of this frame (dialogOpen: a dialog window is open, no POV views)
  struct JoyOptions { bool stick = false, rudder = false, throttle = false; };
  void joystickFrame(const joy::Raw& raw, const joy::Calib& c, const JoyOptions& o, bool dialogOpen);
  const Submarine::JoyTick& joyTick() const { return sub_.joy; }  // tests
  // force feedback (docs/gameplay/17_input.md): commands for the platform - mode 1 start / play (FUN_0048df80 EDX 1,
  // with dir >= 0 FUN_0048e030), 2 stop, 0 all off (FUN_0048e160); option DAT_0060f2d1, device DAT_0063a7d8
  struct FfCmd { uint32_t bit = 0; int mode = 0; int dir = -1; };
  void setForceFeedback(bool option, bool device) { ffOption_ = option; ffDevice_ = device; }
  std::vector<FfCmd> takeFfCmds() { std::vector<FfCmd> c; c.swap(ffCmds_); return c; }
  int ffFlags() const { return ffFlags_; }  // Player +0x44B (tests)
  // FUN_004b66a0 0x4b77f8: docked at a refinery (FUN_004c4160) - stop (FUN_004bc9f0), FUN_004c4720 + effect 0x40
  void dockRefinery();
  // teleport cross-fade (FUN_00531580): FUN_004c2e70 sets +0x3E4; after the next drawn frame FUN_00530110 takes it as
  // the new picture, plays TELEPORT (9) and clears the flag; at the end of the fade (FUN_005301a0) effect 0x20 stops
  // Multiplayer: submarines of other players to draw (from RemoteSubs) and the own one as a report (station 0,
  // network time filled in by the caller)
  // the views with the height clamp of FUN_00526660 (asm 0x5267cb..0x5267f9) after each step: lift by the
  // ground correction vtable +0x38 FUN_00527050 (10 hull points of the class model's box, max(ground + 1 - y) where
  // ground >= y), else at most sea level (terrain +0x5C) + 29500 (0x733C).
  // A209: views from RemoteSubs::update with remoteGroundStep as corrector are already corrected per 20 ms
  // step (stepped); others (tests, no corrector) are corrected here once.
  void setRemoteSubs(const std::vector<RemoteSubs::View>& v);
  // one correction after a 20 ms step (FUN_00526660 -> FUN_00527050 or the ceiling); the RemoteSubs corrector
  Vec3 remoteGroundStep(int shipClass, float yaw, float pitch, float roll, Vec3 pos);
  static constexpr int kRemoteCeiling = 29500;
  // tests: the sonar copies (SONOPRO, proxy +0x280) of a foreign SARAC: 3 x (x, z) offsets, null without the bit
  const std::array<int, 6>* debugCopyGhosts(uint16_t station) const {
    auto it = copyGhosts_.find(station);
    return it == copyGhosts_.end() ? nullptr : &it->second;
  }
  bool debugForeignDamperNear() const { return foreignDamperNear(); }
  // tests: the radius of a station's net copy (FUN_0052ad30, -1 = no copy) and n copy ticks of 20 ms
  int debugNetCopyRadius(uint16_t station) const;
  void debugTickWeaponCopies(int n) { for (int i = 0; i < n; ++i) updateWeaponCopies(); }
  // tests: n steps of FUN_0051eb30 for a proxy starting at its pose; a = the angle fields afterwards
  static bool debugTowFollow(Vec3& pos, float& yaw, float& pitch, float& roll, int a[3], const Vec3& tpos, float tyaw,
                             float tpitch, float troll, int ms, int steps);
  size_t debugRemoteVoices() const { return remoteVoices_.size(); }
  const std::vector<RemoteSubs::View>& remoteSubs() const { return remote_; }
  int remoteOnSonar() const { return remoteOnSonar_; }
  void debugRenderSonar() { renderSonar(); }
  uint16_t debugRemoteSonarColour(const RemoteSubs::View& v) const { return remoteSonarColour(v); }  // tests: foreign SARACs drawn on the last sonar picture
  RemoteReport ownReport() const;  // with the stepInfo entries of the own moving weapons
  int remoteDrawn() const { return remoteDrawn_; }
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
  void setOwnStation(uint16_t s) { ownStation_ = s; }  // multiplayer: the own station (tow target of a kingpin copy)
  // Docking to another player (Player +0x290: 0 none, 1 asked and waiting up to 3000 ms (+0x298), 2 docked
  // with the station +0x294). Started by the collision with a foreign SARAC (Player_DockToPlayer FUN_004c0330); the
  // messages go out through takeDockMessages (0 request 0x1C with the receiver's pose, 1 accept 0x1D, 2 release 0xB8).
  struct DockMessage { int kind = 0; uint16_t station = 0; DockPose pose; };
  std::vector<DockMessage> takeDockMessages() { std::vector<DockMessage> m; m.swap(dockOut_); return m; }
  // seabed objects taken with the tractor beam (spawn keys >= 0, World::startFlyer) for the server's
  // inventory check; spawnByKey finds such an object wherever the own SARAC is (the server's lookup)
  struct PickedUp { long long key; int item; };  // key < 0: a carcass / salvage object
  std::vector<PickedUp> takePickups() { std::vector<PickedUp> k; k.swap(pickups_); return k; }
  bool spawnByKey(long long key, int& itemId, Vec3& pos) const;
  void dockRequestFrom(uint16_t station, const DockPose& pose);  // 0x1C received: FUN_004c0130
  void dockAcceptFrom(uint16_t station);                         // 0x1D received: FUN_004c0610
  void dockReleaseFrom(uint16_t station);                        // 0xB8 received: FUN_004aa570
  int playerDockState() const { return pdState_; }
  uint16_t playerDockPartner() const { return pdPartner_; }
  // Winch tow (docs/gameplay/09_harvesting.md): the extending kingpin touches another SARAC (Kingpin_Tick FUN_00525550:
  // both standing still, its docking device in, the winch >= 0.01) -> 0xA7 to it and the kingpin waits on it (+0x220,
  // at most 10000 ms "CONNECTOR: Timeout"); it answers 0xA8 / 0xA9 (FUN_004a8ef0) and reports itself towed (status
  // +0x10 bit 7); the tower takes it (FUN_004c32c0: +0x394), the towed one is pulled up and hangs 400 below the tower
  // (FUN_0051eb30), then the tower is hooked (+0x398, FUN_004c3320) and drives at a quarter speed (FUN_004bc190).
  // K, a moving tower, a towed one that moves or a broken winch unhook (FUN_004c3340 -> 0x2D to all, 4000 ms pause).
  // Messages: 0 request 0xA7, 1 accept 0xA8, 2 refuse 0xA9, 3 release 0x2D (station = the towed one).
  struct TowMessage { int kind = 0; uint16_t station = 0; };
  std::vector<TowMessage> takeTowMessages() { std::vector<TowMessage> m; m.swap(towOut_); return m; }
  void towRequestFrom(uint16_t station);             // 0xA7 received: FUN_004a8ef0
  void towAnswerFrom(uint16_t station, bool accept); // 0xA8 FUN_004a8f80 / 0xA9 FUN_004a8ff0
  void towReleaseFrom(uint16_t station);             // 0x2D received: FUN_004a5120
  // A276: 0x01 exit code 3 received (FUN_004a33c0): towed by that station -> follow it into the city
  // (SEL_CITY id); takeTowedIntoCity() hands the city to the main loop once (FUN_00534950 -> Game_ExitWorld), else 0
  void cityEnteredBy(uint16_t station, int city);
  void setTowedByForTest(uint16_t station) { towedBy_ = station; }
  int takeTowedIntoCity() { const int c = towedIntoCity_; towedIntoCity_ = 0; return c; }
  uint16_t towing() const { return towing_; }        // Player +0x394
  bool towHooked() const { return towHooked_; }      // +0x398
  uint16_t towedBy() const { return towedBy_; }      // +0x1BC
  bool towAttached() const { return towAttached_; }  // +0x1C0
  uint16_t towTarget() const { return towTarget_; }  // DAT_00643994 (the kingpin's target)
  bool towPending() const { return towPending_; }    // kingpin +0x220
  // the pose a towed foreign SARAC is drawn at (FUN_0051eb30 on its proxy), nullopt = not towed
  struct TowView { Vec3 pos; float yaw = 0, pitch = 0, roll = 0; bool attached = false; };
  std::optional<TowView> towView(uint16_t station) const;
  // A223: lifts of the tower's proxy (station, cm) by the ground correction of the own towed SARAC (asm
  // 0x4b7050..0x4b706f) since the last call - the caller adds them to the proxy's state (RemoteSubs::lift)
  struct ProxyLift { uint16_t station = 0; int dy = 0; };
  std::vector<ProxyLift> takeProxyLifts() { std::vector<ProxyLift> v; v.swap(proxyLifts_); return v; }
  // tests: the extending kingpin touches the foreign SARAC idx (FUN_0054a240 -> DAT_00649d38 of type 0x4E22)
  void debugKingpinHit(size_t idx) { kingpinTowHit(idx); }
  void debugSetCooldown(int ms) { towCooldownMs_ = ms; }
  // tests: the collision branch against a foreign SARAC (index into remoteSubs) as if the test point touched it
  void debugRam(size_t idx, int point) { ramContacts_.push_back(ramContact(int(idx), point)); processRams(); }
  // the copies of a station missing from r fly on (the original keeps a proxy and its copies until 0x01; FUN_004a28a0
  // removes none) until their 0x0F, ownerLeft or kCopyLostMs; its kingpin copy goes (A215)
  void syncRemoteWeapons(const std::vector<RemoteWeapons>& r);
  // original 0x01 (FUN_004a33c0: logout, exit code 3 into a city): every copy of the station gets +0x146 = 0 - the next
  // tick of a torpedo copy explodes it where it is (FUN_00529840), the others end silently (A215)
  void ownerLeft(uint16_t station);
  // off the sea / offline: every copy removed without an explosion
  void clearRemoteWeapons();
  // original 0x0F received (FUN_004a3290): the copy explodes at pos
  void remoteWeaponEnded(uint16_t station, uint8_t type, uint8_t id, const Vec3& pos);
  // own weapons that ended since the last call (original 0x0F from the projectile destructor FUN_00523190)
  std::vector<WeaponGone> takeWeaponsGone() { std::vector<WeaponGone> g; g.swap(weaponsGone_); return g; }

 private:
  struct Model;
 public:
  struct WeaponCopy {
    uint16_t station = 0;
    uint8_t type = 0, id = 0;
    Vec3 pos, dir;
    int speed = 0, maxSpeed = 0;
    bool hidden = false;  // +0x224: hit something locally, shown again with the next report
    double seenMs = 0;    // world clock of the last stepInfo entry (emergency end, kCopyLostMs)
    const Model* model = nullptr;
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
  const std::vector<WeaponCopy>& weaponCopies() const { return weaponCopies_; }
  int copyBubbles() const { return copyBubbles_; }        // tests: bubble clouds of torpedo copies so far
  int copyExplosions() const { return copyExplosions_; }  // tests: explosions of torpedo copies so far
  int harpoonEnds() const { return harpoonEnds_; }  // tests: own unguided harpoons ended (FUN_005231f0)
  // A215, own: a copy ends with 0x0F (WeaponEnded) or when its owner stops reporting, as in the original;
  // one missing from its owner's reports for this long is dropped anyway (a lost end; any flight ends earlier)
  static constexpr double kCopyLostMs = 20000;
  static constexpr int kPackageCopyMaxSpeed = 2000;  // +0x158 of the package copy (FUN_0052a0e0, exe constant)
  // stepInfo type number of a launcher (vtable +0x60 = +0x20C from its launch function): light 1 (FUN_00555790),
  // shock 0x13 (FUN_00555ee0), heavy 2 (FUN_00556670), harpoon 3 (FUN_00556c00)
  static uint8_t launcherNetType(int ammoType);
  // 0xAE: a guided torpedo of the own SARAC locked on a foreign SARAC (target code kSaracTarget + station)
  // goes to the server (LauncherShot), which passes it on; launcherShotFrom marks the copy of the shooter's torpedo
  struct LauncherShotOut { uint16_t target = 0; uint8_t type = 1, id = 0; bool stealth = false; Vec3 pos, dir; };
  std::vector<LauncherShotOut> takeLauncherShots() { std::vector<LauncherShotOut> v; v.swap(launcherOut_); return v; }
  void launcherShotFrom(uint16_t station, uint8_t type, uint8_t id, bool atMe, bool stealth);
  // A267, original 0x18 +1 / 0x19: an object another player lost lies at pos (kind 0: falls from there
  // to the ground like FUN_00521ab0) or is gone (kind 1: the copy, else the own dropped object of that item nearest in
  // x / z within kDepositMatch)
  // beaconPoints / beaconHome: a BEACON's data (Deposit: points; home | expulsion bits << 8), -1 = none
  void applyDeposit(int kind, uint32_t id, int itemId, const Vec3& pos, int beaconPoints = -1, int beaconHome = 0);
  static constexpr float kDepositMatch = 3000.0f;  // **assumption** A267: own drop vs. the server's (reported) place
  int depositCopies() const {  // tests
    int n = 0;
    for (const Carcass& c : carcasses_) n += c.deposit != 0 && !collected_.count(c.key);
    return n;
  }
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
  const std::vector<KingpinCopy>& kingpinCopies() const { return kingpinCopies_; }
  // Mines in multiplayer (A216): the server owns them. Launches and Alt+Space go to the server; the world
  // shows the mines the server reports (own and foreign) and applies their damage as hits from the layer.
  void setNetMines(bool on) { netMines_ = on; }
  void clearServerMines() { serverMines_.clear(); }  // connection closed (the server resends nothing it sent before)
  bool netMines() const { return netMines_; }
  struct MineLaunch { int kind = 0; Vec3 pos; float yaw = 0; int hspeed = 0, damage = 0; bool manual = false, smart = false,
                      stealth = false; };
  std::vector<MineLaunch> takeMinesLaid() { std::vector<MineLaunch> m; m.swap(minesLaid_); return m; }
  bool takeMineIgnite() { const bool i = mineIgnite_; mineIgnite_ = false; return i; }
  struct ServerMine { uint32_t id = 0; uint16_t owner = 0; int kind = 0; Vec3 pos; bool manual = false, stealth = false,
                      fixed = false; };
  void applyServerMines(const std::vector<ServerMine>& list);
  void serverMineGone(uint32_t id, const Vec3& pos, bool exploded);
  const std::map<uint32_t, ServerMine>& serverMines() const { return serverMines_; }  // tests: foreign submarines drawn in the last frame
  // Damage the own weapons dealt to foreign submarines (original NetSub_TakeDamage FUN_00526350 -> Net_QueueDamage:
  // only while the target's last report is younger than 4000 ms); the front end sends them, the owner applies them.
  struct RemoteHit { uint16_t station = 0; int kind = 10, origin = 0, zone = 0, amount = 0; };
  std::vector<RemoteHit> takeRemoteHits() { std::vector<RemoteHit> h; h.swap(remoteHits_); return h; }
  // Damage from another player (original Net_RecvDamage -> own damage function): applied like any hit, message
  // "<name> hat Dich getroffen" (text 39); remembered as the shooter if it destroys the SARAC.
  void applyRemoteHit(uint16_t from, const std::string& name, int kind, int zone, int amount);
  // A281: the server's kill notice of the own SARAC while it still sails (the server's damage book found it
  // destroyed): the capsule starts without an own Destroyed report (the server booked it already)
  void serverDestroyed();
  // Own SARAC destroyed since the last call: shooter station (0 = none, e.g. collision) for the exit report.
  bool takeDestroyedReport(uint16_t& shooter);
  // ... with the damage type of the destroying hit (FUN_004bf7b0 EDX: 10 collision, 1 torpedo, 4 lying mine, 0x80 depth
  // charge, 0xB oxygen, 0xC animal, 6 depth, 0x11 torpedo of a non-player) for Net_SendDestroyed
  bool takeDestroyedReport(uint16_t& shooter, int& damageType);
  void showNetMessage(const std::string& m) { message_ = m; nextMessageMs_ = 3000; }
  // Combat games (DAT_0063971c & 0x80, docs/gameplay/24_multiplayer.md): arena rectangle in world cm (FUN_00422460, from the
  // server FUN_004a8110). No animals (FUN_00532f40), no police (FUN_00491880), no life support (Player_Tick uses
  // FUN_00416160: artifacts expire only), no escape capsule key, winch, teleporter or docking; the position is held at the
  // arena border (texts 211 + 321); 15 s after the destruction the SARAC is revived at a random free place of the arena
  // (FUN_00533d40 -> FUN_00532b90 -> FUN_004c0f00).
  void setCombatArena(int x0, int z0, int dx, int dz);
  bool combat() const { return combat_; }
  void placeInArena();  // FUN_004c0f00
  static constexpr float kReviveSeconds = 15.0f;
  // City_AtWar FUN_00422540: city[b] +0x167 + a (cities 1..6, 0 = none -> peace). Set by Game_StartMode FUN_00475350:
  // free for all (1) every byte 1 (the city with itself too); team combat (2) for every pair i > j (0-based) 0 if
  // i == own team - 1, else 1 - peace only with the cities of a lower number than the own team (asm 0x475709..)
  void setCombatWars(int gameMode, int ownCity);
  bool atWar(int a, int b) const;
  // 0x26 (FUN_004a4b80): the server's 6 x 6 war flags (row i = city i +0x168..); once the start information is complete
  // (DAT_006427f4, set by the 0x8C receiver FUN_004a8880) every change of a pair i < j is announced with text 97 "%s hat
  // %s den Krieg erklärt" / 98 "... Waffenstillstand ..." (Chat_AddMessage FUN_0041c740)
  void applyWarFlags(const std::array<std::array<uint8_t, 6>, 6>& w, bool announce);
  Radio::News cityNewsFor(int city) const;  // Radio_FillNews FUN_0041f8a0 sources (game/city_news.h)
  std::string text(int id) const;
  // tests: a torpedo of the player at `from` towards `dir`
  // netType: the type number +0x20C (3 = the unguided harpoon, FUN_005231f0)
  void debugFireTorpedo(const Vec3& from, const Vec3& dir, int damage, uint8_t netType = 1);
  int debugRemoteHitBy(const Vec3& p) const { return remoteHitBy(p, 0); }  // tests: proxy containing p, -1
  // a torpedo tower of refinery `refinery` (place index) fires at the own SARAC (0x5F -> FUN_004a7340 ->
  // TorpedoPlatform_Aim FUN_00515cb0 -> FUN_00515a70; A261: decided by the server, no turning of the tower):
  // torpedo.ob from the platform + (0xF5 + 1000) / 1024 towards the SARAC, 158 cm up; damage 30 (+15 with level 5),
  // range 25000 / speed 6000 (40000 / 9000 with level 2), guided at the SARAC with level 4 (bit 4), starting at half
  // speed. false = no such tower place here.
  bool towerFire(int refinery, int place, int upgrades);
  // the launch of a tower torpedo at target (shared with the server); damage 30 / 45
  bool towerLaunch(int refinery, int place, int upgrades, const Vec3& target, torpedo_sim::Flight& t, int& damage) const;
  // one tick's probe of a torpedo (box points, static object per point, ground) for the server's flight
  int torpedoProbe(const torpedo_sim::Flight& t, Vec3 pts[10], bool objectAt[10], bool& ground);
  // environment damage the client dealt itself, for the server's damage book (EnvHit): source 1 = tower
  // (ref = refinery)
  struct EnvHit { int source = 0, ref = 0, kind = 0, zone = 0, amount = 0; };
  std::vector<EnvHit> takeEnvHits() { return std::exchange(envHits_, {}); }
  // Net_SendDestroyed FUN_004ab7e0 case 0x11: destroyed by a tower torpedo of another player's refinery -> 0x8D
  bool takeTowerKill(int& refinery);
  void towerKilledPlayer() { ++ownKills_; }  // 0x8D at the owner (FUN_004a8890: Player +0x3D2 + 1)
  // login answer of a known player (Net_ApplyPlayerRecord FUN_004a2380): kills +0x3D2, downed +0x3D0, crashes +0x3D4
  // from the record (Welcome v40)
  void setOwnCounters(int kills, int downed, int crashes) {
    ownKills_ = kills;
    ownDowned_ = downed;
    ownCrashes_ = crashes;
  }
  int towerTorpedoes() const { int n = 0; for (const Torpedo& t : torpedoes_) n += t.tower >= 0; return n; }
  // the refinery's name from the server (0x7C / RefineryState.refName; empty = REFINERY.TX$)
  void setRefineryName(int ri, const std::string& name);
  // the own refinery (state 1) whose centre is within 20000 cm (FUN_00404c30 reach; DAT_00643728 of FUN_004d7b30), -1
  int ownRefineryNear() const;
  bool takeTeleportArrival() { const bool t = teleportArrived_; teleportArrived_ = false; return t; }
  void teleportFadeDone() { if (ffOption_) ffCmd(0x20, 2); }
  // Game_ExitWorld FUN_00472530 (city, outpost, capsule, dormant end ...) and Player_Reset FUN_004b61b0: FUN_004c4720
  void forceFeedbackOff() { ffStopAll(); }
  void subAction(SubAction a, bool down, int ageMs = 0) {
    if (down && autopilot_) autopilotOff(1);  // FUN_004c3ec0(1) from the key handlers: "Autopilot abgeschaltet"
    // FUN_004bdf80 / FUN_004be020: start of climbing / sinking plays BLOWTANK / FILLTANK once (+0x2EC / +0x2F0)
    if (down && mixer_ && (a == SubAction::Climb || a == SubAction::Sink) && !sub_.held(a)) {
      if (sndTank_) mixer_->stop(sndTank_);
      sndTankClimb_ = a == SubAction::Climb;
      sndTankVol_ = 0.6f;
      sndTank_ = mixer_->play(sndTankClimb_ ? Sfx::BlowTank : Sfx::FillTank, sndTankVol_);
    }
    sub_.setAction(a, down, ageMs);
  }
  // Autopilot (Player +0x308 nav point set, +0x30C on, +0x310 phase, +0x314/+0x318/+0x31C target; FUN_004c3f90 toggle
  // Alt-A, FUN_004c5830 set + on, FUN_004c3ec0 off: 1 -> text 167, 2 -> 397 "Navigationspunkt erreicht")
  void setNavPoint(float x, float z, int heightM);  // AUTOPILO.DLG "Ok" (FUN_004d97d0)
  // Remote cameras (PHOTO.DLG, FUN_004d60b0): new camera at the SARAC + (0, 500, 0) in its frame with its direction
  // (FUN_004b3c70); the name must be new and not empty (else the dialog is only refreshed). 7 "Betrachte" -> view from
  // the camera (FUN_004b3bd0), 9 "Lösche" (FUN_004b4330). Stored in Player::cameras.
  bool addCamera(const std::string& name);
  void deleteCamera(int index);
  void viewCamera(int index);
  // Camera view controls (mode 0xC, FUN_00531580 key queue, scancodes 0x4B/0x4D/0x48/0x50/0x4C): the view copy
  // (DAT_006429e0) turns its forward row towards the side/up row by elapsed_ms/1024 (FUN_004b4410/44b0/4550/45f0,
  // ~56 deg/s); 5 restores the stored camera (DAT_00642960). The stored camera itself does not change.
  enum PhotoKey { PhotoLeft, PhotoRight, PhotoUp, PhotoDown };
  // one key event (also the system key repeat, FUN_0045afc0): turn by t = clock - last event (0 for the first)
  void photoKey(PhotoKey k);
  void photoKeyOther() { photoLastMs_ = 0; }  // other keys: DAT_00642a68 = 0
  void resetPhotoView();                       // key 5: FUN_004b3e60(stored camera)
  const int* photoFwd() const { return photoF_; }
  const int* photoUp() const { return photoU_; }
  // Teleporter: FUN_004c00e0 (player update, only in the sea, not docked/destroyed): pad = a "Teleport" point of a
  // city teleport object closer than 1000 cm (FUN_004211a0); entering a pad (+0x2A0 edge) opens TELEPORT.DLG
  // (mode 0x22) unless towing (texts 113/114). Returns the city index once when entering, else -1.
  int teleportPadEntered();
  // FUN_004db770 "Ok" -> FUN_004c2e70: jump to (x, ground + height, z); cost = distance (m) / 10 (FUN_004d9370)
  void teleportTo(float x, float z, int heightM);
  static int teleportCost(float distCm) { return int(distCm / 100.0f) / 10; }
  const std::vector<Vec3>& teleportPads() const { return teleportPads_; }
  float seaLevel() const { return terrain_ ? float(terrain_->seaLevel()) : 0.0f; }  // terrain +0x5C
  void toggleAutopilot();
  void autopilotOff(int reason);
  bool autopilotOn() const { return autopilot_; }
  // Lights (Player +0x210 mode 1 full / 2 half / 3 off; key L FUN_00460150 -> FUN_004beb10(0) cycles 1..3; start 1
  // FUN_004b61b0). Light bits +0x150 (FUN_004beb80): main lamps (devices 0x18/0x19, modes 1..2), side lamps
  // (0x16/0x17, mode 1), marker (modes 1..3), only with energy (+0x380). View darkness (FUN_0043b4c0, cockpit):
  // 0xE0 - main*128/100 - (side1+side2)*32/100 - marker*32/100 (0 full, 64 half, 192 marker only, 224 no energy).
  void cycleLights();
  // Schleichfahrt (key Q FUN_00460160 = FUN_004be4e0(1) + FUN_004c3ec0(1)): not destroyed / docking / in the capsule;
  // a running dormant mode ends (DAT_00643be4 = 0) as "silent"; off -> on: beam off, controls stopped (FUN_004be620(0)),
  // lights 4 (none), docking device off, text 126 (3000 ms); on -> text 127 (5000 ms) and after 5000 ms (+0x278, 20 per
  // tick in FUN_004b66a0) off with the WARNING sound and lights 1
  void silentKey();
  // E (FUN_00460110 -> FUN_004be330): with energy and outside the capsule; dormant -> ends as silent; silent -> its end
  // as above, then engines on (+0x274 = 1); else engines on / off (FUN_004be430 / FUN_004be470)
  void engineKey();
  bool silentRunning() const { return silentRunning_; }
  int silentEndMs() const { return silentEndMs_; }
  // FUN_00457990 views 2/4 (cockpit, forward) with main lamps > 0 and "Lichteffekte": darkness 0x70 - 64 main/100 -
  // 32 ((side1 + side2) / 2)/100 - 16 marker/100 and the screen mask TRN\LMASK0 (FUN_0044f910 / FUN_0044f7c0)
  bool headlightMask() const;
  int headlightMaskImage() const;  // 0 = TRN\\LMASK0 (2/4), 1 = TRN\\LMASK1 (5/7), -1 = none
  void setCameraBasis(const int f[3], const int u[3]);
  std::unique_ptr<Image> lmask_[2];
  std::vector<uint8_t> maskTable_;
  int maskW_ = 0, maskH_ = 0, maskImg_ = -1, maskOff_ = 0;
  size_t pointLights_ = 0;
  size_t displayLights_ = 0;  // lights of the last camera display (A185)
  std::array<int, 4> policeGateInst_{-1, -1, -1, -1};  // instance whose gate 0 opens for a new police boat
  std::vector<uint16_t> borderKeep_;  // frame-buffer content around a smaller 3D window (kept, see draw)
  // DAT_006202d0: the point-light list survives the frames - FUN_0044fdf0 replaces the entry of the object or appends
  // (full at 5 -> ignored), FUN_0044feb0 removes it (off screen, destructor); the keys of the entries in list order
  std::vector<uint32_t> lightSlots_;
  // the values of each entry (FUN_0044fdf0 stores them in the list): an object that is not prepared in a frame (its
  // cells outside the view square or the rectangle of FUN_00548290) keeps its entry with the old values
  std::map<uint32_t, Rasterizer::PointLight> lightData_;
  void pointLightPass(float clipW, float clipH, bool mainView);  // FUN_0052b5c0 / FUN_00523570 -> FUN_0044fdf0
  uint32_t nextLightId_ = 0;
  // Floating particles ("Visuelle Effekte", FUN_00532e50 -> FUN_005364f0(20000, 0x1000)): 20000 / 9 = 2222 groups of
  // a centre and 8 screen offsets in a cube of +-0x1000 cm around the camera; drawn after the scene (FUN_005365c0)
  struct Particle { int p[3] = {0, 0, 0}; int ox[8] = {}, oy[8] = {}; };
  std::vector<Particle> particles_;
  bool particlesReset_ = true;   // DAT_00643c84: new positions around the camera (view change, FUN_00458b40)
  uint32_t particleRng_ = 1;     // MSVC rand (FUN_0057a9a9) for FUN_0047b1f0
  void drawParticles(uint16_t* fb);
  int scrW_ = 640, scrH_ = 480;  // A314: the size of the scene drawScene draws
  bool cabinSides_ = true;        // A318
  // A320: the menu scene - camera cell, height above the ground (cm), view (radians), the SARAC ahead / right / above
  // the camera (cm) and its turn, the darkness (fog bias 0..1)
  struct MenuScene {
    float cell[2];
    float height, yaw, pitch;
    const char* model;
    float ahead, right, above, turn, dark;
  };
  static constexpr MenuScene kMenuScene{{486, 312}, 600, 1.5708f, -0.06f, "object\\deluxe\\red\\deluxe.ob",
                                        3600, 300, 150, 0, 0.35f};
  void drawCabinSides(uint16_t* fb, int W, int H) const;
  int maskX0_ = 0;               // A314: left edge of the headlight mask on the screen
  size_t bubbleCount() const { return bubbles_.size(); }
  int bubbleKind(size_t i) const { return i < bubbles_.size() ? bubbles_[i].kind : -1; }
  // tests (A166): per successor (predecessor +0x24, successor start +0x24, distance at the creation)
  struct BubbleStart { float pred, start, actual; };
  const std::vector<BubbleStart>& bubbleStarts() const { return bubbleStarts_; }
  Vec3 bubblePos(size_t i) const { return i < bubbles_.size() ? bubbles_[i].in.pos : Vec3{}; }
  float bubbleMinY(size_t i) const { return i < bubbles_.size() && bubbles_[i].in.model ? float(bubbles_[i].in.model->ob.minY) : 0.0f; }
  size_t particleCount() const { return particles_.size(); }
  int particlesDrawn() const { return particlesDrawn_; }
  int particlesDrawn_ = 0;
  // Escape capsule (FUN_004be760 -> FUN_004bb330 / FUN_004bb400): on destruction an explosion, Player+0x388 = 1 and the
  // message "Fluchtkapsel aktiviert [wegen Sauerstoffmangels] Bereitmachen zur Rückkehr nach <home city>"; the player
  // returns to the home city (+0x3CC = +0x3CE) and must buy a SARAC in the shipyard (FUN_004ca3f0, DAT_005c9b6c = 2).
  // FUN_004bb610: the capsule object (+0x384, object\escape\escape.ob) counts +0x224 += 20 per tick; after 20000 ms
  // FUN_00534950 starts the return home. In the single player it stays at the place of the destruction (state 1 of
  // FUN_004bb400 has no movement; states 2..7 = approach sequence, set only by the network path).
  bool capsuleReady() const { return capsuleTimer_ >= 20.0f; }
  void recoverFromCapsule();                                    // new SARAC bought: alive again
  // demo revival FUN_00532b90 (DAT_0063971c == 4, asm 0x532c55..0x532dbd): +0x190 / +0x388 = 0, +0x3CC = 1 and a random
  // gate of the first world city DAT_00639700 (FUN_00422270 count, FUN_0047b1f0(0, n - 1), FUN_004222b0), placed in
  // front of it (FUN_004c0ad0), lights 1 (FUN_004beb10(1)), view FUN_00458b40 (A225)
  void reviveDemo();
  bool inCapsule() const { return capsuleTimer_ >= 0; }
  // Alt+P "Löse Rettungskapsel" (key table 0x5B5640, FUN_00460280): Player+0x190 = 1 unless already destroyed, docking
  // (+0x290), dormant (+0x3E8), in a combat mode or already in the capsule -> the normal destruction path follows
  bool releaseCapsule();
  // docking device (Player +0x28C, "Aktiviere Andockvorrichtung", key D): needed to dock at refineries
  // (FUN_004c4160); cities and outposts (FUN_004bffc0) do not check it. The model parts (move groups 1..4, angles
  // DockingOn of the ship class) move in 3000 ms in the outside views, else at once (A116 / A155).
  bool toggleDockingDevice(bool key = true);  // key: FUN_004bef40(1, 1) refuses during silent running (FUN_004bdca0)
  // Alt+Space "Zuende Waffe manuell" (key table scancode 0x39 / modifier 0xC, text 450): FUN_005332e0 sets +0x14C = 2
  // on moving weapons with manual detonation (torpedoes, mines in the water), FUN_00549940 blows up terrain mines
  // with +0x130. Returns the number of weapons set off.
  int manualDetonate();
  // BURST_EMITTER (vtable 0x599BA4, start FUN_00558fb0): R = ftol(accuracy * 7500), D = ftol(efficiency * 20), needs
  // 15 power units (DAT_005df104, FUN_004168b0); every moving object except the own SARAC by distance minus both radii:
  // < R/3 3D, < 2R/3 2D, < R D (type 5); FUN_00533850: all objects within R (the own SARAC too) smoke 1000 ms
  // (+0x1F8 -> cloud.bi, FUN_004bac10 / FUN_00521c60). Returns the number of objects hit, -1 if it did not fire.
  int fireEmitter();
  // Targeting (FUN_005327d0 -> FUN_00534690, every frame): candidate = nearest targetable object (vtable +0x50; here the
  // animals) in front (dist * 900 <= dir . d * 1024, about 28 deg) within 15000 cm (22500 when the active weapon has
  // guidance and upgrade 2), objects on the skip list (8 entries, key Del FUN_00460250) excluded; locked (DAT_00643ce8)
  // when the active weapon can guide (vtable +0x1A0 = upgrade 4) and the candidate stayed the same for 1000 ms
  // (DAT_005dbd4c). Indices are animal indices, -1 = none.
  int targetCandidate() const { return targetCand_; }
  // FUN_004c4960 -> Player +0x3F8 (warning bits, every tick in FUN_00533d40): for every other mover (DAT_006439b8)
  // closer than 30000 cm in x/z: vtable +0x98 -> 1 (torpedoes not stealthed with +0x21C or an owner +0x228 other than
  // the player: the police torpedoes; the player's own pass 0 / themselves, FUN_0052cd70 / FUN_00525170), +0x9C -> 2
  // (guided torpedo aimed at the player, +0x224 = player and +0x230 != 2, FUN_00525140), +0xA0 -> 4 (MAAT aiming +0x3C8,
  // FUN_00471100); 8 = oxygen or power storage below 1 %, 0x10 = depth damage (FUN_004bf5d0(20) > 0), 4 = refinery
  // torpedo platform aiming (FUN_00519940 / FUN_005183e0: +0x7C, only set from the network FUN_004a7340).
  // The emergency element (FUN_0043eab0): 2 -> 6, 1+4 -> 5, 1 -> 4, 4 -> 3, 8 -> 2, 0x10 -> 1; lamp (FUN_0043eb40)
  // steady in 3/6, else on for 500 ms after each 1-s mark +0x50 (FUN_0043ea00 -> apparatus 2, FUN_00408d60(on + 1))
  int warningBits() const;
  int warningState() const;  // FUN_0043eab0
  bool warningLampOn() const;
  // FUN_0043e940 (each frame): sound FUN_0043eb00 = ALARM (0) in states 1/2/4/6, TORPWARN (0x17) in 3/5; every 1000 ms
  // (+0x50) or at once when the sound changed (FUN_0043e9d0 -> +0x54): other than 0x17 stops TORPWARN, 0x17 starts it
  // unless playing, 0 plays ALARM (FUN_00459790). Returns the sound started this frame (-1 none) for the tests.
  int updateWarning();
  int warningSoundsStarted(int snd) const { return snd == 0x17 ? torpWarnStarts_ : alarmStarts_; }  // tests
  // FUN_0043f510: fills the elements of CABIN\ONSCREEN.GX$ (index = line order) with the current values;
  // timeMs = wall clock for the "Zeit" field (local time in the original, _SYSTEMTIME)
  void fillOnScreen(std::vector<HudElement>& hud, int hour, int minute, int second) const;
  float debugAnimalRadius(int i) const { return animalRadius_[size_t(animals_.animals()[size_t(i)].type)]; }
  int debugTorpedoAim() const { return torpedoes_.empty() ? -1 : torpedoes_[0].aim; }  // tests: +0x230
  int debugTorpedoes(Vec3* pos = nullptr, int* target = nullptr) const { if (!torpedoes_.empty()) { if (pos) *pos = torpedoes_[0].pos; if (target) *target = torpedoes_[0].target; } return int(torpedoes_.size()); }
  int lockedTarget() const { return targetLocked_; }
  void skipTarget();
  int smokeMs() const { return smokeMs_; }
  bool dockingDevice() const { return dockDevice_; }
  void setDockingDevice(bool on);  // also sets the device parts at once (load, FUN_004b61b0)
  const MoveState* subMoveState() const { return subMoves_.get(); }  // (tests)
  const MoveState* netMoveState() const { return netMoves_.get(); }
  // (tests) move state and height of a refinery place object
  const MoveState* placeMoveState(int refinery, int place, float* y = nullptr) const {
    if (refinery < 0 || size_t(refinery) >= refineryPlaceInst_.size() || place < 0 ||
        size_t(place) >= refineryPlaceInst_[size_t(refinery)].size())
      return nullptr;
    const Instance& in = instances_[size_t(refineryPlaceInst_[size_t(refinery)][size_t(place)])];
    if (y) *y = in.pos.y;
    return in.moves.get();
  }
  // Dormant mode (GO_DORM.DLG "Ok" -> player update FUN_004b66a0, DAT_00643be4 = 2): stop, 10 s countdown with
  // text 232 "Schalte auf Ruhemodus" + seconds left, then the session ends (state 3). Too deep (sea - ground + 30000 >
  // 390000) -> the SARAC would be destroyed.
  void startDormant();
  bool dormantDone() const { return dormantMs_ >= 10000; }
  bool dormantRunning() const { return dormantMs_ >= 0; }
  void toggleJammer();                        // key J (FUN_0045fdc0)
  bool jamming() const { return jamming_; }   // own jammer running (DAT_00603b60)
  bool jammed() const { return jamming_ || jammedByOthers_; }  // DAT_00603b64: own jammer or one of the others
  bool jammedByOthers() const { return jammedByOthers_; }      // DAT_00603b6c
  bool descrambler() const;                                     // DAT_00603b68 (FUN_00416c60)
  void jammerOff() { jamming_ = false; }      // FUN_0041bd30 (front-end menu states)
  bool dormantCounting() const { return dormantMs_ >= 0 && dormantState_ == 2; }  // state 2 (after ground contact)
  void cancelDormant() { dormantMs_ = -1; dormantState_ = 0; }
  float subYaw() const { return sub_.yaw; }
  bool tooDeepForDormant() const;
  // Depth (Player +0x214, FUN_004bc140): sea level (terrain +0x5C) - y + 30000, at least 500 (the SARAC cannot rise
  // above sea + 29500 = water surface). Damage rate FUN_004bf5d0(t): depth < 1000 (surface) t*10, < 5000 t, without
  // artefact protection (+0x410) > 450000 t*10, > 400000 t, > 390000 t/10, else 0. FUN_004bf650 every 20 ms tick:
  // accumulator +0x224 += rate(20); above 6000: 6 damage (zone 0) and a warning sound, accumulator -= 6000.
  int depth() const;
  // +0x218: height above the ground (cm), as used by the beam / "Ernte alles"
  int heightAboveGround() const { return terrain_ ? int(sub_.pos.y - groundHeight(sub_.pos.x, sub_.pos.z)) : 0; }
  int lifePercent() const { return 100 - (ship_ ? ship_->hullPercent() : 0); }  // FUN_004bfa90: 100 - FUN_00415a60
  static int depthDamageRate(int depth, int t, bool artefactProtection = false);
  int depthAccumulator() const { return depthAcc_; }
  // Alien artifacts in the weapon bays (FUN_00415f30 -> FUN_00407840 every 20 ms): active (FUN_004077d0) = installed
  // and energy left; used time (cargo fill of the artifact) += 20 ms, past the lifetime the artifact is removed; the
  // effect (vtable +0x278) only without an active damper (FUN_00418cc0; other ships' dampers FUN_00535110).
  // Single-player effects: deep hull (+0x410, no depth damage), afterburner (+0x40C), repair (cargo +0x24).
  struct ArtifactFlags { bool deepHull = false, afterburner = false, repair = false, sight = false, chaff = false, shield = false,
                         sonar = false, copy = false, blind = false, damper = false; };
  // +0x410 / +0x40C / repair / +0x404 / +0x41C / +0x414 / +0x400 / +0x408 / +0x418 / damper (FUN_00418cc0)
  const ArtifactFlags& artifactFlags() const { return artFlags_; }
  void setSubWorldPose(float x, float y, float z, float yaw);  // resume at sea
  // FUN_004bb100 (session start at sea): damage = FUN_004bf5d0(depth, ms since the last session) on zone 0 (FUN_00410f60);
  // artefacts (types 0x39/0x3A) would absorb the time first - none in OpenSARAC. Returns the damage.
  int applySessionGapDamage(long long elapsedMs);
  int lightMode() const { return lightMode_; }
  int viewDarkness() const;
  bool hasNavPoint() const { return navSet_; }
  float navX() const { return navX_; }
  float navZ() const { return navZ_; }
  int navHeight() const { return navHeightM_; }
  void setView(View v);
  void setMixer(Mixer* m) { mixer_ = m; }
  bool tankSoundPlaying() const { return sndTank_ != 0 && mixer_ && mixer_->playing(sndTank_); }  // tests (A193)
  void stopSounds();
  // City screen background: renders city `c` from its MenuOrg/MenuDir camera; ids = object flags.
  // shipyard preview (FUN_00490fa0 window, FUN_00491340): model at the origin with the start matrix of FUN_004915a0,
  // camera 3500 cm in front (+0x24 = 0xDAC), black background, turned about its up axis each frame (FUN_004b0820);
  // out = w x h pixels of the centre of a 640 x 480 rendering
  void renderModelPreview(const std::string& file, double ms, int w, int h, std::vector<uint16_t>& out);
  // FUN_00545d20: projection focal 480 / centre (320, 200) at 640x480 (FUN_0049ac50, FUN_00483470 with ECX 200);
  // A319: at other sizes W x H like the scene (focal H, centre (W/2, 200 H/480)), so wider screens see more city
  void renderCityView(int c, std::vector<uint16_t>& fb, std::vector<uint8_t>& ids, int W = 640, int H = 480);
  // **own addition** A320: the login screens' background (DLG\podlo: a still of a SARAC over the sea floor) as a live
  // scene at W x H for other screen sizes - the deluxe SARAC hovering in front of a slope; ms moves it
  void drawMenuScene(uint16_t* fb, int W, int H, double ms);
  struct DockState {
    int city = -1;        // city of the nearest docking gate
    float distance = 0;   // world units to it
    float bearing = 0;    // radians, gate direction relative to the heading (+ = right)
    float facing = 0;     // dot(-gate normal, heading); docking needs > 0.5
    bool inReach = false;
    int inst = -1, gate = -1;  // instance / gate index
  };
  bool canDock() const;   // FUN_00420e20 reach + facing (dot(-gate normal, heading) > 0.5)
  DockState dockState() const;              // nearest docking gate
  // own HUD line for the nearest gate (empty when far away), texts from config/lang (core/own_texts.h, A301)
  std::string dockHint(const OwnTexts& t) const;
  int dockableCity() const;        // the docking sequence has finished at this city (else -1)
  bool docking() const { return dock_.inst >= 0; }
  // FUN_00420e20 -> FUN_00420630(.., player): docking starts (gate opens, the SARAC glides to the gate)
  // area of SEL_CITY `sel` (DAT_006396fc[sel] +0 / +4 / +8 / +0xC) in world coordinates; false = unknown
  bool cityArea(int sel, int& x, int& z, int& w, int& d) const { return cityRectBySel(sel, x, z, w, d); }
  bool startDockingIfPossible();                 // city index if the sub is docking (original rule), else -1
  void towingPoints(int cityIndex);  // FUN_004bffc0 points for towing a SARAC home (0x1B / 0x1C)
  int lastTowPoints() const { return lastTowPoints_; }  // tests: the last towing event (0 = none)
  void undock(int city);                    // place the sub outside the city's dock, engines off
  int cityCount() const { return int(cities_.size()); }
  // SEL_CITY id 1..6 -> city +0x120 (DAT_006396fc[sel]; world order Gabriel, Janus, Demeter, Passage, Pirate, Pirate2)
  std::string cityNameBySel(int sel) const {
    static const int kWorld[] = {-1, 3, 0, 1, 2, 4, 5};
    return sel >= 1 && sel <= 6 && kWorld[sel] < int(cities_.size()) ? cities_[size_t(kWorld[sel])].name : std::string();
  }
  // Tractor beam (manual: T toggles, Space pulls the marked object, H harvests everything in range).
  void setCargo(std::vector<int>* cargo) { cargo_ = cargo; }
  void setPlayer(Player* p);
  void syncMines();      // mines_ -> Player::mines (A138)
  void syncTransports();  // transports_ -> Player::transports (A97)
  void syncCarcasses();  // carcasses_ (not collected) -> Player::carcasses  // weapons (game/weapons.h), refinery states
  // weapon keys (key table 0x5B50C8): 1..4 slot (same slot = reload), 0 next slot, Space fire (beam on: catch)
  std::string weaponKey(int slot);         // slot 1..4, 0 = next
  std::string fireKey();
  // left mouse button in the sea view (DAT_0063e290 event type 1, drained by FUN_00536850 while the beam is on)
  // left click at sea (event type 1): the beam (FUN_00536850) or, in the winch mode, the kingpin (FUN_005385e0)
  void beamClick() { if (beam_) beamClick_ = true; else if (winch_) ++winchClicks_; }
  bool beamLocked() const { return lock_.on; }
  bool beamTarget() const { return lock_.target || (harvestAll_.phase == 2 && harvestAll_.hasCur); }  // +0x54 / cd8
  struct WeaponLine { int slot; std::string icon, name; int ammo; bool active, blinkOff; };
  std::vector<WeaponLine> weaponLines() const;  // status text part FUN_004434f0
  int torpedoCount() const { return int(torpedoes_.size()); }
  int mineCount() const { return int(mines_.size()); }
  int animalCount() const { return int(animals_.animals().size()); }
  const RefineryData& refineries() const { return refineries_; }
  RefineryData& refineries() { return refineries_; }
  // refinery docking (FUN_004c4160 -> FUN_00514200): probe = sub + heading * DockingReach; Manhattan < 5001 cm
  // to the refinery and < 300 cm to one of its 4 gates; only refineries with an owner (+0x54 != 0)
  int dockableRefinery() const;
  // outposts: docking at a building docking point (FUN_0051b830); -1 = none. Without owner the outpost is
  // "außer Funktion" (texts 224/213, message once while near)
  int dockableOutpost() const;  // the docking sequence has finished at this outpost (else -1)
  void undockOutpost(int index);
  Vec3 outpostDockPoint(int index, int k) const;
  unsigned attackedCities() const { return attackedCities_; }
  // the gun flags sent with the own state (byte +0x13 bits 4..7, FUN_004a2580): bit c - 1 = city c
  uint8_t gunCities() const { return uint8_t((attackedCities_ >> 1) & 0xF); }
  // tests: direct hit on platform k of outpost oi (its object, FUN_00533500) / blast of a lying mine at `at`
  void debugHitOutpostPlatform(int oi, int k, int damage) {
    hitOutposts({}, damage, outpostPlatformInst_[size_t(oi)][size_t(k)], false);
  }
  void debugMineBlast(const Vec3& at, int damage) { hitOutposts(at, damage, -1, true); hitRefineryTowers(at, damage, -1, true); }
  size_t laserCount() const { return lasers_.size(); }
  size_t displayLightCount() const { return displayLights_; }
  size_t pointLightCount() const { return pointLights_; }  // lights of the last draw (sprites + lasers, at most 5)
  void debugAddLaser(const Vec3& p, const Vec3& dir) {  // tests: a laser bolt without the gun
    if (!laserModel_) laserModel_ = model("object\\weapon\\laser\\laser.ob");
    lasers_.push_back({p, dir, 0});
  }
  std::vector<Vec3> debugLightHolders() const {  // tests: positions of the holders of the point-light entries, in order
    std::vector<Vec3> v;
    for (uint32_t id : lightSlots_) {
      for (const Effect& e : effects_) if (e.lightId == id) v.push_back(e.pos);
      for (const Laser& l : lasers_) if (l.lightId == id) v.push_back(l.pos);
    }
    return v;
  }
  bool debugLaserLit(size_t i) const {  // tests: the laser holds an entry of the point-light list
    return i < lasers_.size() && lasers_[i].lightId &&
           std::find(lightSlots_.begin(), lightSlots_.end(), lasers_[i].lightId) != lightSlots_.end();
  }
  std::vector<Outpost>& outpostsMutable() { return outposts_; }  // world position of docking point k (local, rotated with the building)
  int outpostOwner(int index) const { return sarac::outpostOwner(outposts_[size_t(index)]); }
  void undockRefinery(int index);
  void refreshRefinery(int index);   // box models after a change (slot.ob / slot&box.ob)
  // nearest box place (torpedo: torpedo platform) within the beam range
  int selectedPlatform(int* refinery, bool torpedo = false) const;
  float refineryGateY(int i) const { return refineryGates_[size_t(i)][0].y; }
  const std::vector<Outpost>& outposts() const { return outposts_; }
  const ShipClass& shipClassData() const { return sub_.shipClass(); }
  int carcassCount() const { return int(carcasses_.size()); }
  bool carcassFalling(int i) const { return i >= 0 && i < int(carcasses_.size()) && carcasses_[size_t(i)].falling; }
  int debugCarcassDamage(int i) const { return i >= 0 && i < int(carcasses_.size()) ? carcasses_[size_t(i)].damage : -1; }
  int carcassItem(int i) const { return i >= 0 && i < int(carcasses_.size()) && carcasses_[size_t(i)].item ? carcasses_[size_t(i)].item->id : -1; }
  bool carcassPos(int i, Vec3& p) const { if (i < 0 || i >= int(carcasses_.size())) return false; p = carcasses_[size_t(i)].pos; return true; }
  // test helper: places animal i at its current path position as seen from the sub; returns its position
  bool animalPos(int i, Vec3& p) const;
  // target codes (DAT_00643cdc/ce8, torpedo +0x224): animal index, or kTransportTarget + Transport::id (TRANSPORT_SHIP
  // vtable +0x50 = 1, FUN_00534690 takes every mover of DAT_006439b8 with +0x50)
  static constexpr int kTransportTarget = 1 << 24;
  // a foreign SARAC (proxy 0x4E22, locked as DAT_00643ce8 by FUN_00534690) = kSaracTarget + station
  static constexpr int kSaracTarget = 1 << 23;
  bool targetPos(int target, Vec3& p) const;  // false when gone (dead animal, destroyed/arrived transport)
  void debugTargeting() { updateTargeting(); }  // tests: FUN_00534690 once
  int transportTargetCode(int i) const { return kTransportTarget + transports_[size_t(i)].id; }  // tests
  Vec3 subPos() const { return sub_.pos; }
  int animalState(int i) const { return i >= 0 && i < animalCount() ? animals_.animals()[size_t(i)].state : -1; }
  int animalsNearCount(float radius) const { return int(animalsNear(radius).size()); }
  const Animals& animalData() const { return animals_; }
  int netPhase() const { return net_ ? net_->phase : -2; }  // -2 = no net
  bool mineFixed(int i) const { return i >= 0 && i < int(mines_.size()) && mines_[size_t(i)].fixed; }
  void setShip(ShipSystems* ship) { ship_ = ship; }
  // Ship class (TRN\PLAYER.GX$ index): model, collision box, movement parameters, damage silhouette.
  void setShipClass(int index);
  int shipClassIndex() const { return shipClass_; }   // device damage/efficiencies (owned by the player)
  bool destroyed() const { return (ship_ && ship_->destroyed()) || suffocated_ || selfDestruct_ || cheatDestroyed_; }
  const LifeSupport& lifeSupport() const { return life_; }
  LifeSupport::Input lifeInput() const;
  void toggleBeam();                     // FUN_00460440 -> FUN_00534ba0
  bool beamOn() const { return beam_; }
  // false: the fire key catch (FUN_00460180 -> FUN_00537e60(1, 1, 1)); true: the key "Ernte alles" (FUN_00460460 ->
  // FUN_00535610). Messages go to the message window (popMessage); the return value stays empty.
  std::string harvest(bool all);
  std::string beamInfo(const OwnTexts& t) const;  // own tractor beam line (A03, A301)
  bool nearestSpawn(Vec3& pos) const;    // tests / debugging
  void teleportSub(Vec3 p);
  void setSubYaw(float radians);
  bool insideObject(const Vec3& p, int moverRadius = 0, int excludeBoat = -1, int* hitInst = nullptr) const;
  void refineryPillars(std::vector<RefineryPillars>& out) const;  // FUN_00512ed0 segments (A192)
  bool insideAnimal(const Vec3& p) const;
  // FUN_0054a240: animal objects (type 4, created < 25000 cm, FUN_004810a0) are collision objects too; the hit one
  mutable int hitAnimal_ = -1;
  void animalCollision();  // FUN_004b66a0 0x4b768e..: attacking animal hit -> DamagePts, end of attack
  // vtable +0x1C of one object (FUN_004b0fd0: model box FUN_004b1550 in object coordinates)
  bool insideInstance(int instance, const Vec3& p) const;
  // FUN_005329a0: TAB (+1) / Shift+TAB (-1) cycle 1..5, value > 0 selects directly
  void cycleCockpitMode(int dir);
  void setCockpitMode(int m) { if (m >= 1 && m <= 6) cockpitMode_ = m; }
  // Team combat scores (Socrates mode 6, FUN_00442b00): row 0 = own player ("Du", Player +0x3D2/+0x3D0/+0x3D4), rows
  // 1..4 = teams (city +0x174 kills, +0x170 downed, +0x178 crashes from 0x7E); own row and own team in red
  struct ScoreRow { std::string name; int kills = 0, downed = 0, crashes = 0; bool own = false; };
  std::vector<ScoreRow> scoreRows() const;
  void setTeamScores(const std::array<std::array<int, 3>, 4>& t) { teamScores_ = t; }  // per team kills, downed, crashes
  // own and team counters at the own destruction (FUN_004ab7e0); shooterTeam = the shooter's city (PlayerInfo)
  void noteKillNotice(int cause, bool hasShooter, bool shooterIsMe, bool victimIsMe, int shooterTeam = 0);
  bool teamCombat() const { return combat_ && !combatFfa_; }
  // Radio (Funk, docs/gameplay/24_multiplayer.md): channels / memories / messages of the Socrates mode 3
  const Radio& radio() const { return radio_; }
  void setRadioCityNames(const std::array<std::string, 5>& n) { radioCities_ = n; initRadio(); }
  void setNetChat(bool online) { netChat_ = online; }  // online: own messages go to the server only (FUN_0041c740)
  // DAT_005dbd44 != 0 (A54): the radio is used from a city (agents' room CHAT_CIT / CHAT_PIR); the jammer
  // (DAT_00603b64) has no effect there (FUN_0041cc80 / FUN_0041c740 / FUN_004e7180 test it only with DAT_005dbd44 == 0)
  void setRadioInCity(bool inCity) { radioInCity_ = inCity; }
  bool radioInCity() const { return radioInCity_; }
  bool radioEnter();   // Enter FUN_0045fd10 -> FUN_0041cc80 (only in mode 3): starts the input or shows text 279
  bool radioCycle();   // Shift+R FUN_0045fda0 -> FUN_0041cc10 (only in mode 3)
  // R FUN_0045fd70: mode 3 and no combat game (DAT_0063971c & 0x80) -> FUN_0041ce30 (memory 0: text 276 for 3 s)
  bool radioMainChannel();
  bool radioTyping() const { return radio_.typing(); }
  Radio& radioMut() { return radio_; }
  // FUN_0041cef0 0x0D / radio screen field 50 (FUN_004e8ad0 0x25): leading blanks dropped, Satellit needs 5 energy,
  // Chat_AddMessage with sender 0 (online to the server, offline into the log as "Du")
  void radioSay(const std::string& text);
  void tradeSay(const std::string& text);         // trade dialog line 400 (trade room)
  std::vector<std::string> tradeLines() const;    // trade dialog box 401 (FUN_004ef190)
  void radioText(const std::string& cp1252);  // FUN_0041cef0: characters
  void radioKey(int c);                       // FUN_0041cef0: 8 backspace, 0x0D send, 0x1B cancel
  std::vector<std::pair<int, std::string>> takeRadioOut() { return std::move(radioOut_); }  // online: to the server
  // a message of another station (online 0x08 relayed): kept if a memory holds the channel
  // station: the sender (person of the player list, FUN_0041c620), -1 none
  bool radioReceive(int channel, const std::string& sender, const std::string& text, int station = -1);
  bool radioTooFar(int station) const;  // FUN_0041c740: channel 1, proxy of the station farther than 100000
  const Image* debugModeButton(int i) const { return i >= 0 && i < 5 ? modeButtons_[i].get() : nullptr; }  // tests
  int cockpitMode() const { return cockpitMode_; }
  // Socrates "Ernte" (mode 5, FUN_004426e0 / FUN_00441e70): price list of the home ("section") city.
  // One row per list entry (FUN_00441d00): per group a blank row and a header row (both 0x8000), then the goods.
  struct PriceRow { std::string name; int sell = 0, buy = 0; bool header = false, blank = false; };
  // FUN_00441e70: home = economy on and a home city (+0x3C1): headers, unit and prices; otherwise title = text 398 and
  // the names only. warning = chromatograph (slot 0x1C) >= 100 % damaged: box with texts 160/162/213 over the list
  struct PriceList {
    std::string title, colSell, colBuy, unit;
    bool home = true;
    std::vector<PriceRow> rows;
    std::vector<std::string> warning;
  };
  PriceList harvestPrices() const;
  // Socrates "Info" (mode 4, FUN_004407c0): lines for the object captured by the tractor beam (DAT_00643cd8).
  std::vector<std::string> infoLines() const;
  // FUN_004407c0 without any captured object: the player's own data (name +0x3A0, rank, city / points, next rank)
  std::vector<std::string> playerInfoLines() const;
  std::vector<std::string> targetInfoLines() const;
  // own looping sounds of GameSound_Poll FUN_00459830 (engines +0x19C -> 3 ENGIN2C, turning +0x1A8 -> 4 ENGINE22)
  std::vector<int> ownLoopCodes() const { return subVoiceCodes(sub_.engines, sub_.turning); }
  // FUN_0043f510 target bracket colour (RGB565) of target code t: vtable +0x4C of the target object
  uint16_t targetBracketColour(int t) const;
  void setPlayerName(const std::string& n) { playerName_ = n; }
  bool hasAlienDecoder() const;
  int infoAlienLine() const;  // index of the info line drawn in the alien font (artifact name without decoder), -1
  void setHomeCity(const std::string& name, int selId = 0) {
    const bool changed = selId != homeSelId_;
    homeCity_ = name;
    homeSelId_ = selId;
    // the game start sets the radio up with the home (Game_StartMode, A228); later changes keep the messages:
    // joining a city (Player_JoinCity FUN_004bff00) moves the city / news memories (FUN_0041f830), an expulsion
    // (FUN_004bfd10: +0x3C1 = 0) leaves the radio alone
    if (!radioHomed_) {
      radioHomed_ = true;
      initRadio();
    } else if (changed) {
      if (selId != 0) radio_.changeHome(selId);
      else radio_.setOwnCity(0);
    }
  }
  int homeSelId() const { return homeSelId_; }
  // Ernte cursor (list +0x1E0 top, +0x1DC cursor row, +0x1E4 visible rows, +0x1D4 group; circular list):
  // keys [ / ] row up/down (FUN_00460580/FUN_004605c0, repeat every 200 ms while held), Shift+[ / ] group
  // (FUN_00460600/FUN_00460620). Only active in mode 5.
  void harvestStep(int dir);
  void harvestGroupStep(int dir);
  void setHarvestHeld(int dir, bool down);  // dir -1 up / +1 down
  // ` "Feuere Sprengwellen-Emitter ab" (FUN_00460220): the burst emitter (class 0x11) with shots (+0xB0) and the least
  // damage / 10000 (FUN_00416d80) fires without being the active weapon (FUN_004bed00: not destroyed / docking / in
  // the capsule / dormant; FUN_00410140: installed, combat mode only online -> vtable +0xAC(3), the 2000 ms cool-down)
  void emitterKey();
  // Alt + arrows (FUN_004604c0 / FUN_004604f0 / FUN_00460520 / FUN_00460550, held): with the beam on (DAT_00643ccc)
  // the beam point moves by ms / 2 per frame - left / right +0x30 (-2000..2000, FUN_00537df0 / FUN_00537db0), back /
  // forward +0x38 (1500..7500, FUN_00537d70 / FUN_00537d30) -, unlocks (+0x18 = 0) and puts the mouse there
  // (FUN_00536700); else in the winch mode the winch aim (World::winchMove). k: 0 left, 1 right, 2 back, 3 forward
  void setBeamMoveHeld(int k, bool down) { if (k >= 0 && k < 4) beamMoveHeld_[k] = down; }
  std::vector<int> harvestWindow(int rows);  // row indices into harvestPrices().rows for the visible window
  int harvestCursor() const { return harvestCursor_; }
  // Sonar (right display, CABIN\DISPLAY.TX$; FUN_0043ba80 -> FUN_0054d670). Keys: S range (FUN_0043bc50),
  // Alt+S view cycle (FUN_004bef00: +0x27C relief, +0x280 range circles).
  void cycleSonarRange();
  void cycleSonarView();
  int sonarRange() const { return sonarRange_; }
  bool sonarRelief() const { return sonarRelief_; }
  // FUN_004be720: +0x27C only without capsule (+0x388), not destroyed (+0x270), not in dormant mode (DAT_00643be4 < 1)
  // and with energy (+0x380 != 0)
  bool reliefActive() const;
  bool sonarCircles() const { return sonarCircles_; }
  // FUN_004bfab0 (Player tick): noise +0x178 (heard by others) and sensitivity +0x284 (sensor range: vtable
  // +0x58 of MAAT / torpedoes = distance <= clamp(sens, 25, 150) * 500, FUN_00470db0)
  using Sensor = SensorValues;  // game/sensor_rules.h
  Sensor sensorValues() const;
  int sensorRange() const;  // clamp(sensitivity, 25, 150) * 500 cm
  struct SonarText { int x, y; std::string text; uint16_t color; bool centred; };  // screen coordinates
  const std::vector<SonarText>& sonarTexts() const { return sonarTexts_; }
  // FUN_0054d670 writes its texts (font 4) into the sonar picture, so the disturbance of FUN_0043ba80 shifts them
  // too: the platform supplies the text renderer (picture buffer, width, height, x, y, text, colour, centred)
  using SonarTextRenderer = std::function<void(std::vector<uint16_t>&, int, int, int, int, const std::string&, uint16_t, bool)>;
  void setSonarTextRenderer(SonarTextRenderer r) { sonarTextRenderer_ = std::move(r); }
  // second sonar view DAT_00643d00 = FUN_00444670(535, 375, 100, 100) (same picture FUN_0054d670 via FUN_004448c0),
  // key F3 (FUN_004602b0, not in the capsule) toggles +0x3C (start 1); shown in the outside views here
  // (FUN_00531580: exactly when no cockpit is visible, A123; FUN_004447f0 moves it into menu widgets only)
  void toggleMiniSonar() { if (!inCapsule()) miniSonar_ = !miniSonar_; }
  bool miniSonar() const { return miniSonar_; }
  // FUN_004447f0: dialogs at sea move the second view into widget 399 (x + 1, y + 1, (w - 2) & ~3 x h - 2) and draw it
  // whatever F3 says (event 0x10 FUN_00444ec0); FUN_00444730 puts it back
  void drawMiniSonarAt(uint16_t* fb, int x, int y, int w, int h);
  const std::vector<SonarText>& miniSonarTexts() const { return miniTexts_; }
  int sonarNoise() const { return sonarNoise_; }
  bool cockpitClick(int x, int y);  // click on the mode buttons (**assumed**: 5 equal rows, see docs/deviations.md)
  std::string mapSquare(float x, float z) const;  // FUN_0054f3a0 "%c%d%d"
  std::string popMessage();                 // collision/damage messages for the HUD
  int messageMs() const { return messageMs_; }
  // FUN_0043a880 parameter 9: 0 plays WARNING (FUN_00459790(0x12)) at sea for a new window; only the dormant
  // countdown of FUN_004b66a0 passes 1
  bool messageSilent() const { return messageSilent_; }
  void playMessageSound();
  int statusHighlights() const { return int(flash_.size()); }  // devices drawn (200,200,0) in the status display  // FUN_0043a880 duration of the last popped message (3000 default)
  const City& city(int i) const { return cities_[size_t(i)]; }
  View view() const { return view_; }
  // F12 help topic outside the dialogs (FUN_0047a500): beam on -> CLAIMREF (platform chosen, refinery box / tower
  // in the active bay) or TRBEAM; Seraphim view; docking device; dormant state 1; cockpit pages 1..5 (status:
  // HARPOON / FISHING / CLAIMREF by the active weapon, else COCKPIT); the remote camera view overrides TRBEAM /
  // COCKPIT with VCAMERA; winch mode -> TOWING (after DOCKINGP). Empty = no help
  std::string helpTopic() const;
  // Winch / kingpin (docs/gameplay/09_harvesting.md). K (FUN_004604a0 -> FUN_00534cc0): not in the capsule / silent running; on
  // only in the cockpit view (DAT_00634450 == 2) with the winch (device 0x1D) at >= 0.01 (else text 572), retracts
  // the docking device (FUN_004bef40(1, 0)), ends the beam / "Ernte alles" (FUN_005355a0); off only without a
  // kingpin out (DAT_00643990); BEEP (0x13) at the player either way (also after the 572 message)
  void toggleWinch();
  bool winchOn() const { return winch_; }
  bool kingpinOut() const { return kingpin_.on; }
  const int* debugKingpinUp() const { return kingpin_.up; }
  int kingpinDistance() const { return kingpin_.dist; }  // +0x214 (tests)
  int kingpinSpeed() const { return kingpin_.speed; }    // +0x154 (tests)
  void winchAim(int& x, int& y) const { x = winchAim_.ax; y = winchAim_.ay; }  // DAT_00643c08 +0x18 / +0x1C
  // "Über Bord" of the sea cargo screen (FUN_00415580 -> FUN_00521ab0 per object): salvage objects 100 cm below
  void dropOverboard(int itemId, int count, int damage);
  const Submarine& sub() const { return sub_; }
  Submarine& debugSub() { return sub_; }  // tests
  void debugEmptyEnergyReserve() { life_.debugEmptyReserve(); }  // tests: energy accumulator at 1.0
  void update(float dtSeconds);
  // Movers_Tick FUN_00533d40 as the 200-ms timer of the screens opened from the sea (FUN_005339c0, removed again by
  // Flow_BackToSea FUN_00533a50 / Player_Destroyed): the world goes on without the sea frame - no sound poll
  // (FUN_00459830), no camera; the inputs were reset when the sea was left (FUN_0043eb80). At most 50 steps of 20 ms
  // per call (FUN_00499bd0)
  void backgroundTick(float elapsedSeconds);
  void releaseInputs();  // FUN_0043eb80 (DAT_00643ce0..e8 = 0) when the sea frame is left
  void draw(uint16_t* fb);                // 640x480 RGB565: drawScene(fb, 640, 480) + drawOverlays(fb)
  // I9 / A314: the 3D scene alone at W x H (Hor+: the vertical view of 640x480, wider screens see more to the sides;
  // other sizes than 640x480 always use the full 3D window and full resolution), and the cockpit picture, its
  // displays and the small sonar on a 640x480 screen
  void drawScene(uint16_t* fb, int W, int H);
  void drawOverlays(uint16_t* fb);
  void setCabinSides(bool on) { cabinSides_ = on; }  // A318: the cabin goes on beside the 4:3 middle (default on)
  const Camera& camera() const { return cam_; }
  std::string lifeHud() const;       // oxygen / energy minutes

  // coordinate helpers (original convention)
  float cellToWorldX(float cx) const { return (cx - terrain_->width / 2) * terrain_->cellSize; }
  float cellToWorldZ(float cz) const { return (terrain_->depth / 2 - cz) * terrain_->cellSize; }
  // a docking gate of a world instance (the same on every client and the server); false = none
  bool gateCentre(int inst, int gate, Vec3& out) const {
    if (inst < 0 || size_t(inst) >= instances_.size() || gate < 0 || size_t(gate) >= instances_[size_t(inst)].gates.size())
      return false;
    out = instances_[size_t(inst)].gates[size_t(gate)].centre;
    return true;
  }
  float worldToCellX(float x) const { return x / terrain_->cellSize + terrain_->width / 2; }
  float worldToCellZ(float z) const { return terrain_->depth / 2 - z / terrain_->cellSize; }
  float groundHeight(float x, float z) const;
  // FUN_0054a040: the normal of the terrain triangle under (x, z) (shared with the server)
  Vec3 groundNormalAt(float x, float z) const {
    Vec3 n;
    terrain_->normalAt(worldToCellX(x) * terrain_->cellSize, worldToCellZ(z) * terrain_->cellSize, n.x, n.y, n.z);
    return n;
  }

  int towerFlightsActive() const { return int(towerFlights_.size()); }
  int unitFlightsActive() const { return int(unitFlights_.size()); }
  // test helper: flick facets of a model (count), frames / duration of the first, distinct frame images loaded
  int debugFlick(const std::string& file, int* frames, int* ms, int* distinct);
  // crawler path offset after e ms (FUN_00541fc0), for tests
  static void crawlOffset(uint32_t e, int T, int a, int b, int& ox, int& oz, float& dx, float& dz);
  uint16_t statusColour(int maskId) const;
  bool debugInsideObject(const Vec3& p, int moverRadius, int excludeBoat) const { return insideObject(p, moverRadius, excludeBoat); }  // FUN_00443280 region colour of the status silhouette
  uint16_t groundColor(int texture) const { return size_t(texture) < groundFlat_.size() ? groundFlat_[size_t(texture)] : 0; }
  // Transport ship (TRANSPORT_SHIP, Transpor.cpp, FUN_00550470 / phases FUN_005514f0 / FUN_005516d0): leaves the
  // refinery, flies to a docking gate of the city and disappears there with its goods (single player: no credit).
  // Route FUN_00550740 / FUN_00552100 with the phases 1..12 of FUN_005514f0 (A97, see updateTransports).
  bool startTransport(int refinery, const std::string& cityName, std::vector<std::pair<int, int>> goods = {});
  // ships of the server (0x6A / 0x69 -> FUN_00552960 with the server's ident and start time; own = flag
  // 0x40, the receiver's ship: arrival 0x7A and the texts 556 / 558 / 559). false = unknown city / refinery or known
  bool startTransportNet(uint16_t id, int refinery, int citySel, uint32_t ageMs, bool own);
  int transportWayMs(uint16_t id) const;   // FUN_00552530: the sum of the phase times (0x6F answer to 0x6E)
  void transportAttacked(uint16_t id);     // 0x9F FUN_004a8d60: own ship -> text 556 with the map square
  // 0x6C FUN_004a79c0 / 0x78 FUN_004a7f60 -> FUN_00552e40 -> FUN_00552d30: destroyed; with the cargo (0x78) it drops
  // into the sea here. false = not known
  bool transportDestroyedNet(uint16_t id, std::vector<std::pair<int, int>> cargo = {});
  // the reports for the server: 0x6B hit (value = points), 0x99 mine (mine = server mine id), 0x7A arrived
  struct TransportReportOut { int kind = 0; uint16_t id = 0; int value = 0; uint32_t mine = 0; };
  std::vector<TransportReportOut> takeTransportReports() { std::vector<TransportReportOut> v; v.swap(transportOut_); return v; }
  bool transportKnown(uint16_t id) const { for (const auto& t : transports_) if (t.net && t.id == id) return true; return false; }
  int transportIndexOf(uint16_t id) const { for (size_t i = 0; i < transports_.size(); ++i) if (transports_[i].id == id) return int(i); return -1; }
  // FUN_0044f960: cm per fog level at the given depth (+0x214): ((100 - d / 6000) * 900 + d / 6000 * 400) / 100
  static int fogStep(int depth) { const int p = depth / 6000; return std::max(1, ((100 - p) * 900 + p * 400) / 100); }
  // second step DAT_006343a8 (FUN_0044f960 with the pair 2400 / 1100) for the light facets
  static int fogStepLit(int depth) { const int p = depth / 6000; return std::max(1, ((100 - p) * 2400 + p * 1100) / 100); }
  int transportsActive() const { return int(transports_.size()); }
  Vec3 transportPos(int i) const { return transports_[size_t(i)].pos; }       // tests
  int transportDamage(int i) const { return transports_[size_t(i)].damage; }  // tests
  float refineryMainY(int i) const { return instances_[size_t(refineryMainInst_[size_t(i)])].pos.y; }  // tests
  bool refineryRaised(int i) const { return refineryLift_[size_t(i)].raised; }                        // tests
  int refineryTop(int i) const { return refineryLift_[size_t(i)].top; }                               // tests
  int transportPhaseOf(int i) const { return transports_[size_t(i)].phase; }  // tests (FUN_005514f0)
  bool transportGateOpened(int i) const { return transports_[size_t(i)].opened; }  // tests
  void debugTransportTick() { clockMs_ += 20.0; updateTransports(0.02f); }  // tests
  // FUN_00552ac0 in the city (FUN_0041f8a0 while DAT_005dbd44 != 0, FUN_005516d0 with the city clock DAT_00640e74):
  // the ships fly on while the player is in a city - on the return to sea the elapsed time is run at once, so a ship
  // that ended meanwhile takes the end path (own net ship: 0x7A and text 559; single player: removed)
  void advanceTransports(int ms);
  int debugTransportHitBy(const Vec3& p) const { return transportHitBy(p, 0); }  // tests: FUN_004b10c0
  void debugTransportBlast(const Vec3& at, int damage) { areaDamageTransports(at, damage, -1); }  // FUN_00533320
  void debugTransportHit(int i, int points) { damageTransport(size_t(i), points); }  // FUN_00552590
  // tests: a lying (terrain) mine laid now (friend tag from the current home city), then one tick unless tick = false
  void debugLyingMine(const Vec3& p, int damage, bool smart = false, bool tick = true) {
    Mine m;
    m.pos = p;
    m.damage = damage;
    m.fixed = m.settled = true;
    m.smart = smart;
    m.tag = homeSelId_;
    mines_.push_back(m);
    if (tick) updateMines();
  }
  void debugMineTick() { updateMines(); }
  void debugArmedDepthCharge(const Vec3& p, int damage) {  // tests: an armed depth charge at rest, one mine tick
    Mine m;
    m.kind = 2;
    m.pos = p;
    m.damage = damage;
    m.settled = true;
    m.timer = 0;
    mines_.push_back(m);
    updateMines();
  }
  bool debugMineHostile(int tag, int city) const { return mineHostile(tag, city); }
  int debugMineCount() const { return int(mines_.size()); }
  void debugClearMines() { mines_.clear(); }
  int transportRadius() const { return transportModel_ ? transportModel_->ob.radius : 0; }
  // tests: advance only the transport ships (20 ms ticks, game clock included) instead of the whole world
  int debugRunTransports(int maxTicks) {
    int n = 0;
    for (; n < maxTicks && !transports_.empty(); ++n) { clockMs_ += 20.0; updateTransports(0.02f); }
    return n;
  }
  void repairTower(int refinery, int tower);
  void repairUnit(int refinery, int level);  // FUN_00514ca0 (single player: +0x38 = 0)
  void sellRefineryToCity(int refinery, int homeCity);  // FUN_00517ce0
  // Sale question at sea (FUN_00518d50 / FUN_0043a880(4, 10000, .., FUN_00512710)): after a unit is set or lost with
  // effective != built level (FUN_00516e90 / FUN_005148d0 -> +0x164/+0x168) the effective level is compared once per
  // second; rising from below 4 to 4+ while sellable (FUN_00517bb0) asks "346 / 286 / 30 / 31" for 10 s. Keys Y / N /
  // Esc (FUN_0045fe60 / FUN_0045fe90 / FUN_0045fe20 -> FUN_0043ab60) answer it; Y -> the refinery index to sell
  // (FUN_00512710(1): FUN_00517ce0 + message 272 / 374), else -1. A new message in the window drops the question.
  void noteRefineryLevel(int refinery);
  bool sellQuestionOpen() const { return sellQuestion_ >= 0; }
  PrivateChat& privateChat() { return priv_; }
  Trade& trade() { return trade_; }
  // 0xB1 / 0xB2 with the game clock of the radio messages
  void privateMember(int station, const std::string& name, bool joined) {
    priv_.member(station, name, joined, int64_t(clockMs_));
  }
  int answerSellQuestion(bool yes);  // FUN_005162a0 (hub buttons 194..197)
  void debugHitRefineryPlace(int ri, int k, int damage) {  // tests: direct hit on the place object (FUN_00533500)
    hitRefineryTowers({}, damage, refineryPlaceInst_[size_t(ri)][size_t(k)], false);
  }
 private:
  struct Model {
    ObModel ob;
    std::vector<uint16_t> facetColor;     // resolved flat colour per facet
    std::vector<const Image*> facetTex;   // texture per facet (nullptr = flat)
    std::vector<uint8_t> facetShadeless;
    // facet normal +0x24..+0x2C of Ob_ReadFacet (object space, at the load): n((p2 - p1) x (p0 - p1)) of the first
    // three points (FUN_00553370, 1024); fewer than 3 points: (0, 0, 1024)
    std::vector<std::array<int, 3>> facetNormal;
    struct Flick { std::vector<const Image*> frames; int ms = 0; };  // FlickBitmap 0x26 / 0x4B
    std::vector<Flick> facetFlick;  // tag 0x21 (ShadelessFacet / TerrainFacet: +0x18 = 2, colour unlit)
    std::vector<std::vector<std::array<float, 2>>> facetUV;  // texel coords per facet vertex
  };
  struct Instance {
    const Model* model;
    Vec3 pos;
    float m00, m02, m20, m22;             // rotation in the xz plane
    int city = -1;
    int outpost = -1;                     // outpost building (docking gates like a city, FUN_0051b830)
    // object +0x10 = 1: city objects (FUN_00421220 / FUN_00420380) and outpost buildings (FUN_0051b0b0); a mine or a
    // salvage object that touches one is removed (FUN_005223e0 / FUN_005221c0: DAT_00649d38 +0x10 != 0 -> return 0)
    bool building = false;
    bool full = false;                    // full orientation: world = pos + ax * x + ay * y + az * z
    Vec3 ax{1, 0, 0}, ay{0, 1, 0}, az{0, 0, 1};
    // object coordinates of a world offset d (rows +0x98 / +0x8C / +0x80) and back
    Vec3 toLocal(const Vec3& d) const {
      return full ? Vec3{ax.x * d.x + ax.y * d.y + ax.z * d.z, ay.x * d.x + ay.y * d.y + ay.z * d.z,
                         az.x * d.x + az.y * d.y + az.z * d.z}
                  : Vec3{m00 * d.x + m20 * d.z, d.y, m02 * d.x + m22 * d.z};
    }
    Vec3 toWorld(const Vec3& l) const {
      return full ? pos + ax * l.x + ay * l.y + az * l.z
                  : Vec3{pos.x + m00 * l.x + m02 * l.z, pos.y + l.y, pos.z + m20 * l.x + m22 * l.z};
    }
    uint8_t id = 0;                       // object "flag" = department region id (FUN_004c8a30)
    bool hasDock = false;
    bool mainRefinery = false;            // MAIN_REFINERY_DYNAMIC_FACETED_OBJECT: no pre-test in FUN_0054a240
    Vec3 dock;                            // world position of the first docking gate
    std::vector<Vec3> docks;              // all docking gates (world)
    // gate facets (tag 0x1C StoreFacet, model +0xD4, k-th facet = k-th Docking point): centre / normal from the
    // facet (FUN_00420630 / FUN_00420d20) and the door animation (FlickBitmap frames, FUN_005349f0 / FUN_00534aa0)
    struct Gate { int facet = -1; Vec3 centre, normal; int mode = 0; double start = 0; };  // 0 closed 1 opening 2 open 3 closing
    std::vector<Gate> gates;
    // FlickBitmap state per facet (+0x70 time of the first draw, +0x68 frame for duration 0), lazily sized
    mutable std::vector<uint32_t> flickFirst;
    mutable std::vector<int> flickFrame;
    std::shared_ptr<MoveState> moves;     // move groups of this object (A155), nullptr = model positions
    const std::vector<std::array<int, 3>>* points = nullptr;  // own points (debris), else model / moves
    const std::vector<uint8_t>* facetMask = nullptr;          // only these facets (debris)
    // light mask (+0x150 -> DAT_00620370 while drawing, FUN_0051e7d0; 0x1F by default and for the plain objects,
    // MAAT 0x11): bitmap facets with colour & mask are light facets (second fog step, no darkness, FUN_0044fa30)
    int lightMask = 0x1F;
    bool allLight = false;  // DAT_006201d0 (player +0x414 shield artefact, FUN_004b6610): all bitmap facets mode 3
    // object +0x40 / +0x44: plain colour without object textures (FUN_00446d70); set only by FUN_00542a80 for
    // BigObject ground objects without goods type (+0x30 = 0, "Useless"): RGB(60, 70, 65); -1 = none
    int plainColor = -1;
  };
  // light cones (A153): FUN_00521890 attaches an outer "...o.ob" and an inner "...i.ob" cone object (FUN_0051e250,
  // vtable 0x594AF0) to the carrier list +0x208; FUN_0051e420 places them every tick at carrier + R * local with the
  // axes R * local axes (Ob_Load: up (0,1024,0), (1024,0,0) when |dir.y| > 0x3FC, side = up x dir, up = dir x side)
  struct LightCone {
    const Model* model = nullptr;
    bool inner = false;   // +0x124
    int mask = 0;         // +0x128
    Vec3 local, side, up, fwd;  // +0x130.., local axes (fwd +0x13C, side +0x148)
  };
  std::vector<LightCone> makeCones(int mask, const std::string& file, Vec3 pos, Vec3 dir);
  Instance subInstance() const;
  // FUN_0051e340: hidden on the own SARAC unless an outside view (DAT_00634450 3/10/11/12), when mask & carrier
  // +0x150 == 0, on the SARAC (0x4E22) while +0x27C (sonar relief) is set; outer cone only when its direction . the
  // view direction > 0, inner one only when <= 0
  void queueCones(const Instance& carrier, const std::vector<LightCone>& cones, bool own);
  std::vector<Instance> coneDraws_;
  const Model* model(const std::string& file);
  uint16_t textureAverage(const std::string& objDir, const std::string& texName);
  const Image* texture(const std::string& objDir, const std::string& texName);
  std::map<std::string, std::unique_ptr<Image>> objTextures_;
  void drawTerrain();
  void drawInstance(const Instance& in);

  const Vfs& vfs_;
  std::unique_ptr<Terrain> terrain_;
  std::vector<std::unique_ptr<Image>> textures_;
  bool cullBackfaces_ = true;  // FUN_004b0b20 facet winding (A198); off only for debugging
  std::vector<uint16_t> groundFlat_;
  Graphics gfx_;  // per ground texture: flat colour without ground textures (table +0xCCE)
  std::vector<std::unique_ptr<Image>> texturesLow_[3];  // box-filtered 1/2, 1/4, 1/8 (poor man's mipmaps)
  std::vector<City> cities_;
  std::vector<Instance> instances_;
  std::string message_;
  int messageMs_ = 3000, nextMessageMs_ = 3000;
  bool jamming_ = false;                     // DAT_00603b60 != 0
  bool jammedByOthers_ = false, jammedShown_ = false;  // DAT_00603b6c / DAT_00603b64 set by FUN_0041f230
  void updateJammed();
  double jamStart_ = 0;
  std::string homeCity_;
  int homeSelId_ = 0;
  struct RefLevelCheck { bool on = false; long long s = 0; bool ask = false; };  // +0x164 / +0x168 / +0x16C
  std::vector<RefLevelCheck> refCheck_;
  long long refCheckS_ = -1;
  bool messageSilent_ = false, nextMessageSilent_ = false;
  int sellQuestion_ = -1;           // refinery of the open question (DAT_00643724, window kind 4)
  double sellQuestionEndMs_ = 0;
  std::string sellQuestionText_;
  void updateSellQuestion();
  std::string playerName_;
  std::vector<int16_t> cosTable_;  // EXE 0x5C7B04: trunc(1024*cos), 0x401 entries (map city ellipse)
  // Socrates big display (CABIN\BDISPLAY.TX$ "Display x y w h") and status silhouette (docs/gameplay/16_cockpit_hud_sonar.md)
  int dispX_ = 176, dispY_ = 326, dispW_ = 292, dispH_ = 140;
  std::unique_ptr<Image> damageMask_;
  std::map<int, float> flash_;          // mask id -> highlighted (200,200,0) until the next status redraw
  std::vector<int> flashCargo_;         // cargo at the last redraw (a change sets the redraw flag +0x2C)
  double statusRedrawMs_ = 0;           // status display +0x48: time of the last redraw
  void drawStatusDisplay(uint16_t* fb);
  void drawMapDisplay(uint16_t* fb);      // Socrates "Karte" (FUN_00443e40)
 public:
  void drawNavMap(uint16_t* fb, int ox, int oy, int mode, int selCamera, bool navSet, float navX, float navZ);
 private:
  std::unique_ptr<Image> gameMap_;        // DLG\NAVIG\GAMEMAP.CLZ (450x450 for 1024x1024 cells)
  ShipSystems* ship_ = nullptr;
  LifeSupport life_;          // oxygen / energy (FUN_00415f30)
  // torpedoes in flight (FUN_00524470 object, tick FUN_005244d0)
  // animated sprites (FUN_0052b1f0, vtable 0x5957bc): position, frame duration +0x9C (ms), size +0x94 (0 = .bi size);
  // FUN_0052b350: +0x8C += 20 per tick, next frame when >= duration, gone after the last frame
  struct Effect { const BiAnim* anim = nullptr; Vec3 pos; int frameMs = 100; int size = 0; float t = 0;
                  int speed = 0, inc = 0, maxSpeed = 0;  // rising sprite FUN_0052c2b0 / FUN_0052c370 (+0xA4/+0xA8/+0xA0)
                  int burst = -1;
                  int rise = 0;
                  uint32_t lightId = 0;  // slot key in lightSlots_ (assigned at the first light pass)
                  bool light = false;  // +0x3C (FUN_0052b1f0 param_4): all *expl.bi sprites; drawn as a light facet
                  // bitmap operation of the sprite facet (+0x84 -> facet +0x5C, FUN_004b1c50 / FUN_00446e10):
                  // 0 copy (keyed), 1 lighten, 2 darken - by the callers: expl.bi / blexpl.bi 1, lowexpl.bi 0,
                  // blood.bi 2, cloud.bi 0
                  int op = 0;
                  Vec3 drift;
                  bool cloudClass = false;  // vtable 0x59587c: +0x38 = FUN_00403260 (0) - never sets off mines  // FUN_0052c200: + direction +0xB4..BC * (speed +0xB0 * 20 / 1000) >> 10 per tick
                  bool visible = true;  // vtable 0x5957fc (FUN_0052ba40, shredded animal): draw = ret, light only
                  // vtable +0x34 per tick (FUN_0052b350), countdown +0x90 (0 at construction -> at once):
                  // Smoke (base 0x5957bc / rising 0x5958bc, FUN_0052b480): cloud.bi at pos + rand(-s/2, s/2), 250 ms,
                  // size s/3, rise 2500, next rand(140, 200); Bleed (0x5957fc, FUN_0052bae0): blood.bi at
                  // pos + rand(-2s/3, 2s/3), 100 ms, rise +0xAC 2500, size s, darken, next rand(100, 160);
                  // None: clouds (0x59587c) and blood (0x5959ac), +0x34 = FUN_00403330
                  enum class Emit { None, Smoke, Bleed } emit = Emit::Smoke;
                  int emitMs = 0;
                };  // rise (FUN_0052c5f0 +0xAC): y += rise >> 10 per tick (blood of the carcass pieces); burst:
                    // BURST_OBJECT id following this sprite
  struct Burst { int id = 0; Vec3 pos; };  // BURST_OBJECT (vtable 0x5958fc, FUN_0052c3c0): decoy of the burst emitter
  std::vector<Burst> bursts_;
  const Model* burstModel_ = nullptr;     // object\\tools\\box\\box.ob
  int nextBurstId_ = 1;
  int fireBurst(int bay = -1);                          // BURST_EMITTER vtable +0x24C = FUN_005592e0
  bool burstAlive(int id, Vec3* pos = nullptr) const;
  void endBurst(int id);  // FUN_005330f0 for a decoy
  std::vector<Effect> effects_;
  // ground bubbles ("Visuelle Effekte", FUN_005359f0(4) / FUN_00535b20): at most 4 objects object\bubbles\bubl_b.ob
  // (start) -> bubl.ob (loop) -> bubl_e.ob (end) on the ground 3000..6000 cm around the camera
  // +0x24 = distance of the last visibility test (FUN_00543b40 -> FUN_004af810 when drawn); a pooled object gets
  // 1000 (FUN_00535e60), a new one leaves it uninitialised in the original (here 1000 too, **assumption** A166)
  struct Bubble { int kind = 0; Instance in; float projDist = 1000; int voice = 0; };
  std::vector<Bubble> bubbles_;
  std::vector<BubbleStart> bubbleStarts_;
  const Model* bubbleModel_[3] = {nullptr, nullptr, nullptr};
  void updateBubbles();
  std::map<std::string, std::unique_ptr<BiAnim>> anims_;
  const BiAnim* anim(const std::string& path);
  void drawEffects();
 public:
  // fixedFile: the file does not depend on the explosion option (FUN_0052ba40)
  Effect* spawnEffect(const std::string& bi, const Vec3& pos, int frameMs = 100, int size = 0, bool fixedFile = false);
  std::vector<Vec3> debugEffectPositions(int size, int frameMs) const {  // tests
    std::vector<Vec3> r;
    for (const Effect& e : effects_)
      if (e.size == size && e.frameMs == frameMs) r.push_back(e.pos);
    return r;
  }
  struct EffectDebug { int emit; int op; int size; int frameMs; float y; int animSize; };  // test access
  std::vector<EffectDebug> debugEffects() const {
    std::vector<EffectDebug> r;
    for (const Effect& e : effects_)
      r.push_back({int(e.emit), e.op, e.size, e.frameMs, e.pos.y, e.anim ? e.anim->size : 0});
    return r;
  }
  int effectsActive() const { return int(effects_.size()); }
  int burstsActive() const { return int(bursts_.size()); }
  // tests: a guided police torpedo (FUN_00470040) from `from` towards the SARAC
  void debugPoliceTorpedo(const Vec3& from) {
    Torpedo t;
    t.model = model("object\\weapon\\torpedo\\heavy.ob");
    const Vec3 d = sub_.pos - from;
    const float l = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
    t.dir = l > 0 ? d * (1.0f / l) : Vec3{0, 0, 1};
    t.pos = from;
    t.range = 35000; t.maxSpeed = 6000; t.damage = 100; t.speed = 1000; t.police = 0;
    torpedoes_.push_back(t);
  }
  // tests: the flight of torpedo i (nullptr: none)
  const torpedo_sim::Flight* debugTorpedoFlight(size_t i) const { return i < torpedoes_.size() ? &torpedoes_[i] : nullptr; }
  // tests: a guided tower torpedo (FUN_005251f0, class 0x2717, +0x224 = the SARAC) from `from`
  void debugTowerTorpedo(const Vec3& from) {
    debugPoliceTorpedo(from);
    torpedoes_.back().police = -1;
    torpedoes_.back().tower = 0;
    torpedoes_.back().towerGuided = true;
    torpedoes_.back().ageMs = 1000;  // past the hold at the platform
  }
  int policeTorpedoesOnBurst() const { int n = 0; for (const Torpedo& t : torpedoes_) n += t.police >= 0 && t.burst >= 0; return n; }
  // tests: own guided torpedoes switched to the decoy of a foreign SARAC (0x81) / that lost it
  int ownTorpedoesOnBurst() const { int n = 0; for (const Torpedo& t : torpedoes_) n += t.police < 0 && t.burst >= 0; return n; }
  // tests: every decoy ends now (as on hitting an object, FUN_0052c590 -> FUN_005330f0); the sprites stay
  void debugEndBursts() { while (!bursts_.empty()) endBurst(bursts_.front().id); }
  int towerTorpedoesOnBurst() const { int n = 0; for (const Torpedo& t : torpedoes_) n += t.towerGuided && t.burst >= 0; return n; }
  int torpedoesLost() const { int n = 0; for (const Torpedo& t : torpedoes_) n += t.burst == -2; return n; }
  // tests: lasers in flight, of them aimed at foreign SARACs (only to be seen)
  int debugLasers() const { return int(lasers_.size()); }
  int debugVisualLasers() const { int n = 0; for (const Laser& l : lasers_) n += l.visual; return n; }
  int ownTorpedoesLost() const { int n = 0; for (const Torpedo& t : torpedoes_) n += t.police < 0 && t.burst == -2; return n; }
 private:
  // TRANSPORT_SHIP (Transpor.cpp, FUN_005514f0 phases +0x2BC, FUN_005516d0 motion): 1 descend 10000 cm onto the
  // refinery in 6667 ms, 2 lift 2000 cm (1000 cm/s), 3 pause 5000 ms, 4 set down, 5 turn + climb, 6 travel 1805 cm/s
  // over the ground (+4500 near the refinery, +2000 beyond 20000 cm), 8..11 turn to the gate and approach, 12 into
  // the opened gate (4000 ms) -> FUN_00552a50 (ship and goods copy deleted)
  // TRANSPORT_SHIP (Transpor.cpp, vtable 0x595E90). Route from the constructor FUN_00550740 (cm, directions 1024 long):
  // L +0x20C docking point on the refinery, dir +0x218, H0 +0x224 = L - dir * 2000, W1 +0x230 (city rectangle + 40000,
  // ground + 2000; W1w +0x23C its torus copy near the refinery), D1 +0x248, P2 +0x254, G +0x260 (gate), D2 +0x26C,
  // gd +0x278 (into the gate); phase times T5 +0x284, T8 +0x288, T9 +0x28C, T10 +0x290, T6 +0x2A0, T7 +0x2A4, T11 +0x2A8
  struct Transport {
    Vec3 pos;
    float yaw = 0, t = 0;  // heading of the forward row +0x80 (always horizontal), elapsed ms since +0x2C8
    int phase = 1;         // +0x2BC (FUN_005514f0)
    int refinery = -1, citySel = 0, inst = -1, gate = -1;
    bool opened = false;   // +0x2B0
    int damage = 0, id = 0;  // +0x2D8 / 10000 (hit points, maximum +0x2D4 = DAT_005ddb48 = 600)
    std::string city;
    std::array<int, 3> L{}, dir{}, H0{}, W1{}, W1w{}, D1{}, P2{}, G{}, D2{}, gd{};
    int T5 = 0, T6 = 0, T7 = 0, T8 = 0, T9 = 0, T10 = 0, T11 = 0, rate5 = 0;
    double climb5 = 0;  // +0x298 (cm/ms, down positive)
    std::vector<std::pair<int, int>> goods;  // +0x2DC: copy of the refinery contents (catalogue id, units)
    bool net = false, own = false;  // a ship of the server / +0x304 == 1 (the receiver's ship)
    int64_t attackedMs = 0;  // +0x2D0: game time of the last 0x9F (FUN_004a8d60), city news text 556 (FUN_00552e70)
    std::vector<uint32_t> minesReported;  // server mines reported for this ship (0x99 once per mine)
  };
  std::vector<TransportReportOut> transportOut_;
  void destroyTransport(size_t i);  // FUN_00552d30
  void netTransportMines(size_t i);  // lying server mines touched by ship i (FUN_00533d40 -> 0x99)
  // TRANSPORT_SHIP vtable 0x595E90: +0x20 FUN_004b10c0 (point test), +0x48 FUN_00552590 (damage) -> FUN_00552d30
  int transportHitBy(const Vec3& p, int radius) const;
  // FUN_005514f0 phase +0x2BC from the elapsed time (1 wait, 2 lift, 3 pause, 4 and later = 4); vtable +0x74
  // FUN_005528c0 = phase not 0..3 (lying-mine contact FUN_00533d40 and lying-mine blasts FUN_005494d0)
  static int transportPhase(const Transport& t);
  int transportClearance(const Transport& t) const;                     // vtable +0x38 FUN_0051f090
  bool cityObstacle(const Transport& t, int sel, int& out) const;       // FUN_005523b0
  bool cityRectBySel(int sel, int& x, int& z, int& w, int& d) const;    // DAT_006396fc[sel] +0 / +4 / +8 / +0xC
  int transportMineGap(const Transport& t, const Vec3& m) const;  // FUN_005494d0 box gap (-1 none)  // index of the transport whose model box holds p, or -1
  void damageTransport(size_t i, int points);
  void areaDamageTransports(const Vec3& at, int damage, int exclude);
  std::vector<Transport> transports_;
  const Model* transportModel_ = nullptr;
  void updateTransports(float dt);
  bool transportsAway_ = false;  // advanceTransports: no mine contacts on the skipped way
  void updateGates();  // FUN_00534aa0: opened gates (not the docking one) close again at once
  struct TowerFlight { Vec3 pos; int refinery = 0, place = 0, damage = 0; std::array<int, 3> dir{0, 0, 1024}; };  // tower weapon object (vtable 0x59a31c)
  std::vector<TowerFlight> towerFlights_;
  // OWN_CONTROL_BOX_WEAPON (FUN_005120e0 -> FUN_0051d3d0, object\remote\contbox\box.ob, +0x154 = 500 cm/s) flies from
  // the SARAC to the outpost platform (FUN_0051d6f0); on arrival FUN_0051d8c0 places it (FUN_0051bc50)
  struct BoxFlight { Vec3 pos; int outpost = 0, place = 0, city = 0, damage = 0;  // +0x210 = device +0x28 / 10000
                     bool copy = false;  // online: another player's box (FUN_004a5c00), it only flies
                     std::array<int, 3> dir{0, 0, 1024}; };
  std::vector<BoxFlight> boxFlights_;
  const Model* boxModel_ = nullptr;
  void updateBoxFlights(float dt);
  std::string controlBoxPlaced(int outpost);  // FUN_0051d8c0 after the arrival
  // platform part +0x24..+0x2C: FUN_0051c9b0 -> FUN_0051bc20 copies the position of the empty slot object once at the
  // set-up (FUN_0051cea0), i.e. ground (terrain +0x6C) - smallest y of slot.ob (FUN_0054c8c0); a box set later
  // does not move it
  Vec3 outpostPartPoint(int outpost, int platform) const;
  uint16_t cityColour565(int sel) const;  // FUN_004223b0
 public:
  int boxFlightsActive() const { return int(boxFlights_.size()); }
 private:
  const Model* towerModel_ = nullptr;
  void updateTowerFlights(float dt);
  // OWN_REFIN_BOX_WEAPON (vtable 0x593704, FUN_005118a0 / FUN_00519980): the refinery unit flies from 5 m before the
  // SARAC (FUN_00511c60) to its platform at +0x154 = 500 cm/s; arrived within 300 cm (FUN_00519ca0) -> FUN_0051a110
  struct UnitFlight { Vec3 pos; int refinery = 0, place = 0, level = 1, damage = 0;  // +0x210
                      std::array<int, 3> dir{0, 0, 1024}; };  // +0x80 = the player's heading at the start
  // FUN_00519ca0 / FUN_0051a670 / FUN_0051d6f0 (20 ms): n = FUN_00553290(10)(target - pos), v = n * +0x154 / 1000,
  // pos += (v * 20) >> 10 (towards zero); true while |target - pos| > arrive
  static bool flightStep(Vec3& pos, const Vec3& target, int speed, int arrive);
  // object of a flight: Ob_Load with the heading only (up (0, 1024, 0), side = up x dir, up = dir x side)
  Instance headingInstance(const Model* m, const Vec3& pos, const std::array<int, 3>& dir) const;
  std::array<int, 3> launchHeading() const;  // player +0x80..+0x88
  int weaponDamage() const;  // device +0x28 of the selected weapon (cargo attribute of its anchor)
  std::vector<UnitFlight> unitFlights_;
  const Model* unitModel_ = nullptr;
  void updateUnitFlights(float dt);
  // FUN_00519e70 / FUN_0051aa20: a refinery device that could not be set becomes a new item thrown `back` cm against
  // the horizontal flight direction (+0x80/+0x88; nearly vertical: +z) and `up` cm higher as a salvage object
  // (FUN_00521e90, +0x154 = 100 / 200 cm/s) that sinks (updateSalvage)
  void dropDevice(const std::string& keyword, const Vec3& at, const Vec3& dir, float back, float up, int speed, int damage = 0);
  Vec3 launchPoint() const;  // FUN_00511c60 / FUN_00559da0: 5 m before the SARAC along its direction
  Vec3 placePoint(int refinery, int place) const;  // place object point (+0x28): ground point at the place
  bool wayBlocked(int refinery, int place) const;  // FUN_00518550 -> FUN_00512d40 (launch point -> place point)
  void hitRefineryTowers(const Vec3& at, int damage, int hitInst, bool area, bool own = false);
  // City police MAAT (game/police.h, docs/gameplay/12_police.md)
  Police police_;
  // FUN_00420630 / FUN_004b66a0 (DAT_006439c0 = 1): per 20 ms tick pos += dpos, dir += ddir, then side = n(up x dir),
  // up = n(dir x side), dir = n(side x up) (FUN_00553370, 1024-normalised integers)
  struct DockRun {
    int inst = -1, gate = -1; double start = 0; Vec3 from, to; float yaw0 = 0, yaw1 = 0; bool done = false;
    int ticks = 0;
    std::array<int, 3> pos{}, dpos{}, dir{}, up{}, ddir{};
  };
  DockRun dock_;          // DAT_006439c0 = 1 (glide), 2 (done -> city)
  void dockTick();
  const Model* policeModel_ = nullptr;
  std::vector<RemoteSubs::View> remote_;
  // FUN_004a2580 asm 0x4a27b8: on the rising edge of a proxy's copy bit (+0x280) FUN_00528c10 rolls 3 offset pairs
  // (+0x298/+0x2A0, +0x2A4/+0x2AC, +0x2B0/+0x2B8) = FUN_0047b1f0(-10000, 10000); kept while the bit stays set
  void updateCopyGhosts();
  std::map<uint16_t, std::array<int, 6>> copyGhosts_;
  bool foreignDamperNear() const;  // World_ForeignDamperNear FUN_00535110
  std::map<std::pair<uint16_t, int>, int> remoteVoices_;  // (station, sound code) -> mixer handle (FUN_00459830)
  std::vector<RemoteHit> remoteHits_;
  std::vector<WeaponCopy> weaponCopies_;
  int copyBubbles_ = 0, copyExplosions_ = 0, harpoonEnds_ = 0;
  std::vector<ProxyLift> proxyLifts_;
  std::vector<LauncherShotOut> launcherOut_;
  struct LaunchMark { uint16_t station = 0; uint8_t type = 0, id = 0; bool aimed = false, stealth = false; double ms = 0; };
  std::vector<LaunchMark> launchMarks_;  // 0xAE received before the copy exists (kept 3000 ms)
  std::vector<KingpinCopy> kingpinCopies_;
  uint16_t ownStation_ = 0;
  void kingpinCopyTick(KingpinCopy& k);
  void kingpinCopyPlace(KingpinCopy& k);
  static void crossNormalized(const int a[3], const int b[3], int out[3]);
  bool netMines_ = false, mineIgnite_ = false;
  std::vector<MineLaunch> minesLaid_;
  std::map<uint32_t, ServerMine> serverMines_;
  std::map<uint16_t, int64_t> weaponNet_;  // network time of the last report applied per station
  std::vector<WeaponGone> weaponsGone_;
  uint8_t netWeaponId_ = 0;                // DAT_006427e0 (FUN_004a21d0: 1..63)
  uint8_t nextWeaponId() { netWeaponId_ = netWeaponId_ >= 63 ? 1 : uint8_t(netWeaponId_ + 1); return netWeaponId_; }
  bool weaponCopyTick(WeaponCopy& c);       // FUN_00529840 / FUN_00528e70 / FUN_0052a140 (20 ms); false = gone
  void explodeCopy(const WeaponCopy& c, const Vec3& at);  // FUN_00529840 with +0x146 = 0: the explosion picture
  bool weaponCopyTouches(const WeaponCopy& c);  // Object_CollideObjects FUN_0054a240 without the owner's proxy
 public:
  // FUN_0054a240 for a mover of type 4 (vtable +0xC = FUN_00403240: SARACs, every projectile and its copy): P0..P7 the
  // corners of its box along its rows, P8 the nose, P9 the position; returns the number of points (1 without a model)
  static int moverBoxPoints(const Model* m, const Vec3& pos, const Vec3& fwd, const Vec3& side, const Vec3& up,
                            Vec3 out[10]);
  // rows of a projectile from its direction and the turn of its side row +0x98 against the horizontal side (stepInfo
  // entry); rollOfRows is the inverse for a side row
  static void rowsFromRoll(const Vec3& fwd, float roll, Vec3& side, Vec3& up);
  static float rollOfRows(const Vec3& fwd, const Vec3& side);
 private:
  void netCopyPhase(WeaponCopy& c) const;   // FUN_0052a550: the net copy's phase / time / distance (20 ms)
  void updateWeaponCopies();
  void drawWeaponCopies();
  bool combat_ = false;
  int arena_[4] = {0, 0, 0, 0};
  uint8_t war_[6][6] = {};  // [city - 1][other - 1]  // DAT_00603be0 x min, DAT_00603be4 x max, DAT_00603bf0 z min, DAT_00603bf4 z max
  void combatTick(float dt);
  int lastDamageType_ = 10;             // type of the last damage (FUN_004bf7b0 EDX)
  int destroyedType_ = 10;              // ... of the destroying one
  uint16_t lastRemoteHit_ = 0;          // station of the foreign hit being applied when it destroys the SARAC
  bool destroyedPending_ = false;
  uint16_t destroyedBy_ = 0;
  const Model* remoteModel(int shipClass);
  int remoteHitBy(const Vec3& p, int radius) const;  // index into remote_ (fresh ones only), -1
  int remoteSolidAt(const Vec3& p);                 // proxy box test for the own collision, index or -1
  uint16_t remoteSonarColour(const RemoteSubs::View& v) const;
  int remoteOnSonar_ = 0;
  int solidRemote_ = -1;                            // foreign SARAC hit by the last collision test
  // collision with a foreign SARAC (FUN_004b66a0 0x4b7552..0x4b7a46): contacts of the last Submarine::update
  struct RamContact { int idx = -1, point = 0, speed = 0; int pos[3]{}, fwd[3]{}; };
  std::vector<RamContact> ramContacts_;
  RamContact ramContact(int idx, int point) const;
  RamBody remoteBody(const RemoteSubs::View& v);
  void processRams();
  void ownHit(int amount, int part, bool ground, uint16_t shooter);  // own damage + message + capsule (hit loop)
  int pdState_ = 0;               // Player +0x290
  uint16_t pdPartner_ = 0;        // +0x294
  float pdWaitMs_ = 0;            // +0x298
  std::vector<DockMessage> dockOut_;
  // winch tow
  uint16_t towTarget_ = 0;     // DAT_00643994: station the kingpin sits on
  bool towPending_ = false;    // kingpin +0x220: 0xA7 sent, no answer yet
  double towPendingMs_ = 0;    // +0x224
  uint16_t towing_ = 0;        // +0x394
  int lastTowPoints_ = 0;      // last towing points event (tests)
  bool towHooked_ = false;     // +0x398
  int towCooldownMs_ = 0;      // +0x39C (4000 after a release, -20 per tick)
  uint16_t towedBy_ = 0;       // +0x1BC
  int towedIntoCity_ = 0;      // SEL_CITY id the tower took us into (FUN_00534950), 0 = none
  bool towAttached_ = false;   // +0x1C0
  std::vector<TowMessage> towOut_;
  // FUN_0051eb30 state of a towed SARAC: a1 / a2 / a3 = its angle fields +0x16C / +0x170 / +0x174 (4096 per turn for a
  // proxy, FUN_0051e890; the player's +0x16C / +0x170 count 32768 per turn and are taken as they are, as the original
  // does); yaw / pitch / roll = the pose shown (radians as Submarine)
  struct TowFollow {
    Vec3 pos;
    int a1 = 0, a2 = 0, a3 = 0;
    float yaw = 0, pitch = 0, roll = 0;
    bool attached = false;
  };
  static TowFollow towFollowOfRows(const Vec3& pos, float yaw, float pitch, float roll);  // proxy: FUN_0051e890
  TowFollow ownFollow_;
  std::map<uint16_t, TowFollow> towFollow_;  // foreign proxies towed by someone (their +0x1BC / +0x1C0)
  bool towStartOk() const;     // FUN_004c3190
  bool towKeepOk() const;      // FUN_004c3230
  bool canBeTowed() const;     // FUN_004c30f0 (vtable +0x94)
  void towRelease();           // FUN_004c3340
  void towUnhookSelf();        // vtable +0x68 FUN_004c33d0
  void towTake(uint16_t station);  // FUN_004c32c0
  void kingpinTowHit(size_t idx);  // FUN_00525550: the kingpin touched a foreign SARAC
  bool kingpinOnTarget();      // FUN_00525550 with DAT_00643994: false = the kingpin goes
  void towTick(float dt);      // the tower's checks, the towed one's pose, the proxies
  int towRedirect(int point) const;  // index into remote_ of the hooked towed SARAC for the points 0/1/4/5, else -1
  bool towerPose(uint16_t station, Vec3& pos, float& yaw, float& pitch, float& roll, Vec3& vel) const;
  static bool towFollowStep(TowFollow& f, const Vec3& tpos, float tyaw, float tpitch, float troll, int ms);
  std::vector<PickedUp> pickups_;
  void playerDockStart(size_t idx);  // FUN_004c0330
  void playerUndock();               // FUN_004c06e0
  void playerDockTick(float dt);     // FUN_004b66a0 0x4b6e22..0x4b6ff0
  void setSubFrame(const int fwd[3], const int up[3]);
  uint16_t lastRamStation_ = 0;                     // Player +0x45C / +0x460: last rammed station and time
  double lastRamMs_ = -1e9;
  bool combatFfa_ = false;
  std::array<std::array<int, 3>, 4> teamScores_{};  // kills, downed, crashes per team
  int ownKills_ = 0, ownDowned_ = 0, ownCrashes_ = 0;  // Player +0x3D2 / +0x3D0 / +0x3D4
  Radio radio_;
  PrivateChat priv_{radio_, [this](int id) { return catalog_.text(id); }};  // private chat (online)
  Trade trade_{catalog_};  // trade with the docked partner (online, opened while docked; dialog 0x36 later)
  std::array<std::string, 5> radioCities_{"Passage", "Gabriel", "Janus", "Demeter", ""};
  bool netChat_ = false;
  bool radioInCity_ = false;  // DAT_005dbd44
  std::vector<std::pair<int, std::string>> radioOut_;
  void initRadio();
  bool radioHomed_ = false;  // setHomeCity called once (game start)
  void loadModeButtons(const char* cabinFile);       // apparatus 1 images of a CB$ cockpit file
  int remoteFace(size_t i, const Vec3& at, const Vec3& dir) const;
  void hitRemote(size_t i, int amount, int kind, int origin, int zone);
  bool mineHostile(int tag, int city) const;         // FUN_005494d0 / FUN_00522a90 friend test for another ship
  std::map<int, const Model*> remoteModels_;
  int remoteDrawn_ = 0;
  void drawRemoteSubs();
  std::vector<LightCone> subCones_, policeCones_, transportCones_;
  float policeRadius_ = 500;
  std::array<bool, 4> attacker_{};    // Player +0x350: bit per city (FUN_004c39a0)
  int policeKills_ = 0;               // FUN_00470e30: destroyed boats (their wreck breaks into debris, A154)
  // debris of destroyed objects (FUN_00534540, game/debris.h): pieces with their model
  std::vector<Debris> debris_;
  std::vector<const Model*> debrisModels_;
  MsRand debrisRng_;
  void spawnDebris(const Model* m, const Vec3& pos, const Vec3& side, const Vec3& up, const Vec3& dir);
  void updateDebris();
  void updatePolice();
  void launchPoliceTorpedo(int boat, const Vec3& pos, const Vec3& dir);
  void hitPolice(PoliceBoat& b, int amount, bool byPlayer, int type = 10);
  void areaDamagePolice(const Vec3& at, int damage, const PoliceBoat* exclude);
  void markAttackerNear(const Vec3& p);  // mines / depth charges laid near a city (FUN_00491d50, 100000 cm)
 public:
  // expulsion (FUN_004bfd10, destroyed police boat of the home city +0x3C1 = setHomeCity id) handled by the front end
  std::function<void()> onExpel;
  const Police& police() const { return police_; }
  Police& policeForTests() { return police_; }
  bool attacker(int city) const { return city >= 0 && city < 4 && attacker_[size_t(city)]; }
  void debugHitPolice(int boat, int amount) { if (boat >= 0 && boat < int(police_.boats().size())) hitPolice(police_.boats()[size_t(boat)], amount, true); }
  int policeWrecks() const { return policeKills_; }
  int debugPoliceGate(int city) const {  // tests: mode of gate 0 that opens for city's new boats (-1 none)
    const int gi = city >= 0 && city < 4 ? policeGateInst_[size_t(city)] : -1;
    return gi < 0 ? -1 : instances_[size_t(gi)].gates[0].mode;
  }
  int debugEffectCount() const { return int(effects_.size()); }
  int debrisCount() const { return int(debris_.size()); }
  int conesDrawn() const { return conesDrawn_; }  // (tests) light cones drawn in the last frame
  // Strg Alt F2 (FUN_00460920, no debug flag): DAT_005dadc0 (1) - the light cones of the movers (DAT_006439b8, list
  // +0x208) leave the scene (FUN_00521a50) / come back (FUN_00521a20); the SARAC's own cones stay
  void toggleMoverCones() { moverCones_ = !moverCones_; }
  bool moverCones() const { return moverCones_; }
  // Cheat words and the debug keys of group 9 (docs/gameplay/17_input.md). The debug flag DAT_006036f8 +0x530 is
  // Player::debug.
  bool debugFlag() const { return player_ && player_->debug; }
  void cheat(int id);              // FUN_00473800 (CheatWords::Id)
  // Strg F12 FUN_004608a0 (debug flag): DAT_0064ea7c - the model boxes of the objects (FUN_004b2160, 0x000E)
  void debugToggleBoxes() { if (debugFlag()) debugBoxes_ = !debugBoxes_; }
  bool debugBoxes() const { return debugBoxes_; }
  void debugNextStartPlace();      // Strg Tab FUN_00460a20: city rectangle DAT_00643d28 (0..5), FUN_004c07f0
  void debugNextOutpost();         // Alt R FUN_00460a40: the next outpost (DAT_00643964, 12 places), ground + 1000
  void debugNextRefinery();        // Strg P FUN_00460a60: the next refinery (FUN_004c40a0), 100 m west, facing +x
  void debugStop();                // Strg E FUN_00460a80: every movement value 0
  bool invulnerable() const { return invulnerable_; }
  int debugStartPlace() const { return debugStartPlace_; }
  int subConeCount() const { return int(subCones_.size()); }
  // (headless/tests) debris of a model `ahead` cm in front of the SARAC
  void debugDebris(const std::string& file, float ahead) {
    const Vec3 f{std::sin(sub_.yaw), 0, std::cos(sub_.yaw)};
    spawnDebris(model(file), sub_.pos + f * ahead, {f.z, 0, -f.x}, {0, 1, 0}, f);
  }
 private:
  double warnMarkMs_ = -1e12;  // emergency +0x50
  int warnSound_ = -1, torpWarnVoice_ = 0;
  bool warnChanged_ = false;   // +0x54
  int alarmStarts_ = 0, torpWarnStarts_ = 0;
  // the flight (pos, dir, yaw, speed, maxSpeed, travelled, range, ageMs, rows, aim) is the shared
  // torpedo_sim::Flight
  struct Torpedo : torpedo_sim::Flight {
    const Model* model = nullptr;
    int damage = 0;       // +0x210
    bool manual = false;  // +0x14C (upgrade 1)
    int target = -1;      // guided (upgrade 4, FUN_005251f0): animal index of the locked target (+0x224)
    int burst = -1;       // police torpedo: target redirected to a BURST_OBJECT (FUN_00533800); -2 = target cleared
    int bubbleMs = 0;     // +0x220: bubble trail clock (FUN_005244d0 / FUN_00524960)
    int police = -1;      // owner +0x224: police boat (city * 8 + n), guided at the player (FUN_00470040)
    uint8_t netType = 1, netId = 0;  // stepInfo: vtable +0x60 type number, +0x146 running number (0: not reported)
    int tower = -1;       // torpedo of the towers of this refinery (FUN_00515a70, owner = the platform)
    bool towerGuided = false;  // tower level mask bit 4 (FUN_005251f0 at the own SARAC)
  };
  std::vector<std::string> refineryFileNames_;  // REFINERY.TX$ names (setRefineryName)
  int towerHit_ = -1;          // Player +0x3F0: refinery of the tower torpedo that hit the SARAC last (-1 = other)
  bool towerKillPending_ = false;
  int towerKillRefinery_ = -1;
  std::vector<Vec3> teleportPads_;   // world positions (all cities)
  bool onPad_ = false;               // Player +0x2A0
  int photoCam_ = -1;                // camera shown in View::Photo
  int photoF_[3] = {0, 0, 1024}, photoU_[3] = {0, 1024, 0}, photoS_[3] = {1024, 0, 0};  // view copy rows
  double photoLastMs_ = 0;  // DAT_00642a68
  bool orbitHeld_[6] = {};
  int orbitYaw_ = 0, orbitPitch_ = 0x37, orbitDist_ = 2000;  // DAT_00634458 / DAT_005b2000 / DAT_005b2004
  void updateOrbit(float dt);
  float subRadius() const { return subModel_ ? float(subModel_->ob.radius) : 500.0f; }  // object +0x18
  int lightMode_ = 1;                // Player +0x210
  int depthAcc_ = 0;                 // Player +0x224 (FUN_004bf650)
  ArtifactFlags artFlags_;
  bool fired_ = false;            // Player+0x3FC: a weapon / device fired since the last tick (FUN_0042af50 / FUN_0042b380)
  std::map<int, int> cloakMs_;    // SONAR / SIGHT artefact +0xC8 per bay (0 from the constructor, 0x4149c7 / 0x41a1dc)
 public:
  bool debugCloaked() const { return artFlags_.sight && artFlags_.sonar; }
  // wall clock in seconds (FUN_0045adf0 offline = FUN_0057abe0: local time); the offset is for tests
  long long wallS() const { return (long long)std::time(nullptr) + wallOffsetS_; }
  void debugAdvanceWall(long long s) { wallOffsetS_ += s; }
 private:
  long long wallOffsetS_ = 0;
  void updateArtifacts();
  float depthTick_ = 0;
  float capsuleTimer_ = -1;          // < 0: no capsule; counts seconds after the destruction
  Vec3 wreckPos_;                    // FUN_004be760: wreck object (vtable 0x5928f4) with the SARAC model + capsule
  Vec3 capsuleDir_{0, 0, 1};         // capsule +0x80 (FUN_004bb330)
  const Model* capsuleModel_ = nullptr;
  bool selfDestruct_ = false;
  bool dockDevice_ = false;          // Player +0x28C
  bool silentRunning_ = false;       // Player +0x270 "Schleichfahrt" (key Q FUN_00460160)
  int silentEndMs_ = 0;              // +0x278: countdown of the end
  bool silentEngine_ = false;        // +0x274: engines on at the end (E during silent running)
  void allStop();                    // FUN_004be4e0(0)
  bool silentBlocks();               // FUN_004bdca0: during silent running text 118 + 125 (3000 ms), true
  bool silentAllowed() const { return !destroyed() && !docking() && !inCapsule(); }
  int smokeMs_ = 0, smokeNext_ = 0;
  // sparks (+0x200 / +0x204, FUN_004bac10 / FUN_00521c60): set to 3000 ms by FUN_00535790 (anti-artefact weapon)
  int sparkMs_ = 0, sparkNext_ = 0;
  int bubbleT_ = 0, bubbleD_ = 0;  // own SARAC +0x194 / +0x198 (FUN_00520a20)
  // FUN_00520a20 (vtable tick of the movers with +0x19C): +0x194 += 20, +0x198 += speed * 20 / 1000; from
  // +0x198 >= rand(60, 100) or +0x194 >= 200 two cloud.bi at the engine points (x side, y up, z forward - zShift,
  // >> 10) via FUN_0052c120(.., 250 ms, light 0, rise 1000, size 100, op 0), then both 0; +0x19C = 0 -> both 0
  void engineBubbles(int& t, int& d, bool on, int speed, const Vec3& pos, const int side[3], const int up[3],
                     const int fwd[3], const std::array<std::array<int, 3>, 2>& pts, int zShift);
  int fireAntiArtifact();  // ANTI_ARTIFACT_WEAPON vtable 0x59a3cc +0x24C = FUN_00559f30

 public:
  int debugSparkMs() const { return sparkMs_; }

 private:
  struct Smoker { int animal = -1, boat = -1, ms = 0, next = 0, transport = 0; };  // transport: Transport::id (0 none)
  int nextTransportId_ = 1;  // +0x1F8 / +0x1FC of other objects
  std::vector<Smoker> smokers_;
  int targetCand_ = -1, targetLast_ = -1, targetLocked_ = -1, targetAnnounced_ = -1;
  double targetSince_ = 0;
  int skipList_[8] = {-1, -1, -1, -1, -1, -1, -1, -1};
  int skipPos_ = 0;
  void updateTargeting();
  bool activeWeaponGuides() const;
  // Player vtable +0x48 -> FUN_00410f60 with the cargo devices (durability = 2nd loose KLP number) as KLP objects
  void damageShip(int amount, int zone, int type = 10);
  bool invulnerable_ = false;        // DAT_00639764 (cheat word wryipxvn): FUN_004bf7b0 does nothing
  bool cheatDestroyed_ = false;      // Player +0x190 = 1 by the cheat word gggaaa (FUN_00473800 0x16)
  bool debugBoxes_ = false;          // DAT_0064ea7c (Strg F12)
  int debugStartPlace_ = 0;          // DAT_00643d28
  int debugOutpost_ = 0;             // DAT_00643968
  int debugRefinery_ = 0;            // DAT_00643954
  uint32_t debugRng_ = 1;            // MSVC rand state for FUN_004c07f0 (own state, like the sonar noise)
  void debugJump(const Vec3& p, bool halt);
  // Strg F12 outlines (FUN_004b2160 per object in Object_Draw FUN_004af300, FUN_00539060 / FUN_005390d0 per ground
  // facet): collected in camera space while drawing, drawn at the end of the pass with Rasterizer::depthLine (A187)
  struct DebugLine { Vec3 a, b; uint16_t col; float occZ; };
  std::vector<DebugLine> debugLines_;
  bool debugSkipBoxes_ = false;      // light cones (FUN_004af4a0) have no Object_Draw boxes
  void debugObjectBoxes(const Instance& in, float nearestZ);
  void debugGroundOutline(const RVertex& a, const RVertex& b, const RVertex& c);
  void flushDebugLines();
 public:
  // the Strg F12 colour of the n-th box of a +0xD0 list (n from 1, FUN_004b2160 16 bit, asm 0x4b2190): Rgb_To565
  // (((n & 3) << 6) + 0x1F, 8 (n & 0x18) + 0x1F, (n & 4 ? 0xC0 : 0) + 0x1F)
  static uint16_t debugBoxColour(unsigned n);
  size_t debugLinesQueued() const { return debugLines_.size(); }
  void debugDamageShip(int amount, int zone, int type = 10) { damageShip(amount, zone, type); }
 private:  // Player +0x1F8 / +0x1FC (cloud sprites)
  double dockToggleMs_ = -1e9;       // Player +0x2A4        // Player +0x190 set by FUN_00460280
  float dormantMs_ = -1;             // Player +0x29C: dormant countdown (ms), < 0 = off
  int dormantState_ = 0;             // DAT_00643be4: 1 sinking (half-range sink until ground contact), 2 countdown
  float dormantMsgMs_ = 0;           // FUN_0043a880(1, 1000, ..): the message is renewed every second
  void startCapsule(bool oxygen);
  bool autopilot_ = false, navSet_ = false;
  AutopilotEnv apEnv_;               // FUN_004c0fb0 inputs (target +0x314..+0x31C, terrain, obstacles)
  void apObstacleList(std::vector<ApObstacle>& out) const;  // solid objects near the SARAC (not the movers)
  float navX_ = 0, navZ_ = 0;
  int navHeightM_ = 10;              // AUTOPILO.DLG field 26 "Höhe: 10 m"
  void updateAutopilot();  // after the physics: FUN_004c3f20(2) -> text 397, point cleared
  std::vector<Torpedo> torpedoes_;
  // energy gun lasers (FUN_0051bff0 -> FUN_00523360: object\weapon\laser\laser.ob, speed 5000, range 50000,
  // damage 10)
  struct Laser { Vec3 pos, dir; float travelled = 0; uint32_t lightId = 0; bool visual = false; };  // visual: at a proxy
  std::vector<Laser> lasers_;
  const Model* laserModel_ = nullptr;
  // Player +0x178 + city * 4 (bit city 1..4, bit 5 = +0x18C for the guns of city-0 platforms): the outpost guns of
  // that city fire at the player. Set by FUN_004c39f0 (updateGunFlags) and by hits on that city's guns / platforms
  // (FUN_0051c210 / FUN_0051bcfd); all cleared outside the gun zone, in the capsule and by a teleport.
  unsigned attackedCities_ = 0;
  void updateGunFlags();         // FUN_004c39f0 Player_OutpostGunFlags, every player tick
  void updateOutpostGuns();      // FUN_0051ca00 / FUN_0051bff0, every 20 ms tick
  // hitInst: instance hit by a weapon object (FUN_0054a240 -> FUN_00533500); area: blast of a lying mine (FUN_00549210
  // / FUN_005494d0 / FUN_00549940 -> FUN_0051d3a0 / FUN_00519850) - torpedo and moving-mine blasts (FUN_00533320 /
  // FUN_00533420) only reach moving objects
  void hitOutposts(const Vec3& at, int damage, int hitInst, bool area);
  // mines (FUN_00521e90; ticks FUN_005223e0 combat, FUN_005226e0 floating, FUN_00522a90 depth charge)
  struct Mine : MineSim {};  // game/mine_sim.h
  std::vector<Mine> mines_;
  // animals (ANIMAL_MANAGER): buckets per 2^17 square, models per type; drawn within 25000 cm
  RefineryData refineries_;  // OBJECT\\REFINERY\\REFINERY.TX$ (FUN_005186f0)
  std::vector<Outpost> outposts_;  // CITY\\REMOTE.TX$ (FUN_0051cd20)
  std::vector<std::vector<int>> outpostPlatformInst_;  // instance index per platform
  std::vector<std::vector<int>> outpostGunInst_;       // instance index per gun
 public:
  // tests: up vector (+0x8C) and alignment flag of an outpost's building instance
  // gate k of outpost i: centre and normal (false without a gate)
  bool outpostGate(int i, int k, Vec3& centre, Vec3& normal) const {
    if (i < 0 || size_t(i) >= outpostBuildingInst_.size()) return false;
    const Instance& in = instances_[size_t(outpostBuildingInst_[size_t(i)])];
    if (k < 0 || size_t(k) >= in.gates.size()) return false;
    centre = in.gates[size_t(k)].centre;
    normal = in.gates[size_t(k)].normal;
    return true;
  }
  std::pair<bool, Vec3> debugOutpostBuildingUp(int i) const {
    if (i < 0 || i >= int(outpostBuildingInst_.size())) return {false, {}};
    const Instance& in = instances_[size_t(outpostBuildingInst_[size_t(i)])];
    return {in.full, in.ay};
  }
 private:
  std::vector<int> outpostBuildingInst_;
  int outpostWarned_ = -1;  // outpost whose refusal message (FUN_0051b830) was shown
  std::string outpostWarnText_;
  bool outpostRefused(int outpost);  // FUN_0051b830 checks after reach and facing: true = refused (message)
  void leaveGate(int inst, int gate);  // FUN_004c0ad0 / FUN_0051b210(.., 0): in front of the gate, door closes
  std::vector<std::vector<int>> refineryPlaceInst_;  // instance index per place
  std::vector<int> refineryMainInst_;                // instance of MAIN_REFINERY_OBJECT per refinery
  // MAIN_REFINERY_OBJECT lift (FUN_00513050 / FUN_00514300 / FUN_00513b80): +0x40 raised height = top + 2000,
  // +0x44 lowered = top + 1000 (top = highest ground of the centre and 4 corners); +0x48 raised, +0x78 animating
  // since +0x7C (DAT_005d98e0 = 10000 ms). The legs (FUN_004a0270 things 2/6/4/8, +0x58..+0x74) do not exist in
  // refinery.ob: the original only logs "Can't find moved thing"
  struct RefineryLift { int top = 0; bool raised = false, anim = false; double start = 0; };
  std::vector<RefineryLift> refineryLift_;
  void setRefineryRaised(int i, bool raised, bool animate);  // FUN_00514300
 public:
  void updateRefineryLifts();                                 // per 20 ms tick
  bool refineryLegsMove(int i) const {                        // tests: refinery.ob has no MovedThings
    const Instance& in = instances_[size_t(refineryMainInst_[size_t(i)])];
    return in.model && in.model->ob.animated();
  }
  void debugAdvanceClock(double ms) { clockMs_ += ms; }       // tests
 private:
  void applyRefineryLift(int i, bool animate);                // FUN_00513b80
  bool segmentHitsInstance(int instance, const Vec3& a, const Vec3& b) const;  // FUN_004b1240 / FUN_004b15a0 (box)
  bool segmentHitsBuilding(int instance, const Vec3& a, const Vec3& b) const;  // FUN_00512d40 (box + column)
  bool segmentHitsBox(int instance, const Vec3& a, const Vec3& b, const float lo[3], const float hi[3]) const;
  std::vector<std::array<Vec3, 4>> refineryGates_;   // docking gates (FUN_00513050, local (+-491, -197, +-459))
  std::string useRefineryBox(const CatalogItem& box);  // FUN_00511590
 public:
  // A251: online the refineries are the server's - launched / arrived control units (0x4F / 0x51) and
  // hits of own weapons on them (0x53) go out, the server's state comes back (0x4B / 0x54)
  // kind 0 launch, 1 arrival, 2 hit (units and towers, level 1 for a tower), 3 repair request (0x64 / 0x66)
  struct RefineryNet { int kind = 0, refinery = 0, place = 0, level = 0, damage = 0; };
  // 0x8E FUN_004a88a0: refinery +0x160 = now (city news 391 for 120 s)
  void refineryAttacked(int r);
  // 0x57 FUN_004a70b0 for the own launch: 3 s message 301 / 239 when the server set the tower
  std::vector<std::pair<int, int>> towerAwait_;
  std::vector<int64_t> refineryAttackedMs_;
  void setNetRefineries(bool on) { netRefineries_ = on; if (!on) refineryNet_.clear(); }
  bool netRefineries() const { return netRefineries_; }
  // A282: online the server deals the pressure damage (a hit from station 0, type 10) - no own booking
  void setNetDepth(bool on) { netDepth_ = on; }
  // the model of an animal type (box, box list, radius) for the server's referee; nullptr = none
  const ObModel* animalOb(int type) const {
    return type >= 0 && type < int(animalModels_.size()) && animalModels_[size_t(type)] ? &animalModels_[size_t(type)]->ob
                                                                                     : nullptr;
  }
  bool netDepth() const { return netDepth_; }
  std::vector<RefineryNet> takeRefineryNet() { return std::exchange(refineryNet_, {}); }
  // remote cameras online (0x9C FUN_004adc80 when set, 0x9D FUN_004adce0 when deleted): {set, camera}
  std::vector<std::pair<bool, Player::Camera>> takeCameraNet() { return std::exchange(cameraNet_, {}); }
  // the original server (FUN_004a62d0): state 0 free / 1 own / 2 another player's / 3 a city's; per place
  // {level, damage, age in seconds}
  struct NetPlace { int level = 0, damage = 0; long long ageS = 0; };
  void applyRefinery(int r, int state, int city, const std::string& ownerName, const std::vector<NetPlace>& places,
                     long account = 0, bool autoTransport = false);
  // 0x50 / 0x52: the server refused a unit - it falls into the sea at its place (FUN_00519e70)
  void refineryBoxRefused(int r, int place, int level);
  // A262: online the outposts are the server's. kind 0 = launch request (0x42 FUN_005121f0: the box
  // stays in the weapon bay until the server's echo), 1 = arrived (0x44 FUN_0051d8c0), 2 = own direct hit (0x46
  // FUN_0051bce0); explosions of lying mines are dealt by the server (0xA2 not sent)
  struct OutpostNet { int kind = 0, outpost = 0, platform = 0, city = 0, damage = 0; Vec3 pos; std::array<int, 3> dir{}; };
  std::vector<OutpostNet> takeOutpostNet() { return std::exchange(outpostNet_, {}); }
  // 0x42 echo (FUN_004a5c00): own = the launcher's client fires now (FUN_005120e0), else a copy flies; 0x43 refused
  void outpostLaunch(int outpost, int platform, int city, bool own, bool refused, const Vec3& pos,
                     const std::array<int, 3>& dir);
  // 0x44 (FUN_004a5ea0): the box is set (damage, setter's city / rank / name), message 239 with an owner
  void applyOutpostBox(int outpost, int platform, int city, int damage, int playerCity, int rank, const std::string& name);
  // 0x70 (FUN_004a7a20): new damage or destroyed (FUN_0051cbf0); true = destroyed (a player docked at this outpost
  // leaves its department: dialog +0x6C = 0)
  bool applyOutpostDamage(int outpost, int platform, int damage, bool destroyed);
  // 0x41 (FUN_004a5b70): every platform and the home city
  void applyOutpostInfo(int outpost, int home, const std::vector<std::array<int, 4>>& boxes,
                        const std::vector<std::string>& names);
  void outpostMission(int outpost, int city, bool start);  // 0x73 FUN_004a7b10 / 0x75 FUN_004a7b70
  void outpostAlarm(int outpost);                          // 0x8F FUN_004a89f0: +0x70 = now
  void outpostPlayer(int outpost, int platform, int city, int rank);  // 0x7B
  bool outpostLaunchPending() const { return outpostPending_.outpost >= 0; }
  // A263: police boats online. Outgoing: kind 0 request (mask of boats, 0x27 / 0x9A), 1 out of range
  // (0x2B), 2 attack on the own player started (0x29), 3 ended (0x2A), 4 hit (0x39), 5 mine blast (0x98: server mine
  // id, band 0 full / 1 a quarter / 2 an eighth); city 1..4
  struct PoliceNet { int kind = 0, city = 0, boat = 0, mask = 0, damage = 0, band = 0; uint32_t mineId = 0;
                     Vec3 pos, dir; };
  std::vector<PoliceNet> takePoliceNet() { return std::exchange(policeNet_, {}); }
  // 0x28 / 0x9B (kind 0), 0x29 (1), 0x2A (2); target = the attacked station; ageMs = how long ago (network time)
  // A293: the server's shot of boat (city 1..4, boat 0..7) from pos / dir at the own SARAC; a boat's data
  // (geometry, state) and its attack movement for the server
  void policeFire(int city, int boat, const Vec3& pos, const Vec3& dir);
  bool policeBoat(int index, PoliceBoat& out) const;
  void policeChase(PoliceBoat& b, const Vec3& player) { police_.chase(b, player); }
  void applyPoliceState(int kind, int city, int boat, int state, uint16_t target, const Vec3& pos, const Vec3& dir,
                        int ageMs);
  void policeDestroyed(int city, int boat, int ageMs);  // 0x3A FUN_004a5030 (points: the server's)
  // stepInfo 0x40 of a foreign SARAC (FUN_004a28a0): the boat attacks it from there
  void policeEscort(uint16_t station, int city, int boat, const Vec3& pos, const Vec3& dir, int ageMs);
  struct EscortOut { int city = 0, boat = 0; Vec3 pos, dir; };
  // A264: animals online. Outgoing: kind 0 ask (0x12), 3 attack ended (0x14), 4 secondary attack (0x95,
  // ageMs = age of the attack start +0x52), 5 killed (0x13: pos / dir / up of the carcass, shredded), 6 bleeding
  // (0x35, value = model point), 7 small animal flees (0xBB), 8 the dead of a square wanted (0x37, animal = first id),
  // 9 a school in the own net (0x2C), 10 the chase on the own SARAC started (pos / dir, A283)
  struct AnimalNet { int kind = 0, animal = 0, value = 0, ageMs = 0; Vec3 pos, dir, up; bool shredded = false; };
  // A265: seabed objects taken by others (TerrainCells, original 0x19; one just taken: own): area = the keys of the
  // cells |dx| + |dz| <= radius around (cx, cz), the others there are back; else one more taken
  void applyTerrainCells(bool area, int cx, int cz, int radius, const std::vector<long long>& keys);
  bool netTaken(long long key) const { return netTaken_.count(key) != 0; }
  // the cells around the own SARAC wanted (0x36): set when its cell changed, at most every kTerrainAskMs
  bool takeTerrainAsk(Vec3& pos);
  static constexpr double kTerrainAskMs = 2600;  // the server answers every 2500 ms (the original server 0x9C4)
  // weapon effects of the own SARAC for the others (0x81 decoy, 0x8A resonator R, 0xB0 anti-artefact) and of others
  struct EffectNet { int kind = 0; };
  std::vector<EffectNet> takeEffectNet() { return std::exchange(effectNet_, {}); }
  void applyWeaponEffect(int kind, uint16_t station, int value);  // FUN_004a8150 / FUN_004a8820 / FUN_004a9160
  // docking flight gates (0x21): the own one opened (instance, gate) and the others' (FUN_004a4950 -> FUN_005349b0)
  std::vector<std::pair<int, int>> takeDockNet() { return std::exchange(dockNet_, {}); }
  void applyDockFlight(int inst, int gate);
  // A266: leaving city c online - FUN_004c0ca0 marks the city's gates with a reported SARAC within 3 x
  // the own radius busy, FUN_004c0e10 picks a random free one (none free: any); undock(c) leaves through it. false =
  // the city has no gate. the distance is taken from the gate's place after undocking (FUN_00422320 ->
  // FUN_00420b60, gateExitPoint); offline (DAT_005c6010 == 0, asm 0x53228c) the original picks a random gate of all
  // (FUN_0047b1f0(0, FUN_00422270() - 1)) = chooseExitGate(c, {})
  bool chooseExitGate(int c, const std::vector<Vec3>& saracs);
  // the gates chooseExitGate draws from for a SARAC of that radius and DockingCoord.z: the free ones, none free: all
  // (shared with the server, which picks the gate online: I23)
  std::vector<std::pair<int, int>> exitGateChoices(int c, const std::vector<Vec3>& saracs, float radius,
                                                   float dockingReach) const;
  // I23: the gate the server chose (instead of chooseExitGate); false = not a gate of city c (then none is set)
  bool setExitGate(int c, int inst, int gate);
  // the radius of class cls's model (object +0x18; the own one: subRadius)
  float classRadius(int cls);
  static int cityIndexOfSel(int sel);  // SEL_CITY 1..6 -> world city index (FrontEnd::citySelId backwards), else -1
  // FUN_00420b60 (DOCKING_CITY_OBJECT::GetOrgAfterDocking): gate centre (mean of the facet points) + facet normal (1024)
  // * (Player +0xC8 + 0x514) >> 10, asm 0x420c6b..0x420ce8
  Vec3 gateExitPoint(int inst, int gate) const { return gateExitPoint(inst, gate, sub_.shipClass().dockingReach); }
  Vec3 gateExitPoint(int inst, int gate, float dockingReach) const;
  std::vector<std::pair<int, int>> cityGates(int c) const;
  std::pair<int, int> exitGate() const { return {dock_.inst, dock_.gate}; }
  int gateMode(int inst, int gate) const {
    return inst >= 0 && size_t(inst) < instances_.size() && gate >= 0 && size_t(gate) < instances_[size_t(inst)].gates.size()
               ? instances_[size_t(inst)].gates[size_t(gate)].mode : -1;
  }
  std::vector<AnimalNet> takeAnimalNet() { return std::exchange(animalNet_, {}); }
  // AnimalAttack from the server: kind 1 granted (FUN_004a4090), 2 refused (FUN_004a4140), 3 ended (FUN_004a4210),
  // 4 secondary (FUN_004a8a20; startAgeMs = age of the attack start); station = the attacked SARAC
  void applyAnimalAttack(int kind, int animal, uint16_t station, int startAgeMs);
  void applyAnimalKilled(int animal, bool shredded, int ageMs);  // 0x13 FUN_004a4180 -> FUN_00481970
  // 0x35 (FUN_004a5a10: bleeding at point value), 0x2C (FUN_004a50a0: the school in station's net), 0xBB (FUN_004aa710)
  void applyAnimalEvent(int kind, int animal, uint16_t station, int value, int ageMs);
  void applyAnimalSquare(int first, const uint16_t* ages, int n);  // 0x38 FUN_004a5a50: dead for ages[i] seconds
  static constexpr uint32_t kNetCatchMs = 9000;  // A264 approximation: a school stays in a foreign net (phases 0..3)
  std::vector<EscortOut> policeEscorts() const;  // FUN_00491d10 -> FUN_00470ba0: boats attacking the own player
 private:
  std::vector<OutpostNet> outpostNet_;
  std::vector<PoliceNet> policeNet_;
  std::vector<AnimalNet> animalNet_;
  std::set<long long> netTaken_;
  long long terrainAskedCell_ = -1;
  double terrainAskedMs_ = -1e12;
  std::vector<EffectNet> effectNet_;
  std::vector<std::pair<int, int>> dockNet_;
  int animalSquareAsked_ = -1;  // FUN_004b9230: the player's square (+0x35C / +0x360) last asked for (0x37)
  // +0xA6 target position: the own SARAC (0) or a foreign one (remote_); false = gone
  bool animalTargetPos(uint16_t station, int out[3]) const;
  void policeWreck(PoliceBoat& b, const Vec3& wreck, float yaw);  // FUN_00470e30: debris + the gate opens
  struct { int outpost = -1, platform = 0, city = 0; } outpostPending_;  // CITY_CONTROL_BOX +0xBC (waiting for 0x42)
  std::string launchControlBox(int oi, int place, int city);  // FUN_005120e0: the device leaves, the box flies
  bool netRefineries_ = false;
  bool netDepth_ = false;
  std::vector<EnvHit> envHits_;
  bool animalEndCollision_ = false, animalEndQuiet_ = false;  // how the next endAttack reports (0x14)
  std::vector<RefineryNet> refineryNet_;
  std::vector<std::pair<bool, Player::Camera>> cameraNet_;
  std::string useTorpedoTower();                       // FUN_00559990
  std::string useControlBox(int city);                 // FUN_00511f30 (CITY_n_CONTROL_BOX)
  int selectedOutpostPlatform(int* outpost) const;
  void refreshOutpost(int i);
  void rememberRefinery(int ri);                        // Player::refineries entry (savegame)
  Animals animals_;
  std::vector<const Model*> animalModels_;
  std::vector<std::vector<int>> animalSquares_;  // 32 x 32 -> indices into animals_.animals()
  struct AnimalPos {
    int index; Vec3 pos; float yaw;
    Vec3 dir{0, 0, 1};  // +0x32 (FUN_00402b60: object +0x80 = dir, up (0, 1024, 0), side = up x dir, up = dir x side)
    Vec3 side() const { const float l = std::sqrt(dir.z * dir.z + dir.x * dir.x); return l > 0 ? Vec3{dir.z / l, 0, -dir.x / l} : Vec3{1, 0, 0}; }
    Vec3 up() const { const Vec3 s = side(); return {dir.y * s.z - dir.z * s.y, dir.z * s.x - dir.x * s.z, dir.x * s.y - dir.y * s.x}; }
  };
  AnimalPos animalFrame(const AnimalPos& ap, const AnimalType& ty) const;  // display object frame (FUN_004068f0)
  std::vector<AnimalPos> animalsNear(float radius) const;  // around the SARAC
  std::vector<AnimalPos> animalsNear(const Vec3& centre, float radius) const;
  // the drawn objects of an animal: one, or the members of a school (Animals::members)
  std::vector<Vec3> animalMembers(int index) const;
 public:
  // (headless) put the SARAC 15 m in front of the nearest school, looking at it; returns its count (0 = none)
  int debugFaceSchool();
 private:
  std::vector<float> animalRadius_;  // per type: model bounding radius (object +0x18)
  // carcasses (TrupIndex) left by killed animals (FUN_004810a0 -> FUN_005491d0), harvestable like spawns
  struct Carcass { const CatalogItem* item; const Model* model; Vec3 pos; float yaw; long long key;
                   int beaconPoints = -1, beaconHome = 0, beaconBanned = 0;
                   bool full = false; Vec3 side{1, 0, 0}, up{0, 1, 0}, dir{0, 0, 1};  // fallen piece: its frame
                   int variant = 0;
                   int damage = 0;  // device dropped by a flight (FUN_0051da00: +0x28 = flight +0x210 * 10000)
                   // salvage object (FUN_00521e90, tick FUN_005221c0) until it lies on the ground (+0x23C): direction
                   // +0x80 (1024), speed +0x154, drift +0x228.. / +0x234, vertical +0x238
                   bool falling = false; std::array<int, 3> fdir{0, 0, 1024}, ddir{0, 0, 0};
                   int hs = 0, ds = 0, vs = 0;
                   bool unseen = false;   // CARGO_UNVISIBLE_OBJECT (vtable 0x592e98, +0x4 = 0): not drawn while falling
                   uint32_t deposit = 0; };  // copy of the server's deposit with this id (0 = own)
  long long nextCarcassKey_ = -1;  // keys of carcasses / beacons (< 0, unique even after removals)
  bool cellVisible(const Vec3& p) const;  // the cell of p is in the visible square around the camera (A158)
  void updateSalvage();  // FUN_005221c0 for the falling carcasses (beacons, dropped devices)
  // FUN_00521e90 with direction d (horizontal, 1024) and speed +0x154 at p (model origin)
  void dropSalvage(Carcass c, const Vec3& p, const std::array<int, 3>& d, int speed);
  void dropFromSub(Carcass c);  // FUN_00521ab0 (param 5 = 1000, 6 = 0): 100 cm below the SARAC
  // FUN_00521ab0(.., vs, hi, lo, visible) from an object at p with heading d and speed: 100 cm lower, +0x238 = vs,
  // FUN_00522110(hi, lo): drift direction rand(0, 0x3FF), drift speed rand(lo, hi)
  void dropFrom(Carcass c, const Vec3& p, const std::array<int, 3>& d, int speed, int vs, int hi, int lo, bool visible);
  // falling carcass piece (FUN_00543350, 0x3C bytes): +0x10 object, +0x14/+0x1C heading, +0x20 speed, +0x24 vertical
  // speed, +0x28 timer after landing, +0x2C turning axis, +0x30 blood timer, +0x34 landed
  struct Piece { const CatalogItem* item = nullptr; const Model* model = nullptr; Vec3 pos;
                 Vec3 side{1, 0, 0}, up{0, 1, 0}, dir{0, 0, 1};
                 int hx = 0, hz = 1024, hs = 0, vs = 0, axis = 0, timer = 0, blood = 0, variant = 0; bool landed = false; };
  std::vector<Piece> pieces_;
  uint32_t pieceSeed_ = 1;
  void dropPieces(int index, const CatalogItem& it);  // FUN_00543750
  void updatePieces();                                // FUN_00543460
  std::vector<const Model*> itemVariants(const CatalogItem& it);
 public:
  int debugPieces(int* landed = nullptr) const {
    if (landed) { *landed = 0; for (const Piece& p : pieces_) *landed += p.landed; }
    return int(pieces_.size());
  }
 private:  // BEACON (FUN_005596c0 +0xA8/+0xAC/+0xB0)
 public:
  int beaconsInWorld() const { int n = 0; for (const Carcass& c : carcasses_) n += c.beaconPoints >= 0 && !collected_.count(c.key); return n; }
 private:
  std::vector<Carcass> carcasses_;
  void hitAnimal(int index, int amount, const Vec3& at);
  // animal bleeding (ANIMAL_MANAGER list +4, FUN_00481830 -> FUN_0047fc40, tick FUN_0047fc80 from FUN_004810a0):
  // a direct hit calls vtable +0x6c = FUN_00402940(delay, hit position) - torpedoes 2000 ms, laser 0: the model point
  // nearest along the forward axis bleeds blood.bi from now + delay every rand(300, 400) ms for 900 s while the
  // animal lives and has its 3D object (detailed range)
  struct Bleed { int animal = -1; uint32_t next = 0, end = 0; int point = 0; };
  std::vector<Bleed> bleeds_;
  void startBleed(int animal, int delayMs, const Vec3& at);
  void updateBleeds();

 public:
  int debugBleeds() const { return int(bleeds_.size()); }
  void debugStartBleed(int animal, int delayMs, const Vec3& at) { startBleed(animal, delayMs, at); }

 private:
  void areaDamageAnimals(const Vec3& at, int damage, int exclude = -1);
  void updateAnimals();               // attackers (FUN_00403660 / state machine 0x403CD0), one 20 ms tick
  // vtable +0x48 (FUN_00404740(now, target, resume)); target = +0xA6 (0 = own player: not with the capsule)
  void startAttack(int index, uint32_t t, uint32_t resume, uint16_t target = 0);
  void endAttack(Animal& an, uint32_t t);                     // vtable +0x4C (FUN_00404810)
  bool nearRefineryOrOutpost() const;                         // FUN_00404c30
  // net (package FUN_005235d0 / tick FUN_00523630, net FUN_00523b00 / tick FUN_00523c00); one at a time
  // (DAT_00643980 / DAT_00643988)
  struct Net {
    int phase = -1;        // -1 package in flight, 0 unfold (500 ms), 1 open (4000 ms), 2 reel in, 3 fold (3500 ms)
    int dist = 0, speed = 0, maxSpeed = 2000, range = 5000, damage = 30, t = 0;  // +0x214/+0x154/+0x158/+0x218/+0x210
    Vec3 dir;              // launch direction (the net itself points back: -dir)
    Vec3 pos;
    uint8_t netId = 0;     // stepInfo running number
  };
  std::optional<Net> net_;
  const Model* netModel_ = nullptr;
  const Model* packModel_ = nullptr;
  Vec3 frontPoint() const;  // sub + dir * 500 - up * 100 (>> 10 of the 1024 vectors)
  void updateNet();
  // A268: schools in a net. FUN_00405180 (school state, per tick): state 0 + a net (DAT_00643988) ->
  // vtable +0x5C FUN_00405990 with the net DAT_00643984: one of 9 points (centre, the 8 corners +-DistRight / DistUp /
  // DistDir / 2 of the school's frame) with |d . dir| < 200 and the length of (d . up, d . side) < the net radius
  // FUN_005240b0 -> state 7 (online 0x2C FUN_004ac890), points 0x20 FishInNet * count (FUN_004c3920), the members kept
  // in the net (FUN_00405360 -> FUN_004056a0: polar in the net plane). State 7 and no net any more: vtable +0x30(0) (dead),
  // online 0x13 FUN_004ac1d0; unless the player is destroyed / in the capsule: count x TrupIndex into the cargo
  // (FUN_004105f0 -> FUN_00410310), text 399/400 or 547/548 (no room) for 5000 ms. A foreign net (0x2C, FUN_00406670):
  // the school hangs at that station's net copy until it is gone.
  struct NettedSchool { int animal = -1; uint16_t station = 0; std::vector<std::array<float, 2>> local; double since = 0; };
  std::vector<NettedSchool> netted_;
  void netSchools();
  bool schoolInNet(const AnimalPos& ap, const AnimalType& ty) const;  // FUN_00405990
  bool netFrame(uint16_t station, Vec3& pos, Vec3& dir, int& radius) const;  // own net / a station's net copy
  // FUN_004056a0 (own net) / FUN_00405810 (a station's net copy): every member as a polar value in the net plane -
  // length of (d . row +0x98, d . row +0x8C) (Math_Length2D, asm 0x4057ab), cut to the net radius at that moment
  // (asm 0x4057ea); drawn later at most the then radius from the centre (FUN_00406f10 path, decomp 4844)
  std::vector<std::array<float, 2>> membersInNet(int animal, uint16_t station) const;
 public:
  // tests: the stored places of a school in a net (empty if not in one)
  std::vector<std::array<float, 2>> debugNetted(int animal) const {
    for (const NettedSchool& n : netted_)
      if (n.animal == animal) return n.local;
    return {};
  }
 private:
 public:
  // FUN_005240b0: the radius of the own net (DAT_005dadcc = 600): opening rings at 500 / 1000 / 1500 .. 3500 ms of
  // state 1, full in state 2, closing in state 3; 0 otherwise
  static int netRadius(int phase, int t);
  int ownNetRadius() const { return net_ ? netRadius(net_->phase, net_->t) : 0; }
  int nettedSchools() const { return int(netted_.size()); }  // tests
  bool netOpen() const { return net_ && net_->phase >= 0; }
  bool netOut() const { return net_.has_value(); }  // package or net
  Vec3 debugNetPos() const { return net_ ? net_->pos : Vec3{}; }
  Vec3 debugNetDir() const { return net_ ? net_->dir : Vec3{}; }
 private:
  const Model* mineModel_ = nullptr;
  void updateMines();
  void explodeMine(size_t i);
  int mineTag(const Mine& m) const { return m.smart ? m.tag : -1; }  // (+0x128 & 7) - 1, set when laid
  float torpTickAcc_ = 0;
  double lastShotMs_ = -1e9;  // DAT_0061fe04 (cool-down DAT_0061fe08 = 2000 ms)
  void updateTorpedoes(float dt);
  void explode(const Vec3& at, int damage, bool skipSub = false, const Vec3* projDir = nullptr, bool byPlayer = false,
               int skipRemote = -1, int type = 10);  // FUN_00533320(damage, 1000, ..), EDX = damage type
  bool suffocated_ = false;   // oxygen 0 -> Player+0x190 (escape capsule)
  bool energyOutShown_ = false;  // Player+0x288 (in_ECX[0xa2]): text 200 once
  std::vector<ShipClass> classes_;
  int shipClass_ = 0;
  // Ernte list (FUN_00441d00): catalog index or -1 (= 0x8000 blank/header), group starts (+0x1C0)
  std::vector<int> harvestList_;
  int harvestStart_[5] = {};
  int harvestTop_ = 0, harvestCursor_ = 0, harvestGroup_ = 0, harvestVisible_ = 1;
  int harvestHeld_ = 0;
  bool beamMoveHeld_[4] = {};
  void beamMove(int k, int ms);
  // winch state (DAT_00643cd0) and the winch object DAT_00643c08: aim +0x18 / +0x1C (-0x200..0x200 = +-45 degrees,
  // from the mouse FUN_005385e0 / Alt + arrows FUN_005388a0 .. FUN_005386f0), rows +0x20 forward / +0x2C down / +0x38
  // side (FUN_00538410)
  bool winch_ = false;
  struct WinchAim { int ax = 0, ay = 0; int f[3] = {0, 0, 1024}, d[3] = {0, -1024, 0}, r[3] = {1024, 0, 0}; } winchAim_;
  int winchClicks_ = 0;
  // the kingpin (FUN_005254a0 / vtable 0x5950CC, Kingpin_Tick FUN_00525550): rows +0x80 = winch forward, +0x8C = -down,
  // +0x98 = side; +0x154 speed, +0x158 max 1000, +0x214 distance (start 200), +0x218 range 3000
  struct Kingpin {
    bool on = false;
    Vec3 pos;
    int dir[3] = {0, 0, 1024}, up[3] = {0, 1024, 0}, side[3] = {1024, 0, 0};
    int speed = 0, dist = 200;
    std::shared_ptr<MoveState> moves;
    uint8_t netId = 0;  // stepInfo running number (+0x146)
  } kingpin_;
  const Model* kingpinModel_ = nullptr;
  void winchMatrix();        // FUN_00538410
  void winchFrame();         // FUN_005385e0: aim from the mouse and the queued clicks (no kingpin out)
  void winchMove(int k, int ms);
  void fireKingpin();        // FUN_00538930
  void kingpinTick();        // FUN_00525550 (single player: no tow target)
  // cockpit display FUN_00532890: docking device out (+0x28C) -> docking camera DAT_00643ca0, winch mode -> winch
  // camera DAT_00643ca4, else the sonar; FUN_0043b350 renders the scene into the display rectangle
  void drawCameraDisplay(uint16_t* fb, bool winch);
  void drawSceneObjects(bool secondary);  // the 3D objects of World::draw (secondary: no state updates)
  std::unique_ptr<Rasterizer> dispRast_;
  std::vector<uint16_t> dispBuf_;
  float harvestHoldMs_ = 0;
  void buildHarvestList();
  int harvestSelectedId() const;    // FUN_004429f0
  int harvestSelectedCode() const;  // FUN_00442a50
  // Sonar
  int sonX_ = 512, sonY_ = 302, sonW_ = 112, sonH_ = 94;  // CABIN\DISPLAY.TX$ "Display 512 302 112 94"
  int sonarRange_ = 25000;                // display object +0x40 (world units to the display edge)
  bool sonarRelief_ = true, sonarCircles_ = true;  // Player +0x27C / +0x280 (both 1 at start, FUN_004bc..)
  std::vector<uint16_t> sonarPix_;        // last rendered picture (sonW_ x sonH_)
  bool miniSonar_ = true;
  std::vector<uint16_t> miniPix_;
  std::vector<SonarText> miniTexts_;
  double miniLast_ = -1e9;
  std::array<int, 4> miniRect_{535, 375, 100, 100};  // where the second view was drawn last
  void drawMiniSonar(uint16_t* fb);
  std::vector<SonarText> sonarTexts_;
  double clockMs_ = 0, sonarLast_ = -1e9;  // game time; picture re-rendered after > 0x200 ms
  int sonarNoise_ = 0;                    // +0x48 artifact disturbance (row wobble)
  uint32_t sonarRng_ = 12345;  // MSVC rand state (FUN_0057a9a9: * 0x343FD + 0x269EC3, >> 16 & 0x7FFF)
  SonarTextRenderer sonarTextRenderer_;
  void renderSonar();
  void drawSonar(uint16_t* fb);
  std::map<std::string, std::unique_ptr<Model>> models_;
  std::map<std::string, uint16_t> texAvg_;
  Rasterizer rast_;
  Camera cam_;
  std::array<bool, KeyCount> keys_{};
  std::string error_;
  int viewRadius_ = 14;                   // cells
  Submarine sub_;
  const Model* subModel_ = nullptr;
  // move groups: own SARAC (docking device), net and package, animals by index; frame time of the last draw
  // (DAT_00640e70) for the endless PermanentMoves
  std::shared_ptr<MoveState> subMoves_ = std::make_shared<MoveState>();
  std::shared_ptr<MoveState> netMoves_, packMoves_;
  std::map<int, std::shared_ptr<MoveState>> animalMoves_;
  const std::vector<std::array<int, 3>>& animalPoints(int animal, const Model& am) const;  // +0x118 / point list
  double lastDrawMs_ = -1;
  int conesDrawn_ = 0;
  bool moverCones_ = true;
  uint32_t frameMs_ = 0;
  std::shared_ptr<MoveState> newMoves(const Model* m);  // state for a model with moves (nullptr otherwise)
  void moveDockingDevice(bool on, int duration);         // FUN_004bef40 / FUN_004b61b0: MovedThings 1..4
  void placePlatformLegs(Instance& in, float x, float z, int dx, int dz);  // FUN_00514e50 / FUN_00515130
  std::unique_ptr<Image> cockpit_;        // CABIN\SARAC_3.CLZ (black = window)
  std::unique_ptr<Image> modeButtons_[5]; // CABIN\BUTTG1..5 (apparatus 1, anchor (10,320) from SARAC_3R)
  std::unique_ptr<Image> proxi_[2];       // CABIN\PROXI1/2 (apparatus 2, anchor (559,439)): warning lamp off / on
  int cockpitMode_ = 1;                   // DAT_00643bdc: 1 Status, 2 Karte, 3 Funk, 4 Info, 5 Ernte
  View view_ = View::Cockpit;
  joy::Raw joyRaw_;                       // last polled joystick values
  bool ffOption_ = false, ffDevice_ = false;  // DAT_0060f2d1 / DAT_0063a7d8
  int ffFlags_ = 0;                       // Player +0x44B: running continuous effects of FUN_004bbd50 & co.
  std::vector<FfCmd> ffCmds_;
  bool teleportArrived_ = false;          // Player +0x3E4
  void ffCmd(uint32_t bit, int mode, int dir = -1) { ffCmds_.push_back({bit, mode, dir}); }
  void ffStopAll() { ffFlags_ = 0; ffCmds_.push_back({0, 0, -1}); }  // FUN_004c4720 -> FUN_0048e160
  void ffTick(bool contact, int speed);   // FUN_004bac10 (smoke end) + FUN_004bbd50 per player tick
  int joyPovPrev_ = -1;                   // DAT_005b6110
  View joyPovSaved_ = View::Cockpit;      // DAT_00635180
  int joyThrottleLast_ = joy::kThrottleUnset;  // DAT_005b6114
  Mixer* mixer_ = nullptr;
  int sndEngine_ = 0, sndBubble_ = 0, sndTurn_ = 0;
  int sndTank_ = 0;            // BLOWTANK / FILLTANK of the climb / sink start (own fade-out, A193)
  bool sndTankClimb_ = false;
  float sndTankVol_ = 0;
  float scratchCooldown_ = 0;
  void playAt(Sfx s, const Vec3& at, float volume);
  // FUN_00459590 with ECX = the player: the Poll (FUN_00459830) positions it at the SARAC only in the outside views
  // (DAT_00634450 3/10/11/12), in the cabin views it stays head-relative. Returns the voice.
  int playOwn(Sfx s, float volume);
  void placeOwnVoice(int h);
  std::vector<int> ownVoices_;
  std::vector<std::pair<int, int>> boatVoices_;  // voice, boat (city * 8 + n)
  void placeBoatVoices();
  // "Ernte alles" (FUN_00535150 start, FUN_00535430 next object, FUN_005355a0 end, FUN_00536850 phases):
  // DAT_00643cf0 phase (1 pull the beam point, 2 hold, 3 done), list DAT_00643b98 (keys), DAT_00643cf8 current
  // object, in_ECX[9..11] beam point, DAT_00643cf4 start of the hold, DAT_006439cc "no space" seen
  struct HarvestAll { int phase = 0; std::vector<long long> list; long long cur = 0; bool hasCur = false;
                      Vec3 point; double start = 0; bool noSpace = false; };
  HarvestAll harvestAll_;
  bool background_ = false;  // inside backgroundTick
  // caught object on its way to the SARAC (DAT_0064ea88, FUN_0054d230 "used ground object"; moved in FUN_00533d40)
  struct Flyer { bool on = false; long long key = 0; const CatalogItem* item = nullptr; const Model* model = nullptr;
                 Vec3 pos; bool carcass = false; Carcass data{}; };
  Flyer flyer_;
  bool mouseWarp_ = false;
  // FUN_00536850 without "Ernte alles" (once per drawn frame from FUN_005327d0): in_ECX[6] lock, [0..2] locked
  // position, [3]/[5] beam coordinates (sideways / forward) at locking, [7]/[8] mouse, +0x54 target (DAT_00643cd8),
  // +0x58 / +0x5C / +0x64 selected box place / torpedo place / outpost platform of the previous frame
  struct BeamLock { bool on = false; Vec3 obj; float lu = 0, lf = 0; int mx = 0, my = 0; bool target = false;
                    bool box = false, torp = false, outpost = false; };
  BeamLock lock_;
  bool beamClick_ = false;
  void updateBeam();
  void beamMouseFromLocal(float u, float f);  // FUN_00536700 -> FUN_00492070
  bool specialDeviceActive() const;           // FUN_004107c0 / FUN_004107f0 / FUN_00410820
  std::string fireWeapon();                   // FUN_004bed00(0)
  bool catchFits(const CatalogItem& item) const;               // FUN_00410310 test (place flag 0)
  void updateFlyer();                                          // FUN_00533d40 0x5340f0..
  void stopHarvestAll(bool report);                            // FUN_005355a0
  bool harvestAllStart();                                      // FUN_00535150
  bool harvestAllNext();                                       // FUN_00535430
  void updateHarvestAll();                                     // FUN_00536850 with DAT_00643cf0 != 0
  void updateCatch();
  float lastListener_[3] = {0, 0, 0};
  float strainCooldown_ = 0;
  int gateCount_ = 0, gateFlips_ = 0;  // gate normals turned outwards (A129 check)
  bool listenerValid_ = false;
  void updateSound(float dt, bool touching);
  struct Spawn {
    const CatalogItem* item;
    const Model* model;
    Vec3 pos;
    float yaw;
    long long key;                        // (cell * 256 + id) * 64 + k, for the "collected" set
    bool decor = false;                   // "Useless" decoration (not harvestable)
    Vec3 dir{0, 0, 1};                    // horizontal facing +0x80 (FUN_00466fa0: (0, 0, 1024))
    bool tilt = true;                     // up +0x8C = ground normal (all but Face)
    bool face = false;                    // FACE_GROUND_OBJECT: turned to the camera before drawing
    bool crawl = false;                   // CrawlingPlane (FUN_005431e0 / FUN_00541fc0)
    int home[2] = {0, 0};                 // +0x134 / +0x138
    bool full = false;                    // own frame (carcass pieces)
    bool unseen = false;                  // CARGO_UNVISIBLE_OBJECT while falling: catchable, not drawn
    Vec3 axSide{1, 0, 0}, axUp{0, 1, 0}, axDir{0, 0, 1};
    int radA = 0, radB = 0, period = 1;   // +0x144 / +0x148 / +0x140
  };
  void crawlPose(Spawn& s, int cell) const;
  bool findSpawn(long long key, Spawn& out) const;
  void startFlyer(const Spawn& s);                             // FUN_0054d230 + FUN_0054cd80
  Instance spawnInstance(const Spawn& s) const;
  void alignToGround(Instance& in) const;
  std::unordered_map<long long, uint32_t> cellSeen_;  // visible cell -> creation clock (FUN_00548ce0)
  bool beamCatchable(const Spawn& s) const;
 public:
  // tests: would an object of this catalogue keyword lying right under the beam point be caught?
  bool debugBeamCatchesKind(const std::string& kind) {
    Vec3 p;
    if (!beamPoint(p)) return false;
    for (const CatalogItem& it : catalog_.items)
      if (it.kind == kind)
        if (const Model* m = model(it.model)) {
          Spawn s{&it, m, p, 0, 0, false};
          return beamCatchable(s);
        }
    return false;
  }
 private:
  void spawnsNear(std::vector<Spawn>& out, int radiusCells, bool withDecor = false, const Vec3* centre = nullptr) const;
 public:
  // tests: facets drawn in the last frame with a texture / in the plain object colour (FUN_00446d70)
  void debugFacetCounts(int& textured, int& plain) const { textured = texFacets_; plain = plainFacets_; }
  int debugCulledFacets() const { return culledFacets_; }
  // tests: placed objects around the sub (decoration, goods)
  void debugSpawnCounts(int radius, int& decor, int& goods) const {
    std::vector<Spawn> sp;
    spawnsNear(sp, radius, true);
    decor = goods = 0;
    for (const Spawn& s : sp) (s.decor ? decor : goods) += 1;
  }
  // tests: the idx-th harvestable object around the own SARAC (spawn key, catalog id, position)
  bool debugSpawn(int radius, int idx, long long& key, int& id, Vec3& pos) const {
    std::vector<Spawn> sp;
    spawnsNear(sp, radius, false);
    int n = 0;
    for (const Spawn& s : sp)
      if (s.item && !s.decor && s.key >= 0 && n++ == idx) { key = s.key; id = s.item->id; pos = s.pos; return true; }
    return false;
  }
  int debugSpawnKind(int radius, const std::string& kind) const {  // tests: placed objects of one catalog kind
    std::vector<Spawn> sp;
    spawnsNear(sp, radius, false);
    int n = 0;
    for (const Spawn& s : sp) n += s.item && !s.decor && s.item->kind == kind;
    return n;
  }
 private:
  mutable int texFacets_ = 0, plainFacets_ = 0, culledFacets_ = 0;
  Catalog catalog_;
  PrizeTable prizes_;  // CITY\RANKS.GX$ prize lines (game/points.h)
  // placement table DAT_00644f80[texture * 256 + id] (FUN_00544520): per ground texture the types with their chance
  struct ZoneEntry { const CatalogItem* item; int weight; bool decor; std::vector<const Model*> variants; };
  std::map<int, std::vector<ZoneEntry>> zoneItems_;
  std::map<const CatalogItem*, const Model*> itemModels_;
  PlacementList combatPlace_;  // TRN\SARACC00.GLP (combat games)
  void addPlaced(const CatalogItem& it, bool decor);
  void sortPlaced();
  std::set<long long> collected_;
  std::vector<int>* cargo_ = nullptr;
  Player* player_ = nullptr;
  bool beam_ = false;
  int mouseX_ = 320, mouseY_ = 240;      // DAT_005c453c / DAT_005c4540 (start: screen centre, FUN_004922c0)
  void updateCamera();
};

}  // namespace sarac
