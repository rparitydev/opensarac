// Mines owned by the server (decision: the server has the authority over mines; **assumption** A216). The
// original sends launched mines to every client (0x2E) and each client checks every terrain mine against its own SARAC
// and all proxies; OpenSARAC moves the mines here with the rules of game/mine_sim.h, checks the contact with every
// submarine, deals the damage (HitsTaken, the layer as the shooter) and tells the clients what to show.
// docs/server.md
#pragma once
#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "game/damage_kind.h"
#include "game/mine_sim.h"

namespace sarac {
struct Terrain;
}

namespace sarac::server {

// War table of the mine's layer (World::setCombatWars from his view): free for all everybody, team combat peace only
// between the layer's team and the lower ones (original quirk); full game: the city war table the clients get with 0x26
// (FUN_00422540 - before, every foreign city counted as friendly; A216). Game types as in combat.h.
inline bool mineLayerAtWar(int gameMode, int ownerCity, int cityA, int cityB,
                           const std::function<bool(int, int)>& fullGameWar) {
  if (cityA < 1 || cityB < 1 || cityA > 6 || cityB > 6) return false;
  if (gameMode == 2) return true;            // kFreeForAll
  if (gameMode != 1) return cityA != cityB && fullGameWar(cityA, cityB);  // not kTeamCombat: full game / demo
  if (cityA == cityB) return false;
  const int higherCity = (cityA > cityB ? cityA : cityB) - 1;
  return higherCity != ownerCity - 1;
}

// what the server knows of a ship class (TRN\PLAYER.GXT and its model): box maxX minX maxY minY maxZ minZ, radius,
// DockingCoord (class), NoisePercent - for the mines and the checks of game/ram_sim.h
struct ShipInfo {
  std::array<int, 6> box{};
  int radius = 0;
  std::array<int, 3> dockingCoord{0, 0, 805};
  int noisePercent = 100;
};

class MineField {
public:
  struct Ship {
    uint16_t station = 0;
    Vec3 pos;
    float yaw = 0, pitch = 0, roll = 0;
    int shipClass = 0;
    int city = 0;
  };
  struct Hit {
    uint16_t victim = 0, owner = 0;
    DamageKind kind = DamageKind::LyingMine;
    int origin = 0, amount = 0;
  };
  struct Gone { uint32_t id = 0; Vec3 pos; bool exploded = true; int damage = 0; };  // damage: of the blast
  struct Entry {
    uint32_t id = 0;
    uint16_t owner = 0;        // station of the layer while logged in, 0 = offline
    uint32_t ownerPlayer = 0;  // the layer's UniqueIndex (persistent)
    int ownerCity = 0;   // the layer's team / home city when laid: perspective of the war table
    MineSim m;
    uint32_t version = 1;  // +1 per change the clients see (position step, settled, terrain mine)
    int chainMs = 0;       // > 0: set off by a blast nearby when it reaches 0 (FUN_00549210 at 400 ms of the blast)
  };
  using AtWar = std::function<bool(int ownerCity, int city, int tag)>;

  MineField();
  ~MineField();
  MineField(MineField&&) noexcept;
  MineField& operator=(MineField&&) noexcept;
  // terrain heights and ship boxes (TRN\PLAYER.GXT models) from the original game data
  bool load(const std::string& gameDir, std::string* err = nullptr);
  bool ready() const { return static_cast<bool>(ground_); }
  // tests: flat ground at height y and one box for every ship class
  void setFlat(float y, const std::array<int, 6>& box, int radius, int mineRadius = 0);
  // the ship class (class 0 for unknown ones), nullptr before load / setFlat
  const ShipInfo* ship(int shipClass) const;

  uint32_t lay(uint16_t owner, int ownerCity, const MineSim& sim, uint32_t ownerPlayer = 0);
  // the player's mines follow him from station to station: login -> attach, logout -> detach (owner 0)
  void attachOwner(uint32_t ownerPlayer, uint16_t station);
  void detachOwner(uint16_t station);
  // persistence (A217): saved mines come back without a station; ids continue after the highest one
  void restore(std::vector<Entry> list);
  uint64_t changes() const { return changes_; }  // +1 per laid / changed / removed mine (save when it moved on)
  void ignite(uint16_t owner);                 // manual detonation: the owner's mines with "manual"
  bool fuse(uint32_t id);                      // set off at the next step (a transport ship touched it)
  void triggerNear(const Vec3& pos, float radius);  // FUN_00549140: a weapon ended there (500 cm)
  // one 20 ms step per call; ships = submarines with a fresh state
  void step(const std::vector<Ship>& ships, const AtWar& atWar);
  std::vector<Hit> takeHits() {
    std::vector<Hit> hits;
    hits.swap(hits_);
    return hits;
  }
  std::vector<Gone> takeGone() {
    std::vector<Gone> gone;
    gone.swap(gone_);
    return gone;
  }
  const std::vector<Entry>& mines() const { return mines_; }
  float groundAt(float x, float z) const { return ground_ ? ground_(x, z) : 0.0f; }

private:
 void explode(size_t index, const std::vector<Ship>& ships);
 const std::array<int, 6>* box(int shipClass, int* radius) const;
 std::function<float(float, float)> ground_;
 std::unique_ptr<Terrain> terrain_;
 std::map<int, ShipInfo> ships_;  // ship class -> box, radius, docking point, noise
 ShipInfo flatShip_{};
 bool flat_ = false;
 int mineRadius_ = 0;  // object\weapon\mine\mine.ob
 std::vector<Entry> mines_;
 uint32_t nextId_ = 1;
 uint64_t changes_ = 0;
 std::vector<Hit> hits_;
 std::vector<Gone> gone_;
};

}  // namespace sarac::server
