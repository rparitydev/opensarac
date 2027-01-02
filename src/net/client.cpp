#include "net/client.h"

#include <algorithm>
#include <iterator>

namespace sarac::net {

bool Client::start(const std::string& address, const std::string& name, uint8_t gameMode, std::string* err,
                   uint8_t arena) {
  if (!validPlayerName(name)) {
    if (err) *err = "invalid player name";
    return false;
  }
  const auto parsed = parseAddress(address);
  if (!parsed) {
    if (err) *err = "invalid address '" + address + "'";
    return false;
  }
  address_ = *parsed;
  lookup_.reset();
  hosts_.clear();
  hostUnknown_ = false;
  conn_ = 0;
  if (parsed->numeric) {
    hosts_ = {parsed->host};
    if (!connectNext(err)) return false;
  } else {
    lookup_.emplace(parsed->host, lookup);
  }
  name_ = name;
  gameMode_ = gameMode;
  arena_ = arena;
  state_ = State::Connecting;
  challenge_.reset();
  keyLogin_ = keyRefused_ = false;
  if (password_.empty() && !defaultPassword.empty()) {
    password_ = defaultPassword;
    createAccounts = true;
  }
  startInfoDone_ = false;
  return true;
}

std::string Client::defaultPassword;

bool Client::connectNext(std::string* err) {
  while (!hosts_.empty() && !conn_) {
    const Address hostAddress{hosts_.back(), address_.port, true};
    hosts_.pop_back();
    conn_ = t_.connect(hostAddress.str(), err);
  }
  return conn_ != 0;
}

bool Client::providePassword(const std::string& password) { return providePassword(password, std::string()); }

bool Client::providePassword(const std::string& password, const std::string& newPassword) {
  if (state_ != State::NeedPassword || !challenge_ || password.empty() ||
      (challenge_->newAccount && !auth::validPassword(password)))
    return false;
  if (!newPassword.empty() && (challenge_->newAccount || !auth::validPassword(newPassword) ||
                               challenge_->newIterations < auth::kMinIterations ||
                               challenge_->newIterations > auth::kMaxIterations))
    return false;
  password_ = password;
  newPassword_ = newPassword;
  state_ = State::LoggingIn;
  answerChallenge();
  return true;
}

void Client::answerChallenge() {
  const AuthChallenge& challenge = *challenge_;
  const auth::ClientKeys keys = auth::deriveKeys(password_, challenge.salt, challenge.iterations);
  exchange_ = {name_, auth::randomKey(), challenge.serverNonce, challenge.salt, challenge.iterations};
  serverKey_ = keys.serverKey;
  AuthReply reply;
  reply.newAccount = challenge.newAccount;
  reply.clientNonce = exchange_.clientNonce;
  reply.proof = challenge.newAccount ? keys.storedKey : auth::clientProof(keys, exchange_);
  if (challenge.newAccount) reply.serverKey = keys.serverKey;
  // A312: the session's secret - the client key of a known name, the (sent) server key of a new account
  const auth::Key& secret = challenge.newAccount ? keys.serverKey : keys.clientKey;
  if (!challenge.newAccount &&
      !newPassword_.empty()) {  // A310: the new password's keys with a fresh salt, masked (A312)
    reply.change = true;
    reply.newSalt = auth::randomSalt();
    const auth::ClientKeys nk = auth::deriveKeys(newPassword_, reply.newSalt, challenge.newIterations);
    reply.newStoredKey = nk.storedKey;
    reply.newServerKey = nk.serverKey;
    auth::xorInto(reply.newStoredKey, auth::sessionMask(secret, exchange_, "new stored key"));
    auth::xorInto(reply.newServerKey, auth::sessionMask(secret, exchange_, "new server key"));
    auth::wipe(newPassword_);
  }
  t_.send(conn_, encode(reply), Delivery::Reliable);
  t_.seal(conn_, auth::sessionKeys(secret, exchange_, true), {MsgType::Reject});
}

// A313: sign the exchange with the device key; the session's secret from X25519 with the server's value
void Client::answerWithKey() {
  const AuthChallenge& challenge = *challenge_;
  const auth::Ephemeral eph = auth::ephemeral();
  exchange_ = {name_, auth::randomKey(), challenge.serverNonce, challenge.salt, challenge.iterations};
  const auto transcript = auth::keyTranscript(exchange_, challenge.serverEph, eph.pub, deviceKey_->pub);
  const auto shared = auth::agree(eph.priv, challenge.serverEph);
  if (!shared) {
    t_.close(conn_, "bad login challenge");
    conn_ = 0;
    closeReason_ = "bad login challenge";
    state_ = State::Closed;
    return;
  }
  AuthReply reply;
  reply.keyLogin = true;
  reply.clientNonce = exchange_.clientNonce;
  reply.clientEph = eph.pub;
  reply.device = deviceKey_->pub;
  reply.signature = auth::signWith(*deviceKey_, transcript);
  t_.send(conn_, encode(reply), Delivery::Reliable);
  keyLogin_ = true;
  // a server that does not know the key asks again, for the password (plain: it has not sealed yet)
  t_.seal(conn_, auth::sessionKeys(auth::keySecret(*shared, transcript), exchange_, true),
          {MsgType::Reject, MsgType::AuthChallenge});
}

void Client::tick(int64_t nowMs) {
  if (lookup_ && state_ == State::Connecting) {
    if (auto found = lookup_->poll()) {
      lookup_.reset();
      hostUnknown_ = found->empty();
      hosts_.assign(found->rbegin(), found->rend());
      closeReason_ = "unknown host '" + address_.host + "'";
      if (!connectNext(&closeReason_)) state_ = State::Closed;
    }
  }
  std::vector<Event> ev;
  t_.poll(ev);
  for (auto& event : ev) {
    if (event.conn != conn_) continue;
    if (!t_.open(event)) {  // A312: not sealed with the session keys
      if (state_ == State::LoggingIn) {  // a server that does not know the account cannot seal its answer
        t_.close(conn_, "server proof wrong");
        conn_ = 0;
        closeReason_ = "the server could not prove that it knows this account";
        state_ = State::Closed;
        return;
      }
      continue;
    }
    switch (event.type) {
      case Event::Type::Connected: {
        Hello hello;
        hello.name = name_;
        hello.gameMode = gameMode_;
        hello.arena = arena_;
        t_.send(conn_, encode(hello), Delivery::Reliable);
        state_ = State::LoggingIn;
        break;
      }
      case Event::Type::Disconnected:
        closeReason_ = event.reason;
        conn_ = 0;
        if (state_ == State::Connecting && connectNext(nullptr)) break;  // the next address of the host name
        if (state_ != State::Rejected) state_ = State::Closed;
        break;
      case Event::Type::Message: {
        const auto type = peekType(event.data);
        if (!type) break;
        const bool again = *type == MsgType::AuthChallenge && keyLogin_ && !keyRefused_ && state_ == State::LoggingIn;
        if (again) {  // A313: the device key is not registered - the password, without the seal of the key login
          t_.unseal(conn_);
          keyLogin_ = false;
          keyRefused_ = true;
          challenge_.reset();
        }
        if (*type == MsgType::AuthChallenge && state_ == State::LoggingIn && !challenge_) {
          challenge_ = decodeAuthChallenge(event.data);
          if (!challenge_ || challenge_->iterations < auth::kMinIterations || challenge_->iterations > auth::kMaxIterations) {
            t_.close(conn_, "bad login challenge");
            conn_ = 0;
            closeReason_ = "bad login challenge";
            state_ = State::Closed;
            return;
          }
          if (challenge_->keyLogin && deviceKey_ && !keyRefused_) answerWithKey();
          else if (!password_.empty() && (!challenge_->newAccount || createAccounts)) answerChallenge();
          else state_ = State::NeedPassword;
        } else if (*type == MsgType::Welcome && state_ == State::LoggingIn) {
          if (auto welcome = decodeWelcome(event.data)) {
            // the server must know the account as well (RFC 5802 server signature), else it only pretends to
            // a key login: the sealed answer shows the server took the signature (it proves no account knowledge)
            if (!challenge_ ||
                (!keyLogin_ && !auth::equal(welcome->serverProof, auth::serverProof(serverKey_, exchange_)))) {
              t_.close(conn_, "server proof wrong");
              conn_ = 0;
              closeReason_ = "the server could not prove that it knows this account";
              state_ = State::Closed;
              return;
            }
            welcome_ = *welcome;
            state_ = State::Online;
            if (deviceKey_ && !keyLogin_) t_.send(conn_, encode(KeyAdd{deviceKey_->pub}), Delivery::Reliable);  // A313
            timeSent_ = 0;
            nextTime_ = nowMs;
          }
        } else if (*type == MsgType::Reject) {
          if (auto reject = decodeReject(event.data)) reject_ = *reject;
          state_ = State::Rejected;
        } else if (*type == MsgType::TimeReply) {
          if (auto timeReply = decodeTimeReply(event.data))
            clock_.addSample(timeReply->clientTime, timeReply->serverTime, nowMs);
        } else if (*type == MsgType::Sightings) {
          if (auto sightings = decodeSightings(event.data)) {
            for (auto& sighting : sightings->subs)
              if (sighting.station != welcome_.station) others_[sighting.station] = {sighting.state, nowMs};
            // an answer means a report was accepted: a reported jump is done (the server may ignore early reports)
            if (teleportSent_) {
              own_.flags &= ~SubState::Teleported;
              teleportSent_ = false;
            }
            if (stateInterval_ > kStateStartMs + kStateStepMs) nextState_ = 0;
            stateInterval_ = kStateStartMs;
          }
        } else if (*type == MsgType::PlayerInfo) {
          if (auto playerInfo = decodePlayerInfo(event.data)) {
            if (playerInfo->name.empty()) {
              peers_.erase(playerInfo->station);
              others_.erase(playerInfo->station);
            } else {
              peers_[playerInfo->station] = {playerInfo->name, playerInfo->city, playerInfo->cityFlags,
                                             playerInfo->beaconFlags, playerInfo->rank};
            }
          }
        } else if (*type == MsgType::GameInfo) {
          if (auto game = decodeGameInfo(event.data)) gameInfo_ = *game;
        } else if (*type == MsgType::StartInfoDone) {  // 0x8C FUN_004a8880: DAT_006427f4 = 1
          startInfoDone_ = true;
        } else if (*type == MsgType::Correction) {
          if (auto correction = decodeCorrection(event.data)) correction_ = *correction;
        } else if (*type == MsgType::Bye) {
          state_ = State::Closed;
          closeReason_ = "server closed the session";
        } else {
          inbox_.push_back(std::move(event.data));
        }
        break;
      }
    }
  }
  if (state_ == State::Online && nowMs >= nextTime_) {
    t_.send(conn_, encode(TimeRequest{nowMs}), Delivery::Unreliable);
    ++timeSent_;
    nextTime_ = nowMs + (timeSent_ < kBurst ? kBurstMs : kIntervalMs);
  }
  if (state_ == State::Online && hasOwn_ && clock_.valid() && nowMs >= nextState_) {
    SubState state = own_;
    state.netTime = clock_.serverTime(nowMs);
    t_.send(conn_, encode(state), Delivery::Unreliable);
    if (state.flags & SubState::Teleported) teleportSent_ = true;
    nextState_ = nowMs + stateInterval_;
    stateInterval_ = std::min(stateInterval_ + kStateStepMs, kStateMaxMs);
  }
}

void Client::pruneOthers(int64_t nowMs, int64_t maxAgeMs) {
  for (auto it = others_.begin(); it != others_.end();)
    it = nowMs - it->second.receivedMs > maxAgeMs ? others_.erase(it) : std::next(it);
}

void Client::leave() {
  if (lookup_) {
    lookup_.reset();
    state_ = State::Closed;
  }
  if (!conn_) return;
  if (state_ == State::Online) t_.send(conn_, encodeBye(), Delivery::Reliable);
  t_.close(conn_, "leave");
  conn_ = 0;
  state_ = State::Closed;
}

}  // namespace sarac::net
