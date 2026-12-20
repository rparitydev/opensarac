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
  const auto a = parseAddress(address);
  if (!a) {
    if (err) *err = "invalid address '" + address + "'";
    return false;
  }
  address_ = *a;
  lookup_.reset();
  hosts_.clear();
  hostUnknown_ = false;
  conn_ = 0;
  if (a->numeric) {
    hosts_ = {a->host};
    if (!connectNext(err)) return false;
  } else {
    lookup_.emplace(a->host, lookup);
  }
  name_ = name;
  gameMode_ = gameMode;
  arena_ = arena;
  state_ = State::Connecting;
  challenge_.reset();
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
    const Address a{hosts_.back(), address_.port, true};
    hosts_.pop_back();
    conn_ = t_.connect(a.str(), err);
  }
  return conn_ != 0;
}

bool Client::providePassword(const std::string& p) {
  if (state_ != State::NeedPassword || !challenge_ || p.empty() ||
      (challenge_->newAccount && !auth::validPassword(p)))
    return false;
  password_ = p;
  state_ = State::LoggingIn;
  answerChallenge();
  return true;
}

void Client::answerChallenge() {
  const AuthChallenge& c = *challenge_;
  const auth::ClientKeys keys = auth::deriveKeys(password_, c.salt, c.iterations);
  exchange_ = {name_, auth::randomKey(), c.serverNonce, c.salt, c.iterations};
  serverKey_ = keys.serverKey;
  AuthReply r;
  r.newAccount = c.newAccount;
  r.clientNonce = exchange_.clientNonce;
  r.proof = c.newAccount ? keys.storedKey : auth::clientProof(keys, exchange_);
  if (c.newAccount) r.serverKey = keys.serverKey;
  t_.send(conn_, encode(r), Delivery::Reliable);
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
  for (auto& e : ev) {
    if (e.conn != conn_) continue;
    switch (e.type) {
      case Event::Type::Connected: {
        Hello h;
        h.name = name_;
        h.gameMode = gameMode_;
        h.arena = arena_;
        t_.send(conn_, encode(h), Delivery::Reliable);
        state_ = State::LoggingIn;
        break;
      }
      case Event::Type::Disconnected:
        closeReason_ = e.reason;
        conn_ = 0;
        if (state_ == State::Connecting && connectNext(nullptr)) break;  // the next address of the host name
        if (state_ != State::Rejected) state_ = State::Closed;
        break;
      case Event::Type::Message: {
        const auto type = peekType(e.data);
        if (!type) break;
        if (*type == MsgType::AuthChallenge && state_ == State::LoggingIn && !challenge_) {
          challenge_ = decodeAuthChallenge(e.data);
          if (!challenge_ || challenge_->iterations < auth::kMinIterations || challenge_->iterations > auth::kMaxIterations) {
            t_.close(conn_, "bad login challenge");
            conn_ = 0;
            closeReason_ = "bad login challenge";
            state_ = State::Closed;
            return;
          }
          if (!password_.empty() && (!challenge_->newAccount || createAccounts)) answerChallenge();
          else state_ = State::NeedPassword;
        } else if (*type == MsgType::Welcome && state_ == State::LoggingIn) {
          if (auto w = decodeWelcome(e.data)) {
            // the server must know the account as well (RFC 5802 server signature), else it only pretends to
            if (!challenge_ || !auth::equal(w->serverProof, auth::serverProof(serverKey_, exchange_))) {
              t_.close(conn_, "server proof wrong");
              conn_ = 0;
              closeReason_ = "the server could not prove that it knows this account";
              state_ = State::Closed;
              return;
            }
            welcome_ = *w;
            state_ = State::Online;
            timeSent_ = 0;
            nextTime_ = nowMs;
          }
        } else if (*type == MsgType::Reject) {
          if (auto r = decodeReject(e.data)) reject_ = *r;
          state_ = State::Rejected;
        } else if (*type == MsgType::TimeReply) {
          if (auto r = decodeTimeReply(e.data)) clock_.addSample(r->clientTime, r->serverTime, nowMs);
        } else if (*type == MsgType::Sightings) {
          if (auto m = decodeSightings(e.data)) {
            for (auto& s : m->subs)
              if (s.station != welcome_.station) others_[s.station] = {s.state, nowMs};
            // an answer means a report was accepted: a reported jump is done (the server may ignore early reports)
            if (teleportSent_) {
              own_.flags &= ~SubState::Teleported;
              teleportSent_ = false;
            }
            if (stateInterval_ > kStateStartMs + kStateStepMs) nextState_ = 0;
            stateInterval_ = kStateStartMs;
          }
        } else if (*type == MsgType::PlayerInfo) {
          if (auto p = decodePlayerInfo(e.data)) {
            if (p->name.empty()) {
              peers_.erase(p->station);
              others_.erase(p->station);
            } else {
              peers_[p->station] = {p->name, p->city, p->cityFlags, p->beaconFlags, p->rank};
            }
          }
        } else if (*type == MsgType::GameInfo) {
          if (auto g = decodeGameInfo(e.data)) gameInfo_ = *g;
        } else if (*type == MsgType::StartInfoDone) {  // 0x8C FUN_004a8880: DAT_006427f4 = 1
          startInfoDone_ = true;
        } else if (*type == MsgType::Correction) {
          if (auto m = decodeCorrection(e.data)) correction_ = *m;
        } else if (*type == MsgType::Bye) {
          state_ = State::Closed;
          closeReason_ = "server closed the session";
        } else {
          inbox_.push_back(std::move(e.data));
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
    SubState s = own_;
    s.netTime = clock_.serverTime(nowMs);
    t_.send(conn_, encode(s), Delivery::Unreliable);
    if (s.flags & SubState::Teleported) teleportSent_ = true;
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
