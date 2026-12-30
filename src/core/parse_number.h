// Numbers typed by people (command line, configuration files): the whole text must be the number and it must lie
// within the given bounds - "70000" for a port, "abc" or "44x" give no value instead of another one.
#pragma once
#include <cctype>
#include <cerrno>
#include <cstdlib>
#include <optional>
#include <string>

namespace sarac {

// a decimal integer (an optional sign, then digits only) within [lo, hi]
inline std::optional<long long> parseInteger(const std::string& text, long long lo, long long hi) {
  if (text.empty() || std::isspace(static_cast<unsigned char>(text.front()))) return std::nullopt;
  errno = 0;
  char* end = nullptr;
  const long long value = std::strtoll(text.c_str(), &end, 10);
  if (errno == ERANGE || end != text.c_str() + text.size() || value < lo || value > hi) return std::nullopt;
  return value;
}

// a decimal number such as "2.5" within [lo, hi]
inline std::optional<double> parseDecimal(const std::string& text, double lo, double hi) {
  if (text.empty() || std::isspace(static_cast<unsigned char>(text.front()))) return std::nullopt;
  errno = 0;
  char* end = nullptr;
  const double value = std::strtod(text.c_str(), &end);
  if (errno == ERANGE || end != text.c_str() + text.size() || !(value >= lo && value <= hi)) return std::nullopt;
  return value;
}

}  // namespace sarac
