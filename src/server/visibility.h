// Who sees whom, as in the original server: world 0x400000 per axis wrapping in x and z, 64 x 64 squares (bits 16..21 of x
// and z), candidates from the own and the 8 neighbouring squares, sum distance |dx|+|dy|+|dz| <= 99 999, only stations
// with a new state since the last transmission to the receiver, ordered by distance/100 + "last sent to him", at most
// min(11, dt * rate / 38 000) per answer. Plus the own plausibility check of a reported move (A208).
// docs/server.md
#pragma once
#include <cstdint>
#include <vector>

#include "net/protocol.h"

namespace sarac::server {

constexpr int64_t kSightRange = 99999;    // original, sum distance
constexpr int64_t kMinReportMs = 250;     // original: at most one accepted report per 250 ms (0xF9 time units)
constexpr int64_t kFreshMs = 4000;        // original: a foreign submarine is "fresh" while its report is younger

int32_t wrapDelta(int32_t from, int32_t to);  // b - a in x/z, shortest way around the world
int squareX(int32_t x);                   // 0..63
int64_t sumDistance(const int32_t from[3], const int32_t to[3]);
bool neighbourSquares(const int32_t from[3], const int32_t to[3]);  // same or one of the 8 neighbours (wrapping)

struct Candidate {
  uint16_t station = 0;
  const int32_t* pos = nullptr;
  bool newForReceiver = false;  // state changed since the last transmission to the receiver
  int64_t lastSentMs = 0;       // server time of the last transmission to the receiver (0 = never)
};
// Stations to send, in order. maxCount = min(11, dtMs * rateBytesPerSec / 38000), at least 1 if dtMs > 0.
std::vector<uint16_t> selectVisible(const int32_t receiver[3], const std::vector<Candidate>& cands, size_t maxCount);
size_t answerBudget(int64_t dtMs, int rateBytesPerSec);

// Own plausibility check: distance covered between two accepted reports must fit the speed limit (plus a fixed slack
// for rounding and turn-of-world); teleports bypass it.
bool plausibleMove(const net::SubState& from, const net::SubState& to, int maxSpeedCmPerS);

}  // namespace sarac::server
