// The kinds of the animal messages (A264): what the world reports going out (AnimalNet, World::takeAnimalNet; the
// online session turns each into its network message) and the kinds of the attack and event messages on the wire,
// with the numbers of the network form. docs/protocol.md
#pragma once
#include <cstdint>

namespace sarac {

// AnimalAttack (original 0x12 / 0x22 / 0x14 / 0x95)
enum class AnimalAttackKind : uint8_t {
  Ask = 0,           // a client asks to let the animal attack it (FUN_004ac170)
  Granted = 1,       // the server lets it attack that station (FUN_004a4090)
  Refused = 2,       // the server refuses (0x22, FUN_004a4140)
  Ended = 3,         // the attack ends (0x14, FUN_004ac1a0 -> FUN_004a4210)
  Secondary = 4,     // a secondary attack with its start time (0x95, FUN_004ada90 -> FUN_004a8a20)
  ChaseStarted = 5,  // own, client -> server only: the chase on the attacked SARAC started (A283)
};

// AnimalEvent (original 0x35 / 0x2C / 0xBB)
enum class AnimalEventKind : uint8_t {
  Bleed = 0,  // bleeding from a point of the model (FUN_004acb80 -> FUN_00481830)
  Net = 1,    // a school in that station's net (FUN_004ac890 -> FUN_004a50a0)
  Flee = 2,   // the animal flees from that time (FUN_004ae600 -> FUN_004aa710)
};

// what an outgoing animal message of the world reports
enum class AnimalNetKind : uint8_t {
  AttackAsk = 0,        // -> AnimalAttack Ask
  AttackEnded = 3,      // -> AnimalAttack Ended (value 1: the collision with the SARAC)
  AttackSecondary = 4,  // -> AnimalAttack Secondary
  Killed = 5,           // -> AnimalKilled (0x13)
  Bleed = 6,            // -> AnimalEvent Bleed
  Flee = 7,             // -> AnimalEvent Flee
  SquareAsk = 8,        // -> AnimalSquare (0x37) for the player's new square
  Net = 9,              // -> AnimalEvent Net
  ChaseStarted = 10,    // -> AnimalAttack ChaseStarted
};

constexpr uint8_t toByte(AnimalAttackKind kind) { return static_cast<uint8_t>(kind); }
constexpr uint8_t toByte(AnimalEventKind kind) { return static_cast<uint8_t>(kind); }

}  // namespace sarac
