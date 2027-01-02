// Self test: outposts online
#include "selftest/common.h"

void runNetOutposts() {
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
      TestWorld world(*vfs);
      world.setNetRefineries(true);
      if (!world.outposts().empty()) {
        std::vector<std::array<int, 4>> bx(8, {1, 0, 0, 0});
        bx[2] = {2, 40, 2, 5};
        std::vector<std::string> nm(8);
        nm[2] = "Bob";
        world.applyOutpostInfo(0, 1, bx, nm);
        const auto& p = world.outposts()[0].platforms;
        const bool info = p.size() >= 3 && p[2].box == 2 && p[2].boxDamage == 40 && p[2].ownerName == "Bob" &&
                          world.outposts()[0].home == 1 && world.outpostOwner(0) == 0;
        const bool dmg = !world.applyOutpostDamage(0, 2, 90, false) && world.outposts()[0].platforms[2].boxDamage == 90;
        const bool gone = world.applyOutpostDamage(0, 2, 0, true) && world.outposts()[0].platforms[2].box == 0 &&
                          world.outposts()[0].platforms[2].ownerName.empty();
        world.applyOutpostBox(0, 2, 1, 12, 1, 3, "Ada");
        const bool set = world.outposts()[0].platforms[2].box == 1 && world.outpostOwner(0) == 1 &&
                         world.outposts()[0].platforms[2].ownerRank == 3;
        world.outpostMission(0, 1, true);
        world.outpostMission(0, 3, true);
        const bool mis = world.outposts()[0].recapture == 1 && world.outposts()[0].conquest == 3;
        world.outpostMission(0, 3, false);
        world.outpostAlarm(0);
        world.outpostPlayer(0, 2, 4, 9);
        const bool rest = world.outposts()[0].conquest == 0 && world.outposts()[0].recapture == 1 &&
                          world.outposts()[0].platforms[2].ownerCity == 4 &&
                          world.outposts()[0].platforms[2].ownerRank == 9;
        world.outpostLaunch(0, 2, 1, true, false, {}, {});  // an echo without an own request: nothing
        const bool noLaunch = !world.outpostLaunchPending() && world.takeOutpostNet().empty();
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
      NetRig rig(2);
      auto& db = rig.db;
      auto& srv = rig.srv;
      bool up = rig.start(cfg, 31000, "opensarac_outpostreports_");
      if (up) {
        PlayerStore ps(*db);
        for (const char* n : {"Ada", "Bob"}) {
          PlayerRecord r = ps.create(n, n, cfg.gameMode, 1);
          r.city = n[0] == 'A' ? 1 : 2;
          r.inGame = false;
          ps.update(r);
          ps.updateCargo(r.index, 5000, {" ", " ", " ", " "});
        }
        auto& ts = rig.ts;
        auto& cl = rig.cl;
        auto& inbox = rig.inbox;
        auto& now = rig.now;
        auto pump = [&](auto done, int limit) { return rig.pump(done, limit); };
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
}
