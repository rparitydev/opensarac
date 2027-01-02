// A323 (own addition): what the server does when the database refuses a write (disk full, locked file, lost
// connection). The original server ignores such errors; then credits or a refinery's state were lost without a
// trace while the server went on with them in memory. Here each failed write is counted (dbErrors), logged and kept
// to be done again: a state write (a refinery, a player's record) until it succeeds, reading the state at that time;
// a booking (credits for an absent player, a money record, a score, the refinery bonus) exactly once, in order.
#include "server/server.h"

namespace sarac::server {

bool Server::store(const std::string& what, Retry retry, const std::function<void()>& write) {
  try {
    write();
    if (retry == Retry::LatestState) pendingStates_.erase(what);  // a delayed older write of it is not needed now
    return true;
  } catch (const db::Error& e) {
    ++dbErrors_;
    if (retry == Retry::LatestState) pendingStates_[what] = write;
    if (retry == Retry::Booking) pendingBookings_.emplace_back(what, write);
    if (log_)
      log_("database: " + what + " not written (" + e.what() + ")" +
           (retry == Retry::NoRetry ? "" : " - written again later"));
    return false;
  }
}

void Server::retryWrites(int64_t nowMs, bool force) {
  if (pendingStates_.empty() && pendingBookings_.empty()) return;
  if (!force && nowMs < nextRetryMs_) return;
  nextRetryMs_ = nowMs + kRetryMs;
  const size_t before = pendingWrites();
  for (auto it = pendingStates_.begin(); it != pendingStates_.end();) {
    try {
      it->second();
      it = pendingStates_.erase(it);
    } catch (const db::Error&) {
      ++it;
    }
  }
  size_t done = 0;  // bookings in their order: the first that fails again keeps its place and the ones after it
  for (; done < pendingBookings_.size(); ++done) {
    try {
      pendingBookings_[done].second();
    } catch (const db::Error&) {
      break;
    }
  }
  pendingBookings_.erase(pendingBookings_.begin(), pendingBookings_.begin() + static_cast<std::ptrdiff_t>(done));
  if (log_ && pendingWrites() < before)
    log_("database: " + std::to_string(before - pendingWrites()) + " delayed writes done, " +
         std::to_string(pendingWrites()) + " still waiting");
}

void Server::saveRefineryNow(int refinery) {
  store("refinery " + std::to_string(refinery), Retry::LatestState,
        [this, refinery] { saveRefineries(db_, refineries_, refinery); });
}

void Server::savePlayerNow(uint32_t playerIndex) {
  store("player " + std::to_string(playerIndex), Retry::LatestState, [this, playerIndex] {
    for (auto& [conn, session] : sessions_)
      if (session.loggedIn && session.player.index == playerIndex) {
        players_.update(session.player);
        return;
      }
    // gone: the logout stored the record (its own write)
  });
}

}  // namespace sarac::server
