// Self test: police online
#include "selftest/common.h"

void runNetPolice() {
  // A263: police boats online - shared points rule, the client's online events (ask, attack, end, out of
  // range), codecs (with the stepInfo 0x40 escorts), the server's board (immunity, FreeMaats, stored damage), then two
  // clients: requests with the stored states, forged attacks / ends / escorts / hits refused, an attack to the
  // observers, the destruction at MaxMaatDamage with points, immunity, FreeMaats at the attacked player's destruction
  if (section({"netPolice"})) {
    using namespace sarac::net;
    using namespace sarac::server;
    bool ex = false;
    const bool pts = sarac::policeKillPoints(1, 1, false, false, &ex) == 7 && ex &&
                     sarac::policeKillPoints(2, 1, true, false, &ex) == 5 && !ex &&
                     sarac::policeKillPoints(2, 1, false, true, &ex) == 5 && sarac::policeKillPoints(0, 1, false, false, &ex) == 6;
    // codecs
    PoliceBoatState ps0;
    ps0.kind = 1; ps0.city = 3; ps0.boat = 7; ps0.state = 2; ps0.target = 9;
    ps0.pos[0] = 1; ps0.pos[1] = -2; ps0.pos[2] = 3; ps0.dir[2] = 1024; ps0.time = 123456789;
    PoliceBoatState psBad = ps0;
    psBad.city = 5;
    SubState es;
    es.escorts.push_back({2, 5, {10, 20, 30}, {0, 0, 1024}, 77});
    SubState esBad = es;
    esBad.escorts[0].boat = 8;
    const auto esd = decodeSubState(encode(es));
    const bool codec =
        CK(decodePoliceBoatState(encode(ps0)).value_or(PoliceBoatState{}) == ps0) && CK(!decodePoliceBoatState(encode(psBad))) &&
        CK(decodePoliceRequest(encode(PoliceRequest{4, 0x81})).value_or(PoliceRequest{}).mask == 0x81) &&
        CK(!decodePoliceRequest(encode(PoliceRequest{1, 0}))) &&
        CK(decodePoliceLeave(encode(PoliceLeave{2, 3})).value_or(PoliceLeave{}).boat == 3) &&
        CK(!decodePoliceDamage(encode(PoliceDamage{1, 0, 131, false, 0, 0}))) &&
        CK(decodePoliceDamage(encode(PoliceDamage{1, 0, 0, true, 2, 99})).value_or(PoliceDamage{}).mineId == 99) &&
        CK(decodePoliceDestroyed(encode(PoliceDestroyed{2, 1, true, 5, 42})).value_or(PoliceDestroyed{}).shooter == 5) &&
        CK(esd && esd->escorts == es.escorts) && CK(!decodeSubState(encode(esBad))) &&
        CK(decodePoliceFire(encode(PoliceFire{2, 7, 9, {1, -2, 3}, {0, 0, 1024}})).value_or(PoliceFire{}) ==
           (PoliceFire{2, 7, 9, {1, -2, 3}, {0, 0, 1024}})) &&
        CK(!decodePoliceFire(encode(PoliceFire{5, 0, 9, {}, {0, 0, 1024}}))) &&
        CK(!decodePoliceFire(encode(PoliceFire{1, 0, 9, {}, {0, 0, 3000}})));
    // the server's board
    PoliceBoard pb;
    const bool d1 = !pb.addDamage(1, 2, 300, 500, 15000, 1000) && pb.at(1, 2).damage == 300;
    const bool d2 = pb.addDamage(1, 2, 200, 500, 15000, 2000) && pb.at(1, 2).state == 4 && pb.at(1, 2).damage == 0;
    const bool immune = !pb.addDamage(1, 2, 499, 500, 15000, 16999) && pb.at(1, 2).damage == 0 &&
                        !pb.addDamage(1, 2, 100, 500, 15000, 17000) && pb.at(1, 2).damage == 100;
    pb.at(3, 4).target = 7;
    pb.at(3, 4).state = 2;
    const bool freed = pb.freeTarget(7, 5000) == 1 && pb.at(3, 4).state == 3 && pb.at(3, 4).target == 0 &&
                       pb.freeTarget(7, 5000) == 0;
    auto dbp = sarac::db::open("sqlite::memory:");
    sarac::db::migrate(*dbp);
    PoliceBoard pb2;
    savePolice(*dbp, pb);
    const bool stored = loadPolice(*dbp, pb2) && pb2.at(1, 2).damage == 100 && pb2.at(4, 7).damage == 0;
    PoliceRules prl;
    const bool cfgOk = prl.load(Config{}.economyDir) && prl.maxDamage == 500 && prl.maxHitDamage == 130 &&
                       prl.maxMineDamage == 45 && prl.immuneMs == 15000;
    const bool board = CK(d1) && CK(d2) && CK(immune) && CK(freed) && CK(stored) && CK(cfgOk);
    // the client's events (FUN_00491a20 / FUN_0046e320 online)
    bool client = false;
    {
      World w(*vfs);
      sarac::Police& pol = w.policeForTests();
      if (pol.boats().size() == 32) {
        sarac::PoliceBoat& b = pol.boats()[0];
        sarac::PoliceInput in;
        in.online = true;
        in.player = b.toWorld(0, float(b.off));  // on the patrol line: inside the zone
        in.player.y = 0;
        std::vector<sarac::Police::Fire> fires;
        std::vector<sarac::PoliceEvent> ev;
        pol.update(1000, in, fires, &ev);
        const bool asked = std::count(ev.begin(), ev.end(), sarac::PoliceEvent{sarac::PoliceEvent::Request, 0, 0}) == 1 &&
                           !b.active && b.requested;
        ev.clear();
        pol.update(1020, in, fires, &ev);
        const bool once = std::none_of(ev.begin(), ev.end(), [](const sarac::PoliceEvent& e) { return e.city == 0 && e.n == 0; });
        pol.netState(b, 0, 0, b.pos, b.dir, 1020);
        in.enemy[0] = true;
        in.playerGround = in.player.y - 100;
        Vec3 inside = in.player;
        bool attacked = false;
        for (int t = 0; t < 400 && !attacked; ++t) {  // somewhere in the sector
          ev.clear();
          float u = float(t % 20) * 2000.0f - 20000.0f, v = float(b.off) + float(t / 20) * 2000.0f - 20000.0f;
          inside = b.toWorld(u, v);
          inside.y = in.player.y;
          in.player = inside;
          pol.update(1040 + t * 20, in, fires, &ev);
          attacked = std::any_of(ev.begin(), ev.end(), [](const sarac::PoliceEvent& e) {
            return e.kind == sarac::PoliceEvent::Attack && e.city == 0 && e.n == 0;
          });
        }
        const bool attack = attacked && b.state == 2 && b.remote == 0;
        ev.clear();
        in.player.x += 900000;  // far away
        pol.update(20000, in, fires, &ev);
        const bool left = std::count(ev.begin(), ev.end(), sarac::PoliceEvent{sarac::PoliceEvent::Stop, 0, 0}) == 1 &&
                          std::count(ev.begin(), ev.end(), sarac::PoliceEvent{sarac::PoliceEvent::Leave, 0, 0}) == 1 &&
                          !b.active && !b.requested;
        // a boat attacking another player is not steered here; 0x3A: a new boat (state 4)
        sarac::PoliceBoat& c = pol.boats()[1];
        pol.netAttack(c, 5, c.pos, c.dir, 500);
        const Vec3 cp = c.pos;
        pol.netState(c, 2, 5, cp, c.dir, 500);
        in.player = c.pos;
        pol.update(21000, in, fires, nullptr);
        const bool remote = c.state == 2 && c.remote == 5 && c.pos.x == cp.x;
        pol.netDestroyed(c, 21000);
        const bool fresh = c.state == 4 && c.remote == 0 && c.damage == 0;
        client = CK(asked) && CK(once) && CK(attack) && CK(left) && CK(remote) && CK(fresh);
      }
    }
    // the network
    bool net = false;
    std::string err;
    GameData gd;
    std::string gerr;
    const bool loaded = gd.load(vfs->gameDir().string(), false, &gerr);
    if (loaded && initNetworking(&err)) {
      Config cfg;
      cfg.checkJumps = cfg.checkStartPlace = false;
      cfg.checkMoves = false;  // and place them freely (the movement check has its own tests)
      cfg.policeStartGraceMs = 500;  // shorter waits for the test
      cfg.towerHitAckMs = 600;
      cfg.checkLife = false;  // scripted SARACs without the oxygen model
      NetRig rig(2);
      auto& db = rig.db;
      auto& srv = rig.srv;
      bool up = rig.start(cfg, 32000, "opensarac_policereports_");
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
        auto states = [&](size_t k, size_t from) {
          std::vector<PoliceBoatState> v;
          for (size_t i = from; i < inbox[k].size(); ++i)
            if (peekType(inbox[k][i]) == MsgType::PoliceBoatState)
              if (auto m = decodePoliceBoatState(inbox[k][i])) v.push_back(*m);
          return v;
        };
        auto kills = [&](size_t k, size_t from) {
          std::vector<PoliceDestroyed> v;
          for (size_t i = from; i < inbox[k].size(); ++i)
            if (peekType(inbox[k][i]) == MsgType::PoliceDestroyed)
              if (auto m = decodePoliceDestroyed(inbox[k][i])) v.push_back(*m);
          return v;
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
        // both near Passage (SEL_CITY 1): 30000 below its area
        int cx = 0, cz = 0, cw = 0, cd = 0;
        gd.cityArea(1, cx, cz, cw, cd);
        SubState st;
        st.flags = SubState::Teleported;
        st.pos[0] = wrapWorld(float(cx + cw / 2));
        st.pos[2] = wrapWorld(float(cz - 30000));
        A.setOwnState(st);
        B.setOwnState(st);
        pump([&] { return ada.hasState && bob.hasState && ada.state.pos[0] == st.pos[0] && bob.state.pos[0] == st.pos[0]; }, 3000);
        const int rp0 = srv->refusedPolice();
        // Ada observes boats 0..7 of Passage: eight states (0x9B)
        A.send(encode(PoliceRequest{1, 0xFF}), Delivery::Reliable);
        pump([&] { return states(0, 0).size() == 8; }, 2000);
        const bool request = states(0, 0).size() == 8 && ada.policeObserved == 0xFFu;
        // forged: an attack from far away, an attack at another city, an end of a boat that does not attack Bob
        PoliceBoatState at;
        at.kind = 1; at.city = 1; at.boat = 3; at.state = 2; at.target = 0;
        at.pos[0] = st.pos[0]; at.pos[1] = 0; at.pos[2] = st.pos[2]; at.dir[2] = 1024;
        PoliceBoatState far = at;
        far.pos[0] = wrapWorld(float(cx + cw / 2) + 900000.0f);
        PoliceBoatState stop = at;
        stop.kind = 2;
        B.send(encode(far), Delivery::Reliable);
        B.send(encode(stop), Delivery::Reliable);
        pump([&] { return srv->refusedPolice() == rp0 + 2; }, 2000);
        const bool forged = srv->refusedPolice() == rp0 + 2 && srv->police().at(1, 3).state == 0;
        // Bob is attacked by boat 3: Ada (observer) gets 0x29 with Bob as target, Bob his own echo
        const size_t ma = inbox[0].size(), mb = inbox[1].size();
        B.send(encode(at), Delivery::Reliable);
        pump([&] { return !states(0, ma).empty() && !states(1, mb).empty(); }, 2000);
        const auto sa1 = states(0, ma);
        const bool attack = !sa1.empty() && sa1[0].kind == 1 && sa1[0].target == sb && sa1[0].boat == 3 &&
                            srv->police().at(1, 3).target == sb && srv->police().at(1, 3).state == 2;
        // escorts: boat 3 accepted, boat 4 (not attacking Bob) dropped
        SubState es2 = st;
        es2.flags = 0;
        es2.escorts.push_back({1, 3, {st.pos[0] + 200, 0, st.pos[2]}, {0, 0, 1024}, 0});  // within the escort slack
        es2.escorts.push_back({1, 4, {st.pos[0], 0, st.pos[2]}, {0, 0, 1024}, 0});
        const int ce0 = srv->correctedEscorts();
        B.setOwnState(es2);
        pump([&] { return srv->correctedEscorts() > ce0 && bob.state.escorts.size() == 1; }, 2000);
        bool escorts = bob.state.escorts.size() == 1 && bob.state.escorts[0].boat == 3 &&
                       srv->police().at(1, 3).pos[0] == st.pos[0] + 200;
        // A289: a forged escort path - boat 3 jumps 20000 cm (and 8000 up): moved back onto the attack
        // movement since its last place (500 cm/s, 1000 cm/s up + tolerances)
        {
          const int cp0 = srv->correctedEscortPaths();
          const int64_t t0 = now;
          SubState es3 = es2;
          es3.escorts.resize(1);
          es3.escorts[0].pos[0] = st.pos[0] + 20200;
          es3.escorts[0].pos[1] = 8000;
          B.setOwnState(es3);
          const bool jumped = pump([&] { return srv->correctedEscortPaths() > cp0; }, 2000);
          const double dt = double(now - t0 + 300) / 1000.0;
          const PoliceRecord& r3 = srv->police().at(1, 3);
          escorts = escorts && CK(jumped) && CK(r3.pos[0] - (st.pos[0] + 200) <= 500 * dt * 1.1 + 300) &&
                    CK(r3.pos[1] <= 1000 * dt * 1.1 + 500) && CK(r3.pos[0] > st.pos[0] + 200);
        }
        B.setOwnState(st);
        // Ada cannot end Bob's attack; hits: no shot -> refused; 4 x 130 >= 500 -> destroyed, 0x3A to all, points
        A.send(encode(stop), Delivery::Reliable);
        bob.lastShotMs = now - 61000;
        B.send(encode(PoliceDamage{1, 3, 100, false, 0, 0}), Delivery::Reliable);
        B.send(encode(PoliceDamage{1, 3, 0, true, 0, 12345}), Delivery::Reliable);  // no such blast
        pump([&] { return srv->refusedPolice() == rp0 + 5; }, 2000);
        const bool hitRefused = srv->refusedPolice() == rp0 + 5 && srv->police().at(1, 3).damage == 0;
        bob.lastShotMs = now;
        const long long score0 = bob.player.score;
        const size_t ka = inbox[0].size();
        for (int h = 0; h < 4; ++h) B.send(encode(PoliceDamage{1, 3, 130, false, 0, 0}), Delivery::Reliable);
        pump([&] { return !kills(0, ka).empty(); }, 2000);
        const auto kv = kills(0, ka);
        const bool destroyed = kv.size() == 1 && kv[0].shooter == sb && kv[0].boat == 3 && !kv[0].mine &&
                               srv->police().at(1, 3).state == 4 && srv->policeKills() == 1 && bob.player.score != score0;
        // immune: further hits count nothing for 15 s
        B.send(encode(PoliceDamage{1, 3, 130, false, 0, 0}), Delivery::Reliable);
        pump([&] { return false; }, 100);
        const bool immuneNet = srv->police().at(1, 3).damage == 0;
        // a mine report (0x98) names a real blast of the server's mines: the damage is the server's, by the band of the
        // blast (0 full, 1 a quarter, 2 an eighth), at most MaxMineDamage; boats 0..2, a mine 10000 cm from Bob
        bool mineBands = false;
        {
          srv->mineField().setFlat(-100000, {500, -500, 300, -300, 1000, -1000}, 1000);
          MineSim pm;
          pm.fixed = pm.settled = true;
          const Vec3 at{float(st.pos[0] + 10000), 0, float(st.pos[2])};
          pm.pos = at;
          pm.damage = 40;
          const uint32_t id = srv->mineField().lay(sb, 1, pm);
          pm.pos.x += 3000;
          pm.damage = 100;
          const uint32_t big = srv->mineField().lay(sb, 1, pm);
          srv->mineField().triggerNear(at, 500);
          srv->mineField().triggerNear(at + Vec3{3000, 0, 0}, 500);
          const auto gone = [&](uint32_t m) {
            const auto& v = srv->mineField().mines();
            return std::none_of(v.begin(), v.end(), [&](const auto& e) { return e.id == m; });
          };
          const bool blasted = pump([&] { return gone(id) && gone(big); }, 2000);
          pump([&] { return false; }, 60);
          for (int band = 0; band < 3; ++band)
            B.send(encode(PoliceDamage{1, uint8_t(band), 0, true, uint8_t(band), id}), Delivery::Reliable);
          B.send(encode(PoliceDamage{1, 4, 0, true, 0, big}), Delivery::Reliable);  // capped
          pump([&] { return srv->police().at(1, 2).damage > 0 && srv->police().at(1, 4).damage > 0; }, 2000);
          mineBands = CK(blasted) && CK(srv->police().at(1, 0).damage == 40) && CK(srv->police().at(1, 1).damage == 10) &&
                      CK(srv->police().at(1, 2).damage == 5) && CK(srv->police().at(1, 4).damage == 45);
        }
        // FreeMaats: boat 5 attacks Bob, Bob is destroyed -> Ada (observer) gets the end (kind 2)
        PoliceBoatState at5 = at;
        at5.boat = 5;
        B.send(encode(at5), Delivery::Reliable);
        pump([&] { return srv->police().at(1, 5).target == sb; }, 2000);
        const size_t mf = inbox[0].size();
        B.send(encode(destroyedReport(0, 0x11)), Delivery::Reliable);
        pump([&] {
          const auto v = states(0, mf);
          return std::any_of(v.begin(), v.end(), [](const PoliceBoatState& x) { return x.boat == 5 && x.kind == 2; });
        }, 2000);
        const bool freedNet = srv->police().at(1, 5).target == 0 && srv->police().at(1, 5).state == 3;
        // the damage is stored (another boat hit once)
        B.setOwnState(st);
        bob.lastShotMs = now;
        B.send(encode(PoliceDamage{2, 0, 77, false, 0, 0}), Delivery::Reliable);  // Gabriel's boat, Bob is at Passage
        A.send(encode(PoliceLeave{1, 2}), Delivery::Reliable);
        ada.lastShotMs = now;
        A.send(encode(PoliceDamage{1, 6, 77, false, 0, 0}), Delivery::Reliable);
        pump([&] { return srv->police().at(1, 6).damage == 77 && !(ada.policeObserved & 4u); }, 2000);
        PoliceBoard back;
        const bool restart = loadPolice(*db, back) && back.at(1, 6).damage == 77 && back.at(2, 0).damage == 0;
        // A293: the server runs the police. Ada hits a boat of Passage (attacker), stays in the sector of
        // another one it observes and keeps quiet about the attack: the server starts it (state 2 at her); her stop is
        // refused; the boat fires (PoliceFire), she keeps the hit to herself -> the server delivers it (Hits from 0,
        // type 2, 100); forged reports refused; the next shot reported honestly -> matched
        bool serverPolice = false;
        {
          // a place deep in the sector of a free boat she observes (not 2 / 3 / 5 / 6 of the steps above)
          int k = -1;
          Vec3 aw;
          for (int n = 0; n < 8 && k < 0; ++n) {
            PoliceBoat g;
            if (!gd.policeBoat(n, g) || n == 2 || n == 3 || n == 5 || n == 6 || !(ada.policeObserved >> n & 1)) continue;
            for (int du = -2; du <= 2 && k < 0; ++du)
              for (int dv = 1; dv <= 12 && k < 0; ++dv) {
                const Vec3 c = g.toWorld(float(du) * 4000.0f, g.offset - float(dv) * 2000.0f);
                if (g.inSector(c) && g.inSector(c + Vec3{3000, 0, 0}) && g.inSector(c - Vec3{3000, 0, 0}) &&
                    g.inSector(c + Vec3{0, 0, 3000}) && g.inSector(c - Vec3{0, 0, 3000})) {
                  k = n;
                  aw = c;
                }
              }
          }
          const int32_t ay = int32_t(gd.groundHeight(aw.x, aw.z)) + 1500;
          SubState sp = st;
          sp.pos[0] = wrapWorld(aw.x);
          sp.pos[1] = ay;
          sp.pos[2] = wrapWorld(aw.z);
          sp.flags = SubState::Teleported;
          A.setOwnState(sp);
          pump([&] { return ada.state.pos[1] == ay; }, 2000);
          sp.flags = 0;
          A.setOwnState(sp);
          ada.lastShotMs = now;
          A.send(encode(PoliceDamage{1, 7, 20, false, 0, 0}), Delivery::Reliable);  // she attacked Passage
          pump([&] { return srv->police().at(1, 7).damage == 20; }, 2000);
          const bool enemy = (ada.policeAttacker & 1) != 0;
          // the forced start
          const int fs0 = srv->policeForcedStarts();
          const size_t m0 = inbox[0].size();
          const bool started = k >= 0 && pump([&] { return srv->policeForcedStarts() == fs0 + 1; }, 3000);
          pump([&] {
            const auto v = states(0, m0);
            return std::any_of(v.begin(), v.end(), [&](const PoliceBoatState& x) { return x.boat == k && x.state == 2; });
          }, 1000);
          const auto sv = states(0, m0);
          const bool told = std::any_of(sv.begin(), sv.end(), [&](const PoliceBoatState& x) {
            return x.kind == 0 && x.boat == k && x.state == 2 && x.target == sa;
          });
          // her stop refused (she is still an enemy in the sector)
          const int sr0 = srv->policeStopsRefused();
          PoliceBoatState stp2;
          stp2.kind = 2; stp2.city = 1; stp2.boat = uint8_t(std::max(k, 0)); stp2.state = 3; stp2.target = sa;
          for (int i = 0; i < 3; ++i) stp2.pos[i] = srv->police().at(1, std::max(k, 0)).pos[i];
          stp2.dir[2] = 1024;
          A.send(encode(stp2), Delivery::Reliable);
          pump([&] { return srv->policeStopsRefused() == sr0 + 1; }, 2000);
          const bool stopRefused = srv->policeStopsRefused() == sr0 + 1 && srv->police().at(1, std::max(k, 0)).state == 2;
          // the shots
          auto fires = [&](size_t from) {
            std::vector<PoliceFire> v;
            for (size_t i = from; i < inbox[0].size(); ++i)
              if (peekType(inbox[0][i]) == MsgType::PoliceFire)
                if (auto m = decodePoliceFire(inbox[0][i])) v.push_back(*m);
            return v;
          };
          auto policeHitIn = [&](size_t from) {
            for (size_t i = from; i < inbox[0].size(); ++i)
              if (peekType(inbox[0][i]) == MsgType::HitsTaken)
                if (auto h = decodeHits(inbox[0][i], true); h && h->station == 0 && h->entries.size() == 1 &&
                                                            h->entries[0].kind == 2 && h->entries[0].amount == 100)
                  return true;
            return false;
          };
          const int forced0 = srv->policeHitsForced(), conf0 = srv->policeHitsConfirmed(), rh0 = srv->refusedEnvHits();
          const size_t f0 = inbox[0].size();
          const bool shot1 = pump([&] { return !fires(f0).empty(); }, 6000);
          const auto fv = fires(f0);
          const bool fireOk = shot1 && fv[0].city == 1 && fv[0].boat == k && fv[0].target == sa;
          pump([&] { return srv->policeHitsForced() == forced0 + 1 && policeHitIn(f0); }, 6000);
          const bool delivered = policeHitIn(f0);
          // forged: a boat that did not shoot, the wrong damage, the wrong type
          A.send(encode(EnvHit{5, uint8_t(k + 1), 2, 1, 100}), Delivery::Reliable);
          A.send(encode(EnvHit{5, uint8_t(k), 2, 1, 99}), Delivery::Reliable);
          A.send(encode(EnvHit{5, uint8_t(k), 0x11, 1, 100}), Delivery::Reliable);
          pump([&] { return srv->refusedEnvHits() == rh0 + 3; }, 2000);
          // shot 2: reported at once
          const size_t f1 = inbox[0].size();
          const bool shot2 = pump([&] { return !fires(f1).empty(); }, 8000);
          A.send(encode(EnvHit{5, uint8_t(k), 2, 1, 100}), Delivery::Reliable);
          pump([&] { return srv->policeHitsConfirmed() == conf0 + 1; }, 6000);
          pump([&] { return false; }, 800);
          std::printf("  police at the server: boat %d, enemy %d, start %d/%d, stop refused %d, shot %d/%d, "
                      "delivered %d, refused %d, confirmed %d, forced %d\n", k, int(enemy), int(started),
                      int(told), int(stopRefused), int(shot1), int(shot2), int(delivered),
                      srv->refusedEnvHits() - rh0, srv->policeHitsConfirmed() - conf0, srv->policeHitsForced() - forced0);
          serverPolice = CK(k >= 0) && CK(enemy) && CK(started) && CK(told) && CK(stopRefused) && CK(fireOk) &&
                         CK(delivered) && CK(srv->refusedEnvHits() == rh0 + 3) && CK(shot2) &&
                         CK(srv->policeHitsConfirmed() == conf0 + 1) && CK(srv->policeHitsForced() == forced0 + 1);
        }
        net = CK(online) && CK(request) && CK(forged) && CK(attack) && CK(escorts) && CK(hitRefused) && CK(destroyed) &&
              CK(immuneNet) && CK(mineBands) && CK(freedNet) && CK(restart) && CK(srv->refusedPolice() == rp0 + 7) && CK(serverPolice);
        A.leave();
        B.leave();
        pump([] { return false; }, 50);
      }
    }
    netPoliceOk = CK(pts) && codec && board && client && CK(loaded) && net;
    std::printf("netPolice: %s\n", netPoliceOk ? "ok" : "FAIL");
  }
}
