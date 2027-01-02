// Self test: warehouse, docking, the ship, shipyard, cargo, life support, weapons
#include "core/math_constants.h"
#include "selftest/common.h"

void runShipCity() {
  // Warehouse: select "Waffen", first offered item, buy -> credits drop by its Gabriel price, bay filled.
  if (section({"shop"})) {
    FrontEnd fe(*vfs);
    fe.player.credits = 100000;
    const auto moneyDir = tmpDir() / "opensarac_money";
    std::filesystem::remove_all(moneyDir);
    std::filesystem::create_directories(moneyDir);
    fe.saveDir = moneyDir;
    fe.enterCity(0);
    fe.openDepartment(fe.shopDialog());
    const int before = fe.player.credits;
    int bx = -1, by = -1;         // buy button 224: centre of its mask region
    for (int y = 0; y < 480 && bx < 0; ++y)
      for (int x = 0; x < 640; ++x)
        if (fe.debugMaskAt(x, y) == 224) { bx = x + 3; by = y + 3; break; }
    auto centre = [&](int id, int& cx, int& cy) {
      cx = cy = -1;
      for (int y = 0; y < 480 && cx < 0; ++y)
        for (int x = 0; x < 640; ++x)
          if (fe.debugMaskAt(x, y) == id) { cx = x + 3; cy = y + 3; break; }
    };
    auto pick = [&](int bay) {  // click an empty bay: the selected field (FUN_004101d0)
      int cx, cy;
      centre(fe.player.ship.bayMask(bay), cx, cy);
      if (cx >= 0) fe.click(cx, cy);
    };
    // FUN_004f1320: without a picked field (mode 0) no lists (clicks on their places do nothing) and no buy button
    fe.click(60, 360 + 5 + 18 + 4);
    fe.click(270, 360 + 5 + 4);
    if (bx >= 0) fe.click(bx, by);
    const bool noField = fe.player.credits == before && cargo::itemCount(fe.player) == 0 && fe.okBox().empty() &&
                         fe.debugHidden(500) && fe.debugHidden(501) && fe.debugHidden(224) && fe.debugWidgetIcon(303).empty();
    pick(0);
    // category list (widget 500 at 50,360; rows of font 13 + gap 5 below a gap of 5, FUN_00566480) -> line 1 "Waffen"
    fe.click(60, 360 + 5 + 18 + 4);
    fe.click(270, 360 + 5 + 4);   // goods list (widget 501 at 260,360) -> first item
    const std::string icon303 = fe.debugWidgetIcon(303);  // FUN_004f4850: icon box shows the selected item
    if (bx >= 0) fe.click(bx, by);
    shopOk = noField && fe.player.credits == before - 6393 && fe.player.cargo[0] == 101 &&  // Gabriel, no home city -> foreign
             icon303.find("OBJECT\\ICO\\") == 0;
    // the purchase ends the selection (0x4f1ccb): a second click on buy does nothing
    if (bx >= 0) fe.click(bx, by);
    const bool sameField = fe.player.credits == before - 6393 && cargo::itemCount(fe.player) == 1 && fe.okBox().empty() &&
                           fe.debugHidden(500) && fe.debugHidden(224);
    shopOk = CK(shopOk) && CK(sameField);
    {  // salary (FUN_004c4590): 7205 s at sea with home city 2 -> 2 hours of rank column c6, record kind 5, rest 5 s
      FrontEnd fs(*vfs);
      const auto salaryDir = moneyDir / "salary";
      std::filesystem::create_directories(salaryDir);
      fs.saveDir = salaryDir;
      fs.homeCity = 2;
      fs.player.salaryRest = 7205;
      const int c0 = fs.player.credits;
      fs.jumpTo(FrontEnd::State::World);
      fs.update(1);
      const std::vector<MoneyRecord> mr = readMoney(salaryDir / "money.dat");
      const bool sold = !mr.empty() && mr.back().kind == 5 && mr.back().unit == 3 && mr.back().a == "Gabriel" &&
                        mr.back().sum == fs.player.credits - c0 && fs.player.salaryRest == 5 && mr.back().sum >= 0;
      std::printf("salary: credits %d -> %d, rest %d, record %d\n", c0, fs.player.credits, fs.player.salaryRest, sold);
      shopOk = CK(shopOk) && CK(sold);
    }
    // money records (FUN_004c3430 from FUN_004f1320 0x4f1c43 / 0x4f1cad): the launcher with sum 0, then the
    // continuation line with its content (text 523), the loaded shots and the price; the warehouse button 244 opens
    // the statement BSMONEY (FUN_004f04b0) with both rows
    {
      const std::vector<MoneyRecord> mr = readMoney(moneyDir / "money.dat");
      const bool recs = mr.size() == 1 + 1 && mr[0].a == "Gabriel" && mr[0].kind == 0 && mr[0].unit == 1 && mr[0].qty == 1 &&
                        mr[0].sum == 0 && mr[1].kind == 0x80 && mr[1].b == fe.catalog().text(523) && mr[1].sum == 6393 &&
                        mr[1].qty > 0;
      int mx = -1, my = -1;
      for (int y = 0; y < 480 && mx < 0; ++y)
        for (int x = 0; x < 640; ++x)
          if (fe.debugHitAt(x, y) == 244) { mx = x; my = y; break; }
      if (mx >= 0) { fe.pressAt(mx, my); fe.release(mx, my); }
      const std::vector<std::string> rows = fe.debugLines(402);
      // names wrap to their column (FUN_00503510), so a record can take several rows
      bool hasCity = false, hasSum = false;
      for (const std::string& r : rows) {
        hasCity = hasCity || r.find("Gabriel") != std::string::npos;
        hasSum = hasSum || r.find("\t6393") != std::string::npos;
      }
      const bool page = rows.size() >= 2 && hasCity && hasSum && fe.debugText(453) == std::to_string(fe.player.credits);
      std::printf("money records: %zu (kind %d / %d, sum %d / %d), statement rows %zu, page %d\n", mr.size(),
                  mr.empty() ? -1 : mr[0].kind, mr.size() > 1 ? mr[1].kind : -1, mr.empty() ? 0 : mr[0].sum,
                  mr.size() > 1 ? mr[1].sum : 0, rows.size(), page);
      shopOk = CK(shopOk) && CK(recs) && CK(page);
      // back to the warehouse (245)
      int cx = -1, cy = -1;
      for (int y = 0; y < 480 && cx < 0; ++y)
        for (int x = 0; x < 640; ++x)
          if (fe.debugHitAt(x, y) == 245) { cx = x; cy = y; break; }
      if (cx >= 0) { fe.pressAt(cx, cy); fe.release(cx, cy); }
    }
    std::printf("shop: icon box 303 '%s', without field %d, same field again %d\n", icon303.c_str(), noField, sameField);
    // two more, then shift-click a bay: cartridges are no goods containers (vtable +0x194 = 0) -> mode 1, one sold
    pick(1);
    fe.click(60, 360 + 5 + 18 + 4);  // the warehouse started again (case 0xD): category and item anew
    fe.click(270, 360 + 5 + 4);
    if (bx >= 0) fe.click(bx, by);
    pick(2);  // the last good comes back with the next empty field (0x4f2bb0)
    if (bx >= 0) fe.click(bx, by);
    const bool three = fe.player.cargo[1] == 101 && fe.player.cargo[2] == 101;
    int qx, qy, sx, sy;
    centre(131, qx, qy);
    centre(225, sx, sy);
    if (qx >= 0 && sx >= 0) { fe.click(qx, qy, true); fe.click(sx, sy); }
    const int afterSell = fe.player.credits;
    shopOk = CK(shopOk) && CK(three) && CK(afterSell == before - 3 * 6393 + 3487) && CK(cargo::itemCount(fe.player) == 2);
    std::printf("shop: sell-all of 3 -> credits %d\n", afterSell);
    // FUN_00410200: the purchase goes to the clicked empty field (bay 5, not bay 0); the cartridge is chosen again
    int px, py;
    centre(fe.player.ship.bayMask(5), px, py);
    if (px >= 0) fe.click(px, py);
    if (bx >= 0) fe.click(bx, by);
    const bool preferred = px >= 0 && fe.player.cargo[5] == 101 && fe.player.cargo[0] < 0;
    std::printf("shop: buy onto the clicked field %d\n", preferred);
    shopOk = CK(shopOk) && CK(preferred);
    // savegame round trip
    SaveGame sg;
    sg.name = "Test Agent";
    sg.player = fe.player;
    const auto file = tmpDir() / "opensarac_selftest.sav";
    auto rd = writeSave(file, sg) ? readSave(file) : std::nullopt;
    shopOk = CK(shopOk) && CK(rd) && CK(rd->player.credits == fe.player.credits) && CK(rd->player.cargo == fe.player.cargo) &&
             CK(rd->name == "Test Agent");
    std::filesystem::remove(file);
    std::printf("shop: credits %d -> %d, bay0=%d\n", before, fe.player.credits, fe.player.cargo[0]);
  }
  // Launcher sale (FUN_0042e660): own value + loaded cartridge price * shots / 12 (FUN_0042a490)
  if (section({"shopList"})) {  // SHOP24: list windows 500 (5 of 8 rows) / 501 (4 rows) with the arrows 239..242
    const Catalog cat = loadCatalog(*vfs);
    Player pl;
    pl.ship.load(*vfs);
    Ui ui(*vfs);
    bool all = true;
    for (const char* file : {"DLG\\BUYSELL\\SHOP24.DLG", "DLG\\BUYSELL\\SHOP_C.DLG", "DLG\\BUYSELL\\SHOP_T.DLG"}) {
      DialogView v;
      if (auto d = loadDialog(*vfs, file)) v.dlg = *d;
      Shop sh(cat, pl);
      sh.attach(v, "Gabriel", false);
      // clicks through the mask: the first pixel block of a region
      const auto press = [&](int region, bool shift = false) {
        for (int y = 0; y < 477; ++y)
          for (int x = 0; x < 637; ++x)
            if (ui.maskAt(v, x, y) == region && ui.maskAt(v, x + 3, y + 3) == region) {
              sh.click(ui, v, x + 3, y + 3, v.hidden.count(region) ? -1 : region, shift);
              return;
            }
      };
      // mode 0: no lists, arrows or buttons; a click where a list would be does nothing
      const auto allHidden = [&](std::initializer_list<int> ids) {
        return std::all_of(ids.begin(), ids.end(), [&](int id) { return v.hidden.count(id) != 0; });
      };
      all = all && CK(allHidden({500, 501, 239, 240, 241, 242, 224, 225, 226, 227}));
      sh.click(ui, v, 60, 369, -1);
      all = all && CK(v.lineHighlight[500] == -1 && sh.selectedItemId() == -1 && v.hidden.count(500));
      // an empty armour place: only plates fit, the rest is dark; the first one is chosen
      constexpr uint16_t kDark = 0x0200;  // (0, 0x40, 0)
      const auto slotMask = [&](auto pred) {
        for (int i = 0; i < int(pl.ship.slots().size()); ++i)
          if (pred(i)) return pl.ship.slots()[size_t(i)].maskId;
        return -1;
      };
      press(slotMask([&](int i) { return pl.ship.isArmorSlot(i); }));
      const auto itemOf = [&] { return cat.find(sh.selectedItemId()); };
      all = all && CK(!v.hidden.count(500) && !v.hidden.count(501) && !v.hidden.count(224) && itemOf() &&
                      ShipSystems::armorFromItem(*itemOf()).type >= 0);
      all = all && CK(v.textOverride[601].find(cat.text(353)) != std::string::npos && v.textOverride[601].find("1x1") != std::string::npos);
      const int ac = v.lineHighlight[500], ar = v.lineHighlight[501];
      all = all && CK(ac >= 0 && !v.lineColor[500].count(ac) && v.lineColor[500].size() == 7 && ar >= 0 &&
                      !v.lineColor[501].count(ar) && v.lineColor[501].size() == v.linesOverride[501].size() - 3);
      for (const auto& [row, c] : v.lineColor[501]) all = all && CK(c == kDark);
      // a dark category can be opened, but its goods cannot be bought
      sh.click(ui, v, 0, 0, ac > 0 ? 239 : 240);
      all = all && CK(v.hidden.count(224) && v.lineColor[501].size() == v.linesOverride[501].size());
      // on to an empty oxygen place: the chosen good does not fit -> the first one that does
      press(slotMask([&](int i) { return pl.ship.isTankSlot(i, 0) && !pl.ship.tank(i); }));
      all = all && CK(itemOf() && ShipSystems::tankFromItem(*itemOf()).kind == 0 && !v.hidden.count(224) &&
                      v.lineHighlight[501] >= v.lineScroll[501] && v.lineHighlight[501] < v.lineScroll[501] + 4);
      // an empty bay: every good fits, the tank stays chosen
      const int tankId = sh.selectedItemId();
      press(pl.ship.bayMask(5));
      all = all && CK(sh.selectedItemId() == tankId && v.lineColor[500].empty() && v.lineColor[501].empty());
      // an object in the hold ends the mode; the next empty field brings the last good back
      cargo::place(pl, *cat.find(tankId), 6);
      press(pl.ship.bayMask(6));
      all = all && CK(allHidden({500, 501, 239, 240, 241, 242, 224}) && !v.hidden.count(225) && sh.selectedItemId() == tankId);
      press(225);
      all = all && CK(pl.cargo[6] < 0 && allHidden({500, 501, 224, 225, 226, 227}) && sh.selectedItemId() == -1);
      press(pl.ship.bayMask(5));
      all = all && CK(sh.selectedItemId() == tankId && !v.hidden.count(500));
      for (int k = 0; k < 9; ++k) sh.click(ui, v, 0, 0, 239);
      for (int k = 0; k < 99; ++k) sh.click(ui, v, 0, 0, 241);
      const int n = int(v.linesOverride[501].size()), vc = ui.textBoxRows(v, 500), vg = ui.textBoxRows(v, 501);
      all = all && CK(vc == 5 && vg == 4 && n > vg);
      // nothing below the windows reacts, the last visible line does
      const auto at = [&](int list, int row) {
        for (const Widget& w : v.dlg.widgets)
          if (w.id == list && w.tag == 'i') {
            const auto r = ui.widgetRect(v, w);
            return ui.textBoxLineAt(v, list, r.x + 5, r.y + 8 + row * 18);
          }
        return -2;
      };
      all = all && CK(at(500, 4) == 4 && at(500, 5) == -1 && at(501, 3) == 3 && at(501, 4) == -1);
      all = all && CK(v.hidden.count(239) && !v.hidden.count(240) && v.hidden.count(241) && !v.hidden.count(242));
      // goods: to the end of the list and back, the window follows
      for (int k = 0; k < n + 3; ++k) sh.click(ui, v, 0, 0, 242);
      all = all && CK(v.lineScroll[501] == n - vg && v.lineHighlight[501] == n - 1 && v.hidden.count(242) && !v.hidden.count(241));
      all = all && CK(at(501, 3) == n - 1);
      for (int k = 0; k < n + 3; ++k) sh.click(ui, v, 0, 0, 241);
      all = all && CK(v.lineScroll[501] == 0 && v.lineHighlight[501] == 0 && v.hidden.count(241));
      // categories: the arrow moves the selection, the window follows, the first good is selected
      for (int k = 0; k < 5; ++k) sh.click(ui, v, 0, 0, 240);
      all = all && CK(v.lineHighlight[500] == 5 && v.lineScroll[500] == 1 && v.lineHighlight[501] == 0);
      for (int k = 0; k < 9; ++k) sh.click(ui, v, 0, 0, 240);
      all = all && CK(v.lineHighlight[500] == 7 && v.lineScroll[500] == 3 && v.hidden.count(240) && !v.hidden.count(239));
      for (int k = 0; k < 4; ++k) sh.click(ui, v, 0, 0, 239);
      all = all && CK(v.lineHighlight[500] == 3 && v.lineScroll[500] == 3);  // still visible: the window stays
      for (int k = 0; k < 9; ++k) sh.click(ui, v, 0, 0, 239);
      all = all && CK(v.lineHighlight[500] == 0 && v.lineScroll[500] == 0 && int(v.linesOverride[501].size()) == n);
      // goods: with a selection the arrows move it; a redraw (new prices) keeps the window; a new category resets it
      for (int k = 0; k < vg; ++k) sh.click(ui, v, 0, 0, 242);
      all = all && CK(v.lineHighlight[501] == vg && v.lineScroll[501] == 1);
      const int id = sh.selectedItemId();  // the chosen good is the object of F11
      sh.redraw(v);
      all = all && CK(id >= 0) && CK(v.lineScroll[501] == 1 && v.lineHighlight[501] == vg && sh.selectedItemId() == id &&
                      v.textOverride[304] == v.linesOverride[501][size_t(vg)]);
      sh.click(ui, v, 0, 0, 240);
      all = all && CK(v.lineScroll[501] == 0 && v.lineHighlight[501] == 0);
      // turning a new object (0x4f1a71): the launcher goes in lying or standing; no room -> text 230, mode 3 stays
      const CatalogItem* big = nullptr;
      for (const CatalogItem& it : cat.items)
        if (!big && it.keyword == "LIGHT_TORPEDO_LAUNCHER" && it.w != it.h) big = &it;
      press(pl.ship.bayMask(9));  // same category again after a purchase: the mode is on already here
      for (int k = 0; big && k < 99 && sh.selectedItemId() != big->id; ++k) {
        if (v.hidden.count(242)) sh.click(ui, v, 0, 0, 240);
        else sh.click(ui, v, 0, 0, 242);
      }
      pl.credits = 1000000;
      all = all && CK(big && sh.selectedItemId() == big->id && !v.hidden.count(227));
      press(227);
      press(224);
      const int anchor = cargo::anchorOf(pl, 9);
      all = all && CK(anchor >= 0 && pl.cargoState[size_t(anchor)] == 1 && allHidden({500, 501, 224}) && sh.selectedItemId() == -1);
      const int money = pl.credits;
      for (int b = 0; b < int(pl.cargo.size()); ++b)
        if (pl.cargo[size_t(b)] < 0 && b != 7) pl.cargo[size_t(b)] = tankId;
      press(pl.ship.bayMask(7));
      all = all && CK(sh.selectedItemId() == big->id);
      press(224);
      all = all && CK(sh.message == cat.text(230) && pl.credits == money && !v.hidden.count(500) && pl.cargo[7] < 0);
      pl.cargo.assign(pl.cargo.size(), -1);
      cargo::sync(pl);
    }
    shopListOk = all;
    std::printf("shop lists: window and arrows %s\n", shopListOk ? "ok" : "FAIL");
  }
  if (section({"shop"})) {
    const Catalog cat = loadCatalog(*vfs);
    Player pl;
    pl.ship.load(*vfs);
    const CatalogItem *launcher = nullptr, *shock = nullptr;
    for (const auto& it : cat.items) {
      if (it.keyword == "LIGHT_TORPEDO_LAUNCHER") launcher = &it;
      if (it.keyword == "SHOCK_TORPEDO_CARTRIDGE") shock = &it;
    }
    bool ok = false;
    int v0 = 0, v1 = 0;
    if (launcher && shock && cargo::place(pl, *launcher)) {
      Shop sh(cat, pl);
      int b = -1;
      for (int i = 0; i < int(pl.cargo.size()) && b < 0; ++i) if (pl.cargo[size_t(i)] == launcher->id) b = i;
      v0 = sh.bayValue(b);
      cargo::sync(pl);
      for (int c : cargo::cellsOf(pl, b)) pl.cargoAmmo[size_t(c)] = shock->id;
      cargo::setFill(pl, b, 6);
      v1 = sh.bayValue(b);
      ok = v0 == sellPrice(*launcher, -1, 0) && v1 == v0 + sellPrice(*shock, 6, 0) && sellPrice(*shock, 6, 0) * 2 == sellPrice(*shock, 12, 0);
      // FUN_0042e690: refill of a launcher with a swapped cartridge = that cartridge's refill price (6 of 12 missing)
      sh.cityId = 2;
      const int rp = sh.bayRefillPrice(b), rexp = refillPrice(*shock, 6, false);
      std::printf("launcher refill with shock cartridge %d (cartridge %d)\n", rp, rexp);
      ok = ok && rp >= rexp && rexp > 1;
    }
    std::printf("launcher sale: alone %d, with half a shock cartridge %d\n", v0, v1);
    shopOk = CK(shopOk) && CK(ok);
  }
  // Docking (original rule): after undocking the sub faces away -> no dock; turned towards the gate and
  // moved within reach -> docks at that city.
  if (section({"dock"})) {
    TestWorld world(*vfs);
    world.undock(0);
    const World::DockState s0 = world.dockState();
    const bool away = !world.canDock() && s0.city == 0 && s0.facing < 0;
    world.setSubYaw(world.sub().yaw + kPiF);
    const bool far = !world.canDock();  // facing the gate but 40 m away
    Vec3 p = world.sub().pos;
    const float fx = std::sin(world.sub().yaw), fz = std::cos(world.sub().yaw);
    p.x += fx * 3000; p.z += fz * 3000;     // 30 m closer -> 10 m from the gate
    world.teleportSub(p);
    const bool near = world.canDock();
    // docking sequence: gate opens (11 frames x 200 ms), the sub glides; the city follows after 2000 ms
    Player dpl;
    dpl.ship.load(*vfs);
    world.setPlayer(&dpl);
    world.setShip(&dpl.ship);
    const bool started = world.startDockingIfPossible();
    // Alt+P during the docking run (DAT_006439c0 != 0, FUN_00460280) does nothing
    const bool noRelease = !world.releaseCapsule() && !world.destroyed();
    int ticks = 0;
    while (world.dockableCity() < 0 && ticks < 500) {
      world.update(0.02f);
      ++ticks;
    }
    const World::DockState s1 = world.dockState();
    std::printf("dock: capsule key during docking ignored %d\n", noRelease);
    dockOk = CK(noRelease) && CK(away) && CK(far) && CK(near) && CK(started) && CK(world.dockableCity() == 0) &&
             CK(ticks >= 95) && CK(ticks <= 105) && CK(s1.facing > 0.9f);
    std::printf(
        "dock: away=%d far=%d near=%d start=%d done after %d ticks facing %.2f dist %.0f (reach %.0f, hint '%s')\n",
        away, far, near, started, ticks, s1.facing, s1.distance, world.sub().shipClass().dockingReach,
        world.dockHint(OwnTexts{}).c_str());
  }
  // Undocking (FUN_004c0ad0 -> FUN_00420630) leaves the SARAC's back corners inside the city's model box at Gabriel,
  // but outside its tag 0x88 collision boxes (FUN_004b0fd0: model box AND one list box), so it is free; the object
  // push of FUN_004b66a0 (pos -= point offset / +0x228 / 2 >> 10, not a reset) would free it otherwise. Full thrust
  // moves it away from every city
  if (section({"undockMove"})) {
    FrontEnd fe(*vfs);
    fe.newPlayer();
    TestWorld world(*vfs);
    world.setCargo(&fe.player.cargo);
    world.setPlayer(&fe.player);
    world.setShip(&fe.player.ship);
    world.setShipClass(fe.player.shipClass);
    bool all = true, stuckBefore = false, inModelBox = false;
    // a gate chosen at another city is not used: every city is left through one of its own gates
    bool ownGate = true;
    for (int c = 0; c < 4; ++c) {
      const int other = (c + 1) % 4;
      ownGate = CK(world.chooseExitGate(other, {})) && ownGate;
      world.undock(c);
      float best = 1e9f;
      for (const auto& [i, g] : world.cityGates(c)) {
        const Vec3 d = world.gateExitPoint(i, g) - world.subPos();
        best = std::min(best, std::hypot(d.x, d.z));
      }
      ownGate = CK(best < 3000.0f) && ownGate;
    }
    // leaving a city: not at its place (and not reported to a server) until the gate is chosen
    fe.enterCity(1);
    const bool inCity = !fe.seaPlaced();
    for (int k = 0; k < 4 && fe.state() != FrontEnd::State::World; ++k) {
      fe.tryLeaveCity();
      if (fe.questionOpen()) fe.answerQuestion(true);
    }
    const bool waits = !fe.seaPlaced() && fe.leaveCityRequested && fe.state() == FrontEnd::State::World;
    fe.leaveCityRequested = false;
    const bool placed = fe.seaPlaced();
    for (int c = 0; c < 4; ++c) {
      world.undock(c);
      const Vec3 p0 = world.subPos();
      Vec3 tp[10];
      world.sub().testPoints(tp);
      for (const Vec3& q : tp) {
        stuckBefore = stuckBefore || (c == 0 && world.debugInsideObject(q, 0, -1));
        inModelBox = inModelBox || (c == 0 && world.debugInsideModelBox(q, 0));
      }
      world.subAction(SubAction::ThrottleUp, true);
      for (int i = 0; i < 250; ++i) world.update(0.02f);  // 5 s
      world.subAction(SubAction::ThrottleUp, false);
      const float moved = std::hypot(world.subPos().x - p0.x, world.subPos().z - p0.z);
      std::printf("undock city %d: moved %.0f cm in 5 s\n", c, moved);
      all = all && moved > 3000;
    }
    // FUN_004b5bf0: +0x228 = |box| / 400 (class 0: 3)
    undockMoveOk = CK(ownGate) && CK(inCity) && CK(waits) && CK(placed) && CK(!stuckBefore) && CK(inModelBox) &&
                   CK(all) && CK(world.sub().pushDivisor() == 3);
  }
  // BLOWTANK at the start of climbing (FUN_004bdf80); **own addition** A193: fades out within 300 ms once the climb
  // state +0x2EC is over (the original plays the 12.9 s sound to its end)
  if (section({"tankSound"})) {
    FrontEnd fe(*vfs);
    fe.newPlayer();
    TestWorld world(*vfs);
    Mixer mx(*vfs, 22050);
    world.setMixer(&mx);
    world.setCargo(&fe.player.cargo);
    world.setPlayer(&fe.player);
    world.setShip(&fe.player.ship);
    world.setShipClass(fe.player.shipClass);
    world.setPose(300.5f, 300.5f, 3000, 0, 0);
    world.subAction(SubAction::Climb, true);
    const bool started = world.tankSoundPlaying();
    for (int i = 0; i < 25; ++i) world.update(0.02f);
    const bool held = world.tankSoundPlaying();
    world.subAction(SubAction::Climb, false);
    int t = 0;
    while (world.sub().climbState() && t < 500) {
      world.update(0.02f);
      ++t;
    }
    const bool during = t > 0;
    int f = 0;
    while (world.tankSoundPlaying() && f < 100) {
      world.update(0.02f);
      ++f;
    }
    std::printf("tank sound: climb state ends %d ms after release, sound gone %d ms later\n", t * 20, f * 20);
    tankSoundOk = CK(started) && CK(held) && CK(during) && CK(t < 500) && CK(f >= 10) && CK(f <= 17);
  }
  // Terrain height (FUN_00549bc0): corners = raw heights, inside the corner range, continuous over cell edges, and
  // different from bilinear where the cell is not planar (quartering with averaged corners)
  if (section({"height"})) {
    if (auto t = loadTerrain(*vfs)) {
      const int S = t->cellSize;
      bool corners = true, range = true, edges = true;
      int differ = 0;
      for (int k = 0; k < 400; ++k) {
        const int cx = 300 + (k * 37) % 400, cz = 300 + (k * 53) % 400;
        const float x0 = float(cx * S), z0 = float(cz * S);
        corners = corners && t->heightAt(x0, z0) == float(t->heightRaw(cx, cz) * t->heightScale);
        int lo = 1 << 30, hi = -(1 << 30);
        for (int dz = 0; dz < 2; ++dz)
          for (int dx = 0; dx < 2; ++dx) {
            const int hh = t->heightRaw(cx + dx, cz + dz) * t->heightScale;
            lo = std::min(lo, hh); hi = std::max(hi, hh);
          }
        const float px = x0 + float((k * 997) % S), pz = z0 + float((k * 1361) % S);
        const float hv = t->heightAt(px, pz);
        range = range && hv >= float(lo) - 1 && hv <= float(hi) + 1;
        // right edge of this cell == left edge of the next one
        edges = edges && std::abs(t->heightAt(x0 + float(S) - 0.5f, pz) - t->heightAt(x0 + float(S), pz)) < 64;
        differ += std::abs(hv - t->heightAtBilinear(px, pz)) > 8;
      }
      // FUN_00543f70 block table: [0] = min, [1] = max of sea - height + 30000 over the block's 1024 cells
      bool blocks = true;
      for (int r = 0; r < 32; r += 7)
        for (int c = 0; c < 32; c += 5) {
          const auto bd = t->blockDepth(r, c);
          int lo = 1 << 30, hi = -(1 << 30);
          for (int i = 0; i < 32; ++i)
            for (int j = 0; j < 32; ++j) {
              const int v = t->seaLevel() - t->heightRaw(r * 32 + i, c * 32 + j) * t->heightScale + 30000;
              lo = std::min(lo, v); hi = std::max(hi, v);
            }
          blocks = blocks && bd[0] == lo && bd[1] == hi && lo <= hi;
        }
      heightOk = CK(corners) && CK(range) && CK(edges) && CK(differ > 0) && CK(blocks);
      std::printf("terrain block depths: %d\n", blocks);
      std::printf("terrain height: corners %d range %d edges %d, %d of 400 differ from bilinear\n", corners, range, edges, differ);
    }
  }
  // Movement model (original 50 Hz integer model, docs/gameplay/03_submarine.md), driven at 50 fps
  if (section({"move"})) {
    const auto classes = loadShipClasses(*vfs);
    Submarine sb;
    if (!classes.empty()) sb.setClass(classes[0]);
    sb.resetMotion();
    auto run = [&](float secs) { for (int i = 0; i < int(secs * 50 + 0.5f); ++i) sb.update(0.02f, CollisionEnv{}); };
    sb.setAction(SubAction::ThrottleUp, true);
    run(2.0f);  // +1 % per 20 ms frame -> 100 %
    sb.setAction(SubAction::ThrottleUp, false);
    const bool thr = std::fabs(sb.throttle - 1.0f) < 1e-4f;
    run(40.0f);
    const bool vmax = sb.speed == float(sb.shipClass().maxSpeedI);  // terminal speed = MaxSpeed
    sb.setAction(SubAction::NoseDown, true);
    run(0.5f);
    sb.setAction(SubAction::NoseDown, false);
    run(2.0f);
    const float p1 = sb.pitch;
    run(1.0f);
    const bool holds = p1 < -0.05f && std::fabs(sb.pitch - p1) < 1e-6f;  // attitude is kept after release
    sb.setAction(SubAction::Level, true);
    sb.setAction(SubAction::Level, false);
    run(5.0f);
    const bool level = sb.pitch == 0.0f;
    const float y0 = sb.pos.y;
    sb.setAction(SubAction::Climb, true);
    run(1.0f);
    const bool climbing = sb.vertSpeed > 0;
    sb.setAction(SubAction::Climb, false);
    run(3.0f);
    const bool settled = sb.vertSpeed == 0 && sb.pos.y > y0;
    sb.setAction(SubAction::Stop, true);
    sb.setAction(SubAction::Stop, false);
    run(20.0f);
    const bool stopped = sb.speed == 0 && !sb.engines;
    // key dispatcher FUN_0048f2b0 / FUN_0048edd0 (A19): the press calls the handler with the event age (30 ms -> +1),
    // the same frame's held call is skipped, then once per frame with the frame time (100 ms -> +5), not at >= 3000 ms
    Submarine kd;
    if (!classes.empty()) kd.setClass(classes[0]);
    kd.resetMotion();
    kd.setAction(SubAction::ThrottleUp, true, 30);
    kd.update(0.1f, CollisionEnv{});
    const int k1 = kd.throttlePercent();
    kd.update(0.1f, CollisionEnv{});
    const int k2 = kd.throttlePercent();
    kd.update(3.0f, CollisionEnv{});
    const int k3 = kd.throttlePercent();
    kd.setAction(SubAction::ThrottleUp, false);
    kd.setAction(SubAction::ThrottleUp, true, 100);  // pressed and released before the next frame: still dispatched
    kd.setAction(SubAction::ThrottleUp, false);
    kd.update(0.02f, CollisionEnv{});
    const int k4 = kd.throttlePercent();
    const bool keys = k1 == 1 && k2 == 6 && k3 == 6 && k4 == 11;
    // matrix (A20): the quarter wave table 0x5C7B04 = trunc(1024 cos) from the EXE, and the chain pitch/roll/yaw
    bool table = true;
    for (int i = 0; i <= 0x400 && table; ++i) {
      int16_t v = 0;
      table = vfs->readExe(0x5C7B04 + 2 * uint32_t(i), &v, 2) && v == fx::quarterCos(i);
    }
    Submarine mx;
    mx.setAngles(float(3.14159265 / 2), 0, 0);  // yaw 90 deg: forward (1024, 0, 0), side (0, 0, -1024)
    const int f0[3] = {mx.fwdRow()[0], mx.fwdRow()[1], mx.fwdRow()[2]};
    const int s0[3] = {mx.sideRow()[0], mx.sideRow()[1], mx.sideRow()[2]};
    const bool yaw90 = f0[0] == 1024 && f0[1] == 0 && f0[2] == 0 && s0[2] == -1024;
    mx.setAngles(0, float(3.14159265 / 8), 0);  // pitch 22.5 deg (+0x16C 2048 >> 3 = 256): forward (0, 391, 946)
    const int* f1 = mx.fwdRow();
    const bool pitch = f1[0] == 0 && std::abs(f1[1] - 391) <= 1 && std::abs(f1[2] - 946) <= 1 && mx.upRow()[1] > 0;
    const bool matrix = table && yaw90 && pitch;
    moveOk = CK(thr) && CK(vmax) && CK(holds) && CK(level) && CK(climbing) && CK(settled) && CK(stopped) && CK(keys) && CK(matrix);
    std::printf("move: thr=%d vmax=%d(%.0f) holds=%d(%.1f deg) level=%d climb=%d settled=%d stop=%d keys %d/%d/%d/%d\n", thr, vmax,
                sb.shipClass().maxSpeed, holds, p1 * 57.2958f, level, climbing, settled, stopped, k1, k2, k3, k4);
    std::printf("matrix: table %d yaw90 (%d %d %d) pitch (%d %d %d)\n", table, f0[0], f0[1], f0[2], f1[0], f1[1], f1[2]);
  }
  // Collision: (1) sinking onto flat ground keeps every test point above the terrain; (2) driving into a
  // city building stops at its box and records collision damage.
  if (section({"coll"})) {
    const auto classes = loadShipClasses(*vfs);
    Submarine sb;
    if (!classes.empty()) sb.setClass(classes[0]);
    sb.setBox(380, -380, 150, -200, 805, -700);
    sb.resetMotion();
    sb.pos = {0, 500, 0};
    CollisionEnv flat;
    flat.ground = [](float, float) { return 0.0f; };
    sb.setAction(SubAction::Sink, true);
    bool above = true, touched = false;
    for (int i = 0; i < 250; ++i) {
      sb.update(0.02f, flat);
      Vec3 pt[10];
      sb.testPoints(pt);
      for (const Vec3& q : pt) above = above && q.y >= 0.0f;
      touched = touched || sb.groundContact;
    }
    // (2) wall at z > 3000 approached at full speed
    Submarine sw;
    if (!classes.empty()) sw.setClass(classes[0]);
    sw.setBox(380, -380, 150, -200, 805, -700);
    sw.resetMotion();
    sw.pos = {0, 5000, -20000};
    CollisionEnv wall;
    wall.solid = [](const Vec3& q) { return q.z > 3000.0f; };
    sw.setAction(SubAction::ThrottleUp, true);
    float maxZ = -1e9f;
    for (int i = 0; i < 1500; ++i) {
      sw.update(0.02f, wall);
      Vec3 pt[10];
      sw.testPoints(pt);
      for (const Vec3& q : pt) maxZ = std::max(maxZ, q.z);
    }
    collOk = CK(above) && CK(touched) && CK(maxZ <= 3000.0f) && CK(sw.damageTotal > 0);
    std::printf("collision: ground above=%d touched=%d, wall maxZ=%.0f damage=%d\n", above, touched, maxZ,
                sw.damageTotal);
  }
  // Ship systems: DEVICES.GX$ + slot table from SARAC.EXE, damage distribution, efficiency, repair price
  if (section({"ship"})) {
    ShipSystems sh;
    const bool loaded = sh.load(*vfs, 1);
    const ShipSystems::Device* hull = sh.device(20);
    sh.takeDamage(10, 4);  // ground hit (zone 4): hull weight 30 % of 100000 -> 30000 = 4 %
    const int hullPct = sh.hullPercent(), price = sh.repairPrice(20, false), priceF = sh.repairPrice(20, true);
    const int tank = sh.device(11) ? sh.device(11)->damage : -1;  // tank weight for zone 4 = 0
    sh.setDamage(1, 240000);  // engine (durability 40): 60 % -> efficiency 0.8
    const double eff = sh.efficiency(1);
    sh.takeDamage(400, 0);
    const bool dead = sh.destroyed();
    sh.repairAll();
    shipOk = CK(loaded) && CK(sh.slots().size() == 54) && CK(sh.defs().size() == 17) && CK(hull) && CK(sh.def(*hull).durability == 75) &&
             CK(sh.slots()[30].maskId == 131) && CK(sh.slotForMask(106) == 20) && CK(hullPct == 4) && CK(price == 165) && CK(priceF == 181) && CK(tank == 0) &&
             CK(std::fabs(eff - 0.8) < 1e-9) && CK(dead) && CK(!sh.destroyed());
    std::printf("ship: loaded=%d slots=%zu defs=%zu hull%%=%d repair=%d/%d tank=%d eff=%.2f dead=%d -> %s\n", loaded,
                sh.slots().size(), sh.defs().size(), hullPct, price, priceF, tank, eff, dead, shipOk ? "ok" : "FAIL");
  }
  // Licences (drydock 998 -> LICENCE.DLG, handler 0x4f64f0 / FUN_004f6830 / FUN_004f67f0): Gabriel offers levels
  // 0, 1 (all cities) and 3 (mask 2); level 3 at home costs 700000, level 0 300000; too few credits -> OK box 235;
  // a purchase writes the money record "<level> <text 360>" and ticks 143; 998 ends the dialog
  if (section({"licence"})) {
    FrontEnd fe(*vfs);
    const auto dir = tmpDir() / "opensarac_licence";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    fe.saveDir = dir;
    fe.homeCity = 2;
    fe.enterCity(0);
    fe.player.credits = 1000000;
    fe.openDepartment(fe.repairDialog());
    auto find = [&](bool sub, int id, int& cx, int& cy) {
      cx = cy = -1;
      for (int y = 0; y < 480 && cx < 0; ++y)
        for (int x = 0; x < 640; ++x)
          if ((sub ? fe.debugLicenceHit(x, y) : fe.debugHitAt(x, y)) == id) { cx = x; cy = y; break; }
    };
    int x, y;
    find(false, 998, x, y);
    if (x >= 0) { fe.pressAt(x, y); fe.release(x, y); }
    const bool open = fe.debugLicenceOpen() && !fe.debugViewShown(227) && fe.debugTextColor(998) == 0x8410;
    const bool offer = fe.debugLicenceShown(110) && fe.debugLicenceShown(111) && !fe.debugLicenceShown(112) &&
                       fe.debugLicenceShown(113) && !fe.debugLicenceShown(114) && !fe.debugLicenceShown(115) &&
                       !fe.debugLicenceShown(143);
    const bool prices = fe.debugLicencePrice(0) == 300000 && fe.debugLicencePrice(3) == 700000;
    find(true, 123, x, y);
    if (x >= 0) { fe.pressAt(x, y); fe.release(x, y); }
    const bool bought = fe.player.credits == 300000 && fe.debugLicences() == 8 && fe.debugLicenceShown(143) &&
                        !fe.debugLicenceShown(123);
    const std::vector<MoneyRecord> mr = readMoney(dir / "money.dat");
    const bool rec = mr.size() == 1 && mr[0].sum == 700000 && mr[0].kind == 0 && mr[0].a == "Gabriel" &&
                     mr[0].b == fe.catalog().text(380) + " " + fe.catalog().text(360);
    fe.player.credits = 1000;
    find(true, 120, x, y);
    if (x >= 0) { fe.pressAt(x, y); fe.release(x, y); }
    const bool poor = fe.okBox() == fe.catalog().text(235) && fe.debugLicences() == 8;
    fe.key(13);
    find(true, 998, x, y);
    if (x >= 0) { fe.pressAt(x, y); fe.release(x, y); }
    // A162: the drydock stays (no new attach), its elements return and 998 is green again
    const bool closed = !fe.debugLicenceOpen() && fe.debugLicences() == 8 && fe.debugViewShown(227) &&
                        fe.debugViewShown(511) && !fe.debugViewShown(765) && fe.debugTextColor(998) == 0x07E0;
    licenceOk = CK(open) && CK(offer) && CK(prices) && CK(bought) && CK(rec) && CK(poor) && CK(closed);
    std::printf("licence: open %d offer %d prices %d bought %d record %d poor %d closed %d\n", open, offer, prices,
                bought, rec, poor, closed);
    std::filesystem::remove_all(dir);
  }
  // Dry dock: damaged ship, click the engine (slot 1, mask region of the slot table), repair, then repair all
  if (section({"dockUi"})) {
    FrontEnd fe(*vfs);
    fe.enterCity(0);
    fe.player.ship.takeDamage(120, 0);
    fe.openDepartment(fe.repairDialog());
    auto centre = [&](int id, int& cx, int& cy) {
      cx = cy = -1;  // a pixel inside the region (regions may be split, e.g. both engine pods)
      for (int y = 0; y < 480 && cx < 0; ++y)
        for (int x = 0; x + 3 < 640; ++x)
          if (fe.debugMaskAt(x, y) == id && fe.debugMaskAt(x + 3, y + 3) == id) { cx = x + 3; cy = y + 3; break; }
    };
    const int engMask = fe.player.ship.slots()[1].maskId;
    int ex, ey, rx, ry, ax, ay;
    centre(engMask, ex, ey);
    centre(224, rx, ry);
    centre(225, ax, ay);
    const int c0 = fe.player.credits, p1 = fe.player.ship.repairPrice(1, true);  // no home city -> foreign
    const int dmgBefore = fe.player.ship.device(1) ? fe.player.ship.device(1)->damage : 0;
    if (ex >= 0 && fe.debugMaskAt(ex, ey) == engMask) fe.click(ex, ey);
    if (rx >= 0) fe.click(rx, ry);
    const bool one = dmgBefore > 0 && p1 > 0 && fe.player.ship.device(1)->damage == 0 && fe.player.credits == c0 - p1;
    const int total = fe.player.ship.totalRepairPrice(true), c1 = fe.player.credits;
    if (ax >= 0) fe.click(ax, ay);
    const bool all = total > 0 && fe.player.ship.totalRepairPrice(true) == 0 && fe.player.credits == c1 - total;
    // FUN_005659c0: the selected upgrade row swaps its colours; list 500 has a black background (FUN_005632d0 keeps
    // the picture, +0x98): the cell is filled in the text colour and the glyphs leave the picture beneath visible ->
    // a long run of one colour, no white row
    Framebuffer dfb;
    fe.draw(dfb);
    int white = 0, green = 0, run = 0, lx = 0, ly = 0, lw = 0, lh = 0;
    fe.debugWidgetRect(500, lx, ly, lw, lh);
    lh = std::max(lh, 6 * 15);  // text box: height from its 6 lines
    for (int y = ly; y < std::min(480, ly + lh); ++y)
      for (int x = lx; x < std::min(640, lx + lw); ++x) {
        white += dfb.px[size_t(y) * 640 + x] == 0xFFFF;
        green += dfb.px[size_t(y) * 640 + x] == 0x0200;  // locked levels (0,64,0) (FUN_004f4d10)
        if (x > lx && dfb.px[size_t(y) * 640 + x] != 0 && dfb.px[size_t(y) * 640 + x] == dfb.px[size_t(y) * 640 + x - 1]) {
          int k = x;
          while (k < std::min(640, lx + lw) && dfb.px[size_t(y) * 640 + k] == dfb.px[size_t(y) * 640 + x]) ++k;
          run = std::max(run, k - x + 1);
        }
      }
    std::printf("drydock: upgrade list (%d,%d %dx%d) white %d dim %d selected run %d\n", lx, ly, lw, lh, white, green, run);
    dockUiOk = CK(one) && CK(all) && CK(white == 0) && CK(green > 50) && CK(run > 60);
    std::printf("drydock: engine mask %d at %d,%d price %d one=%d all=%d (total %d)\n", engMask, ex, ey, p1, one, all,
                total);
  }
  // Shipyard (FUN_004ca3f0): only in the home city; variant arrow -> Barracuda Standard, buy (cost 100000 + repair),
  // own class -> text 394; Mako needs rank 4 -> buy button hidden. HitPointsFactor scales the durability.
  if (section({"yard"})) {
    FrontEnd fe(*vfs);
    fe.homeCity = 2;  // Gabriel
    fe.player.credits = 100000;
    fe.enterCity(0);
    const ShipSystems::Device* hull = fe.player.ship.device(20);
    const int hullMax = hull ? fe.player.ship.maxDamage(*hull) : 0;
    const int hullExp = hull ? int(fe.player.ship.def(*hull).durability * 1.5) * 10000 : -1;  // Barracuda HPF 150
    fe.openDepartment("DLG\\BUYSELL\\SARAC.DLG");
    auto find = [&](int id, int& fx, int& fy) {
      fx = fy = -1;
      for (int y = 0; y < 480 && fx < 0; y += 2)
        for (int x = 0; x < 640; x += 2)
          if (fe.debugHitAt(x, y) == id) { fx = x; fy = y; break; }
    };
    int vx, vy, bx, by, hx, hy;
    find(242, vx, vy);
    find(224, bx, by);
    find(240, hx, hy);
    // FUN_00418020: a cartridge at bay 3 moves to the converted slot (FUN_00417ed0, place table entry [6 + type]);
    // installed tanks move along (layer-1 pass)
    auto tankCount = [&] {
      int n = 0;
      for (int s = 0; s < int(fe.player.ship.slots().size()); ++s) n += fe.player.ship.tank(s) != nullptr;
      return n;
    };
    const int tanks0 = tankCount();
    const CatalogItem* cartIt = nullptr;
    for (const auto& it : fe.catalog().items) if (it.keyword == "LIGHT_TORPEDO_CARTRIDGE") cartIt = &it;
    const bool cartIn = cartIt && cargo::place(fe.player, *cartIt, 3, 0);
    const int oldType = fe.player.ship.cargoType();
    const int expBay = fe.player.ship.convertSlot(30 + 3, 1) - 30;
    if (vx >= 0) fe.click(vx, vy);
    const int sel = fe.shipyard().selected(), price = fe.shipyard().price();
    if (bx >= 0) fe.click(bx, by);
    const bool moved = cartIn && expBay >= 0 && expBay < int(fe.player.cargo.size()) && fe.player.cargo[size_t(expBay)] == cartIt->id &&
                       tanks0 > 0 && tankCount() == tanks0;
    std::printf("shipyard: cargo type %d -> %d, bay 3 -> %d moved %d, tanks %d -> %d\n", oldType, fe.player.ship.cargoType(),
                expBay, moved, tanks0, tankCount());
    // FUN_00417ed0 between cargo types 1 and 2: bay 3 there and back again
    ShipSystems t1, t2;
    int conv12 = -1, conv21 = -1;
    if (t1.load(*vfs, 1, 100) && t2.load(*vfs, 2, 100)) {
      conv12 = t1.convertSlot(33, 2);
      conv21 = t2.convertSlot(conv12, 1);
    }
    std::printf("shipyard: slot 33 type 1 -> type 2 %d -> back %d\n", conv12, conv21);
    const bool convOk = conv12 >= 30 && conv21 == 33;
    const bool bought = moved && convOk && fe.player.shipClass == 1 && fe.player.credits == 100000 - price && price == 100000 &&
                        fe.player.cargo.size() == 24;
    if (bx >= 0) fe.click(bx, by);
    // "Du hast bereits einen SARAC dieses Typs" now in the OK box (FUN_004357a0); Return closes it
    const bool same = fe.okBox() == fe.catalog().text(394) && fe.player.shipClass == 1;
    fe.key(13);
    const bool closed = fe.okBox().empty();
    if (hx >= 0) fe.click(hx, hy);  // Mako (standard), MinPlayerRank 4
    const bool rankBlock = fe.shipyard().selected() == 4 && fe.debugHitAt(bx, by) != 224;
    const bool titleOk = fe.debugText(454) == fe.catalog().text(347);  // FUN_004ca3f0: "Wähle neues SARAC"
    yardOk = CK(hullMax == hullExp) && CK(hullMax > 0) && CK(sel == 1) && CK(bought) && CK(same) && CK(closed) && CK(rankBlock) && CK(titleOk);
    std::printf("shipyard: hull max %d (exp %d) sel %d price %d bought %d same %d rank-block %d title %d\n", hullMax,
                hullExp, sel, price, bought, same, rankBlock, titleOk);
  }
  // Armor (ARMOR_DEVICE): LIGHT_ARMOR = rate 4, durability 180; zone 1 -> slot 5 absorbs 25 % (FUN_0042c3f0),
  // protected devices (flag 0x40) get the rest; repair price rate * 500 * ceil(damage / 10000) / 100
  if (section({"armor"})) {
    const Catalog cat = loadCatalog(*vfs);
    const CatalogItem* light = nullptr;
    for (const auto& it : cat.items)
      if (it.keyword == "LIGHT_ARMOR") light = &it;
    ShipSystems a, b;
    a.load(*vfs);
    b.load(*vfs);
    const ShipSystems::Armor plate = light ? ShipSystems::armorFromItem(*light) : ShipSystems::Armor{};
    const int slot = a.freeArmorSlot();
    const bool inst = plate.type == 0 && plate.repairRate == 4 && plate.max == 1800000 && slot == 5 &&
                      a.installArmor(slot, plate);
    a.takeDamage(100, 1);
    b.takeDamage(100, 1);
    const int armorDmg = a.armor(5) ? a.armor(5)->damage : -1;
    int prot = -1;
    for (int s2 = 0; s2 < int(a.slots().size()) && prot < 0; ++s2)
      if ((a.slots()[size_t(s2)].flags & 0x40) && b.device(s2) && b.device(s2)->damage > 0) prot = s2;
    const int dA = prot >= 0 ? a.device(prot)->damage : -1, dB = prot >= 0 ? b.device(prot)->damage : -1;
    const int price = a.repairPrice(5, false);
    a.repair(5);
    // 250000 absorbed + KLP share of the rest (750000 * 0.1, FUN_0042fed0) = 325000 -> 33 units
    armorOk = CK(inst) && CK(armorDmg == 325000) && CK(prot >= 0) && CK(dA == int(dB * 0.75 + 0.5)) && CK(price == 4 * 500 * 33 / 100) &&
              CK(a.armor(5)->damage == 0);
    std::printf("armor: installed %d slot %d dmg %d protected slot %d %d vs %d price %d\n", inst, slot, armorDmg,
                prot, dA, dB, price);
  }
  // Upgrade ("Ausbau", widget 226): armor = level 3 only, in Gabriel (city mask 2); price base 3/5/8 * 750
  // (x1.1 abroad); applying sets durability +0xC4 (light 240) and k = +0xB8; hard armor k = 0.25 (FUN_00558400)
  if (section({"upgrade"})) {
    const Catalog cat = loadCatalog(*vfs);
    const CatalogItem *light = nullptr, *hard = nullptr;
    for (const auto& it : cat.items) {
      if (it.keyword == "LIGHT_ARMOR") light = &it;
      if (it.keyword == "HARD_ARMOR") hard = &it;
    }
    ShipSystems a, h;
    a.load(*vfs);
    h.load(*vfs);
    if (light) a.installArmor(5, ShipSystems::armorFromItem(*light));
    if (hard) h.installArmor(5, ShipSystems::armorFromItem(*hard));
    const bool gate = a.canUpgrade(5, 3, 2) && !a.canUpgrade(5, 3, 1) && !a.canUpgrade(5, 0, 2) && !a.canUpgrade(1, 3, 2);
    const int pHome = a.upgradePrice(5, 3, false), pForeign = a.upgradePrice(5, 3, true), pHard = h.upgradePrice(5, 3, false);
    a.applyUpgrade(5, 3);
    a.takeDamage(100, 1);
    h.takeDamage(100, 1);
    // zone armor absorbs (1 - k) and, as a KLP object, also takes its share of the rest * 0.1 (zone 1, FUN_0042fed0)
    const bool applied = a.armor(5)->max == 2400000 && !a.canUpgrade(5, 3, 2) && a.armor(5)->damage == 400000 + 60000 &&
                         h.armor(5)->damage == 750000 + 25000;
    // dialog: Gabriel = home city, click the plate (slot 5), the cursor jumps to level 3, 226 buys it
    FrontEnd fe(*vfs);
    fe.homeCity = 2;
    fe.enterCity(0);
    if (light) fe.player.ship.installArmor(5, ShipSystems::armorFromItem(*light));
    fe.openDepartment(fe.repairDialog());
    int px = -1, py = -1, ux = -1, uy = -1;
    const int plateMask = fe.player.ship.slots()[5].maskId;
    for (int y = 0; y < 480; ++y)
      for (int x = 0; x + 3 < 640; ++x) {
        if (px < 0 && fe.debugMaskAt(x, y) == plateMask && fe.debugMaskAt(x + 3, y + 3) == plateMask) { px = x + 3; py = y + 3; }
      }
    if (px >= 0) fe.click(px, py);
    for (int y = 0; y < 480 && ux < 0; ++y)
      for (int x = 0; x < 640; ++x)
        if (fe.debugHitAt(x, y) == 226 || fe.debugMaskAt(x, y) == 226) { ux = x; uy = y; break; }
    const int c0 = fe.player.credits, lvl = fe.dryDock().selectedLevel();
    if (ux >= 0) fe.click(ux, uy);
    const bool ui = lvl == 3 && fe.player.credits == c0 - 2250 && fe.player.ship.armor(5) &&
                    fe.player.ship.armor(5)->upgraded();
    upgradeOk = CK(gate) && CK(pHome == 2250) && CK(pForeign == 2475) && CK(pHard == 6000) && CK(applied) && CK(ui);
    std::printf("upgrade: gate %d price %d/%d hard %d applied %d ui %d (level %d, 226 at %d,%d)\n", gate, pHome,
                pForeign, pHard, applied, ui, lvl, ux, uy);
  }
  // Cargo layout (Cargo.cpp): launcher 2x1 along [3] (next column), rotated 1x2 along [4]; tower 3x2; full -> fail
  // trade of a docked pair (React6 FUN_004ed820, 0x2F..0x34) - two Trade objects wired to each other
  if (section({"trade"})) {
    const Catalog cat = loadCatalog(*vfs);
    auto byKw = [&](const char* k) -> const CatalogItem* {
      for (const auto& it : cat.items) if (it.keyword == k) return &it;
      return nullptr;
    };
    const CatalogItem* launch = byKw("LIGHT_TORPEDO_LAUNCHER");
    const CatalogItem* armor = byKw("LIGHT_ARMOR");
    Player pa, pb;
    pa.ship.load(*vfs);
    pb.ship.load(*vfs);
    pa.credits = 5000;
    pb.credits = 100;
    int la = -1, ar = -1;
    const bool setup = launch && armor && cargo::place(pa, *launch, -1, 0, &la) && cargo::place(pa, *armor, -1, 0, &ar);
    if (setup) pa.cargoDamage[size_t(la)] = 1234;
    Trade A(cat), B(cat);
    A.open(2);
    B.open(1);
    std::vector<std::pair<int, int>> logA, logB;  // (kind, sum)
    A.onMoney = [&](const std::string&, int k, int, int, int sum) { logA.push_back({k, sum}); };
    B.onMoney = [&](const std::string&, int k, int, int, int sum) { logB.push_back({k, sum}); };
    auto pump = [&](int64_t now) {
      for (int k = 0; k < 8; ++k) {
        auto a = A.takeOut(), b = B.takeOut();
        if (a.empty() && b.empty()) break;
        for (const auto& m : a) B.receive(pb, m, now);
        for (const auto& m : b) A.receive(pa, m, now);
      }
    };
    // offer: the partner sees the item, then the credits; refusals of the money dialog
    const bool offered = setup && A.offerItem(pa, la);
    const auto o1 = A.takeOut();
    for (const auto& m : o1) B.receive(pb, m, 0);
    const bool seen = offered && o1.size() == 1 && o1[0].kind == Trade::OfferItem && B.partnerItem() &&
                      B.partnerItem()->id == launch->id && B.partnerItem()->damage == 1234;
    const bool money = A.offerCredits(pa, 0) == 592 && A.offerCredits(pa, 6000) == 235 && A.offerCredits(pa, 1500) == 0;
    pump(0);
    const bool seenMoney = money && !B.partnerItem() && B.partnerCredits() == 1500;
    // mark the credits and both items, send: credits are held -> credits first, then the items one by one
    A.mark();
    A.offerItem(pa, la);
    A.mark();
    A.offerItem(pa, ar);
    A.mark();
    const bool marks = A.creditsMarked() && A.marked(la) && A.marked(ar);
    pump(0);
    const bool sent = A.sendAll(pa, 1000) && A.waiting();
    pump(1000);
    const bool done = !A.waiting() && pa.credits == 3500 && pb.credits == 1600 && cargo::itemCount(pa) == 0 &&
                      cargo::itemCount(pb) == 2 && logA.size() == 3 && logB.size() == 3 && logA.back() == std::make_pair(3, 1500) &&
                      logB.back() == std::make_pair(4, 1500);  // items first, then the marked credits
    bool damageKept = false;
    for (const inv::Item& e : inv::itemsOf(pb)) damageKept = damageKept || (e.id == launch->id && e.damage == 1234);
    // the partner without room: answer 2 -> text 364 at the sender, 230 at the receiver
    Player full;
    full.ship.load(*vfs);
    while (cargo::place(full, *armor)) {}
    Trade C(cat);
    C.open(1);
    A.close();
    A.open(3);
    int lb = -1;
    cargo::place(pa, *launch, -1, 0, &lb);
    A.offerItem(pa, lb);
    A.takeOut();
    A.transfer(pa, 2000);  // 242: the held item only (offered already)
    for (const auto& m : A.takeOut()) C.receive(full, m, 2000);
    for (const auto& m : C.takeOut()) A.receive(pa, m, 2000);
    const bool noRoom = !A.waiting() && A.takeMessage() == 364 && C.takeMessage() == 230 && cargo::itemCount(pa) == 1;
    // no answer within 12000 ms -> 290
    A.sendAll(pa, 3000);
    A.takeOut();
    A.tick(16000);
    const bool timeout = A.waiting() == false && A.takeMessage() == 290;
    tradeOk = CK(setup) && CK(seen) && CK(seenMoney) && CK(marks) && CK(sent) && CK(done) && CK(damageKept) &&
              CK(noRoom) && CK(timeout);
    std::printf("trade: %s\n", tradeOk ? "ok" : "FAIL");
  }
  if (section({"cargo"})) {
    const Catalog cat = loadCatalog(*vfs);
    auto byKw = [&](const char* k) -> const CatalogItem* {
      for (const auto& it : cat.items) if (it.keyword == k) return &it;
      return nullptr;
    };
    const CatalogItem *launch = byKw("LIGHT_TORPEDO_LAUNCHER"), *tower = byKw("WEAPON_TORPEDO_TOWER"),
                      *cart = byKw("LIGHT_TORPEDO_CARTRIDGE"), *armorIt = byKw("LIGHT_ARMOR");
    Player p;
    p.ship.load(*vfs);
    const bool shapes = launch && tower && cart && armorIt && launch->w == 2 && launch->h == 1 && tower->w == 3 &&
                        tower->h == 2 && cart->w == 1 && armorIt->w == 2 && armorIt->h == 2;
    // bay 0 = bottom row of the first column; [4] (next row) points down on the screen -> bay 1 is above bay 0
    const int b4 = p.ship.bayNeighbour(0, true), below1 = p.ship.bayNeighbour(1, false);
    bool placed = shapes && cargo::place(p, *launch, -1, 0);  // cargo state (launchers start installed)
    const bool horiz = placed && p.cargo[0] == launch->id && b4 >= 0 && p.cargo[size_t(b4)] == launch->id &&
                       cargo::cellsOf(p, b4).size() == 2 && cargo::itemCount(p) == 1;
    const int rot = cargo::rotate(p, cat, b4);  // 1x2 does not fit below bay 0/4 -> anchor bay 1 (cells 1, 0)
    const bool vert = rot == 1 && below1 == 0 && p.cargo[0] == launch->id && p.cargo[1] == launch->id &&
                      p.cargo[size_t(b4)] < 0 && p.cargoState[1] == 1;
    // FUN_0040ecd0 / FUN_0042f9e0(2): an installed launcher (state 2, 2 x 1) rotates into state 1 (1 x 2, not installed)
    bool rotInstalled = false;
    {
      Player q;
      q.ship.load(*vfs);
      if (cargo::place(q, *launch, -1, 2) && q.cargoState[0] == 2) {
        const int r2 = cargo::rotate(q, cat, 0);
        rotInstalled = r2 >= 0 && q.cargoState[size_t(r2)] == 1 && cargo::cellsOf(q, r2).size() == 2;
      }
      std::printf("cargo: installed launcher rotates out of the installed state %d\n", rotInstalled);
    }
    int towerAt = -1;
    if (cargo::place(p, *tower))
      for (int b = 0; b < int(p.cargo.size()) && towerAt < 0; ++b)
        if (p.cargo[size_t(b)] == tower->id) towerAt = b;
    // FUN_0042abc0 param 16: only launchers start installed; the tower starts in state 0 in the cargo bays (A79)
    const bool tw = rotInstalled && towerAt >= 0 && cargo::cellsOf(p, towerAt).size() == 6 && p.cargoState[size_t(towerAt)] == 0;
    cargo::remove(p, 0);
    const bool removed = p.cargo[0] < 0 && p.cargo[1] < 0 && cargo::itemCount(p) == 1;
    int n = 0;
    while (cargo::place(p, *cart)) ++n;  // fill the rest with 1x1
    const bool full = n == 24 - 6 && !cargo::place(p, *launch, -1, 0);
    // FUN_0040f5a0: at a field of the last column a 2x1 item gets its anchor one column back (entry [2]); a field
    // without room around it is refused (no search elsewhere, FUN_0040fa70)
    int lastCol = -1;
    {
      Player q = p;
      std::fill(q.cargo.begin(), q.cargo.end(), -1);
      q.cargoAnchor.clear(); q.cargoState.clear();
      for (int b = 0; b < int(q.cargo.size()) && lastCol < 0; ++b)
        if (q.ship.bayIsCargo(b) && q.ship.bayNeighbour(b, true) < 0 && q.ship.bayPrevNeighbour(b, true) >= 0) lastCol = b;
      const bool back = lastCol >= 0 && cargo::place(q, *launch, lastCol, 0) &&
                        cargo::anchorOf(q, lastCol) == q.ship.bayPrevNeighbour(lastCol, true);
      const bool refused = !cargo::place(q, *launch, lastCol, 0);  // its field is taken now
      std::printf("cargo: find free space at bay %d -> anchor %d, refused on a taken field %d\n", lastCol,
                  cargo::anchorOf(q, lastCol), refused);
      if (!(back && refused)) lastCol = -2;
    }
    // armor without a free armor slot goes into the bays as 2x2 (shop buy, FUN_0040fa70 state fallback)
    FrontEnd fe(*vfs);
    fe.enterCity(0);
    for (int s2 = 5; s2 <= 10; ++s2) fe.player.ship.installArmor(s2, ShipSystems::armorFromItem(*armorIt));
    const bool armorBay = cargo::place(fe.player, *armorIt) && cargo::cellsOf(fe.player, 0).size() == 4;
    // FUN_00411620: speed factor = product of the installed plates (+0xA8, light 0.9825932 each)
    const double relax6 = cargo::relaxSpeed(fe.player, cat);
    bool relaxOk = std::abs(relax6 - std::pow(0.9825932, 6)) < 1e-9;
    // ducts (A145): kind 2 slot device, ship slot 27 (flag 0x100), x1.2, class icon ActiveAccelDucts
    int ductSlot = -1;
    double relaxDuct = 0;
    std::string ductIcon;
    if (const CatalogItem* duct = byKw("ACCELERATING_DUCTS")) {
      const ShipSystems::Tank t = ShipSystems::tankFromItem(*duct);
      ductSlot = fe.player.ship.freeTankSlot(t.kind);
      if (t.kind == 2 && ductSlot >= 0 && fe.player.ship.installTank(ductSlot, t)) {
        relaxDuct = cargo::relaxSpeed(fe.player, cat);
        ductIcon = fe.player.ship.tankIcon(ductSlot);
      }
    }
    relaxOk = relaxOk && ductSlot == 27 && std::abs(relaxDuct - relax6 * 1.2) < 1e-9 && !ductIcon.empty() &&
              fe.player.ship.freeTankSlot(2) < 0;
    std::printf("relax speed: 6 light plates %.4f, + accelerating ducts in slot %d %.4f (icon '%s')\n", relax6, ductSlot,
                relaxDuct, ductIcon.c_str());
    cargoOk = CK(shapes) && CK(horiz) && CK(vert) && CK(tw) && CK(removed) && CK(full) && CK(armorBay) && CK(relaxOk) && CK(lastCol >= 0);
    std::printf("cargo: shapes %d horiz %d vert %d (rot %d) tower %d removed %d full %d (%d carts) armor-bay %d\n",
                shapes, horiz, vert, rot, tw, removed, full, n, armorBay);
  }
  // Refill (warehouse 226): cartridge (max - fill) * buy / max, oxygen missing * 125 / 100 (x1.1 abroad), launcher 1;
  // meat "(2,1)" = 2x1 with icons meat2x1 / meat1x2
  if (section({"refill"})) {
    const Catalog cat = loadCatalog(*vfs);
    auto byKw = [&](const char* k) -> const CatalogItem* {
      for (const auto& it : cat.items) if (it.keyword == k) return &it;
      return nullptr;
    };
    const CatalogItem *cart = byKw("LIGHT_TORPEDO_CARTRIDGE"), *o2 = byKw("MAIN_OXYGEN_BALLOON"),
                      *launch = byKw("LIGHT_TORPEDO_LAUNCHER");
    const CatalogItem* widow = nullptr;
    for (const auto& it : cat.items) if (it.w == 2 && it.h == 1 && organic(it)) widow = &it;
    const bool prices = cart && o2 && launch && cart->fillMax == 12 && o2->fillMax == 150 &&
                        refillPrice(*cart, 6, false) == 6 * buyPrice(*cart, false) / 12 && refillPrice(*cart, 12, false) == 0 &&
                        refillPrice(*o2, 100, false) == 62 && refillPrice(*o2, 100, true) == 68 &&
                        refillPrice(*launch, 0, false) == 1 && sellPrice(*cart, 6) == sellPrice(*cart) / 2;
    const bool meat = widow && widow->icon == "meat2x1" && widow->iconRotated == "meat1x2" && widow->fillMax == 600;
    // dialog: buy a cartridge, half empty, select its bay, 226 -> full and charged
    FrontEnd fe(*vfs);
    fe.homeCity = 2;
    fe.enterCity(0);
    fe.openDepartment(fe.shopDialog());
    bool ui = false;
    int rx = -1, ry = -1;
    for (int y = 0; y < 480 && rx < 0; ++y)
      for (int x = 0; x < 640; ++x)
        if (fe.debugMaskAt(x, y) == 226) { rx = x + 3; ry = y + 3; break; }
    if (cart && cargo::place(fe.player, *cart)) {
      cargo::setFill(fe.player, 0, 6);
      const int c0 = fe.player.credits, expect = refillPrice(*cart, 6, false);
      fe.click(201, 160);  // bay 0 (Barracuda)
      if (rx >= 0) fe.click(rx, ry);
      ui = cargo::fill(fe.player, cat, 0) == 12 && fe.player.credits == c0 - expect && expect > 0;
    }
    refillOk = CK(prices) && CK(meat) && CK(ui);
    std::printf("refill: prices %d (cart %d, o2 %d/%d) meat %d ui %d\n", prices, cart ? refillPrice(*cart, 6, false) : -1,
                o2 ? refillPrice(*o2, 100, false) : -1, o2 ? refillPrice(*o2, 100, true) : -1, meat, ui);
  }
  // Life support (FUN_00415f30): Barracuda 3.5 oxygen units / min, energy 0.1 / min idle, + |t| * 3.5 / 100 + 0.1 with
  // the engine; reserve = 1 unit (~17 s) without oxygen; new agent: main balloon + main power storage installed
  if (section({"life"})) {
    const auto classes = loadShipClasses(*vfs);
    const ShipClass cls = classes.empty() ? ShipClass{} : classes[0];
    FrontEnd fe(*vfs);
    fe.newPlayer();
    const ShipSystems::Tank* o2 = fe.player.ship.tank(16);
    const ShipSystems::Tank* pw = fe.player.ship.tank(18);
    const bool start = o2 && pw && o2->kind == 0 && o2->max == 150 && o2->fill == 150 && pw->kind == 1 && pw->max == 80;
    LifeSupport ls;
    LifeSupport::Input idle;
    const int minutes0 = ls.oxygenMinutes(fe.player.ship, cls);
    for (int i = 0; i < 3000; ++i) ls.tick(fe.player.ship, cls, idle);  // one minute
    const int o2After = o2 ? o2->fill : -1, pwIdle = pw ? pw->fill : -1;
    LifeSupport::Input drive;
    drive.engines = true;
    drive.throttlePct = 100;
    for (int i = 0; i < 3000; ++i) ls.tick(fe.player.ship, cls, drive);
    const int pwDrive = pw ? pw->fill : -1;
    // no tanks: the reserve lasts 1 unit = 60000 / 3.5 ms
    ShipSystems bare;
    bare.load(*vfs);
    LifeSupport lb;
    int ticks = 0;
    while (!lb.outOfOxygen(bare) && ticks < 5000) { lb.tick(bare, cls, idle); ++ticks; }
    const bool reserve = ticks == int(std::ceil(3000.0 / 3.5));
    // save round trip keeps the fill level
    fe.player.ship.tank(16)->fill = 77;
    SaveGame sg;
    sg.player = fe.player;
    for (int slot = 0; slot < int(fe.player.ship.slots().size()); ++slot)
      if (const ShipSystems::Tank* t = fe.player.ship.tank(slot)) sg.tanks.push_back({slot, t->itemId, t->fill});
    sg.hasTanks = true;
    const auto file = tmpDir() / "opensarac_life_test.sav";
    auto rd = writeSave(file, sg) ? readSave(file) : std::nullopt;
    std::filesystem::remove(file);
    const bool saved = rd && rd->hasTanks && rd->tanks.size() == 2 && rd->tanks[0].slot == 16 && rd->tanks[0].fill == 77;
    lifeOk = CK(cls.oxygenPerMin == 3.5) && CK(cls.powerThrustPerMin == 3.5) && CK(start) && CK(minutes0 == 43) && CK(o2After == 147) &&
             CK(pwIdle == 80) && CK(pwDrive == 77) && CK(reserve) && CK(saved);
    std::printf("life: rates %.1f/%.1f start %d minutes %d o2 %d power idle %d drive %d reserve %d ticks saved %d\n",
                cls.oxygenPerMin, cls.powerThrustPerMin, start, minutes0, o2After, pwIdle, pwDrive, ticks, saved);
  }
  // Weapons (Cargo.cpp): launchers start installed (state 2) in the weapon bays 0..3 (flag 0x10), slot i = bay i-1;
  // fire uses the built-in cartridge, the same slot key again swaps in the next accepted cartridge (FUN_00417290)
  if (section({"weapons"})) {
    const Catalog cat = loadCatalog(*vfs);
    auto byKw = [&](const char* k) -> const CatalogItem* {
      for (const auto& it : cat.items) if (it.keyword == k) return &it;
      return nullptr;
    };
    const CatalogItem *launch = byKw("LIGHT_TORPEDO_LAUNCHER"), *lc = byKw("LIGHT_TORPEDO_CARTRIDGE"),
                      *sc = byKw("SHOCK_TORPEDO_CARTRIDGE"), *hc = byKw("HEAVY_TORPEDO_CARTRIDGE"),
                      *mines = byKw("FLOATING_MINES_LAUNCHER"), *mc = byKw("DEPTH_CHARGER_CARTRIDGE");
    Player p;
    p.ship.load(*vfs);
    bool ok = launch && lc && sc && hc && mines && mc;
    ok = ok && cargo::place(p, *launch) && cargo::place(p, *launch) && p.cargoState[0] == 2 && p.cargoState[1] == 2 &&
         p.cargo[size_t(p.ship.bayNeighbour(0, true))] == launch->id;
    const bool slots = ok && weapons::weaponAt(p, cat, 1) && weapons::weaponAt(p, cat, 2) && !weapons::weaponAt(p, cat, 3) &&
                       weapons::ammo(p, cat, 1) == 12 && weapons::loadedCartridge(p, cat, 1) == launch->cartridgeId;
    const bool compat = ok && weapons::accepts(*launch, *sc) && weapons::accepts(*launch, *lc) &&
                        !weapons::accepts(*launch, *hc) && weapons::accepts(*mines, *mc);
    const bool sel = weapons::select(p, cat, 2) && p.activeWeapon == 2 && !weapons::select(p, cat, 3) && p.activeWeapon == 2;
    int shots = 0;
    while (weapons::fire(p, cat)) ++shots;
    const bool noReload = !weapons::canReload(p, cat, 2);  // FUN_00417530: no cartridge in the cargo yet
    if (sc) cargo::place(p, *sc);
    const bool canRe = weapons::canReload(p, cat, 2) && !weapons::canReload(p, cat, 3);
    const bool reloaded = weapons::select(p, cat, 2) && weapons::ammo(p, cat, 2) == 12 &&
                          weapons::loadedCartridge(p, cat, 2) == sc->id;
    int emptyCart = -1;  // the old (empty, light) cartridge is now in the bays
    for (int b = 0; b < int(p.cargo.size()); ++b)
      if (p.cargo[size_t(b)] == lc->id && cargo::anchorOf(p, b) == b) emptyCart = b;
    const bool swapped = emptyCart >= 0 && cargo::fill(p, cat, emptyCart) == 0;
    weapons::selectNext(p, cat);
    weaponsOk = CK(slots) && CK(compat) && CK(sel) && CK(shots == 12) && CK(reloaded) && CK(swapped) && CK(p.activeWeapon == 1) && CK(noReload) && CK(canRe);
    std::printf("weapons: can reload %d/%d\n", noReload, canRe);
    std::printf("weapons: slots %d compat %d select %d shots %d reloaded %d swapped %d next %d\n", slots, compat, sel,
                shots, reloaded, swapped, p.activeWeapon);
  }
  // Weapon upgrades (FUN_00429710 masks, FUN_00429ca0 prices, FUN_00555790 & co. effects): light cartridge mask 0x36,
  // level 5 (Passage) 2 * 400 = 800 (abroad 880); upgraded cartridge swapped into the launcher -> damage 45;
  // manual detonation (level 1) keeps a mine in the water and Alt+Space sets it off
  if (section({"weaponUp"})) {
    const Catalog cat = loadCatalog(*vfs);
    auto byKw = [&](const char* k) -> const CatalogItem* {
      for (const auto& it : cat.items) if (it.keyword == k) return &it;
      return nullptr;
    };
    const CatalogItem *launch = byKw("LIGHT_TORPEDO_LAUNCHER"), *lc = byKw("LIGHT_TORPEDO_CARTRIDGE"),
                      *mlaunch = byKw("COMBAT_MINES_LAUNCHER"), *mc = byKw("COMBAT_MINES_CARTRIDGE");
    Player p;
    p.ship.load(*vfs);
    bool ok = launch && lc && mlaunch && mc && cargo::place(p, *launch) && cargo::place(p, *lc);
    int cb = -1;
    for (int b = 0; ok && b < int(p.cargo.size()); ++b)
      if (p.cargo[size_t(b)] == lc->id && cargo::anchorOf(p, b) == b) cb = b;
    const bool masks = lc && lc->upgradeMask == 0x36 && mc && mc->upgradeMask == 0x23;
    const bool city = cb >= 0 && weapons::canUpgrade(p, cat, cb, 5, 1) && !weapons::canUpgrade(p, cat, cb, 5, 2) &&
                      !weapons::canUpgrade(p, cat, cb, 0, 1) && weapons::canUpgrade(p, cat, cb, 1, 3);
    const int price = cb >= 0 ? weapons::upgradePrice(p, cat, cb, 5, false) : 0;
    const int priceAbroad = cb >= 0 ? weapons::upgradePrice(p, cat, cb, 5, true) : 0;
    if (cb >= 0) weapons::applyUpgrade(p, cat, cb, 5);
    const bool once = cb >= 0 && !weapons::canUpgrade(p, cat, cb, 5, 1);
    weapons::Shot plain, strong;
    weapons::select(p, cat, 1);
    weapons::fire(p, cat, &plain);
    weapons::select(p, cat, 1);  // same key again: swap in the upgraded cartridge
    weapons::fire(p, cat, &strong);
    // mines: manual detonation
    TestWorld world(*vfs);
    Player pm;
    pm.ship.load(*vfs);
    world.setCargo(&pm.cargo);
    world.setPlayer(&pm);
    world.setShip(&pm.ship);
    world.setPose(300.5f, 300.5f, 3000, 0, 0);
    ok = ok && cargo::place(pm, *mlaunch);
    weapons::applyUpgrade(pm, cat, 0, 1);  // launcher -> its loaded cartridge
    weapons::select(pm, cat, 1);
    world.update(0.02f);
    world.fireKey();
    for (int i = 0; i < 600; ++i) world.update(0.02f);  // 12 s: without the upgrade it would have become a terrain mine
    const int set = world.manualDetonate();
    // status text part (FUN_0042ae00): an upgraded weapon is named "Ausgebaut <class>"
    bool prefixed = false;
    for (const World::WeaponLine& l : world.weaponLines())
      if (!l.icon.empty()) prefixed = l.name.rfind("Ausgebaut ", 0) == 0;
    weaponUpOk = CK(ok) && CK(masks) && CK(city) && CK(price == 800) && CK(priceAbroad == 880) && CK(once) && CK(plain.damage == 30) &&
                 CK(strong.damage == 45) && CK(set == 1) && CK(prefixed);
    std::printf("weapon upgrades: masks %d city %d price %d/%d once %d damage %d -> %d, manual detonation %d, name prefix %d\n",
                masks, city, price, priceAbroad, once, plain.damage, strong.damage, set, prefixed);
  }
  // Burst emitter (FUN_00558fb0): 15 power units, smoke 1000 ms around the own SARAC (cloud.bi), 2000 ms cool-down;
  // without power nothing happens
  if (section({"emitter"})) {
    FrontEnd fe(*vfs);
    fe.newPlayer();
    fe.installStartTanks();
    const Catalog& cat = fe.catalog();
    const CatalogItem* em = nullptr;
    for (const auto& it : cat.items) if (it.keyword == "SONIC_RESONATOR") em = &it;  // FUN_00558fb0 in vtable 0x599ba4
    Player& p = fe.player;
    std::fill(p.cargo.begin(), p.cargo.end(), -1);
    p.cargoAnchor.clear(); p.cargoFill.clear(); p.cargoState.clear(); p.cargoAmmo.clear(); p.cargoPacked.clear();
    p.cargoUpgrades.clear();
    TestWorld world(*vfs);
    world.setCargo(&p.cargo);
    world.setPlayer(&p);
    world.setShip(&p.ship);
    world.setPose(300.5f, 300.5f, 1500, 0, 0);
    LifeSupport ls;
    const bool placed = em && cargo::place(p, *em, -1, 2) && weapons::select(p, cat, 1);  // installed (dragged in)
    const int before = ls.energyUnits(p.ship);
    world.update(0.02f);
    // a police boat 8 m ahead is a moving object of DAT_006439b8 too (FUN_00558fb0 -> MAAT vtable +0x48, type 5)
    PoliceBoat* pb = world.policeForTests().boats().empty() ? nullptr : &world.policeForTests().boats()[0];
    int pbDamage0 = 0;
    if (pb) {
      pb->active = true;
      pb->pos = world.subPos() + Vec3{0, 0, 800};
      pbDamage0 = pb->damage;
    }
    world.fireKey();
    const bool boatHit = pb && pb->damage > pbDamage0;
    const int after = ls.energyUnits(p.ship);
    const bool smoking = world.smokeMs() > 0;
    for (int i = 0; i < 25; ++i) world.update(0.02f);
    const bool clouds = world.effectsActive() > 0;
    world.fireKey();  // within the cool-down
    const int afterCool = ls.energyUnits(p.ship);
    while (p.ship.usePower(1)) {}
    for (int i = 0; i < 120; ++i) world.update(0.02f);
    const bool noPower = world.fireEmitter() == -1;
    // FUN_0054a240: a MAAT boat is a solid object (vtable +0x24 = 1) for the SARAC's test points, not for its own torpedo
    bool solidOk = false;
    if (pb) {
      pb->active = true;
      pb->pos = world.subPos() + Vec3{0, 0, 5000};
      const int bi = int(pb - &world.policeForTests().boats()[0]);
      solidOk = world.debugInsideObject(pb->pos, 1100, -1) && !world.debugInsideObject(pb->pos, 1100, bi) &&
                !world.debugInsideObject(pb->pos + Vec3{0, 5000, 0}, 1100, -1);
      std::printf("solid objects: police boat %d\n", solidOk);
    }
    // BURST_EMITTER (vtable 0x599e24, FUN_005592e0): 10 shots, one used; a decoy rising from the SARAC + 3 m; an
    // undamaged emitter turns every guided police torpedo (chance 100 %); the decoy ends with its sprite, the torpedoes
    // then lose their target (FUN_005330f0)
    bool burstOk = false;
    {
      FrontEnd fb(*vfs);
      fb.newPlayer();
      fb.installStartTanks();
      Player& q = fb.player;
      std::fill(q.cargo.begin(), q.cargo.end(), -1);
      q.cargoAnchor.clear(); q.cargoFill.clear(); q.cargoState.clear(); q.cargoAmmo.clear(); q.cargoPacked.clear();
      q.cargoUpgrades.clear(); q.cargoDamage.clear();
      const CatalogItem* be = nullptr;
      for (const auto& it : cat.items) if (it.keyword == "BURST_EMITTER") be = &it;
      TestWorld wb(*vfs);
      wb.setCargo(&q.cargo);
      wb.setPlayer(&q);
      wb.setShip(&q.ship);
      wb.setPose(300.5f, 300.5f, 1500, 0, 0);
      const bool bp = be && cargo::place(q, *be, -1, 2) && weapons::select(q, cat, 1);
      wb.update(0.02f);
      wb.debugPoliceTorpedo(wb.subPos() + Vec3{0, 0, 30000});
      wb.debugTowerTorpedo(wb.subPos() + Vec3{0, 0, -30000});  // class 0x2717 as well
      wb.fireKey();
      int bb = -1;
      for (int i = 0; i < int(q.cargo.size()); ++i) if (be && q.cargo[size_t(i)] == be->id) bb = cargo::anchorOf(q, i);
      const int shots = bb >= 0 ? q.cargoFill[size_t(bb)] : -9;
      const bool decoy = wb.burstsActive() == 1 && wb.policeTorpedoesOnBurst() == 1 && wb.towerTorpedoesOnBurst() == 1;
      int ticks = 0;
      while (wb.burstsActive() > 0 && ticks < 2000) { wb.update(0.02f); ++ticks; }
      // key ` (FUN_00460220): fires it although another weapon is selected; again within 2000 ms: nothing
      weapons::select(q, cat, 2);
      for (int i = 0; i < 110; ++i) wb.update(0.02f);
      wb.emitterKey();
      const int shots2 = bb >= 0 ? q.cargoFill[size_t(bb)] : -9;
      wb.emitterKey();
      const bool key = shots2 == 8 && q.cargoFill[size_t(bb)] == 8 && wb.burstsActive() == 1;
      burstOk = CK(bp) && CK(shots == 9) && CK(decoy) && CK(ticks < 2000) && CK(key);
      std::printf("burst emitter: placed %d, shots %d, decoy %d, gone after %d ticks, key %d\n", bp, shots, decoy, ticks, key);
    }
    // jammer (key J, FUN_0045fdc0 / FUN_0041f3e0): 2 units on, 2 more every 10 s, off again with J; text 198
    bool jamOk = false;
    {
      TestWorld wj(*vfs);
      FrontEnd fj(*vfs);
      fj.newPlayer();
      fj.installStartTanks();
      wj.setPlayer(&fj.player);
      wj.setShip(&fj.player.ship);
      wj.setCargo(&fj.player.cargo);
      wj.setPose(300.5f, 300.5f, 1500, 0, 0);
      const int e0 = ls.energyUnits(fj.player.ship);
      wj.toggleJammer();
      const std::string jm = wj.popMessage();
      const int e1 = ls.energyUnits(fj.player.ship);
      for (int i = 0; i < 505; ++i) wj.update(0.02f);  // 10.1 s
      const int e2 = ls.energyUnits(fj.player.ship);
      wj.toggleJammer();
      const bool off = !wj.jamming();
      jamOk = e0 - e1 == 2 && e1 - e2 == 2 && off && jm == cat.text(198);
      std::printf("jammer: energy %d -> %d -> %d, off %d, '%s'\n", e0, e1, e2, off, jm.c_str());
    }
    emitterOk = CK(burstOk) && CK(solidOk) && CK(jamOk) && CK(placed) && CK(before - after == 15) && CK(smoking) && CK(clouds) && CK(afterCool == after) && CK(noPower) && CK(boatHit);
    std::printf("burst emitter: placed %d, power %d -> %d (cool-down %d), smoke %d, clouds %d, without power %d, boat hit %d\n",
                placed, before, after, afterCool, smoking, clouds, noPower, boatHit);
  }
  // Targeting + guided torpedo (FUN_00534690 / FUN_005251f0 / FUN_00524960): an animal 120 m ahead becomes the target;
  // with the guidance upgrade (4) it is locked after 1000 ms, a guided torpedo aimed 10 deg off still hits it
  if (section({"guided"})) {
    const Catalog cat = loadCatalog(*vfs);
    const CatalogItem* launch = nullptr;
    for (const auto& it : cat.items) if (it.keyword == "LIGHT_TORPEDO_LAUNCHER") launch = &it;
    int bleeds = -1, blood = -1, bleedDead = -1;  // guided run: the hit animal bleeds (FUN_00402940 / FUN_0047fc80)
    auto run = [&](bool guided, int* cand, int* locked, int* dmg) {
      TestWorld world(*vfs);
      Player pl;
      pl.ship.load(*vfs);
      if (launch) cargo::place(pl, *launch);
      if (guided) weapons::applyUpgrade(pl, cat, 0, 4);
      weapons::select(pl, cat, 1);
      world.setCargo(&pl.cargo);
      world.setPlayer(&pl);
      world.setShip(&pl.ship);
      const auto& d = world.animalData();
      int target = -1;
      for (int i = 0; i < int(d.animals().size()) && target < 0; ++i)
        if (d.types()[size_t(d.animals()[size_t(i)].type)].trupIndex == 64 &&
            d.types()[size_t(d.animals()[size_t(i)].type)].maxDamageLevel > 0)
          target = i;
      if (target < 0) return -1;
      Vec3 a;
      for (int k = 0; k < 60; ++k) {  // keep 50 m south of it, facing north (yaw 0)
        world.animalPos(target, a);
        world.setPose(world.worldToCellX(a.x), world.worldToCellZ(a.z - 12000),
                      a.y - world.groundHeight(a.x, a.z - 12000), 0, 0);
        world.update(0.02f);
      }
      *cand = world.targetCandidate() == target;
      *locked = world.lockedTarget() == target;
      // FUN_0043f510: "Zielerfassung aktiviert" once, bracket around the locked target in the 3D view
      const std::string lockMsg = world.popMessage();
      std::vector<uint16_t> fb(640 * 480, 0);
      world.setView(World::View::Forward);
      world.draw(fb.data());
      int bracket = 0;
      for (int y = 140; y < 340; ++y)
        for (int x = 220; x < 420; ++x) bracket += fb[size_t(y) * 640 + x] == 0xFFE0;
      if (guided && (lockMsg.find("Zielerfassung") == std::string::npos || bracket < 20)) *locked = 0;
      if (!guided && bracket > 0) *cand = 0;
      world.animalPos(target, a);
      world.setPose(world.worldToCellX(a.x), world.worldToCellZ(a.z - 12000),
                    a.y - world.groundHeight(a.x, a.z - 12000), 10, 0);
      const int before = d.animals()[size_t(target)].damage;
      world.fireKey();
      for (int t2 = 0; t2 < 400; ++t2) world.update(0.02f);
      *dmg = d.animals()[size_t(target)].damage - before;
      if (guided) {
        bleeds = world.debugBleeds();
        blood = 0;
        for (const auto& e : world.debugEffects()) blood += e.op == 2 && e.frameMs == 200;
        bleedDead = d.animals()[size_t(target)].dead;
      }
      return target;
    };
    int c1 = 0, l1 = 0, d1 = 0, c2 = 0, l2 = 0, d2 = 0;
    const int t1 = run(false, &c1, &l1, &d1), t2 = run(true, &c2, &l2, &d2);
    guidedOk = CK(t1 >= 0) && CK(t2 >= 0) && CK(c1) && CK(!l1) && CK(d1 == 0) && CK(c2) && CK(l2) && CK(d2 > 0) &&
               CK(bleedDead == 0) && CK(bleeds == 1) && CK(blood >= 3);
    std::printf("bleeding: %d entries, %d blood sprites (dead %d)\n", bleeds, blood, bleedDead);
    std::printf("targeting: plain cand %d locked %d hit %d / guided cand %d locked %d hit %d\n", c1, l1, d1, c2, l2, d2);
  }
  // Damage of KLP objects (FUN_00410f60 / FUN_0042fed0): the rest after the armor is shared by tanks, armor plates and
  // cargo devices; a tank leaks (FUN_0042c980), a launcher at >= 80 % fires with e = 0 (FUN_00555cb0); repair price of a
  // tank 500 * units * rate / 100
  if (section({"klp"})) {
    FrontEnd fe(*vfs);
    fe.newPlayer();
    fe.installStartTanks();
    const Catalog& cat = fe.catalog();
    Player& p = fe.player;
    const CatalogItem* launch = nullptr;
    for (const auto& it : cat.items) if (it.keyword == "LIGHT_TORPEDO_LAUNCHER") launch = &it;
    TestWorld world(*vfs);
    world.setCargo(&p.cargo);
    world.setPlayer(&p);
    world.setShip(&p.ship);
    world.setPose(300.5f, 300.5f, 1500, 0, 0);
    int tankSlot = -1;
    for (int sl = 0; sl < int(p.ship.slots().size()); ++sl)
      if (p.ship.tank(sl) && p.ship.tank(sl)->kind == 0) tankSlot = sl;
    int lb = -1;
    std::fill(p.cargo.begin(), p.cargo.end(), -1);
    p.cargoAnchor.clear(); p.cargoFill.clear(); p.cargoState.clear(); p.cargoAmmo.clear(); p.cargoPacked.clear();
    p.cargoUpgrades.clear(); p.cargoDamage.clear();
    if (launch && cargo::place(p, *launch)) lb = cargo::anchorOf(p, weapons::weaponBay(p, 1));
    // a good (FUN_0042d6b0: durability parameter 0 -> vtable +0x100 = +0x24 / 10000 = 0) takes no damage (A28)
    const CatalogItem* good = nullptr;
    for (const auto& it : cat.items) if (it.refill == Refill::Goods && !good) good = &it;
    int gb = -1;
    if (good && cargo::place(p, *good))
      for (int b = 0; b < int(p.cargo.size()); ++b) if (p.cargo[size_t(b)] == good->id && gb < 0) gb = cargo::anchorOf(p, b);
    for (int i = 0; i < 20; ++i) world.debugDamageShip(60, 0);
    const int goodD = gb >= 0 && gb < int(p.cargoDamage.size()) ? p.cargoDamage[size_t(gb)] : -1;
    const int tankD = tankSlot >= 0 ? p.ship.tank(tankSlot)->damage : -1;
    const int cargoD = lb >= 0 ? p.cargoDamage[size_t(lb)] : -1;
    // leak: tank at 95 % -> (15 * 95) * 20 / 60000 * 0.01 = 0.00475 units per tick -> ~1 unit in 211 ticks
    ShipSystems::Tank* t = tankSlot >= 0 ? p.ship.tank(tankSlot) : nullptr;
    int lost = 0, fill0 = 0;
    if (t) {
      t->damage = t->maxDamage * 95 / 100;
      fill0 = t->fill;
      for (int i = 0; i < 1000; ++i) lost += p.ship.leakTick();
    }
    const int price = tankSlot >= 0 ? p.ship.repairPrice(tankSlot, false) : -1;
    const int expect = t ? 500 * ((t->damage + 9999) / 10000) * t->repairRate / 100 : -2;
    // broken launcher
    weapons::Shot sh;
    if (lb >= 0) for (int c : cargo::cellsOf(p, lb)) p.cargoDamage[size_t(c)] = 40 * 10000 * 85 / 100;
    // status silhouette (FUN_00443280): a cargo bay shows its item's damage level (85 % -> (100, 0, 0)), an empty bay
    // (30, 30, 30)
    int mLaunch = -1, mEmpty = -1;
    for (const auto& sl : p.ship.slots()) {
      const int b = p.ship.bayForMask(sl.maskId);
      if (b < 0) continue;
      if (lb >= 0 && cargo::anchorOf(p, b) == lb && mLaunch < 0) mLaunch = sl.maskId;
      if (p.cargo[size_t(b)] < 0 && mEmpty < 0) mEmpty = sl.maskId;
    }
    const bool statusOk =
        mLaunch >= 0 && mEmpty >= 0 && world.statusColour(mLaunch) == 0x6000 &&
        world.statusColour(mEmpty) == uint16_t(((0x1e & 0xf8) << 8) | ((0x1e & 0xfc) << 3) | (0x1e >> 3));
    std::printf("status silhouette: damaged launcher bay %04X, empty bay %04X\n",
                mLaunch >= 0 ? world.statusColour(mLaunch) : 0, mEmpty >= 0 ? world.statusColour(mEmpty) : 0);
    weapons::select(p, cat, 1);
    weapons::fire(p, cat, &sh);
    klpOk = CK(statusOk) && CK(tankD > 0) && CK(cargoD > 0) && CK(t) && CK(lost >= 4) && CK(lost <= 5) && CK(t->fill == fill0 - lost) && CK(price == expect) &&
            CK(price > 0) && CK(sh.damage == 0) && CK(sh.range == 0) && CK(goodD == 0);
    std::printf("klp damage: good %d, tank %d cargo %d, leak %d units in 20 s, tank repair %d, broken launcher damage %d range %d\n",
                goodD, tankD, cargoD, lost, price, sh.damage, sh.range);
  }
  // A damaged tank leaks once per 20-ms player tick, together with the consumption (FUN_004b66a0: FUN_004b65d0, then
  // FUN_00415f30 -> FUN_0042c980 / FUN_0042ccc0) - the same over two seconds at any frame rate.
  if (section({"leakRate"})) {
    FrontEnd fe(*vfs);
    fe.newPlayer();
    fe.installStartTanks();
    Player& p = fe.player;
    TestWorld world(*vfs);
    world.setCargo(&p.cargo);
    world.setPlayer(&p);
    world.setShip(&p.ship);
    world.setPose(300.5f, 300.5f, 1500, 0, 0);
    ShipSystems::Tank* tank = nullptr;
    for (int sl = 0; sl < int(p.ship.slots().size()); ++sl)
      if (p.ship.tank(sl) && p.ship.tank(sl)->kind == 0) tank = p.ship.tank(sl);
    // 95 % damage: (95 - 80) * 95 * 20 / 60000 * 0.01 = 0.00475 units per tick; 100 ticks stay below one unit
    const double perTick = 15.0 * 95.0 * 20.0 / 60000.0 * 0.01;
    struct Run { int framesPerSecond; double ticks; };
    std::vector<Run> runs;
    if (tank) {
      tank->damage = tank->maxDamage * 95 / 100;
      for (int framesPerSecond : {10, 30, 50, 60, 144}) {
        tank->leak = 0;
        const int fill = tank->fill;
        for (int frame = 0; frame < 2 * framesPerSecond; ++frame) world.update(1.0f / float(framesPerSecond));
        runs.push_back({framesPerSecond, tank->fill == fill ? tank->leak / perTick : -1.0});
      }
    }
    bool everyRate = runs.size() == 5;
    for (const Run& run : runs) {
      everyRate = everyRate && CK(run.ticks >= 99 - 1e-6) && CK(run.ticks <= 101 + 1e-6);
      std::printf("leak rate: %3d frames/s -> %.2f leak ticks in 2 s (expected 100)\n", run.framesPerSecond, run.ticks);
    }
    leakRateOk = CK(tank != nullptr) && everyRate;
  }
}
