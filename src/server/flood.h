// Flood limit of the radio (A284): a token bucket per player for the messages a human types (ChatSay,
// ChatPrivate, ChatFind, ReportPlayer). The original server relays them without a limit; the original client sends
// them only on an input (Enter / a button), so an honest player stays far below the rate. docs/server.md
#pragma once
#include <algorithm>
#include <cstdint>

namespace sarac::server {

struct TokenBucket {
  double tokens = -1;  // < 0: new (full)
  int64_t lastMs = 0;
  // one message at nowMs: refilled with perMinute tokens per minute up to burst; false = none left (dropped)
  bool take(int64_t nowMs, int perMinute, int burst) {
    if (tokens < 0) {
      tokens = burst;
      lastMs = nowMs;
    }
    if (nowMs > lastMs) tokens = std::min(double(burst), tokens + double(nowMs - lastMs) * perMinute / 60000.0);
    lastMs = std::max(lastMs, nowMs);
    if (tokens < 1) return false;
    tokens -= 1;
    return true;
  }
};

}  // namespace sarac::server
