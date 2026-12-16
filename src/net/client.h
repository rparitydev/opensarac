// Client session: connect, log in, keep the network clock in sync. SDL-free; the front end drives it with
// tick(). docs/protocol.md
#pragma once
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "net/clock.h"
#include "net/protocol.h"
#include "net/transport.h"

namespace sarac::net {

class Client {
public:
  enum class State { Idle, Connecting, LoggingIn, Online, Rejected, Closed };

  // time requests: kBurst at kBurstMs intervals after login, then every kIntervalMs
  static constexpr int kBurst = 5, kBurstMs = 100, kIntervalMs = 10000;

  // own state reports, original pacing (FUN_004ab630 / FUN_00555370): interval starts at 40 ms, +20 ms per report up
  // to 1000 ms; every answer from the server resets it to 40 ms (and sends at once if it had grown beyond 60 ms)
  static constexpr int kStateStartMs = 40, kStateStepMs = 20, kStateMaxMs = 1000;

  struct Other { SubState state; int64_t receivedMs = 0; };

  explicit Client(Transport& t) : t_(t) {}
  bool start(const std::string& address, const std::string& name, uint8_t gameMode, std::string* err = nullptr,
             uint8_t arena = 1);
  void tick(int64_t nowMs);
  void leave();  // sends Bye and closes

  State state() const { return state_; }
  const Welcome& welcome() const { return welcome_; }
  const GameInfo& gameInfo() const { return gameInfo_; }  // arrives right after Welcome
  bool startInfoDone() const { return startInfoDone_; }   // 0x8C: the login's start information is complete
  const Reject& rejection() const { return reject_; }
  const std::string& closeReason() const { return closeReason_; }
  ClockSync& clock() { return clock_; }
  // messages not handled by the session layer (game messages, later phases)
  std::vector<std::vector<uint8_t>> takeInbox() { return std::move(inbox_); }
  // The game hands in its submarine each frame; the network time is filled in when it is sent.
  // The Teleported flag stays set until the server has answered a report carrying it.
  void setOwnState(const SubState& s) {
    const bool jump = (own_.flags & SubState::Teleported) != 0;
    if ((s.flags & SubState::Teleported) && !jump) teleportSent_ = false;  // a new jump: older answers do not end it
    own_ = s;
    if (jump) own_.flags |= SubState::Teleported;
    hasOwn_ = true;
  }
  void clearOwnState() { hasOwn_ = false; }
  const std::map<uint16_t, Other>& others() const { return others_; }
  struct Peer { std::string name; uint8_t city = 0, cityFlags = 0, beaconFlags = 0, rank = 0; };
  const std::map<uint16_t, Peer>& peers() const { return peers_; }  // logged-in players by station (PlayerInfo)
  std::string peerName(uint16_t station) const {
    auto it = peers_.find(station);
    return it == peers_.end() ? std::string() : it->second.name;
  }
  // other submarines whose last report is older than maxAgeMs are dropped (original "fresh": 4000 ms)
  void pruneOthers(int64_t nowMs, int64_t maxAgeMs = 4000);
  // last state the server refused to accept a move from: the game puts its submarine back there
  std::optional<SubState> takeCorrection() { auto c = correction_; correction_.reset(); return c; }
  int stateInterval() const { return stateInterval_; }
  bool send(const std::vector<uint8_t>& m, Delivery d) { return state_ == State::Online && t_.send(conn_, m, d); }

private:
  Transport& t_;
  ConnId conn_ = 0;
  State state_ = State::Idle;
  std::string name_;
  uint8_t gameMode_ = 0;
  uint8_t arena_ = 1;
  Welcome welcome_;
  GameInfo gameInfo_;
  bool startInfoDone_ = false;
  Reject reject_;
  std::string closeReason_;
  ClockSync clock_;
  int timeSent_ = 0;
  int64_t nextTime_ = 0;
  std::vector<std::vector<uint8_t>> inbox_;
  SubState own_;
  bool hasOwn_ = false;
  bool teleportSent_ = false;
  int stateInterval_ = kStateStartMs;
  int64_t nextState_ = 0;
  std::map<uint16_t, Other> others_;
  std::map<uint16_t, Peer> peers_;
  std::optional<SubState> correction_;
};

}  // namespace sarac::net
