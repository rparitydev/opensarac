#include "net/clock.h"

#include <algorithm>

namespace sarac::net {

bool ClockSync::addSample(int64_t t0, int64_t server, int64_t t1) {
  const int64_t rtt = t1 - t0;
  if (rtt < 0) return false;
  // the server stamped its time somewhere in the round trip: assume the middle
  const int64_t off = server + rtt / 2 - t1;
  if (valid_ && (off - applied_ > kImplausibleMs || applied_ - off > kImplausibleMs)) return false;
  window_.push_back({rtt, off});
  if (window_.size() > kWindow) window_.pop_front();
  const auto best = std::min_element(window_.begin(), window_.end(),
                                     [](const Sample& lhs, const Sample& rhs) { return lhs.rtt < rhs.rtt; });
  target_ = best->offset;
  bestRtt_ = best->rtt;
  if (!valid_) {
    applied_ = target_;
    valid_ = true;
  } else {
    const int64_t offsetMs = target_ - applied_;
    if (offsetMs > kStepMs || offsetMs < -kStepMs) applied_ = target_;
    else applied_ += std::clamp(offsetMs, -kSlewMs, kSlewMs);
  }
  return true;
}

int64_t ClockSync::serverTime(int64_t now) {
  const int64_t correctedMs = now + applied_;
  last_ = std::max(last_, correctedMs);  // a backward correction holds the clock instead of turning it back
  return last_;
}

}  // namespace sarac::net
