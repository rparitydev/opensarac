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

#include "core/game_install.h"
#include "core/vfs.h"
#include "net/message.h"
#include "opensarac_version.h"
#include "net/transport.h"
#include "server/accounts.h"
#include "server/db/schema.h"
#include "server/server.h"

namespace {
std::atomic<bool> gStop{false};
void onSignal(int) { gStop = true; }
}  // namespace

int main(int argc, char** argv) {
  using namespace sarac;
  server::Config cfg;
  std::string err, dataArg, resetName;
  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    const bool more = i + 1 < argc;
    if (a == "--version") {
      std::printf("sarac_server (OpenSARAC) %s, protocol %u\n", OPENSARAC_VERSION, unsigned(net::kProtocolVersion));
      return 0;
    }
    if (a == "--config" && more) {
      if (!server::loadConfig(argv[++i], cfg, &err)) {
        std::fprintf(stderr, "config: %s\n", err.c_str());
        return 2;
      }
    } else if (a == "--data" && more) {
      dataArg = argv[++i];
    } else if (a == "--port" && more) {
      cfg.port = static_cast<uint16_t>(std::atoi(argv[++i]));
    } else if (a == "--db" && more) {
      cfg.database = argv[++i];
    } else if (a == "--reset-password" && more) {
      resetName = argv[++i];
    } else if (a == "--mode" && more) {
      cfg.gameMode = std::atoi(argv[++i]);
    } else {
      std::fprintf(stderr, "usage: %s [--version] [--config <file>] [--data <game dir>] [--port <n>] [--db <url>] [--mode <game mode>]\n"
                           "       %s [--config <file>] [--db <url>] --reset-password <agent>\n",
                   argv[0], argv[0]);
      return 2;
    }
  }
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
    for (const std::string& n : inst.notes) std::fprintf(stderr, "game data: %s\n", n.c_str());
    cfg.gameDir = where.dir.string();
    if (auto v = Vfs::open(where.dir, nullptr))  // the edition only names the data; the rules do not depend on it
      std::printf("game data: %s - %s%s%s\n", cfg.gameDir.c_str(), chooseEdition(*v, std::nullopt).describe().c_str(),
                  inst.version.empty() ? "" : ", ", inst.version.c_str());
  }
  // the server's own rule files (EconomyDir) - the configured / built-in directory, else next to the
  // program as installed (<prefix>/bin + <prefix>/share/opensarac/config/server) or unpacked (config/server)
  {
    namespace fs = std::filesystem;
    std::error_code ec;
    if (!fs::exists(fs::path(cfg.economyDir) / "prices.cfg", ec)) {
      const fs::path exe = fs::absolute(fs::path(argv[0]), ec).parent_path();
      for (const fs::path& p : {exe / "../share/opensarac/config/server", exe / "config/server", exe / "../config/server"})
        if (fs::exists(p / "prices.cfg", ec)) {
          cfg.economyDir = fs::weakly_canonical(p, ec).string();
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
