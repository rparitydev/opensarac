// Pi as the code uses it. kPi / kTwoPi equal the full literals 3.14159265358979323846 / 6.283185307179586 and kPiF /
// kTwoPiF the float ones 3.14159265f / 6.2831853f, bit for bit (std::numbers). kPiShort is the 15-digit literal
// 3.14159265358979 that some routines were written with; it lies 3e-15 below pi, and switching it to kPi could move
// a rounding, so it keeps its own value.
#pragma once
#include <numbers>

namespace sarac {

constexpr double kPi = std::numbers::pi;
constexpr double kTwoPi = 2 * std::numbers::pi;
constexpr float kPiF = std::numbers::pi_v<float>;
constexpr float kTwoPiF = 2 * std::numbers::pi_v<float>;
constexpr double kPiShort = 3.14159265358979;

}  // namespace sarac
