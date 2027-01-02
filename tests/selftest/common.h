// Self test: shared helpers, switches and results of all sections (tests/selftest/*.cpp)
//   sarac_selftest <game dir>
#pragma once
#include <cstdio>
#include <cstdlib>
#include <vector>
#include <string>

#include "opensarac_version.h"
#include "core/sprite.h"
#include "core/catalog.h"
#include "core/dialog.h"
#include "core/font.h"
#include "core/object.h"
#include "core/image.h"
#include "core/textfile.h"
#include "core/game_install.h"
#include "core/vfs.h"
#include "core/own_texts.h"
#include "core/edition.h"
#include "core/terrain.h"
#include "game/move_rules.h"
#include "game/hud.h"
#include "game/socrates.h"
#include "game/private_chat.h"
#include "game/trade.h"
#include "game/report.h"
#include "game/city_news.h"
#include "game/radio.h"
#include "game/ui.h"
#include "game/audio.h"
#include "game/flow.h"
#include "game/moneylog.h"
#include "game/world.h"
#include "test_world.h"
#include "game/save.h"
#include "game/sub.h"
#include "game/ship.h"
#include "game/cargo.h"
#include "game/cheats.h"
#include "game/lifesupport.h"
#include "game/weapons.h"
#include "game/blast_rules.h"
#include "game/animals.h"
#include "game/refineries.h"
#include "game/refinery_ui.h"
#include "game/keymap.h"
#include "game/keyhelp.h"
#include "game/itemhelp.h"
#include "game/midi.h"
#include "game/outposts.h"
#include "server/city_economy.h"
#include "server/economy_store.h"
#include "server/db/database.h"
#include "server/db/schema.h"
#include "server/players.h"
#include "net/transport.h"
#include "net/protocol.h"
#include "net/clock.h"
#include "net/client.h"
#include "net/game_bridge.h"
#include "online/session.h"
#include "server/server.h"
#include "server/reports.h"
#include "server/mine_store.h"
#include "server/refinery_board.h"
#include "server/refinery_store.h"
#include "server/transports.h"
#include "server/config.h"
#include "server/visibility.h"
#include "server/ram_check.h"
#include "server/weapon_check.h"
#include "server/tower_check.h"
#include "server/crash_check.h"
#include "game/animal_chase.h"
#include "server/mines.h"
#include "server/animals.h"
#include <deque>
#include <thread>
#include <random>
#include <cmath>
#include <cstdlib>
#include <cstring>
// the few POSIX calls of the self test (stdout redirection, process id) on Windows
// (functions, not macros: a macro named close would also rename every member function close)
#ifdef _WIN32
#include <io.h>
#include <process.h>
inline int sysDup(int fd) { return _dup(fd); }
inline int sysDup2(int from, int to) { return _dup2(from, to); }
inline int sysFileno(FILE* f) { return _fileno(f); }
inline int sysClose(int fd) { return _close(fd); }
inline int sysPid() { return _getpid(); }
#else
#include <unistd.h>
inline int sysDup(int fd) { return dup(fd); }
inline int sysDup2(int from, int to) { return dup2(from, to); }
inline int sysFileno(FILE* f) { return fileno(f); }
inline int sysClose(int fd) { return close(fd); }
inline int sysPid() { return static_cast<int>(getpid()); }
#endif
#include "core/fixmath.h"
#include "game/moves.h"
#include "game/inventory.h"
#include "server/game_data.h"
#include "game/debris.h"
#include <set>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>
#include <chrono>
#include <map>

using namespace sarac;

// Output: the details go to a temporary file; on success only a summary line is printed, with --verbose (or
// OPENSARAC_TEST_VERBOSE=1) or on a failure the whole protocol (converted to UTF-8: game texts are Latin-1).
//
// Selection: every test block is a section with the names of the results it sets (section({...})).
//   --only a,b*     only sections whose result name matches one of the patterns (* and ?)
//   --shard i/N     only the sections of group i of N (assignment kShardOf below, balanced by --times)
//   --list          print the result names and exit
//   --times         print the run time per section (sorted)
// Results of skipped sections do not count; ctest runs the N shards as separate tests (ctest -j).
// the temporary directory of this process, removed at its end: several self tests may run at the same time
inline const std::filesystem::path& tmpDir() {
  struct Dir {
    std::filesystem::path path = std::filesystem::temp_directory_path() / ("opensarac_selftest_" + std::to_string(sysPid()));
    Dir() {
      std::error_code ec;
      std::filesystem::remove_all(path, ec);  // left by a crashed run with the same process id
      std::filesystem::create_directories(path);
    }
    ~Dir() {
      std::error_code ec;
      std::filesystem::remove_all(path, ec);
    }
  };
  static const Dir dir;
  return dir.path;
}

namespace selftest {
// Load tests (soak, soak2): the scripted clients and the server run on a simulated clock while GameNetworkingSockets
// carries the messages in real time. Under the load of the parallel shards a message could arrive several simulated
// steps late (an honest move refused, a clock sample from the future). SyncNet counts the messages in flight of the
// transports it wrapped; settle() waits in real time until all of them have arrived (prefetched into the receiver's
// buffer), so every hop takes exactly one simulated step whatever the machine's load. Messages that never arrive
// (sent to a connection closed meanwhile, a server restart) end the wait after quietMs without progress (lost()).
class SyncNet {
public:
  class Wrapped final : public sarac::net::Transport {
  public:
    Wrapped(SyncNet& net, std::unique_ptr<sarac::net::Transport> inner) : net_(net), in_(std::move(inner)) {
      net_.live_.push_back(this);
    }
    ~Wrapped() override { std::erase(net_.live_, this); }
    bool listen(uint16_t port, std::string* err) override { return in_->listen(port, err); }
    uint16_t listenPort() const override { return in_->listenPort(); }
    sarac::net::ConnId connect(const std::string& address, std::string* err) override {
      return in_->connect(address, err);
    }
    bool send(sarac::net::ConnId c, const void* data, size_t size, sarac::net::Delivery d) override {
      const bool ok = in_->send(c, data, size, d);
      if (ok) ++net_.inflight_;
      return ok;
    }
    void close(sarac::net::ConnId c, const std::string& reason) override { in_->close(c, reason); }
    void poll(std::vector<sarac::net::Event>& out) override {
      prefetch();
      for (auto& e : buf_) out.push_back(std::move(e));
      buf_.clear();
    }
    sarac::net::ConnStats stats(sarac::net::ConnId c) const override { return in_->stats(c); }
    void prefetch() {
      const size_t n0 = buf_.size();
      in_->poll(buf_);
      for (size_t i = n0; i < buf_.size(); ++i)
        if (buf_[i].type == sarac::net::Event::Type::Message && net_.inflight_ > 0) --net_.inflight_;
    }

  private:
    SyncNet& net_;
    std::unique_ptr<sarac::net::Transport> in_;
    std::vector<sarac::net::Event> buf_;
  };
  std::unique_ptr<sarac::net::Transport> wrap(std::unique_ptr<sarac::net::Transport> t) {
    return std::make_unique<Wrapped>(*this, std::move(t));
  }
  void settle(int quietMs = 250) {
    auto progress = std::chrono::steady_clock::now();
    while (inflight_ > 0) {
      const long long before = inflight_;
      for (Wrapped* w : live_) w->prefetch();
      if (inflight_ == 0) break;
      const auto t = std::chrono::steady_clock::now();
      if (inflight_ < before) progress = t;
      else if (t - progress > std::chrono::milliseconds(quietMs)) {
        lost_ += inflight_;
        inflight_ = 0;
        break;
      }
      std::this_thread::sleep_for(std::chrono::microseconds(100));
    }
  }
  long long lost() const { return lost_; }

private:
  std::vector<Wrapped*> live_;
  long long inflight_ = 0, lost_ = 0;
};

inline bool gVerbose = false, gTimes = false, gList = false;
inline int gSavedStdout = -1;
inline std::FILE* gLog = nullptr;
inline std::vector<std::string> gOnly;
inline int gShard = -1, gShards = 0;
inline std::set<std::string> gRan, gSkipped;
inline std::vector<std::pair<double, std::string>> gTimesList;
inline std::string gCurSection;
inline std::chrono::steady_clock::time_point gCurStart;

// a shell pattern with '*' and '?' (portable stand-in for fnmatch)
inline bool globMatch(const char* p, const char* s) {
  for (; *p; ++p, ++s) {
    if (*p == '*') {
      while (p[1] == '*') ++p;
      for (const char* t = s;; ++t) {
        if (globMatch(p + 1, t)) return true;
        if (!*t) return false;
      }
    }
    if (!*s || (*p != '?' && *p != *s)) return false;
  }
  return !*s;
}

inline bool matchesOnly(const std::string& n) {
  if (gOnly.empty()) return true;
  for (const std::string& p : gOnly)
    if (globMatch(p.c_str(), n.c_str())) return true;
  return false;
}

// shard of a result name: stable FNV-1a hash, unless listed in the balance table (heavy sections, measured with
// --times; keep the shards roughly equal)
inline int shardOf(const std::string& n) {
  // attack ~3.4 s, fuzz ~10 s, particles ~7.5 s, soak ~4 s, soak2 ~5 s
  static const std::map<std::string, int> kShardOf = {
      {"attack", 0}, {"fuzz", 5}, {"particles", 3}, {"soak", 1}, {"soak2", 2}, {"damageBook", 6}, {"moveHonest", 0}, {"moveCheat", 6}, {"animalHonest", 7}, {"animalCheat", 6}, {"chatFlood", 2}, {"lifeBook", 3}, {"throttleHonest", 6}, {"artifactTime", 5}, {"noiseCheck", 2}, {"ramHonest", 2}, {"ramCheat", 1}, {"weaponHonest", 3}, {"weaponCheat", 1}, {"policeHonest", 5}, {"torpedoSim", 4}, {"towerHonest", 1}, {"crashHonest", 7}, {"policeShotHonest", 5}, {"weaponTrack", 3}};
  if (auto it = kShardOf.find(n); it != kShardOf.end()) return it->second % gShards;
  uint32_t h = 2166136261u;
  for (unsigned char c : n) h = (h ^ c) * 16777619u;
  return int(h % uint32_t(gShards));
}

inline bool selected(const std::string& n) { return matchesOnly(n) && (gShards <= 0 || shardOf(n) == gShard); }

// without a game directory the self test runs with an empty data source (Vfs::empty) and only the
// sections below, which need no original data (codecs, rules, database, transport); --probe-nodata runs every selected
// section without data (to find the data-free ones; a section that needs data fails or crashes there)
inline bool gNoData = false, gProbeNoData = false;
inline int gNoDataSkipped = 0;
inline const std::set<std::string>& noDataSections() {
  static const std::set<std::string> k = {
#include "../selftest_nodata.inc"
  };
  return k;
}

inline void closeSection() {
  if (gCurSection.empty()) return;
  const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - gCurStart).count();
  gTimesList.push_back({s, gCurSection});
  gCurSection.clear();
}

// a test block: runs when one of its result names is selected
inline bool section(std::initializer_list<const char*> names) {
  closeSection();
  // the shard follows the first name (a section with several results runs in exactly one shard)
  bool run = gShards <= 0 || shardOf(*names.begin()) == gShard;
  bool any = false;
  for (const char* n : names) any = any || matchesOnly(n);
  run = run && any;
  if (run && gNoData && !gProbeNoData && !noDataSections().count(*names.begin())) {
    run = false;
    ++gNoDataSkipped;
  }
  for (const char* n : names) (run ? gRan : gSkipped).insert(n);
  if (run) {
    for (const char* n : names) gCurSection += std::string(gCurSection.empty() ? "" : "+") + n;
    gCurStart = std::chrono::steady_clock::now();
  }
  return run;
}

// does a result count? sections: when they ran; results outside sections ("cat", "text"): when selected
inline bool counted(const std::string& n) {
  if (gRan.count(n)) return true;
  if (gNoData) return false;  // results outside sections read the game data
  if (gSkipped.count(n)) return false;
  return selected(n);
}

// one term of a result condition: a false term is logged with its line (first failure of a chain, && stops there)
inline bool check(bool v, const char* expr, const char* file, int line) {
  if (!v) {
    const char* base = file;  // the file name without its directory: tests/selftest/<area>.cpp
    for (const char* p = file; *p; ++p)
      if (*p == '/' || *p == '\\') base = p + 1;
    std::printf("  [x] %s line %d: %s\n", base, line, expr);
  }
  return v;
}
#define CK(...) check(static_cast<bool>(__VA_ARGS__), #__VA_ARGS__, __FILE__, __LINE__)

inline void captureStdout() {
  std::fflush(stdout);
  gLog = std::tmpfile();
  if (!gLog) return;
  gSavedStdout = sysDup(sysFileno(stdout));
  sysDup2(sysFileno(gLog), sysFileno(stdout));
}

// valid UTF-8 stays, other bytes are Latin-1 (game texts) and are converted
inline void writeUtf8(const char* p, size_t n) {
  std::string o;
  o.reserve(n + n / 8);
  for (size_t i = 0; i < n;) {
    const unsigned char c = (unsigned char)p[i];
    int len = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 0;
    bool ok = len > 0 && i + size_t(len) <= n;
    for (int k = 1; ok && k < len; ++k) ok = ((unsigned char)p[i + size_t(k)] >> 6) == 2;
    if (ok) { o.append(p + i, size_t(len)); i += size_t(len); }
    else { o += char(0xC0 | (c >> 6)); o += char(0x80 | (c & 0x3F)); ++i; }
  }
  std::fwrite(o.data(), 1, o.size(), stdout);
}

inline int finish(int passed, int total, const std::string& failed) {
  closeSection();
  std::fflush(stdout);
  if (gSavedStdout >= 0) {
    sysDup2(gSavedStdout, sysFileno(stdout));
    sysClose(gSavedStdout);
    if ((gVerbose || !failed.empty()) && gLog) {  // failure: replay the protocol
      std::rewind(gLog);
      std::string all;
      char buf[65536];
      size_t n;
      while ((n = std::fread(buf, 1, sizeof buf, gLog)) > 0) all.append(buf, n);
      writeUtf8(all.data(), all.size());
    }
  }
  if (gTimes) {
    std::sort(gTimesList.rbegin(), gTimesList.rend());
    double sum = 0;
    for (const auto& [s, n] : gTimesList) sum += s;
    for (const auto& [s, n] : gTimesList) std::printf("time %8.2f s  %s\n", s, n.c_str());
    std::printf("time %8.2f s  (all sections)\n", sum);
  }
  std::string scope = gShards > 0 ? " [Shard " + std::to_string(gShard) + "/" + std::to_string(gShards) + "]" : "";
  if (gNoData) scope += " [no game data: " + std::to_string(gNoDataSkipped) + " sections skipped]";
  if (total == 0) {
    std::printf("selftest: FAILED - no check selected%s\n", scope.c_str());
    return 1;
  }
  if (failed.empty()) std::printf("selftest: all ok - %d/%d checks passed%s\n", passed, total, scope.c_str());
  else std::printf("selftest: FAILED - %d/%d checks passed%s, failed: %s\n", passed, total,
                   scope.c_str(), failed.c_str());
  return failed.empty() ? 0 : 1;
}

// ---- the long-run tests soak / soak2: shared checks of the three invariants ----
using DbDump = std::map<std::string, std::vector<std::string>>;
// every counter of a refusal or correction the server keeps (an honest client must not raise any)
inline std::vector<std::pair<const char*, int>> soakCounters(const server::Server& srv) {
  return {
      {"hits", srv.refusedHits()}, {"chat", srv.refusedChat()}, {"private", srv.refusedPrivate()},
      {"reports", srv.refusedReports()}, {"trade", srv.refusedTrade()}, {"prices", srv.refusedPrices()},
      {"cityTrades", srv.refusedCityTrades()}, {"salary", srv.refusedSalary()}, {"scores", srv.refusedScores()},
      {"refinery", srv.refusedRefinery()}, {"cameras", srv.refusedCameras()}, {"credits", srv.refusedCredits()},
      {"items", srv.refusedItems()}, {"cityEntries", srv.refusedCityEntries()}, {"jumps", srv.refusedJumps()}, {"starts", srv.refusedStarts()},
      {"arena", srv.refusedArena()}, {"purchases", srv.refusedPurchases()}, {"transfers", srv.refusedTransfers()},
      {"transports", srv.refusedTransports()}, {"towerKills", srv.refusedTowerKills()}, {"names", srv.refusedNames()},
      {"upgradePrices", srv.refusedUpgradePrices()}, {"outposts", srv.refusedOutposts()},
      {"police", srv.refusedPolice()}, {"animals", srv.refusedAnimals()}, {"terrain", srv.refusedTerrain()},
      {"launcherShots", srv.refusedLauncherShots()}, {"weapons", srv.refusedWeapons()}, {"weaponFlights", srv.refusedWeaponFlights()},
      {"weaponEnds", srv.refusedWeaponEnds()}, {"mines", srv.refusedMines()}, {"docks", srv.refusedDocks()},
      {"corrected", srv.correctedStates()}, {"cargo", srv.refusedCargo()}, {"pickups", srv.refusedPickups()},
      {"tows", srv.refusedTows()}, {"escorts", srv.correctedEscorts()}, {"escortPaths", srv.correctedEscortPaths()}, {"droppedWeapons", srv.droppedWeapons()},
      {"damage", srv.refusedDamage()}, {"hitAcks", srv.refusedHitAcks()}, {"forcedKills", srv.forcedKills()},
      {"moves", srv.refusedMoves()}, {"depthHits", srv.depthHits()}, {"forcedAnimalHits", srv.forcedAnimalHits()},
      {"animalEnds", srv.refusedAnimalEnds()}, {"chatFlood", srv.refusedChatFlood()},
      {"speed", srv.refusedSpeed()}, {"future", srv.futureReports()}, {"life", srv.refusedLife()},
      {"lifeResent", srv.lifeResent()}, {"energyBits", srv.energyBits()}, {"oxygenKills", srv.oxygenKills()},
      {"throttle", srv.correctedThrottle()}, {"artifactsRaised", srv.artifactsRaised()},
      {"noise", srv.correctedNoise()},
      // damage the server proved / flew and had to deliver itself, attacks it had to start, stops it refused
      {"envHits", srv.refusedEnvHits()}, {"towerForced", srv.towerHitsForced()}, {"crashesForced", srv.crashesForced()},
      {"crashShortfalls", srv.crashShortfalls()}, {"policeForced", srv.policeHitsForced()},
      {"policeStarts", srv.policeForcedStarts()}, {"policeStops", srv.policeStopsRefused()}};
}
inline int soakRefusedSum(const server::Server& srv, std::string* what) {
  int n = 0;
  for (const auto& [name, v] : soakCounters(srv))
    if (v) {
      n += v;
      if (what) *what += std::string(" ") + name + "=" + std::to_string(v);
    }
  return n;
}
// the cheat client of the long runs - "Eve" joins the honest agents and forges one thing of each server
// check that works with scripted messages (262, 265, 266): a jump without the jump bit, a chat flood, a ram
// hit from 3000 cm, a torpedo starting 30000 cm away, an escort of a police boat that does not attack her. Each must
// raise its counter; no other counter may rise (the honest agents stay clean). step = one 20-ms step of the test's
// world (server and honest agents), near = a station of an honest agent and its place.
inline bool soakCheater(server::Server& srv, uint16_t port, uint8_t gameMode, int64_t& now, const std::function<void()>& step,
                 uint16_t nearStation, const int32_t nearPos[3], std::string* report, SyncNet* sync = nullptr) {
  using namespace sarac::net;
  auto t = sync ? sync->wrap(createTransport()) : createTransport();
  Client c(*t);
  c.start("127.0.0.1:" + std::to_string(port), "Eve", gameMode);
  int corrections = 0;
  auto run = [&](const std::function<bool()>& done, int limit) {
    for (int i = 0; i < limit && !done(); ++i) {
      step();
      c.tick(now);
      c.takeInbox();
      if (c.takeCorrection()) ++corrections;
    }
    return done();
  };
  bool ok = run([&] { return c.state() == Client::State::Online && c.startInfoDone(); }, 4000);
  const auto counters = [&] {
    std::map<std::string, int> m;
    for (const auto& [k, v] : soakCounters(srv)) m[k] = v;
    return m;
  };
  SubState st;
  st.pos[0] = nearPos[0];
  st.pos[2] = wrapWorld(float(nearPos[2]) + 3000.0f);
  st.pos[1] = int32_t(srv.gameData().groundHeight(float(st.pos[0]), float(st.pos[2]))) + 3000;
  if (const server::ShipInfo* si = srv.mineField().ship(0)) st.noise = uint8_t(server::noiseBounds(*si).first);
  st.flags = SubState::Engine | SubState::Teleported;  // she appears (the first report)
  c.setOwnState(st);
  const uint16_t me = c.welcome().station;
  // A307: with the start place check she is sent back to a gate of her start city and goes on from there
  bool start = true;
  if (srv.config().checkStartPlace) {
    const int s0 = srv.refusedStarts();
    std::optional<SubState> back;
    start = run([&] {
      if (!back) back = c.takeCorrection();
      return srv.refusedStarts() > s0 && back.has_value();
    }, 3000) && !srv.station(me)->hasState;
    if (back) {
      std::copy(back->pos, back->pos + 3, st.pos);
      c.setOwnState(st);
    }
  }
  ok = ok && run([&] { return srv.station(me) && srv.station(me)->hasState; }, 3000);
  st.flags = SubState::Engine;
  c.setOwnState(st);
  run([] { return false; }, 50);
  const std::map<std::string, int> before = counters();
  bool jump = false, flood = false, ram = false, weapon = false, escort = false;
  {  // 200000 cm in one report
    const int c0 = corrections;
    SubState j = st;
    j.pos[0] = wrapWorld(float(st.pos[0]) + 200000.0f);
    c.setOwnState(j);
    jump = run([&] { return corrections > c0; }, 2000);
    c.setOwnState(st);
    run([] { return false; }, 30);
  }
  {  // 30 chat lines at once (burst 20)
    const int f0 = srv.refusedChatFlood();
    for (int k = 0; k < 30; ++k) c.send(encode(ChatSay{20, "spam " + std::to_string(k)}), Delivery::Reliable);
    flood = run([&] { return srv.refusedChatFlood() >= f0 + 5; }, 2000);
  }
  {  // a ram hit on the honest agent 3000 cm away
    const int h0 = srv.refusedHits();
    c.send(encode(Hits{nearStation, {{DamageKind::Collision, 0, 0, 60}}}, false), Delivery::Reliable);
    ram = run([&] { return srv.refusedHits() > h0; }, 2000);
  }
  {  // a torpedo appearing 30000 cm away, an escort of a boat that does not attack her
    const int w0 = srv.refusedWeaponFlights(), e0 = srv.correctedEscorts();
    SubState w = st;
    const int32_t farX = wrapWorld(float(st.pos[0]) + 30000.0f);
    w.weapons = {{WeaponType::LightTorpedo, 9, {farX, st.pos[1], st.pos[2]}, 0, 0, 3000, 6000}};
    w.escorts = {{1, 2, {st.pos[0], st.pos[1], st.pos[2]}, {0, 0, 1024}, 0}};
    c.setOwnState(w);
    weapon = run([&] { return srv.refusedWeaponFlights() > w0; }, 2000);
    escort = run([&] { return srv.correctedEscorts() > e0; }, 2000);
    c.setOwnState(st);
    run([] { return false; }, 30);
  }
  const std::map<std::string, int> after = counters();
  const std::set<std::string> expected = {"moves", "speed", "jumps", "chatFlood", "hits", "weaponFlights", "escorts",
                                          "chat"};
  std::string others;
  for (const auto& [k, v] : after)
    if (v != before.at(k) && !expected.count(k)) others += " " + k + "+" + std::to_string(v - before.at(k));
  c.leave();
  run([&] { return !srv.station(me); }, 2000);
  if (report)
    *report = "start " + std::to_string(start) + " jump " + std::to_string(jump) + " flood " + std::to_string(flood) + " ram " + std::to_string(ram) +
              " weapon " + std::to_string(weapon) + " escort " + std::to_string(escort) + " others {" + others + " }";
  return ok && start && jump && flood && ram && weapon && escort && others.empty();
}
// a real crash of a client into a refinery that the server's rule proves - an offline World runs at
// refineries (fixed seed) until objectCrashLower proves a crash from two of its reports; trip = the report before and
// the pair (net times of the run), bound = the server's bound with the offline speeds, clientDmg = the client's damage
inline bool soakCrashTrip(const Vfs& vfs, const server::Server& srv, int shipType, net::SubState trip[3], int& bound,
                   int& clientDmg) {
  using namespace sarac::net;
  const server::Config& scfg = srv.config();
  const server::CrashTolerance ctol{scfg.crashStopSlack, scfg.crashContactCm, scfg.crashGapMs, scfg.crashVelChange,
                                    scfg.crashGroundCm};
  const server::ShipInfo* csi = srv.mines().ship(shipType);
  server::CrashEnv cenv;
  cenv.solid = [&](const Vec3& p) { return srv.gameData().insideObjectNet(p.x, p.y, p.z); };
  cenv.ground = [&](float x, float z) { return srv.gameData().groundHeight(x, z); };
  cenv.normal = [&](float x, float z) { return srv.gameData().groundNormal(x, z); };
  auto crashRep = [](const SubState& x) {
    server::CrashReport r;
    r.pos = {x.pos[0], x.pos[1], x.pos[2]};
    r.vel = {x.vel[0], x.vel[1], x.vel[2]};
    r.yaw = unpackAngle(x.yaw);
    r.pitch = unpackAngle(x.pitch);
    r.roll = unpackAngle(x.roll);
    r.t = x.netTime;
    r.flags = x.flags;
    return r;
  };
  FrontEnd cfe(vfs);
  TestWorld cw(vfs);
  cw.setNetDepth(true);
  std::mt19937 crng(2700);
  bound = clientDmg = 0;
  for (int run = 0; run < 60 && csi && bound == 0; ++run) {
    cfe.newPlayer();
    cfe.installStartTanks();
    Player& cp = cfe.player;
    cw.setCargo(&cp.cargo);
    cw.setPlayer(&cp);
    cw.setShip(&cp.ship);
    cw.setShipClass(shipType);
    int vmax = 0, vrev = 0;
    move::maxSpeeds(cw.shipClassData(), cp, cfe.catalog(), true, vmax, vrev);
    for (int a = 0; a < int(SubAction::Count); ++a) cw.subAction(SubAction(a), false);
    const Refinery& rf = cw.refineries().refineries[crng() % cw.refineries().refineries.size()];
    const float an = float(crng() % 6283) / 1000.0f, dd = 4000.0f + float(crng() % 6000);
    const float x = float(rf.x) + std::sin(an) * dd, z = float(rf.z) + std::cos(an) * dd;
    cw.setPose(cw.worldToCellX(x), cw.worldToCellZ(z), 300.0f + float(crng() % 1500),
               std::atan2(float(rf.x) - x, float(rf.z) - z) * 57.2958f, 0);
    cw.update(0.02f);
    cw.takeEnvHits();
    cw.subAction(SubAction::ThrottleUp, true);
    std::vector<SubState> reps;
    std::vector<std::pair<int64_t, int>> hits;
    int64_t t = 0;
    for (int tick = 0; tick < 350 && bound == 0; ++tick) {
      t += 20;
      if (tick == 60) cw.subAction(SubAction::ThrottleUp, false);
      cw.update(0.02f);
      for (const World::EnvHit& e : cw.takeEnvHits())
        if (e.source == 2) hits.push_back({t, e.amount});
      if (tick % 13 == 0) {
        SubState s = toSubState(cw.ownReport());
        s.netTime = t;
        reps.push_back(s);
        const size_t n = reps.size();
        if (n >= 3 && !(reps[n - 1].flags & SubState::Autopilot)) {
          const int b = server::objectCrashLower(crashRep(reps[n - 2]), crashRep(reps[n - 1]), csi->box, vmax, vrev,
                                                 cenv, ctol);
          if (b > 0) {
            bound = b;
            for (int k = 0; k < 3; ++k) trip[k] = reps[n - 3 + k];
            for (const auto& h : hits)
              if (h.first > reps[n - 2].netTime - 20) clientDmg = std::max(clientDmg, h.second);
          }
        }
      }
      if (cw.destroyed()) break;
    }
  }
  cw.setPlayer(nullptr);
  return bound > 0;
}
// the godmode cheater of the long runs - "Mallory" keeps every damage of her own world to herself:
// (1) a real crash into a refinery (the reports of an offline client, soakCrashTrip) without EnvHit 2 -> the server
// delivers the proven damage (crashesForced); (2) she hits a police boat (attacker) and stays in the sector of another
// one without reporting the attack, its stop refused, no EnvHit 5 -> the server starts the attack, fires and delivers
// the hit (policeForcedStarts, policeStopsRefused, policeHitsForced). Only those counters may rise.
inline bool soakGodmode(const Vfs& vfs, server::Server& srv, uint16_t port, uint8_t gameMode, int64_t& now,
                 const std::function<void()>& step, std::string* report, SyncNet* sync = nullptr) {
  using namespace sarac::net;
  const auto counters = [&] {
    std::map<std::string, int> m;
    for (const auto& [k, v] : soakCounters(srv)) m[k] = v;
    return m;
  };
  const std::map<std::string, int> before = counters();
  auto session = [&](const std::function<bool(Client&, const std::function<bool(const std::function<bool()>&, int)>&)>& body) {
    auto t = sync ? sync->wrap(createTransport()) : createTransport();
    Client c(*t);
    c.start("127.0.0.1:" + std::to_string(port), "Mallory", gameMode);
    std::vector<std::vector<uint8_t>> inbox;
    auto run = [&](const std::function<bool()>& done, int limit) {
      for (int i = 0; i < limit && !done(); ++i) {
        step();
        c.tick(now);
        for (auto& m : c.takeInbox()) inbox.push_back(std::move(m));
        c.takeCorrection();
      }
      return done();
    };
    bool ok = run([&] { return c.state() == Client::State::Online && c.startInfoDone(); }, 4000);
    ok = ok && body(c, run);
    const uint16_t me = c.welcome().station;
    c.leave();
    run([&] { return !srv.station(me); }, 2000);
    return ok;
  };
  // (1) the crash
  SubState trip[3];
  int bound = 0, clientDmg = 0;
  bool crash = false;
  const int cf0 = srv.crashesForced();
  soakCrashTrip(vfs, srv, 0, trip, bound, clientDmg);
  if (bound > 0)
    crash = session([&](Client& c, const auto& run) {
      const uint16_t me = c.welcome().station;
      SubState j = trip[0];
      j.shipType = 0;
      j.flags |= SubState::Teleported;  // her first report: she appears there
      c.setOwnState(j);
      if (!run([&] { return srv.station(me) && srv.station(me)->hasState; }, 3000)) return false;
      c.clearOwnState();
      // the server takes one report per 250 ms and none older than the last (the client's clock may run ahead)
      run([&] {
        const auto* ss = srv.station(me);
        return now > ss->state.netTime + 300 && now > ss->lastAcceptMs + 300;
      }, 3000);
      for (int k = 1; k < 3; ++k) {
        if (k > 1) {
          const int64_t until = now + (trip[k].netTime - trip[k - 1].netTime);
          run([&] { return now >= until; }, 2000);
        }
        SubState s = trip[k];
        s.netTime = now;
        s.shipType = 0;
        c.send(encode(s), Delivery::Unreliable);
        run([&] { return srv.station(me)->state.netTime == s.netTime; }, 500);
      }
      return run([&] { return srv.crashesForced() > cf0; }, 4000);
    });
  // (2) the police
  bool police = false;
  const int fs0 = srv.policeForcedStarts(), sr0 = srv.policeStopsRefused(), ph0 = srv.policeHitsForced();
  int bi = -1;
  Vec3 aw;
  for (int n = 0; n < 32 && bi < 0; ++n) {
    PoliceBoat g;
    if (!srv.gameData().policeBoat(n, g) || srv.police().at(n / 8 + 1, n % 8).state == 2) continue;
    for (int dv = 3; dv <= 12 && bi < 0; ++dv) {
      const Vec3 c = g.toWorld(0, g.offset - float(dv) * 2000.0f);
      if (g.inSector(c) && g.inSector(c + Vec3{3000, 0, 0}) && g.inSector(c - Vec3{3000, 0, 0}) &&
          g.inSector(c + Vec3{0, 0, 3000}) && g.inSector(c - Vec3{0, 0, 3000})) {
        bi = n;
        aw = c;
      }
    }
  }
  if (bi >= 0)
    police = session([&](Client& c, const auto& run) {
      const uint16_t me = c.welcome().station;
      const int city = bi / 8 + 1, boat = bi % 8;
      SubState st;
      st.pos[0] = wrapWorld(aw.x);
      st.pos[1] = int32_t(srv.gameData().groundHeight(aw.x, aw.z)) + 1500;
      st.pos[2] = wrapWorld(aw.z);
      if (const server::ShipInfo* si = srv.mineField().ship(0)) st.noise = uint8_t(server::noiseBounds(*si).first);
      st.flags = SubState::Engine | SubState::Teleported;
      c.setOwnState(st);
      if (!run([&] { return srv.station(me) && srv.station(me)->hasState; }, 3000)) return false;
      st.flags = SubState::Engine;
      c.setOwnState(st);
      c.send(encode(PoliceRequest{uint8_t(city), 0xFF}), Delivery::Reliable);
      // a shot (a new weapon entry at her bow) and a hit on another boat of the city: she is its attacker
      SubState w = st;
      w.weapons = {{WeaponType::LightTorpedo, 7, {st.pos[0], st.pos[1], st.pos[2]}, 0, 0, 0, 6000}};
      c.setOwnState(w);
      run([&] { return srv.station(me)->state.weapons.size() == 1; }, 2000);
      c.setOwnState(st);
      c.send(encode(PoliceDamage{uint8_t(city), uint8_t((boat + 1) % 8), 20, false, 0, 0}), Delivery::Reliable);
      if (!run([&] { return srv.policeForcedStarts() > fs0; }, 8000)) return false;
      PoliceBoatState stop;
      stop.kind = 2; stop.city = uint8_t(city); stop.boat = uint8_t(boat); stop.state = 3; stop.target = me;
      for (int k = 0; k < 3; ++k) stop.pos[k] = srv.police().at(city, boat).pos[k];
      stop.dir[2] = 1024;
      c.send(encode(stop), Delivery::Reliable);
      return run([&] { return srv.policeStopsRefused() > sr0; }, 2000) &&
             run([&] { return srv.policeHitsForced() > ph0; }, 20000);
    });
  const std::map<std::string, int> after = counters();
  const std::set<std::string> expected = {"crashesForced", "policeStarts", "policeStops", "policeForced", "police",
                                          "weaponFlights", "weapons"};
  std::string others;
  for (const auto& [k, v] : after)
    if (v != before.at(k) && !expected.count(k)) others += " " + k + "+" + std::to_string(v - before.at(k));
  if (report)
    *report = "crash " + std::to_string(crash) + " (bound " + std::to_string(bound) + ") police " +
              std::to_string(police) + " (boat " + std::to_string(bi) + ") others {" + others + " }";
  return crash && police && others.empty();
}
// a dump of a database: every table, rows sorted
inline DbDump soakDumpDb(db::Connection& c) {
  DbDump out;
  std::vector<std::string> tables;
  auto st = c.prepare("SELECT name FROM sqlite_master WHERE type = 'table' ORDER BY name");
  while (st->step()) tables.push_back(st->text(0));
  for (const std::string& t : tables) {
    auto q = c.prepare("SELECT * FROM " + t);
    std::vector<std::string> rows;
    while (q->step()) {
      std::string r;
      for (int i = 0; i < q->columnCount(); ++i) {
        const db::Value v = q->column(i);
        if (const auto* x = std::get_if<int64_t>(&v)) r += std::to_string(*x);
        else if (const auto* d = std::get_if<double>(&v)) r += std::to_string(*d);
        else if (const auto* s = std::get_if<std::string>(&v)) r += *s;
        else if (const auto* b = std::get_if<db::Blob>(&v)) r += "blob" + std::to_string(b->size());
        r += '|';
      }
      rows.push_back(r);
    }
    std::sort(rows.begin(), rows.end());
    out[t] = std::move(rows);
  }
  return out;
}
// the server's world state from its memory: every board saved into a scratch database and dumped
inline DbDump soakMemDump(const server::Server& srv, int64_t now) {
  auto m = db::open("sqlite::memory:");
  db::migrate(*m);
  server::saveRefineries(*m, srv.refineries());
  server::saveEconomy(*m, srv.cityEconomy());
  server::saveMines(*m, srv.mines().mines());
  server::saveOutposts(*m, srv.outposts());
  server::savePolice(*m, srv.police());
  server::saveAnimals(*m, srv.animals(), now, int64_t{1} << 40);
  server::saveTaken(*m, srv.takenObjects());
  server::saveDeposits(*m, srv.deposits());
  server::saveTransports(*m, srv.transports());
  return soakDumpDb(*m);
}
inline std::string soakDescribe(const DbDump& a, const DbDump& b) {
  std::string d;
  for (const auto& [t, rows] : a) {
    auto it = b.find(t);
    if (it == b.end()) { d += " " + t + ":missing"; continue; }
    if (it->second != rows) {
      d += " " + t + ":" + std::to_string(rows.size()) + "/" + std::to_string(it->second.size());
      for (size_t i = 0; i < std::min(rows.size(), it->second.size()); ++i)
        if (rows[i] != it->second[i]) { d += " [" + rows[i] + "] != [" + it->second[i] + "]"; break; }
    }
  }
  return d;
}
}  // namespace selftest
using namespace selftest;

// the game data and what several parts share (set up by main)
inline const char* dataDir = nullptr;
inline std::unique_ptr<Vfs> vfs;
inline std::vector<std::string> names;  // every file of the data
inline Catalog cat;  // the items of the data (loadCatalog)
inline int images = 0, imgFail = 0, texts = 0, txtFail = 0, dialogs = 0, dlgFail = 0, objects = 0, objFail = 0;

// the result of every section (results[] in main.cpp)
inline bool installOk = false, flickOk = false, audioOk = false, catOk = false, shopOk = false, shopListOk = false;
inline bool licenceOk = false, heightOk = false, harvestOk = false, beamLockOk = false, dockOk = false, undockMoveOk = false;
inline bool dockAllOk = false, obBoxesOk = false, texBrightOk = false, refPillarOk = false, backfaceOk = false, tankSoundOk = false;
inline bool moveOk = false, collOk = false, shipOk = false, dockUiOk = false, modeOk = false, ernteOk = false;
inline bool infoOk = false, mapOk = false, playerInfoOk = false, sonarOk = false, blipOk = false, yardOk = false;
inline bool meetOk = false, armorOk = false, upgradeOk = false, cargoOk = false, tradeOk = false, tradeScreenOk = false;
inline bool cityPricesOk = false, cityMissionsOk = false, salaryOk = false, scoresOk = false, refineryServerOk = false, accountOk = false;
inline bool refillOk = false, lifeOk = false, weaponsOk = false, weaponUpOk = false, emitterOk = false, guidedOk = false;
inline bool leakRateOk = false, serverArgsOk = false, dbWriteFailOk = false;
inline bool klpOk = false, hudOk = false, torpOk = false, minesOk = false, netOk = false, animalsOk = false;
inline bool huntOk = false, attackOk = false, faceOk = false, movesOk = false, conesOk = false, fishOk = false;
inline bool refOk = false, refDockOk = false, refEcoOk = false, refTradeOk = false, refCustOk = false, towerOk = false;
inline bool towerFlightOk = false, spriteOk = false, outpostOk = false, outpostDockOk = false, outpostFightOk = false, outpostGunsOk = false;
inline bool outpostAlignOk = false, autopilotOk = false, autopilotScreenOk = false, teleportOk = false, scrollOk = false, cameraOk = false;
inline bool lightOk = false, capsuleOk = false, dormantOk = false, silentOk = false, keyhelpOk = false, helpOk = false;
inline bool seaCargoOk = false, ownRemoteOk = false, describeOk = false, seaSonarOk = false, optionsOk = false, joystickOk = false;
inline bool forceFeedbackOk = false, winchOk = false, cheatsOk = false, seaTimerOk = false, particlesOk = false, orbitOk = false,
            viewCamerasOk = false, messageWindowOk = false, messageBoxOk = false,
            worldContextOk = false, transportShipsOk = false, flightStepOk = false, weaponCopyTrackOk = false,
            weaponCopiesOk = false, sonarTrackOk = false, sonarDisplayOk = false,
            spriteTrackOk = false, spriteEffectsOk = false, ambientTrackOk = false,
            seaAmbientOk = false, harvestTrackOk = false, harvestListOk = false,
            beamTrackOk = false, harvestBeamOk = false, dockTrackOk = false,
            dockRunOk = false, fixmathHelpersOk = false, winchTowOk = false, policeTrackOk = false,
            policeNetOk = false, outpostLinksOk = false, refineryTrackOk = false,
            refineryLinksOk = false, carcassPiecesOk = false, animalTrackOk = false, weaponTrackOk = false, blastBandsOk = false, laserTrackOk = false, smokeTrackOk = false, bleedTrackOk = false,
            animalGridOk = false, blastRulesOk = false, torpedoStepsOk = false, outpostLasersOk = false, mineContactOk = false, serverMineReachOk = false, depthChargeReachOk = false, smokeTrailsOk = false, animalBleedsOk = false;
inline bool depthOk = false, artifactOk = false, cloakOk = false, pointsOk = false, regrowOk = false, beaconOk = false;
inline bool refSaleOk = false, levelOk = false, dragOk = false, markOk = false, noEnergyOk = false, caughtOk = false;
inline bool descOk = false, policeOk = false, buttonOk = false, introOk = false, boxOk = false, keysOk = false;
inline bool versionNoteOk = false, netLostOk = false, serverPromptOk = false, sealOk = false, relayOk = false,
            deviceKeyFileOk = false, keyLoginOk = false, wideSceneOk = false, screenSizeOk = false, screenOptionsOk = false,
            screenBordersOk = false, cabinSidesOk = false,
            cityWideOk = false, menuSceneOk = false, wideBackdropOk = false;
inline bool dbOk = false, transportOk = false, protocolOk = false, versionOk = false, editionOk = false, editionDataOk = false;
inline bool serverOk = false, authOk = false, addressOk = false, accountsOk = false, substateOk = false, remoteOk = false;
inline bool combatOk = false, netCombatOk = false, netMinesOk = false, netWeaponsOk = false, netSubsOk = false, netCargoOk = false;
inline bool netOutpostsOk = false, netPoliceOk = false, netAnimalsOk = false, netTerrainOk = false, netCityGatesOk = false, netLauncherOk = false;
inline bool receiverFxOk = false, saracInfoOk = false, netCatchOk = false, netTowOk = false, combatModeOk = false, radioOk = false;
inline bool radioUiOk = false, combatStartOk = false, netMenuOk = false, onlineSessionOk = false, sessionTrackOk = false, frontEndTrackOk = false, fuzzOk = false, soakOk = false;
inline bool soak2Ok = false, damageBookOk = false, moveHonestOk = false, moveCheatOk = false, animalHonestOk = false, animalCheatOk = false;
inline bool chatFloodOk = false, lifeBookOk = false, throttleHonestOk = false, artifactTimeOk = false, noiseCheckOk = false, ramHonestOk = false;
inline bool ramCheatOk = false, weaponHonestOk = false, weaponCheatOk = false, policeHonestOk = false, torpedoSimOk = false, towerHonestOk = false;
inline bool crashHonestOk = false, policeShotHonestOk = false;

// the parts of the self test, in this order
namespace selftest {
// The rig of the network sections: an in-memory database, a server on this machine and scripted clients whose
// messages are collected per client. start() takes the first free port of base + (pid % 600) * 16 + k (k < 32), so
// parallel shards and processes do not meet; reports names the server's report folder in the temporary directory
// (empty: none). pump() advances the simulated clock by `step` per round (server tick with `wall`, then every client
// in order, 1 ms real time) until done() or `limit` rounds. The members are declared so that the clients go before
// the server and the database (as the locals they replace).
struct NetRig {
  std::unique_ptr<sarac::db::Connection> db = sarac::db::open("sqlite::memory:");
  std::unique_ptr<sarac::net::Transport> stp;
  std::unique_ptr<sarac::server::Server> srv;
  std::vector<std::unique_ptr<sarac::net::Transport>> ts;
  std::vector<std::unique_ptr<sarac::net::Client>> cl;
  std::vector<std::vector<std::vector<uint8_t>>> inbox;
  int64_t now = 0, step = 1, wall = 1000000;

  explicit NetRig(size_t clients) : inbox(clients) {}
  bool start(sarac::server::Config& cfg, int base, const std::string& reports = {}, bool clearReports = false) {
    bool up = false;
    for (int k = 0; k < 32 && !up; ++k) {
      cfg.port = static_cast<uint16_t>(base + (sysPid() % 600) * 16 + k);
      cfg.gameDir = vfs->gameDir().string();
      if (!reports.empty()) cfg.reportDir = (tmpDir() / (reports + std::to_string(sysPid()))).string();
      if (clearReports) std::filesystem::remove_all(cfg.reportDir);
      stp = sarac::net::createTransport();
      srv = std::make_unique<sarac::server::Server>(cfg, *db, *stp);
      up = srv->start(1000000, nullptr);
    }
    return up;
  }
  template <class F>
  bool pump(F done, int limit) {
    for (int i = 0; i < limit && !done(); ++i) {
      now += step;
      srv->tick(now, wall);
      for (size_t k = 0; k < cl.size(); ++k) {
        cl[k]->tick(now);
        for (auto& m : cl[k]->takeInbox()) inbox[k].push_back(std::move(m));
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return done();
  }
};
}  // namespace selftest

void runAssets();  // assets
void runShipCity();  // ship_city
void runSea();  // sea
void runRefineries();  // refineries
void runSeaFeatures();  // sea_features
void runSeaMore();  // sea_more
void runServerRules();  // server_rules
void runFrontEnd();  // front_end
void runServerBasics();  // server_basics
void runNetCombat();  // net_combat
void runNetMines();  // net_mines
void runNetSubs();  // net_subs
void runNetCargo();  // net_cargo
void runNetOutposts();  // net_outposts
void runNetAnimals();  // net_animals
void runNetTerrain();  // net_terrain
void runNetLaunch();  // net_launch
void runNetSaracInfo();  // net_sarac_info
void runNetPolice();  // net_police
void runNetTow();  // net_tow
void runNetWeapons();  // net_weapons
void runNetSession();  // net_session
void runLoad();  // load
void runServerBooks();  // server_books
void runRadioInstall();  // radio_install
