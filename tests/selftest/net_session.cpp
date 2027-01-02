// Self test: the online session, connection loss, server prompts and the online menu
#include "selftest/common.h"

void runNetSession() {
  // the client's online session (online/session.h, the same code as the program): login from NET_ENT.DLG, joining a
  // city, the first exit from the home city with the server's jump check and one gate request per exit,
  // docking again (0x01 exit code 3)
  if (section({"onlineSession"})) {
    constexpr int kCity = 3;  // SEL_CITY with two gates: the server's choice matters (A307)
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
            // the first report is the city's gate the server chose: accepted, no correction (A307)
            const Vec3 gate = world->subPos();
            // A307: the server chose the gate (start place check on) and the client left through it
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
    std::printf("onlineSession: login, join, first exit (start gate, one gate request), dock %s\n", onlineSessionOk ? "ok" : "FAIL");
  }
  // fingerprint of the online session (--verbose): the message types sent at the login and at sea, and one frame with
  // every front-end queue filled and server messages put into the inbox, its messages byte for byte (time-bearing
  // ones by type and size) and what the front end took from them; compared before and after splitting
  // OnlineSession::frame, it must not change
  if (section({"sessionTrack"})) {
    constexpr int kCity = 3;
    using namespace sarac::net;
    using namespace sarac::server;
    std::string err;
    bool login = false, atSea = false, oneFrame = false;
    uint64_t loginHash = 0, seaHash = 0, frameHash = 0, stateHash = 0;
    size_t frameMessages = 0;
    auto fnv = [](uint64_t hash, const void* data, size_t size) {
      const auto* bytes = static_cast<const uint8_t*>(data);
      for (size_t i = 0; i < size; ++i) hash = (hash ^ bytes[i]) * 0x100000001b3ULL;
      return hash;
    };
    constexpr uint64_t kFnvStart = 0xcbf29ce484222325ULL;
    if (initNetworking(&err)) {
      {
        Config cfg;
        cfg.gameDir = vfs->gameDir().string();
        auto db = sarac::db::open("sqlite::memory:");
        std::unique_ptr<Transport> stp;
        std::unique_ptr<Server> srv;
        bool up = false;
        for (int k = 0; k < 32 && !up; ++k) {
          cfg.port = static_cast<uint16_t>(36000 + (sysPid() % 500) * 16 + k);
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
          std::set<int> sentTypes;
          std::vector<std::vector<uint8_t>> sent;
          auto observe = [&] {
            if (net.client() && !net.client()->sendObserver)
              net.client()->sendObserver = [&](const std::vector<uint8_t>& msg) {
                if (const auto type = peekType(msg)) sentTypes.insert(int(*type));
                sent.push_back(msg);
              };
          };
          auto pump = [&](auto done, int limit) {
            for (int i = 0; i < limit && !done(); ++i) {
              ++now;
              srv->tick(now, 1000000);
              if (fe.takeNetRequest()) net.start();
              observe();
              if (net.active()) net.frame();
              std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            return done();
          };
          auto typesHash = [&] {
            uint64_t hash = kFnvStart;
            for (int type : sentTypes) hash = fnv(hash, &type, sizeof type);
            sentTypes.clear();
            sent.clear();
            return hash;
          };
          fe.netAddress = "127.0.0.1:" + std::to_string(cfg.port);
          fe.playerName = "Ada";
          fe.mode = GameMode::Full;
          fe.jumpTo(FrontEnd::State::NetEnter);
          login = CK(pump([&] { return net.entered(); }, 8000));
          const Server::Session* ada = net.client() ? srv->station(net.client()->welcome().station) : nullptr;
          if (login && CK(ada != nullptr)) {
            fe.newPlayer();
            fe.homeCity = 1;
            fe.cityJoins.push_back(kCity);
            pump([&] { return ada->player.city == kCity; }, 3000);
            loginHash = typesHash();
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
            bool undocked = false;
            pump([&] {
              if (!undocked) undocked = net.leaveCity() == OnlineSession::CityExit::Undocked;
              return undocked;
            }, 6000);
            pump([&] { return ada->hasState; }, 3000);
            pump([] { return false; }, 300);
            atSea = CK(undocked) && CK(ada->hasState);
            seaHash = typesHash();
            // one frame: every front-end queue, server messages of many kinds
            fe.cityJoins = {2};
            FrontEnd::CityTrade trade;
            trade.city = kCity;
            trade.t.kind = 1;
            trade.t.item = 12;
            trade.t.amount = 3;
            trade.t.price = 40;
            fe.cityTrades = {trade};
            fe.refineryAccountOut = {{1, 500}};
            fe.refineryVisits = {{2, true}};
            fe.stockRequests = {3};
            fe.regulatorsOut = {{4, {1, 2, 3, 4}}};
            FrontEnd::GoodsOut goods;
            goods.refinery = 5;
            goods.op.op = 1;
            goods.op.bay = 2;
            goods.op.item = 7;
            fe.goodsOut = {goods};
            fe.queueOut = {{5, {{7, 2, 1}}}};
            fe.upgradePricesOut = {{6, {1, 2, 3, 4, 5, 6}}};
            fe.licenceOut = {{0x15, kCity}};
            FrontEnd::PurchaseOut purchase;
            purchase.kind = 1;
            purchase.city = kCity;
            purchase.slot = 2;
            purchase.items = sarac::inv::itemsOf(fe.player);
            purchase.ship = sarac::inv::shipOf(fe.player);
            purchase.credits = fe.player.credits + 1;
            purchase.shipClass = fe.player.shipClass;
            fe.purchaseOut = {purchase};
            fe.transferOut = {{100, "Bob"}};
            fe.transportCalls = {{7, 2}};
            fe.refineryActions = {{8, 1, 1}};
            fe.mailboxRequests = {9};
            fe.mailboxPosts = {{10, "hello"}};
            fe.mailboxReports = {{11, "subject", {5, 6}}};
            fe.salaryRequests = {3};
            Client& client = *net.client();
            WarFlags war;
            war.war[1][2] = 1;
            Money money;
            money.kind = 5;
            money.amount = 300;
            money.name = "Bob";
            CityInfo cityInfo;
            for (int k = 1; k <= 4; ++k) cityInfo.members[k] = 4 + k;
            TransportInfo wayTime;
            wayTime.kind = sarac::TransportInfoKind::WayTimeWanted;
            wayTime.id = 3;
            ScoreList scores;
            scores.entries.push_back({"Bob", 2, 3, 4, 5, 600});
            TeamScores teams;
            teams.team[1].kills = 7;
            KillNotice kill;
            kill.cause = 0x0E;
            kill.victim = 9;
            kill.victimName = "Bob";
            for (auto msg : {encode(RefineryAccount{1, 2, 50}), encode(war), encode(Score{1234}), encode(money),
                             encode(sarac::net::CityMission{2, 5, 0, 3, 40}), encode(cityInfo), encode(UpgradeLicence{0x0B, 0}),
                             encode(MoneyTransfer{1, 50, "Bob"}), encode(wayTime),
                             encode(ChatRelay{1, 9, "Bob", "hi"}), encode(ChatFound{9}), encode(ChatNotFound{1}),
                             encode(scores), encode(teams), encode(kill), encode(RefineryAlarm{0}),
                             encode(OutpostAlarm{0}), encode(WeaponEffect{1, 9, 0})})
              client.debugInject(std::move(msg));
            sent.clear();
            ++now;
            net.frame();
            frameHash = kFnvStart;
            for (const auto& msg : sent) {
              const auto type = peekType(msg);
              const bool timed = type && (*type == MsgType::AnimalAttack || *type == MsgType::AnimalKilled ||
                                          *type == MsgType::AnimalEvent || *type == MsgType::PoliceBoatState);
              if (timed) {
                const int typeCode = int(*type);
                const size_t size = msg.size();
                frameHash = fnv(fnv(frameHash, &typeCode, sizeof typeCode), &size, sizeof size);
              } else {
                frameHash = fnv(frameHash, msg.data(), msg.size());
              }
            }
            frameMessages = sent.size();
            const int64_t state[] = {fe.player.points, fe.player.credits, fe.licences(), fe.cityMembers[1],
                                 fe.cityMembers[2], fe.cityMembers[3], fe.cityMembers[4], int64_t(fe.cityTrades.size()),
                                 int64_t(fe.salaryRequests.size()), int64_t(fe.purchaseOut.size())};
            stateHash = fnv(kFnvStart, state, sizeof state);
            oneFrame = CK(frameMessages > 20);
          }
          net.shutdown();
          pump([] { return false; }, 50);
        }
        srv.reset();
      }
      shutdownNetworking();
    }
    sessionTrackOk = login && atSea && oneFrame;
    std::printf("sessionTrack: login %016llx, sea %016llx, one frame %zu messages %016llx, front end %016llx %s\n",
                (unsigned long long)loginHash, (unsigned long long)seaHash, frameMessages,
                (unsigned long long)frameHash, (unsigned long long)stateHash, sessionTrackOk ? "ok" : "FAIL");
  }
  // A308: the connection breaks while playing (the server stops): NET_EX.DLG with texts 183 / 184, "Exit" leads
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
  // A309: the server line of CODENAME and its prompt (F2 or a click on the line)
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
