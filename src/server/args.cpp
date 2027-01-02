#include "server/args.h"

#include "core/parse_number.h"

namespace sarac::server {

bool parseServerArgs(const std::vector<std::string>& args, Config& cfg, ServerArgs& out, std::string* err) {
  // the value after an option, as a number within [lo, hi]; otherwise *err names the option
  const auto number = [&](const std::string& option, const std::string& text, long long lo, long long hi) {
    const std::optional<long long> value = parseInteger(text, lo, hi);
    if (!value && err)
      *err = "invalid value for " + option + ": \"" + text + "\" (" + std::to_string(lo) + ".." + std::to_string(hi) + ")";
    return value;
  };
  for (size_t i = 0; i < args.size(); ++i) {
    const std::string& arg = args[i];
    const bool more = i + 1 < args.size();
    if (arg == "--version") {
      out.version = true;
      return true;
    }
    if (arg == "--config" && more) {
      std::string why;
      if (!loadConfig(args[++i], cfg, &why)) {
        if (err) *err = "config: " + why;
        return false;
      }
    } else if (arg == "--data" && more) {
      out.dataDir = args[++i];
    } else if (arg == "--port" && more) {
      const auto port = number(arg, args[++i], 1, 65535);  // the same bounds as Port in the config file
      if (!port) return false;
      cfg.port = static_cast<uint16_t>(*port);
    } else if (arg == "--db" && more) {
      cfg.database = args[++i];
    } else if (arg == "--reset-password" && more) {
      out.resetPassword = args[++i];
    } else if (arg == "--mode" && more) {
      const auto mode = number(arg, args[++i], 0, 255);  // the same bounds as GameMode in the config file
      if (!mode) return false;
      cfg.gameMode = static_cast<int>(*mode);
    } else {
      out.usage = true;
      return false;
    }
  }
  return true;
}

}  // namespace sarac::server
