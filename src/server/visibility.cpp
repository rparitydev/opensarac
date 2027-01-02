#include "server/visibility.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace sarac::server {

int32_t wrapDelta(int32_t from, int32_t to) {
  int64_t delta = (static_cast<int64_t>(to) - from) % net::kWorldSize;
  if (delta >= net::kWorldSize / 2) delta -= net::kWorldSize;
  if (delta < -net::kWorldSize / 2) delta += net::kWorldSize;
  return static_cast<int32_t>(delta);
}

int squareX(int32_t x) { return (x >> 16) & 63; }

int64_t sumDistance(const int32_t from[3], const int32_t to[3]) {
  return std::llabs(wrapDelta(from[0], to[0])) + std::llabs(static_cast<int64_t>(to[1]) - from[1]) +
         std::llabs(wrapDelta(from[2], to[2]));
}

bool neighbourSquares(const int32_t from[3], const int32_t to[3]) {
  auto near = [](int fromSquare, int toSquare) {
    const int delta = (toSquare - fromSquare + 64) % 64;
    return delta <= 1 || delta == 63;
  };
  return near(squareX(from[0]), squareX(to[0])) && near(squareX(from[2]), squareX(to[2]));
}

size_t answerBudget(int64_t dtMs, int rateBytesPerSec) {
  if (dtMs <= 0) return 0;
  const int64_t count = dtMs * rateBytesPerSec / 38000;
  return static_cast<size_t>(std::clamp<int64_t>(count, 1, static_cast<int64_t>(net::kMaxSightings)));
}

std::vector<uint16_t> selectVisible(const int32_t receiver[3], const std::vector<Candidate>& cands, size_t maxCount) {
  struct Pick { int64_t key; uint16_t station; };
  std::vector<Pick> picks;
  for (const auto& cand : cands) {
    if (!cand.newForReceiver || !neighbourSquares(receiver, cand.pos)) continue;
    const int64_t distance = sumDistance(receiver, cand.pos);
    if (distance > kSightRange) continue;
    // **assumption** A208: key = distance/100 + server ms of the last transmission (never sent = 0): nearest and
    // longest-waiting first
    picks.push_back({distance / 100 + cand.lastSentMs, cand.station});
  }
  std::stable_sort(picks.begin(), picks.end(), [](const Pick& lhs, const Pick& rhs) { return lhs.key < rhs.key; });
  std::vector<uint16_t> out;
  for (size_t i = 0; i < picks.size() && i < maxCount; ++i) out.push_back(picks[i].station);
  return out;
}

bool plausibleMove(const net::SubState& from, const net::SubState& to, int maxSpeedCmPerS) {
  if (to.flags & net::SubState::Teleported) return true;
  const int64_t dt = std::max<int64_t>(to.netTime - from.netTime, 0);
  const int64_t dx = wrapDelta(from.pos[0], to.pos[0]), dz = wrapDelta(from.pos[2], to.pos[2]);
  const int64_t dy = static_cast<int64_t>(to.pos[1]) - from.pos[1];
  const double dist = std::sqrt(static_cast<double>(dx * dx + dy * dy + dz * dz));
  // **assumption** A208: slack 500 cm for rounding and interpolation
  return dist <= static_cast<double>(maxSpeedCmPerS) * static_cast<double>(dt) / 1000.0 + 500.0;
}

}  // namespace sarac::server
