// The cargo space as a list of items, shared by the client and the multiplayer server: the server keeps
// every player's inventory (original: Players.CargoSpace1..4, messages 0x05 "give me" / 0x04 FUN_004a47e0 /
// Net_SendCargoSpace FUN_004ac4d0, 6 bytes per slot from FUN_004109a0) and checks each change of the client with
// these rules. docs/server.md, docs/gameplay/06_cargo.md
#pragma once
#include <string>
#include <vector>

#include "core/catalog.h"
#include "game/shop.h"
#include "game/damage_kind.h"
#include "game/weapon_type.h"

namespace sarac::inv {

// one item at its anchor bay with the per-item attributes of Player (game/shop.h)
struct Item {
  int bay = 0, id = -1, state = 0, fill = -1, ammo = -1, damage = 0, upgrades = 0, packed = 0;
  bool operator==(const Item&) const = default;
};
using Items = std::vector<Item>;

Items itemsOf(const Player& p);  // anchors in bay order

// Puts the items into p's cargo space (p.ship loaded for its class, p.cargo sized): every id known and tradeable as a
// device or good, the shape of its state inside cargo bays (FUN_0040f2f0 footprint), no overlap, the installed state 2
// only for weapon-bay devices with the mask 0x10 at the anchor. false = invalid (p unchanged).
bool apply(Player& p, const Catalog& cat, const Items& items);

// own text form for the database (Players.CargoSpace1, A221): "bay:id:state:fill:ammo:damage:upgrades:packed;" ...
std::string toText(const Items& items);
bool fromText(const std::string& s, Items& out);  // " " / "" = empty (new player, original start value)

// the ship's own parts outside the cargo bays (savegame form, FrontEnd::save): kind 0 = damage of a
// standard device (id unused), 1 = armor plate (id, damage, upgrade bits), 2 = tank / ducts (id, fill, damage). The
// server keeps them (Players.CargoSpace2) to price the dry dock and the shipyard (A258).
struct ShipPart {
  int kind = 0, slot = 0, id = -1, damage = 0, fill = 0, upgrades = 0;
  bool operator==(const ShipPart&) const = default;
};
using Ship = std::vector<ShipPart>;
Ship shipOf(const Player& p);  // devices with damage, then plates, then tanks (slot order)
// Replaces the plates / tanks of p.ship and sets the device damage (devices not listed: repaired). Every slot must
// fit its kind (installArmor / installTank), damage and fill within the part's maximum. false = invalid (p unchanged).
bool applyShip(Player& p, const Catalog& cat, const Ship& ship);
std::string shipText(const Ship& ship);  // "kind:slot:id:damage:fill:upgrades;" ...
bool shipFromText(const std::string& s, Ship& out);

// Sonar artifact (SONAR_ARTIFACT FUN_00407890, World::updateArtifacts): the flag +0x400 ("quiet", status bit 0) needs
// an installed sonar artifact within its lifetime, no installed damper (FUN_00418cc0) and no shot for 60000 ms (+0xC8).
// Energy (+0x380) is not part of the server's view (A221).
bool quietPossible(const Items& items, const Catalog& cat, int msSinceShot);
// an installed artifact of this kind within its lifetime. The effects need no damper (FUN_00407840 param),
// sight like the sonar artifact also 60000 ms without a shot (FUN_004078f0); the damper bit needs the damper itself.
bool artifactInstalled(const Items& items, const Catalog& cat, CatalogItem::Artifact kind);
bool artifactPossible(const Items& items, const Catalog& cat, CatalogItem::Artifact kind, int msSinceShot);
// A215: an installed (state 2) launcher of this ammunition type (0 light, 2 shock, 4 heavy, 6 harpoon,
// 8/10/12 mines, 14 net) - the launch functions FUN_00555790 / FUN_00555ee0 / FUN_00556670 / FUN_00556c00 /
// FUN_00557eb0 belong to the launcher class
// upgradeLevel >= 0: that upgrade (+0x60 bit of the launcher, weapons::hasUpgrade) is applied too
bool launcherInstalled(const Items& items, const Catalog& cat, int ammoType, int upgradeLevel = -1);
// stepInfo type number (vtable +0x60 = +0x20C) -> the ammunition type of the launcher that fires it; -1 = none needed
// (1: light launcher or a refinery torpedo tower FUN_00515a70 of the player)
int launcherAmmoFor(WeaponType netType);
// used time (+0xB8, cargo fill) of the installed sonar artifacts += ms; expired ones are removed (FUN_0040eaa0).
// Returns true if one expired.
bool useSonarArtifacts(Items& items, const Catalog& cat, int ms);
// A287: the same for every installed artifact (World::updateArtifacts FUN_00407840 counts all kinds while
// the SARAC has energy); removed when the used time passes the lifetime by more than graceMs (the client removes it
// at the lifetime itself and reports it). Returns true if one was removed.
bool useArtifacts(Items& items, const Catalog& cat, int ms, int graceMs);

// Artifacts are found, never bought (handbook; shops do not list them): the client's artifacts against the server's
// copy plus the verified pickups since. Each new artifact item takes the highest used time of a known one of its kind
// (used time never goes back); more of a kind than known + picked up -> false. `fixed` = the used times were raised by
// more than slackMs (smaller raises are the two clocks' phase - raised silently).
bool mergeArtifacts(const Items& known, const std::vector<int>& pickedIds, Items& incoming, const Catalog& cat,
                    bool* fixed, int slackMs = 0);

// A259: item conservation. The client's cargo + ship against the server's copy plus the items the server
// granted since (city purchase, pickup, trade, salvage): per catalog id (artifacts excluded, mergeArtifacts) the number
// of objects, the contents of goods and cartridges (fill < 0 = fillMax) and the upgrade bits may not grow. A launcher
// counts its loaded cartridge (ammo, -1 = its built-in +C type) with the launcher's fill and upgrades, so reloading
// (weapons::recharge swaps cartridge and load) keeps the sums; armor plates / tanks of the ship count as objects of
// their item, so moving them between ship and cargo keeps them. Oxygen / power contents are not counted (they refill
// at sea). `why` = the first id that grew.
bool conserved(const Catalog& cat, const Items& known, const Ship& knownShip, const Items& granted,
               const Items& incoming, const Ship& incomingShip, int* why = nullptr);
// A271: damage of cargo items and ship plates / tanks never goes down without the dry dock (Purchase, the
// server sets its copy itself) or a repair artifact: per catalog id (artifacts excluded) the reported damages, sorted,
// each at least the matching one of the server's copy + grants (sorted) - a damage-keeping assignment exists.
// `why` = the first id with a lower damage.
bool damageKept(const Catalog& cat, const Items& known, const Ship& knownShip, const Items& granted,
                const Items& incoming, const Ship& incomingShip, int* why = nullptr);
// A281: the damage part of Player vtable +0x48 (FUN_004bf7b0 -> FUN_00410f60) on p's ship and cargo -
// shared by World::damageShip and the server's damage book. The cargo devices with durability (numbers[1] * 10000, no
// artifacts) take their share like the plates and tanks; multi-cell items copy the anchor's value. Deterministic:
// from a state with at least the same damage on every part the result has at least the same damage on every part.
// klpPad > 0 (server, A281): that many extra shares in the KLP split - the plates / tanks / cargo devices then take a
// lower bound of the damage for a client that holds up to klpPad more KLP objects than p (pickups since the last report)
void applyDamage(Player& p, const Catalog& cat, int amount, int zone, DamageKind kind, int klpPad = 0);
// A275: a beacon (BEACON, FUN_005596c0) keeps the data it was made with - points (+0xA8, cargo damage) and
// home city | expulsion bits << 8 (+0xAC / +0xB0, cargo packed): every reported beacon matches a distinct one of the
// server's copy + grants with the same values (they decide the points of its sale, FUN_004f1320).
bool beaconsKept(const Catalog& cat, const Items& known, const Items& granted, const Items& incoming);

}  // namespace sarac::inv
