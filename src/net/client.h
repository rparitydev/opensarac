// Client session: connect, log in, keep the network clock in sync. SDL-free; the front end drives it with
// tick(). docs/protocol.md
#pragma once
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "net/address.h"
#include "net/clock.h"
#include "net/protocol.h"
#include "net/device_key.h"
#include "net/seal.h"
#include "net/transport.h"

namespace sarac::net {

class Client {
public:
  // NeedPassword: the server waits for a password (providePassword); newAccount() = the name has none yet
  enum class State { Idle, Connecting, LoggingIn, Online, Rejected, Closed, NeedPassword };

  // time requests: kBurst at kBurstMs intervals after login, then every kIntervalMs
  static constexpr int kBurst = 5, kBurstMs = 100, kIntervalMs = 10000;

  // own state reports, original pacing (FUN_004ab630 / FUN_00555370): interval starts at 40 ms, +20 ms per report up
  // to 1000 ms; every answer from the server resets it to 40 ms (and sends at once if it had grown beyond 60 ms)
  static constexpr int kStateStartMs = 40, kStateStepMs = 20, kStateMaxMs = 1000;

  struct Other { SubState state; int64_t receivedMs = 0; };

  explicit Client(Transport& transport) : t_(transport) {}
  ~Client() {
    auth::wipe(password_);
    auth::wipe(newPassword_);
    if (deviceKey_) auth::wipe(*deviceKey_);
  }
  Client(const Client&) = delete;
  Client& operator=(const Client&) = delete;
  // address: parseAddress(); a host name is looked up in the background (state() stays Connecting), its addresses are
  // tried one after the other
  bool start(const std::string& address, const std::string& name, uint8_t gameMode, std::string* err = nullptr,
             uint8_t arena = 1);
  // A303: the password for the login, set before start() or when state() is NeedPassword. A wrong one ends in Rejected
  // with RejectReason::BadPassword. Deriving the keys takes a moment (PBKDF2).
  void setPassword(const std::string& password) { password_ = password; }
  bool providePassword(const std::string& password);
  // A310: with the old password p, the login also sets newPassword (validPassword) for a known name
  bool providePassword(const std::string& password, const std::string& newPassword);
  bool passwordChanged() const { return welcome_.passwordChanged; }  // the server stored the new password
  // A313: the device key; with it a known name whose server offers key logins logs in without the password, and after
  // a password login the key is registered (KeyAdd)
  void setDeviceKey(const auth::DeviceKey& key) { deviceKey_ = key; }
  bool keyLogin() const { return keyLogin_ && state_ == State::Online; }  // this session came in with the key
  bool keyRefused() const { return keyRefused_; }  // the server did not know the key and asked for the password
  bool newAccount() const { return challenge_ && challenge_->newAccount; }
  // a new account is only made with a password given in NeedPassword unless this is set (password file, tests)
  bool createAccounts = false;
  Lookup::Fn lookup = Lookup::systemLookup;  // host names (tests replace it)
  bool hostUnknown() const { return hostUnknown_; }  // Closed because the host name has no address
  static std::string defaultPassword;  // used by every client without an own one (tests); empty = ask
  void tick(int64_t nowMs);
  void leave();  // sends Bye and closes

  State state() const { return state_; }
  const Welcome& welcome() const { return welcome_; }
  const GameInfo& gameInfo() const { return gameInfo_; }  // arrives right after Welcome
  bool startInfoDone() const { return startInfoDone_; }   // 0x8C: the login's start information is complete
  const Reject& rejection() const { return reject_; }
  const std::string& closeReason() const { return closeReason_; }
  int refusedUnsealed() const { return t_.refused(); }  // A312: messages from the server without a valid seal
  ClockSync& clock() { return clock_; }
  // messages not handled by the session layer (game messages, later phases)
  std::vector<std::vector<uint8_t>> takeInbox() { return std::move(inbox_); }
  // The game hands in its submarine each frame; the network time is filled in when it is sent.
  // The Teleported flag stays set until the server has answered a report carrying it.
  void setOwnState(const SubState& state) {
    const bool jump = (own_.flags & SubState::Teleported) != 0;
    if ((state.flags & SubState::Teleported) && !jump)
      teleportSent_ = false;  // a new jump: older answers do not end it
    own_ = state;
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
  std::optional<SubState> takeCorrection() {
    auto correction = correction_;
    correction_.reset();
    return correction;
  }
  int stateInterval() const { return stateInterval_; }
  bool send(const std::vector<uint8_t>& message, Delivery delivery) {
    if (state_ != State::Online) return false;
    if (sendObserver) sendObserver(message);
    return t_.send(conn_, message, delivery);
  }
  // tests only: sees every game message send() hands to the transport, and puts a message into the inbox as if the
  // server had sent it (the session's fingerprint in the self test)
  std::function<void(const std::vector<uint8_t>&)> sendObserver;
  void debugInject(std::vector<uint8_t> message) { inbox_.push_back(std::move(message)); }

private:
  SealedTransport t_;  // A312: sealed after the login
  ConnId conn_ = 0;
  State state_ = State::Idle;
  void answerChallenge();
  bool connectNext(std::string* err);
  Address address_;
  std::optional<Lookup> lookup_;
  std::vector<std::string> hosts_;  // numeric addresses still to try, the next one last
  bool hostUnknown_ = false;
  std::string name_, password_;
  std::string newPassword_;  // A310: set with the login, wiped once sent
  std::optional<auth::DeviceKey> deviceKey_;  // A313
  bool keyLogin_ = false, keyRefused_ = false;
  void answerWithKey();
  std::optional<AuthChallenge> challenge_;
  auth::Exchange exchange_;
  auth::Key serverKey_{};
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
