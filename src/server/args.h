// The command line of sarac_server (docs/server.md):
//   sarac_server [--config <file>] [--data <game dir>] [--port <n>] [--db <url>] [--mode <game mode>]
//   sarac_server [--config <file>] [--db <url>] --reset-password <agent>   (the next login sets a new password)
#pragma once
#include <string>
#include <vector>

#include "server/config.h"

namespace sarac::server {

struct ServerArgs {
  bool version = false;       // --version: print the version and stop (the arguments after it are not read)
  bool usage = false;         // an unknown or incomplete argument: print the usage
  std::string dataDir;        // --data
  std::string resetPassword;  // --reset-password <agent>
};

// Reads the arguments after the program name into cfg (a --config file is loaded where it stands, so later arguments
// override it) and out. False for a usage error (out.usage), an invalid number (--port 1..65535, --mode 0..255) or a
// config file that does not load (*err says why).
bool parseServerArgs(const std::vector<std::string>& args, Config& cfg, ServerArgs& out, std::string* err);

}  // namespace sarac::server
