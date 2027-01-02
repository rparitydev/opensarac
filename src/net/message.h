// OpenSARAC network messages: own versioned binary format, not the original packet layout (the goal
// is the gameplay 1:1, not the protocol). docs/protocol.md
//
// Every message: u16 type, then the type's fields. Integers little-endian; strings = u16 length + UTF-8 bytes
// (bounded by the reader); blobs = u32 length + bytes. A Reader never reads past the end: any violation sets fail() and
// returns zero values, so malformed input from a client can be rejected as a whole ("the server has the last word").
#pragma once
#include <array>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

namespace sarac::net {

// Bumped on every incompatible change of any message; Hello carries it, the server refuses other versions.
constexpr uint16_t kProtocolVersion = 56;  // 2: weapons in SubState, WeaponEnded; 3: server mines; 4: kingpin; 5: noise, city flags;
                                          // 6: state bits capsule / quiet / docking device, docking to another player;
                                          // 7: inventory on the server (CargoRequest / CargoState / Pickup);
                                          // 8: city members (CityInfo); 9: winch tow (TowRequest / TowAnswer /
                                          // TowRelease), throttle bit in SubState; 10: best list (ScoresRequest /
                                          // ScoreList); 11: radio (ChatChannel / ChatSay / ChatRelay); 12: rank in
                                          // PlayerInfo (player list of the radio, 0x11 byte 0x23 >> 2); 13: agent
                                          // search (ChatFind / ChatFound / ChatNotFound); 14: private chat
                                          // (ChatPrivate / ChatMember); 15: report (ReportPlayer); 16: jammer bit
                                          // in SubState; 17: trade (Trade); 18: city prices
                                          // (CityPricesRequest / CityPrices); 19: trade with the city (CityTrade);
                                          // 20: city missions (CityMission); 21: salary and offline money
                                          // (SalaryRequest / Money); 22: points (ScoreEvent / Score); 23:
                                          // refineries (RefineryBox / RefineryDamage / RefineryState); 24:
                                          // war flags (WarFlags); 25: refinery account (RefineryAccount,
                                          // account in RefineryState); 26: torpedo towers in RefineryBox /
                                          // RefineryDamage, RefineryRepair, RefineryAlarm; 27: RefineryOwnerAction
                                          // (sale 0x80, automatic transport 0x7D), mailbox 0x61..0x63, report
                                          // 0x96/0x97, automatic transport in RefineryState; 28: refinery stock
                                          // (RefineryVisit 0x79, RefinerySellInfo 0x5E, RefineryRegulators 0x5D,
                                          // RefineryGoods 0x76/0x77, RefineryStock 0x4C/0x4D/0x48/0x49); 29:
                                          // factory (RefineryQueue 0x82, produce / take / buy in RefineryGoods
                                          // 0x85/0x87, store in RefineryStock 0x84 / RefinerySellInfo 0x86,
                                          // automatic production 0x89, UpgradeLicence 0x88), cameras (Camera
                                          // 0x9C/0x9D/0x9E); 30: the server keeps the account (ship parts
                                          // in CargoState, Purchase, MoneyTransfer 0x24/0x25, licence city);
                                          // 31: Pickup with the item (carcasses / salvage, item conservation);
                                          // 32: transport ships (TransportReport 0x68/0x6B/0x6D/0x6F/0x7A/0x99,
                                          // TransportInfo 0x69/0x6A/0x6C/0x6E/0x78/0x9F);
                                          // 33: torpedo towers fire (TowerFire 0x5F/0x60, TowerKill 0x8D),
                                          // refinery names (RefineryName 0x7C/0xA3, RefineryState.refName),
                                          // upgrade prices (0x83), mission request (0x71)
                                          // 34: outposts (OutpostInfo 0x40/0x41, OutpostBox 0x42..0x45, OutpostDamage
                                          // 0x46/0x70, OutpostMission 0x73/0x75, OutpostAlarm 0x8F, OutpostPlayer
                                          // 0x7B), CityTrade.outpost
                                          // 35: police boats (PoliceRequest 0x27/0x9A, PoliceBoatState 0x28/0x29/
                                          // 0x2A/0x9B, PoliceLeave 0x2B, PoliceDamage 0x39/0x98, PoliceDestroyed
                                          // 0x3A), SubState.escorts (stepInfo entries 0x40)
                                          // 36: animals (AnimalAttack 0x12/0x22/0x14/0x95, AnimalKilled 0x13,
                                          // AnimalEvent 0x35/0x2C/0xBB, AnimalSquare 0x37, AnimalSquareInfo 0x38)
                                          // 37: terrain cells (TerrainCellsRequest 0x36, TerrainCells 0x19 / taken
                                          // objects 0x1A), WeaponEffect 0x81/0x8A/0xB0, DockFlight 0x21
                                          // 38: CitySaracsRequest 0x3D, CitySaracs 0x3E/0x3F, StartInfoDone 0x8C
                                          // 39: LauncherShot 0xAE, Deposit (shared 0x18 +1 deposits)
                                          // 40: arena in Hello (A213), record counters in Welcome (A226)
                                          // 41: SubState artifact / engine / turning / outpost gun bits, remain
                                          // 42: CityEntered (0x01 exit code 3: towed into the city)
                                          // 43: Deposit carries a beacon's points and home | ban bits
                                          // 44: stepInfo weapon entries carry the side row (roll)
                                          // 45: HitsTaken carries a running number, CargoState the last one applied
                                          // 46: AnimalAttack carries the animal's pose (ask / secondary) and the collision
                                          // 47: SubState carries the throttle and the light mode
                                          // 48: SubState bits silent running and relief sonar
                                          // 49: EnvHit - environment damage the client dealt itself
                                          // 50: SubState autopilot bit, EnvHit sources 2..4
                                          // 51: PoliceFire, EnvHit source 5 - the server runs the police
                                          // 52: password login (AuthChallenge / AuthReply, proof in Welcome); Hello is unchanged
                                          // 53: the server chooses the exit gate (CitySaracs inst / gate)
                                          // 54: password change with the login (AuthChallenge / AuthReply / Welcome)
                                          // 55: every message after the login sealed (Sealed, net/seal.h)
                                          // 56: device keys (AuthChallenge / AuthReply key login, KeyAdd)
constexpr uint32_t kProtocolMagic = 0x5241534F;  // "OSAR"

enum class MsgType : uint16_t {
  Hello = 1,        // client -> server: magic, version, player name, game mode
  Welcome = 2,      // server -> client: station number, server time
  Reject = 3,       // server -> client: reason (RejectReason), text
  TimeRequest = 4,  // client -> server: client send time
  TimeReply = 5,    // server -> client: echoed client time, server time
  Bye = 6,          // either side: orderly leave
  SubState = 7,     // client -> server: own submarine (original 0x0A coordinates)
  Sightings = 8,    // server -> client: nearby submarines (original SEND_PACK answer to 0x0A)
  Correction = 9,   // server -> client: own report refused, last accepted state (own)
  Hits = 10,        // client -> server: damage dealt to one other station (original 0x06 batch)
  HitsTaken = 11,   // server -> client: damage dealt to the receiver by a station (original 0x06 relayed)
  Destroyed = 12,   // client -> server: own submarine destroyed / exit code (original 0x07 -> the original server)
  KillNotice = 13,  // server -> all: destruction notice (original 0x15)
  TeamScores = 14,  // server -> all: team counters, team combat every 20 s (original 0x7E)
  GameInfo = 15,    // server -> client after Welcome: game mode and arena
  PlayerInfo = 16,  // server -> client: station, city, name (empty name = left); original: proxy objects carry names
  WeaponEnded = 17, // client -> server -> clients in sight: a weapon of the sender ended (original 0x0F)
  MineLay = 18,     // client -> server: a mine launched (original 0x2E to all; OpenSARAC: the server owns mines)
  MineIgnite = 19,  // client -> server: manual detonation of the sender's mines (Alt+Space)
  Mines = 20,       // server -> client: mines within sight, new or changed
  MineGone = 21,    // server -> client: a mine the receiver knows exploded / vanished
  DockRequest = 22, // client -> server -> one: dock nose to nose, the receiver's new position and rows (original 0x1C)
  DockAccept = 23,  // client -> server -> one: docking accepted (original 0x1D)
  DockRelease = 24, // client -> server -> one: undocked (original 0xB8)
  CargoRequest = 25,  // client -> server: send me my inventory (original 0x05 FUN_004ac4b0, the original server)
  CargoState = 26,    // both ways: credits, ship class, items (original 0x04: FUN_004a47e0 / Net_SendCargoSpace)
  Pickup = 27,        // client -> server: a seabed object taken with the tractor beam (spawn key, World::startFlyer)
  CityInfo = 28,      // server -> client: players online / members per city 1..4 (original 0x0E)
  TowRequest = 29,    // client -> server -> one: the kingpin hooked the receiver, tow it? (original 0xA7)
  TowAnswer = 30,     // client -> server -> one: accepted (original 0xA8) / refused (0xA9)
  TowRelease = 31,    // client -> server -> all: the sender unhooked its towed SARAC (original 0x2D)
  ScoresRequest = 32, // client -> server: best list on leaving a combat game (original 0x23 FUN_004ac6c0)
  ScoreList = 33,     // server -> client: the best ten except the asker (original 0x23 answer + 0x11 kind 0 each)
  ChatChannel = 34,   // client -> server: channel memory slot 0..5 = frequency (original 0x16 FUN_004ac2a0)
  ChatSay = 35,       // client -> server: a radio message on a channel (original 0x08 FUN_004ac240)
  ChatRelay = 36,     // server -> client: the message with station and name (original 0x08 relayed)
  ChatFind = 37,      // client -> server: "Suche Agenten" by name (original 0xB3 FUN_004ae0c0)
  ChatFound = 38,     // server -> client: the agent is online and free, his station (original 0xB4 FUN_004a9310)
  ChatNotFound = 39,  // server -> client: not online (busy 0) or in private chats (busy 1) (original 0xB5 FUN_004a9360)
  ChatPrivate = 40,   // both ways: private chat kind 0..7 + room (original 0x17 FUN_004ac2d0 / FUN_0041ebb0)
  ChatMember = 41,    // server -> client: a member joined (0xB1 FUN_004a9230) / left (0xB2 FUN_004a92a0) the room
  ReportPlayer = 42,  // client -> server: "Melde Spieler" (original 0x93 FUN_004ad920 + 0x94 FUN_004ada20 packets)
  Trade = 43,         // both ways: trade of a docked pair, kinds 0..5 = original 0x2F..0x34 (game/trade.h)
  CityPricesRequest = 44,  // client -> server: prices of a city (0x1E FUN_004ac5e0)
  CityPrices = 45,         // server -> client: buy / sell per component (0x1F -> FUN_004a45a0)
  CityTrade = 46,          // client -> server: bought / sold / refilled at the city shop (0x20 FUN_004ac610)
  SalaryRequest = 48,      // client -> server: hours at sea to be paid (0x92 FUN_004ad900 from Salary_Pay FUN_004c4590)
  Money = 49,              // server -> client: credits (0x25 -> FUN_004a49a0, 0xA5 -> FUN_004a8e70)
  ScoreEvent = 50,         // client -> server: points event (0x90 FUN_004ad8c0 from Player_AddPoints FUN_004c3920)
  Score = 51,              // server -> client: the new score (0x91)
  RefineryBox = 52,        // both: control unit launched (0x4F) / arrived (0x51); refusal back (0x50 / 0x52)
  RefineryDamage = 53,     // client -> server: hit on a control unit (0x53 FUN_004acea0)
  RefineryState = 54,      // server -> client: owner and places of a refinery (0x4B, 0x54)
  WarFlags = 55,           // server -> client: 6 x 6 war flags of the cities (0x26 -> FUN_004a4b80)
  RefineryRepair = 57,     // both: repair a unit / tower (0x64 / 0x66), done (echo) / refused (0x65 / 0x67)
  RefineryAlarm = 58,
  RefineryOwnerAction = 59,  // client -> server: sale to the city (0x80) / automatic transport (0x7D)
  RefineryPost = 60,         // client -> server: a line for the refinery mailbox (0x61)
  RefineryMailbox = 61,      // both: request (0x62) / the mailbox (0x63)
  RefineryReport = 62,       // client -> server: report mailbox lines to the SysOp (0x97 + 0x96)
  RefineryVisit = 63,        // client -> server: docked at / left a refinery as a customer (0x79)
  RefinerySellInfo = 64,     // server -> client: account, regulators, stock total for the customers (0x5E)
  RefineryRegulators = 65,   // client -> server: the owner's four price regulators (0x5D)
  RefineryGoods = 66,        // client -> server: put / get / fill (owner) or sell (customer) goods (0x77 / 0x76)
  RefineryStock = 67,        // both: request (0x4C) / the raw goods stock (0x4D, at login 0x48 / 0x49)
  RefineryQueue = 68,        // client -> server: the owner's production queue (0x82)
  Purchase = 71,             // client -> server: dry dock / shipyard / teleporter action priced by the server (own)
  MoneyTransfer = 72,        // both: a transfer to a player by name (0x25 kind 1 / answer 0x24 unknown name)
  Camera = 70,               // both: set (0x9C) / delete (0x9D) a remote camera; the list at the login (0x9E)
  TransportReport = 73,      // client -> server: call (0x6D), way time (0x6F), hit (0x6B), mine (0x99), arrived (0x7A), list (0x68)
  TransportInfo = 74,        // server -> client: started (0x6A), list (0x69), way asked (0x6E), attacked (0x9F), destroyed (0x6C / 0x78)
  UpgradeLicence = 69,       // both: the player's upgrade licences (0x88; at login like FUN_004a2380 -> FUN_00516560)      // server -> client: a refinery of a city is attacked (0x8E -> FUN_004a88a0)
  RefineryAccount = 56,    // both: refinery account change (0x5B FUN_004aced0) / new total (0x5B) / refused (0x5C)
  CityMission = 47,        // server -> client: mission of a city (0x72 -> FUN_004a7ae0) or its end (0x74 -> FUN_004a7b50)
  TowerFire = 75,          // server -> client: a torpedo tower fires at a station (0x5F / 0x60, decided by the server)
  TowerKill = 76,          // client -> server: destroyed by a tower (0x8D FUN_004ad8a0); server -> the tower's owner
  RefineryName = 77,       // both: rename the refinery (0x7C FUN_004ad480) / the answer (0xA3 -> FUN_004a8e30)
  RefineryUpgradePrices = 78,  // both: the owner's six upgrade prices (0x83 FUN_004ad600) / to the customers (0x83)
  MissionsRequest = 79,    // client -> server: send me all city missions (0x71 FUN_004ad200)
  OutpostInfo = 80,        // both: request (0x40 FUN_004acc70, no caller) / the outpost's boxes (0x41 -> FUN_004a5b70)
  OutpostBox = 81,         // both: launch (0x42) / refused (0x43) / set (0x44) / refused (0x45) a control box
  OutpostDamage = 82,      // both: own hit on a box (0x46 FUN_004acd30) / box damage or destroyed to all (0x70)
  OutpostMission = 83,     // server -> client: recapture / conquest mission started (0x73) or ended (0x75)
  OutpostAlarm = 84,       // server -> client: an outpost is attacked (0x8F -> FUN_004a89f0)
  OutpostPlayer = 85,      // server -> client: city / rank of a box's player changed (0x7B)
  PoliceRequest = 86,      // client -> server: boats of a city wanted (0x27 FUN_004ac740 / 0x9A FUN_004adc50)
  PoliceBoatState = 87,    // both: a boat's state (0x28 / 0x9B), attack started (0x29) / ended (0x2A)
  PoliceLeave = 88,        // client -> server: a boat out of range (0x2B FUN_004ac830)
  PoliceDamage = 89,       // client -> server: own hit (0x39 FUN_004ac860) / mine blast (0x98 FUN_004adb90)
  PoliceDestroyed = 90,    // server -> client: a boat destroyed (0x3A -> FUN_004a5030)
  AnimalAttack = 91,       // both: attack asked (0x12) / granted (0x12) / refused (0x22) / ended (0x14) / again (0x95)
  AnimalKilled = 92,       // both: an animal killed (0x13 FUN_004ac1d0 -> FUN_004a4180)
  AnimalEvent = 93,        // both: bleeding (0x35), school in a net (0x2C), small animal flees (0xBB)
  AnimalSquare = 94,       // client -> server: the dead animals of a square wanted (0x37 FUN_004acbf0)
  AnimalSquareInfo = 95,   // server -> client: their ages (0x38 -> FUN_004a5a50)
  TerrainCellsRequest = 96, // client -> server: the changes of the cells around (0x36 FUN_004acbb0)
  TerrainCells = 97,       // server -> client: taken seabed objects of an area (0x19) or one just taken (own, A265)
  WeaponEffect = 98,       // both: decoy (0x81), sonic resonator (0x8A), anti-artefact weapon (0xB0) of a station
  DockFlight = 99,         // both: a docking flight opens a gate (0x21 FUN_004ac690 -> FUN_004a4950)
  CitySaracsRequest = 100, // client -> server: the SARACs at the city before leaving it (0x3D FUN_004acc40)
  CitySaracs = 101,        // server -> client: their positions (0x3E FUN_004a5b00), last = 0x3F with the count
  StartInfoDone = 102,     // server -> client: the start information is complete (0x8C FUN_004a8880)
  LauncherShot = 103,      // both: a guided torpedo launched at a SARAC (0xAE FUN_004ae000 -> FUN_004a9040)
  Deposit = 104,           // server -> client: an object dropped by a player lies / is gone (0x18 +1, FUN_00543460)
  CityEntered = 105,       // both: own SARAC docked into a city (0x01 exit code 3, byte 4 city; Game_ExitWorld
                           // FUN_00472530) -> to all; the towed one follows into it (FUN_004a33c0 -> FUN_00534950)
  EnvHit = 106,            // client -> server (own): damage the client's world dealt to its own SARAC
                           // (source 1: a refinery tower's torpedo) for the server's damage book
  PoliceFire = 107,        // server -> client (own): a police boat attacking the receiver fires from pos
  AuthChallenge = 108,     // server -> client (own, A303): answer to Hello - known or new name, salt, server nonce
  AuthReply = 109,         // client -> server (own, A303): the proof of the password, or the keys of a new account
  Sealed = 110,            // both (own, A312): a message after the login with sequence number and tag (net/seal.h)
  KeyAdd = 111,            // client -> server (own, A313): register the device key after a password login
};

// Reasons of the original login refusal (0x0D: 2 version, 3 database, 4 full) plus own ones.
enum class RejectReason : uint8_t { Version = 2, Database = 3, Full = 4, BadMessage = 16, NameInUse = 17, BadName = 18,
                                    BadPassword = 19, TooManyAttempts = 20 };

class Writer {
public:
 explicit Writer(MsgType msgType) { u16(static_cast<uint16_t>(msgType)); }
 Writer& u8(uint8_t value) {
   buf_.push_back(value);
   return *this;
 }
 Writer& u16(uint16_t value) { return le(value, 2); }
 Writer& u32(uint32_t value) { return le(value, 4); }
 Writer& u64(uint64_t value) { return le(value, 8); }
 Writer& i32(int32_t value) { return u32(static_cast<uint32_t>(value)); }
 Writer& i64(int64_t value) { return u64(static_cast<uint64_t>(value)); }
 Writer& f32(float value) {
   uint32_t bits;
   std::memcpy(&bits, &value, 4);
   return u32(bits);
 }
 Writer& str(std::string_view text);  // throws std::length_error above 65535 bytes
 Writer& blob(const std::vector<uint8_t>& bytes);
 template <size_t N>
 Writer& raw(const std::array<uint8_t, N>& bytes) {  // fixed size, no length
   buf_.insert(buf_.end(), bytes.begin(), bytes.end());
   return *this;
 }
  const std::vector<uint8_t>& data() const { return buf_; }

private:
 Writer& le(uint64_t value, int byteCount) {
   for (int i = 0; i < byteCount; ++i) buf_.push_back(static_cast<uint8_t>(value >> (8 * i)));
   return *this;
 }
  std::vector<uint8_t> buf_;
};

class Reader {
public:
 Reader(const uint8_t* data, size_t size) : p_(data), n_(size) { type_ = static_cast<MsgType>(u16()); }
 explicit Reader(const std::vector<uint8_t>& bytes) : Reader(bytes.data(), bytes.size()) {}
 MsgType type() const { return type_; }
 uint8_t u8() { return static_cast<uint8_t>(le(1)); }
 uint16_t u16() { return static_cast<uint16_t>(le(2)); }
 uint32_t u32() { return static_cast<uint32_t>(le(4)); }
 uint64_t u64() { return le(8); }
 int32_t i32() { return static_cast<int32_t>(u32()); }
 int64_t i64() { return static_cast<int64_t>(u64()); }
 float f32() {
   const uint32_t bits = u32();
   float value;
   std::memcpy(&value, &bits, 4);
   return value;
 }
  std::string str(size_t maxLen = 1024);  // longer than maxLen -> fail
  std::vector<uint8_t> blob(size_t maxLen = 1 << 20);
  template <size_t N>
  void raw(std::array<uint8_t, N>& bytes) {
    for (uint8_t& byte : bytes) byte = u8();
  }
  bool fail() const { return fail_; }
  bool atEnd() const { return pos_ == n_; }
  // all fields read, nothing left over, no failure
  bool complete() const { return !fail_ && atEnd(); }

private:
 uint64_t le(int byteCount);
 const uint8_t* p_;
 size_t n_, pos_ = 0;
 bool fail_ = false;
 MsgType type_{};
};

}  // namespace sarac::net
