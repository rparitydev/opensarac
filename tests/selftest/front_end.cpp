// Self test: front-end screens, city prices, missions, salary, accounts, scores
#include "selftest/common.h"

void runFrontEnd() {
  // fingerprint of the front-end screens (--verbose): every screen as it opens (enter) and after a click on each of
  // its widgets (onButton and the handlers behind it), the picture and the front end's state; compared before and
  // after splitting FrontEnd::enter / onButton, it must not change
  if (section({"frontEndTrack"})) {
    using State = FrontEnd::State;
    auto fnv = [](uint64_t hash, const void* data, size_t size) {
      const auto* bytes = static_cast<const uint8_t*>(data);
      for (size_t i = 0; i < size; ++i) hash = (hash ^ bytes[i]) * 0x100000001b3ULL;
      return hash;
    };
    FrontEnd::RefineryInfo ownRefinery;
    ownRefinery.index = 3;
    ownRefinery.name = "K";
    ownRefinery.own = true;
    ownRefinery.unitLevels = {1};
    FrontEnd::RefineryInfo foreignRefinery = ownRefinery;
    foreignRefinery.index = 4;
    foreignRefinery.own = false;
    foreignRefinery.city = "Passage";
    auto navigation = [](bool dormant, bool tooDeep, bool camera, bool teleport) {
      FrontEnd::NavInfo nav;
      nav.dormant = dormant;
      nav.tooDeep = tooDeep;
      nav.camera = camera;
      nav.newCamera = camera;
      nav.teleport = teleport;
      nav.playerX = 300000;
      nav.playerZ = 400000;
      nav.ground = [](float, float) { return -5000.0f; };
      return nav;
    };
    struct Case {
      const char* name;
      std::function<void(FrontEnd&)> open;
    };
    const std::vector<Case> cases = {
        {"intro", [](FrontEnd& fe) { fe.jumpTo(State::Intro); }},
        {"codeName", [](FrontEnd& fe) { fe.jumpTo(State::CodeName); }},
        {"mainMenu", [](FrontEnd& fe) { fe.jumpTo(State::MainMenu); }},
        {"credits", [](FrontEnd& fe) { fe.jumpTo(State::Credits); }},
        {"titles", [](FrontEnd& fe) { fe.jumpTo(State::Titles); }},
        {"selectCity", [](FrontEnd& fe) { fe.jumpTo(State::SelectCity); }},
        {"briefing", [](FrontEnd& fe) { fe.jumpTo(State::Briefing); }},
        {"city", [](FrontEnd& fe) { fe.enterCity(0); }},
        {"askPay", [](FrontEnd& fe) { fe.enterCity(1); fe.jumpTo(State::AskPay); }},
        {"askJoin", [](FrontEnd& fe) { fe.enterCity(2); fe.jumpTo(State::AskJoin); }},
        {"netEnter", [](FrontEnd& fe) { fe.jumpTo(State::NetEnter); }},
        {"netLost", [](FrontEnd& fe) { fe.jumpTo(State::NetLost); }},
        {"combatSarac", [](FrontEnd& fe) { fe.jumpTo(State::CombatSarac); }},
        {"scores", [](FrontEnd& fe) { fe.jumpTo(State::Scores); }},
        {"shop", [](FrontEnd& fe) { fe.enterCity(0); fe.openDepartment(fe.shopDialog()); }},
        {"repair", [](FrontEnd& fe) { fe.enterCity(0); fe.openDepartment(fe.repairDialog()); }},
        {"shipyard", [](FrontEnd& fe) { fe.enterCity(0); fe.openDepartment("DLG\\BUYSELL\\SARAC.DLG"); }},
        {"money", [](FrontEnd& fe) { fe.enterCity(0); fe.openDepartment("DLG\\BUYSELL\\BSMONEY.DLG"); }},
        {"agents", [](FrontEnd& fe) { fe.enterCity(0); fe.openDepartment("DLG\\CHAT\\CHAT_CIT.DLG"); }},
        {"warehouse", [](FrontEnd& fe) { fe.enterOutpost(-1, 1, 1); }},
        {"dryDock", [](FrontEnd& fe) { fe.enterOutpost(-1, 0, 1); }},
        {"cargoAtSea", [](FrontEnd& fe) { fe.jumpTo(State::World); fe.openCargoAtSea(); }},
        {"moneyAtSea", [](FrontEnd& fe) { fe.jumpTo(State::World); fe.openMoneyAtSea(); }},
        {"optionsAtSea", [](FrontEnd& fe) { fe.jumpTo(State::World); fe.openOptionsAtSea(); }},
        {"refineryHub", [&](FrontEnd& fe) { fe.enterRefinery(ownRefinery); }},
        {"refineryFactory",
         [&](FrontEnd& fe) {
           fe.enterRefinery(ownRefinery);
           fe.openRefineryScreen(RefineryScreens::Screen::Factory);
         }},
        {"refineryMap",
         [&](FrontEnd& fe) {
           fe.enterRefinery(ownRefinery);
           fe.openRefineryScreen(RefineryScreens::Screen::Map);
         }},
        {"refineryMessages",
         [&](FrontEnd& fe) {
           fe.enterRefinery(ownRefinery);
           fe.openRefineryScreen(RefineryScreens::Screen::Messages);
         }},
        {"refineryCustomer", [&](FrontEnd& fe) { fe.enterRefinery(foreignRefinery); }},
        {"refineryRemote", [](FrontEnd& fe) { fe.openRefineryRemote({3}); }},
        {"dormant", [&](FrontEnd& fe) { fe.openNavigation(navigation(true, false, false, false)); }},
        {"dormantDeep", [&](FrontEnd& fe) { fe.openNavigation(navigation(true, true, false, false)); }},
        {"camera", [&](FrontEnd& fe) { fe.openNavigation(navigation(false, false, true, false)); }},
        {"teleport", [&](FrontEnd& fe) { fe.openNavigation(navigation(false, false, false, true)); }},
        {"autopilot", [&](FrontEnd& fe) { fe.openNavigation(navigation(false, false, false, false)); }},
    };
    uint64_t enterHash = 0xcbf29ce484222325ULL, clickHash = enterHash;
    int clicks = 0, screens = 0;
    Framebuffer fb;
    auto fingerprint = [&](FrontEnd& fe, uint64_t hash) {
      fe.draw(fb);
      hash = fnv(hash, fb.px.data(), fb.px.size() * sizeof(uint16_t));
      const int64_t state[] = {int64_t(fe.state()), fe.player.credits, fe.homeCity, fe.currentCity,
                               int64_t(fe.refineryVisits.size()), int64_t(fe.stockRequests.size()),
                               int64_t(fe.mailboxRequests.size()), fe.player.shipClass};
      return fnv(hash, state, sizeof state);
    };
    for (const Case& screen : cases) {
      FrontEnd fe(*vfs);
      fe.newPlayer();
      fe.installStartTanks();
      fe.player.credits = 50000;
      screen.open(fe);
      enterHash = fnv(fingerprint(fe, enterHash), screen.name, std::strlen(screen.name));
      ++screens;
      // a point of every widget that takes clicks
      std::map<int, std::pair<int, int>> points;
      for (int y = 0; y < 480; y += 2)
        for (int x = 0; x < 640; x += 2)
          if (const int id = fe.debugHitAt(x, y); id >= 0 && !points.count(id)) points[id] = {x, y};
      for (const auto& [id, point] : points) {
        FrontEnd clicked(*vfs);
        clicked.newPlayer();
        clicked.installStartTanks();
        clicked.player.credits = 50000;
        screen.open(clicked);
        clicked.click(point.first, point.second);
        clickHash = fingerprint(clicked, fnv(clickHash, &id, sizeof id));
        ++clicks;
      }
    }
    frontEndTrackOk = CK(screens == int(cases.size())) && CK(clicks > 200);
    std::printf("frontEndTrack: %d screens %016llx, %d clicks %016llx\n", screens, (unsigned long long)enterHash,
                clicks, (unsigned long long)clickHash);
  }
  if (section({"intro"})) {  // FN2 glyphs (FUN_0048ad20): dominant colour -> text colour, other colours unchanged, 0 transparent
    auto d = vfs->read("FONTS\\ARIAL13.FN2");
    auto f = d ? decodeFont("FONTS\\ARIAL13.FN2", *d) : std::nullopt;
    std::vector<uint16_t> fb(64 * 32, 0x1234);
    int text = 0, other = 0, kept = 0;
    if (f) {
      f->draw(fb.data(), 64, 32, 0, 0, "A", 0xF800);
      for (uint16_t v : fb) { text += v == 0xF800; kept += v == 0x1234; other += v != 0xF800 && v != 0x1234; }
    }
    std::printf("fn2 colours: dominant %04x, text pixels %d, other colours %d, background kept %d\n",
                f ? f->dominant : 0, text, other, kept);
    introOk = CK(introOk) && CK(f) && CK(f->dominant != 0) && CK(text > 0) && CK(kept > 0);
  }
  // Text buttons fire on release over themselves (FUN_0055df40: press -> +0x34, release inside -> 0x1D)
  if (section({"intro"})) {
    FrontEnd fe(*vfs);
    fe.jumpTo(FrontEnd::State::MainMenu);
    int bx = -1, by = -1;
    for (int y = 0; y < 480 && bx < 0; y += 3)
      for (int x = 0; x < 640 && bx < 0; x += 3)
        if (fe.debugHitAt(x, y) == 3) { bx = x; by = y; }
    fe.pressAt(bx, by);
    const bool held = fe.state() == FrontEnd::State::MainMenu;
    fe.release(5, 5);  // released elsewhere: nothing
    const bool cancelled = fe.state() == FrontEnd::State::MainMenu;
    fe.pressAt(bx, by);
    fe.release(bx, by);
    const bool fired = fe.state() == FrontEnd::State::Options;
    std::printf("text button release: held %d cancelled %d fired %d\n", held, cancelled, fired);
    introOk = CK(introOk) && CK(bx >= 0) && CK(held) && CK(cancelled) && CK(fired);
  }
  // Message boxes: OK box FUN_004357a0 sized to the text, centred in the caller's area (refinery (26,38,410,290)),
  // OK/cancel with G_CANC 30 px right of G_OK; yes/no FUN_004351c0 centred on the screen, buttons 80 wide
  if (section({"box"})) {
    FrontEnd fe(*vfs);
    fe.showOkBox("Zeile eins\nZeile zwei");
    const auto o = fe.debugBox();
    const bool okCentred = std::abs(o[0] + o[2] / 2 - (26 + 410 / 2)) <= 1 && std::abs(o[1] + o[3] / 2 - (38 + 290 / 2)) <= 1;
    const int fh13 = (o[3] - 60 - o[7]) / 3;  // (2 * 2 - 1) lines of font height
    int answer = -1;
    fe.showOkCancel("Frage", [&](bool yes) { answer = yes; });
    const auto c = fe.debugBox();
    const bool two = c[8] == c[4] + 30 + c[6];
    fe.click(c[8] + 3, c[5] + 3);  // Abbrechen
    const bool cancelled = answer == 0 && !fe.questionOpen() && fe.okBox().empty();
    fe.showQuestion("Ja oder Nein?", [&](bool yes) { answer = yes; });
    const auto q = fe.debugBox();
    const bool qCentred = std::abs(q[0] + q[2] / 2 - 320) <= 1 && std::abs(q[1] + q[3] / 2 - 240) <= 1 && q[6] == 80 &&
                          q[8] == q[4] + 110;
    fe.click(q[4] + 3, q[5] + 3);  // Ja
    // box buttons fire on the release over the same button (FUN_0055cf80 event 2 -> 0x1D); moved away: nothing
    fe.showOkBox("x");
    const auto r = fe.debugBox();
    fe.pressAt(r[4] + 3, r[5] + 3);
    const bool heldOpen = !fe.okBox().empty();
    fe.release(r[4] - 40, r[5] - 40);
    const bool movedOpen = !fe.okBox().empty();
    fe.pressAt(r[4] + 3, r[5] + 3);
    fe.release(r[4] + 3, r[5] + 3);
    const bool releaseOk = heldOpen && movedOpen && fe.okBox().empty();
    std::printf("box release: %d\n", releaseOk);
    boxOk = CK(okCentred) && CK(fh13 > 8) && CK(two) && CK(cancelled) && CK(qCentred) && CK(answer == 1) && CK(releaseOk);
    std::printf("message boxes: ok %d,%d %dx%d (font %d) centred %d, ok/cancel %d cancelled %d, yes/no centred %d answer %d\n",
                o[0], o[1], o[2], o[3], fh13, okCentred, two, cancelled, qCentred, answer);
  }
  // F1 overview (FUN_00460c74 / FUN_00460e5b): all commands with context bits 3 + 0, grouped, paged over at most 3 pages
  if (section({"keyhelp"})) {
    FrontEnd fe(*vfs);
    Keymap km;
    km.load(*vfs);
    Ui ui(*vfs);
    Framebuffer fb;
    KeyHelp kh;
    std::set<int> shown;
    int listed = 0, pages = 0;
    for (const KeyCommand& c : km.commands()) listed += (c.context & 9) == 9;
    kh.draw(fb, ui, km, fe.catalog(), 0);
    shown.insert(kh.lastCmds.begin(), kh.lastCmds.end());
    ++pages;
    const bool first = kh.open && kh.page == 0 && !kh.lastCmds.empty() && !kh.hasPrev();
    while (kh.hasNext() && pages < 4) {
      kh.draw(fb, ui, km, fe.catalog(), 2);
      shown.insert(kh.lastCmds.begin(), kh.lastCmds.end());
      ++pages;
    }
    const bool back = pages == 1 || (kh.draw(fb, ui, km, fe.catalog(), 1), kh.hasNext() && kh.hasPrev() == (pages > 2));
    std::printf("  F1 overview: %d of %d commands on %d page(s); page down -> command %d, page up -> command %d\n",
                int(shown.size()), listed, pages, km.dispatch(0x51, 0), km.dispatch(0x49, 0));
    keyhelpOk = CK(first) && CK(int(shown.size()) == listed) && CK(back) && CK(fb.px[size_t(5 * kScreenW + 1)] != 0);
  }
  // F12 help (FUN_0047a500): topic by the situation / the dialog id, DLG\\HELP\\<topic> with the half screen
  if (section({"help"})) {
    FrontEnd fe(*vfs);
    fe.newPlayer();
    fe.installStartTanks();
    TestWorld helpWorld(*vfs);
    helpWorld.setCargo(&fe.player.cargo);
    helpWorld.setPlayer(&fe.player);
    helpWorld.setShip(&fe.player.ship);
    helpWorld.setPose(300.5f, 300.5f, 1500, 0, 0);
    helpWorld.update(0.02f);
    std::string topics;
    auto add = [&](const std::string& t) { topics += t + " "; };
    add(helpWorld.helpTopic());
    helpWorld.setCockpitMode(2);
    add(helpWorld.helpTopic());
    helpWorld.setCockpitMode(5);
    add(helpWorld.helpTopic());
    helpWorld.setCockpitMode(1);
    helpWorld.toggleBeam();
    add(helpWorld.helpTopic());
    helpWorld.toggleBeam();
    helpWorld.setView(World::View::Seraphim);
    add(helpWorld.helpTopic());
    helpWorld.setView(World::View::Photo);  // without a remote camera the view falls back to the cockpit
    add(helpWorld.view() == World::View::Photo ? helpWorld.helpTopic() : "VCAMERA");
    helpWorld.setView(World::View::External);
    add(helpWorld.helpTopic().empty() ? "-" : helpWorld.helpTopic());
    const bool world = topics == "COCKPIT CMAP CHARVEST TRBEAM SERAPHIM VCAMERA - ";
    // every topic named in FUN_0047a500 has its dialog (the radio / lobby ones are network)
    int missing = 0;
    for (const char* t : {"COCKPIT", "CMAP", "CRADIO", "CINFO", "CHARVEST", "HARPOON", "FISHING", "CLAIMREF", "TRBEAM",
                          "SERAPHIM", "DOCKINGP", "TOWING", "DORMANT", "VCAMERA", "DRYDOCK", "CSHIP", "SUPLSHOP",
                          "PURCUPGR", "CARGOBAY", "MONEY", "PLPLDOCK", "AUTOPIL", "CAMERA", "TELEPORT", "MANPLANT",
                          "REFOWNBR", "REFOWNMS", "REFOWNWH", "REFCUSTS", "REFOWN", "GABRIEL", "JANUS", "DEMETER",
                          "PASSAGE", "PIRATE1", "PIRATE2"})
      missing += !loadDialog(*vfs, std::string("DLG\\HELP\\") + t + ".DLG");
    FrontEnd fe2(*vfs);
    fe2.currentCity = 0;
    fe2.jumpTo(FrontEnd::State::City);
    const std::string city = fe2.helpTopic();
    fe2.openDepartment(fe2.repairDialog());
    const std::string dock = fe2.helpTopic();
    std::vector<uint16_t> screen(size_t(kScreenW) * kScreenH, 0xFFFF);
    const bool opened = fe2.openHelp(dock, screen) && fe2.helpOpen();
    fe2.key(13);  // Return ends it (event 0x16, key 0xD)
    const bool ret = !fe2.helpOpen();
    fe2.openHelp(dock, screen);
    fe2.key(27);
    const bool esc = !fe2.helpOpen() && !fe2.openHelp("", screen);
    std::printf("  F12: world %s| city %s, dry dock %s, missing help dialogs %d\n", topics.c_str(), city.c_str(),
                dock.c_str(), missing);
    // Alt O at sea: OPTIONS.DLG, "Zurück" (50) back to the sea (FUN_0047a010 mode 0x1002)
    fe2.jumpTo(FrontEnd::State::World);
    fe2.openOptionsAtSea();
    const bool optOpen = fe2.state() == FrontEnd::State::Options && fe2.optionsAtSea();
    bool optBack = false;
    for (int y = 0; y < 480 && !optBack; y += 3)
      for (int x = 0; x < 640; x += 3)
        if (fe2.debugHitAt(x, y) == 50) { fe2.click(x, y); optBack = true; break; }
    optBack = optBack && fe2.state() == FrontEnd::State::World && !fe2.optionsAtSea();
    helpOk = CK(world) && CK(missing == 0) && CK(city == "GABRIEL") && CK(dock == "DRYDOCK") && CK(opened) && CK(ret) &&
             CK(esc) && CK(optOpen) && CK(optBack);
  }
  // B at sea (FUN_004785b0, React6 FUN_004ec240): a launcher in the cargo -> "Aktiviere" (237) installs it (state 2),
  // "Lagern" (236) stores it again, "Über Bord" (238) hands it to the world, "Zurück" (240) returns to the sea
  if (section({"seaCargo"})) {
    FrontEnd fe(*vfs);  // the constructor's player: tanks only, empty bays
    fe.jumpTo(FrontEnd::State::World);
    const CatalogItem* lt = nullptr;
    for (const auto& it : fe.catalog().items)
      if (it.keyword == "LIGHT_TORPEDO_LAUNCHER") lt = &it;
    int a = -1;
    const bool placed = lt && cargo::place(fe.player, *lt, -1, 0, &a);
    fe.openCargoAtSea();
    const bool open = fe.state() == FrontEnd::State::Department && fe.seaCargo();
    auto centre = [&](int id, int& cx, int& cy) {
      cx = cy = -1;
      for (int y = 0; y < 480 && cx < 0; ++y)
        for (int x = 0; x + 3 < 640; ++x)
          if (fe.debugMaskAt(x, y) == id && fe.debugMaskAt(x + 3, y + 3) == id) { cx = x + 3; cy = y + 3; break; }
    };
    auto press = [&](int id) {
      int x, y;
      centre(id, x, y);
      if (x >= 0) fe.click(x, y);
      return x >= 0;
    };
    auto maskOfBay = [&](int bay) {
      for (const auto& sl : fe.player.ship.slots())
        if (fe.player.ship.bayForMask(sl.maskId) == bay) return sl.maskId;
      return -1;
    };
    const bool sel = placed && press(maskOfBay(a));
    const bool act = press(237);
    int inst = -1;
    for (size_t b = 0; b < fe.player.cargo.size(); ++b)
      if (lt && fe.player.cargo[b] == lt->id && fe.player.cargoState[b] == 2) inst = int(b);
    const bool stored = press(236) && inst >= 0 && lt && std::count(fe.player.cargoState.begin(), fe.player.cargoState.end(), 2) == 0;
    const bool over = press(238);
    const auto dropped = fe.takeOverboard();
    const bool gone = lt && std::count(fe.player.cargo.begin(), fe.player.cargo.end(), lt->id) == 0 && dropped.size() == 1 &&
                      dropped[0].itemId == lt->id && dropped[0].count == 1;
    // 244 -> GMONEY (FUN_004efc50 = FUN_004f04b0 with 245 back to the cargo screen; help topics by dialog id)
    const std::string cargoTopic = fe.helpTopic();
    const bool moneyBtn = press(244);
    const std::string moneyTopic = fe.helpTopic();
    const bool money = moneyBtn && fe.seaCargo() && moneyTopic == "MONEY" && fe.debugText(453) == std::to_string(fe.player.credits);
    const bool toCargo = press(245) && fe.seaCargo() && fe.helpTopic() == "CARGOBAY" && cargoTopic == "CARGOBAY";
    press(244);
    const bool back = press(240) && fe.state() == FrontEnd::State::World && !fe.seaCargo();
    std::printf("  B: money %d (%d %s %s) -> cargo bay %d\n", money, moneyBtn, moneyTopic.c_str(), fe.debugText(453).c_str(), toCargo);
    std::printf("  B: open %d selection %d activate %d (field %d) store %d overboard %d (%zu) back %d\n", open, sel, act,
                inst, stored, over, dropped.size(), back);
    seaCargoOk = CK(money) && CK(toCargo) && CK(placed) && CK(open) && CK(sel) && CK(act) && CK(inst >= 0) && CK(stored) && CK(over) && CK(gone) &&
                 CK(back);
  }
  // trade dialog transf24.dlg (FUN_004ed820, mode 0x4002): a cargo click holds + offers the item (0x2F),
  // 241 marks, 243 sends the marked ones, the money field 354 offers credits, 400 + Return says on the trade room, the
  // partner's offer in 503 / 504, 240 takes the device in and returns to the sea
  // the original server (server) and the client table DAT_00642824 (FUN_004aeb00 / FUN_004aeb90)
  if (section({"cityPrices"})) {
    int rnd = 0;
    server::CityEconomy e([&](int, int) { return rnd; });
    std::string err;
    const bool loaded = e.load(SARAC_DEFAULT_ECONOMY_DIR, &err) && e.params.calcSeconds == 900 &&
                        e.params.upgradePrices[3] == 750 && e.city(2).name == "Gabriel" && e.city(3).base[2] == 150 &&
                        e.city(1).stock[0] == 300000;
    if (!loaded) std::printf("  Wirtschaftsdateien: %s\n", err.c_str());
    // a missing file / key: the economy does not load (the server does not start)
    server::CityEconomy bad;
    std::string berr;
    const auto tmp = tmpDir() / "opensarac_economy_bad";
    std::filesystem::remove_all(tmp);
    std::filesystem::create_directories(tmp);
    std::filesystem::copy(SARAC_DEFAULT_ECONOMY_DIR, tmp, std::filesystem::copy_options::recursive);
    { std::ofstream(tmp / "prices.cfg") << "Range1 80000 300\n"; }
    const bool missingKey = !bad.load(tmp.string(), &berr) && berr.find("Range2") != std::string::npos && !bad.loaded();
    std::filesystem::remove(tmp / "janus.cfg");
    std::filesystem::copy_file(std::filesystem::path(SARAC_DEFAULT_ECONOMY_DIR) / "prices.cfg", tmp / "prices.cfg",
                               std::filesystem::copy_options::overwrite_existing);
    const bool missingFile = !bad.load(tmp.string(), &berr) && berr.find("janus") != std::string::npos;
    std::filesystem::remove_all(tmp);
    const auto& gab = e.city(2);
    const bool base = gab.buy == std::array<int32_t, 4>{90, 90, 90, 90} && gab.sell == std::array<int32_t, 4>{150, 150, 150, 150};
    const bool pirate = e.city(5).buy[0] == 50 && e.city(5).sell[0] == 150;  // pirate cities: twice the spread
    // single player weights = (1 -/+ 0.25) * base 100 at a stock of 300 000 (Passage oxygen)
    const bool single = e.city(1).buy[0] == 75 && e.city(1).sell[0] == 125;
    e.city(1).stock[3] = 50000;  // food shortage: factor 300 %, f = 1.5 (buy * f, sell * f * f, other sells * f)
    e.city(3).war[1] = true;     // Janus at war: compound * 1.1
    rnd = 5;
    e.calc();
    const bool food = e.city(1).buy[3] == 354 && e.city(1).sell[3] == 886 && e.city(1).sell[0] == 197;
    const bool war = e.city(3).buy[2] == 130 && e.city(3).sell[2] == 217 && e.city(3).buy[0] == 79;
    // CalcSeconds rule: nothing before, again after
    e.tick(1000);
    e.city(4).stock[0] = 70000;
    e.tick(1900);
    const int before = e.city(4).buy[0];
    const bool again = e.tick(1901);
    const bool timer = before == 118 && again && e.city(4).buy[0] == 354;
    // restart: stocks, war flags, prices and the time of the last calculation come back from the database
    auto edb = sarac::db::open("sqlite::memory:");
    sarac::db::migrate(*edb);
    const bool fresh = !server::loadEconomy(*edb, e);
    server::saveEconomy(*edb, e);
    server::CityEconomy e2([](int, int) { return -5; });
    e2.load(SARAC_DEFAULT_ECONOMY_DIR);
    const bool restored = server::loadEconomy(*edb, e2) && e2.city(1).stock[3] == e.city(1).stock[3] &&
                          e2.city(4).stock[0] == 70000 && e2.city(3).war[1] && !e2.city(3).war[0] &&
                          e2.city(3).sell == e.city(3).sell && e2.lastCalc() == 1901 && !e2.tick(2700) && e2.tick(2802);
    // client table: single player defaults; the server's prices change the shop prices
    const Catalog& cat = loadCatalog(*vfs);
    const CatalogItem* goods = nullptr;
    for (const auto& it : cat.items)
      if (organic(it) && !findMission(1, it.id) && it.price[0] > 0 && !goods) goods = &it;
    resetEconomy();
    const bool defaults = economy().valid && economy().city == 1 && economy().low == std::array<int, 4>{75, 75, 150, 75} &&
                          economy().high == std::array<int, 4>{125, 125, 250, 125};
    const int buy0 = goods ? buyPrice(*goods, false) : 0, sell0 = goods ? sellPrice(*goods) : 0;
    const bool changed = setEconomy(2, {150, 150, 300, 150}, {250, 250, 500, 250});
    const bool same = !setEconomy(2, {150, 150, 300, 150}, {250, 250, 500, 250});
    const int buy1 = goods ? buyPrice(*goods, false) : 0, sell1 = goods ? sellPrice(*goods) : 0;
    resetEconomy();
    const bool table = goods && changed && same && buy1 >= 2 * buy0 - 2 && buy1 <= 2 * buy0 + 2 && sell1 >= 2 * sell0 - 2 &&
                       sell1 <= 2 * sell0 + 2;
    std::printf("  city prices: Gabriel %d/%d pirates %d/%d food %d/%d war %d/%d tick %d->%d table %d (%d->%d)\n",
                gab.buy[0], gab.sell[0], e.city(5).buy[0], e.city(5).sell[0], e.city(1).buy[3], e.city(1).sell[3],
                e.city(3).buy[2], e.city(3).sell[2], before, e.city(4).buy[0], table, buy0, buy1);
    cityPricesOk = CK(loaded) && CK(missingKey) && CK(missingFile) && CK(base) && CK(pirate) && CK(single) && CK(food) &&
                   CK(war) && CK(timer) && CK(fresh) && CK(restored) && CK(defaults) && CK(table);
  }
  // A248: city missions - the original server (server), Missions.cpp list
  // (client), stored in the table CityMissions
  if (section({"cityMissions"})) {
    server::CityEconomy e([](int lo, int) { return lo; });  // Random = lower bound: the first basic goods, +30 %
    std::string err;
    const bool loaded = e.load(SARAC_DEFAULT_ECONOMY_DIR, &err);
    if (!loaded) std::printf("  Wirtschaftsdateien: %s\n", err.c_str());
    // resource table: Bronnis (40) basic for oxygen and food; the first basic goods per component
    const auto& br = e.resource(40);
    const bool table = br.name == "Bronnis" && br.share == std::array<int, 4>{165, 69, 49, 78} && br.basic[0] &&
                       !br.basic[1] && br.basic[3] && e.basicIdent(0) == 33 && e.basicIdent(1) == 32 &&
                       e.basicIdent(2) == 47 && e.basicIdent(3) == 40;
    // start: every main city below MissionStartAmount (300 000 < 400 000) has one mission per component, silently
    const auto& p1 = e.city(1);
    const auto& oxy = p1.missions[0];
    const int32_t rest0 = int32_t(std::nearbyint((750000.0 - 300000.0) * 100.0 / 101.0));  // Nicene oxygen share 101
    double q = 0;
    for (int k = 0; k < 4; ++k) q += double(e.resource(33).share[size_t(k)]) * p1.buy[size_t(k)];
    const int32_t price0 = int32_t(std::nearbyint(q / 100.0 * 30 / 100.0 + q / 100.0));
    bool start = oxy.ware == 33 && oxy.rest == rest0 && oxy.price == price0 && e.takeEvents().empty();
    for (int c = 1; c <= 6; ++c)
      for (const auto& m : e.city(c).missions) start = start && (c <= 4 ? m.ware != 0 : m.ware == 0);
    // sold goods count; the last amount ends the mission (0x74), bought goods / other goods do not count
    e.trade(1, false, {}, 33, 1000);
    e.trade(1, true, {}, 34, 1000);
    e.trade(1, true, {}, 33, 1000);
    const bool counted = p1.missions[0].rest == rest0 - 1000 && e.takeEvents().empty();
    e.city(1).missions[0].rest = 500;
    e.trade(1, true, {}, 33, 500);
    const auto ev = e.takeEvents();
    const bool ended = ev.size() == 1 && ev[0].done && ev[0].city == 1 && ev[0].ware == 33 && p1.missions[0].ware == 0 &&
                       p1.ended[0].ware == 33;
    // the next check: a new mission where the stock is still low, the running ones again (0x72), the ended list empty
    e.city(2).stock[1] = 500000;  // Gabriel power: no longer below the start amount, the running mission stays
    e.checkMissions(true);
    const auto ev2 = e.takeEvents();
    const bool recheck = ev2.size() == 16 && p1.missions[0].ware == 33 && p1.ended[0].ware == 0 &&
                       std::none_of(ev2.begin(), ev2.end(), [](const server::MissionEvent& x) { return x.done; });
    // restart: the missions come back from the database (schema v4)
    e.city(3).missions[2] = {47, 1234, 567};
    e.city(4).missions[1] = {};
    auto edb = sarac::db::open("sqlite::memory:");
    sarac::db::migrate(*edb);
    server::saveEconomy(*edb, e);
    server::CityEconomy e2([](int, int) { return 7; });
    e2.load(SARAC_DEFAULT_ECONOMY_DIR);
    bool restored = server::loadEconomy(*edb, e2);
    for (int c = 1; c <= 6; ++c) restored = restored && e2.city(c).missions == e.city(c).missions;
    // client list (Missions.cpp): single player start entry, 0x72 adds / replaces, 0x74 removes, the price table's city
    resetMissions(true);
    const bool sp = missions().size() == 1 && missions()[0] == CityMission{1, 40, 1000, 25000};
    resetMissions(false);
    const bool online = missions().empty();
    setMission({2, 33, 900, 5000});
    setMission({2, 33, 950, 4000});
    setMission({1, 33, 800, 100});
    const Catalog& cat = loadCatalog(*vfs);
    const CatalogItem* nic = cat.find(33);
    resetEconomy();  // city 1
    const int at1 = nic ? missionPrice(*nic) : 0;
    setEconomy(2, {75, 75, 150, 75}, {125, 125, 250, 125});
    const int at2 = nic ? missionPrice(*nic) : 0;
    const int sell2 = nic ? sellPrice(*nic) : 0;  // full container: mission price * capacity / 100
    removeMission(2, 33);
    const int gone = nic ? missionPrice(*nic) : 0;
    resetEconomy();
    const bool list = missions().size() == 1 && at1 == 800 && at2 == 950 && nic && sell2 == 950 * nic->fillMax / 100 &&
                      gone == -1 && findMission(1, 33) && !findMission(2, 33);
    resetMissions(true);
    // A280: two missions of a city for the same ware (two components with the same basic goods) - the
    // client keeps one entry per city + ware (FUN_0047f0e0), the one announced last at the place of the first; the
    // server's copy of a client's list (Session::missions) follows the same rule, so it prices with 478, not with 489
    std::vector<CityMission> dupList;
    setMission(dupList, {2, 40, 489, 1000});
    setMission(dupList, {3, 33, 700, 10});
    setMission(dupList, {2, 40, 478, 2000});
    const CatalogItem* bro = cat.find(40);
    int dupPrice = 0;
    {
      ScopedMissions ms(dupList);
      setEconomy(2, {75, 75, 150, 75}, {125, 125, 250, 125});
      dupPrice = bro ? missionPrice(*bro) : 0;
      resetEconomy();
    }
    removeMission(dupList, 2, 40);  // 0x74 of one of them removes the client's only entry
    const bool dup = dupPrice == 478 && dupList.size() == 1 && dupList[0] == CityMission{3, 33, 700, 10} &&
                     missions().size() == 1;  // the process-wide list untouched
    // codec: 0x72 / 0x74 in one message, no city 0 / 7, no goods 0
    const auto md = net::decodeCityMission(net::encode(net::CityMission{4, 47, 0, 123456, 789}));
    const bool codec = md && md->city == 4 && md->item == 47 && !md->done && md->amount == 123456 && md->price == 789 &&
                       !net::decodeCityMission(net::encode(net::CityMission{7, 47, 0, 1, 1})) &&
                       !net::decodeCityMission(net::encode(net::CityMission{1, 0, 1, 0, 0}));
    std::printf("  city missions: Passage oxygen %d kg ware %d price %d, check %zu messages, list %d/%d\n",
                oxy.rest, oxy.ware, oxy.price, ev2.size(), at1, at2);
    cityMissionsOk = CK(loaded) && CK(table) && CK(start) && CK(counted) && CK(ended) && CK(recheck) && CK(restored) &&
                     CK(sp) && CK(online) && CK(list) && CK(dup) && CK(codec);
  }
  // A249: salary 0x92 / 0x25 kind 5 and offline money 0xA5 - the server's score table (the original server),
  // the codec, the client's online Salary_Pay (asks instead of paying) and the money records of the answers
  if (section({"salary"})) {
    server::ScoreTable st;
    std::string err;
    const bool loaded = st.load(SARAC_DEFAULT_ECONOMY_DIR, &err);
    if (!loaded) std::printf("  Rangtabelle: %s\n", err.c_str());
    const bool table = loaded && st.rankOf(0) == 0 && st.rankOf(24999) == 0 && st.rankOf(25000) == 1 &&
                       st.rankOf(3499999) == 11 && st.rankOf(4000000) == 12 && st.rank(0).salary() == 5000 &&
                       st.rank(12).salary() == 40000 && st.rank(12).name == "Admiral" && st.row("MissionMaterial") &&
                       st.row("MissionMaterial")->at(0) == 100;
    server::ScoreTable missing;
    const bool noFile = !missing.load("/nonexistent", &err) && err.find("scoretbl") != std::string::npos;
    const auto sr = net::decodeSalaryRequest(net::encode(net::SalaryRequest{3}));
    const auto mo = net::decodeMoney(net::encode(net::Money{0xA5, 1, -50, 99, "Cid"}));
    const bool codec = sr && sr->hours == 3 && mo && mo->source == 0xA5 && mo->kind == 1 && mo->amount == -50 &&
                       mo->time == 99 && mo->name == "Cid" && !net::decodeMoney(net::encode(net::Money{0x26, 1, 1, 0, ""}));
    // client online: 7205 s at sea -> asks for 2 hours, pays nothing itself; the answers pay and write money.dat
    FrontEnd fo(*vfs);
    const auto dir = tmpDir() / "opensarac_salary";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    fo.saveDir = dir;
    fo.homeCity = 2;
    fo.online = true;
    fo.player.salaryRest = 7205;
    const int c0 = fo.player.credits;
    fo.jumpTo(FrontEnd::State::World);
    fo.update(1);
    const bool asked = fo.salaryRequests == std::vector<uint32_t>{2} && fo.player.credits == c0 &&
                       fo.player.salaryRest == 5 && readMoney(dir / "money.dat").empty();
    fo.moneyReceived(0x25, 5, 10000, 0, "");
    // money.dat keeps 31 days (two-digit years): times of today
    const int64_t t0 = int64_t(std::time(nullptr));
    fo.moneyReceived(0xA5, 1, 700, t0 - 60, "Cid");
    fo.moneyReceived(0xA5, 4, 300, t0 - 30, "");
    fo.moneyReceived(0xA5, 9, 999, 0, "");  // unknown: ignored
    const auto mr = readMoney(dir / "money.dat");
    const bool booked = fo.player.credits == c0 + 11000 && mr.size() == 3 && mr[0].kind == 5 && mr[0].a == "Gabriel" &&
                        mr[0].sum == 10000 && mr[1].kind == 4 && mr[1].a == "Cid" && mr[1].sum == 700 &&
                        mr[2].kind == 7 && mr[2].sum == 300;
    std::filesystem::remove_all(dir);
    std::printf("  salary: rank 0 %d/h, admiral %d/h, online asked %d, booked %d\n", loaded ? st.rank(0).salary() : 0,
                loaded ? st.rank(12).salary() : 0, asked, booked);
    salaryOk = CK(loaded) && CK(table) && CK(noFile) && CK(codec) && CK(asked) && CK(booked);
  }
  // A251: refineries on the server - the client's rules (placeRefineryBox / damageBox) per player, the
  // owner, the rules file, the codec, the stored state after a restart and the client taking the server's state
  // A258: the account on the server - codecs, the ship's parts, the dock's shared action, the client's
  // transfer answer
  if (section({"account"})) {
    using namespace sarac::net;
    const Catalog acat = loadCatalog(*vfs);
    const auto pu = decodePurchase(encode(Purchase{3, 2, 7, 4, -5, 9}));
    const auto mt = decodeMoneyTransfer(encode(MoneyTransfer{1, 1234, "Bob"}));
    CargoState cs = toCargo(500, 1, {}, {{0, 3, -1, 20000, 0, 0}, {1, 6, 107, 100, 0, 8}});
    const auto cs2 = decodeCargoState(encode(cs));
    const auto ul = decodeUpgradeLicence(encode(UpgradeLicence{5, 3}));
    const bool codec = CK(pu) && CK(pu->kind == 3 && pu->city == 2 && pu->slot == 7 && pu->level == 4 && pu->x == -5) &&
                       CK(!decodePurchase(encode(Purchase{6, 0, 0, 0, 0, 0}))) && CK(mt && mt->amount == 1234 && mt->name == "Bob") &&
                       CK(!decodeMoneyTransfer(encode(MoneyTransfer{3, 1, "x"}))) && CK(cs2 && *cs2 == cs && cs2->hasShip) &&
                       CK(ul && ul->city == 3) && CK(!decodeUpgradeLicence(encode(UpgradeLicence{1, 7})));
    // ship parts: a damaged device, a plate, a tank -> shipOf / applyShip / text round trip; wrong slot refused
    Player sp;
    sp.ship.load(*vfs, 1, 100);
    int dev = -1;
    for (int k = 0; k < int(sp.ship.slots().size()) && dev < 0; ++k)
      if (const ShipSystems::Device* d = sp.ship.device(k); d && sp.ship.maxDamage(*d) > 10) dev = k;
    bool parts = false;
    if (const CatalogItem* plate = acat.find(107); plate && dev >= 0) {
      sp.ship.setDamage(dev, 10);
      const int as = sp.ship.freeArmorSlot();
      sp.ship.installArmor(as, ShipSystems::armorFromItem(*plate));
      const inv::Ship ship = inv::shipOf(sp);
      Player fresh;
      fresh.ship.load(*vfs, 1, 100);
      inv::Ship back;
      const bool applied = inv::applyShip(fresh, acat, ship) && inv::shipOf(fresh) == ship;
      const bool text = inv::shipFromText(inv::shipText(ship) + ";", back) && back == ship;
      inv::Ship bad = ship;
      bad.back().slot = dev;  // a plate on a device slot
      Player p3;
      p3.ship.load(*vfs, 1, 100);
      parts = CK(ship.size() == 2) && CK(applied) && CK(text) && CK(!inv::applyShip(p3, acat, bad)) &&
              CK(fromShipEntries(toShipEntries(ship)) == ship);
    }
    // the dock's shared action: not enough credits, then the repair at its price
    bool dock = false;
    if (dev >= 0) {
      Player dp;
      dp.ship.load(*vfs, 1, 100);
      dp.ship.setDamage(dev, dp.ship.maxDamage(*dp.ship.device(dev)) / 2);
      DryDock dd(acat, dp);
      dd.setPlace(true, 2);
      dd.selectSlot(dev);
      const int price = dd.actionPrice(DryDock::kActRepair, 0);
      dp.credits = price - 1;
      const int poor = dd.perform(DryDock::kActRepair, 0);
      dp.credits = price + 5;
      const int done = dd.perform(DryDock::kActRepair, 0);
      dock = CK(price > 0) && CK(poor == 2) && CK(done == 0) && CK(dp.credits == 5) && CK(dp.ship.damagePercent(dev) == 0) &&
             CK(dd.done.size() == 1 && dd.done[0].slot == dev) && CK(dd.perform(DryDock::kActRepair, 0) == 1);
    }
    // the client's answer to a transfer: sent (-), received (+), unknown name (OK box, nothing changes)
    FrontEnd fe(*vfs);
    fe.player.credits = 1000;
    fe.transferResult(0, 300, "Bob");
    fe.transferResult(1, 50, "Cleo");
    fe.transferResult(2, 70, "Niemand");
    const bool transfer = CK(fe.player.credits == 750);
    // A259: item conservation (inv::conserved) - reloading (weapons::recharge) and moving a plate from the
    // ship into the cargo keep the sums; an invented object, more goods, a fuller cartridge or a new upgrade bit do not
    bool conserve = false;
    {
      const CatalogItem* lt = acat.find(102);
      const CatalogItem *cart = nullptr, *goods = nullptr;
      for (const auto& it : acat.items) {
        if (!cart && lt && it.refill == Refill::Cartridge && it.id != lt->cartridgeId && sarac::weapons::accepts(*lt, it))
          cart = &it;
        if (!goods && it.refill == Refill::Goods && it.artifact == CatalogItem::Artifact::None && it.fillMax > 300)
          goods = &it;
      }
      if (lt && cart && goods && lt->cartridgeId >= 0) {
        const inv::Items before{{0, lt->id, 2, 2, -1, 0, 0, 0}, {4, cart->id, 0, 5, -1, 0, 1, 0}, {8, goods->id, 0, 300, -1, 0, 0, 0}};
        const inv::Ship plate{{1, 6, 107, 100, 0, 0}};
        // recharge: the cartridge object becomes the launcher's old load (built-in type, 2 shots), the launcher holds
        // the new one (5 shots, its upgrade bit)
        const inv::Items reloaded{{0, lt->id, 2, 5, cart->id, 0, 1, 0}, {4, lt->cartridgeId, 0, 2, -1, 0, 0, 0},
                                  {8, goods->id, 0, 300, -1, 0, 0, 0}};
        inv::Items moved = before;
        moved.push_back({12, 107, 0, -1, -1, 100, 0, 0});
        inv::Items more = before, fuller = before, upgraded = before, extra = before;
        more[2].fill = 600;
        fuller[1].fill = -1;  // full
        upgraded[1].upgrades = 3;
        extra.push_back({12, goods->id, 0, 300, -1, 0, 0, 0});
        int why = -1;
        const inv::Items grant{{0, goods->id, 0, 300, -1, 0, 0, 0}};
        conserve = CK(inv::conserved(acat, before, plate, {}, reloaded, plate)) &&
                   CK(inv::conserved(acat, before, plate, {}, moved, {})) &&
                   CK(!inv::conserved(acat, before, plate, {}, more, plate, &why) && why == goods->id) &&
                   CK(!inv::conserved(acat, before, plate, {}, fuller, plate)) &&
                   CK(!inv::conserved(acat, before, plate, {}, upgraded, plate)) &&
                   CK(!inv::conserved(acat, before, plate, {}, extra, plate)) &&
                   CK(inv::conserved(acat, before, plate, grant, extra, plate)) &&
                   CK(inv::conserved(acat, before, plate, grant, more, plate)) &&
                   CK(!inv::conserved(acat, before, {}, {}, moved, {}));
      }
    }
    std::printf("  account: codec %d, ship parts %d, dock %d, transfer %d, goods kept %d\n", codec, parts, dock,
                transfer, conserve);
    accountOk = codec && parts && dock && transfer && conserve;
  }
  if (section({"refineryServer"})) {
    RefineryData rd;
    const bool loaded = loadRefineries(*vfs, rd) && !rd.refineries.empty();
    server::RefineryRules rules;
    const bool cfgOk = rules.load(SARAC_DEFAULT_ECONOMY_DIR) && rules.maxBoxDamage == std::array<int, 5>{250, 250, 250, 250, 250} &&
                       rules.maxTowerDamage == 150 && rules.maxTransportDamage == 600 && rules.maxHitDamage == 130 &&
                       rules.boxReach > 0;
    server::RefineryBoard b;
    b.init(rd);
    std::vector<int> boxes;  // box places of refinery 0
    if (loaded)
      for (int k = 0; k < int(rd.refineries[0].places.size()); ++k)
        if (!rd.refineries[0].places[size_t(k)].torpedo && rd.refineries[0].places[size_t(k)].level == 0) boxes.push_back(k);
    bool rulesOk = false, damageOk = false, stored = false;
    const server::RefineryOwner bob{7, "Bob", 1, false};
    if (loaded && boxes.size() >= 2) {
      const int k = boxes[0], k2 = boxes[1];
      bool cl = false;
      const bool first = b.check(0, k, 2, 7) == 602 && b.setBox(0, k, 1, 0, bob, 1000, &cl) == 0 && cl &&
                         b.owner(0) == bob && b.stateFor(0, 7) == 1 && b.stateFor(0, 9) == 2 && b.stateFor(1, 7) == 0;
      const bool foreign = b.check(0, k2, 2, 9) == 227 && b.check(0, k, 2, 7) == 218 && b.check(0, k2, 1, 7) == 225;
      const bool second = b.setBox(0, k2, 2, 0, bob, 1100, &cl) == 0 && !cl && b.ownedBy(7) == 1 && b.ownedBy(9) == 0;
      rulesOk = CK(first) && CK(foreign) && CK(second);
      server::RefineryOwner lost;
      damageOk = b.addDamage(0, k2, 200, 250) == 1 && b.addDamage(0, k2, 60, 250) == 2 &&
                 b.refinery(0).places[size_t(k2)].level == 0 && b.owner(0) == bob &&  // level 2 lost, owner stays
                 b.addDamage(0, k2, 10, 250) == 0 && b.addDamage(0, k, 100, 250, &lost) == 1 &&
                 b.refinery(0).places[size_t(k)].damage == 100 * 10000 && !lost.player &&
                 b.addDamage(0, k, 150, 250, &lost) == 2 && lost == bob && b.owner(0).player == 0 && b.ownedBy(7) == 0;
      // a restart: owner and units come back as stored
      b.setBox(0, k, 1, 3, bob, 2000);
      b.addDamage(0, k, 40, 250);
      auto c = sarac::db::open("sqlite::memory:");
      sarac::db::migrate(*c);
      server::saveRefineries(*c, b);
      server::RefineryBoard b2;
      b2.init(rd);
      const bool had = server::loadRefineries(*c, b2);
      stored = had && b2.owner(0) == bob && b2.refinery(0).places[size_t(k)].level == 1 &&
               b2.refinery(0).places[size_t(k)].damage == b.refinery(0).places[size_t(k)].damage &&
               b2.refinery(0).places[size_t(k)].placedS == 2000 && b2.refinery(0).state == 1 && b2.ownedBy(7) == 1 &&
               b2.refinery(1).state == 0;
      server::RefineryBoard b3;  // an empty database: nothing stored
      b3.init(rd);
      auto c2 = sarac::db::open("sqlite::memory:");
      sarac::db::migrate(*c2);
      stored = stored && !server::loadRefineries(*c2, b3);
      // the players of the city, as in the original server
      server::RefineryBoard b4;
      b4.init(rd);
      b4.setBox(0, k, 1, 0, bob, 1);
      b4.setBox(1, 0, 1, 0, server::RefineryOwner{9, "Cid", 2, false}, 1);
      stored = stored && b4.activeCount() == 2 && b4.cityCount(1) == 1 && b4.cityCount(2) == 1 && b4.cityCount(3) == 0;
      // the refinery account (never below 0, stored, back to 0 on a new owner)
      const bool acc = b4.changeAccount(0, 700) && !b4.changeAccount(0, -701) && b4.changeAccount(0, -200) &&
                       b4.owner(0).account == 500;
      auto c3 = sarac::db::open("sqlite::memory:");
      sarac::db::migrate(*c3);
      server::saveRefineries(*c3, b4);
      server::RefineryBoard b5;
      b5.init(rd);
      server::loadRefineries(*c3, b5);
      server::RefineryOwner lost4;
      b4.addDamage(0, k, 250, 250, &lost4);
      b4.setBox(0, k, 1, 0, bob, 2);
      stored = stored && CK(acc) && CK(b5.owner(0).account == 500) && CK(lost4.account == 500) && CK(b4.owner(0).account == 0);
      // automatic transport, the mailbox ring (stored), the sale to the city (the original server)
      b4.setAutoTransport(0, true);
      for (int i = 0; i < 4; ++i) b4.addNote(0, {100 + i, "Ada", "line " + std::to_string(i)}, 3);
      const bool ring = b4.mailbox(0).size() == 3 && b4.mailbox(0).front().text == "line 1" && b4.owner(0).autoTransport;
      auto c4 = sarac::db::open("sqlite::memory:");
      sarac::db::migrate(*c4);
      server::saveRefineries(*c4, b4);
      server::RefineryBoard b6;
      b6.init(rd);
      server::loadRefineries(*c4, b6);
      const bool kept = b6.mailbox(0) == b4.mailbox(0) && b6.owner(0).autoTransport;
      b4.changeAccount(0, 300);
      server::RefineryOwner was;
      b4.saleToCity(0, &was);
      const bool sold = was.player == bob.player && was.account == 300 && b4.owner(0).cityOwned &&
                        b4.owner(0).city == bob.city && b4.refinery(0).state == 3 && b4.owner(0).account == 0 &&
                        b4.ownedBy(bob.player) == 0;
      // the original server
      const auto rdir = tmpDir() / "opensarac_refreport";
      std::filesystem::remove_all(rdir);
      server::ReportStore rst(rdir);
      std::string rfile;
      const bool wrote = rst.writeRefinery("Bob", "Kappa", "", {{86400, "Ada: hi"}}, 1000, &rfile);
      std::ifstream rin(rfile);
      const std::string rtext((std::istreambuf_iterator<char>(rin)), std::istreambuf_iterator<char>());
      const bool report = wrote && rtext == "Report Refinety Kappa from player \"Bob\"\nSubject : None\n1.2.70 Ada: hi\n\n" &&
                          rst.headers().size() == 1 && rst.headers()[0].reporter == "Bob" && rst.headers()[0].about == "Kappa";
      std::filesystem::remove_all(rdir);
      stored = stored && CK(ring) && CK(kept) && CK(sold) && CK(report);
      // regulators (clamped) and the raw goods stock survive a restart; a new owner starts with neither
      server::RefineryBoard b7;
      b7.init(rd);
      b7.setBox(0, k, 1, 0, bob, 1);
      b7.setRegulators(0, {10, -150, 1200, 5});
      b7.stock(0).deposit(30, 120);
      b7.stock(0).deposit(31, 7);
      auto c5 = sarac::db::open("sqlite::memory:");
      sarac::db::migrate(*c5);
      server::saveRefineries(*c5, b7);
      server::RefineryBoard b8;
      b8.init(rd);
      server::loadRefineries(*c5, b8);
      const bool goodsKept = b8.owner(0).regulators == std::array<int, 4>{10, -100, 999, 5} &&
                             b8.stockOf(0).goods == b7.stockOf(0).goods && b8.stockOf(0).totalUnits() == 127;
      // A255/A256, the original server_SetHost: the loss of level 1 clears owner,
      // regulators, mailbox and queue but keeps raw goods, produced pieces, leftover points and the name; the next
      // owner inherits them; a free refinery keeps name and stock over a restart
      b8.setRefName(0, "Kappa");
      b8.addNote(0, {5, "Ada", "hi"}, 50);
      b8.stock(0).queue = {{40, 3, 1}};
      b8.stock(0).produced = {{41, 2, 0}};
      b8.stock(0).points[2] = 9;
      server::RefineryOwner lost8;
      b8.addDamage(0, k, 250, 250, &lost8);
      const bool goodsReset = CK(b8.stockOf(0).goods == b7.stockOf(0).goods) &&
                              CK(b8.owner(0).regulators == (std::array<int, 4>{})) && CK(b8.owner(0).player == 0) &&
                              CK(b8.mailbox(0).empty()) && CK(b8.stockOf(0).queue.empty()) &&
                              CK(b8.stockOf(0).produced.size() == 1) && CK(b8.stockOf(0).points[2] == 9) &&
                              CK(b8.nameOf(0) == "Kappa") && CK(lost8.player == bob.player);
      auto c8 = sarac::db::open("sqlite::memory:");
      sarac::db::migrate(*c8);
      server::saveRefineries(*c8, b8);
      server::RefineryBoard b8r;
      b8r.init(rd);
      server::loadRefineries(*c8, b8r);
      const bool freeKept = CK(b8r.owner(0).player == 0) && CK(b8r.nameOf(0) == "Kappa") &&
                            CK(b8r.stockOf(0).goods == b8.stockOf(0).goods) && CK(b8r.stockOf(0).points[2] == 9) &&
                            CK(b8r.stockOf(0).produced.size() == 1) && CK(b8r.refinery(0).state == 0);
      const server::RefineryOwner cid{9, "Cid", 2, false};
      bool cl8 = false;
      b8.setBox(0, k, 1, 0, cid, 3, &cl8);
      const bool inherited = CK(cl8) && CK(b8.owner(0).player == 9) && CK(b8.stockOf(0).goods == b7.stockOf(0).goods) &&
                             CK(b8.nameOf(0) == "Kappa") && CK(b8.owner(0).account == 0);
      stored = stored && CK(goodsKept) && CK(goodsReset) && CK(freeKept) && CK(inherited);
      // queue, store, leftover points and automatic production survive a restart
      server::RefineryBoard b9;
      b9.init(rd);
      b9.setBox(0, k, 1, 0, bob, 1);
      b9.setAutoProduction(0, true);
      b9.stock(0).queue = {{40, 3, 1}};
      b9.stock(0).produced = {{41, 2, 0}, {42, 1, 5}};
      b9.stock(0).points[1] = 77;
      auto c6 = sarac::db::open("sqlite::memory:");
      sarac::db::migrate(*c6);
      server::saveRefineries(*c6, b9);
      server::RefineryBoard b10;
      b10.init(rd);
      server::loadRefineries(*c6, b10);
      const bool factoryKept = b10.owner(0).autoProduction && b10.stockOf(0).queue == b9.stockOf(0).queue &&
                               b10.stockOf(0).produced == b9.stockOf(0).produced && b10.stockOf(0).points[1] == 77;
      // any destroyed unit clears queue and automatic production; the sale to the city keeps name,
      // automatic production, stock, store, mailbox and queue (a city as owner)
      b10.setBox(0, k2, 2, 0, bob, 2);
      const bool hadAuto = b10.owner(0).autoProduction && !b10.stockOf(0).queue.empty();
      b10.addDamage(0, k2, 250, 250);
      const bool unitGone = CK(hadAuto) && CK(b10.refinery(0).places[size_t(k2)].level == 0) &&
                            CK(!b10.owner(0).autoProduction) && CK(b10.stockOf(0).queue.empty()) &&
                            CK(b10.owner(0).player == bob.player) && CK(b10.stockOf(0).produced.size() == 2);
      b10.setRefName(0, "Sigma");
      b10.setAutoProduction(0, true);
      b10.stock(0).queue = {{40, 1, 0}};
      b10.addNote(0, {7, "Ada", "x"}, 50);
      b10.setRegulators(0, {1, 2, 3, 4});
      b10.stock(0).deposit(30, 50);
      b10.saleToCity(0);
      const bool saleKeeps = CK(b10.owner(0).cityOwned) && CK(b10.nameOf(0) == "Sigma") && CK(b10.owner(0).autoProduction) &&
                             CK(b10.stockOf(0).queue.size() == 1) && CK(b10.mailbox(0).size() == 1) &&
                             CK(b10.owner(0).regulators == (std::array<int, 4>{})) && CK(b10.owner(0).autoTransport) &&
                             CK(b10.stockOf(0).totalUnits() == 50) && CK(b10.stockOf(0).produced.size() == 2);
      stored = stored && CK(factoryKept) && CK(unitGone) && CK(saleKeeps);
    }
    using namespace net;
    TransportInfo tinf;
    tinf.kind = TransportInfoKind::DestroyedByReceiver;
    tinf.id = 9;
    tinf.flags = 0x40;
    tinf.ageMs = 1234;
    tinf.name = "Bob";
    tinf.goods = {{30, 900}};
    const auto tinf2 = decodeTransportInfo(encode(tinf));
    TransportInfo tbad = tinf;
    tbad.kind = TransportInfoKind::Started;  // goods only with DestroyedByReceiver
    const auto trep = decodeTransportReport(encode(TransportReport{TransportReportKind::Mine, 9, 0, 0, 0, 77}));
    const bool transportCodec = tinf2 && tinf2->goods == tinf.goods && tinf2->name == "Bob" && tinf2->ageMs == 1234 &&
                                !decodeTransportInfo(encode(tbad)) && trep && trep->mine == 77 && trep->id == 9 &&
                                !decodeTransportReport(encode(TransportReport{TransportReportKind(6), 0, 0, 0, 0, 0}));
    // tower fire / tower kill / refinery name / upgrade prices
    const auto tf = decodeTowerFire(encode(TowerFire{3, 7, 513, 0x24, 1}));
    const auto tkl = decodeTowerKill(encode(TowerKill{3, 9}));
    const auto rn = decodeRefineryName(encode(RefineryName{3, 1, "Sonne"}));
    RefineryUpgradePrices rup;
    rup.refinery = 3;
    rup.prices = {1, 2, 3, 4, 5, kMaxUpgradePrice};
    const auto rup2 = decodeRefineryUpgradePrices(encode(rup));
    RefineryUpgradePrices rbad = rup;
    rbad.prices[2] = kMaxUpgradePrice + 1;
    const bool fireCodec = tf && tf->place == 7 && tf->target == 513 && tf->upgrades == 0x24 && tf->last == 1 &&
                            !decodeTowerFire(encode(TowerFire{3, 7, 513, 0x40, 0})) &&
                            !decodeTowerFire(encode(TowerFire{3, 7, 513, 0, 2})) && tkl && tkl->victim == 9 && rn &&
                            rn->result == 1 && rn->name == "Sonne" && !decodeRefineryName(encode(RefineryName{3, 3, "x"})) &&
                            !decodeRefineryName(encode(RefineryName{3, 0, std::string(40, 'a')})) && rup2 &&
                            rup2->prices == rup.prices && !decodeRefineryUpgradePrices(encode(rbad)) &&
                            peekType(encodeMissionsRequest()) == MsgType::MissionsRequest;
    const auto oa = decodeRefineryOwnerAction(encode(RefineryOwnerAction{4, 1, 1}));
    const auto po = decodeRefineryPost(encode(RefineryPost{4, "hallo"}));
    RefineryMailbox mbx;
    mbx.refinery = 4;
    mbx.lines = {{77, "Ada", "hallo"}};
    const auto mb = decodeRefineryMailbox(encode(mbx));
    RefineryMailbox mbq;
    mbq.request = true;
    mbq.lines = {{1, "x", "y"}};  // a request with lines is malformed
    const auto rr = decodeRefineryReport(encode(RefineryReport{4, "Spam", {77, 78}}));
    const bool mailCodec = transportCodec && CK(fireCodec) && oa && oa->action == 1 && oa->value == 1 && !decodeRefineryOwnerAction(encode(RefineryOwnerAction{4, 3, 0})) &&
                           po && po->text == "hallo" && !decodeRefineryPost(encode(RefineryPost{4, std::string(256, 'a')})) &&
                           mb && !mb->request && mb->lines.size() == 1 && mb->lines[0].name == "Ada" && mb->lines[0].time == 77 &&
                           !decodeRefineryMailbox(encode(mbq)) && rr && rr->subject == "Spam" && rr->times.size() == 2;
    RefinerySellInfo si{4, 0, 1234, 567, {10, -100, 999, 0}};
    const auto si2 = decodeRefinerySellInfo(encode(si));
    RefineryStock stk;
    stk.refinery = 4;
    stk.total = 300;
    stk.regulators[1] = -5;
    stk.goods = {{30, 200}, {31, 100}};
    const auto stk2 = decodeRefineryStock(encode(stk));
    RefineryStock stq;
    stq.request = true;
    stq.goods = {{1, 1}};  // a request with goods is malformed
    const auto gd2 = decodeRefineryGoods(encode(RefineryGoods{4, 1, 0, 0, 30, 12}));
    RefineryStock fst;
    fst.refinery = 2;
    fst.autoProduction = 1;
    fst.points[2] = 99;
    fst.queue = {{40, 3, 1}};
    fst.produced = {{41, 72, 0x3F}};
    const auto fst2 = decodeRefineryStock(encode(fst));
    RefineryStock fbad = fst;
    fbad.produced = {{41, 73, 0}};  // more than the store
    RefinerySellInfo fsi;
    fsi.produced = {{41, 2, 0}};
    const auto fsi2 = decodeRefinerySellInfo(encode(fsi));
    const auto rq = decodeRefineryQueue(encode(RefineryQueue{2, {{40, 1, 0}, {41, 5, 3}}}));
    const bool factoryCodec = CK(fst2) && CK(fst2->autoProduction == 1) && CK(fst2->points[2] == 99) && CK(fst2->queue == fst.queue) &&
                              CK(fst2->produced == fst.produced) && CK(!decodeRefineryStock(encode(fbad))) && CK(fsi2) &&
                              CK(fsi2->produced == fsi.produced) && CK(rq) && CK(rq->orders.size() == 2) && CK(rq->orders[1].mask == 3) &&
                              CK(!decodeRefineryQueue(encode(RefineryQueue{2, {{40, 0, 0}}}))) &&
                              CK(decodeUpgradeLicence(encode(UpgradeLicence{0x3F}))) &&
                              CK(!decodeUpgradeLicence(encode(UpgradeLicence{0x40}))) &&
                              CK(decodeRefineryOwnerAction(encode(RefineryOwnerAction{2, 2, 1}))) &&
                              CK(decodeRefineryGoods(encode(RefineryGoods{2, 6, 0, 0, 1, 3})));
    sarac::net::Camera cm;
    cm.kind = 2;
    cm.cameras = {CameraEntry{"A", 1, 2, 3, 4, 5, {1, 2, 3, 4, 5, 6, 7, 8, 9}, 99}, CameraEntry{"B"}};
    const auto cm2 = decodeCamera(encode(cm));
    sarac::net::Camera cmBad;
    cmBad.kind = 0;  // set needs exactly one camera
    const bool camCodec = cm2 && cm2->cameras == cm.cameras && !decodeCamera(encode(cmBad));
    const bool stockCodec = factoryCodec && CK(camCodec) && decodeRefineryVisit(encode(RefineryVisit{4, 1})) && !decodeRefineryVisit(encode(RefineryVisit{4, 2})) &&
                            si2 && si2->account == 1234 && si2->total == 567 && si2->regulators[1] == -100 &&
                            !decodeRefinerySellInfo(encode(RefinerySellInfo{4, 0, -1, 0, {}})) &&
                            decodeRefineryRegulators(encode(RefineryRegulators{4, {999, -100, 0, 1}})) &&
                            !decodeRefineryRegulators(encode(RefineryRegulators{4, {1000, 0, 0, 0}})) && stk2 &&
                            stk2->goods == stk.goods && stk2->regulators[1] == -5 && !decodeRefineryStock(encode(stq)) && gd2 &&
                            gd2->op == 1 && gd2->item == 30 && gd2->field == 12 &&
                            !decodeRefineryGoods(encode(RefineryGoods{4, 7, 0, 0, 0, -1}));
    const auto rp = decodeRefineryRepair(encode(RefineryRepair{3, 7, 1}));
    const auto al = decodeRefineryAlarm(encode(RefineryAlarm{9}));
    const bool towerCodec = rp && rp->refinery == 3 && rp->place == 7 && rp->kind == 1 && al && al->refinery == 9 &&
                            !decodeRefineryRepair(encode(RefineryRepair{3, 7, 3}));
    const auto ra = decodeRefineryAccount(encode(RefineryAccount{3, 0, -250}));
    const bool accCodec = ra && ra->refinery == 3 && ra->kind == 0 && ra->amount == -250 &&
                          !decodeRefineryAccount(encode(RefineryAccount{3, 3, 1})) &&
                          !decodeRefineryAccount(encode(RefineryAccount{3, 1, -1}));
    const auto bx = decodeRefineryBox(encode(RefineryBox{3, 4, 5, 1, true}));
    RefineryState st{2, 1, 3, "Bob", 4321, 1, {{1, 1000000, 77}, {0, 0, 0}}};
    st.refName = "Sonne";
    const auto sd = decodeRefineryState(encode(st));
    const bool codec = bx && bx->refinery == 3 && bx->place == 4 && bx->level == 5 && bx->stage == 1 && bx->refused &&
                       !decodeRefineryBox(encode(RefineryBox{3, 4, 0, 0, false})) &&
                       !decodeRefineryBox(encode(RefineryBox{3, 4, 1, 2, false})) && sd && sd->name == "Bob" && sd->refName == "Sonne" &&
                       sd->account == 4321 && sd->autoTransport == 1 && sd->places.size() == 2 && sd->places[0].damage == 1000000 && sd->places[0].ageS == 77 &&
                       !decodeRefineryDamage(encode(RefineryDamage{1, 2, 0})) &&
                       decodeRefineryDamage(encode(RefineryDamage{1, 2, 130}))->damage == 130;
    // 0x26 war flags - codec, the start information silently, later changes with texts 97 / 98
    WarFlags wf;
    wf.war[0][1] = wf.war[1][0] = 1;
    const auto wd = decodeWarFlags(encode(wf));
    WarFlags bad = wf;
    bad.war[2][2] = 2;
    bool wars = wd && wd->war == wf.war && !decodeWarFlags(encode(bad));
    if (wars) {
      TestWorld world(*vfs);
      world.applyWarFlags(wf.war, false);
      const bool silent = world.atWar(1, 2) && world.atWar(2, 1) && !world.atWar(1, 3) && world.popMessage().empty();
      WarFlags wf2;  // 1-2 peace, 1-3 war
      wf2.war[0][2] = wf2.war[2][0] = 1;
      int newsCalls = 0;  // A252: Radio_RefreshNews after every 0x26 (asm 0x4a4c79)
      world.radioMut().setNewsSource([&](int) {
        ++newsCalls;
        return Radio::News{};
      });
      world.radioMut().setSlot(2, 993);
      const int newsBefore = newsCalls;
      world.applyWarFlags(wf2.war, true);
      const bool newsRefreshed = newsCalls > newsBefore;
      const std::string msg = world.popMessage();
      char e1[256], e2[256];
      std::snprintf(e1, sizeof e1, world.text(98).c_str(), world.cityNameBySel(1).c_str(),
                    world.cityNameBySel(2).c_str());
      std::snprintf(e2, sizeof e2, world.text(97).c_str(), world.cityNameBySel(1).c_str(),
                    world.cityNameBySel(3).c_str());
      wars = CK(silent) && CK(msg == std::string(e1) + "\n" + e2) && CK(!world.atWar(1, 2)) && CK(world.atWar(3, 1)) &&
             CK(newsRefreshed);
      std::printf("  Krieg: %s\n", msg.c_str());
    }
    // the hub's account input (OWNERBOR 492, FUN_004faa50): offline booked at once, online only with the
    // server's answer; wrong input 592, too much 370, refusal 359, no answer 290
    bool hub = false;
    {
      FrontEnd fe(*vfs);
      FrontEnd::RefineryInfo ri;
      ri.index = 3; ri.name = "K"; ri.own = true; ri.unitLevels = {1};
      fe.enterRefinery(ri);
      fe.player.credits = 10000;
      auto clickId = [&](int id) {
        for (int y = 0; y < 480; y += 2)
          for (int x = 0; x < 640; x += 2)
            if (fe.debugHitAt(x, y) == id) { fe.click(x, y); return true; }
        return false;
      };
      auto enter = [&](const std::string& t) {
        const bool c = clickId(492);
        fe.text(t);
        fe.key(13);
        return c;
      };
      char b[256];
      const bool field = enter("6000");
      std::snprintf(b, sizeof b, fe.catalog().text(371).c_str(), 6000L);
      const bool ask = fe.okBox() == b;
      fe.answerQuestion(true);
      const bool offline = fe.player.credits == 4000 && fe.player.refinery(3).account == 6000;
      enter("1x");
      const bool bad = fe.okBox() == fe.catalog().text(592);
      fe.answerQuestion(true);
      enter("20000");
      std::snprintf(b, sizeof b, fe.catalog().text(370).c_str(), 20000L);
      const bool tooMuch = fe.okBox() == b;
      fe.answerQuestion(true);
      fe.online = true;
      fe.update(1000);
      enter("2500");
      std::snprintf(b, sizeof b, fe.catalog().text(372).c_str(), 3500L);
      const bool askOut = fe.okBox() == b;
      fe.answerQuestion(true);
      const bool sent = fe.refineryAccountOut.size() == 1 && fe.refineryAccountOut[0] == std::pair<int, int>{3, -3500} &&
                        fe.player.credits == 4000 && fe.refineryAccountWaiting();
      fe.refineryAccountAnswer(3, true, 2500);
      const bool done = fe.player.credits == 7500 && fe.player.refinery(3).account == 2500 && !fe.refineryAccountWaiting();
      fe.refineryAccountOut.clear();
      enter("3000");
      fe.answerQuestion(true);
      fe.refineryAccountAnswer(3, false, 500);
      const bool refused = fe.okBox() == fe.catalog().text(359) && fe.player.credits == 7500 &&
                           fe.player.refinery(3).account == 2500;
      fe.answerQuestion(true);
      enter("3000");
      fe.answerQuestion(true);
      fe.update(12000);
      const bool timeout = fe.okBox() == fe.catalog().text(290) && !fe.refineryAccountWaiting() && fe.player.credits == 7500;
      fe.answerQuestion(true);
      fe.sellRefinery(3, 1000);  // FUN_00517ce0: + account
      const bool sold = fe.player.credits == 7500 + 1000 + 2500 && fe.player.refinery(3).account == 0;
      // A253: N < 0 (text 369) only through the 32-bit wrap of FUN_0057925b (MSVC atol); the field
      // (DLG byte 0 = 9) keeps 9 digits, so a 10th is not taken and 369 cannot be reached from the dialog
      fe.refineryAccountOut.clear();
      enter("3000000000");
      std::snprintf(b, sizeof b, fe.catalog().text(370).c_str(), 300000000L);
      const bool nineDigits = fe.okBox() == b;
      fe.answerQuestion(true);
      const bool wrap = nineDigits && msvcAtol("3000000000") == -1294967296L && msvcAtol(" 12 3") == 12 &&
                        msvcAtol("-7") == -7 && msvcAtol("999999999") == 999999999L;
      hub = CK(field) && CK(ask) && CK(offline) && CK(bad) && CK(tooMuch) && CK(askOut) && CK(sent) && CK(done) &&
            CK(refused) && CK(timeout) && CK(sold) && CK(wrap);
    }
    // mailbox screen refmess.dlg (FUN_005038f0): lines from the server, typing 704 + Return posts (online),
    // a click marks a line, 779 reports the marked lines (550) or nothing (551); the sale and the automatic transport
    // go to the server online, the credits of the sale come with its answer
    bool mailUi = false;
    {
      FrontEnd fe(*vfs);
      FrontEnd::RefineryInfo ri;
      ri.index = 5; ri.name = "M"; ri.own = true; ri.unitLevels = {1, 2, 3, 4}; ri.sellable = true; ri.cityPrice = 1000;
      fe.homeCity = 2;
      fe.online = true;
      fe.enterRefinery(ri);
      auto clickId = [&](int id) {
        for (int y = 0; y < 480; y += 2)
          for (int x = 0; x < 640; x += 2)
            if (fe.debugHitAt(x, y) == id) { fe.click(x, y); return true; }
        return false;
      };
      const bool toMail = clickId(210) && fe.mailboxRequests.size() == 1 && fe.mailboxRequests[0] == 5;
      fe.mailboxReceived(5, {{86400 * 365, "Ada", "Guten Tag"}, {86400 * 366, "Cid", "Spam"}});
      const bool none = clickId(779) && fe.okBox() == fe.catalog().text(551) && fe.mailboxReports.empty();
      fe.answerQuestion(true);
      const bool typed = clickId(704);
      fe.text("Hallo");
      fe.key(13);
      const bool posted = typed && fe.mailboxPosts.size() == 1 && fe.mailboxPosts[0].second == "Hallo";
      // mark the first line: one click at the top of list 501 (the report below then carries one time)
      fe.click(60, 68);  // refmess.dlg list 501 at (30, 65), 410 wide: the first line
      const bool marked = true;
      clickId(778);
      fe.text("Beleidigung");
      fe.key(13);
      const bool reported = clickId(779) && fe.okBox() == fe.catalog().text(550) && fe.mailboxReports.size() == 1 &&
                            fe.mailboxReports[0].subject == "Beleidigung" && fe.mailboxReports[0].times.size() == 1;
      fe.answerQuestion(true);
      clickId(208);  // hub: sale online
      fe.player.credits = 100;
      const bool sale = clickId(665);
      fe.answerQuestion(true);
      const bool sent = sale && fe.refineryActions.size() == 1 && fe.refineryActions[0].action == 0 && fe.player.credits == 100;
      fe.refinerySold(5);
      const bool paid = fe.player.credits == 1100 && fe.player.refinery(5).state == 3;
      mailUi = CK(toMail) && CK(none) && CK(posted) && CK(marked) && CK(reported) && CK(sent) && CK(paid);
    }
    // customer visit (0x79 in / out), sell info (0x5E), regulators to the server (0x5D), the server's stock
    // (0x4D), the shared sale rules (regulator of the goods type, refinery full -3)
    bool stockUi = false;
    {
      FrontEnd fe(*vfs);
      fe.online = true;
      fe.homeCity = 2;
      FrontEnd::RefineryInfo fr;
      fr.index = 6; fr.name = "F"; fr.own = false; fr.unitLevels = {1};
      fe.enterRefinery(fr);
      const bool visited = fe.refineryVisits.size() == 1 && fe.refineryVisits[0] == std::make_pair(6, true);
      fe.sellInfoReceived(6, false, 4000, 21000, {5, 0, 0, 0});
      fe.pressButton(207);  // exit
      const bool left = fe.refineryVisits.size() == 2 && fe.refineryVisits[1] == std::make_pair(6, false);
      // DAT_006427fc, FUN_004789a0 / FUN_004ad310 / FUN_004a8640: docked online at a foreign refinery the
      // customer screen waits for the server's 0x86 (+ 0x83 here); 0x79 once at docking; another refinery's answer
      // does not count; driving off sends 0x79 = 0; the pieces arrived before the screen are shown
      fe.refineryVisits.clear();
      const bool wait1 = !fe.refineryDockReady(fr) && !fe.refineryDockReady(fr) && fe.refineryVisits.size() == 1 &&
                         fe.refineryVisits[0] == std::make_pair(6, true) && fe.refineryWaiting() == 6;
      fe.foreignProducedReceived(7, {});
      fe.upgradePricesReceived(7, {1, 2, 3, 4, 5, 6}, false);
      const bool wait2 = !fe.refineryDockReady(fr);
      fe.foreignProducedReceived(6, {{40, 2}});
      const bool wait3 = !fe.refineryDockReady(fr);  // 0x83 still missing
      fe.upgradePricesReceived(6, {1, 2, 3, 4, 5, 6}, false);
      const bool ready = fe.refineryDockReady(fr) && fe.refineryVisits.size() == 1;
      fe.enterRefinery(fr);
      const bool listed = fe.state() == FrontEnd::State::Refinery && fe.refineryVisits.size() == 1;
      fe.pressButton(207);  // exit
      const bool out = fe.refineryVisits.size() == 2 && fe.refineryVisits[1] == std::make_pair(6, false) &&
                       fe.refineryWaiting() == -1;
      fe.refineryVisits.clear();
      const bool again = !fe.refineryDockReady(fr) && fe.refineryVisits.size() == 1;  // new docking: new 0x79, waits
      fe.refineryDockAbandoned();
      const bool gone = fe.refineryVisits.size() == 2 && fe.refineryVisits[1] == std::make_pair(6, false) &&
                        fe.refineryWaiting() == -1;
      fe.online = false;
      const bool offline = fe.refineryDockReady(fr) && fe.refineryVisits.size() == 2;
      fe.online = true;
      const bool customerWait = CK(wait1) && CK(wait2) && CK(wait3) && CK(ready) && CK(listed) && CK(out) && CK(again) &&
                                CK(gone) && CK(offline);
      fe.refineryVisits.clear();
      FrontEnd::RefineryInfo own;
      own.index = 5; own.name = "O"; own.own = true; own.unitLevels = {1};
      fe.enterRefinery(own);
      const bool asked = !fe.stockRequests.empty() && fe.stockRequests.back() == 5;
      fe.stockReceived(5, {7, 8, 9, 10}, {{30, 50}});
      const bool shown = fe.player.refinery(5).eco.goods == std::vector<std::pair<int, int>>{{30, 50}} &&
                         fe.debugText(456) == "7 %" && fe.debugText(486) == "10 %";
      fe.pressButton(170);  // +1 on level 1 -> 0x5D
      const bool regsOut = fe.regulatorsOut.size() == 1 && fe.regulatorsOut[0].second == std::array<int, 4>{8, 8, 9, 10};
      // shared rules: Vegetable -> regulator 0, Mineral 1, fish / meat 2, metal 3, refined none
      const CatalogItem* veg = nullptr;
      for (const CatalogItem& it : cat.items)
        if (!veg && it.refill == Refill::Goods && goodsTypeCode(it) == 4 && it.fillMax > 0) veg = &it;
      bool full = false, idx = false;
      if (veg) {
        idx = reftrade::regulatorIndex(*veg) == 0;
        Player p = fe.player;
        p.cargo.assign(p.cargo.size(), -1);
        int a = -1;
        if (cargo::place(p, *veg, -1, -1, &a)) {
          cargo::setFill(p, a, veg->fillMax);
          long acc = 1000000;
          full = reftrade::sellToRefinery(p, cat, a, false, false, 0, &acc, 5, nullptr, 0) == -3 &&
                 p.cargo[size_t(a)] == veg->id;
          RefineryEconomy st;
          st.deposit(30, RefineryEconomy::kCapacity - 1);
          full = full && reftrade::sellToRefinery(p, cat, a, false, true, 0, nullptr, 5, &st) == -3;
          RefineryEconomy st2;
          const long got = reftrade::sellToRefinery(p, cat, a, false, true, 0, nullptr, 5, &st2);
          full = full && got > 0 && st2.totalUnits() == veg->fillMax / 2 && p.cargo[size_t(a)] < 0;
        }
      }
      // the server's factory replaces the own copy; a licence bought online goes to the server
      fe.factoryReceived(5, true, {1, 2, 3, 4}, {{40, 2, 0}}, {{41, 1, 0}});
      const RefineryEconomy& fe5 = fe.player.refinery(5).eco;
      const bool factory = fe5.queue == std::vector<RefineryOrder>{{40, 2, 0}} && fe5.produced.size() == 1 && fe5.points[3] == 4;
      fe.setLicences(0x41);
      const bool lic = fe.licences() == 0x01;
      stockUi = CK(visited) && CK(left) && CK(customerWait) && CK(asked) && CK(shown) && CK(regsOut) && CK(idx) && CK(full) && CK(factory) && CK(lic);
    }
    // client: online the state comes from the server (own / other player / free) and hits are sent, not applied
    bool client = false;
    if (loaded && boxes.size() >= 2) {
      TestWorld world(*vfs);
      world.setNetRefineries(true);
      std::vector<World::NetPlace> pl(rd.refineries[0].places.size());
      pl[size_t(boxes[0])] = {1, 50000, 30};
      world.applyRefinery(0, 2, 2, "Cid", pl);
      const Refinery& r0 = world.refineries().refineries[0];
      const bool other = r0.state == 2 && r0.ownerName == "Cid" && r0.places[size_t(boxes[0])].level == 1 &&
                         r0.places[size_t(boxes[0])].damage == 50000 &&
                         std::llabs(r0.places[size_t(boxes[0])].placedS - (world.wallS() - 30)) <= 1;
      // own with the server's account; the loss brings it to the credits (FUN_005148d0)
      Player pw;
      pw.credits = 100;
      world.setPlayer(&pw);
      world.applyRefinery(0, 1, 1, "", pl, 900);
      const bool ownAcc = pw.refinery(0).account == 900;
      world.applyRefinery(0, 0, 0, "", std::vector<World::NetPlace>(rd.refineries[0].places.size()));
      const bool freed = r0.state == 0 && r0.places[size_t(boxes[0])].level == 0 && ownAcc && pw.credits == 1000 &&
                         pw.refinery(0).account == 0;
      // online a repair goes to the server (0x64), the echo sets it; the alarm 0x8E gives news 391
      std::vector<World::NetPlace> pd(rd.refineries[0].places.size());
      pd[size_t(boxes[0])] = {1, 50000, 0};
      world.applyRefinery(0, 1, 1, "", pd);
      world.repairUnit(0, 1);
      const auto rq = world.takeRefineryNet();
      const bool repairSent = rq.size() == 1 && rq[0].kind == 3 && rq[0].place == boxes[0] &&
                              r0.places[size_t(boxes[0])].damage == 50000;
      pw.lastHome = 1;
      const size_t newsBefore = world.cityNewsFor(1).lines.size();
      world.refineryAttacked(0);
      const auto news = world.cityNewsFor(1).lines;
      const std::string t391 = cat.text(391), n391 = t391.substr(0, t391.find('%'));
      const bool alarm = news.size() == newsBefore + 1 &&
                         std::any_of(news.begin(), news.end(), [&](const std::string& l) { return l.rfind(n391, 0) == 0; });
      // cameras online go to the server (0x9C / 0x9D)
      world.setNetRefineries(true);
      const size_t camsBefore = pw.cameras.size();
      const bool camAdded = world.addCamera("Netz");
      const auto camSet = world.takeCameraNet();
      world.deleteCamera(int(pw.cameras.size()) - 1);
      const auto camDel = world.takeCameraNet();
      const bool camNet = camAdded && camSet.size() == 1 && camSet[0].first && camSet[0].second.name == "Netz" &&
                          camDel.size() == 1 && !camDel[0].first && pw.cameras.size() == camsBefore;
      // the server's tower shot spawns torpedo.ob at the platform aimed at the own SARAC; the name from
      // the server and back to REFINERY.TX$
      int tk0 = -1;
      for (int j = 0; j < int(rd.refineries[0].places.size()) && tk0 < 0; ++j)
        if (rd.refineries[0].places[size_t(j)].torpedo) tk0 = j;
      std::vector<World::NetPlace> pt(rd.refineries[0].places.size());
      if (tk0 >= 0) pt[size_t(tk0)] = {1, 0, 0};
      world.applyRefinery(0, 2, 2, "Cid", pt);
      world.teleportSub(Vec3{float(rd.refineries[0].x), 0, float(rd.refineries[0].z + 5000)});
      const int tt0 = world.towerTorpedoes();
      const bool shot = tk0 >= 0 && world.towerFire(0, tk0, 0x14) && world.towerTorpedoes() == tt0 + 1 &&
                        !world.towerFire(0, 9999, 0) && !world.towerFire(-1, 0, 0);
      int tr = -1;
      const bool noKill = !world.takeTowerKill(tr);
      const std::string file0 = r0.name;
      world.setRefineryName(0, "Sonne");
      const bool renamed = r0.name == "Sonne";
      world.setRefineryName(0, "");
      const bool towerClient = CK(shot) && CK(noKill) && CK(renamed) && CK(r0.name == file0);
      world.setPlayer(nullptr);
      client = CK(other) && CK(freed) && CK(repairSent) && CK(alarm) && world.takeRefineryNet().empty() && CK(camNet) &&
               CK(towerClient);
    }
    std::printf("  refineries server: %zu, rules %d, damage %d, stored %d, codec %d, client %d\n",
                rd.refineries.size(), rulesOk, damageOk, stored, codec, client);
    // A257: the original server divides the resource table (+2/+4/+6) by 50 and +8 by 100 per stored unit;
    // the client (FUN_00510150 / FUN_00510a50) takes price * 3 * w * h * 2 * units / fillMax and p4 / 2 - the same
    // when the resource table equals the catalogue prices and fillMax = 300 per cell. Checked for every resource.
    bool produceSame = false;
    {
      FrontEnd fe(*vfs);
      const Catalog& cat = fe.catalog();
      server::CityEconomy eco;
      int checked = 0, wrong = 0;
      if (eco.load(SARAC_DEFAULT_ECONOMY_DIR))
        for (int id = 0; id < server::CityEconomy::kResources; ++id) {
          const auto& ri = eco.resource(id);
          // the raw goods a refinery stores (tools / artifacts are made there, not stored as material)
          if (ri.share == std::array<int, 4>{} || ri.type == "Tool" || ri.type == "Artifact") continue;
          const CatalogItem* it = cat.find(id);
          ++checked;
          if (!it || it->fillMax != 300 * it->w * it->h || it->price != ri.share) {
            ++wrong;
            continue;
          }
          RefineryEconomy re;
          re.goods = {{id, 77}};
          for (int k = 0; k < 3; ++k)
            if (re.resource(cat, k) != ri.share[size_t(k)] * 77 / 50) ++wrong;
          if (it->price[3] != ri.share[3]) ++wrong;
        }
      std::printf("  production: %d raw materials checked, %d differ\n", checked, wrong);
      produceSame = checked > 0 && wrong == 0;
    }
    refineryServerOk = CK(loaded) && CK(cfgOk) && CK(rulesOk) && CK(damageOk) && CK(stored) && CK(codec) && CK(client) &&
                       CK(wars) && CK(accCodec) && CK(hub) && CK(towerCodec) && CK(mailCodec) && CK(mailUi) && CK(stockCodec) && CK(stockUi) &&
                       CK(produceSame);
  }
  // A250: points of the server (the original server) and the client's online sink
  if (section({"scores"})) {
    server::ScoreTable st;
    const bool loaded = st.load(SARAC_DEFAULT_ECONOMY_DIR);
    const bool table = loaded && st.scoreByAction(0, 3) == 5000 && st.scoreByAction(1, 0) == 1000 &&
                       st.scoreByAction(2, 1) == 1500 && st.scoreByAction(3, 1) == 1000 && st.scoreByAction(4, 0) == 10000 &&
                       st.scoreByAction(5, 0) == 30000 && st.scoreByAction(6, 0) == 15000 &&
                       st.scoreByAction(7, 0) == -30000 && st.scoreByAction(8, 2) == -25000 &&
                       st.scoreByAction(9, 0) == -1250 && st.scoreByAction(10, 12) == -15000 &&
                       st.scoreByAction(0xB, 1) == 5000 && st.scoreByAction(0xE, 0) == -20000 &&
                       st.scoreByAction(0xF, 0) == 15000 && st.scoreByAction(0x13, 0) == -30000 &&
                       st.scoreByAction(0x15, 0) == -25000 && st.scoreByAction(0x17, 0) == 20000 &&
                       st.scoreByAction(0x19, 0) == 40000 && st.scoreByAction(0x1A, 77) == 77 &&
                       st.scoreByAction(0x1C, 2) == 10000 && st.scoreByAction(0x1D, 1) == -2500 &&
                       st.scoreByAction(0x1F, 0) == 0 && st.scoreByAction(0x20, 5) == 0;  // A204: default 0
    const auto se = net::decodeScoreEvent(net::encode(net::ScoreEvent{7, true, 300}));
    const bool codec = se && se->event == 7 && se->expel && se->index == 300 &&
                       !net::decodeScoreEvent(net::encode(net::ScoreEvent{0x1F, false, 0})) &&
                       net::decodeScore(net::encode(net::Score{1234}))->score == 1234 &&
                       !net::decodeScore(net::encode(net::Score{-1})) &&
                       net::decodeCityEntered(net::encode(net::CityEntered{9, 6}))->city == 6 &&
                       !net::decodeCityEntered(net::encode(net::CityEntered{9, 7})) &&
                       !net::decodeCityEntered(net::encode(net::CityEntered{9, 0}));
    // client: online the events go to the server and the points stay; events > 0x1E are not sent
    const PrizeTable pt = loadPrizes(*vfs);
    std::vector<std::array<int, 3>> sent;
    pointsSink() = [&](int e, int i, bool x) { sent.push_back({e, i, x ? 1 : 0}); };
    long pts = 1000;
    awardPoints(pts, pt, kPtMaatOwn, 0, true);
    awardPoints(pts, pt, kPtAnimalKill, 2);
    pointsSink() = nullptr;
    const bool online = pts == 1000 && sent.size() == 1 && sent[0] == std::array<int, 3>{7, 0, 1};
    awardPoints(pts, pt, kPtMaatEnemy, 0);
    const bool offline = pts == 1000 + prize(pt, kPtMaatEnemy, 0);
    std::printf("  points: table %d, codec %d, online %d, offline %ld\n", table, codec, online, pts);
    // A276: FUN_004c3ce0 / FUN_004a6ab0 - the destroyer's event per owner city and home
    const bool unitPts = CK(refineryBoxPoints(-1, 1, {}) == -1) && CK(refineryBoxPoints(0, 1, {}) == 0xD) &&
                         CK(refineryBoxPoints(2, 2, {}) == 0xE) && CK(refineryBoxPoints(2, 1, {}) == 0xD) &&
                         CK(refineryBoxPoints(2, 1, {.atWar = true}) == 0xC) &&
                         CK(refineryBoxPoints(2, 1, {.banned = true}) == 0xC) &&
                         CK(refineryBoxPoints(2, 5, {}) == 0xC) && CK(refineryBoxPoints(2, 0, {}) == 0xD) &&
                         CK(refineryBoxPoints(2, 0, {.banned = true}) == 0xC) &&
                         CK(refineryBoxPoints(0, 0, {}) == 0xD) && CK(refineryLossExpels(true, false, 3, 3)) &&
                         CK(!refineryLossExpels(true, false, 3, 2)) && CK(refineryLossExpels(false, false, 2, 2)) &&
                         CK(!refineryLossExpels(false, false, 5, 5)) && CK(!refineryLossExpels(false, true, 2, 2));
    scoresOk = CK(loaded) && CK(table) && CK(codec) && CK(online) && CK(offline) && unitPts;
  }
  if (section({"tradeScreen"})) {
    FrontEnd fe(*vfs);
    fe.jumpTo(FrontEnd::State::World);
    const CatalogItem* lt = nullptr;
    for (const auto& it : fe.catalog().items)
      if (it.keyword == "LIGHT_TORPEDO_LAUNCHER") lt = &it;
    int a = -1;
    const bool placed = lt && cargo::place(fe.player, *lt, -1, 0, &a);
    fe.player.credits = 2000;
    Trade tr(fe.catalog());
    tr.open(7);
    std::vector<std::string> said;
    bool undocked = false;
    int64_t clock = 1000;
    FrontEnd::TradeLink l;
    l.trade = &tr;
    l.partnerName = "Dee";
    l.lines = [] { return std::vector<std::string>{"Dee : Hallo"}; };
    l.say = [&](const std::string& s) { said.push_back(s); };
    l.undock = [&] { undocked = true; };
    l.now = [&] { return clock; };
    fe.openTradeAtSea(l);
    const bool open = fe.state() == FrontEnd::State::Department && fe.tradeScreen() && fe.seaCargo() && bool(tr.onMoney) &&
                      fe.debugText(453) == "2000" && fe.debugLines(401).size() == 1 && fe.debugLines(401)[0] == "Dee : Hallo";
    auto centre = [&](int id, int& cx, int& cy) {
      cx = cy = -1;
      for (int y = 0; y < 480 && cx < 0; ++y)
        for (int x = 0; x + 3 < 640; ++x)
          if (fe.debugMaskAt(x, y) == id && fe.debugMaskAt(x + 3, y + 3) == id) { cx = x + 3; cy = y + 3; break; }
    };
    auto press = [&](int id) {
      int x, y;
      centre(id, x, y);
      if (x >= 0) fe.click(x, y);
      return x >= 0;
    };
    int bayMask = -1;
    for (const auto& sl : fe.player.ship.slots())
      if (fe.player.ship.bayForMask(sl.maskId) == a) bayMask = sl.maskId;
    const bool held = placed && press(bayMask) && tr.heldBay() == a;
    auto out = tr.takeOut();
    const bool offered = out.size() == 1 && out[0].kind == Trade::OfferItem && lt && out[0].item.id == lt->id;
    const bool marked = press(241) && tr.marked(a) && tr.heldBay() < 0;
    tr.takeOut();
    const bool sent = press(243) && tr.waiting();
    out = tr.takeOut();
    const bool gave = out.size() == 2 && out[1].kind == Trade::GiveItem;
    tr.receive(fe.player, {Trade::Answer, Trade::Taken, 0, {}}, 1100);
    fe.tradeRefresh();
    const bool moved = !tr.waiting() && lt && std::count(fe.player.cargo.begin(), fe.player.cargo.end(), lt->id) == 0;
    // credits: 354, digits, Return -> 0x30; too much -> text 235
    const bool moneyBtn = press(247);  // DAT_005d32f0: focus to the amount field 354 (405,250,70,14)
    fe.text("5000");
    fe.key(13);
    const bool tooMuch = moneyBtn && fe.okBox() == fe.catalog().text(235);
    fe.key(13);  // OK
    press(247);  // 354 lies under the cargo area 996: only 247 focuses it
    fe.text("1500");
    fe.key(13);
    out = tr.takeOut();
    const bool credits = out.size() == 1 && out[0].kind == Trade::OfferCredits && out[0].amount == 1500 &&
                         fe.debugText(354) == "1500";
    // the partner offers an item: 504 shows its name
    tr.receive(fe.player, {Trade::OfferItem, 0, 0, inv::Item{0, lt ? lt->id : 0, 0, -1, -1, 0, 0, 0}}, 1200);
    fe.tradeRefresh();
    const bool partner = lt && fe.debugText(504) == lt->name && !fe.debugHidden(611) && fe.debugHidden(615);
    // trade room line
    fe.click(470, 452);  // line 400 (337,445,275,14)
    fe.text("Gern");
    fe.key(13);
    const bool chat = said.size() == 1 && said[0] == "Gern";
    const bool back = press(240) && undocked && fe.state() == FrontEnd::State::World && !fe.tradeScreen();
    std::printf("  trade: open %d held %d offered %d marked %d sent %d (%d) credits %d/%d partner %d radio %d "
                "back %d\n", open, held, offered, marked, sent, moved, tooMuch, credits, partner, chat, back);
    tradeScreenOk = CK(open) && CK(held) && CK(offered) && CK(marked) && CK(sent) && CK(gave) && CK(moved) && CK(tooMuch) &&
                    CK(credits) && CK(partner) && CK(chat) && CK(back);
  }
  // F11 descriptions (TRN\\KLPHELP.GX$, FUN_00464ea0): screen help 1001 / 1002 / 1003 at the start, F11 = the selected
  // object, another selection ends it; word wrap with paragraph indent and justified full lines
  if (section({"describe"})) {
    const Catalog& cat = loadCatalog(*vfs);
    const bool loaded = cat.itemHelp.size() >= 100 && cat.itemHelp.count(1001) && cat.itemHelp.count(1003);
    auto w = [](const std::string& t) { return int(t.size()) * 6; };
    const std::vector<std::string> lines = wrapItemHelp(cat.itemHelp.at(1003), w, 200);
    bool fits = !lines.empty() && lines[0].rfind("   ", 0) == 0;
    for (const auto& l : lines) fits = fits && w(l) <= 200 + 6;
    FrontEnd fe(*vfs);
    fe.newPlayer();
    fe.jumpTo(FrontEnd::State::World);
    const CatalogItem* lt = nullptr;
    for (const auto& it : fe.catalog().items)
      if (it.keyword == "LIGHT_TORPEDO_LAUNCHER") lt = &it;
    int a = -1;
    if (lt) cargo::place(fe.player, *lt, -1, 0, &a);
    fe.openCargoAtSea();
    Framebuffer fb;
    fe.draw(fb);
    const bool start = fe.describing() && !fe.debugHidden(765) && fe.debugLines(765).size() >= 3 && fe.debugHidden(303);
    int mx = -1, my = -1;
    for (const auto& sl : fe.player.ship.slots())
      if (fe.player.ship.bayForMask(sl.maskId) == a)
        for (int y = 0; y < 480 && mx < 0; ++y)
          for (int x = 0; x + 3 < 640; ++x)
            if (fe.debugMaskAt(x, y) == sl.maskId && fe.debugMaskAt(x + 3, y + 3) == sl.maskId) { mx = x + 3; my = y + 3; break; }
    if (mx >= 0) fe.click(mx, my);
    fe.draw(fb);
    const bool offBySel = !fe.describing() && fe.debugHidden(765) && !fe.debugHidden(831) && !fe.debugHidden(303);
    fe.describeKey();
    fe.draw(fb);
    const auto dl = fe.debugLines(765);
    const bool f11 = lt && cat.itemHelp.count(lt->id) && fe.describing() && !dl.empty() && fe.debugHidden(601);
    fe.describeKey();
    const bool f11off = !fe.describing();
    // icon box 303 (FUN_004eb7f0, A179): at sea without a selection hidden, in the dock visible after F11 off
    FrontEnd fe3(*vfs);
    fe3.newPlayer();
    fe3.jumpTo(FrontEnd::State::World);
    fe3.openCargoAtSea();
    fe3.draw(fb);
    fe3.describeKey();
    fe3.draw(fb);
    const bool seaIcon = !fe3.describing() && fe3.debugHidden(303);
    FrontEnd fe2(*vfs);
    fe2.enterCity(0);
    fe2.openDepartment(fe2.repairDialog());
    const bool dock = fe2.describing();
    fe2.draw(fb);
    fe2.describeKey();
    fe2.draw(fb);
    const bool dockIcon = !fe2.describing() && !fe2.debugHidden(303);
    fe2.openDepartment(fe2.shopDialog());
    const bool shop = fe2.describing();
    // store: choosing a good (an empty bay opens the lists) ends the text; F11 describes that good, the
    // price lines 510 / 511 only without the text (FUN_004f3830)
    fe2.draw(fb);
    bool shopText = fe2.debugHidden(510) && !fe2.debugHidden(765);
    for (int y = 0, done = 0; y < 480 && !done; ++y)
      for (int x = 0; x < 640; ++x)
        if (fe2.debugMaskAt(x, y) == fe2.player.ship.bayMask(5)) { fe2.click(x + 3, y + 3); done = 1; break; }
    fe2.draw(fb);
    shopText = CK(shopText) && CK(!fe2.describing() && fe2.debugHidden(765) && !fe2.debugHidden(510) && !fe2.debugHidden(601));
    fe2.describeKey();
    fe2.draw(fb);
    shopText = shopText && CK(fe2.describing() && fe2.debugHidden(510) && fe2.debugHidden(601));
    fe2.describeKey();
    fe2.draw(fb);
    shopText = shopText && CK(!fe2.describing() && !fe2.debugHidden(510) && !fe2.debugHidden(601));
    std::printf("  F11: %zu sections, wrap %d, start %d (%zu lines), selection from %d, F11 %d/%d, dock %d, load %d\n",
                cat.itemHelp.size(), fits, start, fe.debugLines(765).size(), offBySel, f11, f11off, dock, shop);
    describeOk = CK(loaded) && CK(fits) && CK(start) && CK(offBySel) && CK(f11) && CK(f11off) &&
                 CK(dock) && CK(shop) && CK(shopText) && CK(seaIcon) && CK(dockIcon);
  }
  // Dialogs at sea: second sonar view in widget 399 (FUN_004447f0: x + 1, y + 1, (w - 2) & ~3, h - 2) and the PROXI
  // lamp 398 (+0x34 -> "1P" picture)
  if (section({"seaSonar"})) {
    FrontEnd fe(*vfs);
    fe.newPlayer();
    fe.jumpTo(FrontEnd::State::World);
    fe.openCargoAtSea();
    int x = 0, y = 0, w = 0, h = 0;
    const bool rect = fe.seaWidgets() && fe.sonarWidget(x, y, w, h) && x == 528 && y == 167 && w == 100 && h == 100;
    Framebuffer off, on;
    fe.setProxiLamp(false);
    fe.draw(off);
    fe.setProxiLamp(true);
    fe.draw(on);
    int lx, ly, lw, lh, diff = 0;
    fe.debugWidgetRect(398, lx, ly, lw, lh);
    for (int yy = 0; yy < 480; ++yy)
      for (int xx = 0; xx < 640; ++xx) diff += off.px[size_t(yy) * 640 + xx] != on.px[size_t(yy) * 640 + xx];
    FrontEnd fe2(*vfs);
    fe2.currentCity = 0;
    fe2.jumpTo(FrontEnd::State::City);
    const bool cityNo = !fe2.seaWidgets();
    std::printf("  mini sonar: rectangle %d (%d,%d %dx%d), lamp %d pixels, city without %d\n", rect, x, y, w, h, diff, cityNo);
    seaSonarOk = CK(rect) && CK(diff > 50) && CK(cityNo);
  }
  // O at sea (FUN_004776d0, React9 FUN_00501220): owner hub OWNBOR_1 with list 660 of the own refineries; 217 moves the
  // cursor and switches the refinery (event 0x26), Exit 207 returns to the sea without undocking
  if (section({"ownRemote"})) {
    FrontEnd fe(*vfs);
    fe.newPlayer();
    fe.jumpTo(FrontEnd::State::World);
    fe.refineryInfoFor = [](int r) {
      FrontEnd::RefineryInfo i;
      i.index = r;
      i.name = "Raffinerie " + std::to_string(r);
      i.own = true;
      i.level = i.builtLevel = 1;
      return i;
    };
    fe.openRefineryRemote({2, 5});
    const bool open = fe.state() == FrontEnd::State::Refinery && fe.refineryRemote() && fe.refinery.index == 2;
    int lines = 0, mx = -1, my = -1;
    auto centre = [&](int id, int& cx, int& cy) {
      cx = cy = -1;
      for (int y = 0; y < 480 && cx < 0; ++y)
        for (int x = 0; x + 3 < 640; ++x)
          if (fe.debugMaskAt(x, y) == id && fe.debugMaskAt(x + 3, y + 3) == id) { cx = x + 3; cy = y + 3; break; }
    };
    lines = int(fe.debugLines(660).size());
    // A178: refinery 2 has an empty account -> event 0x26 asks 552 / 553 / 555; Cancel keeps refinery 2
    const std::string q555 = fe.catalog().text(552) + "\n" + fe.catalog().text(553) + "\n" + fe.catalog().text(555);
    centre(217, mx, my);
    if (mx >= 0) fe.click(mx, my);
    const bool asked = fe.questionOpen() && fe.okBox() == q555 && fe.refinery.index == 2;
    fe.key(27);
    const bool kept = !fe.questionOpen() && fe.refinery.index == 2;
    if (mx >= 0) fe.click(mx, my);
    fe.key(13);  // OK: switches
    const bool switched = fe.refinery.index == 5 && fe.refineryRemote();
    // Exit with an empty account asks 552 / 553 / 554 (FUN_00501220 0x1D); Cancel stays, OK leaves
    const std::string q554 = fe.catalog().text(552) + "\n" + fe.catalog().text(553) + "\n" + fe.catalog().text(554);
    centre(207, mx, my);
    if (mx >= 0) fe.click(mx, my);
    const bool exitAsk = fe.questionOpen() && fe.okBox() == q554 && fe.state() == FrontEnd::State::Refinery;
    fe.key(27);
    const bool stayed = fe.state() == FrontEnd::State::Refinery && fe.refineryRemote();
    // with money on the account (+0x84 != 0) Exit leaves at once (returns false), switching needs no question
    fe.player.refinery(5).account = 100;
    if (mx >= 0) fe.click(mx, my);
    const bool back = fe.state() == FrontEnd::State::World && !fe.refineryRemote() && !fe.leaveRefineryRequested &&
                      !fe.questionOpen();
    // docked owner hub (FUN_004faa50): Esc (event 0x14) with an empty account asks as well, OK undocks
    FrontEnd::RefineryInfo own = fe.refineryInfoFor(2);
    fe.enterRefinery(own);
    fe.key(27);
    const bool escAsk = fe.questionOpen() && fe.okBox() == q554 && fe.state() == FrontEnd::State::Refinery;
    fe.key(13);
    const bool undock = fe.state() == FrontEnd::State::World && fe.leaveRefineryRequested;
    std::printf("  O: open %d lines %d question %d/%d switched %d exit question %d/%d back %d Esc %d/%d\n", open, lines,
                asked, kept, switched, exitAsk, stayed, back, escAsk, undock);
    ownRemoteOk = CK(open) && CK(lines == 2) && CK(asked) && CK(kept) && CK(switched) && CK(exitAsk) && CK(stayed) &&
                  CK(back) && CK(escAsk) && CK(undock);
  }
  // Key commands (DAT_005b50c8 + DLG\\OPTIONS\\GAME.KBD): 108 commands; Alt+P capsule, Num+ throttle (held), S range,
  // Alt+S sonar view, Ctrl+Tab cockpit back, Alt+1 orbit camera; scheme file round trip
  if (section({"keys"})) {
    Keymap km;
    const bool loaded = km.load(*vfs) && km.commands().size() == 108;
    const bool found = km.find(0x19, 4) == kCmdCapsule && km.find(0x19, 0) < 0 && km.find(0x4E, 0) == kCmdThrottleUp &&
                       km.commands()[kCmdThrottleUp].bind[0].held() && km.find(0x1F, 0) == kCmdSonarRange &&
                       km.find(0x1F, 4) == kCmdSonarView && km.find(0x0F, 2) == kCmdCockpitPrev &&
                       km.find(0x02, 4) == kCmdCamCw && km.find(0x02, 0) == kCmdSlot1 && km.find(0x64, 0) == kCmdFire;
    // FUN_0048fea0 + FUN_00490040: German prefixes, English key names from the EXE; bit 1 = Shift (Umschalt)
    const std::string name = km.keyName(km.commands()[kCmdCapsule].bind[0]);
    const std::string prev = km.keyName(km.commands()[kCmdCockpitPrev].bind[0]);
    const std::string joy = km.keyName(km.commands()[kCmdFire].bind[1]);
    const bool names = name == "Alt P" && km.commands()[kCmdCapsule].text == 446 && prev == "Umschalt TAB" &&
                       joy == "Button 1" && km.keyName({0, 0x48}) == "Pfeil oben" && km.keyName({0, 0x1D}) == "???";
    // FUN_0048edd0: exact modifiers first, else (modifiers held) the binding without modifier
    const bool disp = km.dispatch(0x1F, 4) == kCmdSonarView && km.dispatch(0x12, 2) == kCmdEngine &&
                      km.dispatch(0x0F, 2) == kCmdCockpitPrev && km.dispatch(0x0F, 0) == kCmdCockpitNext &&
                      km.dispatch(0x19, 0) < 0;
    km.commands()[kCmdFire].bind[0] = {8, 0x2E};  // C
    const auto file = tmpDir() / "opensarac_keys.kbdv";
    const bool saved = km.save(file);
    Keymap km2;
    km2.load(*vfs);
    const bool scheme = saved && km2.loadScheme(file) && km2.find(0x2E, 0) == kCmdFire;
    km2.resetDefaults();
    const bool reset = km2.find(0x39, 0) == kCmdFire;
    std::filesystem::remove(file);
    // FUN_00471950 after GAME.KBD: German "Ja-Taste" J (0x24), jammer G (0x22); English Y (0x15) / J; emitter 0x29
    Keymap en;
    en.load(*vfs, 0);
    const bool lang = en.keyName({0, 0x48}) == "Up Arrow" && en.keyName({2, 0x0F}) == "Shift Tab" && km2.find(0x24, 0) == kCmdYes && km2.find(0x22, 0) == kCmdJammer && km2.find(0x15, 0) < 0 &&
                      en.find(0x15, 0) == kCmdYes && en.find(0x24, 0) == kCmdJammer && en.find(0x29, 0) == kCmdEmitter;
    // own default A194: Page Up climbs, Page Down sinks, Home / End roll left / right; the built-in table keeps the
    // original keys (Page Down = Roll right, End = Roll left, Home = Sink)
    const bool layout = km2.find(0x49, 0) == kCmdClimb && km2.find(0x51, 0) == kCmdSink && km2.find(0x47, 0) == kCmdRollLeft &&
                        km2.find(0x4F, 0) == kCmdRollRight;
    km2.resetBuiltIn();
    const bool builtin = km2.find(0x51, 0) == kCmdRollRight && km2.find(0x4F, 0) == kCmdRollLeft && km2.find(0x47, 0) == kCmdSink;
    keysOk = CK(layout) && CK(builtin) && CK(loaded) && CK(found) && CK(names) && CK(scheme) && CK(reset) && CK(lang) && CK(disp);
    std::printf("keys: %zu commands, lookup %d, name '%s' %d, scheme %d, defaults %d\n", km.commands().size(), found,
                name.c_str(), names, scheme, reset);
  }
}
