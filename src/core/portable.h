// Small portability helpers: the POSIX calls the code uses, also on Windows.
#pragma once

#include <cctype>
#include <ctime>
#include <string_view>

namespace sarac {

inline std::tm localTime(std::time_t t) {
  std::tm r{};
#ifdef _WIN32
  localtime_s(&r, &t);
#else
  localtime_r(&t, &r);
#endif
  return r;
}

inline std::tm utcTime(std::time_t t) {
  std::tm r{};
#ifdef _WIN32
  gmtime_s(&r, &t);
#else
  gmtime_r(&t, &r);
#endif
  return r;
}

// strcasecmp(a, b) == 0 for ASCII
inline bool equalsNoCase(std::string_view a, std::string_view b) {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i)
    if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i]))) return false;
  return true;
}

}  // namespace sarac
