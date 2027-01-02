// Session messages of the OpenSARAC protocol (login, time). Encoding in message.h, rules in
// docs/protocol.md. Decoders return nullopt for anything malformed (wrong type, missing or extra bytes).
#pragma once
#include <array>
#include <optional>
#include <string>

#include "game/animal_message.h"
#include "game/damage_kind.h"
#include "game/transport_message.h"
#include "game/weapon_type.h"
#include "net/auth.h"
#include "net/device_key.h"
#include "net/message.h"

namespace sarac::net {

constexpr size_t kMaxNameLen = 31;  // original: 32-byte name fields including the terminator

struct Hello {
  uint32_t magic = kProtocolMagic;
  uint16_t version = kProtocolVersion;
  std::string name;
  uint8_t gameMode = 0;  // values of the original game-type table (sgames: 0 demo, 1 team combat, 2 free for all, 10.. full)
  // v40: the arena / game instance 1..10 (CODENAME.DLG field 20 FUN_004c5cd0, DAT_005ddce0; Game_StartMode
  // FUN_00475350 joins "FreeForAll_%i" / "TeamCombat_%i" / "MainGame_%i") - the server serves exactly one
  uint8_t arena = 1;
};
// v52 (own, A303): the exchange between Hello and Welcome, see net/auth.h
struct AuthChallenge {
  bool newAccount = false;  // nobody has set a password for this name yet
  auth::Salt salt{};
  uint32_t iterations = 0;
  auth::Key serverNonce{};
  uint32_t newIterations = 0;  // v54 (A310): the rounds of a password changed with this login
  // v56 (A313): the name has device keys - a key login may answer; the server's X25519 value of this login
  bool keyLogin = false;
  auth::PublicKey serverEph{};
};
struct AuthReply {
  bool newAccount = false;    // must match the challenge
  auth::Key clientNonce{};    // the server's proof in Welcome answers it
  auth::Key proof{};          // known name: the proof; new account: the stored key
  auth::Key serverKey{};      // new account only, else zero
  // v54 (own, A310): a known name may set a new password with the proof of the old one - its salt and keys
  // (AuthChallenge::newIterations rounds); taken only together with a valid proof
  bool change = false;
  auth::Salt newSalt{};
  auth::Key newStoredKey{}, newServerKey{};
  // v56 (A313): a key login instead of the password proof (proof, server key and change unused): the client's X25519
  // value, the device key and its signature of auth::keyTranscript
  bool keyLogin = false;
  auth::PublicKey clientEph{}, device{};
  auth::Signature signature{};
};
// v56 (own, A313): client -> server after a password login: register the device key with the account
struct KeyAdd {
  auth::PublicKey device{};
};
struct Welcome {
  uint16_t station = 0;  // 1-based like the original stations
  int64_t serverTime = 0;
  bool newPlayer = false;
  // v40: the record's counters for a known player (login answer -> FUN_004a2380: +0x29 kills -> +0x3D2,
  // +0x27 downed -> +0x3D0, +0x2B crashes -> +0x3D4)
  uint16_t kills = 0, downed = 0, crashes = 0;
  auth::Key serverProof{};  // v52: the server knows the account too
  bool passwordChanged = false;  // v54: the new password of AuthReply::change is stored
};
struct Reject {
  RejectReason reason = RejectReason::BadMessage;
  std::string text;
};
// RejectReason::Version: the text names the server's protocol and program version, since 1.0.0 as
// "protocol version N (OpenSARAC x.y.z)", since 1.0.2 followed by "; download: <url>" (own, A306). Old clients show the
// text as it is; newer ones read it to say who has to update.
struct VersionReject {
  int protocol = 0;      // the server's kProtocolVersion
  std::string program;   // its OpenSARAC version
  std::string download;  // the server's download page (empty: none named, or not a plain https address)
};
std::string versionRejectText(int protocol, const std::string& program, const std::string& downloadUrl);
std::optional<VersionReject> parseVersionReject(const std::string& text);
struct TimeRequest { int64_t clientTime = 0; };
struct TimeReply { int64_t clientTime = 0, serverTime = 0; };

// A moving weapon in the state report (original stepInfo entry, Net_StatusAddWeapon FUN_004ab140: type, running
// number, position, packed direction; OpenSARAC adds the speeds for the receivers' dead reckoning, A215).
struct WeaponEntry {
  WeaponType type = WeaponType::None;
  uint8_t id = 0;    // 1..63
  int32_t pos[3]{};
  int16_t yaw = 0, pitch = 0;  // direction, angle * 32768 / pi
  uint16_t speed = 0, maxSpeed = 0;  // cm/s
  int16_t roll = 0;  // v44: the side row +0x98 turned about the direction (World::rowsFromRoll)
  bool operator==(const WeaponEntry&) const = default;
};
constexpr size_t kMaxWeaponEntries = 12;  // original: "Too many weapons in stepInfo packet"
bool validWeaponType(WeaponType type);

// The kingpin of the winch (original stepInfo entry 0xFF, FUN_004ab220): no position (the receivers hang it at the
// owner), tow target station, speed, cable distance and the rows forward / side (1024 long). OpenSARAC sends it as an
// optional part of the state instead of one of the 12 entries (own layout).
struct KingpinEntry {
  uint8_t id = 0;       // 1..63
  uint16_t target = 0;  // station of the tow target, 0 = none
  int16_t speed = 0;    // cm/s, -1000..1000
  uint16_t dist = 0;    // cm
  int16_t fwd[3]{}, side[3]{};
  bool operator==(const KingpinEntry&) const = default;
};

// State of one submarine as other players see it. World units cm; the world wraps in x and z after kWorldSize.
// A police boat attacking the reporting player (original stepInfo entry type 0x40, Maat_NetStepInfo FUN_00470ba0 ->
// FUN_004ab360: byte 1 boat | city << 3, 12 byte position, packed direction, 32-bit time) -> the others place the boat
// there and let it chase the reporter (Net_RecvStatusOther FUN_004a28a0 -> FUN_00470b50)
struct PoliceEscort {
  uint8_t city = 0, boat = 0;  // city 1..4 (SEL_CITY), boat 0..7
  int32_t pos[3]{};
  int16_t dir[3]{};  // 1024 long
  int64_t time = 0;  // network time
  bool operator==(const PoliceEscort&) const = default;
};
constexpr size_t kMaxEscorts = 8;

struct SubState {
  // Teleported: jump allowed (teleporter, respawn). Net_BuildOwnStatus FUN_004ab440 byte +0x12: bit 0 +0x400 (sonar
  // artifact: Quiet), bit 6 +0x28C (DockDevice), bit 7 +0x388 (Capsule); byte +0x10 bits 0..6 = throttle +0x15C + 10
  // (OpenSARAC: Throttle = throttle != 0, all the tow checks need, proxy +0x15C in FUN_00521e30)
  // Jammer: byte +0x14 bit 7 = DAT_00603b60 != 0 (own jammer running, caller 0x5343ce) -> proxy +0x2C0 (FUN_004a2580),
  // server station +0x45 bit 7 (the original server)
  // FUN_004ab440, docs/protocol.md "Zustandsbits": byte +0x12 bit 1 +0x404 (Sight, TARNUNG), bit 2
  // +0x408 (Copy, SONOPRO), bit 3 +0x414 (Shield), bit 4 +0x418 (Blind, ANTISON), bit 5 +0x41C (Chaff, DUEPPEL);
  // +7 bit 28 damper active (FUN_00418cc0); byte +0x14 bit 5 engine running (+0x19C), bit 6 turning (+0x1A8);
  // byte +0x13 bits 4..7 outpost gun flags per city (+0x17C..+0x188, FUN_004c39f0) -> Gun1 << (city - 1)
  enum Flag : uint32_t { Teleported = 1u << 0, Quiet = 1u << 1, DockDevice = 1u << 2, Capsule = 1u << 3,
                         Throttle = 1u << 4, Jammer = 1u << 5, Sight = 1u << 6, Copy = 1u << 7, Shield = 1u << 8,
                         Blind = 1u << 9, Chaff = 1u << 10, Damper = 1u << 11, Engine = 1u << 12, Turning = 1u << 13,
                         Silent = 1u << 14, Relief = 1u << 15,  // v48: +0x270, FUN_004be720
                         Gun1 = 1u << 16, Gun2 = 1u << 17, Gun3 = 1u << 18, Gun4 = 1u << 19,
                         // v50 (own): the autopilot is on (+0x30C) - it stops in front of objects and
                         // takes no ground damage (FUN_004c0fb0, FUN_004b66a0), the server's crash check skips it
                         Autopilot = 1u << 20 };
  static constexpr uint32_t kArtifactFlags = Quiet | Sight | Copy | Shield | Blind | Chaff | Damper;
  static constexpr uint32_t kGunFlags = Gun1 | Gun2 | Gun3 | Gun4;
  static constexpr uint32_t kKnownFlags = Teleported | Quiet | DockDevice | Capsule | Throttle | Jammer | Sight | Copy |
                                          Shield | Blind | Chaff | Damper | Engine | Turning | Silent | Relief |
                                          kGunFlags | Autopilot;
  int64_t netTime = 0;  // network time of the report (ClockSync::serverTime)
  int32_t pos[3]{};
  int16_t yaw = 0, pitch = 0, roll = 0;  // angle * 32768 / pi
  int16_t vel[3]{};                      // cm/s
  uint8_t shipType = 0;
  uint32_t flags = 0;
  uint16_t towedBy = 0;  // station towing this submarine, 0 = none
  uint8_t noise = 0;     // Player +0x178 (Net_BuildOwnStatus byte +0x11): how far the others' sonar hears it
  uint8_t remain = 100;  // +7 bits 20..26: 100 - FUN_00415a60 (fill % of device type 0x14), proxy +0x2C4
  // v47 (A286): the throttle Player +0x15C (-10..100; the original sends it in byte +0x10 bits 0..6 as
  // value + 10) and the light mode +0x210 (1 full, 2 half, 3 marker, 4 none = silent running; 0 unknown) - the
  // server's life support needs them
  int8_t throttlePct = 0;
  uint8_t light = 0;
  std::vector<WeaponEntry> weapons;  // at most kMaxWeaponEntries
  std::optional<KingpinEntry> kingpin;
  std::vector<PoliceEscort> escorts;  // at most kMaxEscorts (OpenSARAC: a part of its own, not in the 12 entries)
  bool operator==(const SubState&) const = default;
};
constexpr int32_t kWorldSize = 0x400000;  // original: 0x400000 units per axis
int16_t packAngle(float rad);
float unpackAngle(int16_t packed);

struct Sighting {
  uint16_t station = 0;
  SubState state;
};
struct Sightings { std::vector<Sighting> subs; };
constexpr size_t kMaxSightings = 11;  // original: at most 11 stations per answer

std::vector<uint8_t> encode(const SubState& msg);
std::vector<uint8_t> encode(const Sightings& msg);
std::vector<uint8_t> encodeCorrection(const SubState& msg);
std::optional<SubState> decodeSubState(const std::vector<uint8_t>& data);
std::optional<Sightings> decodeSightings(const std::vector<uint8_t>& data);
std::optional<SubState> decodeCorrection(const std::vector<uint8_t>& data);

// Original 0x0F (FUN_004ac130, relayed to all): one of the sender's weapons ended at pos; the receivers let their copy
// explode there (FUN_004a3290). station: 0 from the client, the sender's station when relayed by the server.
struct WeaponEnded {
  uint16_t station = 0;
  WeaponType type = WeaponType::None;
  uint8_t id = 0;
  int32_t pos[3]{};
  bool operator==(const WeaponEnded&) const = default;
};
std::vector<uint8_t> encode(const WeaponEnded& msg);
std::optional<WeaponEnded> decodeWeaponEnded(const std::vector<uint8_t>& data);

// Mines (A216): the server owns them. The client reports a launch; the server moves the mine, checks the
// contact with every submarine and deals the damage (HitsTaken with the layer as the shooter).
enum MineFlag : uint8_t { MineManual = 1, MineSmart = 2, MineStealth = 4, MineFixed = 8, MineSettled = 16, MineArmed = 32 };
struct MineLay {
  uint8_t kind = 0;  // 0 combat, 1 floating, 2 depth charge
  int32_t pos[3]{};
  int16_t yaw = 0;   // launch direction
  uint16_t hspeed = 0;
  uint8_t damage = 0;
  uint8_t flags = 0;  // MineManual / MineSmart / MineStealth
  bool operator==(const MineLay&) const = default;
};
struct MineInfo {
  uint32_t id = 0;
  uint16_t owner = 0;
  uint8_t kind = 0;
  int32_t pos[3]{};
  uint8_t flags = 0;
  bool operator==(const MineInfo&) const = default;
};
struct MineList { std::vector<MineInfo> mines; };
constexpr size_t kMaxMineInfos = 40;
struct MineGone {
  uint32_t id = 0;
  int32_t pos[3]{};
  bool exploded = true;
  bool operator==(const MineGone&) const = default;
};
std::vector<uint8_t> encode(const MineLay& msg);
std::optional<MineLay> decodeMineLay(const std::vector<uint8_t>& data);
std::vector<uint8_t> encodeMineIgnite();

// Docking to another player (Player_DockToPlayer FUN_004c0330 -> 0x1C FUN_004ac420, answer 0x1D FUN_004ac480, undocking
// 0xB8 FUN_004ae570). station: the receiver from the client, the sender when relayed by the server. The request carries
// the receiver's new position and its rows +0x80 (forward) and +0x8C (up), 1024 long.
struct DockRequest {
  uint16_t station = 0;
  int32_t pos[3]{};
  int16_t fwd[3]{}, up[3]{};
  bool operator==(const DockRequest&) const = default;
};
struct DockAccept { uint16_t station = 0; };
struct DockRelease { uint16_t station = 0; };
std::vector<uint8_t> encode(const DockRequest& msg);
std::vector<uint8_t> encode(const DockAccept& msg);
std::vector<uint8_t> encode(const DockRelease& msg);
std::optional<DockRequest> decodeDockRequest(const std::vector<uint8_t>& data);
std::optional<DockAccept> decodeDockAccept(const std::vector<uint8_t>& data);
std::optional<DockRelease> decodeDockRelease(const std::vector<uint8_t>& data);
// Winch tow: the kingpin hooked another SARAC -> 0xA7 (FUN_004adf20) to it; it answers 0xA8 accepted
// (FUN_004adf40) or 0xA9 refused (FUN_004adf60); the tower unhooks with 0x2D (FUN_004ac8c0, to all). station: the
// receiver from the client, the sender when relayed by the server.
struct TowRequest { uint16_t station = 0; };
struct TowAnswer { uint16_t station = 0; bool accept = false; };
struct TowRelease { uint16_t station = 0; };
std::vector<uint8_t> encode(const TowRequest& msg);
std::vector<uint8_t> encode(const TowAnswer& msg);
std::vector<uint8_t> encode(const TowRelease& msg);
std::optional<TowRequest> decodeTowRequest(const std::vector<uint8_t>& data);
std::optional<TowAnswer> decodeTowAnswer(const std::vector<uint8_t>& data);
std::optional<TowRelease> decodeTowRelease(const std::vector<uint8_t>& data);
// Inventory: the server keeps it (original Players.CargoSpace1..4 and Account, 0x05 / 0x04). One entry per
// item at its anchor bay (game/inventory.h); from the server it replaces the client's cargo, from the client it is
// checked against the server's copy (server/inventory_check).
struct CargoItem {
  uint8_t bay = 0, state = 0;
  int16_t id = -1, ammo = -1;
  int32_t fill = -1, damage = 0, packed = 0;
  uint16_t upgrades = 0;
  bool operator==(const CargoItem&) const = default;
};
// the ship's parts (inv::ShipPart: kind 0 device damage, 1 plate, 2 tank)
struct ShipPartEntry {
  uint8_t kind = 0, slot = 0;
  int16_t id = -1;
  int32_t damage = 0, fill = 0;
  uint8_t upgrades = 0;
  bool operator==(const ShipPartEntry&) const = default;
};
constexpr size_t kMaxShipParts = 64;
struct CargoState {
  int32_t credits = 0;
  uint8_t shipClass = 0;
  std::vector<CargoItem> items;
  bool hasShip = false;  // the server has no ship parts yet (first report of an older record): the client keeps its own
  std::vector<ShipPartEntry> ship;
  uint32_t hitsApplied = 0;  // v45, A281: client -> server, the last HitsTaken::seq applied (0 from the server)
  bool operator==(const CargoState&) const = default;
};
constexpr size_t kMaxCargoItems = 96;  // more than the largest cargo space has bays (66)
// key >= 0: a spawn object (the server knows it from the terrain); key < 0 (A259): a salvage object / carcass
// of the client's world (dropped goods, meat) with its catalog id
struct Pickup { int64_t key = 0; int16_t item = -1; };
std::vector<uint8_t> encode(const CargoState& msg);
std::optional<CargoState> decodeCargoState(const std::vector<uint8_t>& data);
std::vector<uint8_t> encodeCargoRequest();
std::vector<uint8_t> encode(const KeyAdd& msg);
std::optional<KeyAdd> decodeKeyAdd(const std::vector<uint8_t>& data);
// Best list (the original server): the ten players online with the most points, the asker left out; per
// entry the values of the original server (name, rank, PLAYER +0x2C / +0x30 / +0x34 = downed / kills / crashes, points)
struct ScoreEntry { std::string name; uint8_t rank = 0; uint16_t kills = 0, downed = 0, crashes = 0; int32_t points = 0; };
struct ScoreList { std::vector<ScoreEntry> entries; };
std::vector<uint8_t> encodeScoresRequest();
// Radio (the original server): slot <= 5, text 1..255 bytes (cp1252)
struct ChatChannel { uint8_t slot = 0; uint16_t channel = 0; };
struct ChatSay { uint16_t channel = 0; std::string text; };
struct ChatRelay { uint16_t channel = 0, station = 0; std::string name, text; };
struct ChatFind { std::string name; };
struct ChatFound { uint16_t station = 0; };
struct ChatNotFound { uint8_t busy = 0; };
// station: client -> server the receiver, server -> client the sender (the original server)
struct ChatPrivate { uint16_t station = 0; uint8_t kind = 0; uint16_t room = 0; std::string name; };
struct ChatMember { uint16_t station = 0; uint8_t joined = 0; std::string name; };
std::vector<uint8_t> encode(const ChatPrivate& msg);
std::vector<uint8_t> encode(const ChatMember& msg);
std::optional<ChatPrivate> decodeChatPrivate(const std::vector<uint8_t>& data);
std::optional<ChatMember> decodeChatMember(const std::vector<uint8_t>& data);
// original 0x93 {u16 packets, name, subject (0x40)} then 0x94 {u8 lines, u16 bytes, (u16 len, text)...} every 500 ms
// (FUN_0041f720 / FUN_0041f780); OpenSARAC: one reliable message with the reported station (A239)
// Trade (original 0x2F..0x34, game/trade.h): station = partner (to the server) / sender (from the server); kind 0 offer
// item, 1 offer credits, 2 withdrawn, 3 give item, 4 give credits, 5 answer (1 taken, 2 no room, 4 credits taken,
// 8 too late); amount = credits; item for kinds 0 / 3
struct Trade { uint16_t station = 0; uint8_t kind = 0, answer = 0; int32_t amount = 0; CargoItem item; };
std::vector<uint8_t> encode(const Trade& msg);
std::optional<Trade> decodeTrade(const std::vector<uint8_t>& data);

// City prices (original 0x1E / 0x1F): city = SEL_CITY 1..6; buy = what the city pays (CITY +0x310, client table
// [2..5]), sell = what it charges (+0x314, [7..10]) for the components oxygen, power, compound, food
struct CityPricesRequest { uint8_t city = 0; };
struct CityPrices { uint8_t city = 0; std::array<int32_t, 4> buy{}, sell{}; };
std::vector<uint8_t> encode(const CityPricesRequest& msg);
std::optional<CityPricesRequest> decodeCityPricesRequest(const std::vector<uint8_t>& data);
std::vector<uint8_t> encode(const CityPrices& msg);
std::optional<CityPrices> decodeCityPrices(const std::vector<uint8_t>& data);
// Original 0x20 (Net_SendCityTrade FUN_004ac610, 0x18 bytes, 0x1C with an outpost): byte 3 = sold (bit 0) + docked
// outpost (Player +0x3CD = outpost + 1) << 4, byte 4 city, 4 x 32-bit component amounts, byte ware, 16-bit amount, 32-bit price. Own form: kind 0 bought,
// 1 sold, 2 refilled; slot = cargo bay of the item (-1 = ship slot: plate / tank), fill and ammo of the item as the
// client had it before the trade (sold / refilled) so the server can find it in its copy.
struct CityTrade {
  uint8_t kind = 0, city = 0, outpost = 0;  // outpost: 0 = in a city, 1..12 = docked at outpost - 1
  std::array<int32_t, 4> parts{};
  int16_t item = -1, slot = -1, ammo = -1;
  int32_t fill = -1, amount = 0, price = 0;
};
std::vector<uint8_t> encode(const CityTrade& msg);
std::optional<CityTrade> decodeCityTrade(const std::vector<uint8_t>& data);
// Original 0x72 (the original server, 0x0D bytes: byte 3 ware, byte 4 city 1-based,
// 32-bit amount still wanted, 32-bit price per 100 units) and 0x74 (byte 3 ware, byte 4 city: fulfilled / ended).
// Own form: one message, done = 1 for 0x74 (amount / price 0).
struct CityMission {
  uint8_t city = 0, item = 0, done = 0;
  int32_t amount = 0, price = 0;
};
std::vector<uint8_t> encode(const CityMission& msg);
std::optional<CityMission> decodeCityMission(const std::vector<uint8_t>& data);
// Original 0x92 (7 bytes: 32-bit hours from byte 3). OpenSARAC: the server counts the time at sea itself (A249).
struct SalaryRequest { uint32_t hours = 0; };
// Original 0x90 (byte 3 event 0..0x1E, bit 7 = expelled from the home city; 16-bit index) and 0x91 (32-bit score).
struct ScoreEvent { uint8_t event = 0; bool expel = false; uint16_t index = 0; };
std::vector<uint8_t> encode(const ScoreEvent& msg);
std::optional<ScoreEvent> decodeScoreEvent(const std::vector<uint8_t>& data);
struct Score { int32_t score = 0; };
// Original 0x4F (launch: byte 3 refinery, 4 level, 5 platform) and 0x51
// (arrival: byte 5 unit damage, 6 platform, 0x0C city); refusals 0x50 / 0x52 to the sender. Own form (A251): stage 0 =
// launch, 1 = arrival; place = index in the refinery's place list (REFINERY.TX$); refused = the server's answer to the
// sender. The unit's damage is the server's (the item taken from its inventory at the launch), not the client's.
struct RefineryBox { uint8_t refinery = 0, place = 0, level = 0, stage = 0; bool refused = false; };
std::vector<uint8_t> encode(const RefineryBox& msg);
std::optional<RefineryBox> decodeRefineryBox(const std::vector<uint8_t>& data);
// Original 0x53 (byte 3 refinery, 4 platform, 5 damage <= 130).
struct RefineryDamage { uint8_t refinery = 0, place = 0, damage = 0; };
std::vector<uint8_t> encode(const RefineryDamage& msg);
std::optional<RefineryDamage> decodeRefineryDamage(const std::vector<uint8_t>& data);
// Original 0x4B (per receiver: byte 4 bit 7 = his own, byte 5 bit 7 = a city's / bit 6 = no
// city, five units {level, damage, time}, owner name) and 0x54 (a unit's damage / destruction). Own form: owner 0 free,
// 1 the receiver's, 2 another player's, 3 a city's; city = the owner's home city / the owning city; every place of the
// refinery with level, damage points and its age in seconds (the client sets placedS = now - age).
struct RefineryState {
  uint8_t refinery = 0, owner = 0, city = 0;
  std::string name;
  int32_t account = 0;  // +0x68 refinery account, only to the owner (0x48 / 0x5E), else 0
  uint8_t autoTransport = 0;  // +0x5C automatic transport (0x7D), only to the owner
  struct Place { uint8_t level = 0; uint32_t damage = 0, ageS = 0; };  // damage: RefineryPlace::damage
  std::vector<Place> places;
  std::string refName;  // REFINERY +0x37: the name given by an owner (0x7C), empty = the name of REFINERY.TX$
};
std::vector<uint8_t> encode(const RefineryState& msg);
// Original 0x26 (the original server, war by supremacy): from byte 3
// six rows of six bytes, row i = CITY(i) +0x31.. = war of city i with the cities 1..6 (client: city +0x168..).
struct WarFlags { std::array<std::array<uint8_t, 6>, 6> war{}; };
// Original 0x5B (byte 3 refinery, 32-bit signed change of the account from byte 4;
// answer to the sender: 0x5B with the new total, refusal 0x5C with the change). Own form: kind 0 = request (amount =
// change), 1 = done (amount = new total), 2 = refused (amount = the change).
struct RefineryAccount { uint8_t refinery = 0, kind = 0; int32_t amount = 0; };
std::vector<uint8_t> encode(const RefineryAccount& msg);
// Original 0x64 / 0x66 (FUN_004ad0f0 / FUN_004ad120: byte 3 refinery, byte 4 box / platform; echo to the sender and
// all around, refusal 0x65 / 0x67). Own form: the place index of RefineryState, kind 0 request / 1 done / 2 refused.
struct RefineryRepair { uint8_t refinery = 0, place = 0, kind = 0; };
std::vector<uint8_t> encode(const RefineryRepair& msg);
std::optional<RefineryRepair> decodeRefineryRepair(const std::vector<uint8_t>& data);
// Original 0x80 FUN_004ad4e0 (the original server: byte 3 refinery, 4 city; answer 0x4E to all
// around = RefineryState here) and 0x7D FUN_004ad4b0 (the original server: byte 4 on/off).
// action 0 = sale to the home city, 1 = automatic transport (value 0/1), 2 = automatic production (0x89 FUN_004ad820,
// the original server +0x280)
struct RefineryOwnerAction { uint8_t refinery = 0, action = 0, value = 0; };
std::vector<uint8_t> encode(const RefineryOwnerAction& msg);
std::optional<RefineryOwnerAction> decodeRefineryOwnerAction(const std::vector<uint8_t>& data);
// Original 0x61 FUN_004ad060 (text from byte 4, at most 255 characters; the original server -> 
// the original server with the server's player name and time)
struct RefineryPost { uint8_t refinery = 0; std::string text; };
std::vector<uint8_t> encode(const RefineryPost& msg);
std::optional<RefineryPost> decodeRefineryPost(const std::vector<uint8_t>& data);
// Original 0x62 FUN_004ad0b0 (request) / 0x63 (the original server: entries u16 length, u8 name length, u32
// time, name, text; byte 4 bit 7 = last). Own form: the whole mailbox at once (at most 50 lines); request = no lines.
struct RefineryMailbox {
  uint8_t refinery = 0;
  bool request = false;
  struct Line { int64_t time = 0; std::string name, text; };
  std::vector<Line> lines;
};
std::vector<uint8_t> encode(const RefineryMailbox& msg);
std::optional<RefineryMailbox> decodeRefineryMailbox(const std::vector<uint8_t>& data);
// Original 0x97 FUN_004adb20 (byte 3 refinery, 4 packets, subject from 5, 64 characters) + 0x96 FUN_004adac0 (the
// marked lines; server the original server). Own form: subject and the times of the marked lines; the server takes the
// lines from its own mailbox (no forged lines).
struct RefineryReport { uint8_t refinery = 0; std::string subject; std::vector<int64_t> times; };
std::vector<uint8_t> encode(const RefineryReport& msg);
std::optional<RefineryReport> decodeRefineryReport(const std::vector<uint8_t>& data);
// Original 0x79 FUN_004ad2b0 (byte 3 refinery, 4 = 1 docked / 0 left; the original server: four visitors +0x5E,
// on arrival 0x5E and 0x86 to the visitor)
struct RefineryVisit { uint8_t refinery = 0, in = 0; };
std::vector<uint8_t> encode(const RefineryVisit& msg);
std::optional<RefineryVisit> decodeRefineryVisit(const std::vector<uint8_t>& data);
// Original 0x5E (the original server: byte 3 refinery, int32 account +0x68, 4 x int32 regulators +0x6C, int32
// stock total +0x7C) to the visitors. Own: plus whether a city owns the refinery (no account / regulators then).
// A factory order / produced piece (the original server +0x28 queue, +0x1D8 store: item, count, upgrade mask)
struct FactoryEntry {
  int item = 0, count = 0, mask = 0;
  bool operator==(const FactoryEntry&) const = default;
};
struct RefinerySellInfo {
  uint8_t refinery = 0, cityOwned = 0;
  int32_t account = 0, total = 0;
  int16_t regulators[4] = {0, 0, 0, 0};
  std::vector<FactoryEntry> produced;  // 0x86 (the original server): the pieces for sale
};
std::vector<uint8_t> encode(const RefinerySellInfo& msg);
std::optional<RefinerySellInfo> decodeRefinerySellInfo(const std::vector<uint8_t>& data);
// Original 0x5D FUN_004acf00 (4 x int32 from byte 4; the original server: stored at +0x6C, 0x5E to the
// visitors). Own: -100..999 % like the hub buttons (FUN_004faa50)
struct RefineryRegulators { uint8_t refinery = 0; int16_t regulators[4] = {0, 0, 0, 0}; };
std::vector<uint8_t> encode(const RefineryRegulators& msg);
std::optional<RefineryRegulators> decodeRefineryRegulators(const std::vector<uint8_t>& data);
// Original 0x77 FUN_004ad220 (byte 3 refinery, 4 goods kind +0x34, u16 amount (bit 15 / 14 flags), int32 payment) and
// 0x76 FUN_004ad280 (byte 3 refinery, 4 kind, u16 amount). Own form: the action on the cargo - the server repeats it on
// its copy of the cargo with the client's functions (reftrade::put / get / fill / sellToRefinery), so amount and
// payment come from the server. op 0 put (owner, 204), 1 get (owner, 203, item + field), 2 fill (owner, 205), 3 sell
// (customer, 204): 4 produce (owner, factory, then 0x85 FUN_004ad680), 5 take a piece of the store (owner,
// FUN_0050b0a0 -> 0x87 FUN_004ad7c0, item = store index, field), 6 buy a piece (customer FUN_0050c9c0 -> 0x87)
struct RefineryGoods { uint8_t refinery = 0, op = 0, bay = 0, all = 0; uint16_t item = 0; int16_t field = -1; };
std::vector<uint8_t> encode(const RefineryGoods& msg);
std::optional<RefineryGoods> decodeRefineryGoods(const std::vector<uint8_t>& data);
// Original 0x4C (request) / 0x4D (the original server: count, then per kind u8 + u16 units), at login 0x48
// the original server (account, regulators, units, towers, stock) per own refinery and 0x49 (count). Own form: total,
// regulators and the goods (catalogue id, units); request = nothing else
struct RefineryStock {
  uint8_t refinery = 0;
  bool request = false;
  int32_t total = 0;
  int16_t regulators[4] = {0, 0, 0, 0};
  std::vector<std::pair<int, int>> goods;
  // the factory for the owner (0x84 / 0x82 echo): automatic production +0x280, leftover points +0x284..,
  // queue and store
  uint8_t autoProduction = 0;
  int32_t points[4] = {0, 0, 0, 0};
  std::vector<FactoryEntry> queue, produced;
};
std::vector<uint8_t> encode(const RefineryStock& msg);
std::optional<RefineryStock> decodeRefineryStock(const std::vector<uint8_t>& data);
// Original 0x82 FUN_004ad530 (count, then per order item, count, mask, u16; the original server,
// only the owner +0x0C): the whole queue
struct RefineryQueue { uint8_t refinery = 0; std::vector<FactoryEntry> orders; };
std::vector<uint8_t> encode(const RefineryQueue& msg);
std::optional<RefineryQueue> decodeRefineryQueue(const std::vector<uint8_t>& data);
// Original 0x88 (the original server: byte 3 -> player +0x238, Players.UpgradeLicense; FUN_00516560 sets the six
// licences DAT_00643920 from the bits)
// + the city where the licences are bought (SEL_CITY 1..6, 0 = only the server's answer); the server takes
// the price (FrontEnd::licencePrice, A258)
struct UpgradeLicence { uint8_t bits = 0, city = 0; };
// own: an action that costs credits, priced and done by the server on its copy of the cargo and the ship
// (the client sends the state before the action as CargoState first). Kinds: 1 dry dock repair (slot), 2 repair all,
// 3 upgrade (slot, level), 4 shipyard (class in level), 5 teleporter (x, z, height in level). city = SEL_CITY of the dock
struct Purchase {
  uint8_t kind = 0, city = 0;
  int16_t slot = -1;
  int32_t level = 0, x = 0, z = 0;
};
std::vector<uint8_t> encode(const Purchase& msg);
std::optional<Purchase> decodePurchase(const std::vector<uint8_t>& data);
// Original 0x25 kind 1 (FUN_004ac6e0: int32 amount, name 0x20 of the receiver; the original server) and 0x24 (unknown
// name, FUN_004efb10). Own form: client -> server {amount, name}; server -> client result 0 sent (the sender's account
// -= amount, name = receiver), 1 received (name = sender), 2 unknown name (0x24)
// Transport ships (the original server_TRANSPORT). Client -> server, kind:
// 0 call (0x6D FUN_004ad1a0: refinery, city 1..4), 1 way time (0x6F FUN_004ad1d0: id, value = ms, the answer to 0x6E),
// 2 hit (0x6B FUN_004ad170: id, value = damage points), 3 mine (0x99 FUN_004adbe0: id, mine = the server mine),
// 4 arrived in the city (0x7A FUN_004ad2e0: id, only the owner's client), 5 send me all ships (0x68 FUN_004ad150).
struct TransportReport {
  TransportReportKind kind = TransportReportKind::Call;
  uint16_t id = 0;
  uint8_t refinery = 0, city = 0;
  int32_t value = 0;
  uint32_t mine = 0;
};
std::vector<uint8_t> encode(const TransportReport& msg);
std::optional<TransportReport> decodeTransportReport(const std::vector<uint8_t>& data);
// Server -> client, kind: 0 started (0x6A), 1 listed (0x69), 2 way time wanted (0x6E: only id), 3 attacked (0x9F: only
// id), 4 destroyed (0x6C: only id), 5 destroyed by the receiver (0x78: id and the cargo it drops). Flags like the
// original byte 9: 0x20 automatic, 0x40 the receiver owns it, 0x80 a city's refinery. ageMs = time since the start
// (own: the original sends the server's start time).
struct TransportInfo {
  TransportInfoKind kind = TransportInfoKind::Started;
  uint16_t id = 0;
  uint8_t refinery = 0, city = 0, flags = 0;
  uint32_t ageMs = 0;
  std::string name;  // the owner (+0x229)
  std::vector<std::pair<int, int>> goods;  // kind 5: catalogue id, units (0x78: byte id, 16-bit units)
};
std::vector<uint8_t> encode(const TransportInfo& msg);
std::optional<TransportInfo> decodeTransportInfo(const std::vector<uint8_t>& data);
struct MoneyTransfer {
  uint8_t result = 0;
  int32_t amount = 0;
  std::string name;
};
std::vector<uint8_t> encode(const MoneyTransfer& msg);
std::optional<MoneyTransfer> decodeMoneyTransfer(const std::vector<uint8_t>& data);
std::vector<uint8_t> encode(const UpgradeLicence& msg);
std::optional<UpgradeLicence> decodeUpgradeLicence(const std::vector<uint8_t>& data);
// Original 0x9C FUN_004adc80 -> FUN_004ae9a0 (VECTOR3 position, two packed rows FUN_00576097, time, name 0x1E;
// stored by the server), 0x9D FUN_004adce0 (name), 0x9E (the player's cameras at the login). Own form: Player::Camera (position, yaw / pitch, the three rows), kind 0 set /
// 1 delete (name only) / 2 the whole list
struct CameraEntry {
  std::string name;
  int32_t x = 0, y = 0, z = 0;
  int16_t yaw = 0, pitch = 0;  // degrees x 100
  int16_t rows[9] = {0, 0, 1024, 0, 1024, 0, 1024, 0, 0};  // forward, up, side (1024 long)
  int64_t time = 0;  // lTime (set by the server)
  bool operator==(const CameraEntry& other) const;
};
struct Camera { uint8_t kind = 0; std::vector<CameraEntry> cameras; };
std::vector<uint8_t> encode(const Camera& msg);
std::optional<Camera> decodeCamera(const std::vector<uint8_t>& data);
// Original 0x8E (byte 3 refinery): FUN_004a88a0 refinery +0x160 = now, Radio_RefreshNews
struct RefineryAlarm { uint8_t refinery = 0; };
std::vector<uint8_t> encode(const RefineryAlarm& msg);
std::optional<RefineryAlarm> decodeRefineryAlarm(const std::vector<uint8_t>& data);
std::optional<RefineryAccount> decodeRefineryAccount(const std::vector<uint8_t>& data);
std::vector<uint8_t> encode(const WarFlags& msg);
std::optional<WarFlags> decodeWarFlags(const std::vector<uint8_t>& data);
std::optional<RefineryState> decodeRefineryState(const std::vector<uint8_t>& data);
std::vector<uint8_t> encode(const Score& msg);
std::optional<Score> decodeScore(const std::vector<uint8_t>& data);
std::vector<uint8_t> encode(const SalaryRequest& msg);
std::optional<SalaryRequest> decodeSalaryRequest(const std::vector<uint8_t>& data);
// Original 0x25 (byte 3 kind, 32-bit amount; kind 5 = salary) and 0xA5 (the original server: byte 3 type of the
// MoneyTransactions row, 32-bit amount, 32-bit time, name). Own form: source = 0x25 or 0xA5, kind = byte 3.
struct Money {
  uint8_t source = 0x25, kind = 0;
  int32_t amount = 0;
  int64_t time = 0;
  std::string name;
};
std::vector<uint8_t> encode(const Money& msg);
// Torpedo towers. Original 0x5F FUN_004ad020 from the victim's client (Refinery_SeaTick FUN_00518d50:
// byte 3 refinery, 4 tower number 0..3, int32 packed direction FUN_00576097; the original server: 36 shots
// per tower, 3 s apart, 0x5F to all with the shooter, refused 0x60). Own (A261): the server decides who is shot and
// sends this to every station; place = index in REFINERY.TX$, upgrades = the tower's level mask (platform +0x50: bit 2
// range 40000 / speed 9000, bit 4 guided, bit 5 damage 45), last = the last shot (the tower is gone afterwards).
struct TowerFire { uint8_t refinery = 0, place = 0; uint16_t target = 0; uint8_t upgrades = 0, last = 0; };
std::vector<uint8_t> encode(const TowerFire& msg);
std::optional<TowerFire> decodeTowerFire(const std::vector<uint8_t>& data);
// 0x8D FUN_004ad8a0 (Net_SendDestroyed, cause 0x11 with a foreign player's refinery): byte 3 refinery; the server gives
// the owner his points (the original server) and sends it to him (FUN_004a8890: kills + 1).
struct TowerKill { uint8_t refinery = 0; uint16_t victim = 0; };
std::vector<uint8_t> encode(const TowerKill& msg);
// own (A291): environment damage the client applied to its own SARAC at once (World::takeEnvHits) - the
// server books it on its copy (inv::applyDamage) and delivers a hit it is sure of that nobody reported. source 1 =
// tower torpedo (ref = refinery); kind = damage type (0x11), zone = face, amount = damage points
struct EnvHit {
  uint8_t source = 0, ref = 0;
  DamageKind kind = DamageKind::Silent;
  uint8_t zone = 0, amount = 0;
};
std::vector<uint8_t> encode(const EnvHit& msg);
std::optional<EnvHit> decodeEnvHit(const std::vector<uint8_t>& data);
// own (A293): the server runs the boats attacking a station and decides their shots (FUN_0046fe20 /
// FUN_0046ff50 of the client); the attacked client takes the pose and launches the torpedo (World::policeFire)
struct PoliceFire {
  uint8_t city = 0, boat = 0;  // 1..4, 0..7
  uint16_t target = 0;
  int32_t pos[3]{};            // net position (wrapWorld)
  int16_t dir[3]{};            // 1024 long
  bool operator==(const PoliceFire&) const = default;
};
std::vector<uint8_t> encode(const PoliceFire& msg);
std::optional<PoliceFire> decodePoliceFire(const std::vector<uint8_t>& data);
std::optional<TowerKill> decodeTowerKill(const std::vector<uint8_t>& data);
// 0x7C FUN_004ad480 (byte 3 refinery, name 32 bytes) / 0xA3 to the sender (byte 3: 0 done, 1 name in use, 2 not the
// owner; FUN_004a8e30 -> camera dialog event 0x17). result: request 0, answer 0 / 1 / 2. The new name goes to all
// with RefineryState.refName.
struct RefineryName { uint8_t refinery = 0, result = 0; std::string name; };
std::vector<uint8_t> encode(const RefineryName& msg);
std::optional<RefineryName> decodeRefineryName(const std::vector<uint8_t>& data);
// 0x83 FUN_004ad600 (byte 3 refinery, six 24-bit prices from byte 4) -> REFINERY +0x394, to the visitors 0x83
// (FUN_004a82e0 -> refinery +0x148): price per level unit of the upgrades of a made piece (FUN_0042a040)
struct RefineryUpgradePrices { uint8_t refinery = 0; std::array<int32_t, 6> prices{}; };
std::vector<uint8_t> encode(const RefineryUpgradePrices& msg);
std::optional<RefineryUpgradePrices> decodeRefineryUpgradePrices(const std::vector<uint8_t>& data);
constexpr int32_t kMaxUpgradePrice = 0xFFFFFF;
// ---- outposts (A262) ----
// 0x40 (FUN_004acc70: byte 3 outpost; never sent by the client) asks, 0x41 (GiveMeShortInfo / start information,
// 0x126 bytes -> FUN_004a5b70): byte 3 outpost, 4 owner, 5 home city, then per platform 0x24 bytes {box city, damage,
// player city, rank, name 32}. Own form: request = true carries the outpost only.
struct OutpostPlatformInfo {
  uint8_t box = 0, damage = 0, playerCity = 0, rank = 0;
  std::string name;
  bool operator==(const OutpostPlatformInfo&) const = default;
};
struct OutpostInfo {
  uint8_t outpost = 0;
  bool request = false;
  uint8_t owner = 0, home = 0;
  std::vector<OutpostPlatformInfo> platforms;  // at most 8
};
constexpr size_t kOutpostPlatforms = 8;
std::vector<uint8_t> encode(const OutpostInfo& msg);
std::optional<OutpostInfo> decodeOutpostInfo(const std::vector<uint8_t>& data);
// 0x42 (FUN_004acc90 from FUN_005121f0, 0x1A bytes: byte 3 outpost, 4 city, 5 platform, start 3 x 32 bit, two packed
// direction rows) - the server sends it to all (the launcher's client then fires FUN_005120e0, the others fly a copy
// FUN_004a5c00) or 0x43 to the launcher; 0x44 (FUN_004accf0 from FUN_0051d8c0, 0x29 bytes: byte 3 outpost, 4 city, 5
// damage, 6 platform; the server adds 7 player city, 8 rank, 9.. name) to all or 0x45 to the setter. Own form: stage 0
// launch / 1 set, refused, station = the launcher / setter (server), dir = heading (1024 long).
struct OutpostBox {
  uint8_t outpost = 0, platform = 0, city = 0, stage = 0;
  bool refused = false;
  uint8_t damage = 0;
  uint16_t station = 0;
  std::array<int32_t, 3> pos{};
  std::array<int16_t, 3> dir{};
  uint8_t playerCity = 0, rank = 0;
  std::string name;
};
std::vector<uint8_t> encode(const OutpostBox& msg);
std::optional<OutpostBox> decodeOutpostBox(const std::vector<uint8_t>& data);
// 0x46 (FUN_004acd30 from FUN_0051bce0: byte 3 outpost, 4 platform, 5 damage <= 0x82) and 0x70 (to all: byte 5 the
// new damage, 0xFF destroyed - by the receiver when it comes from his station -, FUN_004a7a20). Own form: shooter =
// the station whose hit destroyed it (0x70), destroyed instead of 0xFF.
struct OutpostDamage { uint8_t outpost = 0, platform = 0, damage = 0; bool destroyed = false; uint16_t shooter = 0; };
std::vector<uint8_t> encode(const OutpostDamage& msg);
std::optional<OutpostDamage> decodeOutpostDamage(const std::vector<uint8_t>& data);
// 0x73 / 0x75 (the original server: byte 3 outpost, 4 city) -> FUN_004a7b10 / FUN_004a7b70
struct OutpostMission { uint8_t outpost = 0, city = 0; bool start = false; };
std::vector<uint8_t> encode(const OutpostMission& msg);
std::optional<OutpostMission> decodeOutpostMission(const std::vector<uint8_t>& data);
// 0x8F (byte 3 outpost) -> FUN_004a89f0 (+0x70 = now)
struct OutpostAlarm { uint8_t outpost = 0; };
std::vector<uint8_t> encode(const OutpostAlarm& msg);
std::optional<OutpostAlarm> decodeOutpostAlarm(const std::vector<uint8_t>& data);
// 0x7B (the original server: byte 3 outpost, 4 platform, 5 city, 6 rank of the box's player)
struct OutpostPlayer { uint8_t outpost = 0, platform = 0, city = 0, rank = 0; };
std::vector<uint8_t> encode(const OutpostPlayer& msg);
std::optional<OutpostPlayer> decodeOutpostPlayer(const std::vector<uint8_t>& data);  // 24 bits on the wire of the original
// Police boats (MAAT, A263). 0x27 (FUN_004ac740: byte 3 city, 4 boat) / 0x9A (FUN_004adc50: byte 3 city,
// 4 mask of boats): the server sends the stored state (0x28 / 0x9B) and makes the asker an observer of these boats.
// Own form: one message with the mask (0x27 = one bit).
struct PoliceRequest { uint8_t city = 0, mask = 0; };
std::vector<uint8_t> encode(const PoliceRequest& msg);
std::optional<PoliceRequest> decodePoliceRequest(const std::vector<uint8_t>& data);
// MAAT_RECORD (CITY +0x378 + 0x20 n): +0 target station, +4 position, +0x10 packed direction, +0x14 time, +0x18 state,
// +0x1A damage. 0x28 (0x1B bytes: byte 3 boat | city << 3, target 16 bit, position, direction, time, state) and 0x9B
// (byte 3 mask, 0x17 bytes per boat, the states at the end) -> FUN_004a4c90 / FUN_004a8aa0; 0x29 / 0x2A (0x1A bytes,
// FUN_004ac770 / FUN_004ac7d0 from FUN_0046e320 / FUN_00491a20; station = the attacked player) -> FUN_004a4e60 /
// FUN_004a4fc0. Own form: kind 0 state (0x28 / 0x9B one per boat), 1 attack started, 2 attack ended; dir 1024 long.
struct PoliceBoatState {
  uint8_t kind = 0, city = 0, boat = 0, state = 0;
  uint16_t target = 0;  // station attacked (0x29: the sender, set by the server)
  int32_t pos[3]{};
  int16_t dir[3]{};
  int64_t time = 0;     // network time (MAAT_RECORD +0x14)
  bool operator==(const PoliceBoatState&) const = default;
};
std::vector<uint8_t> encode(const PoliceBoatState& msg);
std::optional<PoliceBoatState> decodePoliceBoatState(const std::vector<uint8_t>& data);
struct PoliceLeave { uint8_t city = 0, boat = 0; };  // 0x2B (byte 3 boat | city << 3)
std::vector<uint8_t> encode(const PoliceLeave& msg);
std::optional<PoliceLeave> decodePoliceLeave(const std::vector<uint8_t>& data);
// 0x39 (byte 3 boat | city << 3, byte 4 damage <= 0x82) / 0x98 (+ byte 4 damage <= 0x2D, the mine 5..10). Own form for
// the mine: the server's mine id and the band of FUN_00533320 (0 full, 1 a quarter, 2 an eighth) - the server knows
// the blast's damage
struct PoliceDamage { uint8_t city = 0, boat = 0, damage = 0; bool mine = false; uint8_t band = 0; uint32_t mineId = 0; };
std::vector<uint8_t> encode(const PoliceDamage& msg);
std::optional<PoliceDamage> decodePoliceDamage(const std::vector<uint8_t>& data);
// 0x3A (byte 3 boat | city << 3 | 0x80 for a mine, 32-bit time; station = the shooter) -> FUN_004a5030
struct PoliceDestroyed { uint8_t city = 0, boat = 0; bool mine = false; uint16_t shooter = 0; int64_t time = 0; };
std::vector<uint8_t> encode(const PoliceDestroyed& msg);
std::optional<PoliceDestroyed> decodePoliceDestroyed(const std::vector<uint8_t>& data);
// Animals (A264). The server is the referee per animal (table 12 bytes: time, attacking station, killed).
// 0x12 (FUN_004ac170: animal 16 bit, station 16 bit) asks; the server grants (0x12 back to the asker and to all ->
// FUN_004a4090) or refuses (0x22 -> FUN_004a4140); 0x14 (FUN_004ac1a0) ends (-> FUN_004a4210); 0x95 (FUN_004ada90:
// + 32-bit start time +0x52) a secondary attack (-> FUN_004a8a20). Own form: kind 0 ask, 1 granted, 2 refused, 3 ended,
// 4 secondary; time = network time (secondary: the attack start)
// v46, A283: ask (0) and secondary attack (4) carry the animal's position / direction on the asker's screen
// (the start of the chase the server referees); 5 (own, client -> server only): the chase on the attacked SARAC started
// at time with this pose (after the grant); the end (3) carries reason 1 = the collision with the SARAC
struct AnimalAttack {
  AnimalAttackKind kind = AnimalAttackKind::Ask;
  uint16_t animal = 0, station = 0;
  int64_t time = 0;
  int32_t pos[3]{};
  int16_t dir[3]{};
  uint8_t reason = 0;
  bool operator==(const AnimalAttack&) const = default;
};
std::vector<uint8_t> encode(const AnimalAttack& msg);
std::optional<AnimalAttack> decodeAnimalAttack(const std::vector<uint8_t>& data);
// 0x13 (FUN_004ac1d0 -> FUN_004ae660, 0x1F bytes: animal, station, 32-bit time, position +0xB (bit 31 of +0xF =
// shredded), direction and up packed (FUN_00576097)) -> FUN_004a4180 -> FUN_00481970 (dead at the time, the drawn
// object at the position with these rows). Own form: rows 1024 long
struct AnimalKilled {
  uint16_t animal = 0, station = 0;
  int64_t time = 0;
  int32_t pos[3]{};
  int16_t dir[3]{}, up[3]{};
  bool shredded = false;
  bool operator==(const AnimalKilled&) const = default;
};
std::vector<uint8_t> encode(const AnimalKilled& msg);
std::optional<AnimalKilled> decodeAnimalKilled(const std::vector<uint8_t>& data);
// 0x35 (FUN_004acb80: animal, model point 16 bit -> FUN_004a5a10 -> FUN_00481830 bleeding), 0x2C (FUN_004ac890:
// animal, station -> FUN_004a50a0: the school follows that station's net, state 7), 0xBB (FUN_004ae600: animal, 32-bit
// time -> FUN_004aa710: vtable +0x44 flee from that time). Own form: kind 0 bleed (value = point), 1 net, 2 flee
struct AnimalEvent {
  AnimalEventKind kind = AnimalEventKind::Bleed;
  uint16_t animal = 0, station = 0, value = 0;
  int64_t time = 0;
  bool operator==(const AnimalEvent&) const = default;
};
std::vector<uint8_t> encode(const AnimalEvent& msg);
std::optional<AnimalEvent> decodeAnimalEvent(const std::vector<uint8_t>& data);
// 0x37 (FUN_004acbf0: 32-bit first animal id of the square, FUN_00483290; on a change of the player's square) /
// 0x38 (first id, 32-bit server time, 30 x 16 bit seconds since the kill, 0 = alive -> FUN_004a5a50: vtable +0x30(time
// - s * 1000) and no carcass). Own form: age 0 = alive (a kill this second counts as 1)
constexpr int kAnimalsPerSquare = 30;
struct AnimalSquare { uint16_t first = 0; };
std::vector<uint8_t> encode(const AnimalSquare& msg);
std::optional<AnimalSquare> decodeAnimalSquare(const std::vector<uint8_t>& data);
struct AnimalSquareInfo {
  uint16_t first = 0;
  int64_t time = 0;
  std::array<uint16_t, kAnimalsPerSquare> ages{};
  bool operator==(const AnimalSquareInfo&) const = default;
};
std::vector<uint8_t> encode(const AnimalSquareInfo& msg);
std::optional<AnimalSquareInfo> decodeAnimalSquareInfo(const std::vector<uint8_t>& data);
// Terrain cells (A265). The original server keeps per cell of 4096 cm the changes of the cell objects
// (class, count delta, extra; after the class's restore time) from 0x18
// (FUN_004ac320: 24-bit cell, class, delta, 2 bytes) and sends the changes of the 61 cells around a position as 0x19
// (FUN_004a4280 -> FUN_0054d300), asked by 0x36 (FUN_004acbb0: position) or every 2.5 s with the coordinates. Own
// form: the seabed objects taken (their spawn keys, World::spawnsNear) - the taking comes with Pickup; TerrainCells
// with area = 1 answers a request (every key of the area, the others there are back), area = 0 tells one just taken
// (own: the original waits for the next 0x19)
struct TerrainCellsRequest { int32_t pos[3]{}; };
std::vector<uint8_t> encode(const TerrainCellsRequest& msg);
std::optional<TerrainCellsRequest> decodeTerrainCellsRequest(const std::vector<uint8_t>& data);
constexpr size_t kMaxTerrainKeys = 2000;
struct TerrainCells {
  bool area = false;
  int32_t cx = 0, cz = 0;  // centre cell (area)
  uint8_t radius = 0;      // |dx| + |dz| <= radius (area)
  std::vector<int64_t> keys;
  bool operator==(const TerrainCells&) const = default;
};
std::vector<uint8_t> encode(const TerrainCells& msg);
std::optional<TerrainCells> decodeTerrainCells(const std::vector<uint8_t>& data);
// 0x81 (FUN_004ad510 from FUN_005592e0: byte 3 = chance % -> FUN_004a8150: rising expl.bi at the proxy + 300,
// FUN_00533800), 0x8A (FUN_004ad850 from FUN_00558fb0: byte 3 = low byte of R -> FUN_004a8820 -> FUN_00533850: smoke
// within that of the proxy, not the own SARAC), 0xB0 (FUN_004ae0a0 from FUN_00559f30: byte 3 = range / 100 ->
// FUN_004a9160: at sea within the range the own installed artefacts are destroyed, sparks FUN_00535790). Own form:
// kind 0 / 1 / 2, value = chance / R / range in cm computed by the server
struct WeaponEffect { uint8_t kind = 0; uint16_t station = 0, value = 0; bool operator==(const WeaponEffect&) const = default; };
std::vector<uint8_t> encode(const WeaponEffect& msg);
std::optional<WeaponEffect> decodeWeaponEffect(const std::vector<uint8_t>& data);
// 0x21 (FUN_004ac690: byte 3 place (city 0..5, >= 6 outpost - 6), 4 object, 5 gate -> FUN_004a4950 -> FUN_005349b0:
// the gate's animation). Own form: the world instance and its gate (the same world on every client)
struct DockFlight { uint16_t station = 0, inst = 0; uint8_t gate = 0; bool operator==(const DockFlight&) const = default; };
std::vector<uint8_t> encode(const DockFlight& msg);
std::optional<DockFlight> decodeDockFlight(const std::vector<uint8_t>& data);
// 0x3D (FUN_004acc40 from Main 0x47248a when leaving a city online: byte 3 = city +0x3CC; DAT_005c6014 = -1, the
// client waits) -> the original server: every other SARAC not destroyed inside the city's area, 35 positions per
// 0x3E (byte 3 city, 4 count, 12 bytes each; FUN_004c0ca0 marks the gates within 3 x radius busy), then 0x3F (byte 3
// city, 16 bit count; FUN_004a5b10 checks it, FUN_004c0e10 picks a random free gate). Own form: the city selection
// id (1..6), last = 0x3F with the total and (v53, own: A307) the gate the server chose with the client's rule (world
// instance and gate, kNoGate: none - the client then picks one itself)
struct CitySaracsRequest { uint8_t city = 0; };
std::vector<uint8_t> encode(const CitySaracsRequest& msg);
std::optional<CitySaracsRequest> decodeCitySaracsRequest(const std::vector<uint8_t>& data);
constexpr size_t kMaxCitySaracs = 35;
struct CitySaracs {
  uint8_t city = 0;
  bool last = false;
  uint16_t total = 0;  // last: all positions sent
  static constexpr uint16_t kNoGate = 0xFFFF;
  uint16_t inst = kNoGate;  // last: the gate to leave through
  uint8_t gate = 0;
  std::vector<std::array<int32_t, 3>> pos;
  bool operator==(const CitySaracs&) const = default;
};
std::vector<uint8_t> encode(const CitySaracs& msg);
std::optional<CitySaracs> decodeCitySaracs(const std::vector<uint8_t>& data);
// 0x8C: the end of the original server (FUN_004a8880: DAT_006427f4 = 1; Main 0x47602f waits for it)
std::vector<uint8_t> encodeStartInfoDone();
// 0xAE (FUN_004ae000 -> FUN_004aea50, 0x23 bytes, from the light / shock / heavy launch FUN_00555790 & co. when the
// launcher has the guidance upgrade 4 and the locked target is a foreign SARAC 0x4E22): byte 3 = type | 0x80 stealth
// (+0x148), position, direction, model number, target station, start time; every receiver makes a copy
// (FUN_004a9040 -> FUN_00529b90, held 1000 ms at the shooter, then guided at the receiver if it is the target, +0x244;
// warning bits 1 / 2 via vtable +0x98 / +0x9C). Own form: station (server -> client: the shooter), stepInfo type /
// running number of the torpedo (the copy from SubState.weapons), target station, stealth, position, direction (1024)
struct LauncherShot {
  uint16_t station = 0, target = 0;
  WeaponType type = WeaponType::LightTorpedo;
  uint8_t id = 0;
  bool stealth = false;
  std::array<int32_t, 3> pos{};
  std::array<int16_t, 3> dir{};
  bool operator==(const LauncherShot&) const = default;
};
std::vector<uint8_t> encode(const LauncherShot& msg);
std::optional<LauncherShot> decodeLauncherShot(const std::vector<uint8_t>& data);
// 0x18 with +1 (FUN_00543460: a falling carcass piece / dropped object lands and becomes a cell object, Terrain_CellChange
// param 4 = 0 -> FUN_004ac320) -> the others see it with the next 0x19. Own form (A267): the server keeps the objects a
// player lost (Server::noteLost) as deposits for everybody; kind 0 = lies at pos (falls to the ground), 1 = gone
struct Deposit {
  uint8_t kind = 0;
  uint32_t id = 0;
  uint16_t item = 0;
  std::array<int32_t, 3> pos{};
  // A279: a BEACON's data (FUN_005596c0: points +0xA8, home +0xAC | expulsion bits +0xB0 << 8) - the catcher's
  // client puts them into the cargo attributes (World::collect) like for its own beacon; 0 for other objects
  int32_t points = 0;
  uint16_t home = 0;
  bool operator==(const Deposit&) const = default;
};
std::vector<uint8_t> encode(const Deposit& msg);
std::optional<Deposit> decodeDeposit(const std::vector<uint8_t>& data);
// A276: city entered from the sea (original 0x01 DeleteSubmarine with exit code 3 and the city in byte 4,
// sent by Game_ExitWorld FUN_00472530 at the end of the docking run). Client -> server: station 0, the city (SEL_CITY id
// 1..6); server -> all others: the station that entered. The receiver towed by it follows it into the city
// (FUN_004a33c0: +0x1BC = that station -> FUN_00534950(city - 1)); the towed one's penalty 0x1D / 0x1E is the server's.
struct CityEntered { uint16_t station = 0; uint8_t city = 0; };
std::vector<uint8_t> encode(const CityEntered& msg);
std::optional<CityEntered> decodeCityEntered(const std::vector<uint8_t>& data);

// 0x71 FUN_004ad200 (Missions_Refresh FUN_0047f2a0) -> the original server: all running missions (0x72)
std::vector<uint8_t> encodeMissionsRequest();

std::optional<Money> decodeMoney(const std::vector<uint8_t>& data);
struct ReportPlayer { uint16_t station = 0; std::string about, subject; std::vector<std::string> lines; };
std::vector<uint8_t> encode(const ReportPlayer& msg);
std::optional<ReportPlayer> decodeReportPlayer(const std::vector<uint8_t>& data);
std::vector<uint8_t> encode(const ChatFind& msg);
std::vector<uint8_t> encode(const ChatFound& msg);
std::vector<uint8_t> encode(const ChatNotFound& msg);
std::optional<ChatFind> decodeChatFind(const std::vector<uint8_t>& data);
std::optional<ChatFound> decodeChatFound(const std::vector<uint8_t>& data);
std::optional<ChatNotFound> decodeChatNotFound(const std::vector<uint8_t>& data);
std::vector<uint8_t> encode(const ChatChannel& msg);
std::vector<uint8_t> encode(const ChatSay& msg);
std::vector<uint8_t> encode(const ChatRelay& msg);
std::optional<ChatChannel> decodeChatChannel(const std::vector<uint8_t>& data);
std::optional<ChatSay> decodeChatSay(const std::vector<uint8_t>& data);
std::optional<ChatRelay> decodeChatRelay(const std::vector<uint8_t>& data);
std::vector<uint8_t> encode(const ScoreList& msg);
std::optional<ScoreList> decodeScoreList(const std::vector<uint8_t>& data);
std::vector<uint8_t> encode(const Pickup& msg);
std::optional<Pickup> decodePickup(const std::vector<uint8_t>& data);

// Original 0x0E (client FUN_004a80e0 -> city +0x160 / +0x164): per city 1..4 the players online
// (CITY +0x18) and the members (+0x1C). The start capital of a new agent depends on the members (FUN_00476db0).
struct CityInfo {
  int32_t online[5]{}, members[5]{};  // index 1..4
  bool operator==(const CityInfo&) const = default;
};
std::vector<uint8_t> encode(const CityInfo& msg);
std::optional<CityInfo> decodeCityInfo(const std::vector<uint8_t>& data);
// State_SelectCityDone FUN_00476db0: (n * 5 + 20) * 1000 credits, n = cities 1..4 with more members than the chosen one
int startCapital(const int32_t members[5], int city);

std::vector<uint8_t> encode(const MineList& msg);
std::optional<MineList> decodeMineList(const std::vector<uint8_t>& data);
std::vector<uint8_t> encode(const MineGone& msg);
std::optional<MineGone> decodeMineGone(const std::vector<uint8_t>& data);

// Damage entries as the original batches them (3 bytes: kind, origin bits 5..7 | value bits 0..4, amount).
struct HitEntry {
  DamageKind kind = DamageKind::Silent;  // the kind of the game's damage function
  uint8_t origin = 0;  // 0 direct, 1 torpedo, 2 guided torpedo, 3 mine (original 0x00 / 0x40 / 0x80 / 0x20)
  uint8_t value = 0;   // 0..31
  uint8_t amount = 0;  // damage points
  bool operator==(const HitEntry&) const = default;
};
constexpr size_t kMaxHitEntries = 74;  // original buffer 0xDF bytes / 3
// target (Hits) or shooter (HitsTaken). v45, A281: HitsTaken carries the server's running number of the hits
// it delivered to this station; the client reports the last one it applied in CargoState::hitsApplied
struct Hits { uint16_t station = 0; std::vector<HitEntry> entries; uint32_t seq = 0; };

// Exit codes of the original server with an effect on the statistics (others are accepted and only announced).
enum ExitCause : uint8_t {
  CauseLeaveCity = 2, CauseJoinCity = 3,
  CauseCrash = 0x0E, CauseMutual = 0x0F, CauseKilled = 0x10, CauseDowned = 0x11, CauseCrash2 = 0x12,
  CauseDownedTeam = 0x13, CauseDowned2 = 0x14, CauseDowned3 = 0x15, CauseMax = 21
};
struct Destroyed { uint16_t shooter = 0; uint8_t cause = 0; uint8_t city = 0; };  // city 0..6
// Net_SendDestroyed FUN_004ab7e0: exit code from the shooter of the destroying hit and its damage type (EDX of
// FUN_004bf7b0). Foreign shooter: 0x0F for type 10 (collision with him), else 0x10. Without one (or the own
// station): 4 lying mine -> 0x13, 0xC animal -> 0x12, 0xD -> 0x11 with the city (bits 5..7), 0x10 -> 0x15,
// 0x11 (torpedo of a non-player, +0x21C) -> 0x14, everything else -> 0x0E.
inline Destroyed destroyedReport(uint16_t shooter, DamageKind damageKind, uint8_t city = 0) {
  Destroyed report;
  report.shooter = shooter;
  if (shooter) {
    report.cause = damageKind == DamageKind::Collision ? CauseMutual : CauseKilled;
    return report;
  }
  switch (damageKind) {
    case DamageKind::LyingMine: report.cause = CauseDownedTeam; break;
    case DamageKind::Animal: report.cause = CauseCrash2; break;
    case DamageKind::City:
      report.cause = CauseDowned;
      report.city = city <= 6 ? city : 0;
      break;
    case DamageKind::EnergyDrain: report.cause = CauseDowned3; break;
    case DamageKind::Tower: report.cause = CauseDowned2; break;
    default: report.cause = CauseCrash; break;
  }
  return report;
}
struct KillNotice {
  uint8_t cause = 0;
  uint16_t victim = 0, shooter = 0;
  uint8_t city = 0;
  std::string victimName, shooterName;
};
struct TeamScore { int32_t losses = 0, kills = 0, crashes = 0, members = 0; bool operator==(const TeamScore&) const = default; };
struct TeamScores { TeamScore team[4]; };  // teams = the four main cities
struct GameInfo {
  uint8_t gameMode = 0, arena = 0;
  int32_t x0 = 0, z0 = 0, dx = 0, dz = 0;  // arena rectangle, world cm (whole world in the full game)
};

// Original 0x11 (server the original server): byte 0x24 city, 0x25 CityFlags & 0x3F (receiver +0x2BE: bit of
// the own city -> red on the sonar), 0x26 BeaconFlags (+0x2BD: bit of the own city -> blue). name "" = station free.
struct PlayerInfo { uint16_t station = 0; uint8_t city = 0, cityFlags = 0, beaconFlags = 0; std::string name;
                    uint8_t rank = 0; };  // rank: 0x11 byte 0x23 >> 2 (radio player list FUN_0041c440)
std::vector<uint8_t> encode(const PlayerInfo& msg);
std::optional<PlayerInfo> decodePlayerInfo(const std::vector<uint8_t>& data);

std::vector<uint8_t> encode(const Hits& msg, bool taken);
std::optional<Hits> decodeHits(const std::vector<uint8_t>& data, bool taken);
std::vector<uint8_t> encode(const Destroyed& msg);
std::optional<Destroyed> decodeDestroyed(const std::vector<uint8_t>& data);
std::vector<uint8_t> encode(const KillNotice& msg);
std::optional<KillNotice> decodeKillNotice(const std::vector<uint8_t>& data);
std::vector<uint8_t> encode(const TeamScores& msg);
std::optional<TeamScores> decodeTeamScores(const std::vector<uint8_t>& data);
std::vector<uint8_t> encode(const GameInfo& msg);
std::optional<GameInfo> decodeGameInfo(const std::vector<uint8_t>& data);

std::vector<uint8_t> encode(const Hello& msg);
std::vector<uint8_t> encode(const Welcome& msg);
std::vector<uint8_t> encode(const Reject& msg);
std::vector<uint8_t> encode(const AuthChallenge& msg);
std::vector<uint8_t> encode(const AuthReply& msg);
std::vector<uint8_t> encode(const TimeRequest& msg);
std::vector<uint8_t> encode(const TimeReply& msg);
std::vector<uint8_t> encodeBye();

std::optional<Hello> decodeHello(const std::vector<uint8_t>& data);
std::optional<Welcome> decodeWelcome(const std::vector<uint8_t>& data);
std::optional<Reject> decodeReject(const std::vector<uint8_t>& data);
std::optional<AuthChallenge> decodeAuthChallenge(const std::vector<uint8_t>& data);
std::optional<AuthReply> decodeAuthReply(const std::vector<uint8_t>& data);
std::optional<TimeRequest> decodeTimeRequest(const std::vector<uint8_t>& data);
std::optional<TimeReply> decodeTimeReply(const std::vector<uint8_t>& data);
// Type of a message (nullopt if shorter than the type field).
std::optional<MsgType> peekType(const std::vector<uint8_t>& data);

// Player names: 1..31 bytes, printable ASCII or UTF-8 letters, no leading/trailing space, no control characters.
bool validPlayerName(const std::string& name);

}  // namespace sarac::net
