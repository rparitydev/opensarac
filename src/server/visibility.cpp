#include "server/visibility.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace sarac::server {

int32_t wrapDelta(int32_t a, int32_t b) {
  int64_t d = (static_cast<int64_t>(b) - a) % net::kWorldSize;
  if (d >= net::kWorldSize / 2) d -= net::kWorldSize;
  if (d < -net::kWorldSize / 2) d += net::kWorldSize;
  return static_cast<int32_t>(d);
}

int squareX(int32_t x) { return (x >> 16) & 63; }

int64_t sumDistance(const int32_t a[3], const int32_t b[3]) {
  return std::llabs(wrapDelta(a[0], b[0])) + std::llabs(static_cast<int64_t>(b[1]) - a[1]) +
         std::llabs(wrapDelta(a[2], b[2]));
}

bool neighbourSquares(const int32_t a[3], const int32_t b[3]) {
  auto near = [](int s, int t) {
    const int d = (t - s + 64) % 64;
    return d <= 1 || d == 63;
  };
  return near(squareX(a[0]), squareX(b[0])) && near(squareX(a[2]), squareX(b[2]));
}

size_t answerBudget(int64_t dtMs, int rateBytesPerSec) {
  if (dtMs <= 0) return 0;
  const int64_t n = dtMs * rateBytesPerSec / 38000;
  return static_cast<size_t>(std::clamp<int64_t>(n, 1, static_cast<int64_t>(net::kMaxSightings)));
}

std::vector<uint16_t> selectVisible(const int32_t receiver[3], const std::vector<Candidate>& cands, size_t maxCount) {
  struct Pick { int64_t key; uint16_t station; };
  std::vector<Pick> picks;
  for (const auto& c : cands) {
    if (!c.newForReceiver || !neighbourSquares(receiver, c.pos)) continue;
    const int64_t d = sumDistance(receiver, c.pos);
    if (d > kSightRange) continue;
    // **assumption** A208: key = distance/100 + server ms of the last transmission (never sent = 0): nearest and
    // longest-waiting first
    picks.push_back({d / 100 + c.lastSentMs, c.station});
  }
  std::stable_sort(picks.begin(), picks.end(), [](const Pick& a, const Pick& b) { return a.key < b.key; });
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
