// Self test: online outposts, animals, terrain, city gates, police, towing, weapons, session, menu
#include "selftest/common.h"

void runNetWorld() {
  // A262: outposts on the server - shared rules, codecs, the board (start state, AddRSBox owner rule,
  // damage, income, stations, restart), then two clients: forged launches / sets / hits refused, a box destroyed with
  // points and the recapture mission, a captured outpost (war) and its loss (cease-fire), the alarm pacing, a server
  // mine, a trade at a foreign outpost refused, the login information; the client applies the server's messages
  if (section({"netOutposts"})) {
    using namespace sarac::net;
    using namespace sarac::server;
    namespace inv = sarac::inv;
    // shared rules: the original server, FUN_004a5ea0 / FUN_004c3e40 points, FUN_0051bd60 blast
    int rec = 0, con = 0;
    const std::vector<int> all1(8, 1);
    std::vector<int> one0 = all1;
    one0[0] = 0;
    std::vector<int> five2 = {2, 2, 2, 2, 2, 1, 1, 1};
    const bool m0 = sarac::checkOutpostMissions(all1, 1, rec, con).empty() && rec == 0 && con == 0;
    const auto e1 = sarac::checkOutpostMissions(one0, 1, rec, con);
    const bool m1 = e1.size() == 1 && e1[0] == sarac::OutpostMissionEvent{1, true} && rec == 1;
    const auto e2 = sarac::checkOutpostMissions(five2, 1, rec, con);
    const bool m2 = e2.size() == 1 && e2[0] == sarac::OutpostMissionEvent{2, true} && con == 2 && rec == 1;
    const auto e3 = sarac::checkOutpostMissions(all1, 1, rec, con);
    const bool m3 = e3.size() == 2 && rec == 0 && con == 0;
    bool ex = false;
    const bool pts = sarac::outpostPlacePoints(1, 1, 1, false, false) == 0x12 &&
                     sarac::outpostPlacePoints(1, 1, 1, true, false) == 0x19 &&
                     sarac::outpostPlacePoints(2, 2, 1, false, true) == 0x18 &&
                     sarac::outpostPlacePoints(2, 2, 1, false, false) == 0x10 &&
                     sarac::outpostPlacePoints(2, 1, 1, false, false) == -1 &&
                     sarac::outpostDestroyPoints(1, 1, 1, &ex) == 0x14 && ex &&
                     sarac::outpostDestroyPoints(2, 2, 1, &ex) == 0x13 && ex &&
                     sarac::outpostDestroyPoints(2, 1, 1, &ex) == 0x0F && !ex &&
                     sarac::outpostDestroyPoints(1, 2, 1, &ex) == 0x11 && !ex &&
                     sarac::outpostBoxBlast(90, 1000) == 90 && sarac::outpostBoxBlast(90, 2000) == 30 &&
                     sarac::outpostBoxBlast(90, 3000) == 0;
    const bool rules = CK(m0) && CK(m1) && CK(m2) && CK(m3) && CK(pts);
    // codecs
    OutpostInfo oi0{3, false, 2, 3, {{2, 40, 2, 5, "Bob"}, {0, 0, 0, 0, ""}}};
    const auto oi = decodeOutpostInfo(encode(oi0));
    OutpostInfo oiBad = oi0;
    oiBad.platforms.resize(9);
    OutpostBox ob0{4, 7, 2, 1, false, 33, 9, {1, -2, 3}, {100, -200, 300}, 2, 6, "Bob"};
    const auto ob = decodeOutpostBox(encode(ob0));
    OutpostBox obBad = ob0;
    obBad.outpost = 12;
    OutpostBox obCity = ob0;
    obCity.city = 7;
    const auto od = decodeOutpostDamage(encode(OutpostDamage{11, 7, 130, true, 5}));
    const auto om = decodeOutpostMission(encode(OutpostMission{2, 4, true}));
    const auto op = decodeOutpostPlayer(encode(OutpostPlayer{1, 2, 3, 4}));
    CityTrade ct0;
    ct0.city = 2;
    ct0.outpost = 12;
    CityTrade ctBad = ct0;
    ctBad.outpost = 13;
    const bool codec =
        CK(oi && oi->outpost == 3 && oi->owner == 2 && oi->home == 3 && oi->platforms.size() == 2 &&
           oi->platforms[0].name == "Bob" && oi->platforms[0].damage == 40 && oi->platforms[0].rank == 5) &&
        CK(!decodeOutpostInfo(encode(oiBad))) &&
        CK(ob && ob->outpost == 4 && ob->platform == 7 && ob->stage == 1 && ob->damage == 33 && ob->station == 9 &&
           ob->pos[1] == -2 && ob->dir[2] == 300 && ob->name == "Bob" && ob->rank == 6) &&
        CK(!decodeOutpostBox(encode(obBad))) && CK(!decodeOutpostBox(encode(obCity))) &&
        CK(od && od->outpost == 11 && od->destroyed && od->shooter == 5) && CK(om && om->city == 4 && om->start) &&
        CK(op && op->rank == 4 && op->city == 3) && CK(decodeCityTrade(encode(ct0)).value_or(CityTrade{}).outpost == 12) &&
        CK(!decodeCityTrade(encode(ctBad))) &&
        CK(decodeOutpostAlarm(encode(OutpostAlarm{5})).value_or(OutpostAlarm{}).outpost == 5);
    // the board
    GameData gd;
    std::string gerr;
    const bool loaded = gd.load(vfs->gameDir().string(), false, &gerr);
    OutpostRules orl;
    const bool cfgOk = orl.load(Config{}.economyDir) && orl.maxBoxDamage == 250 && orl.maxHitDamage == 130 &&
                       orl.alarmSeconds == 110;
    OutpostBoard bd;
    bd.init(gd.outposts(), orl);
    bool start = bd.count() == 12;
    for (int i = 0; start && i < bd.count(); ++i)
      start = bd.state(i).home == i % 4 + 1 && bd.state(i).owner == bd.state(i).home &&
              bd.state(i).slots.size() == 8 && bd.boxes(i) == std::vector<int>(8, i % 4 + 1);
    bool board = false;
    if (start) {
      const bool hit = !bd.addDamage(1, 0, 130, 250) && bd.state(1).slots[0].damage == 130 && bd.state(1).owner == 2;
      OutpostSlot lost;
      const bool gone = bd.addDamage(1, 0, 120, 250, &lost) && lost.box == 2 && bd.state(1).slots[0].box == 0 &&
                        bd.state(1).owner == 0;
      bd.addBox(1, 0, 3, 10, 77, 4, 3, 2, "Cid");
      const bool notAll = bd.state(1).owner == 0 && bd.state(1).slots[0].player == 77;
      for (int k = 1; k < 8; ++k) bd.state(1).slots[size_t(k)].box = 3;
      bd.addBox(1, 0, 3, 10, 77, 4, 3, 2, "Cid");
      const bool allOwn = bd.state(1).owner == 3;
      bd.state(1).slots[0].income = 500;
      bd.playerExit(4);
      const bool exited = bd.state(1).slots[0].station == 0;
      bd.playerEnter(77, 6);
      const bool entered = bd.state(1).slots[0].station == 6;
      const bool income = bd.takeIncome(77) == 500 && bd.takeIncome(77) == 0;
      bd.state(1).slots[0].income = 250;
      bd.state(1).recapture = 2;
      auto db0 = sarac::db::open("sqlite::memory:");
      sarac::db::migrate(*db0);
      OutpostBoard fresh;
      fresh.init(gd.outposts(), orl);
      const bool none = !loadOutposts(*db0, fresh);
      saveOutposts(*db0, bd);
      OutpostState want = bd.state(1);
      for (OutpostSlot& k : want.slots) k.station = 0;  // not stored: nobody is online after a restart
      const bool restart = loadOutposts(*db0, fresh) && fresh.state(1) == want &&
                           fresh.state(1).slots[0].station == 0 && fresh.state(1).slots[0].name == "Cid" &&
                           fresh.state(1).slots[0].income == 250 && fresh.state(5) == bd.state(5);
      board = CK(hit) && CK(gone) && CK(notAll) && CK(allOwn) && CK(exited) && CK(entered) && CK(income) && CK(none) &&
              CK(restart);
    }
    // client: the server's messages (FUN_004a5b70 / FUN_004a5ea0 / FUN_004a7a20 / FUN_004a7b10 / FUN_004a89f0)
    bool client = false;
    {
      World w(*vfs);
      w.setNetRefineries(true);
      if (!w.outposts().empty()) {
        std::vector<std::array<int, 4>> bx(8, {1, 0, 0, 0});
        bx[2] = {2, 40, 2, 5};
        std::vector<std::string> nm(8);
        nm[2] = "Bob";
        w.applyOutpostInfo(0, 1, bx, nm);
        const auto& p = w.outposts()[0].platforms;
        const bool info = p.size() >= 3 && p[2].box == 2 && p[2].boxDamage == 40 && p[2].ownerName == "Bob" &&
                          w.outposts()[0].home == 1 && w.outpostOwner(0) == 0;
        const bool dmg = !w.applyOutpostDamage(0, 2, 90, false) && w.outposts()[0].platforms[2].boxDamage == 90;
        const bool gone = w.applyOutpostDamage(0, 2, 0, true) && w.outposts()[0].platforms[2].box == 0 &&
                          w.outposts()[0].platforms[2].ownerName.empty();
        w.applyOutpostBox(0, 2, 1, 12, 1, 3, "Ada");
        const bool set = w.outposts()[0].platforms[2].box == 1 && w.outpostOwner(0) == 1 &&
                         w.outposts()[0].platforms[2].ownerRank == 3;
        w.outpostMission(0, 1, true);
        w.outpostMission(0, 3, true);
        const bool mis = w.outposts()[0].recapture == 1 && w.outposts()[0].conquest == 3;
        w.outpostMission(0, 3, false);
        w.outpostAlarm(0);
        w.outpostPlayer(0, 2, 4, 9);
        const bool rest = w.outposts()[0].conquest == 0 && w.outposts()[0].recapture == 1 &&
                          w.outposts()[0].platforms[2].ownerCity == 4 && w.outposts()[0].platforms[2].ownerRank == 9;
        w.outpostLaunch(0, 2, 1, true, false, {}, {});  // an echo without an own request: nothing
        const bool noLaunch = !w.outpostLaunchPending() && w.takeOutpostNet().empty();
        client = CK(info) && CK(dmg) && CK(gone) && CK(set) && CK(mis) && CK(rest) && CK(noLaunch);
      }
    }
    // the network
    bool net = false;
    std::string err;
    if (loaded && start && initNetworking(&err)) {
      Config cfg;
      cfg.checkJumps = cfg.checkStartPlace = false;
      cfg.checkMoves = false;  // and place them freely (the movement check has its own tests)
      auto db = sarac::db::open("sqlite::memory:");
      std::unique_ptr<Transport> stp;
      std::unique_ptr<Server> srv;
      bool up = false;
      for (int k = 0; k < 32 && !up; ++k) {
        cfg.port = static_cast<uint16_t>(31000 + (sysPid() % 600) * 16 + k);
        cfg.gameDir = vfs->gameDir().string();
        cfg.reportDir = (tmpDir() / ("opensarac_outpostreports_" + std::to_string(sysPid()))).string();
        stp = createTransport();
        srv = std::make_unique<Server>(cfg, *db, *stp);
        up = srv->start(1000000, nullptr);
      }
      if (up) {
        PlayerStore ps(*db);
        for (const char* n : {"Ada", "Bob"}) {
          PlayerRecord r = ps.create(n, n, cfg.gameMode, 1);
          r.city = n[0] == 'A' ? 1 : 2;
          r.inGame = false;
          ps.update(r);
          ps.updateCargo(r.index, 5000, {" ", " ", " ", " "});
        }
        std::vector<std::unique_ptr<Transport>> ts;
        std::vector<std::unique_ptr<Client>> cl;
        std::vector<std::vector<std::vector<uint8_t>>> inbox(2);
        int64_t now = 0;
        auto pump = [&](auto done, int limit) {
          for (int i = 0; i < limit && !done(); ++i) {
            now += 1;
            srv->tick(now, 1000000);
            for (size_t k = 0; k < cl.size(); ++k) {
              cl[k]->tick(now);
              for (auto& m : cl[k]->takeInbox()) inbox[k].push_back(std::move(m));
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
          }
          return done();
        };
        auto typed = [&](size_t k, size_t from, MsgType t) {
          std::vector<std::vector<uint8_t>> v;
          for (size_t i = from; i < inbox[k].size(); ++i)
            if (peekType(inbox[k][i]) == t) v.push_back(inbox[k][i]);
          return v;
        };
        for (const char* n : {"Ada", "Bob"}) {
          ts.push_back(createTransport());
          cl.push_back(std::make_unique<Client>(*ts.back()));
          cl.back()->start("127.0.0.1:" + std::to_string(cfg.port), n, uint8_t(cfg.gameMode));
        }
        Client &A = *cl[0], &B = *cl[1];
        const bool online = pump([&] {
          return A.state() == Client::State::Online && B.state() == Client::State::Online &&
                 typed(0, 0, MsgType::OutpostInfo).size() >= 12 && typed(1, 0, MsgType::OutpostInfo).size() >= 12;
        }, 3000);
        const uint16_t sa = A.welcome().station, sb = B.welcome().station;
        auto sess = [&](uint16_t st) -> Server::Session& {
          static Server::Session none;
          const Server::Session* x = srv->station(st);
          return x ? *const_cast<Server::Session*>(x) : none;
        };
        Server::Session &ada = sess(sa), &bob = sess(sb);
        // login: 0x41 for every outpost with the home, and the stored start state (the original server)
        const auto infos = typed(1, 0, MsgType::OutpostInfo);
        const auto li = infos.size() > 1 ? decodeOutpostInfo(infos[1]) : std::nullopt;
        const bool login = online && li && li->outpost == 1 && li->home == 2 && li->owner == 2 &&
                           li->platforms.size() == 8 && li->platforms[3].box == 2;
        const int ro0 = srv->refusedOutposts();
        // Bob (Gabriel, city 2) at platform 0 of outpost 0 (home Passage)
        const OutpostPart& p0 = srv->outposts().layout(0).platforms[0];
        SubState bs;
        bs.flags = SubState::Teleported;
        bs.pos[0] = wrapWorld(float(p0.x));
        bs.pos[2] = wrapWorld(float(p0.z));
        B.setOwnState(bs);
        SubState as = bs;
        A.setOwnState(as);
        pump([&] { return bob.hasState && bob.state.pos[0] == bs.pos[0] && ada.hasState && bob.started; }, 2000);
        bob.started = ada.started = true;
        bob.player.city = 2;
        ada.player.city = 1;
        // forged: a launch to an occupied platform, an arrival without launch, a hit without a shot, a hit > 130
        B.send(encode(OutpostBox{0, 0, 2, 0}), Delivery::Reliable);
        B.send(encode(OutpostBox{0, 0, 2, 1}), Delivery::Reliable);
        bob.lastShotMs = now - 61000;
        B.send(encode(OutpostDamage{0, 0, 100}), Delivery::Reliable);
        pump([&] { return srv->refusedOutposts() == ro0 + 3; }, 2000);
        bob.lastShotMs = now;
        B.send(encode(OutpostDamage{0, 0, 131}), Delivery::Reliable);
        pump([&] { return srv->refusedOutposts() == ro0 + 4; }, 2000);
        const bool forged = srv->refusedOutposts() == ro0 + 4 && srv->outposts().state(0).slots[0].damage == 0 &&
                            typed(1, 0, MsgType::OutpostBox).size() == 2;  // the two refusals back to Bob
        // two hits of 130: damage, alarm (owner Passage), then destroyed: 0x70 0xFF, owner 0, recapture for Passage,
        // points for Bob (FUN_004c3e40 0x0F)
        const size_t ma = inbox[0].size();
        const long long bobScore0 = bob.player.score;
        B.send(encode(OutpostDamage{0, 0, 130}), Delivery::Reliable);
        B.send(encode(OutpostDamage{0, 0, 130}), Delivery::Reliable);
        pump([&] { return typed(0, ma, MsgType::OutpostMission).size() == 1; }, 2000);
        std::vector<OutpostDamage> dv;
        for (const auto& m : typed(0, ma, MsgType::OutpostDamage))
          if (auto d = decodeOutpostDamage(m)) dv.push_back(*d);
        const auto mv = typed(0, ma, MsgType::OutpostMission);
        const auto mi = mv.empty() ? std::nullopt : decodeOutpostMission(mv[0]);
        const bool destroyed = dv.size() == 2 && dv[0].damage == 130 && !dv[0].destroyed && dv[1].destroyed &&
                               dv[1].shooter == sb && typed(0, ma, MsgType::OutpostAlarm).size() == 1 && mi &&
                               mi->outpost == 0 && mi->city == 1 && mi->start && srv->outposts().state(0).owner == 0 &&
                               srv->outposts().state(0).slots[0].box == 0 && srv->outposts().state(0).recapture == 1 &&
                               bob.player.score != bobScore0;
        // a third hit on the empty platform: refused; a launch without the device: refused; too far: refused
        B.send(encode(OutpostDamage{0, 0, 50}), Delivery::Reliable);
        B.send(encode(OutpostBox{0, 0, 2, 0}), Delivery::Reliable);
        pump([&] { return srv->refusedOutposts() == ro0 + 6; }, 2000);
        int cbox = -1;
        for (const CatalogItem& ci : gd.catalog().items)
          if (ci.keyword == "CITY_2_CONTROL_BOX") cbox = ci.id;
        inv::Item unit;
        unit.id = cbox;
        unit.damage = 30000;
        bob.items.push_back(unit);
        SubState farS = bs;
        farS.pos[0] = wrapWorld(float(p0.x) + 50000.0f);
        B.setOwnState(farS);
        pump([&] { return bob.state.pos[0] == farS.pos[0]; }, 2000);
        B.send(encode(OutpostBox{0, 0, 2, 0}), Delivery::Reliable);
        pump([&] { return srv->refusedOutposts() == ro0 + 7; }, 2000);
        const bool refused = srv->refusedOutposts() == ro0 + 7 && bob.items.size() == 1;
        // the other platforms Gabriel's: Bob's launch (0x42 to both, the device taken) and arrival -> owner Gabriel,
        // war Passage / Gabriel, points 0x10
        for (int k = 1; k < 8; ++k) srv->outpostsMutable().state(0).slots[size_t(k)].box = 2;
        B.setOwnState(bs);
        pump([&] { return bob.state.pos[0] == bs.pos[0]; }, 2000);
        const size_t ma2 = inbox[0].size(), mb2 = inbox[1].size();
        B.send(encode(OutpostBox{0, 0, 2, 0}), Delivery::Reliable);
        pump([&] { return typed(0, ma2, MsgType::OutpostBox).size() == 1 && typed(1, mb2, MsgType::OutpostBox).size() == 1; },
             2000);
        const auto lav = typed(0, ma2, MsgType::OutpostBox);
        const auto la = lav.empty() ? std::nullopt : decodeOutpostBox(lav[0]);
        const bool launch = la && la->stage == 0 && !la->refused && la->station == sb && la->damage == 3 &&
                            bob.items.empty() && bob.outpostFlights.size() == 1;
        const long long bobScore1 = bob.player.score;
        const size_t ma3 = inbox[0].size();
        B.send(encode(OutpostBox{0, 0, 2, 1, false, 200}), Delivery::Reliable);  // a forged damage: the server's 3
        pump([&] { return typed(0, ma3, MsgType::OutpostBox).size() == 1 && !typed(0, ma3, MsgType::WarFlags).empty(); },
             2000);
        const auto sbv = typed(0, ma3, MsgType::OutpostBox), wfv = typed(0, ma3, MsgType::WarFlags);
        const auto sbx = sbv.empty() ? std::nullopt : decodeOutpostBox(sbv[0]);
        const auto wf = wfv.empty() ? std::nullopt : decodeWarFlags(wfv.back());
        const bool captured = sbx && sbx->stage == 1 && sbx->damage == 3 && sbx->name == "Bob" && sbx->playerCity == 2 &&
                              srv->outposts().state(0).owner == 2 && srv->outposts().state(0).slots[0].player ==
                              bob.player.index && wf && wf->war[0][1] && wf->war[1][0] && bob.player.score != bobScore1;
        // the same arrival again: no flight -> 0x45
        B.send(encode(OutpostBox{0, 0, 2, 1}), Delivery::Reliable);
        pump([&] { return srv->refusedOutposts() == ro0 + 8; }, 2000);
        // the alarm comes at most every AlarmSeconds: Ada (Passage, home) hits, 2 x 130 -> lost by Gabriel: cease-fire
        ada.lastShotMs = now;
        const size_t ma4 = inbox[0].size();
        A.send(encode(OutpostDamage{0, 0, 130}), Delivery::Reliable);
        A.send(encode(OutpostDamage{0, 0, 130}), Delivery::Reliable);
        pump([&] {
          return typed(0, ma4, MsgType::OutpostDamage).size() == 2 && !typed(0, ma4, MsgType::WarFlags).empty();
        }, 2000);
        const auto wfv2 = typed(0, ma4, MsgType::WarFlags);
        const auto wf2 = wfv2.empty() ? std::nullopt : decodeWarFlags(wfv2.back());
        const bool lost = wf2 && !wf2->war[0][1] && !wf2->war[1][0] && srv->outposts().state(0).owner == 0 &&
                          typed(0, ma4, MsgType::OutpostAlarm).empty();  // the last alarm was < 110 s ago
        // 0xA2 by the server: a manual mine of Ada goes off 500 cm above platform 0 of outpost 1 (full 30 points)
        const OutpostPart& p1 = srv->outposts().layout(1).platforms[0];
        const int mh0 = srv->outpostMineHits();
        SubState ms = as;
        ms.flags = SubState::Teleported;
        ms.pos[0] = wrapWorld(float(p1.x));
        ms.pos[1] = int32_t(gd.groundHeight(float(p1.x), float(p1.z))) + 500;
        ms.pos[2] = wrapWorld(float(p1.z));
        pump([&] {
          A.setOwnState(ms);
          return ada.state.pos[0] == ms.pos[0] && ada.state.pos[1] == ms.pos[1];
        }, 3000);
        now += 3000;
        A.send(encode(MineLay{0, {ms.pos[0], ms.pos[1], ms.pos[2]}, 0, 0, 30, MineManual}), Delivery::Reliable);
        pump([&] { return !srv->mines().mines().empty(); }, 2000);
        A.send(encodeMineIgnite(), Delivery::Reliable);
        pump([&] { return srv->outpostMineHits() > mh0; }, 3000);
        const bool mine = srv->outpostMineHits() > mh0 && srv->outposts().state(1).slots[0].damage == 30;
        // a trade at outpost 1 whose owner is not the trade's city -> refused
        const int rct = srv->refusedCityTrades();
        CityTrade ct;
        ct.kind = 1;
        ct.city = 3;
        ct.outpost = 2;
        ct.item = 1;
        ct.amount = 1;
        B.send(encode(ct), Delivery::Reliable);
        pump([&] { return srv->refusedCityTrades() == rct + 1; }, 2000);
        const bool tradeRefused = srv->refusedCityTrades() == rct + 1;
        // A272: the gun bits of Bob's state come from the server's own state (FUN_004c39f0): forged ones
        // removed, a missing war bit added, an accepted hit (0x46) flags the box's city, nothing outside every zone
        bool guns = false;
        {
          CityEconomy& eco = srv->cityEconomy();
          const bool ecoLoaded = eco.loaded();
          const int gun = 16;  // SubState::Gun1 = bit 16 (city 1)
          auto gunsOf = [&] { return int((bob.state.flags & SubState::kGunFlags) >> gun); };
          bob.outpostAttacked = 0;
          SubState gs = bs;
          gs.flags = SubState::Gun3 | SubState::Gun4;  // no war, no ban, no attack: forged
          const int cs0 = srv->correctedStates();
          B.setOwnState(gs);
          pump([&] { return srv->correctedStates() > cs0 && !(bob.state.flags & SubState::Teleported); }, 2000);
          const bool forgedGuns = srv->correctedStates() > cs0 && gunsOf() == 0;
          if (ecoLoaded) eco.city(1).war[1] = eco.city(2).war[0] = true;  // Gabriel / Passage at war
          gs.flags = 0;
          const int cs1 = srv->correctedStates();
          B.setOwnState(gs);
          pump([&] { return srv->correctedStates() > cs1 && gunsOf() == 1; }, 2000);
          const bool warAdded = srv->correctedStates() > cs1 && gunsOf() == 1;
          srv->outpostsMutable().state(0).slots[1].box = 3;
          bob.lastShotMs = now;
          B.send(encode(OutpostDamage{0, 1, 10}), Delivery::Reliable);
          pump([&] { return bob.outpostAttacked == 4 && gunsOf() == (1 | 4); }, 2000);
          const bool attackFlag = bob.outpostAttacked == 4 && gunsOf() == (1 | 4);
          // outside every outpost's zone (claimed bits): none, the attack flag cleared
          const auto& lays = srv->outposts();
          auto zoneAny = [&](float x, float z) {
            for (int i = 0; i < lays.count(); ++i)
              if (sarac::inOutpostGunZone(lays.layout(i), x, z)) return true;
            return false;
          };
          float fx = float(p0.x);
          for (int k = 1; k < 60 && zoneAny(fx, float(p0.z)); ++k) fx = float(p0.x) - 25000.0f * float(k);
          SubState fs = gs;
          fs.flags = SubState::Teleported | SubState::Gun1 | SubState::Gun3;
          fs.pos[0] = wrapWorld(fx);
          B.setOwnState(fs);
          pump([&] { return bob.state.pos[0] == fs.pos[0]; }, 2000);
          const bool outside = !zoneAny(fx, float(p0.z)) && bob.state.pos[0] == fs.pos[0] && gunsOf() == 0 &&
                               bob.outpostAttacked == 0;
          if (ecoLoaded) eco.city(1).war[1] = eco.city(2).war[0] = false;
          guns = CK(ecoLoaded) && CK(forgedGuns) && CK(warAdded) && CK(attackFlag) && CK(outside);
          std::printf("netOutposts guns: forged %d war %d attack %d outside %d\n", forgedGuns, warAdded, attackFlag,
                      outside);
        }
        // a restart keeps the outposts (the original server)
        bool restart = false;
        {
          Config c2 = cfg;
          auto t2 = createTransport();
          std::unique_ptr<Server> s2;
          for (int j = 1; j < 16 && !restart; ++j) {
            c2.port = uint16_t(cfg.port + 600 * 16 + j);
            s2 = std::make_unique<Server>(c2, *db, *t2);
            restart = s2->start(1000100, nullptr);
          }
          restart = restart && s2->outposts().state(0) == srv->outposts().state(0) &&
                    s2->outposts().state(1) == srv->outposts().state(1);
          s2.reset();
        }
        net = CK(login) && CK(forged) && CK(destroyed) && CK(refused) && CK(launch) && CK(captured) &&
              CK(srv->refusedOutposts() == ro0 + 8) && CK(lost) && CK(mine) && CK(tradeRefused) && CK(guns) && CK(restart);
        A.leave();
        B.leave();
        pump([] { return false; }, 50);
      }
    }
    netOutpostsOk = rules && codec && CK(loaded) && CK(cfgOk) && CK(start) && CK(board) && CK(client) && CK(net);
    std::printf("netOutposts: %d outposts, %s\n", bd.count(), netOutpostsOk ? "ok" : "FAIL");
  }
  // A264: animals online - codecs, the server's board (one attacker, 255 s, kills, ages, FreeStation,
  // restart), the client (ask and wait in state 6, granted / refused / foreign attack and end, kill, square, flee),
  // then two clients: forged / far asks refused, granted to all, busy, end only by the attacker, secondary attack,
  // kill only with an own shot and once (points from the server), events checked, square info, restart
  if (section({"netAnimals"})) {
    using namespace sarac::net;
    using namespace sarac::server;
    AnimalKilled k0;
    k0.animal = 77; k0.station = 4; k0.time = 99; k0.pos[0] = 5; k0.pos[1] = -6; k0.pos[2] = 7;
    k0.dir[2] = 1024; k0.up[1] = 1024; k0.shredded = true;
    AnimalSquareInfo q0;
    q0.first = 30; q0.time = 1234; q0.ages[3] = 17;
    auto badKind = encode(AnimalAttack{1, 2, 3, 4});
    badKind[2] = 6;
    const bool codec = CK(decodeAnimalAttack(encode(AnimalAttack{4, 12, 3, -5})).value_or(AnimalAttack{}) == AnimalAttack{4, 12, 3, -5}) &&
                       CK(!decodeAnimalAttack(badKind)) &&
                       CK(decodeAnimalKilled(encode(k0)).value_or(AnimalKilled{}) == k0) &&
                       CK(decodeAnimalEvent(encode(AnimalEvent{2, 9, 1, 0, 55})).value_or(AnimalEvent{}).time == 55) &&
                       CK(decodeAnimalSquare(encode(AnimalSquare{60})).value_or(AnimalSquare{}).first == 60) &&
                       CK(decodeAnimalSquareInfo(encode(q0)).value_or(AnimalSquareInfo{}) == q0);
    // the board
    AnimalBoard ab;
    ab.resize(100);
    const int64_t F = 255000;
    const bool b1 = ab.request(5, 2, 1000, F) && !ab.request(5, 3, 2000, F) && !ab.done(5, 3) && ab.done(5, 2) &&
                    !ab.request(5, 3, 3000, F) && ab.request(5, 3, 1000 + F + 1, F);
    const bool b2 = ab.kill(6, 5000, F) && !ab.kill(6, 6000, F) && ab.dead(6, 6000, F) && !ab.secondary(6, 2, 6000) &&
                    !ab.request(6, 2, 7000, F);
    const auto ag = ab.ages(5, 3, 15000, F);
    const bool b3 = ag.size() == 3 && ag[0] == 0 && ag[1] == 10 && ag[2] == 0 && ab.ages(6, 1, 5200, F)[0] == 1 &&
                    ab.ages(6, 1, 5000 + F + 1, F)[0] == 0 && !ab.dead(6, 5000 + F + 1, F);
    ab.request(7, 9, 100, F);
    const bool b4 = ab.secondary(7, 9, 200) && !ab.secondary(7, 8, 200) && ab.freeStation(9) == 1 && ab.at(7).station == 0;
    ab.kill(8, 50000, F);
    auto dba = sarac::db::open("sqlite::memory:");
    sarac::db::migrate(*dba);
    saveAnimals(*dba, ab, 60000, F);
    AnimalBoard ab2;
    ab2.resize(100);
    const bool b5 = loadAnimals(*dba, ab2, 0) && ab2.dead(8, 0, F) && ab2.ages(8, 1, 0, F)[0] == 10 && !ab2.dead(6, 0, F);
    AnimalRules arl;
    const bool cfgOk = arl.load(Config{}.economyDir) && arl.forgetSeconds == 255 && arl.reach > 0;
    const bool board = CK(b1) && CK(b2) && CK(b3) && CK(b4) && CK(b5) && CK(cfgOk);
    // the client
    bool client = false;
    int target = -1;
    {
      World w(*vfs);
      Player pl;
      pl.ship.load(*vfs);
      {  // with oxygen and power (else the SARAC suffocates and the attack ends without the collision)
        const Catalog cat = loadCatalog(*vfs);
        for (const auto& it : cat.items)
          if (it.keyword == "MAIN_OXYGEN_BALLOON" || it.keyword == "MAIN_POWER_STORAGE") {
            const ShipSystems::Tank tk = ShipSystems::tankFromItem(it);
            if (const int sl = pl.ship.freeTankSlot(tk.kind); sl >= 0) pl.ship.installTank(sl, tk);
          }
      }
      w.setPlayer(&pl);
      w.setShip(&pl.ship);
      w.setNetRefineries(true);
      w.setNetDepth(true);
      w.setOwnStation(3);
      const auto& d = w.animalData();
      int simple = -1, group = -1;
      for (int i = 0; i < int(d.animals().size()); ++i) {
        const AnimalType& ty = d.types()[size_t(d.animals()[size_t(i)].type)];
        if (target < 0 && ty.trupIndex == 60) target = i;
        if (simple < 0 && !ty.attack && !ty.group && ty.maxDamageLevel > 0) simple = i;
        if (group < 0 && ty.group) group = i;
      }
      if (target >= 0 && simple >= 0 && group >= 0) {
        Vec3 a;
        w.animalPos(target, a);
        w.setPose(w.worldToCellX(a.x), w.worldToCellZ(a.z - 10000), a.y - w.groundHeight(a.x, a.z - 10000), 0, 0);
        std::vector<World::AnimalNet> out;
        int ticks = 0;
        while (ticks < 500 && w.animalState(target) != 6) {
          w.update(0.02f);
          ++ticks;
          for (auto& n : w.takeAnimalNet()) out.push_back(n);
        }
        auto has = [&](int kind, int animal) {
          return std::any_of(out.begin(), out.end(), [&](const World::AnimalNet& n) { return n.kind == kind && n.animal == animal; });
        };
        const bool asked = w.animalState(target) == 6 && has(0, target) &&
                           std::any_of(out.begin(), out.end(), [](const World::AnimalNet& n) { return n.kind == 8; });
        for (int k = 0; k < 20; ++k) w.update(0.02f);
        const bool waits = w.animalState(target) == 6;  // no attack before the answer
        // granted: the chase on the own player; the contact ends it -> 0x14
        w.applyAnimalAttack(1, target, 3, 0);
        const bool chase = w.animalState(target) == 1 && d.animals()[size_t(target)].target == 0;
        auto shipDamage = [&] {
          long long sum = 0;
          for (int k = 0; k < int(pl.ship.slots().size()); ++k)
            if (const auto* dv = pl.ship.device(k)) sum += dv->damage;
          return sum;
        };
        const long long dmg0 = shipDamage();
        out.clear();
        for (ticks = 0; ticks < 3000 && w.animalState(target) == 1; ++ticks) {
          w.update(0.02f);
          for (auto& n : w.takeAnimalNet()) out.push_back(n);
        }
        // A283: the end marks the collision; online the damage is the server's (none of its own)
        const bool ended = CK(w.animalState(target) != 1) && CK(has(3, target)) &&
                           std::any_of(out.begin(), out.end(), [&](const World::AnimalNet& n) {
                             return n.kind == 3 && n.animal == target && n.value == 1;
                           }) &&
                           CK(shipDamage() == dmg0);
        // a foreign attack (station 7) and its end: no own 0x14
        RemoteSubs::View rv;
        rv.station = 7;
        w.animalPos(target, rv.pos);
        rv.pos.x += 3000;
        w.setRemoteSubs({rv});
        w.applyAnimalAttack(1, target, 7, 0);
        const bool foreign = w.animalState(target) == 1 && d.animals()[size_t(target)].target == 7;
        (void)w.takeAnimalNet();
        w.applyAnimalAttack(3, target, 5, 0);  // another station cannot end it
        const bool kept = w.animalState(target) == 1;
        w.applyAnimalAttack(3, target, 7, 0);
        const bool foreignEnd = w.animalState(target) != 1 && w.takeAnimalNet().empty();
        // refused: state 0 and +0x9E
        w.applyAnimalAttack(2, target, 3, 0);
        const bool refused = w.animalState(target) == 0 && d.animals()[size_t(target)].noAttack;
        // kill / flee / square from the server
        w.applyAnimalEvent(2, simple, 7, 0, 0);
        const bool flee = w.animalState(simple) == 8;
        // FUN_004a50a0: only with station 7's net copy (0x4E2B) - none: nothing
        w.applyAnimalEvent(1, group, 7, 0, 0);
        const bool noCopy = w.animalState(group) != 7;
        Vec3 gp;
        w.animalPos(group, gp);
        w.syncRemoteWeapons({World::RemoteWeapons{7, 5000, 0, {{0x0F, 9, gp, {0, 0, 1}, 0, 0}}}});
        w.applyAnimalEvent(1, group, 7, 0, 0);
        // FUN_00405810: the members' real places relative to the copy, cut to its radius (600)
        const auto nl = w.debugNetted(group);
        const bool caught = CK(noCopy) && w.animalState(group) == 7 && !nl.empty() &&
                            std::all_of(nl.begin(), nl.end(), [](const auto& l) { return std::hypot(l[0], l[1]) <= 600.5f; });
        w.applyAnimalKilled(simple, false, 0);
        const uint16_t ages[2] = {30, 0};
        w.applyAnimalSquare(group, ages, 2);
        const bool dead = d.animals()[size_t(simple)].dead && d.animals()[size_t(group)].dead &&
                          (size_t(group + 1) >= d.animals().size() || !d.animals()[size_t(group + 1)].dead);
        client = CK(asked) && CK(waits) && CK(chase) && CK(ended) && CK(foreign) && CK(kept) && CK(foreignEnd) &&
                 CK(refused) && CK(flee) && CK(caught) && CK(dead);
      }
    }
    // the network
    bool net = false;
    std::string err;
    GameData gd;
    std::string gerr;
    const bool loaded = gd.load(vfs->gameDir().string(), false, &gerr);
    if (loaded && gd.animals() && target >= 0 && initNetworking(&err)) {
      const Animals& an = *gd.animals();
      int simple = -1, group = -1;
      const Animal& ta = an.animals()[size_t(target)];
      for (int i = 0; i < int(an.animals().size()); ++i) {
        const AnimalType& ty = an.types()[size_t(an.animals()[size_t(i)].type)];
        const float dd = std::abs(an.animals()[size_t(i)].cx - ta.cx) + std::abs(an.animals()[size_t(i)].cz - ta.cz);
        if (dd > 100000) continue;
        if (simple < 0 && !ty.attack && !ty.group && ty.maxDamageLevel > 0) simple = i;
        if (group < 0 && ty.group) group = i;
      }
      Config cfg;
      cfg.checkJumps = cfg.checkStartPlace = false;
      cfg.checkMoves = false;  // and place them freely (the movement check has its own tests)
      auto db = sarac::db::open("sqlite::memory:");
      std::unique_ptr<Transport> stp;
      std::unique_ptr<Server> srv;
      bool up = false;
      for (int k = 0; k < 32 && !up; ++k) {
        cfg.port = static_cast<uint16_t>(33000 + (sysPid() % 600) * 16 + k);
        cfg.gameDir = vfs->gameDir().string();
        cfg.reportDir = (tmpDir() / ("opensarac_animalreports_" + std::to_string(sysPid()))).string();
        stp = createTransport();
        srv = std::make_unique<Server>(cfg, *db, *stp);
        up = srv->start(1000000, nullptr);
      }
      if (up) {
        PlayerStore pst(*db);
        for (const char* n : {"Ada", "Bob"}) {
          PlayerRecord r = pst.create(n, n, cfg.gameMode, 1);
          r.city = n[0] == 'A' ? 1 : 2;
          r.inGame = false;
          pst.update(r);
        }
        std::vector<std::unique_ptr<Transport>> ts;
        std::vector<std::unique_ptr<Client>> cl;
        std::vector<std::vector<std::vector<uint8_t>>> inbox(2);
        int64_t now = 0;
        auto pump = [&](auto done, int limit) {
          for (int i = 0; i < limit && !done(); ++i) {
            now += 1;
            srv->tick(now, 1000000);
            for (size_t k = 0; k < cl.size(); ++k) {
              cl[k]->tick(now);
              for (auto& m : cl[k]->takeInbox()) inbox[k].push_back(std::move(m));
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
          }
          return done();
        };
        auto attacks = [&](size_t k, size_t from) {
          std::vector<AnimalAttack> v;
          for (size_t i = from; i < inbox[k].size(); ++i)
            if (peekType(inbox[k][i]) == MsgType::AnimalAttack)
              if (auto m = decodeAnimalAttack(inbox[k][i])) v.push_back(*m);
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
        st.pos[0] = wrapWorld(ta.cx);
        st.pos[2] = wrapWorld(ta.cz);
        A.setOwnState(st);
        B.setOwnState(st);
        pump([&] { return ada.hasState && bob.hasState && ada.state.pos[0] == st.pos[0] && bob.state.pos[0] == st.pos[0]; }, 3000);
        const int r0 = srv->refusedAnimals();
        const uint16_t id = uint16_t(target);
        // A283: an ask carries the animal's pose near the asker (30 m away here)
        auto ask = [&](uint8_t kind, uint16_t station, int64_t time) {
          AnimalAttack m{kind, id, station, time};
          m.pos[0] = st.pos[0] + 3000;
          m.pos[1] = st.pos[1];
          m.pos[2] = st.pos[2];
          m.dir[2] = 1024;
          return encode(m);
        };
        // forged: Bob asks in Ada's name -> refused (0x22 to him)
        size_t mb = inbox[1].size();
        B.send(ask(0, sa, 0), Delivery::Reliable);
        pump([&] { return !attacks(1, mb).empty(); }, 2000);
        const bool forged = attacks(1, mb).size() == 1 && attacks(1, mb)[0].kind == 2 && srv->refusedAnimals() == r0 + 1 &&
                            srv->animals().at(target).station == 0;
        // granted to both
        size_t ma = inbox[0].size();
        mb = inbox[1].size();
        B.send(ask(0, sb, 0), Delivery::Reliable);
        pump([&] { return !attacks(0, ma).empty() && !attacks(1, mb).empty(); }, 2000);
        const bool granted = !attacks(0, ma).empty() && attacks(0, ma)[0].kind == 1 && attacks(0, ma)[0].station == sb &&
                             srv->animals().at(target).station == sb;
        // busy for Ada (no refusal count); Ada cannot end it; a secondary attack from the future is refused
        ma = inbox[0].size();
        A.send(ask(0, sa, 0), Delivery::Reliable);
        A.send(encode(AnimalAttack{3, id, sa, 0}), Delivery::Reliable);
        B.send(ask(4, sb, now + 100000), Delivery::Reliable);
        pump([&] { return !attacks(0, ma).empty() && srv->refusedAnimals() == r0 + 3; }, 2000);
        const bool busy = !attacks(0, ma).empty() && attacks(0, ma)[0].kind == 2 && srv->refusedAnimals() == r0 + 3 &&
                          srv->animals().at(target).station == sb;
        // secondary (to all), then the end by Bob
        ma = inbox[0].size();
        B.send(ask(4, sb, now - 1000), Delivery::Reliable);
        pump([&] { return !attacks(0, ma).empty(); }, 2000);
        bob.lastShotMs = now;  // the end with a reason the server sees (an own shot during the attack)
        B.send(encode(AnimalAttack{3, id, sb, 0}), Delivery::Reliable);
        pump([&] { return attacks(0, ma).size() >= 2; }, 2000);
        const auto am = attacks(0, ma);
        const bool second = CK(am.size() == 2) && CK(am[0].kind == 4) && CK(am[1].kind == 3) &&
                            CK(srv->animals().at(target).station == 0);
        // kills: no shot -> refused; with a shot -> to all with points; again -> refused; a school -> refused
        AnimalKilled kk;
        kk.animal = id;
        kk.station = sb;
        kk.pos[0] = st.pos[0];
        kk.pos[2] = st.pos[2];
        bob.lastShotMs = now - 61000;
        B.send(encode(kk), Delivery::Reliable);
        pump([&] { return srv->refusedAnimals() == r0 + 4; }, 2000);
        const long long score0 = bob.player.score;
        bob.lastShotMs = now;
        ma = inbox[0].size();
        B.send(encode(kk), Delivery::Reliable);
        pump([&] { return count(0, ma, MsgType::AnimalKilled) == 1; }, 2000);
        bool kill = count(0, ma, MsgType::AnimalKilled) == 1 && srv->animals().at(target).killed &&
                    srv->refusedAnimals() == r0 + 4 && bob.player.score == score0;  // 0x1F: no points online
        {  // A271: the meat of the accepted kill is a pool at the reported place (upper bound place[3])
          const auto& ty = gd.animals()->types()[size_t(gd.animals()->animals()[id].type)];
          const CatalogItem* meat = gd.catalog().find(ty.trupIndex);
          bool pooled = !meat;
          for (const auto& p : srv->deposits().pools())
            if (meat && p.kind == 1 && p.item == meat->id && p.pos[0] == kk.pos[0] &&
                p.count == std::max(meat->place[2], meat->place[3]))
              pooled = true;
          kill = CK(kill) && CK(pooled);
        }
        B.send(encode(kk), Delivery::Reliable);
        AnimalKilled kg = kk;
        kg.animal = uint16_t(std::max(group, 0));
        if (group >= 0) B.send(encode(kg), Delivery::Reliable);
        pump([&] { return srv->refusedAnimals() == r0 + 5 + (group >= 0 ? 1 : 0); }, 2000);
        const bool once = srv->refusedAnimals() == r0 + 5 + (group >= 0 ? 1 : 0);
        // events: bleeding of a living animal to all; flee of the attacker / net on a simple animal refused
        const int r1 = srv->refusedAnimals();
        bool events = true;
        if (simple >= 0 && group >= 0) {
          ma = inbox[0].size();
          B.send(encode(AnimalEvent{0, uint16_t(simple), sb, 4, 0}), Delivery::Reliable);
          B.send(encode(AnimalEvent{1, uint16_t(group), sb, 0, 0}), Delivery::Reliable);
          B.send(encode(AnimalEvent{2, id, sb, 0, 0}), Delivery::Reliable);           // dead (and an attacker)
          B.send(encode(AnimalEvent{1, uint16_t(simple), sb, 0, 0}), Delivery::Reliable);  // no school
          B.send(encode(AnimalEvent{0, uint16_t(simple), sa, 0, 0}), Delivery::Reliable);  // forged station
          // A268: the school in the net only with Bob's net out (stepInfo 0x0F): refused first
          pump([&] { return count(0, ma, MsgType::AnimalEvent) == 1 && srv->refusedAnimals() == r1 + 4; }, 2000);
          events = CK(count(0, ma, MsgType::AnimalEvent) == 1) && CK(srv->refusedAnimals() == r1 + 4);
          SubState bn = bob.state;
          bn.netTime = 0;
          bn.weapons = {{0x0F, 7, {bn.pos[0], bn.pos[1], bn.pos[2]}, 0, 0, 0, 0}};
          for (const CatalogItem& it : cat.items)  // the net entry needs an installed net launcher
            if (it.launcher && it.ammoType == 14) {
              bob.items.push_back(inv::Item{0, it.id, 2, -1, -1, 0, 0, 0});
              break;
            }
          B.setOwnState(bn);
          pump([&] { return !bob.state.weapons.empty(); }, 2000);
          ma = inbox[0].size();
          B.send(encode(AnimalEvent{1, uint16_t(group), sb, 0, 0}), Delivery::Reliable);
          B.send(encode(AnimalEvent{1, uint16_t(group), sb, 0, 0}), Delivery::Reliable);  // once
          pump([&] { return count(0, ma, MsgType::AnimalEvent) == 1 && srv->refusedAnimals() == r1 + 5; }, 2000);
          const bool netted = CK(count(0, ma, MsgType::AnimalEvent) == 1) && CK(bob.netted.count(group) == 1);
          // caught: the school dies on the server, its count x TrupIndex is granted to Bob
          const size_t g0 = bob.granted.size();
          ma = inbox[0].size();
          AnimalKilled kn = kk;
          kn.animal = uint16_t(group);
          B.send(encode(kn), Delivery::Reliable);
          pump([&] { return count(0, ma, MsgType::AnimalKilled) == 1; }, 2000);
          const int fish = srv->gameData().animals()->animals()[size_t(group)].count;
          const bool caught = CK(count(0, ma, MsgType::AnimalKilled) == 1) && CK(srv->animals().at(group).killed) &&
                              CK(int(bob.granted.size() - g0) == fish) && CK(bob.netted.empty());
          bob.granted.resize(g0);
          events = events && netted && caught;
        }
        // the square info: the killed animal with its age, the others alive
        mb = inbox[1].size();
        B.send(encode(AnimalSquare{id}), Delivery::Reliable);
        B.send(encode(AnimalSquare{65535}), Delivery::Reliable);
        pump([&] { return count(1, mb, MsgType::AnimalSquareInfo) == 1 && srv->refusedAnimals() == r1 + 4; }, 2000);
        std::optional<AnimalSquareInfo> qi;
        for (size_t i = mb; i < inbox[1].size(); ++i)
          if (peekType(inbox[1][i]) == MsgType::AnimalSquareInfo) qi = decodeAnimalSquareInfo(inbox[1][i]);
        const bool square = qi && qi->first == id && qi->ages[0] >= 1 && qi->ages[1] == 0;
        // the restart: the kill is stored
        AnimalBoard back;
        back.resize(srv->animals().size());
        const bool restart = loadAnimals(*db, back, 0) && back.dead(target, 0, F);
        net = CK(online) && CK(forged) && CK(granted) && CK(busy) && CK(second) && CK(kill) && CK(once) && CK(events) &&
              CK(square) && CK(restart);
        A.leave();
        B.leave();
        pump([] { return false; }, 50);
      }
    }
    netAnimalsOk = codec && board && client && CK(loaded) && net;
    std::printf("netAnimals: %s\n", netAnimalsOk ? "ok" : "FAIL");
  }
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
      World w(*vfs);
      for (int t = 0; t < 40 && !w.debugSpawn(3, 0, key0, id0, p0); ++t) {
        Vec3 q = w.sub().pos;
        q.x += 60000.0f * float(1 + t % 5);
        q.z += 60000.0f * float(1 + t / 5);
        w.teleportSub(q);
      }
      auto listed = [&](long long k) {
        long long kk;
        int ii;
        Vec3 pp;
        for (int i = 0; w.debugSpawn(3, i, kk, ii, pp); ++i)
          if (kk == k) return true;
        return false;
      };
      const bool before = key0 >= 0 && listed(key0);
      w.applyTerrainCells(false, 0, 0, 0, {key0});
      const bool hidden = w.netTaken(key0) && !listed(key0);
      const long long cell = key0 / (256 * 64);
      const int kx = int(cell % w.terrainWidth()), kz = int(cell / w.terrainWidth());
      w.applyTerrainCells(true, kx + 9, kz, 5, {});  // another area: kept
      const bool kept = w.netTaken(key0);
      w.applyTerrainCells(true, kx + 2, kz - 1, 5, {});
      const bool back = !w.netTaken(key0) && listed(key0);
      // asked once per cell (online), not again in the same cell
      w.setNetRefineries(true);
      Vec3 at;
      const bool ask = w.takeTerrainAsk(at) && !w.takeTerrainAsk(at);
      // a docking gate of the others opens
      int gi = -1;
      for (int i = 0; i < 5000 && gi < 0; ++i)
        if (w.gateMode(i, 0) == 0) gi = i;
      if (gi >= 0) w.applyDockFlight(gi, 0);
      const bool gate = gi >= 0 && w.gateMode(gi, 0) == 1;
      w.applyDockFlight(gi, 99);  // no such gate: nothing
      // effects of an unknown station / the own one change nothing
      const size_t fx0 = w.debugEffectCount();
      w.applyWeaponEffect(0, 77, 80);
      const bool unknown = w.debugEffectCount() == fx0;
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
      auto db = sarac::db::open("sqlite::memory:");
      std::unique_ptr<Transport> stp;
      std::unique_ptr<Server> srv;
      bool up = false;
      for (int k = 0; k < 32 && !up; ++k) {
        cfg.port = static_cast<uint16_t>(34000 + (sysPid() % 600) * 16 + k);
        cfg.gameDir = vfs->gameDir().string();
        cfg.reportDir = (tmpDir() / ("opensarac_terrainreports_" + std::to_string(sysPid()))).string();
        stp = createTransport();
        srv = std::make_unique<Server>(cfg, *db, *stp);
        up = srv->start(1000000, nullptr);
      }
      if (up) {
        PlayerStore pst(*db);
        for (const char* n : {"Ada", "Bob"}) {
          PlayerRecord r = pst.create(n, n, cfg.gameMode, 1);
          r.city = n[0] == 'A' ? 1 : 2;
          r.inGame = false;
          pst.update(r);
        }
        std::vector<std::unique_ptr<Transport>> ts;
        std::vector<std::unique_ptr<Client>> cl;
        std::vector<std::vector<std::vector<uint8_t>>> inbox(2);
        int64_t now = 0;
        auto pump = [&](auto done, int limit) {
          for (int i = 0; i < limit && !done(); ++i) {
            now += 1;
            srv->tick(now, 1000000);
            for (size_t k = 0; k < cl.size(); ++k) {
              cl[k]->tick(now);
              for (auto& m : cl[k]->takeInbox()) inbox[k].push_back(std::move(m));
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
          }
          return done();
        };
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
      World w(*vfs);
      int city = -1;
      for (int c = 0; c < 4 && city < 0; ++c)
        if (w.cityGates(c).size() >= 2) city = c;
      bool avoided = city >= 0, any = city >= 0, exitDist = false, randomAll = false;
      if (city >= 0) {
        const auto gates = w.cityGates(city);
        // the busy test measures from the place after undocking (FUN_00420b60: centre + normal *
        // (+0xC8 + 1300)), not from the gate centre
        const Vec3 g0 = w.gateExitPoint(gates[0].first, gates[0].second);
        Vec3 c0;
        w.gateCentre(gates[0].first, gates[0].second, c0);
        const Vec3 off = g0 - c0;
        exitDist = std::fabs(std::sqrt(off.x * off.x + off.y * off.y + off.z * off.z) -
                             (w.sub().shipClass().dockingReach - 800.0f + 1300.0f)) < 1.0f;
        for (int k = 0; k < 40; ++k) {
          avoided = avoided && w.chooseExitGate(city, {g0}) && w.exitGate() != gates[0];
        }
        std::vector<Vec3> all;
        for (const auto& [i, g] : gates) all.push_back(w.gateExitPoint(i, g));
        any = w.chooseExitGate(city, all) && std::find(gates.begin(), gates.end(), w.exitGate()) != gates.end();
        // offline / no answer (asm 0x53228c): a random gate of all - more than one gate over 60 picks
        std::set<std::pair<int, int>> seen;
        for (int k = 0; k < 60; ++k)
          if (w.chooseExitGate(city, {})) seen.insert(w.exitGate());
        randomAll = seen.size() >= 2;
      }
      choice = CK(city >= 0) && CK(avoided) && CK(any) && CK(exitDist) && CK(randomAll) && CK(!w.chooseExitGate(99, {}));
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
      auto db = sarac::db::open("sqlite::memory:");
      std::unique_ptr<Transport> stp;
      std::unique_ptr<Server> srv;
      bool up = false;
      for (int k = 0; k < 32 && !up; ++k) {
        cfg.port = static_cast<uint16_t>(34500 + (sysPid() % 600) * 16 + k);
        cfg.gameDir = vfs->gameDir().string();
        cfg.reportDir = (tmpDir() / ("opensarac_cityreports_" + std::to_string(sysPid()))).string();
        stp = createTransport();
        srv = std::make_unique<Server>(cfg, *db, *stp);
        up = srv->start(1000000, nullptr);
      }
      if (up) {
        PlayerStore pst(*db);
        for (const char* n : {"Ada", "Bob"}) {
          PlayerRecord r = pst.create(n, n, cfg.gameMode, 1);
          r.city = n[0] == 'A' ? 1 : 2;
          r.inGame = false;
          pst.update(r);
        }
        std::vector<std::unique_ptr<Transport>> ts;
        std::vector<std::unique_ptr<Client>> cl;
        std::vector<std::vector<std::vector<uint8_t>>> inbox(2);
        int64_t now = 0;
        auto pump = [&](auto done, int limit) {
          for (int i = 0; i < limit && !done(); ++i) {
            now += 1;
            srv->tick(now, 1000000);
            for (size_t k = 0; k < cl.size(); ++k) {
              cl[k]->tick(now);
              for (auto& m : cl[k]->takeInbox()) inbox[k].push_back(std::move(m));
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
          }
          return done();
        };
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
        // I23: the first report after the login must be the exit of the gate the server chose in the own city: the
        // world's start place beside Gabriel is refused (corrected to a gate of the home city), so is another gate
        bool startPlace = false;
        {
          World w(*vfs);
          const int home = World::cityIndexOfSel(1);  // Janus (SEL_CITY 1) in the world's order
          auto at = [&](const Vec3& p) {
            SubState s;
            s.flags = SubState::Teleported;
            s.pos[0] = wrapWorld(p.x); s.pos[1] = int32_t(p.y); s.pos[2] = wrapWorld(p.z);
            return s;
          };
          const SubState start = at(w.subPos());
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
          const bool gateKnown = chosen.last && chosen.inst != CitySaracs::kNoGate && w.setExitGate(home, chosen.inst, chosen.gate);
          if (gateKnown) w.setExitGate(home, chosen.inst, chosen.gate);
          w.undock(home);
          const SubState janus = at(w.subPos());
          now += 2000;
          const bool direct = pump([&] { A.setOwnState(janus); return is(janus); }, 10000) && ada.exitSel == 0;
          // a jump near the city that is no gate's exit is not a city exit (I23): the jump is refused (the speed check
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
                   std::vector<int>& kinds) {
      World w(*vfs);
      Player pl;
      pl.ship.load(*vfs);
      if (launch) cargo::place(pl, *launch);
      weapons::select(pl, cat, 1);
      w.setCargo(&pl.cargo);
      w.setPlayer(&pl);
      w.setShip(&pl.ship);
      if (online) w.setNetRefineries(true);
      const auto& d = w.animalData();
      school = -1;
      for (int i = 0; i < int(d.animals().size()) && school < 0; ++i) {
        const AnimalType& ty = d.types()[size_t(d.animals()[size_t(i)].type)];
        if (ty.group && ty.trupIndex > 0 && cat.find(ty.trupIndex)) school = i;
      }
      if (school < 0 || !launch) return;
      auto follow = [&]() {  // the net (5 m + 50 m ahead, north) stays on the school's centre
        Vec3 a;
        w.animalPos(school, a);
        w.setPose(w.worldToCellX(a.x), w.worldToCellZ(a.z - 5500), a.y - w.groundHeight(a.x, a.z - 5500), 0, 0);
      };
      for (int k = 0; k < 10; ++k) { follow(); w.update(0.02f); }
      const long p0 = pl.points;
      w.fireKey();
      netted = false;
      drawn = false;
      for (int k = 0; k < 2000 && (w.netOut() || w.nettedSchools() > 0 || k < 10); ++k) {
        if (!netted) follow();
        w.update(0.02f);
        if (!netted && w.nettedSchools() == 1) {
          netted = true;
          std::vector<uint16_t> fb(640 * 480, 0);
          w.setView(World::View::Forward);
          w.draw(fb.data());
          for (uint16_t c : fb) drawn = drawn || c != 0;
        }
        for (const auto& a : w.takeAnimalNet())
          if (a.kind == 9 || a.kind == 5) kinds.push_back(a.kind);
        const std::string m = w.popMessage();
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
    std::vector<int> kinds;
    run(false, school, points, fish, netted, drawn, msg, kinds);
    World probe(*vfs);
    const int count = school >= 0 ? probe.animalData().animals()[size_t(school)].count : 0;
    const bool single = CK(school >= 0) && CK(netted) && CK(drawn) && CK(count > 0) && CK(points == 20 * count) &&
                        CK(fish >= 1) && CK(msg.find(cat.text(399)) != std::string::npos) && CK(kinds.empty()) &&
                        CK(probe.animalState(school) == 0);
    int school2 = -1, points2 = 0, fish2 = 0;
    bool netted2 = false, drawn2 = false;
    std::string msg2;
    std::vector<int> kinds2;
    run(true, school2, points2, fish2, netted2, drawn2, msg2, kinds2);
    const bool online = CK(netted2) && CK(points2 == 0) && CK(kinds2.size() == 2) && CK(!kinds2.empty() && kinds2[0] == 9) &&
                        CK(kinds2.size() == 2 && kinds2[1] == 5);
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
    LauncherShot ls{3, 7, 2, 9, true, {1, -2, 3}, {0, -5, 1024}};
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
      World w(*vfs);
      Player pl;
      pl.ship.load(*vfs);
      cargo::place(pl, *launch);
      weapons::applyUpgrade(pl, cat, 0, 4);
      weapons::select(pl, cat, 1);
      w.setCargo(&pl.cargo);
      w.setPlayer(&pl);
      w.setShip(&pl.ship);
      w.setPose(300.5f, 300.5f, 1500, 0, 0);
      w.update(0.02f);
      RemoteSubs::View v;
      v.station = 5;
      v.fresh = true;
      v.city = 5;  // a pirate: red bracket (bracket = sonar colour FUN_00526c50)
      for (int k = 0; k < 60; ++k) {  // 100 m ahead (north, yaw 0)
        v.pos = w.subPos() + Vec3{0, 0, 10000};
        w.setRemoteSubs({v});
        w.update(0.02f);
      }
      const bool locked = w.lockedTarget() == World::kSaracTarget + 5;
      std::vector<uint16_t> fb(640 * 480, 0);
      w.setView(World::View::Forward);
      w.draw(fb.data());
      int bracket = 0;
      for (uint16_t c : fb) bracket += c == 0xF800;
      w.fireKey();
      const auto shots = w.takeLauncherShots();
      const bool reported = shots.size() == 1 && shots[0].target == 5 && shots[0].type == 1 && shots[0].id >= 1;
      // warnings: a copy of station 8 marked before it exists (bit 1 only), station 7 aimed at us (bit 2), a stealthed
      // copy of station 9 (none)
      World w2(*vfs);
      w2.setPose(300.5f, 300.5f, 1500, 0, 0);
      w2.update(0.02f);
      const Vec3 me = w2.subPos();
      const int quiet = w2.warningBits() & 3;
      w2.launcherShotFrom(8, 1, 3, false, false);
      w2.syncRemoteWeapons({World::RemoteWeapons{8, 1000, 0, {{1, 3, me + Vec3{3000, 0, 0}, {0, 0, 1}, 0, 0}}}});
      const int b1 = w2.warningBits() & 3;
      w2.syncRemoteWeapons({World::RemoteWeapons{8, 2000, 0, {{1, 3, me + Vec3{3000, 0, 0}, {0, 0, 1}, 0, 0}}},
                            World::RemoteWeapons{7, 1000, 0, {{1, 4, me + Vec3{-3000, 0, 0}, {0, 0, 1}, 0, 0}}},
                            World::RemoteWeapons{9, 1000, 0, {{1, 5, me + Vec3{0, 0, 3000}, {0, 0, 1}, 0, 0}}}});
      w2.launcherShotFrom(7, 1, 4, true, false);
      w2.launcherShotFrom(9, 1, 5, true, true);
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
      auto db = sarac::db::open("sqlite::memory:");
      std::unique_ptr<Transport> stp;
      std::unique_ptr<Server> srv;
      bool up = false;
      for (int k = 0; k < 32 && !up; ++k) {
        cfg.port = static_cast<uint16_t>(35100 + (sysPid() % 600) * 16 + k);
        cfg.gameDir = vfs->gameDir().string();
        cfg.reportDir = (tmpDir() / ("opensarac_launchreports_" + std::to_string(sysPid()))).string();
        stp = createTransport();
        srv = std::make_unique<Server>(cfg, *db, *stp);
        up = srv->start(1000000, nullptr);
      }
      if (up) {
        PlayerStore pst(*db);
        for (const char* n : {"Ada", "Bob"}) {
          PlayerRecord r = pst.create(n, n, cfg.gameMode, 1);
          r.city = n[0] == 'A' ? 1 : 2;
          r.inGame = false;
          pst.update(r);
        }
        std::vector<std::unique_ptr<Transport>> ts;
        std::vector<std::unique_ptr<Client>> cl;
        std::vector<std::vector<std::vector<uint8_t>>> inbox(2);
        int64_t now = 0;
        auto pump = [&](auto done, int limit) {
          for (int i = 0; i < limit && !done(); ++i) {
            now += 1;
            srv->tick(now, 1000000);
            for (size_t k = 0; k < cl.size(); ++k) {
              cl[k]->tick(now);
              for (auto& m : cl[k]->takeInbox()) inbox[k].push_back(std::move(m));
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
          }
          return done();
        };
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
        LauncherShot shot{0, sb, 1, 4, false, {st.pos[0], st.pos[1], st.pos[2] + 500}, {0, 0, 1024}};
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
        heavy.type = 2;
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
  // A272: receiver effects of the 0x0A status bits at a foreign SARAC proxy (0x4E22) - blind (+0x288)
  // hides only hostile (red) ones on the sonar (0x54dd50), sight (+0x27C) hides the model (FUN_005269a0) but not the
  // sonar blip, copy (+0x280) adds 3 blips at rolled offsets (FUN_00528c10, stable while set), shield (+0x284) draws it
  // all-lit, chaff (+0x28C) makes a guided torpedo roll its aim (0x5249d8), a foreign damper within 15000 suppresses
  // the own artefacts (FUN_00528ce0 / FUN_00535110), engine / turning give looping positioned voices (FUN_00459830)
  // Socrates info of a targeted foreign SARAC (FUN_004407c0 0x44124c..), target bracket colour = proxy
  // vtable +0x4C (FUN_00526c50), own engine / turning loops (GameSound_Poll FUN_00459830 also for the own player)
  if (section({"saracInfo"})) {
    World w(*vfs);
    FrontEnd fa(*vfs);
    fa.newPlayer();
    fa.installStartTanks();
    w.setCargo(&fa.player.cargo);
    w.setPlayer(&fa.player);
    w.setShip(&fa.player.ship);
    w.setPose(300.5f, 300.5f, 1500, 0, 0);
    w.update(0.02f);
    w.setHomeCity("Gabriel", 2);
    const RemoteReport own = w.ownReport();
    const int* fw = w.debugSub().fwdRow();
    const Vec3 fwd{fw[0] / 1024.0f, fw[1] / 1024.0f, fw[2] / 1024.0f};
    RemoteSubs::View v;
    v.station = 7;
    v.pos = own.pos + fwd * 6000.0f;
    v.fresh = true;
    v.shipClass = 3;
    v.name = "Nemo";
    v.rank = 2;
    v.city = 1;
    v.remain = 70;
    const Catalog& tc = w.catalogRef();
    auto lines = [&](const RemoteSubs::View& x) {
      w.setRemoteSubs({x});
      w.update(0.02f);
      return w.targetCandidate() == World::kSaracTarget + 7 ? w.infoLines() : std::vector<std::string>{};
    };
    char dmg[96], dist[96];
    std::snprintf(dmg, sizeof dmg, tc.text(280).c_str(), 30);
    std::snprintf(dist, sizeof dist, "%s %d%s", tc.text(64).c_str(), 60, tc.text(60).c_str());
    const std::vector<std::string> a = lines(v);
    char cityL[96];
    std::snprintf(cityL, sizeof cityL, tc.text(153).c_str(), w.cityNameBySel(1).c_str());
    const bool info1 = CK(a.size() == 5) && CK(a.size() == 5 && a[0] == "Nemo") &&
                       CK(a.size() == 5 && a[1].rfind(tc.text(108) + ": ", 0) == 0 && a[1].size() > tc.text(108).size() + 2) &&
                       CK(a.size() == 5 && a[2] == cityL) && CK(a.size() == 5 && a[3] == dmg) &&
                       CK(a.size() == 5 && std::abs(int(a[4].size()) - int(std::strlen(dist))) <= 1);
    RemoteSubs::View n = v;
    n.city = 0;
    const std::vector<std::string> b = lines(n);
    char noCity[96];
    std::snprintf(noCity, sizeof noCity, tc.text(128).c_str(), tc.text(107).c_str());
    const bool info2 = CK(b.size() == 5 && b[2] == noCity);
    n.name.clear();  // empty name: no target lines (asm 0x441457) -> the own data
    const std::vector<std::string> c = lines(n);
    const bool info3 = CK(c == w.playerInfoLines()) && CK(c != b);
    // bracket colour = sonar colour of the proxy
    RemoteSubs::View r = v;
    r.city = 5;
    w.setRemoteSubs({r});
    const uint16_t pirate = w.targetBracketColour(World::kSaracTarget + 7);
    r.city = w.homeSelId();
    w.setRemoteSubs({r});
    const uint16_t mate = w.targetBracketColour(World::kSaracTarget + 7);
    const bool bracket = CK(pirate == 0xF800) && CK(mate == 0x001F) && CK(mate == w.debugRemoteSonarColour(r));
    // own loops: engines -> 3 (ENGIN2C), turning -> 4 (ENGINE22)
    w.debugSub().engines = true;
    w.debugSub().turning = false;
    const std::vector<int> l1 = w.ownLoopCodes();
    w.debugSub().turning = true;
    const std::vector<int> l2 = w.ownLoopCodes();
    w.debugSub().engines = false;
    w.debugSub().turning = false;
    const std::vector<int> l3 = w.ownLoopCodes();
    const bool sound = CK(l1 == std::vector<int>{3}) && CK((l2 == std::vector<int>{3, 4})) && CK(l3.empty()) &&
                       CK(int(Sfx::Engine2) == 3) && CK(int(Sfx::Engine) == 4);
    w.setCombatWars(2, 2);  // free for all (0x83): the damage line replaces the city line
    const std::vector<std::string> d = lines(v);
    const bool info4 = CK(d.size() == 4 && d[2] == dmg);
    saracInfoOk = info1 && info2 && info3 && info4 && bracket && sound;
    std::printf("saracInfo: %zu/%zu/%zu/%zu lines, bracket %04x/%04x %s\n", a.size(), b.size(), c.size(), d.size(),
                pirate, mate, saracInfoOk ? "ok" : "FAIL");
  }
  if (section({"receiverFx"})) {
    World w(*vfs);
    FrontEnd fa(*vfs);
    fa.newPlayer();
    fa.installStartTanks();
    w.setCargo(&fa.player.cargo);
    w.setPlayer(&fa.player);
    w.setShip(&fa.player.ship);
    w.setPose(300.5f, 300.5f, 1500, 0, 0);
    w.update(0.02f);
    w.setHomeCity("Gabriel", 2);
    const RemoteReport own = w.ownReport();
    const int* fw = w.debugSub().fwdRow();
    const Vec3 fwd{fw[0] / 1024.0f, fw[1] / 1024.0f, fw[2] / 1024.0f};
    RemoteSubs::View v;
    v.station = 7;
    v.pos = own.pos + fwd * 6000.0f;
    v.fresh = true;
    v.noise = 100;
    v.shipClass = 3;
    auto sonarCount = [&](const RemoteSubs::View& x) {
      w.setRemoteSubs({x});
      w.debugRenderSonar();
      return w.remoteOnSonar();
    };
    // 1 blind: hostile (pirate, red) vanishes, the same main city (blue) stays
    RemoteSubs::View b = v;
    b.city = 5;
    const int hostile = sonarCount(b);
    b.blind = true;
    const int hostileBlind = sonarCount(b);
    b.city = w.homeSelId();
    const int friendBlind = sonarCount(b);
    const bool blind = CK(hostile == 1) && CK(hostileBlind == 0) && CK(friendBlind == 1);
    // 2 sight: not drawn, still on the sonar; 4 shield: drawn all-lit (other pixels than without)
    w.setView(World::View::Forward);
    World::Graphics still;
    still.visualEffects = false;
    w.setGraphics(still);
    std::vector<uint16_t> fbA(640 * 480, 0), fbB(640 * 480, 0);
    RemoteSubs::View d = v;
    d.city = 5;
    w.setRemoteSubs({d});
    w.draw(fbA.data());
    const int drawnPlain = w.remoteDrawn();
    d.shield = true;
    w.setRemoteSubs({d});
    w.draw(fbB.data());
    int lit = 0;
    for (size_t i = 0; i < fbA.size(); ++i) lit += fbA[i] != fbB[i];
    d.shield = false;
    d.sight = true;
    w.setRemoteSubs({d});
    w.draw(fbB.data());
    const int drawnSight = w.remoteDrawn();
    const int sonarSight = sonarCount(d);
    const bool sight = CK(drawnPlain == 1) && CK(drawnSight == 0) && CK(sonarSight == 1);
    const bool shield = CK(lit > 100);
    // 3 copy: 3 offset pairs in [-10000, 10000], stable while set, gone with the bit, extra blips
    RemoteSubs::View c = v;
    c.city = 5;
    const int one = sonarCount(c);
    c.copy = true;
    const int withCopies = sonarCount(c);
    const auto* g1 = w.debugCopyGhosts(7);
    const std::array<int, 6> first = g1 ? *g1 : std::array<int, 6>{};
    w.setRemoteSubs({c});
    const auto* g2 = w.debugCopyGhosts(7);
    const bool stable = g2 && *g2 == first;  // before the bit drops (the entry goes)
    bool inRange = g1 != nullptr;
    for (int o : first) inRange = inRange && o >= -10000 && o <= 10000 && o != 0;
    c.copy = false;
    w.setRemoteSubs({c});
    const bool dropped = w.debugCopyGhosts(7) == nullptr;
    const bool copy = CK(one == 1) && CK(withCopies >= 2) && CK(withCopies <= 4) && CK(inRange) && CK(stable) &&
                      CK(dropped);
    // 6 damper: own deep hull artefact suppressed by a foreign damper at 100 m, not at 200 m; the own damper bit stays 0
    bool damper = false;
    {
      const Catalog& cat = fa.catalog();
      const CatalogItem* deep = nullptr;
      for (const auto& it : cat.items)
        if (it.keyword == "DEEP_HULL_ARTIFACT") deep = &it;
      Player& p = fa.player;
      const bool placed = deep && cargo::place(p, *deep, -1, 2);
      RemoteSubs::View dm = v;
      dm.damper = true;
      dm.pos = w.subPos() + Vec3{0, 0, 10000};
      w.setRemoteSubs({dm});
      w.update(0.02f);
      const bool near = w.debugForeignDamperNear();
      const auto fNear = w.artifactFlags();
      dm.pos = w.subPos() + Vec3{0, 0, 20000};
      w.setRemoteSubs({dm});
      w.update(0.02f);
      const auto fFar = w.artifactFlags();
      damper = CK(placed) && CK(near) && CK(!fNear.deepHull) && CK(!fNear.damper) && CK(!w.debugForeignDamperNear()) &&
               CK(fFar.deepHull);
      w.setRemoteSubs({});
    }
    // 7 sounds: the pure helper gives code 3 for the engine, 4 for turning; the own turning flag goes into 0x0A
    RemoteSubs::View e = v;
    e.engine = true;
    const auto v1 = remoteSubVoices({e});
    e.turning = true;
    const auto v2 = remoteSubVoices({e});
    e.engine = false;
    const auto v3 = remoteSubVoices({e});
    e.turning = false;
    const auto v4 = remoteSubVoices({e});
    w.debugSub().setAction(SubAction::YawRight, true);
    w.update(0.02f);
    const bool turnOwn = w.ownReport().turning;
    w.debugSub().setAction(SubAction::YawRight, false);
    for (int i = 0; i < 5; ++i) w.update(0.02f);
    const bool turnOff = !w.ownReport().turning;
    RemoteReport tr;
    tr.turning = tr.engine = true;
    const bool turnBits = sarac::net::toReport(1, sarac::net::toSubState(tr)).turning &&
                          (sarac::net::toSubState(tr).flags & sarac::net::SubState::Turning);
    const bool sound = CK(v1.size() == 1) && CK(!v1.empty() && v1[0].code == 3 && v1[0].station == 7) && CK(v2.size() == 2) &&
                       CK(v2.size() == 2 && v2[1].code == 4) && CK(v3.size() == 1 && v3[0].code == 4) && CK(v4.empty()) &&
                       CK(turnOwn) && CK(turnOff) && CK(turnBits);
    // 5 chaff: a guided torpedo locked on a foreign SARAC rolls its aim mode only with the chaff bit (not the dock bit)
    auto aimAt = [&](bool chaffBit, bool dockBit) {
      const Catalog cat = loadCatalog(*vfs);
      const CatalogItem* launch = nullptr;
      for (const auto& it : cat.items) if (it.keyword == "LIGHT_TORPEDO_LAUNCHER") launch = &it;
      if (!launch) return -2;
      World tw(*vfs);
      Player pl;
      pl.ship.load(*vfs);
      cargo::place(pl, *launch);
      weapons::applyUpgrade(pl, cat, 0, 4);
      weapons::select(pl, cat, 1);
      tw.setCargo(&pl.cargo);
      tw.setPlayer(&pl);
      tw.setShip(&pl.ship);
      tw.setPose(300.5f, 300.5f, 1500, 0, 0);
      tw.update(0.02f);
      RemoteSubs::View t;
      t.station = 5;
      t.fresh = true;
      t.chaff = chaffBit;
      t.dockDevice = dockBit;
      for (int k = 0; k < 60; ++k) {
        t.pos = tw.subPos() + Vec3{0, 0, 10000};
        tw.setRemoteSubs({t});
        tw.update(0.02f);
      }
      tw.fireKey();
      int aim = 0;
      for (int k = 0; k < 150 && tw.debugTorpedoes() > 0; ++k) {
        tw.update(0.02f);
        aim = std::max(aim, tw.debugTorpedoAim());
      }
      return aim;
    };
    const int aimChaff = aimAt(true, false), aimDock = aimAt(false, true);
    const bool chaff = CK(aimChaff >= 1 && aimChaff <= 5) && CK(aimDock == 0);
    // A265: 0x81 of the foreign SARAC my guided torpedo is locked on (FUN_004a8150 -> FUN_00533800): a decoy
    // rises at its proxy + 300 and the torpedo switches to it with the chance (100: always, 0: never); at the decoy's
    // end the torpedo loses its target (FUN_005330f0)
    auto decoyAt = [&](int chance, int* lost) {
      const Catalog cat = loadCatalog(*vfs);
      const CatalogItem* launch = nullptr;
      for (const auto& it : cat.items) if (it.keyword == "LIGHT_TORPEDO_LAUNCHER") launch = &it;
      if (!launch) return -2;
      World tw(*vfs);
      Player pl;
      pl.ship.load(*vfs);
      cargo::place(pl, *launch);
      weapons::applyUpgrade(pl, cat, 0, 4);
      weapons::select(pl, cat, 1);
      tw.setCargo(&pl.cargo);
      tw.setPlayer(&pl);
      tw.setShip(&pl.ship);
      tw.setPose(300.5f, 300.5f, 1500, 0, 0);
      tw.update(0.02f);
      RemoteSubs::View t;
      t.station = 5;
      t.fresh = true;
      for (int k = 0; k < 60; ++k) {
        t.pos = tw.subPos() + Vec3{0, 0, 10000};
        tw.setRemoteSubs({t});
        tw.update(0.02f);
      }
      tw.fireKey();
      tw.update(0.02f);
      if (tw.debugTorpedoes() == 0) return -3;
      const int b0 = tw.burstsActive();
      tw.applyWeaponEffect(0, 5, chance);
      tw.applyWeaponEffect(0, 6, 100);  // an unknown station: nothing
      const int on = tw.ownTorpedoesOnBurst();
      if (tw.burstsActive() != b0 + 1) return -4;
      // the decoy outlives the torpedo's range (sprite frames * 400 ms): it ends as on hitting an object
      for (int k = 0; k < 10; ++k) {
        t.pos = tw.subPos() + Vec3{0, 0, 10000};
        tw.setRemoteSubs({t});
        tw.update(0.02f);
      }
      tw.debugEndBursts();
      if (tw.burstsActive() != 0) return -5;
      if (lost) *lost = tw.ownTorpedoesLost();
      return on;
    };
    int lost100 = 0, lost0 = 0;
    const int on100 = decoyAt(100, &lost100), on0 = decoyAt(0, &lost0);
    const bool decoy = CK(on100 == 1) && CK(on0 == 0) && CK(lost100 == 1) && CK(lost0 == 0);
    receiverFxOk = blind && sight && shield && copy && damper && sound && chaff && decoy;
    std::printf("receiverFx: sonar %d/%d/%d, drawn %d/%d lit %d, copies %d, aim %d/%d, decoy %d/%d lost %d %s\n", hostile,
                hostileBlind, friendBlind, drawnPlain, drawnSight, lit, withCopies, aimChaff, aimDock, on100, on0, lost100,
                receiverFxOk ? "ok" : "FAIL");
  }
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
      auto db = sarac::db::open("sqlite::memory:");
      std::unique_ptr<Transport> stp;
      std::unique_ptr<Server> srv;
      bool up = false;
      for (int k = 0; k < 32 && !up; ++k) {
        cfg.port = static_cast<uint16_t>(32000 + (sysPid() % 600) * 16 + k);
        cfg.gameDir = vfs->gameDir().string();
        cfg.reportDir = (tmpDir() / ("opensarac_policereports_" + std::to_string(sysPid()))).string();
        stp = createTransport();
        srv = std::make_unique<Server>(cfg, *db, *stp);
        up = srv->start(1000000, nullptr);
      }
      if (up) {
        PlayerStore pst(*db);
        for (const char* n : {"Ada", "Bob"}) {
          PlayerRecord r = pst.create(n, n, cfg.gameMode, 1);
          r.city = n[0] == 'A' ? 1 : 2;
          r.inGame = false;
          pst.update(r);
        }
        std::vector<std::unique_ptr<Transport>> ts;
        std::vector<std::unique_ptr<Client>> cl;
        std::vector<std::vector<std::vector<uint8_t>>> inbox(2);
        int64_t now = 0;
        auto pump = [&](auto done, int limit) {
          for (int i = 0; i < limit && !done(); ++i) {
            now += 1;
            srv->tick(now, 1000000);
            for (size_t k = 0; k < cl.size(); ++k) {
              cl[k]->tick(now);
              for (auto& m : cl[k]->takeInbox()) inbox[k].push_back(std::move(m));
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
          }
          return done();
        };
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
              CK(immuneNet) && CK(freedNet) && CK(restart) && CK(srv->refusedPolice() == rp0 + 7) && CK(serverPolice);
        A.leave();
        B.leave();
        pump([] { return false; }, 50);
      }
    }
    netPoliceOk = CK(pts) && codec && board && client && CK(loaded) && net;
    std::printf("netPolice: %s\n", netPoliceOk ? "ok" : "FAIL");
  }
  // the winch tow - codec; the kingpin hooks a standing foreign SARAC (0xA7 / 0xA8), it is pulled up and
  // hangs 400 below the tower, the tower is hooked (winch off, kingpin gone) and slowed to a quarter, the lower collision
  // points hit the towed one, the docking device is refused, K unhooks (0x2D, 4000-ms pause), a throttle unhooks the
  // towed one, no answer -> timeout; the server keeps the pairs with the client's rules
  if (section({"netTow"})) {
    using namespace sarac::net;
    using namespace sarac::server;
    auto rq = decodeTowRequest(encode(TowRequest{5}));
    auto an = decodeTowAnswer(encode(TowAnswer{3, true}));
    auto rl = decodeTowRelease(encode(TowRelease{5}));
    std::vector<uint8_t> badAnswer = encode(TowAnswer{3, true});
    badAnswer.back() = 2;
    RemoteReport thr;
    thr.throttle = true;
    thr.towedBy = 3;
    const auto thrState = decodeSubState(encode(toSubState(thr)));
    const bool codec = CK(rq && rq->station == 5) && CK(an && an->station == 3 && an->accept) &&
                       CK(rl && rl->station == 5) && CK(!decodeTowAnswer(badAnswer)) &&
                       CK(!decodeTowRequest(encode(TowRequest{0}))) && CK(thrState.has_value()) &&
                       CK(thrState && toReport(5, *thrState).throttle && toReport(5, *thrState).towedBy == 3);
    // two clients without the network: A (station 3) 1200 above B (station 5)
    FrontEnd fa(*vfs), fb(*vfs);
    for (FrontEnd* f : {&fa, &fb}) {
      f->newPlayer();
      f->installStartTanks();
    }
    const Catalog& cat = fa.catalog();
    World wa(*vfs), wb(*vfs);
    auto setup = [](World& w, FrontEnd& f) {
      w.setCargo(&f.player.cargo);
      w.setPlayer(&f.player);
      w.setShip(&f.player.ship);
    };
    setup(wa, fa);
    setup(wb, fb);
    wa.setPose(300.5f, 300.5f, 2500, 0, 0);
    wb.setPose(300.5f, 300.5f, 1300, 0, 0);
    wa.setOwnStation(3);
    wb.setOwnStation(5);
    wa.update(0.02f);
    wb.update(0.02f);
    auto viewOf = [](const RemoteReport& r, uint16_t st) {
      RemoteSubs::View v;
      v.station = st;
      v.pos = r.pos;
      v.yaw = r.yaw;
      v.pitch = r.pitch;
      v.roll = r.roll;
      v.vel = r.vel;
      v.fresh = true;
      v.towedBy = r.towedBy;
      v.throttle = r.throttle;
      v.dockDevice = r.dockDevice;
      v.capsule = r.capsule;
      return v;
    };
    auto exchange = [&] {
      wa.setRemoteSubs({viewOf(wb.ownReport(), 5)});
      wb.setRemoteSubs({viewOf(wa.ownReport(), 3)});
    };
    exchange();
    wa.setView(World::View::Cockpit);
    wa.toggleWinch();
    std::vector<uint16_t> fbuf(640 * 480, 0);
    wa.setMouse(320, 240);
    wa.draw(fbuf.data());
    wa.beamClick();
    wa.draw(fbuf.data());
    std::vector<World::TowMessage> ma;
    for (int i = 0; i < 400 && ma.empty() && wa.kingpinOut(); ++i) {
      wa.update(0.02f);
      ma = wa.takeTowMessages();
    }
    const bool asked = CK(ma.size() == 1 && ma[0].kind == 0 && ma[0].station == 5) && CK(wa.towPending()) &&
                       CK(wa.towTarget() == 5) && CK(wa.ownReport().kingpin && wa.ownReport().kingpin->target == 5);
    wb.towRequestFrom(3);
    const auto mb = wb.takeTowMessages();
    const bool accepted = CK(mb.size() == 1 && mb[0].kind == 1 && mb[0].station == 3) && CK(wb.towedBy() == 3) &&
                          CK(wb.ownReport().towedBy == 3);
    wa.towAnswerFrom(5, true);
    const bool answered = CK(!wa.towPending()) && CK(wa.towTarget() == 5) && CK(wa.kingpinOut());
    // pulled up: B follows A, A takes it (FUN_004c32c0) and is hooked once it hangs (FUN_004c3320)
    int ticks = 0;
    std::string msgB;
    for (; ticks < 2000 && !(wb.towAttached() && wa.towHooked()); ++ticks) {
      exchange();
      wa.update(0.02f);
      wb.update(0.02f);
      if (msgB.empty() && wb.towAttached()) msgB = wb.popMessage();
    }
    for (int i = 0; i < 3; ++i) {
      exchange();
      wa.update(0.02f);
      wb.update(0.02f);
    }
    const Vec3 pa = wa.ownReport().pos, pb = wb.ownReport().pos;
    int v0 = 0, r0 = 0;
    wa.debugSub().debugMaxSpeeds(v0, r0);
    const int vFull = wa.debugSub().shipClass().maxSpeedI;
    const bool hooked = CK(wa.towing() == 5) && CK(wa.towHooked()) && CK(wb.towAttached()) && CK(!wa.winchOn()) &&
                        CK(!wa.kingpinOut()) && CK(std::fabs(pb.x - pa.x) < 2 && std::fabs(pb.z - pa.z) < 2) &&
                        CK(std::fabs(pb.y - (pa.y - 400)) < 2) &&
                        CK(msgB == cat.text(120) + "\n" + cat.text(121)) && CK(wa.debugSub().towHooked) &&
                        CK(v0 > 0 && v0 <= vFull / 4 + 1);
    // collision: a SARAC 7 head-on at the lower back corner (point 0, mode 2): A's damage (2000 - 750) / 50 = 25 goes
    // to B, its own to 7
    const RemoteReport ra = wa.ownReport();
    int asd[3], aup[3], afw[3];
    subAxesRad(ra.yaw, ra.pitch, ra.roll, asd, aup, afw);
    const Vec3 af{afw[0] / 1024.0f, afw[1] / 1024.0f, afw[2] / 1024.0f};
    RemoteSubs::View hv;
    hv.station = 7;
    hv.pos = ra.pos + af * 3000.0f;
    hv.yaw = ra.yaw + 3.14159265f;
    hv.vel = af * -2000.0f;
    hv.fresh = true;
    wa.setRemoteSubs({viewOf(wb.ownReport(), 5), hv});
    wa.takeRemoteHits();
    const int hull0 = fa.player.ship.hullPercent();
    wa.debugRam(1, 0);
    const auto hh = wa.takeRemoteHits();
    bool toB = false, to7 = false;
    for (const auto& h : hh) {
      // the unit rows of the test round the impact to 1999..2000 -> 24..25
      toB = toB || (h.station == 5 && (h.amount == 24 || h.amount == 25) && h.zone == 2 && h.kind == 10);
      to7 = to7 || h.station == 7;
    }
    const bool redirect = CK(hh.size() == 2) && CK(toB) && CK(to7) && CK(fa.player.ship.hullPercent() == hull0);
    wa.popMessage();
    const bool noDock = CK(!wa.toggleDockingDevice(false)) && CK(wa.popMessage() == cat.text(543) + "\n" + cat.text(544));
    // K unhooks: 0x2D, texts 120 / 122, B unhooks on 0x2D; within the pause A does not take it again
    exchange();
    wa.toggleWinch();
    const auto rel = wa.takeTowMessages();
    const std::string relMsg = wa.popMessage();
    wb.towReleaseFrom(3);
    RemoteSubs::View still = viewOf(wb.ownReport(), 5);
    still.towedBy = 3;  // a late report: towed by A
    wa.setRemoteSubs({still});
    wa.update(0.02f);
    const bool released = CK(rel.size() == 1 && rel[0].kind == 3 && rel[0].station == 5) && CK(wa.towing() == 0) &&
                          CK(relMsg == cat.text(120) + "\n" + cat.text(122)) && CK(wb.towedBy() == 0) &&
                          CK(!wa.winchOn());
    wa.takeTowMessages();
    // the towed one sets a throttle: unhooked (vtable +0x68)
    exchange();
    wb.towRequestFrom(3);
    wb.takeTowMessages();
    wb.update(0.02f);
    const bool stays = wb.towedBy() == 3;
    wb.debugSub().setAction(SubAction::ThrottleUp, true);
    for (int i = 0; i < 5 && wb.towedBy(); ++i) {
      exchange();
      wb.update(0.02f);
    }
    wb.debugSub().setAction(SubAction::ThrottleUp, false);
    const bool throttleOff = CK(stays) && CK(wb.towedBy() == 0);
    // no answer: "CONNECTOR: Timeout" after 10000 ms, the kingpin goes back
    wb.debugSub().halt();
    wb.update(0.02f);
    wa.debugSetCooldown(0);
    exchange();
    wa.toggleWinch();
    wa.draw(fbuf.data());
    wa.beamClick();
    wa.draw(fbuf.data());
    exchange();
    wa.debugKingpinHit(0);
    const bool req2 = wa.takeTowMessages().size() == 1 && wa.towPending();
    bool waitingLate = false;
    for (int i = 0; i < 503; ++i) {
      wa.update(0.02f);
      if (i == 495) waitingLate = wa.towPending();
    }
    const bool timeout = CK(req2) && CK(waitingLate) && CK(!wa.towPending()) && CK(wa.towTarget() == 0) &&
                         CK(wa.kingpinSpeed() < 0);
    // A223: hanging below a tower that sits just above the ground, the own SARAC is lifted (vtable +0x38)
    // and the tower's proxy with it (asm 0x4b7050..0x4b706f, takeProxyLifts -> RemoteSubs::lift until its next
    // report); unhooked, the angles come anew from the rows (FUN_004bc060: pitch kept, roll with the other sign)
    bool towLift = false, liftStays = false, releaseAngles = false;
    {
      World wc(*vfs);
      FrontEnd fc(*vfs);
      setup(wc, fc);
      wc.setPose(300.5f, 300.5f, 1300, 0, 0);
      wc.setOwnStation(5);
      wc.update(0.02f);
      const Vec3 me = wc.ownReport().pos;
      RemoteSubs::View tw;
      tw.station = 3;
      tw.pos = {me.x + 600, wc.groundHeight(me.x + 600, me.z) + 150, me.z};
      tw.pitch = 0.1f;
      tw.roll = 0.2f;
      tw.fresh = true;
      tw.dockDevice = false;
      wc.setRemoteSubs({tw});
      wc.towRequestFrom(3);
      wc.takeTowMessages();
      int dyAll = 0;
      for (int i = 0; i < 1500 && !wc.towAttached(); ++i) {
        wc.setRemoteSubs({tw});
        wc.update(0.02f);
        for (const auto& l : wc.takeProxyLifts()) dyAll += l.station == 3 ? l.dy : 0;
      }
      wc.setRemoteSubs({tw});
      const float base = wc.remoteSubs()[0].pos.y;  // setRemoteSubs puts an unstepped proxy above the ground
      wc.update(0.02f);
      int dy = 0;
      for (const auto& l : wc.takeProxyLifts()) dy += l.station == 3 ? l.dy : 0;
      towLift = wc.towAttached() && dy > 0 && dyAll >= 0 &&
                std::fabs(wc.remoteSubs()[0].pos.y - (base + float(dy))) < 1.0f;
      RemoteSubs rs;
      RemoteReport rr;
      rr.station = 3;
      rr.netTime = 1;
      rr.pos = {0, 1000, 0};
      rs.report(rr, 0);
      rs.update(100, RemoteSubs::kDropMs, [](const RemoteReport&, const Vec3& p) { return p; });
      rs.lift(3, 250);
      rs.update(200, RemoteSubs::kDropMs, [](const RemoteReport&, const Vec3& p) { return p; });
      const bool kept = std::fabs(rs.views()[0].pos.y - 1250) < 0.5f;
      rr.netTime = 2;
      rs.report(rr, 300);
      rs.update(300, RemoteSubs::kDropMs, [](const RemoteReport&, const Vec3& p) { return p; });
      liftStays = kept && std::fabs(rs.views()[0].pos.y - 1000) < 0.5f;
      wc.towReleaseFrom(3);
      const RemoteReport after = wc.ownReport();
      releaseAngles = wc.towedBy() == 0 && std::fabs(after.pitch - 0.1f) < 0.01f && std::fabs(after.roll + 0.2f) < 0.01f;
    }
    const bool client = codec && asked && accepted && answered && hooked && redirect && noDock && released &&
                        throttleOff && timeout && CK(towLift) && CK(liftStays) && CK(releaseAngles);
    // server: the pairs with the client's rules
    bool net = false, noKingpin = false, relayed = false, paired = false, seenTowed = false, farOff = false,
         pause = false, unasked = false, stripped = false;
    std::string err;
    if (initNetworking(&err)) {
      Config cfg;
      cfg.checkJumps = cfg.checkStartPlace = false;  // the tests move the SARACs with the jump bit
      cfg.checkMoves = false;  // and place them freely (the movement check has its own tests)
      auto db = sarac::db::open("sqlite::memory:");
      std::unique_ptr<Transport> stp;
      std::unique_ptr<Server> srv;
      bool up = false;
      for (int k = 0; k < 32 && !up; ++k) {
        cfg.port = static_cast<uint16_t>(30000 + (sysPid() % 600) * 16 + 8 + k);
        cfg.gameDir = vfs->gameDir().string();
        stp = createTransport();
        srv = std::make_unique<Server>(cfg, *db, *stp);
        up = srv->start(1000000, nullptr);
      }
      if (up) {
        std::vector<std::unique_ptr<Transport>> ts2;
        std::vector<std::unique_ptr<Client>> cl;
        std::vector<std::vector<std::vector<uint8_t>>> inbox(2);
        int64_t now = 0;
        auto pump = [&](auto done, int limit) {
          for (int i = 0; i < limit && !done(); ++i) {
            now += 1;
            srv->tick(now, 1000000);
            for (size_t k = 0; k < cl.size(); ++k) {
              cl[k]->tick(now);
              for (auto& m : cl[k]->takeInbox()) inbox[k].push_back(std::move(m));
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
          }
          return done();
        };
        auto find = [&](size_t k, MsgType t) -> std::optional<std::vector<uint8_t>> {
          for (auto it = inbox[k].rbegin(); it != inbox[k].rend(); ++it)
            if (peekType(*it) == t) return *it;
          return std::nullopt;
        };
        const char* names[] = {"Ada", "Bob"};
        for (int i = 0; i < 2; ++i) {
          ts2.push_back(createTransport());
          cl.push_back(std::make_unique<Client>(*ts2.back()));
          cl.back()->start("127.0.0.1:" + std::to_string(cfg.port), names[i], uint8_t(cfg.gameMode));
        }
        Client &A = *cl[0], &B = *cl[1];
        net = pump([&] { return A.state() == Client::State::Online && B.state() == Client::State::Online; }, 3000);
        const uint16_t sa = A.welcome().station, sb = B.welcome().station;
        if (net) {
          SubState as, bs;
          as.pos[0] = 500000;
          as.pos[1] = 2000;
          bs.pos[0] = 500000;
          bs.pos[1] = 800;
          A.setOwnState(as);
          B.setOwnState(bs);
          pump([&] { return srv->station(sa)->hasState && srv->station(sb)->hasState; }, 3000);
          // no kingpin out (FUN_004c3190): refused, answered with 0xA9 at once
          A.send(encode(TowRequest{sb}), Delivery::Reliable);
          noKingpin = pump([&] { return find(0, MsgType::TowAnswer).has_value(); }, 2000) &&
                      !decodeTowAnswer(*find(0, MsgType::TowAnswer))->accept && srv->refusedTows() == 1 &&
                      !find(1, MsgType::TowRequest);
          as.kingpin = KingpinEntry{1, sb, -1, 1000, {0, 0, 1024}, {1024, 0, 0}};
          A.setOwnState(as);
          pump([&] { return srv->station(sa)->state.kingpin.has_value(); }, 2000);
          inbox[0].clear();
          A.send(encode(TowRequest{sb}), Delivery::Reliable);
          relayed = pump([&] { return find(1, MsgType::TowRequest).has_value(); }, 2000) &&
                    decodeTowRequest(*find(1, MsgType::TowRequest))->station == sa;
          B.send(encode(TowAnswer{sa, true}), Delivery::Reliable);
          paired = pump([&] { return find(0, MsgType::TowAnswer).has_value(); }, 2000) &&
                   decodeTowAnswer(*find(0, MsgType::TowAnswer))->accept && srv->station(sa)->towing == sb &&
                   srv->station(sb)->towedBy == sa;
          bs.towedBy = sa;
          bs.pos[1] = 1600;
          B.setOwnState(bs);
          seenTowed = pump([&] {
            auto o = A.others().find(sb);
            return o != A.others().end() && o->second.state.towedBy == sa;
          }, 3000);
          // A223: the pair moves at most at the towing speed (FUN_004bc190: v / 4)
          seenTowed = CK(seenTowed) && CK(srv->moveLimit(*srv->station(sa)) == cfg.maxSpeedCmPerS / 4) &&
                      CK(srv->moveLimit(*srv->station(sb)) == cfg.maxSpeedCmPerS / 4);
          // out of the cable's reach: the pair ends, B gets 0x2D from A
          inbox[1].clear();
          bs.pos[0] = 520000;
          bs.flags = SubState::Teleported;
          B.setOwnState(bs);
          farOff = pump([&] { return find(1, MsgType::TowRelease).has_value(); }, 3000) &&
                   decodeTowRelease(*find(1, MsgType::TowRelease))->station == sa && srv->station(sa)->towing == 0 &&
                   srv->station(sb)->towedBy == 0 && srv->moveLimit(*srv->station(sb)) == cfg.maxSpeedCmPerS;
          // A unhooks (0x2D to the others), a new request within 4000 ms is refused
          bs.pos[0] = 500000;
          bs.towedBy = 0;
          B.setOwnState(bs);
          pump([&] { return srv->station(sb)->state.pos[0] == 500000; }, 2000);
          inbox[0].clear();
          inbox[1].clear();
          const int refused0 = srv->refusedTows();
          A.send(encode(TowRelease{sb}), Delivery::Reliable);
          pump([&] { return find(1, MsgType::TowRelease).has_value(); }, 2000);
          A.send(encode(TowRequest{sb}), Delivery::Reliable);
          pause = pump([&] { return find(0, MsgType::TowAnswer).has_value(); }, 2000) &&
                  !decodeTowAnswer(*find(0, MsgType::TowAnswer))->accept && srv->refusedTows() == refused0 + 1;
          // an answer nobody asked for: refused, B unhooked again
          inbox[1].clear();
          B.send(encode(TowAnswer{sa, true}), Delivery::Reliable);
          unasked = pump([&] { return find(1, MsgType::TowRelease).has_value(); }, 2000) &&
                    srv->refusedTows() == refused0 + 2 && srv->station(sa)->towing == 0;
          // "towed by" without a pair is removed
          const int corr0 = srv->correctedStates();
          bs.towedBy = sa;
          bs.flags = 0;
          bs.pos[1] = 900;
          B.setOwnState(bs);
          stripped = pump([&] { return srv->correctedStates() > corr0 && srv->station(sb)->state.pos[1] == 900; },
                          3000) &&
                     srv->station(sb)->state.towedBy == 0;
          A.leave();
          B.leave();
          pump([] { return false; }, 50);
        }
      }
    }
    netTowOk = client && CK(net) && CK(noKingpin) && CK(relayed) && CK(paired) && CK(seenTowed) && CK(farOff) &&
               CK(pause) && CK(unasked) && CK(stripped);
    std::printf("netTow: hooked after %d ticks, tower vmax %d of %d, %s\n", ticks, v0, vFull, netTowOk ? "ok" : "FAIL");
  }
  // stepInfo entries of the own weapons, copies of foreign weapons, 0x0F, codec; friend tag of a
  // Smart mine from the time it was laid
  if (section({"netWeapons"})) {
    using namespace sarac::net;
    SubState st;
    st.weapons = {{1, 1, {1, 2, 3}, 100, -200, 3000, 6000}, {0x0F, 63, {4, 5, 6}, 0, 0, 0, 0}};
    auto sd = decodeSubState(encode(st));
    SubState badT = st, badI = st;
    // 13 well-formed entries (encode itself stops at 12): count byte patched, one more 22-byte entry appended
    SubState twelve;
    twelve.weapons.assign(12, st.weapons[0]);
    std::vector<uint8_t> many = encode(twelve);
    const size_t countAt = encode(SubState{}).size() - 1;
    many[countAt] = 13;
    const std::vector<uint8_t> last(many.end() - 22, many.end());
    many.insert(many.end(), last.begin(), last.end());
    badT.weapons[0].type = 4;
    badI.weapons[0].id = 64;
    Sightings sg{{{3, st}}};
    auto sgd = decodeSightings(encode(sg));
    auto we = decodeWeaponEnded(encode(WeaponEnded{9, 3, 7, {10, -20, 30}}));
    const bool codec = CK(sd && *sd == st) && CK(!decodeSubState(many)) && CK(!decodeSubState(encode(badT))) &&
                       CK(!decodeSubState(encode(badI))) && CK(sgd && sgd->subs[0].state == st) && CK(we && we->station == 9 &&
                       we->pos[1] == -20) && CK(!decodeWeaponEnded(encode(WeaponEnded{0, 3, 0, {}}))) &&
                       CK(!decodeWeaponEnded(encode(WeaponEnded{0, 0x80, 1, {}})));
    // direction through the bridge (yaw / pitch packed)
    WeaponStep ws{2, 9, {100, 200, 300}, Vec3{0.6f, 0.0f, 0.8f}, 2500, 9000};
    const WeaponStep back = toStep(toEntry(ws));
    const bool bridge = back.type == 2 && back.id == 9 && std::fabs(back.dir.x - 0.6f) < 1e-3f &&
                        std::fabs(back.dir.z - 0.8f) < 1e-3f && back.speed == 2500 && back.maxSpeed == 9000;

    World w(*vfs);
    FrontEnd fa(*vfs);
    fa.newPlayer();
    fa.installStartTanks();
    w.setCargo(&fa.player.cargo);
    w.setPlayer(&fa.player);
    w.setShip(&fa.player.ship);
    w.setPose(300.5f, 300.5f, 1500, 0, 0);
    w.update(0.02f);
    const Vec3 me = w.ownReport().pos;
    // own torpedo: one stepInfo entry with running number, 0x0F when it ends
    w.debugFireTorpedo(me + Vec3{0, 0, 2000}, {0, 0, 1}, 10);
    const RemoteReport rep = w.ownReport();
    const bool own = rep.weapons.size() == 1 && rep.weapons[0].type == 1 && rep.weapons[0].id >= 1 &&
                     rep.weapons[0].speed == 3000;
    const uint8_t firedId = own ? rep.weapons[0].id : 0;
    std::vector<WeaponGone> gone;
    for (int k = 0; k < 1000 && gone.empty(); ++k) {
      w.update(0.02f);
      gone = w.takeWeaponsGone();
    }
    const bool end = gone.size() == 1 && gone[0].id == firedId && gone[0].type == 1 && w.ownReport().weapons.empty();
    // copies: created from a report, caught up by its age, moved on, hidden at the own SARAC, removed when missing
    const Vec3 far = me + Vec3{20000, 0, 0};
    World::RemoteWeapons r1{7, 1000, 100, {{1, 4, far, {0, 0, 1}, 3000, 6000}}};
    w.syncRemoteWeapons({r1});
    const auto& cp = w.weaponCopies();
    const bool made = cp.size() == 1 && cp[0].station == 7 && cp[0].pos.z > far.z + 200 && cp[0].pos.z < far.z + 400 &&
                      !cp[0].hidden;
    const float z1 = made ? cp[0].pos.z : 0;
    w.update(0.1f);
    const bool moves = cp.size() == 1 && cp[0].pos.z > z1 + 200 && cp[0].speed > 3000;
    World::RemoteWeapons old = r1;
    old.netTime = 500;
    old.steps[0].pos = far + Vec3{0, 0, 50000};
    w.syncRemoteWeapons({old});  // older report: ignored
    const bool ignoreOld = cp.size() == 1 && cp[0].pos.z < far.z + 2000;
    World::RemoteWeapons r2{7, 2000, 0, {{1, 4, me, {0, 0, 1}, 0, 0}}};
    w.syncRemoteWeapons({r2});
    w.update(0.02f);
    const bool hides = cp.size() == 1 && cp[0].hidden;
    World::RemoteWeapons r3{7, 3000, 0, {{0x0E, 5, far, {1, 0, 0}, 1000, 2000}}};
    w.syncRemoteWeapons({r3});
    // A215: the torpedo copy missing from the newer report keeps flying (FUN_004a28a0 removes none)
    const bool replaced = cp.size() == 2 && cp[0].type == 1 && cp[1].type == 0x0E && cp[1].id == 5 && !cp[1].hidden;
    w.remoteWeaponEnded(7, 1, 4, far);
    w.remoteWeaponEnded(7, 0x0E, 5, far);
    const bool exploded = cp.empty();
    w.syncRemoteWeapons({r3});
    World::RemoteWeapons r4{7, 4000, 0, {{0x0E, 5, far, {1, 0, 0}, 1000, 2000}}};
    w.syncRemoteWeapons({r4});
    const bool kept = cp.size() == 1;
    // A215: an owner who only stops reporting keeps his copies (no 0x01); ownerLeft ends them
    w.syncRemoteWeapons({});
    const bool silentKept = cp.size() == 1;
    w.ownerLeft(7);
    const bool dropped = silentKept && cp.empty();
    // A215: FUN_0054a240 hides a copy at any object but the owner's proxy, not at the ground; a copy without
    // entries for kCopyLostMs ends; the shock launcher reports 0x13 (FUN_00555ee0); harpoon / package +40 per tick
    bool proxies = false, ground = false, lost = false, shockType = false, steps = false;
    {
      World x(*vfs);
      x.setPose(300.5f, 300.5f, 1500, 0, 0);
      x.update(0.02f);
      const Vec3 o = x.ownReport().pos;
      RemoteSubs::View ow, ot;
      ow.station = 7;
      ow.pos = o + Vec3{20000, 0, 0};
      ow.fresh = true;
      ot = ow;
      ot.station = 8;
      ot.pos = o + Vec3{-20000, 0, 0};
      x.setRemoteSubs({ow, ot});
      const Vec3 po = x.remoteSubs()[0].pos, pt = x.remoteSubs()[1].pos;
      x.syncRemoteWeapons({{7, 1000, 0, {{1, 1, po, {0, 0, 1}, 0, 0}, {1, 2, pt, {0, 0, 1}, 0, 0},
                                         {1, 3, o + Vec3{0, -400000, 30000}, {0, 0, 1}, 0, 0}}}});
      x.update(0.02f);
      const auto& xc = x.weaponCopies();
      proxies = xc.size() == 3 && !xc[0].hidden && xc[1].hidden;
      ground = xc.size() == 3 && !xc[2].hidden;
      x.syncRemoteWeapons({{7, 2000, 0, {{1, 1, po, {0, 0, 1}, 0, 0}}}, {8, 2000, 0, {}}});
      const bool still = xc.size() == 3;
      x.debugAdvanceClock(World::kCopyLostMs + 100);
      x.syncRemoteWeapons({{7, 3000, 0, {}}, {8, 3000, 0, {}}});
      lost = still && xc.empty();
      shockType = World::launcherNetType(2) == 0x13 && World::launcherNetType(0) == 1 && World::launcherNetType(4) == 2 &&
                  World::launcherNetType(6) == 3 && inv::launcherAmmoFor(0x13) == 2 && inv::launcherAmmoFor(1) < 0 &&
                  inv::launcherAmmoFor(0x0F) == 14;
      x.syncRemoteWeapons({{7, 4000, 0, {{3, 9, o + Vec3{0, 0, 60000}, {0, 0, 1}, 1000, 3000},
                                         {2, 10, o + Vec3{0, 0, -60000}, {0, 0, 1}, 1000, 3000}}}});
      x.update(0.02f);
      steps = xc.size() == 2 && xc[0].speed == 1040 && xc[1].speed == 1010;
    }
    // the kingpin (entry 0xFF) - own entry, codec, copy at the owner (distance grows), tow target, removed
    bool kpOwn = false, kpCodec = false, kpCopy = false, kpTarget = false, kpGone = false;
    {
      World w(*vfs);
      FrontEnd fa(*vfs);
      fa.newPlayer();
      fa.installStartTanks();
      w.setCargo(&fa.player.cargo);
      w.setPlayer(&fa.player);
      w.setShip(&fa.player.ship);
      w.setPose(300.5f, 300.5f, 1500, 0.4f, 0);
      w.setView(World::View::Cockpit);
      w.update(0.02f);
      w.toggleWinch();
      std::vector<uint16_t> fb(640 * 480, 0);
      w.setMouse(400, 300);
      w.draw(fb.data());
      w.beamClick();
      w.draw(fb.data());
      for (int i = 0; i < 10; ++i) w.update(0.02f);
      const RemoteReport own = w.ownReport();
      kpOwn = own.kingpin && own.kingpin->id >= 1 && own.kingpin->dist > 200 && own.kingpin->speed > 0;
      // codec: the rows survive; an id 0 or a speed beyond 1000 is refused
      SubState st = toSubState(own);
      auto back = decodeSubState(encode(st));
      kpCodec = kpOwn && back && back->kingpin && *back->kingpin == *st.kingpin;
      SubState bad = st;
      bad.kingpin->id = 0;
      kpCodec = kpCodec && !decodeSubState(encode(bad));
      bad.kingpin->id = 5;
      bad.kingpin->speed = 1001;
      kpCodec = kpCodec && !decodeSubState(encode(bad));
      // receiver: up = fwd x side (the sender's up row), position = owner - up * distance
      World r(*vfs);
      r.setPose(300.5f, 300.5f, 1500, 0, 0);
      r.update(0.02f);
      RemoteSubs::View v;
      v.station = 7;
      v.pos = r.ownReport().pos + Vec3{3000, 0, 0};
      v.fresh = true;
      r.setRemoteSubs({v});
      const KingpinStep ks = *toReport(7, *back).kingpin;
      r.syncRemoteWeapons({{7, 1000, 0, {}, ks}});
      bool upOk = false;
      if (r.kingpinCopies().size() == 1) {
        const auto& c = r.kingpinCopies()[0];
        const int* ownUp = w.debugKingpinUp();
        upOk = std::abs(c.up[0] - ownUp[0]) <= 2 && std::abs(c.up[1] - ownUp[1]) <= 2 && std::abs(c.up[2] - ownUp[2]) <= 2;
        const Vec3 d = c.pos - (v.pos - Vec3{float(c.up[0]), float(c.up[1]), float(c.up[2])} * (float(ks.dist) / 1024));
        kpCopy = upOk && c.shown && std::abs(d.x) + std::abs(d.y) + std::abs(d.z) < 6 && c.dist == ks.dist;
      }
      const int d0 = kpCopy ? r.kingpinCopies()[0].dist : 0;
      for (int i = 0; i < 25; ++i) r.update(0.02f);
      kpCopy = kpCopy && r.kingpinCopies()[0].dist > d0;
      // tow target: station 9 -> the kingpin sits on top of it, the cable reaches the owner
      RemoteSubs::View t = v;
      t.station = 9;
      t.pos = v.pos + Vec3{0, -2000, 1500};
      r.setRemoteSubs({v, t});
      KingpinStep towed = ks;
      towed.target = 9;
      towed.speed = 0;
      r.syncRemoteWeapons({{7, 2000, 0, {}, towed}, {9, 2000, 0, {}, std::nullopt}});
      if (r.kingpinCopies().size() == 1) {
        const auto& c = r.kingpinCopies()[0];
        const Vec3 o = r.remoteSubs()[0].pos - c.pos;  // owner view as clamped
        const float len = std::sqrt(o.x * o.x + o.y * o.y + o.z * o.z);
        const Vec3 tp = r.remoteSubs()[1].pos;  // the view as clamped (lifted above the ground)
        kpTarget = c.pos.y > tp.y && std::abs(c.pos.x - tp.x) < 5 && std::abs(c.dist - int(len)) <= 1 &&
                   std::abs(c.up[1] - int(std::lround(o.y * 1024 / len))) <= 2;  // towards the owner (target may be lifted)
      }
      r.syncRemoteWeapons({{7, 3000, 0, {}, std::nullopt}});
      kpGone = r.kingpinCopies().empty();
    }
    // A215: bubbles of a torpedo copy every 100 ms (FUN_00529840), the package copy at the owner's front
    // point at its own distance (FUN_0052a140) and gone without the owner's proxy, the torpedo copies of an owner who
    // left explode (0x01 FUN_004a33c0), not when only cleared; the ten box points hide a copy whose nose touches
    bool bubbles = false, pkgAt = false, pkgGone = false, goneBoom = false, boxPts = false;
    {
      World x(*vfs);
      x.setPose(300.5f, 300.5f, 1500, 0, 0);
      x.update(0.02f);
      const Vec3 o = x.ownReport().pos;
      RemoteSubs::View ow;
      ow.station = 7;
      ow.pos = o + Vec3{30000, 0, 0};
      ow.fresh = true;
      x.setRemoteSubs({ow});
      const Vec3 po = x.remoteSubs()[0].pos;
      x.syncRemoteWeapons({{7, 1000, 0, {{1, 1, o + Vec3{0, 0, 40000}, {0, 0, 1}, 3000, 6000},
                                         {0x0E, 2, o + Vec3{-30000, 0, 0}, {1, 0, 0}, 1000, 2000}}}});
      const int b0 = x.copyBubbles();
      for (int k = 0; k < 10; ++k) x.update(0.02f);
      const auto& xc = x.weaponCopies();
      bubbles = x.copyBubbles() - b0 >= 1 && x.copyBubbles() - b0 <= 2;
      // n ticks: speed 0 + 40 n (FUN_0052a0e0 starts at 0, the reported 1000 does not count), distance sum
      // of speed * 20 / 1000; yaw 0: forward (0,0,1), up (0,1,0)
      if (xc.size() == 2 && xc[1].type == 0x0E) {
        const auto& p = xc[1];
        const int n = p.speed / 40;
        int dist = 0;
        for (int k = 1; k <= n; ++k) dist += 40 * k * 20 / 1000;
        pkgAt = n >= 9 && p.maxSpeed == World::kPackageCopyMaxSpeed && p.pkgDist == dist && std::fabs(p.pos.x - (int(po.x) + dist)) <= 1 &&
                std::fabs(p.pos.y - (int(po.y) - 100)) <= 1 && std::fabs(p.pos.z - (int(po.z) + 500)) <= 1;
        const int v0 = p.speed;
        x.syncRemoteWeapons({{7, 1001, 0, {{0x0E, 2, o, {1, 0, 0}, 1900, 6000}}}});
        pkgAt = pkgAt && xc.size() == 2 && xc[1].speed == v0 && xc[1].maxSpeed == World::kPackageCopyMaxSpeed;
      }
      x.setRemoteSubs({});
      x.update(0.02f);
      pkgGone = xc.size() == 1 && xc[0].type == 1;
      const int e0 = x.copyExplosions();
      x.clearRemoteWeapons();
      const bool quiet = xc.empty() && x.copyExplosions() == e0;
      x.syncRemoteWeapons({{7, 2000, 0, {{0x13, 3, o + Vec3{0, 0, 40000}, {0, 0, 1}, 3000, 6000},
                                         {3, 4, o + Vec3{0, 0, 45000}, {0, 0, 1}, 3000, 6000}}}});
      x.ownerLeft(7);
      goneBoom = quiet && xc.empty() && x.copyExplosions() == e0 + 1;
      // box points: the first distance in front of the own SARAC at which the copy is hidden has its centre outside
      // the SARAC's box (the nose +0xC8 reaches in)
      int64_t nt = 3000;
      for (int d = 3000; d > 0 && !boxPts; d -= 10) {
        const Vec3 at = x.subPos() + Vec3{0, 0, float(-d)};
        x.syncRemoteWeapons({{7, nt++, 0, {{1, 5, at, {0, 0, 1}, 0, 0}}}});
        x.update(0.02f);
        if (xc.size() == 1 && xc[0].hidden) {
          boxPts = !x.sub().insideBox(xc[0].pos);
          break;
        }
      }
    }
    // A215: the side row of an entry travels as its roll (v44) and the copy takes it; the own torpedo ends
    // at a foreign SARAC with its nose (ten box points, the centre still outside); the unguided harpoon (FUN_005231f0)
    // speeds up by 40 per tick and ends at the SARAC without a hit (only animals take one)
    bool rollCodec = false, copyRoll = false, ownBox = false, harpoonPlain = false;
    {
      Vec3 sd, up;
      World::rowsFromRoll({0.6f, 0.0f, 0.8f}, 0.5f, sd, up);
      const float back = World::rollOfRows({0.6f, 0.0f, 0.8f}, sd);
      SubState st;
      st.weapons.push_back(toEntry(WeaponStep{1, 3, {100, 200, 300}, {0.6f, 0.0f, 0.8f}, 3000, 6000, 0.5f}));
      const auto dec = decodeSubState(encode(st));
      rollCodec = std::fabs(back - 0.5f) < 1e-4f && std::fabs(sd.y - std::sin(0.5f)) < 1e-3f && dec &&
                  dec->weapons.size() == 1 && dec->weapons[0] == st.weapons[0] &&
                  std::fabs(toStep(dec->weapons[0]).roll - 0.5f) < 1e-3f;
      World y(*vfs);
      y.setPose(300.5f, 300.5f, 1500, 0, 0);
      y.update(0.02f);
      const Vec3 o = y.ownReport().pos;
      RemoteSubs::View pv;
      pv.station = 7;
      pv.pos = o + Vec3{0, 0, 9000};
      pv.fresh = true;
      y.setRemoteSubs({pv});
      const Vec3 pp = y.remoteSubs()[0].pos;
      y.syncRemoteWeapons({{7, 1000, 0, {{1, 1, o + Vec3{20000, 0, 0}, {0, 0, 1}, 0, 0, 0.7f}}}});
      copyRoll = y.weaponCopies().size() == 1 && std::fabs(y.weaponCopies()[0].roll - 0.7f) < 1e-6f;
      y.clearRemoteWeapons();
      y.takeRemoteHits();
      y.takeWeaponsGone();
      y.debugFireTorpedo(pp + Vec3{0, 0, -5000}, {0, 0, 1}, 10);
      std::vector<WeaponGone> gone;
      for (int k = 0; k < 200 && gone.empty(); ++k) {
        y.update(0.02f);
        gone = y.takeWeaponsGone();
      }
      const auto hits = y.takeRemoteHits();
      ownBox = gone.size() == 1 && !hits.empty() && hits[0].station == 7 && y.debugRemoteHitBy(gone[0].pos) < 0;
      const int h0 = y.harpoonEnds();
      y.debugFireTorpedo(pp + Vec3{0, 0, -5000}, {0, 0, 1}, 10, 3);
      y.update(0.02f);
      const RemoteReport hr = y.ownReport();
      const bool faster = hr.weapons.size() == 1 && hr.weapons[0].type == 3 && hr.weapons[0].speed == 3040;
      gone.clear();
      for (int k = 0; k < 200 && gone.empty(); ++k) {
        y.update(0.02f);
        gone = y.takeWeaponsGone();
      }
      harpoonPlain = CK(faster) && CK(gone.size() == 1) && CK(gone[0].type == 3) && CK(y.harpoonEnds() == h0 + 1) &&
                     CK(y.takeRemoteHits().empty());
    }
    // A215: the shock torpedo hits with damage type 0x13 (+0x20C) and drains that much energy at the target
    // (Player_TakeDamage FUN_004bf7b0 case 0x13); type 1 takes none
    bool shockDrain = false;
    {
      auto power = [&] {
        int sum = 0;
        for (int sl = 0; sl < 64; ++sl)
          if (const auto* t = fa.player.ship.tank(sl); t && t->kind == 1) sum += t->fill;
        return sum;
      };
      const int p0 = power();
      w.debugDamageShip(5, 0, 1);
      const int p1 = power();
      w.debugDamageShip(5, 0, 0x13);
      const int p2 = power();
      shockDrain = p0 >= 10 && p1 == p0 && p2 == p1 - 5;
    }
    netWeaponsOk = CK(kpOwn) && CK(kpCodec) && CK(kpCopy) && CK(kpTarget) && CK(kpGone) && CK(codec) && CK(bridge) && CK(own) && CK(end) && CK(made) && CK(moves) && CK(ignoreOld) &&
                   CK(hides) && CK(replaced) && CK(exploded) && CK(kept) && CK(dropped) && CK(proxies) && CK(ground) &&
                   CK(lost) && CK(shockType) && CK(steps) && CK(bubbles) && CK(pkgAt) && CK(pkgGone) && CK(goneBoom) &&
                   CK(boxPts) && CK(shockDrain) && CK(rollCodec) && CK(copyRoll) && CK(ownBox) && CK(harpoonPlain);
    std::printf("netWeapons: codec/bridge, own step/0x0F, copies made/moved/hidden/ended/dropped %s\n",
                netWeaponsOk ? "ok" : "FAIL");
  }
  // the client's online session (online/session.h, the same code as the program): login from NET_ENT.DLG, joining a
  // city, the first exit from the home city with the server's jump check (F30) and one gate request per exit (F32),
  // docking again (0x01 exit code 3)
  if (section({"onlineSession"})) {
    constexpr int kCity = 3;  // SEL_CITY with two gates: the server's choice matters (I23)
    using namespace sarac::net;
    using namespace sarac::server;
    std::string err;
    bool login = false, joined = false, exitOnce = false, accepted = false, docked = false;
    if (initNetworking(&err)) {
      {
        Config cfg;  // the full game with the jump and movement checks of a real server
        cfg.gameDir = vfs->gameDir().string();
        auto db = sarac::db::open("sqlite::memory:");
        std::unique_ptr<Transport> stp;
        std::unique_ptr<Server> srv;
        bool up = false;
        for (int k = 0; k < 32 && !up; ++k) {
          cfg.port = static_cast<uint16_t>(30000 + (sysPid() % 600) * 16 + k);
          stp = createTransport();
          srv = std::make_unique<Server>(cfg, *db, *stp);
          up = srv->start(1000000, k == 31 ? &err : nullptr);
        }
        if (CK(up)) {
          int64_t now = 0;
          FrontEnd fe(*vfs);
          std::unique_ptr<World> world;
          OnlineSession::Hooks hooks;
          hooks.now = [&] { return now; };
          OnlineSession net(fe, world, hooks);
          auto pump = [&](auto done, int limit) {
            for (int i = 0; i < limit && !done(); ++i) {
              ++now;
              srv->tick(now, 1000000);
              if (fe.takeNetRequest()) net.start();
              if (net.active()) net.frame();
              std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            return done();
          };
          fe.netAddress = "127.0.0.1:" + std::to_string(cfg.port);
          fe.playerName = "Ada";
          fe.mode = GameMode::Full;
          fe.jumpTo(FrontEnd::State::NetEnter);
          login = CK(pump([&] { return net.entered(); }, 8000)) && CK(net.online()) && CK(fe.online) &&
                  CK(fe.state() != FrontEnd::State::NetEnter) && CK(fe.mode == GameMode::Full);
          const Server::Session* ada = net.client() ? srv->station(net.client()->welcome().station) : nullptr;
          if (login && CK(ada != nullptr)) {
            // a new agent joins SEL_CITY 3 (the city with two gates): 0x01 cause "join city" from the front end's list
            fe.newPlayer();
            fe.homeCity = 1;
            fe.cityJoins.push_back(kCity);
            joined = CK(pump([&] { return ada->player.city == kCity; }, 3000));
            world = std::make_unique<World>(*vfs);
            world->setCargo(&fe.player.cargo);
            world->setPlayer(&fe.player);
            world->setShip(&fe.player.ship);
            world->setShipClass(fe.player.shipClass);
            world->setHomeCity(fe.cityNameBySel(1), 1);
            int janus = -1;
            for (int c = 0; c < 6 && janus < 0; ++c) {
              fe.enterCity(c);
              if (fe.currentCitySel() == kCity) janus = c;
            }
            fe.enterCity(janus);
            for (int k = 0; k < 4 && fe.state() != FrontEnd::State::World; ++k) {
              fe.tryLeaveCity();
              if (fe.questionOpen()) fe.answerQuestion(true);
            }
            const bool leaving = CK(fe.leaveCityRequested) && CK(fe.state() == FrontEnd::State::World);
            // the program's frame: frame, then the city exit
            const int64_t t0 = now;
            bool undocked = false;
            pump([&] {
              if (!undocked) undocked = net.leaveCity() == OnlineSession::CityExit::Undocked;
              return undocked;
            }, 6000);
            exitOnce = leaving && CK(undocked) && CK(net.cityRequests() == 1) &&
                       CK(now - t0 < int64_t(OnlineSession::kCityLeaveWaitMs));
            // the first report is the city's gate the server chose: accepted, no correction (F30, I23)
            const Vec3 gate = world->subPos();
            // I23: the server chose the gate (start place check on) and the client left through it
            const int chosenSel = ada->exitSel;
            const int64_t chosenOff = std::abs(int64_t{ada->exitAt[0] - wrapWorld(gate.x)}) +
                                      std::abs(int64_t{ada->exitAt[2] - wrapWorld(gate.z)});
            const int starts0 = srv->refusedStarts();
            const int refused0 = ada->refused, moves0 = srv->refusedMoves(), speed0 = srv->refusedSpeed();
            pump([&] { return ada->hasState; }, 3000);
            pump([] { return false; }, 300);
            const Vec3 after = world->subPos();
            accepted = CK(ada->hasState) && CK(ada->refused == refused0) && CK(srv->refusedMoves() == moves0) &&
                       CK(srv->refusedSpeed() == speed0) && CK(std::abs(ada->state.pos[0] - wrapWorld(gate.x)) < 2) &&
                       CK(std::hypot(after.x - gate.x, after.z - gate.z) < 1.0f) && CK(srv->config().checkStartPlace) &&
                       CK(chosenSel == kCity) && CK(chosenOff < 1500) && CK(srv->refusedStarts() == starts0) &&
                       CK(ada->exitSel == 0);
            // docking again: 0x01 exit code 3 with the city
            fe.enterCity(janus);
            net.enteredCity(fe.currentCitySel());
            docked = CK(pump([&] { return ada->inCity == kCity; }, 3000));
          }
          net.shutdown();
          pump([] { return false; }, 50);
        }
        srv.reset();
      }
      shutdownNetworking();
    }
    onlineSessionOk = login && joined && exitOnce && accepted && docked;
    std::printf("onlineSession: login, join, first exit (F30/F32), dock %s\n", onlineSessionOk ? "ok" : "FAIL");
  }
  // F6 / A308: the connection breaks while playing (the server stops): NET_EX.DLG with texts 183 / 184, "Exit" leads
  // back to the login, "Spiel" connects again to the restarted server
  if (section({"netLost"})) {
    using namespace sarac::net;
    using namespace sarac::server;
    bool lost = false, back = false, again = false;
    std::string err;
    if (initNetworking(&err)) {
      {
        Config cfg;
        cfg.gameDir = vfs->gameDir().string();
        auto db = sarac::db::open("sqlite::memory:");
        std::unique_ptr<Transport> stp;
        std::unique_ptr<Server> srv;
        auto startServer = [&] {
          for (int k = 0; k < 32; ++k) {
            cfg.port = static_cast<uint16_t>(33000 + (sysPid() % 500) * 16 + k);
            stp = createTransport();
            srv = std::make_unique<Server>(cfg, *db, *stp);
            if (srv->start(1000000, k == 31 ? &err : nullptr)) return true;
          }
          return false;
        };
        if (CK(startServer())) {
          int64_t now = 0;
          FrontEnd fe(*vfs);
          std::unique_ptr<World> world;
          OnlineSession::Hooks hooks;
          hooks.now = [&] { return now; };
          OnlineSession net(fe, world, hooks);
          auto pump = [&](auto done, int limit) {
            for (int i = 0; i < limit && !done(); ++i) {
              ++now;
              if (srv) srv->tick(now, 1000000);
              if (fe.takeNetRequest()) net.start();
              if (net.active() && fe.state() == FrontEnd::State::CodeName) net.leave();  // main.cpp
              if (net.active()) net.frame();
              std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            return done();
          };
          fe.netAddress = "127.0.0.1:" + std::to_string(cfg.port);
          fe.playerName = "Ada";
          fe.mode = GameMode::Full;
          fe.jumpTo(FrontEnd::State::NetEnter);
          const bool online = CK(pump([&] { return net.entered(); }, 8000));
          if (online) {
            srv->stop(1000000);
            for (int i = 0; i < 200; ++i) {  // the transport sends the goodbye and the close before the process ends
              std::vector<Event> ev;
              stp->poll(ev);
              if (net.active()) net.frame();
              std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            srv.reset();
            stp.reset();
            lost = CK(pump([&] { return fe.state() == FrontEnd::State::NetLost; }, 8000)) && CK(net.lostCount() == 1);
            int x = 0, y = 0, w = 0, h = 0;
            if (lost && CK(fe.debugWidgetRect(2, x, y, w, h))) fe.click(x + w / 2, y + h / 2);  // "Exit"
            back = CK(fe.state() == FrontEnd::State::CodeName) && CK(pump([&] { return !net.online(); }, 100));
            if (back && CK(startServer())) {
              fe.netAddress = "127.0.0.1:" + std::to_string(cfg.port);
              fe.jumpTo(FrontEnd::State::NetEnter);
              again = CK(pump([&] { return net.entered() && net.online(); }, 8000)) && CK(net.lostCount() == 1);
            }
          }
        }
      }
      shutdownNetworking();
    }
    netLostOk = lost && back && again;
    std::printf("netLost: lost screen, back to the login, connected again %s\n", netLostOk ? "ok" : "FAIL");
  }
  // I1 / A309: the server line of CODENAME and its prompt (F2 or a click on the line)
  if (section({"serverPrompt"})) {
    constexpr int kF2 = 0x4000003B, kUp = 0x40000052, kDown = 0x40000051, kDel = 0x7F, kRet = 13, kEsc = 27, kBack = 8;
    FrontEnd fe(*vfs);
    fe.validServer = [](const std::string& a) { return sarac::net::parseAddress(a).has_value(); };
    fe.favorites = {"one.example:27100", "10.0.0.2"};
    fe.netAddress = "one.example:27100";
    fe.jumpTo(FrontEnd::State::CodeName);
    const std::string name0 = fe.playerName;
    fe.key(kF2);
    const bool opened = CK(fe.serverPrompt().active) && CK(fe.serverPrompt().text == "one.example:27100") &&
                        CK(fe.serverPrompt().fav == 0) && CK(fe.wantsTextInput());
    // typing: no spaces or control characters, the name field is not touched
    fe.key(kDown);
    fe.text("bad host");
    fe.key(kBack);
    const bool typed = CK(fe.serverPrompt().text == "badhos") && CK(fe.playerName == name0);
    fe.text("t:99999");
    fe.key(kRet);
    const bool invalid = CK(fe.serverPrompt().active) && CK(fe.serverPrompt().note == "server.invalid") &&
                         CK(!fe.takeServerChoice()) && CK(fe.netAddress == "one.example:27100");
    // a new server: taken, saved first, the arena combo shown
    fe.key(kDown);
    fe.text("new.example:2");
    fe.key(kRet);
    const auto c1 = fe.takeServerChoice();
    const bool taken = CK(!fe.serverPrompt().active) && CK(c1 && *c1 == "new.example:2") &&
                       CK(fe.netAddress == "new.example:2") && CK(fe.favorites.size() == 3) &&
                       CK(fe.favorites[0] == "new.example:2") && CK(fe.takeFavoritesChanged()) && CK(!fe.debugHidden(20));
    // Up / Down through the saved servers, Delete forgets the one shown
    fe.key(kF2);
    fe.key(kUp);
    fe.key(kUp);
    const bool stepped = CK(fe.serverPrompt().fav == 2) && CK(fe.serverPrompt().text == "10.0.0.2");
    fe.key(kUp);  // stays at the oldest
    fe.key(kDel);
    const bool forgot = CK(fe.favorites.size() == 2) && CK(fe.takeFavoritesChanged()) && CK(fe.serverPrompt().text.empty());
    // Esc: nothing changes
    fe.text("x.example");
    fe.key(kEsc);
    const bool cancelled = CK(!fe.serverPrompt().active) && CK(!fe.takeServerChoice()) && CK(fe.netAddress == "new.example:2");
    // a click on the line opens it; empty + Return = single player (the arena combo hidden again)
    fe.click(320, FrontEnd::kServerLineY + 5);
    const bool clicked = CK(fe.serverPrompt().active);
    while (!fe.serverPrompt().text.empty()) fe.key(kBack);
    fe.key(kRet);
    const auto c2 = fe.takeServerChoice();
    const bool single = CK(c2 && c2->empty()) && CK(fe.netAddress.empty()) && CK(fe.debugHidden(20)) &&
                        CK(fe.favorites.size() == 2) && CK(!fe.takeFavoritesChanged());
    // at most kMaxFavorites, the last used first
    for (int i = 0; i < 12; ++i) {
      fe.key(kF2);
      while (!fe.serverPrompt().text.empty()) fe.key(kBack);
      fe.text("h" + std::to_string(i) + ".example");
      fe.key(kRet);
    }
    const bool capped = CK(fe.favorites.size() == FrontEnd::kMaxFavorites) && CK(fe.favorites[0] == "h11.example") &&
                        CK(fe.netAddress == "h11.example");
    // the main menu's "Spiel" connects to the chosen server
    fe.jumpTo(FrontEnd::State::MainMenu);
    fe.pressButton(4);
    const bool connects = CK(fe.state() == FrontEnd::State::NetEnter) && CK(fe.takeNetRequest());
    serverPromptOk = opened && typed && invalid && taken && stepped && forgot && cancelled && clicked && single && capped &&
                     connects;
    std::printf("serverPrompt: open, type, invalid, take, saved servers, forget, cancel, click, single player, cap, "
                "connect %s\n", serverPromptOk ? "ok" : "FAIL");
  }
  if (section({"netMenu"})) {
    // multiplayer menu: NET_ENT.DLG steps with a real server; free for all accepted, a wrong game refused
    using namespace sarac::net;
    using namespace sarac::server;
    bool shown = false, ok = false, refused = false, back = false;
    std::string err;
    if (initNetworking(&err)) {
      {
        Config cfg;
        cfg.checkJumps = cfg.checkStartPlace = false;  // the tests move the SARACs with the jump bit
        cfg.checkMoves = false;  // and place them freely (the movement check has its own tests)
        cfg.gameMode = kFreeForAll;
        auto db = sarac::db::open("sqlite::memory:");
        std::unique_ptr<Transport> stp;
        std::unique_ptr<Server> srv;
        bool up = false;
        for (int k = 0; k < 32 && !up; ++k) {
          cfg.port = static_cast<uint16_t>(10000 + (sysPid() % 600) * 16 + k);
          cfg.gameDir = vfs->gameDir().string();
          stp = createTransport();
          srv = std::make_unique<Server>(cfg, *db, *stp);
          up = srv->start(1000000, nullptr);
        }
        int64_t now = 0;
        // drives FrontEnd + Client like opensarac (netStart / netFrame)
        auto session = [&](FrontEnd& fe, std::unique_ptr<Transport>& tp, std::unique_ptr<Client>& c) {
          using Step = FrontEnd::NetStep;
          if (!fe.takeNetRequest()) return false;
          tp = createTransport();
          c = std::make_unique<Client>(*tp);
          const uint8_t code = fe.mode == GameMode::FreeForAll ? 2 : fe.mode == GameMode::TeamCombat ? 1 : 10;
          if (!c->start(fe.netAddress, fe.playerName, code)) return false;
          auto st = c->state();
          for (int i = 0; i < 8000 && fe.state() == FrontEnd::State::NetEnter && !fe.netFailed(); ++i) {
            ++now;
            srv->tick(now, 1000000);
            c->tick(now);
            if (c->state() != st) {
              const auto before = st;
              st = c->state();
              if (st == Client::State::LoggingIn) fe.netProgress(Step::ConnectOk);
              if (st == Client::State::Online) fe.netProgress(Step::LoginOk);
              if (st == Client::State::Rejected) fe.netProgress(Step::LoginFailed, c->rejection().text);
              if (st == Client::State::Closed && before == Client::State::Connecting) fe.netProgress(Step::ConnectFailed);
            }
            if (st == Client::State::Online && c->gameInfo().gameMode == 2) fe.netOnline(GameMode::FreeForAll);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
          }
          return true;
        };
        if (up) {
          FrontEnd fe(*vfs);
          fe.netAddress = "127.0.0.1:" + std::to_string(cfg.port);
          fe.playerName = "Ada";
          fe.mode = GameMode::FreeForAll;
          fe.jumpTo(FrontEnd::State::NetEnter);
          shown = fe.state() == FrontEnd::State::NetEnter && fe.debugHidden(1) && fe.debugHidden(4) &&
                  !fe.debugHidden(10) && !fe.debugHidden(7);
          std::unique_ptr<Transport> tp;
          std::unique_ptr<Client> c;
          ok = session(fe, tp, c) && fe.state() == FrontEnd::State::CombatSarac && fe.mode == GameMode::FreeForAll;
          // the full game is not played on this server: login refused ("wrong game"), labels 1 and 4, back to CODENAME
          FrontEnd fb(*vfs);
          fb.netAddress = fe.netAddress;
          fb.playerName = "Bob";
          fb.mode = GameMode::Full;
          fb.jumpTo(FrontEnd::State::NetEnter);
          std::unique_ptr<Transport> tp2;
          std::unique_ptr<Client> c2;
          refused = session(fb, tp2, c2) && fb.netFailed() && !fb.debugHidden(1) && !fb.debugHidden(4) &&
                    fb.debugHidden(3) && fb.state() == FrontEnd::State::NetEnter;
          fb.key(13);  // Return
          back = fb.state() == FrontEnd::State::CodeName;
          if (c) c->leave();
          if (c2) c2->leave();
        }
        srv.reset();
      }
      shutdownNetworking();
    }
    netMenuOk = CK(shown) && CK(ok) && CK(refused) && CK(back);
    std::printf("netMenu: NET_ENT steps, online free for all, wrong game refused %s\n", netMenuOk ? "ok" : "FAIL");
  }
}
