// sarac_server: headless OpenSARAC server. docs/server.md
//   sarac_server [--config <file>] [--data <game dir>] [--port <n>] [--db <url>] [--mode <game mode>]
//   sarac_server [--config <file>] [--db <url>] --reset-password <agent>   (the next login sets a new password)
// The game directory: --data, else GameDir of the config, else OPENSARAC_DATA / the user config (core/game_install.h).
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

#include "core/game_install.h"
#include "core/vfs.h"
#include "net/message.h"
#include "opensarac_version.h"
#include "net/transport.h"
#include "server/accounts.h"
#include "server/args.h"
#include "server/db/schema.h"
#include "server/server.h"

namespace {
std::atomic<bool> gStop{false};
void onSignal(int) { gStop = true; }
}  // namespace

int main(int argc, char** argv) {
  using namespace sarac;
  server::Config cfg;
  server::ServerArgs args;
  std::string err;
  if (!server::parseServerArgs(std::vector<std::string>(argv + 1, argv + argc), cfg, args, &err)) {
    if (args.usage)
      std::fprintf(stderr, "usage: %s [--version] [--config <file>] [--data <game dir>] [--port <n>] [--db <url>] [--mode <game mode>]\n"
                           "       %s [--config <file>] [--db <url>] --reset-password <agent>\n",
                   argv[0], argv[0]);
    else
      std::fprintf(stderr, "%s\n", err.c_str());
    return 2;
  }
  if (args.version) {
    std::printf("sarac_server (OpenSARAC) %s, protocol %u\n", OPENSARAC_VERSION, unsigned(net::kProtocolVersion));
    return 0;
  }
  const std::string& dataArg = args.dataDir;
  const std::string& resetName = args.resetPassword;
  if (!resetName.empty()) {  // A303: works while the server runs, too (it reads the account at every login)
    try {
      auto db = db::open(cfg.database);
      if (db::storedSchemaVersion(*db) != db::schemaVersion()) {
        std::fprintf(stderr, "%s: not a database of this server version (start the server once first)\n", cfg.database.c_str());
        return 1;
      }
      const bool done = server::AccountStore(*db).remove(resetName);
      std::printf(done ? "password of '%s' removed - the next login with this name sets a new one\n"
                       : "no password stored for '%s'\n", resetName.c_str());
      return done ? 0 : 1;
    } catch (const std::exception& e) {
      std::fprintf(stderr, "error: %s\n", e.what());
      return 1;
    }
  }
  // the user's own installation of the original game (core/game_install.h); the config's GameDir counts like --data
  {
    const install::Located where = install::locate(!dataArg.empty() ? dataArg : cfg.gameDir, argv[0]);
    const install::Check inst = install::check(where.dir);
    if (!inst.ok) {
      std::fprintf(stderr, "%s", install::howTo(where, inst).c_str());
      std::fprintf(stderr, "  - the server also reads \"GameDir = <game directory>\" from its --config file\n");
      return 2;
    }
    for (const std::string& note : inst.notes) std::fprintf(stderr, "game data: %s\n", note.c_str());
    cfg.gameDir = where.dir.string();
    if (auto vfs = Vfs::open(where.dir, nullptr))  // the edition only names the data; the rules do not depend on it
      std::printf("game data: %s - %s%s%s\n", cfg.gameDir.c_str(), chooseEdition(*vfs, std::nullopt).describe().c_str(),
                  inst.version.empty() ? "" : ", ", inst.version.c_str());
  }
  // the server's own rule files (EconomyDir) - the configured / built-in directory, else next to the
  // program as installed (<prefix>/bin + <prefix>/share/opensarac/config/server) or unpacked (config/server)
  {
    namespace fs = std::filesystem;
    std::error_code ec;
    if (!fs::exists(fs::path(cfg.economyDir) / "prices.cfg", ec)) {
      const fs::path exe = fs::absolute(fs::path(argv[0]), ec).parent_path();
      for (const fs::path& dir :
           {exe / "../share/opensarac/config/server", exe / "config/server", exe / "../config/server"})
        if (fs::exists(dir / "prices.cfg", ec)) {
          cfg.economyDir = fs::weakly_canonical(dir, ec).string();
          break;
        }
    }
  }
  if (!net::initNetworking(&err)) {
    std::fprintf(stderr, "network: %s\n", err.c_str());
    return 1;
  }
  int rc = 0;
  try {
    auto db = db::open(cfg.database);
    auto transport = net::createTransport();
    server::Server srv(cfg, *db, *transport);
    srv.setLog([](const std::string& line) {  // A323: failed database writes
      std::fprintf(stderr, "%s\n", line.c_str());
      std::fflush(stderr);
    });
    if (!srv.start(std::time(nullptr), &err)) {
      std::fprintf(stderr, "start: %s\n", err.c_str());
      rc = 1;
    } else {
      std::printf("sarac_server: game mode %d, port %u, database %s, up to %d players\n", cfg.gameMode, cfg.port,
                  cfg.database.c_str(), cfg.playerLimit());
      std::fflush(stdout);
      std::signal(SIGINT, onSignal);
      std::signal(SIGTERM, onSignal);
      const auto t0 = std::chrono::steady_clock::now();
      int online = -1;
      while (!gStop) {
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0);
        srv.tick(ms.count(), std::time(nullptr));
        if (srv.onlineCount() != online) {
          online = srv.onlineCount();
          std::printf("players online: %d\n", online);
          std::fflush(stdout);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
      }
      srv.stop(std::time(nullptr));
      std::printf("sarac_server: stopped\n");
    }
  } catch (const std::exception& e) {
    std::fprintf(stderr, "error: %s\n", e.what());
    rc = 1;
  }
  net::shutdownNetworking();
  return rc;
}
