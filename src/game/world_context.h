#pragma once
// Shared services of the sea world for its subsystems: the game clock, the text catalog, the HUD message window, the
// sound mixer, the own SARAC with its ship systems and player, the terrain and the placed objects. The world owns all
// of them and hands this context to a subsystem; a subsystem never owns them itself.

#include <memory>
#include <string>
#include <vector>
#include "game/audio.h"
#include "game/remote.h"
#include "game/world_objects.h"

namespace sarac {

struct Catalog;
struct City;
class Submarine;
class ShipSystems;
struct Player;
struct Terrain;

// HUD message window (FUN_0043a880): a new text replaces the pending one; its duration (parameter 3, 3000 ms unless
// given) and the silent flag (parameter 9: no WARNING sound, only the dormant countdown) go with it to the HUD when it
// is popped. A text set without a duration keeps the one still pending.
struct MessageBox {
  std::string text;                         // pending text, empty = none
  int ms = 3000, nextMs = 3000;             // duration of the last popped text / of the pending one
  bool silent = false, nextSilent = false;  // the same for the silent flag
  // hands the pending text to the HUD: its duration and flag become the current ones, the next ones are reset
  std::string pop();
};

// References into the world; valid as long as the world lives. mixer, ship and player are set after construction
// (World::setMixer / setShip / setPlayer), the terrain when the world is loaded: a subsystem reads them when it runs.
struct WorldContext {
  const double& clockMs;  // game time in ms
  const Catalog& catalog;
  MessageBox& messages;
  Mixer* const& mixer;
  Submarine& sub;
  ShipSystems* const& ship;
  Player* const& player;
  const std::unique_ptr<Terrain>& terrain;
  std::vector<SceneObject>& objects;  // placed objects (cities, outposts, refineries, ground objects)
  const std::vector<City>& cities;     // world order (cityName / cityRect take the SEL_CITY number 1..6)
  const std::vector<RemoteSubs::View>& remote;  // the foreign SARACs in sight (their proxies)

  // terrain height at world (x, z) in cm (Terrain::heightAt in cell space); the terrain must be loaded
  float ground(float x, float z) const;
  // FUN_0054f3a0: map square "%c%d%d" of world (x, z), letters without 'I'
  std::string mapSquare(float x, float z) const;
  // SEL_CITY number 1..6 -> city name (empty when unknown) / rectangle DAT_006396fc[sel] in world cm
  std::string cityName(int sel) const;
  bool cityRect(int sel, int& x, int& z, int& w, int& d) const;
  // FUN_00459590: an object sound at its position (the mixer must be set)
  void playAt(Sfx s, const Vec3& at, float volume) const;
};

}  // namespace sarac
