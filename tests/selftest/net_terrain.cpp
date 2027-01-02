// Self test: terrain cells and city gates online
#include "selftest/common.h"

void runNetTerrain() {
  // A265: seabed objects taken for every player (0x18 / 0x19 / 0x1A / 0x36), weapon effects (0x81 /
  // 0x8A / 0xB0) and docking flights (0x21) - codecs, the server's store with the restore time, the client's filter
  // and receivers, then two clients: a pickup to the other, area answers, forged requests / effects / gates refused,
  // the anti-artefact weapon in the server's inventories, the restart
  if (section({"netTerrain"})) {
    using namespace sarac::net;
    using namespace sarac::server;
    TerrainCells tc;
    tc.area = true; tc.cx = 512; tc.cz = -3; tc.radius = 5; tc.keys = {1, 99999999999LL};
    TerrainCells neg;
    neg.keys = {-4};
    auto badKind = encode(WeaponEffect{1, 2, 3});
    badKind[2] = 3;
    TerrainCellsRequest rq;
    rq.pos[0] = 7; rq.pos[1] = -8; rq.pos[2] = 9;
    const bool codec = CK(decodeTerrainCells(encode(tc)).value_or(TerrainCells{}) == tc) && CK(!decodeTerrainCells(encode(neg))) &&
                       CK(decodeTerrainCellsRequest(encode(rq)).value_or(TerrainCellsRequest{}).pos[1] == -8) &&
                       CK(decodeWeaponEffect(encode(WeaponEffect{2, 5, 150})).value_or(WeaponEffect{}) == WeaponEffect{2, 5, 150}) &&
                       CK(!decodeWeaponEffect(badKind)) &&
                       CK(decodeDockFlight(encode(DockFlight{3, 400, 2})).value_or(DockFlight{}) == DockFlight{3, 400, 2});
    // the store: taken until the restore time, never back with 0
    TakenObjects to;
    to.take(5, 100);
    to.take(6, 100);
    const bool store = CK(to.taken(5, 150, 100)) && CK(!to.taken(5, 201, 100)) && CK(to.size() == 1) && CK(to.taken(6, 999999, 0)) &&
                       CK(!to.taken(7, 100, 100));
    TerrainRules tr;
    const bool rules = CK(tr.load(Config{}.economyDir)) &&
                       CK(tr.cellRadius == 5) && CK(tr.requestMinMs == 2500) && CK(tr.restoreUnitSeconds == 1024);
    // the client: the others' objects are hidden, an area answer brings back what it does not list; gates; effects
    bool client = false;
    long long key0 = -1;
    int id0 = -1;
    Vec3 p0;
    {
      TestWorld world(*vfs);
      for (int t = 0; t < 40 && !world.debugSpawn(3, 0, key0, id0, p0); ++t) {
        Vec3 q = world.sub().pos;
        q.x += 60000.0f * float(1 + t % 5);
        q.z += 60000.0f * float(1 + t / 5);
        world.teleportSub(q);
      }
      auto listed = [&](long long k) {
        long long kk;
        int ii;
        Vec3 pp;
        for (int i = 0; world.debugSpawn(3, i, kk, ii, pp); ++i)
          if (kk == k) return true;
        return false;
      };
      const bool before = key0 >= 0 && listed(key0);
      world.applyTerrainCells(false, 0, 0, 0, {key0});
      const bool hidden = world.netTaken(key0) && !listed(key0);
      const long long cell = key0 / (256 * 64);
      const int kx = int(cell % world.terrainWidth()), kz = int(cell / world.terrainWidth());
      world.applyTerrainCells(true, kx + 9, kz, 5, {});  // another area: kept
      const bool kept = world.netTaken(key0);
      world.applyTerrainCells(true, kx + 2, kz - 1, 5, {});
      const bool back = !world.netTaken(key0) && listed(key0);
      // asked once per cell (online), not again in the same cell
      world.setNetRefineries(true);
      Vec3 at;
      const bool ask = world.takeTerrainAsk(at) && !world.takeTerrainAsk(at);
      // a docking gate of the others opens
      int gi = -1;
      for (int i = 0; i < 5000 && gi < 0; ++i)
        if (world.gateMode(i, 0) == 0) gi = i;
      if (gi >= 0) world.applyDockFlight(gi, 0);
      const bool gate = gi >= 0 && world.gateMode(gi, 0) == 1;
      world.applyDockFlight(gi, 99);  // no such gate: nothing
      // effects of an unknown station / the own one change nothing
      const size_t fx0 = world.debugEffectCount();
      world.applyWeaponEffect(0, 77, 80);
      const bool unknown = world.debugEffectCount() == fx0;
      client = CK(before) && CK(hidden) && CK(kept) && CK(back) && CK(ask) && CK(gate) && CK(unknown);
    }
    // the network
    bool net = false;
    std::string err;
    GameData gd;
    std::string gerr;
    const bool loaded = gd.load(vfs->gameDir().string(), false, &gerr);
    if (loaded && key0 >= 0 && initNetworking(&err)) {
      Config cfg;
      cfg.checkJumps = cfg.checkStartPlace = false;
      cfg.checkMoves = false;  // and place them freely (the movement check has its own tests)
      NetRig rig(2);
      auto& db = rig.db;
      auto& srv = rig.srv;
      bool up = rig.start(cfg, 34000, "opensarac_terrainreports_");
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
        auto cells = [&](size_t k, size_t from) {
          std::vector<TerrainCells> v;
          for (size_t i = from; i < inbox[k].size(); ++i)
            if (peekType(inbox[k][i]) == MsgType::TerrainCells)
              if (auto m = decodeTerrainCells(inbox[k][i])) v.push_back(*m);
          return v;
        };
        auto count = [&](size_t k, size_t from, MsgType t) {
          size_t n = 0;
          for (size_t i = from; i < inbox[k].size(); ++i) n += peekType(inbox[k][i]) == t;
          return n;
        };
        for (const char* n : {"Ada", "Bob"}) {
          ts.push_back(createTransport());
          cl.push_back(std::make_unique<Client>(*ts.back()));
          cl.back()->start("127.0.0.1:" + std::to_string(cfg.port), n, uint8_t(cfg.gameMode));
        }
        Client &A = *cl[0], &B = *cl[1];
        const bool online = pump([&] { return A.state() == Client::State::Online && B.state() == Client::State::Online; }, 3000);
        const uint16_t sa = A.welcome().station, sb = B.welcome().station;
        auto sess = [&](uint16_t st) -> Server::Session& {
          static Server::Session none;
          const Server::Session* x = srv->station(st);
          return x ? *const_cast<Server::Session*>(x) : none;
        };
        Server::Session &ada = sess(sa), &bob = sess(sb);
        SubState st;
        st.flags = SubState::Teleported;
        st.pos[0] = wrapWorld(p0.x);
        st.pos[1] = int32_t(p0.y);
        st.pos[2] = wrapWorld(p0.z);
        A.setOwnState(st);
        B.setOwnState(st);
        pump([&] { return ada.hasState && bob.hasState && ada.state.pos[0] == st.pos[0] && bob.state.pos[0] == st.pos[0]; }, 3000);
        // Ada takes the object: Bob gets it (0x1A); Bob cannot take it any more
        size_t mb = inbox[1].size();
        const int rp0 = srv->refusedPickups();
        A.send(encode(Pickup{key0}), Delivery::Reliable);
        pump([&] { return !cells(1, mb).empty(); }, 2000);
        const auto one = cells(1, mb);
        const bool shared = one.size() == 1 && !one[0].area && one[0].keys == std::vector<int64_t>{key0} &&
                            srv->takenObjects().size() == 1;
        B.send(encode(Pickup{key0}), Delivery::Reliable);
        const bool gone = pump([&] { return srv->refusedPickups() == rp0 + 1; }, 2000);
        // the area around Bob: the key; again at once -> refused; far from his report -> refused
        const int r0 = srv->refusedTerrain();
        mb = inbox[1].size();
        TerrainCellsRequest ask;
        ask.pos[0] = st.pos[0]; ask.pos[1] = st.pos[1]; ask.pos[2] = st.pos[2];
        B.send(encode(ask), Delivery::Reliable);
        B.send(encode(ask), Delivery::Reliable);
        pump([&] { return !cells(1, mb).empty() && srv->refusedTerrain() == r0 + 1; }, 2000);
        const auto ar = cells(1, mb);
        const bool area = ar.size() == 1 && ar[0].area && ar[0].radius == 5 &&
                          std::find(ar[0].keys.begin(), ar[0].keys.end(), key0) != ar[0].keys.end();
        now += 3000;
        TerrainCellsRequest farAsk = ask;
        farAsk.pos[0] = wrapWorld(p0.x + 200000.0f);
        B.send(encode(farAsk), Delivery::Reliable);
        const bool farRefused = pump([&] { return srv->refusedTerrain() == r0 + 2; }, 2000) && cells(1, mb).size() == 1;
        // weapon effects: without the device refused; forged station refused; with an installed resonator to Bob with
        // the server's value; again at once refused
        const Catalog& cat = gd.catalog();
        int sonic = -1, anti = -1, sonar = -1;
        for (const auto& it : cat.items) {
          if (it.keyword == "SONIC_RESONATOR") sonic = it.id;
          if (it.keyword == "ANTI_ARTIFACT_WEAPON") anti = it.id;
          if (it.artifact == CatalogItem::Artifact::Sonar && sonar < 0) sonar = it.id;
        }
        const int r1 = srv->refusedTerrain();
        size_t ma0 = inbox[1].size();
        A.send(encode(WeaponEffect{1, sa, 0}), Delivery::Reliable);
        pump([&] { return srv->refusedTerrain() == r1 + 1; }, 2000);
        ada.items.push_back({0, sonic, 2, -1, -1, 0, 0, 0});
        A.send(encode(WeaponEffect{1, sb, 0}), Delivery::Reliable);  // in Bob's name
        A.send(encode(WeaponEffect{1, sa, 0}), Delivery::Reliable);
        A.send(encode(WeaponEffect{1, sa, 0}), Delivery::Reliable);  // too soon
        pump([&] { return count(1, ma0, MsgType::WeaponEffect) == 1 && srv->refusedTerrain() == r1 + 3; }, 2000);
        std::optional<WeaponEffect> we;
        for (size_t i = ma0; i < inbox[1].size(); ++i)
          if (peekType(inbox[1][i]) == MsgType::WeaponEffect) we = decodeWeaponEffect(inbox[1][i]);
        const bool effect = we && we->kind == 1 && we->station == sa && we->value == 7500 && srv->refusedTerrain() == r1 + 3;
        // the anti-artefact weapon: Bob's installed artefact (within the range) is gone in the server's inventory
        ada.items.push_back({1, anti, 2, -1, -1, 0, 0, 0});
        bob.items.push_back({2, sonar, 2, 1000, -1, 0, 0, 0});
        ma0 = inbox[1].size();
        A.send(encode(WeaponEffect{2, sa, 0}), Delivery::Reliable);
        pump([&] { return count(1, ma0, MsgType::WeaponEffect) == 1; }, 2000);
        const bool thump = count(1, ma0, MsgType::WeaponEffect) == 1 && bob.items.empty() && ada.items.size() == 2;
        // docking flights: a gate near Bob to Ada; a gate that does not exist / far away refused
        int gi = -1;
        float g[3];
        for (int i = 0; i < 5000 && gi < 0; ++i)
          if (gd.gateCentre(i, 0, g)) gi = i;
        const int r2 = srv->refusedTerrain();
        size_t ma = inbox[0].size();
        B.send(encode(DockFlight{sb, uint16_t(std::max(gi, 0)), 0}), Delivery::Reliable);  // far from Bob
        B.send(encode(DockFlight{sb, 65535, 0}), Delivery::Reliable);
        pump([&] { return srv->refusedTerrain() == r2 + 2; }, 2000);
        SubState gs;
        gs.flags = SubState::Teleported;
        gs.pos[0] = wrapWorld(g[0]);
        gs.pos[1] = int32_t(g[1]);
        gs.pos[2] = wrapWorld(g[2]);
        B.setOwnState(gs);
        pump([&] { return bob.state.pos[0] == gs.pos[0]; }, 3000);
        now += 2000;
        B.send(encode(DockFlight{sb, uint16_t(gi), 0}), Delivery::Reliable);
        B.send(encode(DockFlight{sa, uint16_t(gi), 0}), Delivery::Reliable);  // in Ada's name
        pump([&] { return count(0, ma, MsgType::DockFlight) == 1 && srv->refusedTerrain() == r2 + 3; }, 2000);
        const bool dock = gi >= 0 && count(0, ma, MsgType::DockFlight) == 1 && srv->refusedTerrain() == r2 + 3;
        // the restart: the taken object is stored
        srv->saveTakenObjects();
        TakenObjects back;
        const bool restart = loadTaken(*db, back) && back.taken(key0, 1000000, 0);
        net = CK(online) && CK(shared) && CK(gone) && CK(area) && CK(farRefused) && CK(sonic >= 0) && CK(effect) &&
              CK(anti >= 0) && CK(sonar >= 0) && CK(thump) && CK(dock) && CK(restart);
        A.leave();
        B.leave();
        pump([] { return false; }, 50);
      }
    }
    netTerrainOk = codec && store && rules && client && CK(loaded) && net;
    std::printf("netTerrain: %s\n", netTerrainOk ? "ok" : "FAIL");
  }
  // A266: leaving a city online (0x3D / 0x3E / 0x3F) - codecs, the gate choice FUN_004c0ca0 /
  // FUN_004c0e10, then two clients: the start information ends with 0x8C, the SARACs at the city to the asker only
  // when he is there, once per CitySaracsMinMs
  if (section({"netCityGates"})) {
    using namespace sarac::net;
    using namespace sarac::server;
    CitySaracs cs;
    cs.city = 2; cs.last = true; cs.total = 2; cs.pos = {{1, -2, 3}, {4, 5, -6}};
    auto badLast = encode(cs);
    badLast[3] = 2;
    const bool codec = CK(decodeCitySaracs(encode(cs)).value_or(CitySaracs{}) == cs) && CK(!decodeCitySaracs(badLast)) &&
                       CK(decodeCitySaracsRequest(encode(CitySaracsRequest{4})).value_or(CitySaracsRequest{}).city == 4) &&
                       CK(peekType(encodeStartInfoDone()) == MsgType::StartInfoDone);
    // the gate choice: a SARAC in front of a gate makes it busy; all busy -> any gate
    bool choice = false;
    {
      TestWorld world(*vfs);
      int city = -1;
      for (int c = 0; c < 4 && city < 0; ++c)
        if (world.cityGates(c).size() >= 2) city = c;
      bool avoided = city >= 0, any = city >= 0, exitDist = false, randomAll = false;
      if (city >= 0) {
        const auto gates = world.cityGates(city);
        // the busy test measures from the place after undocking (FUN_00420b60: centre + normal *
        // (+0xC8 + 1300)), not from the gate centre
        const Vec3 g0 = world.gateExitPoint(gates[0].first, gates[0].second);
        Vec3 c0;
        world.gateCentre(gates[0].first, gates[0].second, c0);
        const Vec3 off = g0 - c0;
        exitDist = std::fabs(std::sqrt(off.x * off.x + off.y * off.y + off.z * off.z) -
                             (world.sub().shipClass().dockingReach - 800.0f + 1300.0f)) < 1.0f;
        for (int k = 0; k < 40; ++k) {
          avoided = avoided && world.chooseExitGate(city, {g0}) && world.exitGate() != gates[0];
        }
        std::vector<Vec3> all;
        for (const auto& [i, g] : gates) all.push_back(world.gateExitPoint(i, g));
        any = world.chooseExitGate(city, all) && std::find(gates.begin(), gates.end(), world.exitGate()) != gates.end();
        // offline / no answer (asm 0x53228c): a random gate of all - more than one gate over 60 picks
        std::set<std::pair<int, int>> seen;
        for (int k = 0; k < 60; ++k)
          if (world.chooseExitGate(city, {})) seen.insert(world.exitGate());
        randomAll = seen.size() >= 2;
      }
      choice =
          CK(city >= 0) && CK(avoided) && CK(any) && CK(exitDist) && CK(randomAll) && CK(!world.chooseExitGate(99, {}));
    }
    // the network
    bool net = false;
    std::string err;
    GameData gd;
    std::string gerr;
    const bool loaded = gd.load(vfs->gameDir().string(), false, &gerr);
    int sel = -1, ax = 0, az = 0, aw = 0, ad = 0;
    for (int c = 1; c <= 6 && sel < 0; ++c)
      if (gd.cityArea(c, ax, az, aw, ad)) sel = c;
    if (loaded && sel > 0 && initNetworking(&err)) {
      Config cfg;
      cfg.checkJumps = cfg.checkStartPlace = false;
      cfg.checkMoves = false;  // and place them freely (the movement check has its own tests)
      NetRig rig(2);
      auto& db = rig.db;
      auto& srv = rig.srv;
      bool up = rig.start(cfg, 34500, "opensarac_cityreports_");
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
        auto answers = [&](size_t k, size_t from) {
          std::vector<CitySaracs> v;
          for (size_t i = from; i < inbox[k].size(); ++i)
            if (peekType(inbox[k][i]) == MsgType::CitySaracs)
              if (auto m = decodeCitySaracs(inbox[k][i])) v.push_back(*m);
          return v;
        };
        for (const char* n : {"Ada", "Bob"}) {
          ts.push_back(createTransport());
          cl.push_back(std::make_unique<Client>(*ts.back()));
          cl.back()->start("127.0.0.1:" + std::to_string(cfg.port), n, uint8_t(cfg.gameMode));
        }
        Client &A = *cl[0], &B = *cl[1];
        const bool online = pump([&] { return A.startInfoDone() && B.startInfoDone(); }, 3000) &&
                            A.state() == Client::State::Online;
        const uint16_t sa = A.welcome().station, sb = B.welcome().station;
        auto sess = [&](uint16_t st) -> Server::Session& {
          static Server::Session none;
          const Server::Session* x = srv->station(st);
          return x ? *const_cast<Server::Session*>(x) : none;
        };
        Server::Session &ada = sess(sa), &bob = sess(sb);
        SubState st;
        st.flags = SubState::Teleported;
        st.pos[0] = wrapWorld(float(ax + aw / 2));
        st.pos[2] = wrapWorld(float(az + ad / 2));
        A.setOwnState(st);
        SubState far = st;
        far.pos[0] = wrapWorld(float(ax + aw / 2) + 400000.0f);
        B.setOwnState(far);
        pump([&] { return ada.hasState && bob.hasState && ada.state.pos[0] == st.pos[0] && bob.state.pos[0] == far.pos[0]; }, 3000);
        // Bob is far: none; then Bob at the city: his position
        size_t ma = inbox[0].size();
        A.send(encode(CitySaracsRequest{uint8_t(sel)}), Delivery::Reliable);
        pump([&] { return !answers(0, ma).empty(); }, 2000);
        const auto a0 = answers(0, ma);
        const bool none = a0.size() == 1 && a0[0].last && a0[0].total == 0 && a0[0].pos.empty();
        // A307: the first report after the login must be the exit of the gate the server chose in the own city: the
        // world's start place beside Gabriel is refused (corrected to a gate of the home city), so is another gate
        bool startPlace = false;
        {
          TestWorld world(*vfs);
          const int home = World::cityIndexOfSel(1);  // Janus (SEL_CITY 1) in the world's order
          auto at = [&](const Vec3& p) {
            SubState s;
            s.flags = SubState::Teleported;
            s.pos[0] = wrapWorld(p.x); s.pos[1] = int32_t(p.y); s.pos[2] = wrapWorld(p.z);
            return s;
          };
          const SubState start = at(world.subPos());
          auto is = [&](const SubState& s) { return ada.hasState && ada.state.pos[0] == s.pos[0] && ada.state.pos[2] == s.pos[2]; };
          srv->setCheckJumps(true);
          srv->setCheckStartPlace(true);
          ada.hasState = false;
          const int s0 = srv->refusedStarts();
          (void)A.takeCorrection();
          A.setOwnState(start);
          const bool refused = pump([&] { return srv->refusedStarts() > s0; }, 4000) && !ada.hasState;
          std::optional<SubState> corr;  // back to a gate of Janus (Ada's home city 1)
          pump([&] { if (!corr) corr = A.takeCorrection(); return corr.has_value(); }, 2000);
          int32_t gateAt[3];
          const bool corrected = CK(corr && corr->pos[0] != start.pos[0]) && CK(corr && srv->atCityExit(ada, 1, corr->pos, gateAt));
          // A305: before the first report the server answers for the home city (Ada: 1), not for another one
          A.clearOwnState();
          pump([] { return false; }, 20);
          const int q0 = srv->refusedTerrain();
          const size_t mq = inbox[0].size();
          now += 2000;
          A.send(encode(CitySaracsRequest{3}), Delivery::Reliable);
          const bool otherCity = pump([&] { return srv->refusedTerrain() == q0 + 1; }, 2000) && answers(0, mq).empty();
          A.send(encode(CitySaracsRequest{1}), Delivery::Reliable);
          const bool homeCity = pump([&] { return !answers(0, mq).empty(); }, 2000) && answers(0, mq)[0].city == 1;
          const CitySaracs chosen = homeCity ? answers(0, mq).back() : CitySaracs{};
          const bool gateKnown =
              chosen.last && chosen.inst != CitySaracs::kNoGate && world.setExitGate(home, chosen.inst, chosen.gate);
          if (gateKnown) world.setExitGate(home, chosen.inst, chosen.gate);
          world.undock(home);
          const SubState janus = at(world.subPos());
          now += 2000;
          const bool direct = pump([&] { A.setOwnState(janus); return is(janus); }, 10000) && ada.exitSel == 0;
          // a jump near the city that is no gate's exit is not a city exit (A307): the jump is refused (the speed check
          // then decides about the way); first the answer to the last jump report clears the client's jump bit
          pump([] { return false; }, 300);
          SubState inside = janus;
          inside.pos[0] = wrapWorld(float(janus.pos[0]) + 20000.0f);
          const int jr0 = srv->refusedJumps();
          now += 2000;
          A.setOwnState(inside);
          const bool notGate = pump([&] { return srv->refusedJumps() > jr0; }, 4000);
          srv->setCheckJumps(false);
          srv->setCheckStartPlace(false);
          const bool back = pump([&] { A.setOwnState(st); return is(st); }, 10000);
          startPlace = CK(refused) && CK(corrected) && CK(otherCity) && CK(homeCity) && CK(gateKnown) &&
                       CK(direct) && CK(notGate) && CK(back);
        }
        SubState bs = st;
        bs.pos[0] = st.pos[0] + 500;
        B.setOwnState(bs);
        pump([&] { return bob.state.pos[0] == bs.pos[0]; }, 3000);
        const int r0 = srv->refusedTerrain();
        now += 2000;
        ma = inbox[0].size();
        A.send(encode(CitySaracsRequest{uint8_t(sel)}), Delivery::Reliable);
        A.send(encode(CitySaracsRequest{uint8_t(sel)}), Delivery::Reliable);  // too soon
        pump([&] { return !answers(0, ma).empty() && srv->refusedTerrain() == r0 + 1; }, 2000);
        const auto a1 = answers(0, ma);
        const bool one = a1.size() == 1 && a1[0].total == 1 && a1[0].pos.size() == 1 && a1[0].pos[0][0] == bs.pos[0] &&
                         srv->refusedTerrain() == r0 + 1;
        // A276: the original server skips stations in a city (+0x1F8 != 0): Bob docked (his client
        // stops reporting - a report would take him out of the city again)
        B.clearOwnState();
        pump([] { return false; }, 20);
        bob.inCity = sel;
        now += 2000;
        ma = inbox[0].size();
        A.send(encode(CitySaracsRequest{uint8_t(sel)}), Delivery::Reliable);
        pump([&] { return !answers(0, ma).empty(); }, 2000);
        const auto a2 = answers(0, ma);
        const bool docked = CK(a2.size() == 1) && CK(a2[0].total == 0) && CK(a2[0].pos.empty());
        bob.inCity = 0;
        // forged: an unknown city, a city the asker is not at (Bob asks from far away after moving off)
        now += 2000;
        B.setOwnState(far);
        pump([&] { return bob.state.pos[0] == far.pos[0]; }, 3000);
        B.send(encode(CitySaracsRequest{uint8_t(sel)}), Delivery::Reliable);
        now += 2000;
        A.send(encode(CitySaracsRequest{200}), Delivery::Reliable);
        const bool forged = pump([&] { return srv->refusedTerrain() == r0 + 3; }, 2000) && answers(1, 0).empty();
        net = CK(online) && CK(none) && CK(one) && CK(forged) && docked && startPlace;
        A.leave();
        B.leave();
        pump([] { return false; }, 50);
      }
    }
    netCityGatesOk = codec && choice && CK(loaded) && CK(sel > 0) && net;
    std::printf("netCityGates: %s\n", netCityGatesOk ? "ok" : "FAIL");
  }
}
