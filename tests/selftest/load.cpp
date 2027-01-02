// Self test: fuzzing and load tests
#include "selftest/common.h"

void runLoad() {
  if (section({"fuzz"})) {
    // acceptance: the server against manipulated clients. Every message type the server takes is sent from
    // sessions that are not logged in, logged in, and started at sea - as seeds (default and filled messages), every
    // prefix, extended, with flipped bits, with every 1/2/4-byte field position overwritten by extreme values
    // (0, all ones, INT_MIN/INT_MAX, NaN, +-Inf) and as random garbage, with a fixed seed. Expected: no crash, no
    // sanitizer finding (SARAC_SANITIZE build), the server invariants hold (stations in range, accounts 0..2^31-1, every
    // inventory valid for its ship class) and the database saves and loads again (restart).
    using namespace sarac::net;
    using namespace sarac::server;
    // in-memory transport: the test plays the network
    struct FakeTransport final : Transport {
      std::vector<Event> pending;
      std::set<ConnId> closed;
      size_t sent = 0;
      bool listen(uint16_t, std::string*) override { return true; }
      uint16_t listenPort() const override { return 1; }
      ConnId connect(const std::string&, std::string*) override { return 0; }
      bool send(ConnId, const void*, size_t, Delivery) override { ++sent; return true; }
      void close(ConnId c, const std::string&) override { closed.insert(c); }
      void poll(std::vector<Event>& out) override {
        for (Event& e : pending) out.push_back(std::move(e));
        pending.clear();
      }
      ConnStats stats(ConnId) const override { return {}; }
    };
    std::mt19937 rng(253);
    auto rnd = [&](uint32_t n) { return n ? uint32_t(rng() % n) : 0u; };
    // seeds per message type the server takes (Server::onMessage)
    std::vector<std::vector<uint8_t>> seeds;
    const std::string longText(60000, 'x');
    {
      Hello h;
      h.name = "Fz";
      seeds.push_back(encode(h));
      h.name = longText;
      seeds.push_back(encode(h));
      seeds.push_back(encode(TimeRequest{}));
      seeds.push_back(encode(AuthReply{}));
      {
        AuthReply ar;
        ar.newAccount = true;
        seeds.push_back(encode(ar));
      }
      SubState ss;
      ss.netTime = 1;
      ss.pos[0] = ss.pos[2] = kWorldSize / 2;
      ss.pos[1] = 50000;
      ss.flags = SubState::kKnownFlags;
      ss.weapons.push_back({WeaponType::LightTorpedo, 1, {ss.pos[0], ss.pos[1], ss.pos[2]}, 0, 0, 100, 6000});
      ss.weapons.push_back({WeaponType::Net, 2, {ss.pos[0], ss.pos[1], ss.pos[2]}, 0, 0, 0, 0});
      ss.kingpin = KingpinEntry{3, 2, 100, 500, {0, 0, 1024}, {1024, 0, 0}};
      ss.escorts.push_back({1, 0, {ss.pos[0], ss.pos[1], ss.pos[2]}, {0, 0, 1024}, 1});
      seeds.push_back(encode(SubState{}));
      seeds.push_back(encode(ss));
      Hits hi;
      hi.station = 2;
      for (int i = 0; i < 4; ++i) hi.entries.push_back({DamageKind(i), uint8_t(i % 3), 31, 200});
      seeds.push_back(encode(Hits{}, false));
      seeds.push_back(encode(hi, false));
    }
#define FUZZ_SEED(T) seeds.push_back(encode(T{}))
    FUZZ_SEED(DockRequest); FUZZ_SEED(DockAccept); FUZZ_SEED(DockRelease); FUZZ_SEED(TowRequest);
    FUZZ_SEED(TowAnswer); FUZZ_SEED(TowRelease); FUZZ_SEED(CityEntered); FUZZ_SEED(Destroyed); FUZZ_SEED(ChatChannel);
    FUZZ_SEED(ChatSay); FUZZ_SEED(ChatPrivate); FUZZ_SEED(CityPricesRequest); FUZZ_SEED(RefineryBox);
    FUZZ_SEED(RefineryDamage); FUZZ_SEED(RefineryVisit); FUZZ_SEED(RefineryRegulators); FUZZ_SEED(RefineryGoods);
    FUZZ_SEED(RefineryQueue); FUZZ_SEED(Purchase); FUZZ_SEED(MoneyTransfer); FUZZ_SEED(sarac::net::Camera); FUZZ_SEED(UpgradeLicence);
    FUZZ_SEED(RefineryStock); FUZZ_SEED(TransportReport); FUZZ_SEED(TowerKill); FUZZ_SEED(RefineryName);
    FUZZ_SEED(RefineryUpgradePrices); FUZZ_SEED(OutpostInfo); FUZZ_SEED(OutpostBox); FUZZ_SEED(OutpostDamage);
    FUZZ_SEED(PoliceRequest); FUZZ_SEED(PoliceBoatState); FUZZ_SEED(PoliceLeave); FUZZ_SEED(PoliceDamage);
    FUZZ_SEED(AnimalAttack); FUZZ_SEED(AnimalKilled); FUZZ_SEED(AnimalEvent); FUZZ_SEED(TerrainCellsRequest);
    FUZZ_SEED(WeaponEffect); FUZZ_SEED(LauncherShot); FUZZ_SEED(CitySaracsRequest); FUZZ_SEED(DockFlight);
    FUZZ_SEED(AnimalSquare); FUZZ_SEED(RefineryOwnerAction); FUZZ_SEED(RefineryPost); FUZZ_SEED(RefineryMailbox);
    FUZZ_SEED(RefineryReport); FUZZ_SEED(RefineryRepair); FUZZ_SEED(RefineryAccount); FUZZ_SEED(ScoreEvent);
    FUZZ_SEED(SalaryRequest); FUZZ_SEED(CityTrade); FUZZ_SEED(sarac::net::Trade); FUZZ_SEED(ReportPlayer); FUZZ_SEED(ChatFind);
    FUZZ_SEED(CargoState); FUZZ_SEED(Pickup); FUZZ_SEED(WeaponEnded); FUZZ_SEED(MineLay);
#undef FUZZ_SEED
    {
      Writer m(MsgType::MissionsRequest);
      seeds.push_back(m.data());
    }
    seeds.push_back(encodeMineIgnite());
    seeds.push_back(encodeCargoRequest());
    seeds.push_back(encodeScoresRequest());
    {
      ChatSay cs{3, longText};
      seeds.push_back(encode(cs));
      ReportPlayer rp{2, "Zed", longText.substr(0, 300), {">Zed : x", longText.substr(0, 4000)}};
      seeds.push_back(encode(rp));
      RefineryName rn{1, 0, longText.substr(0, 1000)};
      seeds.push_back(encode(rn));
      CityTrade ct;
      ct.kind = 1;
      ct.city = 1;
      ct.parts = {INT32_MAX, INT32_MIN, -1, 1};
      ct.amount = INT32_MAX;
      ct.price = INT32_MIN;
      seeds.push_back(encode(ct));
      sarac::net::Trade tr{2, 1, 1, INT32_MIN, {}};
      seeds.push_back(encode(tr));
      CargoState cg;
      cg.credits = INT32_MAX;
      cg.shipClass = 255;
      cg.hasShip = true;
      seeds.push_back(encode(cg));
      MoneyTransfer mt{};
      seeds.push_back(encode(mt));
    }
    // mutations
    std::vector<std::vector<uint8_t>> msgs;
    static const uint32_t kExtremes[] = {0u, 0xFFFFFFFFu, 0x7FFFFFFFu, 0x80000000u, 0x7FC00000u /* NaN */,
                                         0x7F800000u /* +Inf */, 0xFF800000u /* -Inf */, 0x00010000u};
    for (const auto& s : seeds) {
      msgs.push_back(s);
      for (size_t n = 0; n < s.size() && n < 64; n += 1 + n / 8) msgs.emplace_back(s.begin(), s.begin() + long(n));  // prefixes
      for (int k : {1, 7, 300}) {
        auto m = s;
        for (int i = 0; i < k; ++i) m.push_back(uint8_t(rng()));
        msgs.push_back(std::move(m));
      }
      for (int k = 0; k < 16 && s.size() > 2; ++k) {
        auto m = s;
        const size_t bit = 16 + rnd(uint32_t((m.size() - 2) * 8));
        m[bit / 8] ^= uint8_t(1u << (bit % 8));
        msgs.push_back(std::move(m));
      }
      for (size_t off = 2; off < s.size() && off < 96; ++off)
        for (int w : {1, 2, 4})
          for (uint32_t v : kExtremes) {
            if (off + size_t(w) > s.size() || (w == 2 && off % 2) || (w < 4 && (v == 0x7FC00000u || v == 0x7F800000u || v == 0xFF800000u)))
              continue;
            auto m = s;
            for (int b = 0; b < w; ++b) m[off + size_t(b)] = uint8_t(v >> (8 * b));
            msgs.push_back(std::move(m));
          }
      for (int k = 0; k < 8; ++k) {
        std::vector<uint8_t> m(s.begin(), s.begin() + 2);
        const uint32_t n = 1 + rnd(64);
        for (uint32_t i = 0; i < n; ++i) m.push_back(uint8_t(rng()));
        msgs.push_back(std::move(m));
      }
    }
    for (int k = 0; k < 400; ++k) {  // random types, also unknown ones
      std::vector<uint8_t> m;
      const uint32_t n = rnd(48);
      for (uint32_t i = 0; i < n; ++i) m.push_back(uint8_t(rng()));
      msgs.push_back(std::move(m));
    }
    std::shuffle(msgs.begin(), msgs.end(), rng);

    bool started = false, invariants = true, restarted = false, loaded = false;
    size_t sentMsgs = 0, reconnects = 0;
    std::string why;
    auto runServer = [&](uint8_t gameMode, size_t every) {
      Config cfg;
      cfg.gameMode = gameMode;
      cfg.gameDir = vfs->gameDir().string();
      cfg.reportDir = (tmpDir() / ("opensarac_fuzzreports_" + std::to_string(sysPid()))).string();
      std::filesystem::remove_all(cfg.reportDir);
      auto db = sarac::db::open("sqlite::memory:");
      FakeTransport ft;
      auto srv = std::make_unique<Server>(cfg, *db, ft);
      int64_t now = 1000, wall = 1000000;
      if (!srv->start(wall, &why)) return false;
      started = true;
      // three lanes: 0 = connected only, 1 = logged in, 2 = logged in, started, at sea
      struct Lane { ConnId conn = 0; };
      Lane lanes[3];
      ConnId nextConn = 1;
      int nameNo = 0;
      auto msg = [&](ConnId c, std::vector<uint8_t> d) {
        Event e;
        e.type = Event::Type::Message;
        e.conn = c;
        e.data = std::move(d);
        ft.pending.push_back(std::move(e));
      };
      auto open = [&](int lane) {
        Lane& l = lanes[lane];
        l.conn = nextConn++;
        ++reconnects;
        Event e;
        e.type = Event::Type::Connected;
        e.conn = l.conn;
        ft.pending.push_back(std::move(e));
        if (lane >= 1) {
          Hello h;
          h.name = "Fz" + std::to_string(nameNo++);
          h.gameMode = gameMode;
          h.arena = cfg.arena;
          msg(l.conn, encode(h));
          AuthReply ar;  // a new name: any keys make the account (A303)
          ar.newAccount = true;
          msg(l.conn, encode(ar));
        }
        if (lane == 2) {
          msg(l.conn, encode(Destroyed{0, CauseJoinCity, 1}));
          SubState ss;
          ss.netTime = now;
          ss.pos[0] = ss.pos[2] = kWorldSize / 2;
          ss.pos[1] = 50000;
          ss.flags = SubState::Teleported;
          msg(l.conn, encode(ss));
        }
        now += 5;
        srv->tick(now, wall);
      };
      auto check = [&] {
        const int limit = srv->config().playerLimit();
        int online = 0;
        for (int st = 0; st <= 300; ++st) {
          const Server::Session* s = srv->station(uint16_t(st));
          if (!s) continue;
          ++online;
          if (st < 1 || st > limit || !s->loggedIn || s->station != st) { why = "station " + std::to_string(st); return false; }
          if (s->player.account < 0) { why = "account " + std::to_string(s->player.account); return false; }
          if (!s->items.empty() && !srv->gameData().validCargo(s->player.saracType, s->items)) {
            why = "cargo of station " + std::to_string(st);
            return false;
          }
        }
        if (online != srv->onlineCount() || online > limit) { why = "online count"; return false; }
        return true;
      };
      for (int l = 0; l < 3; ++l) open(l);
      for (size_t i = 0; i < msgs.size(); i += every) {
        const int lane = int(i / every % 3);
        if (ft.closed.count(lanes[lane].conn)) open(lane);
        msg(lanes[lane].conn, msgs[i]);
        ++sentMsgs;
        now += 5;
        if (i % 97 == 0) wall += 1;
        srv->tick(now, wall);
        if (i % 512 == 0 && !check()) return invariants = false;
      }
      if (!check()) invariants = false;
      // saved and loaded again: stop (save every player), then a new server on the same database
      srv->stop(wall);
      srv.reset();
      FakeTransport ft2;
      Server again(cfg, *db, ft2);
      restarted = again.start(wall + 10, &why);
      PlayerStore ps(*db);
      loaded = true;
      for (int k = 0; k < nameNo; ++k)
        if (auto r = ps.find("Fz" + std::to_string(k), gameMode); r && r->account < 0) loaded = false;
      return restarted && loaded;
    };
    const bool full = runServer(10, 1);
    const bool combat = runServer(1, 5);  // team combat: the combat paths with every fifth message
    fuzzOk = CK(started) && CK(full) && CK(combat) && CK(invariants) && CK(restarted) && CK(loaded) && CK(reconnects > 3);
    if (!fuzzOk && gVerbose) std::printf("  fuzz: %s\n", why.c_str());
    std::printf("fuzz: %zu manipulated messages (%zu sessions), invariants, restart %s\n", sentMsgs, reconnects,
                fuzzOk ? "ok" : "FAIL");
  }
  // Abnahme: soak test - four honest scripted clients play over simulated minutes against a server on a
  // database file that is restarted twice in between. Invariants: (1) an honest client is never refused or corrected
  // (every refused / corrected counter of the server stays 0, no Correction reaches a client); (2) credits and goods
  // are conserved (each client keeps its own book of what it did; the server's accounts and inventories equal it);
  // (3) the server state survives each restart unchanged (players, accounts, inventories, cities, refineries,
  // outposts, mines, deposits, transports, police boats, animals, taken objects - dumped from the server's memory
  // before the stop and after the start and compared field by field).
  if (section({"soak"})) {
    using namespace sarac::net;
    using namespace sarac::server;
    namespace inv = sarac::inv;
    bool up1 = false, joined = false, capital = false, moved = false, chatted = false, priv = false, traded = false,
         transferred = false, restart1 = false, rejoined1 = false, towed = false, fought = false, restart2 = false,
         rejoined2 = false, books = false, honest = false, cheat = false, godmode = false;
    std::string err;
    std::string diff1, diff2, refusals, bookWhy, cheatWhy, godWhy;
    if (initNetworking(&err)) {
      const std::filesystem::path dbPath =
          tmpDir() / ("opensarac_soak_" + std::to_string(sysPid()) + ".db");
      std::filesystem::remove(dbPath);
      auto db = sarac::db::open("sqlite:" + dbPath.string());
      Config cfg;  // the defaults of the server (jump check on, values from config/server)
      // the scripted agents have no life support (they never use oxygen or energy): the server's model is off here,
      // the honest consumption is measured in lifeHonest with the client's World
      cfg.checkLife = false;
      cfg.checkNoise = false;  // the scripted agents report the class's lowest noise (noiseCheck is tested alone)
      cfg.gameDir = vfs->gameDir().string();
      cfg.reportDir = (tmpDir() / ("opensarac_soak_rep_" + std::to_string(sysPid()))).string();
      std::filesystem::remove_all(cfg.reportDir);
      SyncNet sync;  // every hop one simulated step (SyncNet)
      std::unique_ptr<Transport> stp;
      std::unique_ptr<Server> srv;
      int64_t now = 0, wall = 1000000;
      auto startServer = [&]() {
        for (int k = 0; k < 32; ++k) {
          cfg.port = static_cast<uint16_t>(20000 + (sysPid() % 500) * 16 + k);
          stp = sync.wrap(createTransport());
          srv = std::make_unique<Server>(cfg, *db, *stp);
          if (srv->start(wall, nullptr)) return true;
        }
        return false;
      };
      auto refusedSum = [&](std::string* what) { return soakRefusedSum(*srv, what); };
      auto dumpDb = [](sarac::db::Connection& c) { return soakDumpDb(c); };
      auto memDump = [&]() { return soakMemDump(*srv, now); };
      auto describe = [](const DbDump& a, const DbDump& b) { return soakDescribe(a, b); };
      struct Agent {
        std::string name;
        int city = 0;
        std::unique_ptr<Transport> t;
        std::unique_ptr<Client> c;
        std::vector<std::vector<uint8_t>> inbox;
        uint16_t station = 0;
        SubState st;
        int vx = 0;           // cm/s along x while sailing
        int64_t book = 0;     // the client's own book of its credits
        inv::Items items;     // and of its goods
        inv::Ship ship;
        int corrections = 0;
      };
      std::vector<Agent> ag(4);
      const char* names[] = {"Ada", "Bob", "Cid", "Dan"};
      for (int i = 0; i < 4; ++i) {
        ag[size_t(i)].name = names[i];
        ag[size_t(i)].city = i + 1;
      }
      bool sailing = false;
      // one step = 20 simulated ms: the clients sail (honest moves within their speed), all ticked
      auto pump = [&](auto done, int limit) {
        for (int i = 0; i < limit && !done(); ++i) {
          now += 20;
          srv->tick(now, wall);
          for (Agent& a : ag) {
            if (!a.c) continue;
            if (sailing && a.vx && a.c->state() == Client::State::Online && a.station) {
              // a static object stops the SARAC like the client's collision (A292: the server checks the centre)
              const int32_t nx = wrapWorld(float(a.st.pos[0]) + float(a.vx) * 0.02f);
              const bool blocked = srv->gameData().insideObjectNet(float(nx), float(a.st.pos[1]), float(a.st.pos[2]));
              if (!blocked) a.st.pos[0] = nx;
              a.st.vel[0] = int16_t(blocked ? 0 : a.vx);
              // the terrain lifts the SARAC (FUN_004b92c0); a tow pair is lifted together (World::towFollow)
              Agent* pair = nullptr;
              for (Agent& o : ag)
                if (&o != &a && o.station && (o.station == a.st.towedBy || o.st.towedBy == a.station)) pair = &o;
              const int32_t need = int32_t(srv->gameData().groundHeight(float(a.st.pos[0]), float(a.st.pos[2]))) +
                                   1500 - a.st.pos[1];
              if (need > 0) {
                a.st.pos[1] += need;
                if (pair) pair->st.pos[1] += need;
              }
              a.c->setOwnState(a.st);
            }
            a.c->tick(now);
            for (auto& m : a.c->takeInbox()) a.inbox.push_back(std::move(m));
            if (a.c->takeCorrection()) ++a.corrections;
          }
          sync.settle();
          std::this_thread::sleep_for(std::chrono::microseconds(500));
        }
        return done();
      };
      auto lastCargo = [](const Agent& a) -> std::optional<CargoState> {
        for (auto it = a.inbox.rbegin(); it != a.inbox.rend(); ++it)
          if (peekType(*it) == MsgType::CargoState) return decodeCargoState(*it);
        return std::nullopt;
      };
      auto countOf = [](const Agent& a, MsgType t) {
        return std::count_if(a.inbox.begin(), a.inbox.end(), [&](const auto& m) { return peekType(m) == t; });
      };
      auto connect = [&]() {
        for (Agent& a : ag) {
          a.t = sync.wrap(createTransport());
          a.c = std::make_unique<Client>(*a.t);
          a.inbox.clear();
          a.c->start("127.0.0.1:" + std::to_string(cfg.port), a.name, uint8_t(cfg.gameMode));
        }
        const bool on = pump([&] {
          for (Agent& a : ag)
            if (a.c->state() != Client::State::Online || !a.c->startInfoDone()) return false;
          return true;
        }, 4000);
        for (Agent& a : ag) a.station = a.c->welcome().station;
        return on;
      };
      auto disconnectAll = [&]() {
        for (Agent& a : ag) {
          a.c.reset();
          a.t.reset();
          a.station = 0;
        }
      };
      const ShipInfo* si = nullptr;
      int noiseLo = 0;
      // y is above the seabed (3000 cm + y) - the server checks the depth against its terrain; A292:
      // and above the static objects there (a city's buildings), where a real client could stand
      auto above = [&](int32_t x, int32_t z, int32_t y) {
        int32_t h = int32_t(srv->gameData().groundHeight(float(x), float(z))) + 3000 + y;
        for (int k = 0; k < 200 && srv->gameData().insideObjectNet(float(x), float(h), float(z)); ++k) h += 500;
        return h;
      };
      auto place = [&](Agent& a, int32_t x, int32_t z, int32_t y = 0) {
        a.st = SubState{};
        a.st.pos[0] = x;
        a.st.pos[1] = above(x, z, y);
        a.st.pos[2] = z;
        a.st.noise = uint8_t(noiseLo);
        a.st.flags = SubState::Engine;
        a.c->setOwnState(a.st);
      };
      auto cityCentre = [&](int c, int32_t& x, int32_t& z) {
        int ax = 0, az = 0, aw = 0, ad = 0;
        if (!srv->gameData().cityArea(c, ax, az, aw, ad)) return false;
        x = wrapWorld(float(ax + aw / 2));
        z = wrapWorld(float(az + ad / 2));
        return true;
      };
      auto sess = [&](const Agent& a) { return srv->station(a.station); };
      // the books against the server: account and goods of every agent (online: the session; offline: the record)
      auto booksMatch = [&](std::string* why) {
        bool ok = true;
        PlayerStore ps(*db);
        for (const Agent& a : ag) {
          long long acc = -1;
          inv::Items items;
          if (const Server::Session* s = a.station ? sess(a) : nullptr) {
            acc = s->player.account;
            items = s->items;
          } else if (auto r = ps.find(a.name, cfg.gameMode)) {
            acc = r->account;
            inv::fromText(r->cargoSpace[0], items);
          }
          auto key = [](const inv::Items& v) {
            inv::Items s = v;
            std::sort(s.begin(), s.end(), [](const inv::Item& x, const inv::Item& y) { return x.bay < y.bay; });
            return s;
          };
          if (acc != a.book || key(items) != key(a.items)) {
            ok = false;
            if (why) *why += " " + a.name + ":" + std::to_string(acc) + "/" + std::to_string(a.book) + "," +
                             std::to_string(items.size()) + "/" + std::to_string(a.items.size());
          }
        }
        return ok;
      };
      // ---------- server 1 ----------
      up1 = startServer();
      if (up1) {
        si = srv->mineField().ship(0);
        noiseLo = si ? noiseBounds(*si).first : 0;
        joined = connect();
        // each agent joins its city (the start capital and the start equipment are the server's), then leaves it
        // through a gate (A307: the first report at a gate's exit; no 0x3D asked, so any gate of the city)
        for (Agent& a : ag) {
          const auto n0 = countOf(a, MsgType::CargoState);
          a.c->send(encode(Destroyed{0, CauseJoinCity, uint8_t(a.city)}), Delivery::Reliable);
          pump([&] { return countOf(a, MsgType::CargoState) > n0; }, 2000);
          if (auto cs = lastCargo(a)) {
            a.book = cs->credits;
            a.items = fromCargo(*cs);
            a.ship = fromShipEntries(cs->ship);
          }
        }
        for (Agent& a : ag) {
          int32_t x = 0, z = 0, gate[3]{};
          cityCentre(a.city, x, z);
          const int32_t centre[3] = {x, 0, z};
          if (sess(a)) srv->atCityExit(*sess(a), a.city, centre, gate);
          place(a, gate[0], gate[2]);
        }
        pump([&] {
          for (Agent& a : ag)
            if (!sess(a) || !sess(a)->hasState) return false;
          return true;
        }, 2000);
        capital = true;
        for (const Agent& a : ag) capital = capital && a.book > 0 && !a.items.empty();
        // sailing back and forth in the city area for a simulated minute
        sailing = true;
        for (int leg = 0; leg < 4; ++leg) {
          for (size_t i = 0; i < ag.size(); ++i) ag[i].vx = (leg % 2 ? -1 : 1) * int(800 + 200 * i);
          pump([] { return false; }, 750);
        }
        for (Agent& a : ag) a.vx = 0;
        pump([] { return false; }, 50);
        moved = true;
        for (const Agent& a : ag) moved = moved && sess(a) && sess(a)->hasState && a.corrections == 0;
        // the radio: everybody on channel 20, every line reaches the three others
        for (Agent& a : ag) a.c->send(encode(ChatChannel{1, 20}), Delivery::Reliable);
        pump([&] {
          for (Agent& a : ag)
            if (!sess(a) || sess(a)->chatChannels[1] != 20) return false;
          return true;
        }, 2000);
        for (Agent& a : ag) a.c->send(encode(ChatSay{20, "Hallo von " + a.name}), Delivery::Reliable);
        chatted = pump([&] {
          for (Agent& a : ag)
            if (countOf(a, MsgType::ChatRelay) < 3) return false;
          return true;
        }, 3000);
        // a private chat: Ada invites Bob, he accepts, they talk, both leave
        {
          Agent &A = ag[0], &B = ag[1];
          A.c->send(encode(ChatPrivate{B.station, 3, 0, {}}), Delivery::Reliable);
          pump([&] { return countOf(B, MsgType::ChatPrivate) >= 1; }, 2000);
          B.c->send(encode(ChatPrivate{A.station, 0, 0, {}}), Delivery::Reliable);
          pump([&] { return srv->privateRooms() == 1 && countOf(A, MsgType::ChatPrivate) >= 1; }, 2000);
          A.c->send(encode(ChatChannel{4, 1001}), Delivery::Reliable);
          B.c->send(encode(ChatChannel{4, 1001}), Delivery::Reliable);
          pump([&] { return sess(A)->chatChannels[4] == 1001 && sess(B)->chatChannels[4] == 1001; }, 2000);
          const auto r0 = countOf(B, MsgType::ChatRelay);
          A.c->send(encode(ChatSay{1001, "unter uns"}), Delivery::Reliable);
          const bool heard = pump([&] { return countOf(B, MsgType::ChatRelay) > r0; }, 2000);
          A.c->send(encode(ChatPrivate{A.station, 5, 1001, {}}), Delivery::Reliable);
          pump([&] { return countOf(B, MsgType::ChatPrivate) >= 3; }, 2000);
          B.c->send(encode(ChatPrivate{B.station, 5, 1001, {}}), Delivery::Reliable);
          priv = pump([&] { return srv->privateRooms() == 0; }, 2000) && heard;
        }
        // city trade: every agent buys a good at its home city with the prices the server sent, puts it into a free
        // bay, then sells half of the agents' goods back
        {
          const Catalog& cat = srv->gameData().catalog();
          int goodId = -1;
          for (const auto& it : cat.items)
            if (goodId < 0 && it.artifact == CatalogItem::Artifact::None && !it.noData && it.w == 1 && it.h == 1 &&
                it.fillMax > 0 && !sarac::cargo::installsInBays(it) && !sarac::cargo::isBeacon(it) && it.price[0] + it.price[1] + it.price[2] + it.price[3] > 0)
              goodId = it.id;
          const CatalogItem* gi = cat.find(goodId);
          traded = gi != nullptr;
          for (Agent& a : ag) {
            if (!gi) break;
            const auto p0 = countOf(a, MsgType::CityPrices);
            a.c->send(encode(CityPricesRequest{uint8_t(a.city)}), Delivery::Reliable);
            pump([&] { return countOf(a, MsgType::CityPrices) > p0; }, 2000);
            std::optional<CityPrices> pr;
            for (auto it = a.inbox.rbegin(); it != a.inbox.rend() && !pr; ++it)
              if (peekType(*it) == MsgType::CityPrices) pr = decodeCityPrices(*it);
            if (!pr) { traded = false; break; }
            EconomyTable tb;
            tb.city = a.city;
            tb.low = pr->buy;
            tb.high = pr->sell;
            CityTrade buy;
            buy.kind = 0;
            buy.city = uint8_t(a.city);
            buy.item = int16_t(goodId);
            buy.amount = gi->fillMax;
            {
              ScopedEconomy e(tb);
              buy.price = buyPrice(*gi, false);
            }
            const auto bp = buyParts(*gi);
            for (int k = 0; k < 4; ++k) buy.parts[size_t(k)] = bp[size_t(k)];
            const int done0 = srv->cityTrades();
            a.c->send(encode(buy), Delivery::Reliable);
            pump([&] { return srv->cityTrades() == done0 + 1; }, 2000);
            a.book -= buy.price;
            // the client places it with its own cargo logic (Shop -> cargo::place) and reports its cargo
            Player p;
            srv->gameData().playerOf(0, a.items, a.ship, p);
            int bay = -1;
            if (!sarac::cargo::place(p, *gi, -1, -1, &bay) || bay < 0) { traded = false; break; }
            a.items = inv::itemsOf(p);
            const int c0 = srv->refusedCargo() + srv->refusedItems();
            a.c->send(encode(toCargo(int(a.book), 0, a.items, a.ship)), Delivery::Reliable);
            pump([&] { return sess(a) && std::any_of(sess(a)->items.begin(), sess(a)->items.end(), [&](const inv::Item& e) {
                                 return e.bay == bay && e.id == goodId;
                               }); }, 2000);
            traded = traded && srv->refusedCargo() + srv->refusedItems() == c0;
            if (a.city % 2 == 0) {  // Bob and Dan sell it back
              Player q;
              srv->gameData().playerOf(0, a.items, a.ship, q);
              Shop shop(cat, q);
              CityTrade sell;
              sell.kind = 1;
              sell.city = uint8_t(a.city);
              sell.item = int16_t(goodId);
              sell.slot = int16_t(bay);
              sell.fill = -1;
              sell.amount = sarac::cargo::fill(q, cat, bay);
              {
                ScopedEconomy e(tb);
                sell.price = shop.bayValue(bay);
                const auto sp = shop.bayParts(bay, 1);
                for (int k = 0; k < 4; ++k) sell.parts[size_t(k)] = sp[size_t(k)];
              }
              const int done1 = srv->cityTrades();
              a.c->send(encode(sell), Delivery::Reliable);
              pump([&] { return srv->cityTrades() == done1 + 1; }, 2000);
              a.book += sell.price;
              std::erase_if(a.items, [&](const inv::Item& e) { return e.bay == bay; });
              a.c->send(encode(toCargo(int(a.book), 0, a.items, a.ship)), Delivery::Reliable);
              pump([] { return false; }, 20);
            }
          }
          traded = traded && booksMatch(&bookWhy);
        }
        // money: Ada sends Bob 1000 credits
        {
          Agent &A = ag[0], &B = ag[1];
          const auto m0 = countOf(B, MsgType::MoneyTransfer);
          A.c->send(encode(MoneyTransfer{0, 1000, B.name}), Delivery::Reliable);
          transferred = pump([&] { return countOf(B, MsgType::MoneyTransfer) > m0; }, 2000);
          A.book -= 1000;
          B.book += 1000;
          transferred = transferred && booksMatch(&bookWhy);
        }
        // ---------- restart 1 ----------
        honest = refusedSum(&refusals) == 0;
        // the later scenes put the agents where they need them after a restart (first reports away from the gates)
        cfg.checkStartPlace = false;
        const auto memBefore = memDump();
        srv->stop(wall);
        pump([] { return false; }, 10);
        disconnectAll();
        srv.reset();
        stp.reset();
        const auto dbBefore = dumpDb(*db);
        if (startServer()) {
          const auto memAfter = memDump();
          diff1 = describe(memBefore, memAfter);
          restart1 = diff1.empty() && booksMatch(&bookWhy);
          rejoined1 = connect();
          for (Agent& a : ag) {
            a.c->send(encodeCargoRequest(), Delivery::Reliable);
            pump([&] { return lastCargo(a).has_value(); }, 2000);
            const auto cs = lastCargo(a);
            rejoined1 = rejoined1 && cs && cs->credits == a.book && !a.c->welcome().newPlayer;
            if (cs) a.ship = fromShipEntries(cs->ship);
          }
          (void)dbBefore;
        }
      }
      // ---------- server 2: towing into a city, a fight ----------
      if (rejoined1) {
        Agent &B = ag[1], &C = ag[2], &D = ag[3];
        // Bob stands above Cid at Cid's city (Janus), kingpin out; Dan a little away; Ada at home
        int32_t x = 0, z = 0, ax = 0, az = 0;
        cityCentre(C.city, x, z);
        cityCentre(ag[0].city, ax, az);
        place(ag[0], ax, az);
        place(C, x, z, 1000);
        place(B, x, z, 2400);
        place(D, wrapWorld(float(x) + 3000.0f), z, 1000);
        B.st.kingpin = KingpinEntry{1, C.station, 0, 1000, {0, 0, 1024}, {1024, 0, 0}};
        B.c->setOwnState(B.st);
        pump([&] {
          for (Agent& a : ag)
            if (!sess(a) || !sess(a)->hasState) return false;
          return sess(B)->state.kingpin.has_value();
        }, 2000);
        pump([] { return false; }, 15);
        B.c->send(encode(TowRequest{C.station}), Delivery::Reliable);
        pump([&] { return countOf(C, MsgType::TowRequest) >= 1; }, 2000);
        // the client accepts like World::towRequestFrom: towed by Bob at once, then the answer
        C.st.towedBy = B.station;
        C.c->setOwnState(C.st);
        C.c->send(encode(TowAnswer{B.station, true}), Delivery::Reliable);
        const bool paired = pump([&] { return sess(B)->towing == C.station && countOf(B, MsgType::TowAnswer) >= 1; }, 2000);
        // the winch pulls Cid up below Bob at the towing speed (World: FUN_004c32c0)
        while (C.st.pos[1] < B.st.pos[1] - 400) {
          C.st.pos[1] = std::min(C.st.pos[1] + 150, B.st.pos[1] - 400);
          C.c->setOwnState(C.st);
          pump([] { return false; }, 15);
        }
        pump([] { return false; }, 30);
        // the pair sails a little at the towing speed, then Bob docks into Janus with Cid: Cid's penalty is the server's
        sailing = true;
        B.vx = 400;
        C.vx = 400;
        pump([] { return false; }, 250);
        B.vx = C.vx = 0;
        pump([] { return false; }, 30);
        sailing = false;
        const int ti0 = srv->towedIntoCity();
        B.c->send(encode(CityEntered{0, uint8_t(C.city)}), Delivery::Reliable);
        const bool into = pump([&] { return srv->towedIntoCity() == ti0 + 1 && countOf(C, MsgType::CityEntered) >= 1; }, 2000);
        C.st.towedBy = 0;
        C.c->setOwnState(C.st);
        B.st.kingpin.reset();
        B.c->setOwnState(B.st);
        pump([] { return false; }, 30);
        towed = paired && into && sess(B)->towing == 0 && sess(C)->towedBy == 0;
        // Dan fires at Cid: the hits reach Cid, Cid is destroyed by Dan (exit code like Net_SendDestroyed)
        const auto h0 = countOf(C, MsgType::HitsTaken);
        D.c->send(encode(Hits{C.station, {{DamageKind::LightTorpedo, 1, 1, 200}}}, false), Delivery::Reliable);
        pump([&] { return countOf(C, MsgType::HitsTaken) > h0; }, 2000);
        const auto killsBefore = sess(D) ? sess(D)->player.kills : 0;
        const auto dr = destroyedReport(D.station, DamageKind::LightTorpedo);
        C.c->send(encode(dr), Delivery::Reliable);
        pump([&] { return sess(D) && sess(D)->player.kills == killsBefore + 1; }, 2000);
        fought = countOf(C, MsgType::HitsTaken) > h0 && sess(D) && sess(D)->player.kills == killsBefore + 1;
        // Cid's capsule comes up at home (a jump after a destruction); the server's cargo is his book from now on
        C.st.flags = SubState::Engine | SubState::Teleported;
        C.st.pos[1] = above(C.st.pos[0], C.st.pos[2], 1000);
        C.c->setOwnState(C.st);
        const auto n0 = countOf(C, MsgType::CargoState);
        C.c->send(encodeCargoRequest(), Delivery::Reliable);
        pump([&] { return countOf(C, MsgType::CargoState) > n0; }, 2000);
        if (auto cs = lastCargo(C)) {
          fought = fought && cs->credits == C.book;  // credits are not lost with the SARAC
          C.items = fromCargo(*cs);
          C.ship = fromShipEntries(cs->ship);
        }
        C.st.flags = SubState::Engine;
        C.c->setOwnState(C.st);
        pump([] { return false; }, 50);
        // ---------- restart 2 ----------
        honest = honest && refusedSum(&refusals) == 0;
        for (const Agent& a : ag) honest = honest && a.corrections == 0;
        const auto memBefore = memDump();
        srv->stop(wall);
        pump([] { return false; }, 10);
        disconnectAll();
        srv.reset();
        stp.reset();
        if (startServer()) {
          diff2 = describe(memBefore, memDump());
          restart2 = diff2.empty() && booksMatch(&bookWhy);
          rejoined2 = connect();
          for (Agent& a : ag) {
            a.c->send(encodeCargoRequest(), Delivery::Reliable);
            pump([&] { return lastCargo(a).has_value(); }, 2000);
            const auto cs = lastCargo(a);
            rejoined2 = rejoined2 && cs && cs->credits == a.book && !a.c->welcome().newPlayer;
          }
          // money to an offline agent: Ada leaves, Bob sends her 500 - a transaction row, booked at her next login
          {
            Agent &A = ag[0], &B = ag[1];
            A.c->leave();
            pump([&] { return srv->onlineCount() == 3; }, 2000);
            A.c.reset();
            A.t.reset();
            A.station = 0;
            const auto m0 = countOf(B, MsgType::Money) + countOf(B, MsgType::MoneyTransfer);
            const int64_t bob0 = sess(B)->player.account;
            B.c->send(encode(MoneyTransfer{0, 500, A.name}), Delivery::Reliable);
            pump([&] { return sess(B)->player.account == bob0 - 500 ||
                              countOf(B, MsgType::Money) + countOf(B, MsgType::MoneyTransfer) > m0; }, 2000);
            B.book -= 500;
            A.book += 500;
            A.t = sync.wrap(createTransport());
            A.c = std::make_unique<Client>(*A.t);
            A.c->start("127.0.0.1:" + std::to_string(cfg.port), A.name, uint8_t(cfg.gameMode));
            pump([&] { return A.c->state() == Client::State::Online && A.c->startInfoDone(); }, 4000);
            A.station = A.c->welcome().station;
            pump([&] { return sess(A) && sess(A)->player.account == A.book; }, 2000);
            const auto n0 = countOf(A, MsgType::CargoState);
            A.c->send(encodeCargoRequest(), Delivery::Reliable);
            pump([&] { return countOf(A, MsgType::CargoState) > n0; }, 2000);
            const auto cs = lastCargo(A);
            rejoined2 = rejoined2 && cs && cs->credits == A.book;
          }
          books = booksMatch(&bookWhy);
          honest = honest && refusedSum(&refusals) == 0;
          // the cheat client among the honest agents
          {
            int c0 = 0;
            for (const Agent& a : ag) c0 += a.corrections;
            cheat = soakCheater(*srv, cfg.port, uint8_t(cfg.gameMode), now, [&] { pump([] { return false; }, 1); },
                                ag[1].station, ag[1].st.pos, &cheatWhy, &sync);
            // the godmode cheater (crash and police damage kept to herself)
            godmode = soakGodmode(*vfs, *srv, cfg.port, uint8_t(cfg.gameMode), now, [&] { pump([] { return false; }, 1); },
                                  &godWhy, &sync);
            int c1 = 0;
            for (const Agent& a : ag) c1 += a.corrections;
            cheat = CK(cheat) && CK(c1 == c0);
          }
          for (Agent& a : ag) a.c->leave();
          pump([&] { return srv->onlineCount() == 0; }, 2000);
          srv->stop(wall);
        }
      }
      if (sync.lost()) refusals += " lost=" + std::to_string(sync.lost());  // messages that never arrived (SyncNet)
      disconnectAll();
      srv.reset();
      stp.reset();
      db.reset();
      std::filesystem::remove(dbPath);
      std::filesystem::remove_all(cfg.reportDir);
    }
    soakOk = CK(up1) && CK(joined) && CK(capital) && CK(moved) && CK(chatted) && CK(priv) && CK(traded) &&
             CK(transferred) && CK(restart1) && CK(rejoined1) && CK(towed) && CK(fought) && CK(restart2) &&
             CK(rejoined2) && CK(books) && CK(honest) && CK(cheat) && CK(godmode);
    std::printf("soak: refused/corrected {%s }, restart 1 {%s }, restart 2 {%s }, books {%s }, cheater {%s }, "
                "godmode {%s } %s\n", refusals.c_str(), diff1.c_str(), diff2.c_str(), bookWhy.c_str(), cheatWhy.c_str(),
                godWhy.c_str(), soakOk ? "ok" : "FAIL");
  }
  // the long run, part 2 - the systems soak leaves out, with honest clients that do what the client does
  // (its own rules: Shop / cargo::place / reftrade / DryDock / ShipYard / teleportLine) and the same three invariants:
  // no refusal or correction, credits and goods equal to the clients' books, the same state after each restart.
  // Salary (a simulated hour: the server's time source runs in 1-s steps), refinery (unit set, account, owner's put,
  // customer's sale, the unit's points), transport (call, way time, arrival paid), outpost (box shot down, mission,
  // own box set), fishing with the net and hunting (meat caught), dry dock repair and shipyard, beacon of a destroyed
  // SARAC (dropped, caught by another, sold for points).
  if (section({"soak2"})) {
    using namespace sarac::net;
    using namespace sarac::server;
    namespace inv = sarac::inv;
    bool up = false, joined = false, salary = false, refinery = false, refPoints = false, transport = false,
         restartA = false, outpost = false, mission = false, fish = false, hunt = false, restartB = false, dock = false,
         yard = false, beacon = false, restartC = false, books = false, honest = true, cheat = false, godmode = false;
    std::string err, diffA, diffB, diffC, refusals, bookWhy, steps, cheatWhy, godWhy;
    if (initNetworking(&err)) {
      const std::filesystem::path dbPath =
          tmpDir() / ("opensarac_soak2_" + std::to_string(sysPid()) + ".db");
      std::filesystem::remove(dbPath);
      auto db = sarac::db::open("sqlite:" + dbPath.string());
      Config cfg;  // the defaults of the server (jump check on, values from config/server)
      // the scripted agents have no life support (they never use oxygen or energy): the server's model is off here,
      // the honest consumption is measured in lifeHonest with the client's World
      cfg.checkLife = false;
      cfg.checkNoise = false;  // the scripted agents report the class's lowest noise (noiseCheck is tested alone)
      // except the clock: the salary hour runs in 1-s steps of the simulated clock while the messages travel in real
      // time - every clock sample then has a round trip of >= 1000 ms, the clients' estimates (half of it) may lead
      // the server by up to a few steps under the load of the parallel shards
      cfg.futureSlackMs = 5000;
      cfg.gameDir = vfs->gameDir().string();
      cfg.reportDir = (tmpDir() / ("opensarac_soak2_rep_" + std::to_string(sysPid()))).string();
      std::filesystem::remove_all(cfg.reportDir);
      SyncNet sync;  // every hop one simulated step (SyncNet)
      std::unique_ptr<Transport> stp;
      std::unique_ptr<Server> srv;
      int64_t now = 0, wall = 1000000;
      int stepMs = 20;
      auto startServer = [&]() {
        for (int k = 0; k < 32; ++k) {
          cfg.port = static_cast<uint16_t>(41000 + (sysPid() % 400) * 16 + k);
          stp = sync.wrap(createTransport());
          srv = std::make_unique<Server>(cfg, *db, *stp);
          if (srv->start(wall, nullptr)) return true;
        }
        return false;
      };
      struct Agent {
        std::string name;
        int city = 0;
        std::unique_ptr<Transport> t;
        std::unique_ptr<Client> c;
        std::vector<std::vector<uint8_t>> inbox;
        uint16_t station = 0;
        SubState st;
        int64_t book = 0;  // the client's own book of its credits
        inv::Items items;  // and of its goods
        inv::Ship ship;
        int cls = 0;       // its ship class
        EconomyTable table;  // the last prices the server sent (0x1F -> setEconomy), the client's price table
        int attacked = 0;  // cities whose outpost boxes it hit (FUN_0051bcfd), for the gun bits
        int corrections = 0;
        uint32_t hitsApplied = 0;  // the last HitsTaken::seq it booked (confirmed with each cargo report)
      };
      std::vector<Agent> ag(3);
      const char* names[] = {"Ada", "Bob", "Cid"};
      for (int i = 0; i < 3; ++i) {
        ag[size_t(i)].name = names[i];
        ag[size_t(i)].city = i + 1;
      }
      auto pump = [&](auto done, int limit) {
        for (int i = 0; i < limit && !done(); ++i) {
          now += stepMs;
          srv->tick(now, wall);
          for (Agent& a : ag) {
            if (!a.c) continue;
            a.c->tick(now);
            for (auto& m : a.c->takeInbox()) a.inbox.push_back(std::move(m));
            if (a.c->takeCorrection()) ++a.corrections;
          }
          sync.settle();
          std::this_thread::sleep_for(std::chrono::microseconds(500));
        }
        return done();
      };
      auto idle = [&](int n) { pump([] { return false; }, n); };
      auto countOf = [](const Agent& a, MsgType t) {
        return size_t(std::count_if(a.inbox.begin(), a.inbox.end(), [&](const auto& m) { return peekType(m) == t; }));
      };
      auto lastCargo = [](const Agent& a) -> std::optional<CargoState> {
        for (auto it = a.inbox.rbegin(); it != a.inbox.rend(); ++it)
          if (peekType(*it) == MsgType::CargoState) return decodeCargoState(*it);
        return std::nullopt;
      };
      // the messages of a type since index `from`
      auto since = [](const Agent& a, MsgType t, size_t from) {
        std::vector<std::vector<uint8_t>> v;
        for (size_t i = from; i < a.inbox.size(); ++i)
          if (peekType(a.inbox[i]) == t) v.push_back(a.inbox[i]);
        return v;
      };
      auto sess = [&](const Agent& a) { return a.station ? srv->station(a.station) : nullptr; };
      // the client's city missions: online it starts without the single player's start mission and follows the
      // server's 0x72 (setMission) / 0x74 (removeMission), main.cpp
      auto missionsOf = [](const Agent& a) {
        std::vector<sarac::CityMission> v;
        for (const auto& m : a.inbox)
          if (peekType(m) == MsgType::CityMission)
            if (auto d = sarac::net::decodeCityMission(m)) {  // the client's rule (main.cpp, FUN_0047f140 / FUN_0047f210)
              if (d->done) sarac::removeMission(v, d->city, d->item);
              else sarac::setMission(v, {d->city, d->item, d->price, d->amount});
            }
        return v;
      };
      // a price of the client: its own table and missions (the process-wide ones of the game code)
      auto priced = [&](const Agent& a, auto f) {
        ScopedEconomy e(a.table);
        ScopedMissions ms(missionsOf(a));
        return f();
      };
      auto refusedSum = [&](std::string* what) { return soakRefusedSum(*srv, what); };
      const GameData* gd = nullptr;
      const Catalog* cat = nullptr;
      int noiseLo = 0;
      // the client's gun bits (World: FUN_004c39f0) - in an outpost's gun zone: the cities at war with its home or that
      // banned it without their beacon aboard, plus the cities whose boxes it hit; a jump clears the latter
      auto guns = [&](Agent& a) -> uint32_t {
        bool zone = false;
        const OutpostBoard& ob = srv->outposts();
        for (int i = 0; i < ob.count() && !zone && !(a.st.flags & SubState::Capsule); ++i) {
          const Outpost& o = ob.layout(i);
          const int64_t cx = o.x + o.sizeX / 2, cz = o.z + o.sizeZ / 2;
          zone = sarac::inOutpostGunZone(o, double(cx + wrapDelta(wrapWorld(float(cx)), a.st.pos[0])),
                                         double(cz + wrapDelta(wrapWorld(float(cz)), a.st.pos[2])));
        }
        if (!zone || (a.st.flags & SubState::Teleported)) a.attacked = 0;
        if (!zone) return 0;
        const Server::Session* s = sess(a);
        const int home = a.city;
        int war = 0;
        for (int c = 1; c <= 4; ++c)
          if (c != home && srv->cityEconomy().city(home).war[size_t(c - 1)]) war |= 1 << (c - 1);
        const int banned = s ? s->player.cityFlags & 0xF : 0;
        Player p;
        gd->playerOf(a.cls, a.items, a.ship, p);
        return uint32_t(sarac::outpostGunCities(war, banned, sarac::cargo::beaconCityMask(p, *cat)) | (a.attacked & 0xF));
      };
      auto push = [&](Agent& a) {
        a.st.flags = (a.st.flags & ~SubState::kGunFlags) | (guns(a) << 16);
        a.c->setOwnState(a.st);
      };
      auto place = [&](Agent& a, int32_t x, int32_t z, int32_t y = 0) {  // y above the seabed + 3000
        a.st = SubState{};
        a.st.pos[0] = x;
        a.st.pos[1] = int32_t(gd->groundHeight(float(x), float(z))) + 3000 + y;
        // A292: above the static objects there (a city's buildings), where a real client could stand
        for (int k = 0; k < 200 && gd->insideObjectNet(float(x), float(a.st.pos[1]), float(z)); ++k) a.st.pos[1] += 500;
        a.st.pos[2] = z;
        a.st.shipType = uint8_t(a.cls);
        a.st.noise = uint8_t(noiseLo);
        a.st.flags = SubState::Engine;
        push(a);
      };
      auto cityCentre = [&](int c, int32_t& x, int32_t& z) {
        int ax = 0, az = 0, aw = 0, ad = 0;
        if (!gd->cityArea(c, ax, az, aw, ad)) return false;
        x = wrapWorld(float(ax + aw / 2));
        z = wrapWorld(float(az + ad / 2));
        return true;
      };
      auto playerOf = [&](const Agent& a) {
        Player p;
        gd->playerOf(a.cls, a.items, a.ship, p);
        p.credits = a.book;
        return p;
      };
      auto report = [&](Agent& a) {
        auto cs = toCargo(int(a.book), a.cls, a.items, a.ship);
        cs.hitsApplied = a.hitsApplied;
        a.c->send(encode(cs), Delivery::Reliable);
      };
      auto sorted = [](inv::Items v) {
        std::sort(v.begin(), v.end(), [](const inv::Item& x, const inv::Item& y) { return x.bay < y.bay; });
        return v;
      };
      // the report reached the server: its copy is the client's book again
      auto synced = [&](Agent& a) {
        return pump([&] {
          const Server::Session* s = sess(a);
          return s && s->granted.empty() && sorted(s->items) == sorted(a.items) && s->player.account == a.book;
        }, 8000);
      };
      auto sendMe = [&](Agent& a, const std::vector<uint8_t>& m) { a.c->send(m, Delivery::Reliable); };
      auto connect = [&]() {
        for (Agent& a : ag) {
          a.t = sync.wrap(createTransport());
          a.c = std::make_unique<Client>(*a.t);
          a.inbox.clear();
          a.c->start("127.0.0.1:" + std::to_string(cfg.port), a.name, uint8_t(cfg.gameMode));
        }
        const bool on = pump([&] {
          for (Agent& a : ag)
            if (a.c->state() != Client::State::Online || !a.c->startInfoDone()) return false;
          return true;
        }, 4000);
        for (Agent& a : ag) a.station = a.c->welcome().station;
        return on;
      };
      auto disconnectAll = [&]() {
        for (Agent& a : ag) {
          a.c.reset();
          a.t.reset();
          a.station = 0;
        }
      };
      // the books against the server (online: the session; offline: the record)
      auto booksMatch = [&](std::string* why) {
        bool ok = true;
        PlayerStore ps(*db);
        for (const Agent& a : ag) {
          long long acc = -1;
          inv::Items items;
          if (const Server::Session* s = sess(a)) {
            acc = s->player.account;
            items = s->items;
          } else if (auto r = ps.find(a.name, cfg.gameMode)) {
            acc = r->account;
            inv::fromText(r->cargoSpace[0], items);
          }
          if (acc != a.book || sorted(items) != sorted(a.items)) {
            ok = false;
            if (why) *why += " " + a.name + ":" + std::to_string(acc) + "/" + std::to_string(a.book) + "," +
                             std::to_string(items.size()) + "/" + std::to_string(a.items.size());
          }
        }
        return ok;
      };
      // a restart: the run so far honest, memory == memory after the restart, the books in the database; then everybody
      // back at his last place (the client restores it) and his cargo from the server equal to his book
      auto restart = [&](std::string& diff) {
        honest = honest && refusedSum(&refusals) == 0;
        for (const Agent& a : ag) honest = honest && a.corrections == 0;
        const auto before = soakMemDump(*srv, now);
        srv->stop(wall);
        idle(10);
        std::vector<SubState> was;
        for (Agent& a : ag) was.push_back(a.st);
        disconnectAll();
        srv.reset();
        stp.reset();
        now = 0;  // a new server process: its clock (main.cpp, steady_clock since the start) begins at 0
        if (!startServer()) return false;
        gd = &srv->gameData();
        cat = &gd->catalog();
        diff = soakDescribe(before, soakMemDump(*srv, now));
        const bool same = diff.empty() && booksMatch(&bookWhy);
        bool ok = connect() && same;
        for (size_t i = 0; ok && i < ag.size(); ++i) {
          Agent& a = ag[i];
          a.st = was[i];
          a.st.flags &= ~SubState::Teleported;
          a.st.weapons.clear();
          a.attacked = 0;  // a new login enters a new world: the outpost attack flags start empty
          push(a);
        }
        ok = ok && pump([&] {
          for (Agent& a : ag)
            if (!sess(a) || !sess(a)->hasState) return false;
          return true;
        }, 8000);
        for (Agent& a : ag) {
          if (!ok) break;
          a.c->send(encodeCargoRequest(), Delivery::Reliable);
          ok = pump([&] { return lastCargo(a).has_value(); }, 8000);
          const auto cs = lastCargo(a);
          ok = ok && cs && cs->credits == a.book && sorted(fromCargo(*cs)) == sorted(a.items) && !a.c->welcome().newPlayer;
        }
        return ok;
      };
      // a city's prices as the client gets them (0x1E / 0x1F)
      auto cityTable = [&](Agent& a, int city, EconomyTable& tb) {
        const size_t p0 = countOf(a, MsgType::CityPrices);
        sendMe(a, encode(CityPricesRequest{uint8_t(city)}));
        if (!pump([&] { return countOf(a, MsgType::CityPrices) > p0; }, 8000)) return false;
        std::optional<CityPrices> pr;
        for (auto it = a.inbox.rbegin(); it != a.inbox.rend() && !pr; ++it)
          if (peekType(*it) == MsgType::CityPrices) pr = decodeCityPrices(*it);
        if (!pr) return false;
        tb.city = city;
        tb.low = pr->buy;
        tb.high = pr->sell;
        tb.valid = true;
        a.table = tb;
        return true;
      };
      // the city shop: the client places the item with its own cargo logic first, then buys it (0x20) and reports
      auto buy = [&](Agent& a, int city, int id) -> int {
        const CatalogItem* it = cat->find(id);
        EconomyTable tb;
        if (!it || !cityTable(a, city, tb)) return -1;
        CityTrade m;
        m.kind = 0;
        m.city = uint8_t(city);
        m.item = int16_t(id);
        m.amount = it->fillMax > 0 ? it->fillMax : 0;
        m.price = priced(a, [&] { return buyPrice(*it, false); });
        const auto bp = buyParts(*it);
        for (int k = 0; k < 4; ++k) m.parts[size_t(k)] = bp[size_t(k)];
        Player p = playerOf(a);
        int bay = -1;
        if (m.price > a.book || !sarac::cargo::place(p, *it, -1, -1, &bay) || bay < 0) return -1;
        const int d0 = srv->cityTrades();
        sendMe(a, encode(m));
        if (!pump([&] { return srv->cityTrades() == d0 + 1; }, 8000)) return -1;
        a.book -= m.price;
        a.items = inv::itemsOf(p);
        report(a);
        return synced(a) ? bay : -1;
      };
      // the city shop: sell the object in `bay` (0x20 kind 1, the price of Shop::bayValue)
      auto sell = [&](Agent& a, int city, int bay) {
        EconomyTable tb;
        if (!cityTable(a, city, tb)) return false;
        Player p = playerOf(a);
        Shop shop(*cat, p);
        CityTrade m;
        m.kind = 1;
        m.city = uint8_t(city);
        m.item = int16_t(p.cargo[size_t(bay)]);
        m.slot = int16_t(bay);
        for (const inv::Item& e : a.items)
          if (e.bay == bay) {
            m.fill = e.fill;
            m.ammo = int16_t(e.ammo);
          }
        const CatalogItem* it = cat->find(m.item);
        m.amount = it && it->fillMax > 0 ? sarac::cargo::fill(p, *cat, bay) : 0;
        priced(a, [&] {
          m.price = shop.bayValue(bay);
          const auto sp = shop.bayParts(bay, 1);
          for (int k = 0; k < 4; ++k) m.parts[size_t(k)] = sp[size_t(k)];
          return 0;
        });
        const int d0 = srv->cityTrades();
        sendMe(a, encode(m));
        if (!pump([&] { return srv->cityTrades() == d0 + 1; }, 8000)) return false;
        a.book += m.price;
        std::erase_if(a.items, [&](const inv::Item& e) { return e.bay == bay; });
        report(a);
        return synced(a);
      };
      // the teleporter (TELEPORT.DLG FUN_004db770 / FUN_004d9390): the lowest allowed height, its price from the own
      // place; the jump is reported with the Teleported bit until the server answered
      std::string tpWhy;  // the reason of a failed jump (diagnosis)
      auto teleport = [&](Agent& a, int32_t x, int32_t z) {
        const float g = gd->groundHeight(float(x), float(z));
        int h = -1;
        for (int k = 4; k <= 300 && h < 0; ++k)  // A292: a height free of the city's buildings
          if (teleportHeightCheck(gd->seaLevel(), g, k) == 0 &&
              !gd->insideObjectNet(float(wrapWorld(float(x))), g + float(k * 100), float(wrapWorld(float(z)))))
            h = k;
        if (h < 0) return tpWhy = "height", false;
        const int cost = teleportLine(a.st.pos[0], a.st.pos[1], a.st.pos[2], wrapWorld(float(x)), wrapWorld(float(z)),
                                      int(g), h, kWorldSize, kWorldSize).cost;
        if (cost > a.book) return tpWhy = "cost " + std::to_string(cost) + " > " + std::to_string(a.book), false;
        const int pu0 = srv->purchases();
        sendMe(a, encode(Purchase{5, 0, -1, h, x, z}));
        if (!pump([&] { return srv->purchases() == pu0 + 1; }, 8000)) return tpWhy = "purchase", false;
        a.book -= cost;
        a.st.pos[0] = wrapWorld(float(x));
        a.st.pos[1] = int32_t(g) + h * 100;
        a.st.pos[2] = wrapWorld(float(z));
        a.st.vel[0] = a.st.vel[1] = a.st.vel[2] = 0;
        a.st.flags |= SubState::Teleported;
        push(a);
        const bool there = pump([&] {
          const Server::Session* s = sess(a);
          return s && s->state.pos[0] == a.st.pos[0] && s->state.pos[2] == a.st.pos[2];
        }, 8000);
        idle(20);  // the answer clears the client's jump bit
        a.st.flags &= ~SubState::Teleported;
        push(a);
        idle(15);
        if (!there) tpWhy = "position";
        else if (!synced(a)) tpWhy = "synced";
        return there && synced(a);
      };
      // a shot: a new weapon entry in the own report (a launch for the server), gone again with a later report
      uint8_t shotId = 0;
      auto shoot = [&](Agent& a, WeaponType type) {
        const int64_t v0 = sess(a) ? sess(a)->stateVersion : 0;
        WeaponEntry w;
        w.type = type;
        w.id = uint8_t(1 + shotId++ % 60);
        w.pos[0] = a.st.pos[0];
        w.pos[1] = a.st.pos[1];
        w.pos[2] = a.st.pos[2];
        w.speed = w.maxSpeed = 2000;
        a.st.weapons = {w};
        push(a);
        return pump([&] { return sess(a) && sess(a)->stateVersion > v0 + 1 && !sess(a)->state.weapons.empty(); }, 8000);
      };
      auto unshoot = [&](Agent& a) {
        a.st.weapons.clear();
        push(a);
        idle(20);
      };
      // a step of the run: its result, on failure with the counters so far
      auto note = [&](const char* what, bool ok) {
        steps += std::string(" ") + what + "=" + (ok ? "1" : "0");
        if (!ok) refusedSum(&steps);
        return ok;
      };
      // ---------- server 1: join, salary, refinery, transport ----------
      up = startServer();
      if (up) {
        gd = &srv->gameData();
        cat = &gd->catalog();
        const ShipInfo* si = srv->mineField().ship(0);
        noiseLo = si ? noiseBounds(*si).first : 0;
        joined = connect();
        // each agent joins its city, then leaves it through a gate (A307: the first report at a gate's exit)
        for (Agent& a : ag) {
          const auto n0 = countOf(a, MsgType::CargoState);
          sendMe(a, encode(Destroyed{0, CauseJoinCity, uint8_t(a.city)}));
          pump([&] { return countOf(a, MsgType::CargoState) > n0; }, 8000);
          if (auto cs = lastCargo(a)) {
            a.book = cs->credits;
            a.items = fromCargo(*cs);
            a.ship = fromShipEntries(cs->ship);
            a.cls = cs->shipClass;
          }
          joined = joined && a.book > 0;
        }
        for (Agent& a : ag) {
          int32_t x = 0, z = 0, gate[3]{};
          cityCentre(a.city, x, z);
          const int32_t centre[3] = {x, 0, z};
          if (sess(a)) srv->atCityExit(*sess(a), a.city, centre, gate);
          place(a, gate[0], gate[2]);
        }
        joined = joined && pump([&] {
          for (Agent& a : ag)
            if (!sess(a) || !sess(a)->hasState) return false;
          return true;
        }, 8000);
        // the restarts take the agents back to their places at sea (a scripted resume, no city exit)
        cfg.checkStartPlace = false;
        joined = note("joined", joined);
        // salary: an hour at sea in 1-s steps of the server's clock, then Salary_Pay (0x92) for one hour each
        stepMs = 1000;
        pump([&] {
          for (Agent& a : ag)
            if (!sess(a) || sess(a)->salaryMs < 3600 * 1000) return false;
          return true;
        }, 12000);  // ends as soon as every agent has the hour; the reserve is for the 8 parallel shards
        stepMs = 20;
        salary = true;
        for (Agent& a : ag) {
          const size_t m0 = a.inbox.size();
          sendMe(a, encode(SalaryRequest{1}));
          pump([&] { return !since(a, MsgType::Money, m0).empty(); }, 8000);
          const auto mv = since(a, MsgType::Money, m0);
          const auto paid = mv.empty() ? std::nullopt : decodeMoney(mv.back());
          salary = salary && paid && paid->kind == 5 && paid->amount > 0;
          if (paid) a.book += paid->amount;
        }
        salary = note("salary", salary && booksMatch(&bookWhy));
        // refinery: Ada buys a level-1 unit and a raw good at home, Bob a raw good; Ada jumps to a free refinery,
        // launches the unit (stopped) and sets it: the refinery is hers, the points of the unit come from the server
        int veg = -1, box1 = -1;
        for (const auto& it : cat->items) {
          if (veg < 0 && it.refill == Refill::Goods && goodsTypeCode(it) == 4 && it.fillMax > 0 && !it.noData) veg = it.id;
          if (it.keyword == "REFINERY_BOX_1") box1 = it.id;
        }
        const RefineryBoard& rb = srv->refineries();
        int r = -1, k = -1;
        for (int i = 0; i < rb.count() && r < 0; ++i) {
          if (rb.owner(i).cityOwned || rb.owner(i).player) continue;
          for (int j = 0; j < int(rb.refinery(i).places.size()) && k < 0; ++j)
            if (!rb.refinery(i).places[size_t(j)].torpedo && rb.refinery(i).places[size_t(j)].level == 0) k = j;
          if (k >= 0) r = i;
        }
        Agent &A = ag[0], &B = ag[1];
        const int bayBox = r >= 0 ? buy(A, A.city, box1) : -1;
        const int bayVegA = bayBox >= 0 ? buy(A, A.city, veg) : -1;
        const int bayVegB = bayVegA >= 0 ? buy(B, B.city, veg) : -1;
        refinery = note("bought", bayVegB >= 0);
        if (refinery) {
          const RefineryPlace& pl = rb.refinery(r).places[size_t(k)];
          refinery = note("jumpA", teleport(A, pl.x, pl.z));
          const int score0 = sess(A)->player.score, rsc0 = srv->refineryScores();
          const size_t s0 = A.inbox.size();
          sendMe(A, encode(RefineryBox{uint8_t(r), uint8_t(k), 1, 0, false}));
          refinery = refinery && pump([&] { return sess(A)->boxFlights.size() == 1; }, 8000);
          std::erase_if(A.items, [&](const inv::Item& e) { return e.bay == bayBox; });
          report(A);
          refinery = refinery && synced(A);
          sendMe(A, encode(RefineryBox{uint8_t(r), uint8_t(k), 1, 1, false}));
          refinery = note("unit", refinery && pump([&] {
                                    return rb.owner(r).player == sess(A)->player.index && srv->refineryScores() == rsc0 + 1;
                                  }, 8000));
          pump([&] { return !since(A, MsgType::Score, s0).empty(); }, 8000);
          refPoints = note("points", refinery && sess(A)->player.score == score0 + srv->scoreTable().scoreByAction(0xB, 0) &&
                                         !since(A, MsgType::Score, s0).empty());
          // the unit works after its build time; Ada pays into the refinery account and puts her raw good in
          wall += 60;
          idle(10);
          const int level = rb.refinery(r).activeLevel(wall);
          const size_t a0 = A.inbox.size();
          sendMe(A, encode(RefineryAccount{uint8_t(r), 0, 3000}));
          pump([&] { return !since(A, MsgType::RefineryAccount, a0).empty(); }, 8000);
          const auto av = since(A, MsgType::RefineryAccount, a0);
          const auto ans = av.empty() ? std::nullopt : decodeRefineryAccount(av.back());
          refinery = note("account", refinery && level >= 1 && ans && ans->kind == 1);
          A.book -= 3000;
          {
            Player p = playerOf(A);
            RefineryEconomy e = rb.stockOf(r);  // the stock the owner sees (0x4D)
            refinery = refinery && sarac::reftrade::put(p, *cat, e, bayVegA, false) > 0;
            sendMe(A, encode(RefineryGoods{uint8_t(r), 0, uint8_t(bayVegA), 0, 0, -1}));
            A.items = inv::itemsOf(p);
            report(A);
            refinery = note("put", refinery && synced(A) && rb.stockOf(r).totalUnits() > 0);
          }
          // Bob jumps there, docks as a customer (0x79 -> 0x5E) and sells his raw good from the refinery account
          refinery = note("jumpB", refinery && teleport(B, pl.x, pl.z));
          const size_t v0 = B.inbox.size();
          sendMe(B, encode(RefineryVisit{uint8_t(r), 1}));
          pump([&] { return !since(B, MsgType::RefinerySellInfo, v0).empty(); }, 8000);
          const auto iv = since(B, MsgType::RefinerySellInfo, v0);
          const auto info = iv.empty() ? std::nullopt : decodeRefinerySellInfo(iv.back());
          if (refinery && info) {
            Player p = playerOf(B);
            const CatalogItem* vi = cat->find(veg);
            const int ri = vi ? sarac::reftrade::regulatorIndex(*vi) : -1;
            long acc = info->account;
            RefineryEconomy e = rb.stockOf(r);
            // A280: the server's copy of Bob's mission list is the list Bob holds (one entry per city + ware)
            refinery = note("missions", refinery && sess(B)->missions == missionsOf(B));
            const long price = priced(B, [&] {
              return sarac::reftrade::sellToRefinery(p, *cat, bayVegB, false, info->cityOwned != 0,
                                                     ri >= 0 ? info->regulators[ri] : 0, &acc, level, &e);
            });
            refinery = price > 0;
            sendMe(B, encode(RefineryGoods{uint8_t(r), 3, uint8_t(bayVegB), 0, 0, -1}));
            B.book = p.credits;
            B.items = inv::itemsOf(p);
            report(B);
            refinery = note("sold", refinery && synced(B));
          } else {
            refinery = note("visit", false);
          }
          sendMe(B, encode(RefineryVisit{uint8_t(r), 0}));
          pump([&] { return sess(B)->visiting == -1; }, 8000);
          // transport: Ada sends the stock to her city (transportPrice), reports the way time, the city pays on arrival
          const size_t t0 = A.inbox.size();
          const int price = sarac::transportPrice(A.city, A.city);
          sendMe(A, encode(TransportReport{TransportReportKind::Call, 0, uint8_t(r), uint8_t(A.city), 0, 0}));
          auto asked = [&] {
            uint16_t id = 0;
            for (const auto& m : since(A, MsgType::TransportInfo, t0))
              if (auto ti = decodeTransportInfo(m); ti && ti->kind == TransportInfoKind::WayTimeWanted) id = ti->id;
            return id;
          };
          pump([&] { return asked() != 0; }, 8000);
          const uint16_t tid = asked();
          transport = tid != 0 && srv->transports().all().size() == 1;
          A.book -= price;
          const int32_t way = transport ? srv->transports().all()[0].wayMs : 0;  // the client's own route estimate
          sendMe(A, encode(TransportReport{TransportReportKind::WayTime, tid, 0, 0, way, 0}));
          pump([&] { return transport && srv->transports().all()[0].wayReported; }, 8000);
          transport = note("call", transport && synced(A));
          const size_t m0 = A.inbox.size();
          wall += way / 1000 + 2;
          pump([&] { return !since(A, MsgType::Money, m0).empty(); }, 8000);
          const auto mv = since(A, MsgType::Money, m0);
          const auto paid = mv.empty() ? std::nullopt : decodeMoney(mv.back());
          transport = note("arrived", transport && paid && paid->kind == 4 && paid->amount > 0 && srv->transports().all().empty());
          if (paid) A.book += paid->amount;
          transport = transport && synced(A) && booksMatch(&bookWhy);
        }
        // ---------- restart A ----------
        restartA = note("restartA", restart(diffA));
      }
      // ---------- server 2: outpost, fishing, hunting ----------
      if (restartA) {
        Agent &A = ag[0], &B = ag[1], &C = ag[2];
        // outpost: Cid buys his city's control box, jumps to platform 0 of an outpost of city 4, shoots its box down
        // (two hits of 130, one per shot) - the recapture mission of city 4 starts -, then sets his own box
        int cbox = -1;
        for (const auto& it : cat->items)
          if (it.keyword == "CITY_" + std::to_string(C.city) + "_CONTROL_BOX") cbox = it.id;
        int op = -1;
        for (int i = 0; i < srv->outposts().count() && op < 0; ++i)
          if (srv->outposts().state(i).home == 4 && srv->outposts().state(i).slots[0].box == 4) op = i;
        const int bayBox = op >= 0 ? buy(C, C.city, cbox) : -1;
        outpost = note("boxBought", bayBox >= 0);
        if (outpost) {
          const OutpostPart& p0 = srv->outposts().layout(op).platforms[0];
          outpost = note("jumpC", teleport(C, p0.x, p0.z));
          const size_t m0 = A.inbox.size();
          for (int hit = 0; hit < 2 && outpost; ++hit) {
            outpost = shoot(C, WeaponType::LightTorpedo);
            sendMe(C, encode(OutpostDamage{uint8_t(op), 0, 130}));
            C.attacked |= 1 << (4 - 1);
            push(C);
            outpost = outpost && pump([&] { return srv->outposts().state(op).slots[0].damage >= 130 * (hit + 1) ||
                                                   srv->outposts().state(op).slots[0].box == 0; }, 8000);
            unshoot(C);
          }
          outpost = note("shotDown", outpost && srv->outposts().state(op).slots[0].box == 0);
          pump([&] { return !since(A, MsgType::OutpostMission, m0).empty(); }, 8000);
          const auto mv = since(A, MsgType::OutpostMission, m0);
          const auto mi = mv.empty() ? std::nullopt : decodeOutpostMission(mv.back());
          mission = note("mission", mi && mi->outpost == op && mi->city == 4 && mi->start &&
                                        srv->outposts().state(op).recapture == 4);
          // the own box: launched (the device leaves the cargo) and set
          sendMe(C, encode(OutpostBox{uint8_t(op), 0, uint8_t(C.city), 0}));
          outpost = outpost && pump([&] { return sess(C)->outpostFlights.size() == 1; }, 8000);
          std::erase_if(C.items, [&](const inv::Item& e) { return e.bay == bayBox; });
          report(C);
          outpost = outpost && synced(C);
          const int score0 = sess(C)->player.score;
          sendMe(C, encode(OutpostBox{uint8_t(op), 0, uint8_t(C.city), 1}));
          outpost = note("boxSet", outpost && pump([&] {
                                     return srv->outposts().state(op).slots[0].box == C.city &&
                                            srv->outposts().state(op).slots[0].player == sess(C)->player.index;
                                   }, 8000) && sess(C)->player.score >= score0);
        }
        // fishing: Bob jumps to a school, casts the net of his start equipment (0x0F entry), the school is in the net
        // (0x2C) and drawn in (0x13): the fish come from the server, the client puts them into the cargo (FUN_0042d6b0)
        const Animals* an = gd->animals();
        int school = -1, beast = -1;
        for (int i = 0; an && i < int(an->animals().size()); ++i) {
          const AnimalType& ty = an->types()[size_t(an->animals()[size_t(i)].type)];
          if (school < 0 && ty.group && ty.trupIndex > 0 && cat->find(ty.trupIndex) && an->animals()[size_t(i)].count > 0)
            school = i;
          if (beast < 0 && !ty.group && ty.maxDamageLevel > 0 && ty.trupIndex > 0 && cat->find(ty.trupIndex)) beast = i;
        }
        fish = school >= 0 && teleport(B, int32_t(an->animals()[size_t(school)].cx), int32_t(an->animals()[size_t(school)].cz));
        if (!fish) steps += " (jumpFish: " + (school < 0 ? std::string("no school") : tpWhy) + ")";
        fish = note("jumpFish", fish);
        if (fish) {
          const Animal& sa = an->animals()[size_t(school)];
          fish = shoot(B, WeaponType::Net);
          const size_t g0 = sess(B)->granted.size();
          const int64_t t = B.c->clock().serverTime(now);
          sendMe(B, encode(AnimalEvent{AnimalEventKind::Net, uint16_t(school), B.station, 0, t}));
          AnimalKilled kq;
          kq.animal = uint16_t(school);
          kq.station = B.station;
          kq.time = t;
          kq.pos[0] = wrapWorld(sa.cx);
          kq.pos[1] = B.st.pos[1];
          kq.pos[2] = wrapWorld(sa.cz);
          kq.up[1] = 1024;
          kq.dir[2] = 1024;
          sendMe(B, encode(kq));
          fish = fish && pump([&] { return sess(B)->granted.size() >= g0 + size_t(sa.count); }, 8000);
          unshoot(B);
          const CatalogItem* fi = cat->find(an->types()[size_t(sa.type)].trupIndex);
          Player p = playerOf(B);
          int caught = 0;
          for (int n = 0; n < sa.count && fi; ++n) caught += sarac::cargo::addCaught(p, *cat, *fi) >= 0;
          B.items = inv::itemsOf(p);
          report(B);
          fish = note("fish", fish && caught > 0 && synced(B));
        }
        // hunting: Ada jumps to a mortal animal, shoots it (0x13); its meat lies there and she catches a piece
        hunt = beast >= 0 && teleport(A, int32_t(an->animals()[size_t(beast)].cx), int32_t(an->animals()[size_t(beast)].cz));
        if (!hunt) steps += " (jumpHunt: " + (beast < 0 ? std::string("no animal") : tpWhy) + ")";
        hunt = note("jumpHunt", hunt);
        if (hunt) {
          const Animal& ba = an->animals()[size_t(beast)];
          hunt = shoot(A, WeaponType::LightTorpedo);
          AnimalKilled kq;
          kq.animal = uint16_t(beast);
          kq.station = A.station;
          kq.time = A.c->clock().serverTime(now);
          kq.pos[0] = wrapWorld(ba.cx);
          kq.pos[1] = A.st.pos[1] - 500;
          kq.pos[2] = wrapWorld(ba.cz);
          kq.up[1] = 1024;
          kq.dir[2] = 1024;
          const size_t k0 = A.inbox.size();
          sendMe(A, encode(kq));
          hunt = hunt && pump([&] { return !since(A, MsgType::AnimalKilled, k0).empty(); }, 8000);
          unshoot(A);
          const int meat = an->types()[size_t(ba.type)].trupIndex;
          sendMe(A, encode(Pickup{-1, int16_t(meat)}));
          hunt = hunt && pump([&] { return !sess(A)->granted.empty(); }, 8000);
          Player p = playerOf(A);
          hunt = hunt && sarac::cargo::addCaught(p, *cat, *cat->find(meat)) >= 0;
          A.items = inv::itemsOf(p);
          report(A);
          hunt = note("meat", hunt && synced(A));
        }
        // ---------- restart B ----------
        restartB = note("restartB", restart(diffB));
      }
      // ---------- server 3: dry dock, beacon, shipyard ----------
      if (restartB) {
        Agent &A = ag[0], &B = ag[1], &C = ag[2];
        int32_t x3 = 0, z3 = 0;
        cityCentre(C.city, x3, z3);
        // everybody to Cid's city; Bob's torpedo damages Ada's ship (her client books the damage with the shared damage
        // function and confirms the hit), the dry dock repairs a damaged device at the price of DryDock abroad
        // (Purchase kind 1)
        dock = note("jumpDock", teleport(A, x3, z3) && teleport(B, x3 + 2000, z3) && teleport(C, x3 - 2000, z3));
        if (dock) {
          const size_t h0 = countOf(A, MsgType::HitsTaken);
          sendMe(B, encode(Hits{A.station, {{DamageKind::LightTorpedo, 1, 1, 200}}}, false));
          dock = pump([&] { return countOf(A, MsgType::HitsTaken) > h0; }, 8000);
          Player p = playerOf(A);
          for (const auto& m : since(A, MsgType::HitsTaken, h0))
            if (auto h = decodeHits(m, true)) {
              for (const HitEntry& e : h->entries) inv::applyDamage(p, *cat, e.amount, e.value, e.kind);
              A.hitsApplied = std::max(A.hitsApplied, h->seq);
            }
          dock = dock && A.hitsApplied > 0;
          int slot = -1;
          for (int s = 0; s < int(p.ship.slots().size()) && slot < 0; ++s)
            if (const ShipSystems::Device* d = p.ship.device(s); d && d->damage > 0) {
              Player q = p;
              DryDock dd(*cat, q);
              dd.setPlace(true, C.city);
              dd.selectSlot(s);
              const int pr = priced(A, [&] { return dd.actionPrice(DryDock::kActRepair, 0); });
              if (pr > 0 && pr <= A.book) slot = s;
            }
          if (dock && slot >= 0) {
            A.items = inv::itemsOf(p);
            A.ship = inv::shipOf(p);
            report(A);
            dock = synced(A) && pump([&] { return sess(A)->ship == A.ship; }, 8000);
            EconomyTable tb;
            dock = dock && cityTable(A, C.city, tb);  // docked in Janus: its prices (City_DepartmentHandler)
            DryDock dd(*cat, p);
            dd.setPlace(true, C.city);
            dd.selectSlot(slot);
            dock = dock && priced(A, [&] { return dd.perform(DryDock::kActRepair, 0); }) == 0;
            const int pu0 = srv->purchases();
            sendMe(A, encode(Purchase{uint8_t(DryDock::kActRepair), uint8_t(C.city), int16_t(slot), 0, 0, 0}));
            dock = dock && pump([&] { return srv->purchases() == pu0 + 1; }, 8000);
            A.book = p.credits;
            A.items = inv::itemsOf(p);
            A.ship = inv::shipOf(p);
            report(A);
            dock = dock && synced(A) && sess(A)->ship == A.ship;
          } else {
            dock = false;
          }
          dock = note("repaired", dock);
        }
        // beacon: Ada destroys Cid (rank 1) - his beacon (points, home Janus) lies below him; Ada catches it (her client
        // takes its data from the deposit) and sells it in Janus: event 3 with the beacon's rank
        int sc0 = 0, rank = 0;
        {
          const int drop0 = srv->beaconsDropped();
          rank = srv->scoreTable().rankOf(uint32_t(std::max(sess(C)->player.score, 0)));
          const size_t d0 = countOf(A, MsgType::Deposit);
          const size_t h0 = countOf(C, MsgType::HitsTaken);
          sendMe(A, encode(Hits{C.station, {{DamageKind::LightTorpedo, 1, 1, 200}}}, false));
          pump([&] { return countOf(C, MsgType::HitsTaken) > h0; }, 8000);
          sendMe(C, encode(destroyedReport(A.station, DamageKind::LightTorpedo)));
          beacon = pump([&] { return srv->beaconsDropped() == drop0 + 1 && countOf(A, MsgType::Deposit) > d0; }, 8000);
          // Cid's escape capsule at the place (the capsule bit after a destruction); his cargo is the server's now
          C.st.flags = SubState::Engine | SubState::Capsule;
          push(C);
          const auto n0 = countOf(C, MsgType::CargoState);
          sendMe(C, encodeCargoRequest());
          pump([&] { return countOf(C, MsgType::CargoState) > n0; }, 8000);
          if (auto cs = lastCargo(C)) {
            beacon = beacon && cs->credits == C.book;
            C.items = fromCargo(*cs);
            C.ship = fromShipEntries(cs->ship);
          }
          beacon = note("dropped", beacon && pump([&] { return sess(C)->hasState && (sess(C)->state.flags & SubState::Capsule); }, 8000));
          std::optional<Deposit> dep;
          for (const auto& m : since(A, MsgType::Deposit, d0))
            if (auto d = decodeDeposit(m); d && d->kind == 0) dep = d;
          int bay = -1;
          if (beacon && dep) {
            sendMe(A, encode(Pickup{-2, int16_t(dep->item)}));
            beacon = pump([&] { return !sess(A)->granted.empty(); }, 8000);
            Player p = playerOf(A);
            bay = sarac::cargo::addCaught(p, *cat, *cat->find(dep->item));
            if (bay >= 0) {  // World::collect: the beacon's data travel in the cargo attributes
              sarac::cargo::sync(p);
              p.cargoDamage[size_t(bay)] = dep->points;
              p.cargoPacked[size_t(bay)] = dep->home;
            }
            A.items = inv::itemsOf(p);
            report(A);
            beacon = note("caught", beacon && bay >= 0 && synced(A));
          } else {
            beacon = note("deposit", false);
          }
          if (beacon) {
            const int bs0 = srv->beaconScores();
            sc0 = sess(A)->player.score;
            beacon = sell(A, C.city, bay);
            beacon = note("beaconSold", beacon && pump([&] { return srv->beaconScores() == bs0 + 1; }, 8000) &&
                                            sess(A)->player.score == sc0 + srv->scoreTable().scoreByAction(3, rank) &&
                                            rank >= 1);
          }
        }
        // shipyard: Cid's capsule gets a new SARAC of his class at home (ShipYard in capsule mode: the price is the
        // repair of the damaged devices), the cargo is converted; then he sails on without the capsule bit
        {
          Player yp = playerOf(C);
          yp.points = std::max(sess(C)->player.score, 0);  // the score the client got (0x91)
          yp.capsule = true;
          EconomyTable tb;
          yard = beacon && cityTable(C, C.city, tb);
          ShipYard y(gd->vfs(), *cat, yp, gd->classes(), gd->ranks());
          y.setPlace(false);
          yard = yard && priced(C, [&] { return y.buyClass(C.cls); });
          const int pu0 = srv->purchases();
          if (yard) sendMe(C, encode(Purchase{4, uint8_t(C.city), -1, C.cls, 0, 0}));
          yard = yard && pump([&] { return srv->purchases() == pu0 + 1; }, 8000);
          C.book = yp.credits;
          C.cls = yp.shipClass;
          C.items = inv::itemsOf(yp);
          C.ship = inv::shipOf(yp);
          report(C);
          yard = yard && synced(C) && sess(C)->ship == C.ship;
          C.st.flags = SubState::Engine;
          push(C);
          idle(20);
          yard = note("yard", yard);
        }
        // ---------- restart C ----------
        restartC = note("restartC", restart(diffC));
        books = booksMatch(&bookWhy);
        honest = honest && refusedSum(&refusals) == 0;
        for (const Agent& a : ag) honest = honest && a.corrections == 0;
        // the cheat client among the honest agents (they stay without correction)
        {
          const Agent* near = nullptr;
          for (const Agent& a : ag)
            if (!near && a.c && a.station && a.c->state() == Client::State::Online) near = &a;
          int c0 = 0;
          for (const Agent& a : ag) c0 += a.corrections;
          cheat = near && soakCheater(*srv, cfg.port, uint8_t(cfg.gameMode), now, [&] { pump([] { return false; }, 1); },
                                      near->station, near->st.pos, &cheatWhy, &sync);
          // the godmode cheater
          godmode = soakGodmode(*vfs, *srv, cfg.port, uint8_t(cfg.gameMode), now, [&] { pump([] { return false; }, 1); },
                                &godWhy, &sync);
          int c1 = 0;
          for (const Agent& a : ag) c1 += a.corrections;
          cheat = CK(cheat) && CK(c1 == c0);
        }
        for (Agent& a : ag)
          if (a.c) a.c->leave();
        pump([&] { return srv->onlineCount() == 0; }, 8000);
        srv->stop(wall);
      }
      if (sync.lost()) steps += " lost=" + std::to_string(sync.lost());  // messages that never arrived (SyncNet)
      disconnectAll();
      srv.reset();
      stp.reset();
      db.reset();
      std::filesystem::remove(dbPath);
      std::filesystem::remove_all(cfg.reportDir);
    }
    soak2Ok = CK(up) && CK(joined) && CK(salary) && CK(refinery) && CK(refPoints) && CK(transport) && CK(restartA) &&
              CK(outpost) && CK(mission) && CK(fish) && CK(hunt) && CK(restartB) && CK(dock) && CK(yard) && CK(beacon) &&
              CK(restartC) && CK(books) && CK(honest) && CK(cheat) && CK(godmode);
    std::printf("soak2: steps {%s }, refused/corrected {%s }, restarts {%s |%s |%s }, books {%s }, cheater {%s }, "
                "godmode {%s } %s\n", steps.c_str(), refusals.c_str(), diffA.c_str(), diffB.c_str(), diffC.c_str(),
                bookWhy.c_str(), cheatWhy.c_str(), godWhy.c_str(), soak2Ok ? "ok" : "FAIL");
  }
}
