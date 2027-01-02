// Self test: catching and launching online
#include "selftest/common.h"

void runNetLaunch() {
  // A268: schools in the net (FUN_00405180 / FUN_00405990) - the net radius over its phases; a net fired
  // at a school catches it (state 7, FishInNet points, members at the net), reeled in the fish go into the cargo with
  // text 399/400; online 0x2C and 0x13 are reported
  if (section({"netCatch"})) {
    const bool radius = CK(World::netRadius(0, 400) == 0) && CK(World::netRadius(1, 500) == 75) &&
                        CK(World::netRadius(1, 1200) == 180) && CK(World::netRadius(1, 4000) == 600) &&
                        CK(World::netRadius(2, 0) == 600) && CK(World::netRadius(3, 0) == 600) &&
                        CK(World::netRadius(3, 3200) == 90) && CK(World::netRadius(4, 0) == 0);
    const Catalog cat = loadCatalog(*vfs);
    const CatalogItem* launch = nullptr;
    for (const auto& it : cat.items) if (it.keyword == "NET_ARRAY_LAUNCHER") launch = &it;
    auto run = [&](bool online, int& school, int& points, int& fish, bool& netted, bool& drawn, std::string& msg,
                   std::vector<AnimalNetKind>& kinds) {
      TestWorld world(*vfs);
      Player pl;
      pl.ship.load(*vfs);
      if (launch) cargo::place(pl, *launch);
      weapons::select(pl, cat, 1);
      world.setCargo(&pl.cargo);
      world.setPlayer(&pl);
      world.setShip(&pl.ship);
      if (online) world.setNetRefineries(true);
      const auto& d = world.animalData();
      school = -1;
      for (int i = 0; i < int(d.animals().size()) && school < 0; ++i) {
        const AnimalType& ty = d.types()[size_t(d.animals()[size_t(i)].type)];
        if (ty.group && ty.trupIndex > 0 && cat.find(ty.trupIndex)) school = i;
      }
      if (school < 0 || !launch) return;
      auto follow = [&]() {  // the net (5 m + 50 m ahead, north) stays on the school's centre
        Vec3 a;
        world.animalPos(school, a);
        world.setPose(world.worldToCellX(a.x), world.worldToCellZ(a.z - 5500),
                      a.y - world.groundHeight(a.x, a.z - 5500), 0, 0);
      };
      for (int k = 0; k < 10; ++k) {
        follow();
        world.update(0.02f);
      }
      const long p0 = pl.points;
      world.fireKey();
      netted = false;
      drawn = false;
      for (int k = 0; k < 2000 && (world.netOut() || world.nettedSchools() > 0 || k < 10); ++k) {
        if (!netted) follow();
        world.update(0.02f);
        if (!netted && world.nettedSchools() == 1) {
          netted = true;
          std::vector<uint16_t> fb(640 * 480, 0);
          world.setView(World::View::Forward);
          world.draw(fb.data());
          for (uint16_t c : fb) drawn = drawn || c != 0;
        }
        for (const auto& a : world.takeAnimalNet())
          if (a.kind == AnimalNetKind::Net || a.kind == AnimalNetKind::Killed) kinds.push_back(a.kind);
        const std::string m = world.popMessage();
        if (!m.empty()) msg = m;
      }
      points = int(pl.points - p0);
      fish = 0;
      const int item = d.types()[size_t(d.animals()[size_t(school)].type)].trupIndex;
      for (size_t b = 0; b < pl.cargo.size(); ++b)
        fish += pl.cargo[b] == item;
    };
    int school = -1, points = 0, fish = 0;
    bool netted = false, drawn = false;
    std::string msg;
    std::vector<AnimalNetKind> kinds;
    run(false, school, points, fish, netted, drawn, msg, kinds);
    TestWorld probe(*vfs);
    const int count = school >= 0 ? probe.animalData().animals()[size_t(school)].count : 0;
    const bool single = CK(school >= 0) && CK(netted) && CK(drawn) && CK(count > 0) && CK(points == 20 * count) &&
                        CK(fish >= 1) && CK(msg.find(cat.text(399)) != std::string::npos) && CK(kinds.empty()) &&
                        CK(probe.animalState(school) == 0);
    int school2 = -1, points2 = 0, fish2 = 0;
    bool netted2 = false, drawn2 = false;
    std::string msg2;
    std::vector<AnimalNetKind> kinds2;
    run(true, school2, points2, fish2, netted2, drawn2, msg2, kinds2);
    const bool online = CK(netted2) && CK(points2 == 0) && CK(kinds2.size() == 2) &&
                        CK(!kinds2.empty() && kinds2[0] == AnimalNetKind::Net) &&
                        CK(kinds2.size() == 2 && kinds2[1] == AnimalNetKind::Killed);
    std::printf("netCatch: school %d count %d points %d fish %d\n", school, count, points, fish);
    netCatchOk = radius && single && online;
    std::printf("netCatch: %s\n", netCatchOk ? "ok" : "FAIL");
  }
  // A267: guided torpedo at a foreign SARAC (0xAE) and shared deposits (0x18 +1) - codecs; the client
  // locks a foreign SARAC and reports the shot; copies marked by 0xAE raise the warnings 1 / 2; deposit copies; the
  // server passes a shot on only with a guided launcher of the type in its inventory, at its reload, from the shooter's
  // place at another SARAC in reach; deposits survive a restart
  if (section({"netLauncher"})) {
    using namespace sarac::net;
    using namespace sarac::server;
    LauncherShot ls{3, 7, WeaponType::HeavyTorpedo, 9, true, {1, -2, 3}, {0, -5, 1024}};
    auto lsBad = encode(ls);
    lsBad[8] = 2;  // stealth byte
    Deposit dp{1, 77, 60, {-4, 5, 6}};
    auto dpBad = encode(dp);
    dpBad[2] = 2;  // kind
    // A279: a beacon's points and home | expulsion bits go along; negative points are malformed
    Deposit db{0, 78, 61, {1, 2, 3}, 62500, 0x0203};
    Deposit dbNeg = db;
    dbNeg.points = -1;
    const bool codec = CK(decodeLauncherShot(encode(ls)).value_or(LauncherShot{}) == ls) && CK(!decodeLauncherShot(lsBad)) &&
                       CK(decodeDeposit(encode(dp)).value_or(Deposit{}) == dp) && CK(!decodeDeposit(dpBad)) &&
                       CK(decodeDeposit(encode(db)).value_or(Deposit{}) == db) && CK(!decodeDeposit(encode(dbNeg)));
    const Catalog cat = loadCatalog(*vfs);
    const CatalogItem* launch = nullptr;
    for (const auto& it : cat.items) if (it.keyword == "LIGHT_TORPEDO_LAUNCHER") launch = &it;
    bool client = false;
    if (launch) {
      TestWorld world(*vfs);
      Player pl;
      pl.ship.load(*vfs);
      cargo::place(pl, *launch);
      weapons::applyUpgrade(pl, cat, 0, 4);
      weapons::select(pl, cat, 1);
      world.setCargo(&pl.cargo);
      world.setPlayer(&pl);
      world.setShip(&pl.ship);
      world.setPose(300.5f, 300.5f, 1500, 0, 0);
      world.update(0.02f);
      RemoteSubs::View v;
      v.station = 5;
      v.fresh = true;
      v.city = 5;  // a pirate: red bracket (bracket = sonar colour FUN_00526c50)
      for (int k = 0; k < 60; ++k) {  // 100 m ahead (north, yaw 0)
        v.pos = world.subPos() + Vec3{0, 0, 10000};
        world.setRemoteSubs({v});
        world.update(0.02f);
      }
      const bool locked = world.lockedTarget() == World::kSaracTarget + 5;
      std::vector<uint16_t> fb(640 * 480, 0);
      world.setView(World::View::Forward);
      world.draw(fb.data());
      int bracket = 0;
      for (uint16_t c : fb) bracket += c == 0xF800;
      world.fireKey();
      const auto shots = world.takeLauncherShots();
      const bool reported =
          shots.size() == 1 && shots[0].target == 5 && shots[0].type == WeaponType::LightTorpedo && shots[0].id >= 1;
      // warnings: a copy of station 8 marked before it exists (bit 1 only), station 7 aimed at us (bit 2), a stealthed
      // copy of station 9 (none)
      TestWorld w2(*vfs);
      w2.setPose(300.5f, 300.5f, 1500, 0, 0);
      w2.update(0.02f);
      const Vec3 me = w2.subPos();
      const int quiet = w2.warningBits() & 3;
      w2.launcherShotFrom(8, WeaponType::LightTorpedo, 3, false, false);
      w2.syncRemoteWeapons(
          {World::RemoteWeapons{8, 1000, 0, {{WeaponType::LightTorpedo, 3, me + Vec3{3000, 0, 0}, {0, 0, 1}, 0, 0}}}});
      const int b1 = w2.warningBits() & 3;
      w2.syncRemoteWeapons(
          {World::RemoteWeapons{8, 2000, 0, {{WeaponType::LightTorpedo, 3, me + Vec3{3000, 0, 0}, {0, 0, 1}, 0, 0}}},
           World::RemoteWeapons{7, 1000, 0, {{WeaponType::LightTorpedo, 4, me + Vec3{-3000, 0, 0}, {0, 0, 1}, 0, 0}}},
           World::RemoteWeapons{9, 1000, 0, {{WeaponType::LightTorpedo, 5, me + Vec3{0, 0, 3000}, {0, 0, 1}, 0, 0}}}});
      w2.launcherShotFrom(7, WeaponType::LightTorpedo, 4, true, false);
      w2.launcherShotFrom(9, WeaponType::LightTorpedo, 5, true, true);
      const int b2 = w2.warningBits() & 3;
      // deposits: a copy falls at the place, a repeat is ignored, "gone" removes it
      w2.applyDeposit(0, 11, 60, me + Vec3{2000, 0, 0});
      w2.applyDeposit(0, 11, 60, me + Vec3{2000, 0, 0});
      const int copies = w2.depositCopies();
      w2.applyDeposit(1, 11, 60, me);
      client = CK(locked) && CK(bracket >= 20) && CK(reported) && CK(quiet == 0) && CK(b1 == 1) && CK(b2 == 3) &&
               CK(copies == 1) && CK(w2.depositCopies() == 0);
    }
    bool net = false;
    std::string err;
    if (launch && initNetworking(&err)) {
      Config cfg;
      cfg.checkJumps = cfg.checkStartPlace = false;
      cfg.checkMoves = false;  // and place them freely (the movement check has its own tests)
      NetRig rig(2);
      auto& db = rig.db;
      auto& stp = rig.stp;
      auto& srv = rig.srv;
      bool up = rig.start(cfg, 35100, "opensarac_launchreports_");
      if (up) {
        PlayerStore pst(*db);
        for (const char* n : {"Ada", "Bob"}) {
          PlayerRecord r = pst.create(n, n, cfg.gameMode, 1);
          r.city = n[0] == 'A' ? 1 : 2;
          r.inGame = false;
          pst.update(r);
        }
        auto& ts = rig.ts;
        auto& cl = rig.cl;
        auto& inbox = rig.inbox;
        auto& now = rig.now;
        auto pump = [&](auto done, int limit) { return rig.pump(done, limit); };
        auto shotsAt = [&](size_t k) {
          std::vector<LauncherShot> v;
          for (const auto& m : inbox[k])
            if (peekType(m) == MsgType::LauncherShot)
              if (auto x = decodeLauncherShot(m)) v.push_back(*x);
          return v;
        };
        for (const char* n : {"Ada", "Bob"}) {
          ts.push_back(createTransport());
          cl.push_back(std::make_unique<Client>(*ts.back()));
          cl.back()->start("127.0.0.1:" + std::to_string(cfg.port), n, uint8_t(cfg.gameMode));
        }
        Client &A = *cl[0], &B = *cl[1];
        const bool online = pump([&] { return A.startInfoDone() && B.startInfoDone(); }, 3000);
        const uint16_t sa = A.welcome().station, sb = B.welcome().station;
        auto sess = [&](uint16_t st) -> Server::Session& {
          static Server::Session none;
          const Server::Session* x = srv->station(st);
          return x ? *const_cast<Server::Session*>(x) : none;
        };
        SubState st;
        st.pos[0] = 100000;
        st.pos[1] = 50000;
        st.pos[2] = 100000;
        A.setOwnState(st);
        SubState bs = st;
        bs.pos[2] += 12000;
        B.setOwnState(bs);
        pump([&] { return sess(sa).hasState && sess(sb).hasState; }, 3000);
        inv::Item gl{0, launch->id, 2, 12, -1, 0, 1 << 4, 0};
        sess(sa).items = {gl};
        const std::array<int32_t, 3> ahead{st.pos[0], st.pos[1], st.pos[2] + 500};
        LauncherShot shot{0, sb, WeaponType::LightTorpedo, 4, false, ahead, {0, 0, 1024}};
        const int r0 = srv->refusedLauncherShots();
        A.send(encode(shot), Delivery::Reliable);
        pump([&] { return !shotsAt(1).empty(); }, 2000);
        const auto got = shotsAt(1);
        const bool passed = got.size() == 1 && got[0].station == sa && got[0].target == sb && got[0].id == 4 &&
                            srv->refusedLauncherShots() == r0;
        // forged: again at once (one guided launcher: reload), a heavy torpedo without a heavy launcher, from far away,
        // at himself, at an unknown station, without the upgrade
        A.send(encode(shot), Delivery::Reliable);
        pump([&] { return srv->refusedLauncherShots() == r0 + 1; }, 2000);
        now += 2500;
        LauncherShot heavy = shot;
        heavy.type = WeaponType::HeavyTorpedo;
        LauncherShot far = shot;
        far.pos[0] += 100000;
        LauncherShot self = shot;
        self.target = sa;
        LauncherShot nobody = shot;
        nobody.target = 999;
        for (const auto& f : {heavy, far, self, nobody}) A.send(encode(f), Delivery::Reliable);
        pump([&] { return srv->refusedLauncherShots() == r0 + 5; }, 2000);
        sess(sa).items[0].upgrades = 0;
        A.send(encode(shot), Delivery::Reliable);
        const bool forged = pump([&] { return srv->refusedLauncherShots() == r0 + 6; }, 2000) && shotsAt(1).size() == 1;
        // deposits: stored at the stop, loaded by the next server
        A.leave();
        B.leave();
        pump([] { return false; }, 50);
        {
          Deposits d;
          d.add("Ada", {0, 60, 0, -1, -1, 0, 0, 0}, {1, 2, 3}, 999000, 32);
          d.add("Bob", {0, 61, 0, 300, -1, 0, 0, 0}, {4, 5, 6}, 999500, 32);
          d.addPool({1, 62, 4, {7, 8, 9}, 999700});  // pools (meat, containers) survive a restart
          d.addPool({0, 152, 2, {10, 11, 12}, 999800});
          saveDeposits(*db, d);
        }
        srv->stop(1000000);
        srv.reset();
        stp = createTransport();
        Config cfg2 = cfg;
        auto srv2 = std::make_unique<Server>(cfg2, *db, *stp);
        bool restarted = false;
        for (int k = 0; k < 32 && !restarted; ++k) {
          cfg2.port = static_cast<uint16_t>(cfg.port + 1 + k);
          stp = createTransport();
          srv2 = std::make_unique<Server>(cfg2, *db, *stp);
          restarted = srv2->start(1000000, nullptr);
        }
        const auto& all = restarted ? srv2->deposits().all() : std::vector<Deposits::Entry>{};
        const bool kept = all.size() == 2 && all[0].owner == "Ada" && all[0].item.id == 60 && all[0].pos[2] == 3 &&
                          all[1].item.fill == 300 && all[1].atS == 999500 && restarted &&
                          srv2->deposits().pools().size() == 2 && srv2->deposits().pools()[0].count == 4 &&
                          srv2->deposits().pools()[1].item == 152 && srv2->deposits().pools()[1].pos[2] == 12;
        // per owner at most LostKept (the oldest go first), older than LostSeconds expire
        Deposits lim;
        std::vector<uint32_t> dropped;
        for (int k = 0; k < 4; ++k) lim.add("Ada", {0, 60 + k, 0, -1, -1, 0, 0, 0}, {0, 0, 0}, 100 + k, 3, &dropped);
        const bool limit = lim.all().size() == 3 && dropped.size() == 1 && lim.all()[0].item.id == 61 &&
                           lim.expire(2000, 1897).size() == 2 && lim.all().size() == 1;
        if (restarted) srv2->stop(1000000);
        net = CK(online) && CK(passed) && CK(forged) && CK(restarted) && CK(kept) && CK(limit);
      }
    }
    netLauncherOk = codec && CK(launch) && client && net;
    std::printf("netLauncher: %s\n", netLauncherOk ? "ok" : "FAIL");
  }
}
