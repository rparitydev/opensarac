// Network time. In the original every online client runs its whole game clock on the server time
// (FUN_0045ae40 -> FUN_00553ec0 -> vcncGetTime, ms); a reading earlier than the last one, or more than 1 200 000 ms
// (20 min) ahead of it, is treated as implausible and the clock continues locally from the last value.
// OpenSARAC estimates the offset to the server with request/reply samples (TimeRequest/TimeReply) and keeps the same
// guarantees: monotonic, implausible readings ignored. docs/protocol.md
#pragma once
#include <cstdint>
#include <deque>

namespace sarac::net {

class ClockSync {
public:
  static constexpr int64_t kImplausibleMs = 1200000;  // original: 0x124F81 - 1
  static constexpr int64_t kStepMs = 500;              // larger corrections jump, smaller ones are slewed
  static constexpr int64_t kSlewMs = 10;               // per sample
  static constexpr size_t kWindow = 8;                 // samples kept; the one with the smallest round trip wins
  // own: the clock is used (position reports) only from this many samples on - a single sample with a
  // one-sided delay puts it up to half its round trip ahead, and the monotonic clock then holds that lead
  static constexpr size_t kMinSamples = 3;

  // t0 = local send time, server = server time in the reply, t1 = local receive time (all ms).
  // Returns false if the sample was rejected (negative round trip, implausible jump).
  bool addSample(int64_t t0, int64_t server, int64_t t1);
  bool valid() const { return valid_ && window_.size() >= kMinSamples; }
  int64_t offset() const { return applied_; }  // server - local, as applied
  int64_t targetOffset() const { return target_; }
  int64_t roundTrip() const { return bestRtt_; }
  // Server time for local time `now`: never smaller than an earlier result.
  int64_t serverTime(int64_t now);

private:
  struct Sample { int64_t rtt, offset; };
  std::deque<Sample> window_;
  bool valid_ = false;
  int64_t applied_ = 0, target_ = 0, bestRtt_ = -1, last_ = INT64_MIN;
};

}  // namespace sarac::net
