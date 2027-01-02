// A World with the hooks the self-test needs to set up and read its inner state. The game itself never uses
// them, so they live here and not in game/world.h; the tests create TestWorld where they create a World.
#pragma once

#include "game/world.h"

namespace sarac {

class TestWorld : public World {
 public:
  using World::World;

  void debugGateNormals(int& count, int& flips) const {
    count = gateCount_;
    flips = gateFlips_;
  }
  int debugDocksWithoutGate() const {  // docking points without their k-th StoreFacet (fallback in dockState)
    int count = 0;
    for (const Instance& in : instances_)
      if (in.hasDock && in.docks.size() > in.gates.size()) count += int(in.docks.size() - in.gates.size());
    return count;
  }
  struct DebugGate {
    int inst, gate, city;
    Vec3 centre, normal;
  };
  std::vector<DebugGate> debugCityGates() const {  // every gate of every city building (not the outposts)
    std::vector<DebugGate> gates;
    for (size_t i = 0; i < instances_.size(); ++i)
      if (instances_[i].outpost < 0)
        for (size_t g = 0; g < instances_[i].gates.size(); ++g)
          gates.push_back(
              {int(i), int(g), instances_[i].city, instances_[i].gates[g].centre, instances_[i].gates[g].normal});
    return gates;
  }
  bool debugInsideModelBox(const Vec3& point, int city) const {  // the model box alone (without the tag 0x88 list)
    for (const Instance& in : instances_) {
      if (in.city != city || !in.model) continue;
      const ObModel& box = in.model->ob;
      const Vec3 local = in.toLocal(Vec3{point.x - in.pos.x, point.y - in.pos.y, point.z - in.pos.z});
      if (local.x >= box.minX && local.x <= box.maxX && local.y >= box.minY && local.y <= box.maxY &&
          local.z >= box.minZ && local.z <= box.maxZ)
        return true;
    }
    return false;
  }
  const Image* debugTexture(const std::string& dir, const std::string& name) { return texture(dir, name); }
  const Image* debugGroundTexture(size_t index) const {
    return index < textures_.size() ? textures_[index].get() : nullptr;
  }
  int debugDockGate() const { return dock_.gate; }

  int debugDockInst() const { return dock_.inst; }

  // tests: SARAC 40 m before the target (heading +z, 3 m above the ground), cabin view, beam aimed at it
  bool debugAimBeam(const Vec3& target) {
    setPose(worldToCellX(target.x), worldToCellZ(target.z - 4000), 300, 0, 0);
    view_ = View::Cockpit;
    return aimBeamAt(target);
  }

  // tests: the sonar copies (SONOPRO, proxy +0x280) of a foreign SARAC: 3 x (x, z) offsets, null without the bit
  const std::array<int, 6>* debugCopyGhosts(uint16_t station) const {
    auto it = copyGhosts_.find(station);
    return it == copyGhosts_.end() ? nullptr : &it->second;
  }
  bool debugForeignDamperNear() const { return foreignDamperNear(); }
  // tests: the radius of a station's net copy (FUN_0052ad30, -1 = no copy) and n copy ticks of 20 ms
  int debugNetCopyRadius(uint16_t station) const;
  void debugTickWeaponCopies(int ticks) {
    for (int i = 0; i < ticks; ++i) updateWeaponCopies();
  }
  // tests: n steps of FUN_0051eb30 for a proxy starting at its pose; a = the angle fields afterwards
  static bool debugTowFollow(Vec3& pos, float& yaw, float& pitch, float& roll, int angles[3], const Vec3& tpos,
                             float tyaw, float tpitch, float troll, int ms, int steps);
  size_t debugRemoteVoices() const { return remoteVoices_.size(); }

  void debugRenderSonar() { renderSonar(); }
  // tests: foreign SARACs drawn on the last sonar picture
  uint16_t debugRemoteSonarColour(const RemoteSubs::View& view) const { return remoteSonarColour(view); }

  // tests: the extending kingpin touches the foreign SARAC idx (FUN_0054a240 -> DAT_00649d38 of type 0x4E22)
  void debugKingpinHit(size_t idx) { kingpinTowHit(idx); }
  void debugSetCooldown(int ms) { tow_.cooldownMs = ms; }
  // tests: the collision branch against a foreign SARAC (index into remoteSubs) as if the test point touched it
  void debugRam(size_t idx, int point) {
    ramContacts_.push_back(ramContact(int(idx), point));
    processRams();
  }

  // tests: a torpedo of the player at `from` towards `dir`
  // netType: the type number +0x20C (3 = the unguided harpoon, FUN_005231f0)
  void debugFireTorpedo(const Vec3& from, const Vec3& dir, int damage, WeaponType netType = WeaponType::LightTorpedo);
  int debugRemoteHitBy(const Vec3& point) const { return remoteHitBy(point, 0); }  // tests: proxy containing p, -1

  float debugAnimalRadius(int animal) const {
    return animalGrid_.radius[size_t(animals_.animals()[size_t(animal)].type)];
  }
  int debugTorpedoAim() const { return torpedoes_.empty() ? -1 : torpedoes_[0].aim; }  // tests: +0x230
  int debugTorpedoes(Vec3* pos = nullptr, int* target = nullptr) const {
    if (!torpedoes_.empty()) {
      if (pos) *pos = torpedoes_[0].pos;
      if (target) *target = torpedoes_[0].target;
    }
    return int(torpedoes_.size());
  }

  // tests: direct hit on platform k of outpost oi (its object, FUN_00533500) / blast of a lying mine at `at`
  void debugHitOutpostPlatform(int oi, int platform, int damage) {
    hitOutposts({}, damage, outpostLinks_.platformInst[size_t(oi)][size_t(platform)], false);
  }
  void debugMineBlast(const Vec3& at, int damage) {
    hitOutposts(at, damage, -1, true);
    hitRefineryTowers(at, damage, -1, true);
  }

  void debugAddLaser(const Vec3& pos, const Vec3& dir) {  // tests: a laser bolt without the gun
    if (!laserModel_) laserModel_ = model("object\\weapon\\laser\\laser.ob");
    lasers_.push_back({pos, dir, 0});
  }
  std::vector<Vec3> debugLightHolders() const {  // tests: positions of the holders of the point-light entries, in order
    std::vector<Vec3> holders;
    for (uint32_t id : lightSlots_) {
      for (const Effect& effect : sprites_.list)
        if (effect.lightId == id) holders.push_back(effect.pos);
      for (const Laser& laser : lasers_)
        if (laser.lightId == id) holders.push_back(laser.pos);
    }
    return holders;
  }
  bool debugLaserLit(size_t index) const {  // tests: the laser holds an entry of the point-light list
    return index < lasers_.size() && lasers_[index].lightId &&
           std::find(lightSlots_.begin(), lightSlots_.end(), lasers_[index].lightId) != lightSlots_.end();
  }

  int debugCarcassDamage(int index) const {
    return index >= 0 && index < int(carcasses_.size()) ? carcasses_[size_t(index)].damage : -1;
  }

  void debugTargeting() { updateTargeting(); }  // tests: FUN_00534690 once

  // tests
  const Image* debugModeButton(int index) const {
    return index >= 0 && index < 5 ? modeButtons_[index].get() : nullptr;
  }

  const int* debugKingpinUp() const { return kingpin_.up; }

  Submarine& debugSub() { return sub_; }  // tests
  void debugEmptyEnergyReserve() { life_.debugEmptyReserve(); }  // tests: energy accumulator at 1.0

  // test helper: flick facets of a model (count), frames / duration of the first, distinct frame images loaded
  int debugFlick(const std::string& file, int* frames, int* ms, int* distinct);

  // FUN_00443280 region colour of the status silhouette
  bool debugInsideObject(const Vec3& point, int moverRadius, int excludeBoat) const {
    return insideObject(point, moverRadius, excludeBoat);
  }

  void debugTransportTick() {  // tests
    clockMs_ += kTickMs;
    updateTransports(kTickSeconds);
  }

  int debugTransportHitBy(const Vec3& point) const { return transportHitBy(point, 0); }  // tests: FUN_004b10c0
  void debugTransportBlast(const Vec3& at, int damage) { areaDamageTransports(at, damage, -1); }  // FUN_00533320
  // tests: FUN_00533320 on the police boats and animals at `at` (no direct target); radii of the SARAC and a police
  // boat; the point of platform k of outpost oi
  void debugAreaBlast(const Vec3& at, int damage) {
    areaDamagePolice(at, damage, nullptr);
    areaDamageAnimals(at, damage, -1);
  }
  float debugSubRadius() const { return subRadius(); }
  float debugPoliceRadius() const { return policeRadius_; }
  Vec3 debugOutpostPartPoint(int oi, int part) const { return outpostPartPoint(oi, part); }
  void debugTransportHit(int index, int points) { damageTransport(size_t(index), points); }  // FUN_00552590
  // tests: a lying (terrain) mine laid now (friend tag from the current home city), then one tick unless tick = false
  void debugLyingMine(const Vec3& pos, int damage, bool smart = false, bool tick = true) {
    Mine mine;
    mine.pos = pos;
    mine.damage = damage;
    mine.fixed = mine.settled = true;
    mine.smart = smart;
    mine.tag = homeSelId_;
    mines_.push_back(mine);
    if (tick) updateMines();
  }
  void debugMineTick() { updateMines(); }
  // tests: the mine model's radius (loaded as when a mine is laid) and the gap of a point to the SARAC's box
  int debugMineRadius() {
    if (!mineModel_) mineModel_ = model("object\\weapon\\mine\\mine.ob");
    return mineModel_ ? mineModel_->ob.radius : -1;
  }
  int debugSubMineGap(const Vec3& point) const { return sub_.mineGap(point); }
  void debugArmedDepthCharge(const Vec3& pos, int damage) {  // tests: an armed depth charge at rest, one mine tick
    Mine mine;
    mine.kind = 2;
    mine.pos = pos;
    mine.damage = damage;
    mine.settled = true;
    mine.timer = 0;
    mines_.push_back(mine);
    updateMines();
  }
  bool debugMineHostile(int tag, int city) const { return mineHostile(tag, city); }
  int debugMineCount() const { return int(mines_.size()); }
  void debugClearMines() { mines_.clear(); }

  // tests: advance only the transport ships (20 ms ticks, game clock included) instead of the whole world
  int debugRunTransports(int maxTicks) {
    int ticks = 0;
    for (; ticks < maxTicks && !transports_.ships.empty(); ++ticks) {
      clockMs_ += kTickMs;
      updateTransports(kTickSeconds);
    }
    return ticks;
  }

  void debugHitRefineryPlace(int ri, int place, int damage) {  // tests: direct hit on the place object (FUN_00533500)
    hitRefineryTowers({}, damage, refineryLinks_.placeInst[size_t(ri)][size_t(place)], false);
  }

  std::vector<Vec3> debugEffectPositions(int size, int frameMs) const {  // tests
    std::vector<Vec3> positions;
    for (const Effect& effect : sprites_.list)
      if (effect.size == size && effect.frameMs == frameMs) positions.push_back(effect.pos);
    return positions;
  }
  // one sprite effect as the tests see it
  struct EffectDebug {
    int emit;
    int op;
    int size;
    int frameMs;
    float y;
    int animSize;
  };
  std::vector<EffectDebug> debugEffects() const {
    std::vector<EffectDebug> effects;
    for (const Effect& effect : sprites_.list)
      effects.push_back({int(effect.emit), effect.op, effect.size, effect.frameMs, effect.pos.y,
                         effect.anim ? effect.anim->size : 0});
    return effects;
  }

  // tests: a guided police torpedo (FUN_00470040) from `from` towards the SARAC
  void debugPoliceTorpedo(const Vec3& from) {
    Torpedo torpedo;
    torpedo.model = model("object\\weapon\\torpedo\\heavy.ob");
    const Vec3 toSub = sub_.pos - from;
    const float distance = std::sqrt(toSub.x * toSub.x + toSub.y * toSub.y + toSub.z * toSub.z);
    torpedo.dir = distance > 0 ? toSub * (1.0f / distance) : Vec3{0, 0, 1};
    torpedo.pos = from;
    torpedo.range = 35000;
    torpedo.maxSpeed = 6000;
    torpedo.damage = 100;
    torpedo.speed = 1000;
    torpedo.police = 0;
    torpedoes_.push_back(torpedo);
  }
  // tests: the flight of torpedo i (nullptr: none)
  const torpedo_sim::Flight* debugTorpedoFlight(size_t index) const {
    return index < torpedoes_.size() ? &torpedoes_[index] : nullptr;
  }
  // tests: a guided tower torpedo (FUN_005251f0, class 0x2717, +0x224 = the SARAC) from `from`
  void debugTowerTorpedo(const Vec3& from) {
    debugPoliceTorpedo(from);
    torpedoes_.back().police = -1;
    torpedoes_.back().tower = 0;
    torpedoes_.back().towerGuided = true;
    torpedoes_.back().ageMs = 1000;  // past the hold at the platform
  }

  // tests: every decoy ends now (as on hitting an object, FUN_0052c590 -> FUN_005330f0); the sprites stay
  void debugEndBursts() {
    while (!bursts_.empty()) endBurst(bursts_.front().id);
  }

  // tests: lasers in flight, of them aimed at foreign SARACs (only to be seen)
  int debugLasers() const { return int(lasers_.size()); }
  int debugVisualLasers() const {
    int count = 0;
    for (const Laser& laser : lasers_) count += laser.visual;
    return count;
  }

  void debugHitPolice(int boat, int amount) {
    if (boat >= 0 && boat < int(police_.boats().size())) hitPolice(police_.boats()[size_t(boat)], amount, true);
  }

  int debugPoliceGate(int city) const {  // tests: mode of gate 0 that opens for city's new boats (-1 none)
    const int gi = city >= 0 && city < 4 ? policeGateInst_[size_t(city)] : -1;
    return gi < 0 ? -1 : instances_[size_t(gi)].gates[0].mode;
  }
  int debugEffectCount() const { return int(sprites_.list.size()); }

  bool debugBoxes() const { return debugBoxes_; }

  int debugStartPlace() const { return debugStartPlace_; }

  bool debugCloaked() const { return artFlags_.sight && artFlags_.sonar; }

  void debugAdvanceWall(long long seconds) { wallOffsetS_ += seconds; }
  // tests: the wall clock stands at the given seconds
  void debugFreezeWall(long long seconds) {
    wallFrozen_ = true;
    wallOffsetS_ = seconds;
  }

  int debugSparkMs() const { return trails_.sparks.ms; }
  int debugSmokers() const { return int(trails_.smokers.size()); }  // tests: other objects smoking

  size_t debugLinesQueued() const { return debugLines_.size(); }
  void debugDamageShip(int amount, int zone, DamageKind kind = DamageKind::Collision) {
    damageShip(amount, zone, kind);
  }

  const std::vector<Laser>& debugLaserList() const { return lasers_; }  // tests: the lasers in flight

  std::pair<bool, Vec3> debugOutpostBuildingUp(int index) const {
    if (index < 0 || index >= int(outpostLinks_.buildingInst.size())) return {false, {}};
    const Instance& in = instances_[size_t(outpostLinks_.buildingInst[size_t(index)])];
    return {in.full, in.ay};
  }

  void debugAdvanceClock(double ms) { clockMs_ += ms; }  // tests

  int debugPieces(int* landed = nullptr) const {
    if (landed) {
      *landed = 0;
      for (const Piece& piece : pieces_) *landed += piece.landed;
    }
    return int(pieces_.size());
  }

  int debugBleeds() const { return int(bleeds_.size()); }
  void debugStartBleed(int animal, int delayMs, const Vec3& at) { startBleed(animal, delayMs, at); }
  void debugHitAnimal(int index, int amount, const Vec3& at) { hitAnimal(index, amount, at); }  // tests
  void debugAddBleed(int animal, int point) { bleeds_.push_back(startBleedAt(animal, uint32_t(clockMs_), 0, point)); }

  // tests: the stored places of a school in a net (empty if not in one)
  std::vector<std::array<float, 2>> debugNetted(int animal) const {
    for (const NettedSchool& school : netted_)
      if (school.animal == animal) return school.local;
    return {};
  }

  Vec3 debugNetPos() const { return net_ ? net_->pos : Vec3{}; }
  Vec3 debugNetDir() const { return net_ ? net_->dir : Vec3{}; }

  // tests: would an object of this catalogue keyword lying right under the beam point be caught?
  bool debugBeamCatchesKind(const std::string& kind) {
    Vec3 point;
    if (!beamPoint(point)) return false;
    for (const CatalogItem& it : catalog_.items)
      if (it.kind == kind)
        if (const Model* itemModel = model(it.model)) {
          Spawn spawn{&it, itemModel, point, 0, 0, false};
          return beamCatchable(spawn);
        }
    return false;
  }

  // tests: facets drawn in the last frame with a texture / in the plain object colour (FUN_00446d70)
  void debugFacetCounts(int& textured, int& plain) const {
    textured = texFacets_;
    plain = plainFacets_;
  }
  int debugCulledFacets() const { return culledFacets_; }
  // tests: placed objects around the sub (decoration, goods)
  void debugSpawnCounts(int radius, int& decor, int& goods) const {
    std::vector<Spawn> sp;
    spawnsNear(sp, radius, true);
    decor = goods = 0;
    for (const Spawn& spawn : sp) (spawn.decor ? decor : goods) += 1;
  }
  // tests: the idx-th harvestable object around the own SARAC (spawn key, catalog id, position)
  bool debugSpawn(int radius, int idx, long long& key, int& id, Vec3& pos) const {
    std::vector<Spawn> sp;
    spawnsNear(sp, radius, false);
    int count = 0;
    for (const Spawn& spawn : sp)
      if (spawn.item && !spawn.decor && spawn.key >= 0 && count++ == idx) {
        key = spawn.key;
        id = spawn.item->id;
        pos = spawn.pos;
        return true;
      }
    return false;
  }
  int debugSpawnKind(int radius, const std::string& kind) const {  // tests: placed objects of one catalog kind
    std::vector<Spawn> sp;
    spawnsNear(sp, radius, false);
    int count = 0;
    for (const Spawn& spawn : sp) count += spawn.item && !spawn.decor && spawn.item->kind == kind;
    return count;
  }
};

}  // namespace sarac
