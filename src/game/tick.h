// The game tick: the original steps every simulation in fixed 20 ms ticks (the player update FUN_004bf650, the
// torpedo ticks FUN_005244d0 / FUN_00524960, the moving objects FUN_005221c0, the remote stations FUN_00526660).
#pragma once

namespace sarac {

constexpr int kTickMs = 20;
constexpr float kTickSeconds = 0.02f;        // kTickMs in seconds for the float steps
constexpr double kTickSecondsDouble = 0.02;  // the same for the double sums

// The way in one tick at `speed` per second, computed like the original (speed * 20 / 1000 in the operand's type,
// so integer speeds truncate towards zero).
constexpr auto perTick(auto speed) { return speed * kTickMs / 1000; }

}  // namespace sarac
