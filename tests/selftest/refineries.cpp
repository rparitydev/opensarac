// Self test: refineries, towers, sprites, outposts
#include "selftest/common.h"

void runRefineries() {
  // Refineries (FUN_005186f0 / FUN_00516590): 70 refineries; Refinery#1 at (-5090, -12350) m, owners 1 and 4,
  // 5 box places + 4 torpedo platforms; places rotated by DirXZ
  if (section({"ref"})) {
    RefineryData rd;
    const bool ok = loadRefineries(*vfs, rd);
    const Refinery* r1 = ok ? &rd.refineries[0] : nullptr;
    int boxes = 0, towers = 0;
    if (r1)
      for (const auto& p : r1->places) (p.torpedo ? towers : boxes)++;
    const Refinery* r2 = ok && rd.refineries.size() > 1 ? &rd.refineries[1] : nullptr;  // DirXZ (724,724)
    refOk = CK(ok) && CK(rd.refineries.size() == 70) && CK(r1->name == "Refinery#1") && CK(r1->x == -509000) && CK(r1->z == -1235000) &&
            CK(r1->ownerMask == 9) && CK(boxes == 5) && CK(towers == 4) && CK(r1->places[0].x == r1->x) && CK(r1->places[0].z == r1->z - 2000) &&
            CK(r2) && CK(r2->dirX == 724) && CK(r2->dirZ == 724) && CK(rd.mainObject == "object\\refinery\\refinery.ob");
    std::printf("refineries: %zu, #1 owners %x boxes %d towers %d first box (%d,%d)\n", rd.refineries.size(),
                r1 ? r1->ownerMask : 0, boxes, towers, r1 ? r1->places[0].x - r1->x : 0, r1 ? r1->places[0].z - r1->z : 0);
  }
  // Refinery claim + docking (FUN_00511590 / FUN_0051a110 / FUN_004c4160): REFINERY_BOX_1 in weapon slot 1, beam on,
  // stopped next to a free box place of Refinery#1 -> placed, the player owns it; then the docking probe on a gate
  if (section({"refDock"})) {
    const Catalog cat = loadCatalog(*vfs);
    TestWorld world(*vfs);
    Player pl;
    pl.ship.load(*vfs);
    for (const auto& it : cat.items)
      if (it.keyword == "REFINERY_BOX_1" || it.keyword == "REFINERY_BOX_3") cargo::place(pl, it, -1, 2);  // installed
    world.setCargo(&pl.cargo);
    world.setPlayer(&pl);
    world.setShip(&pl.ship);
    Refinery& r = world.refineries().refineries[0];
    // rules (placeRefineryBox): level 3 first -> 602, moving -> 140
    Refinery copy = r;
    const bool rules = placeRefineryBox(copy, 0, 3, true) == 602 && placeRefineryBox(copy, 0, 1, false) == 140;
    const RefineryPlace& p0 = r.places[1];
    // beam reaches 15..75 m
    world.setPose(world.worldToCellX(float(p0.x)), world.worldToCellZ(float(p0.z - 1600)), 600, 0, 0);
    world.update(0.02f);
    world.toggleBeam();
    weapons::select(pl, cat, 1);
    // FUN_00512d40: from behind the building (60 m north of place 0, heading south) the way crosses it -> 599/600
    std::string blockedMsg;
    {
      const RefineryPlace& q0 = r.places[0];
      world.setPose(world.worldToCellX(float(q0.x)), world.worldToCellZ(float(q0.z + 6000)), 600, 180, 0);
      world.update(0.02f);
      world.setView(World::View::Cockpit);
      world.aimBeamAt(Vec3{float(q0.x), 0, float(q0.z)});
      blockedMsg = world.fireKey();
      world.setPose(world.worldToCellX(float(p0.x)), world.worldToCellZ(float(p0.z - 1600)), 600, 0, 0);
      world.update(0.02f);
    }
    const bool blocked = blockedMsg == cat.text(599) + "\n" + cat.text(600) && world.unitFlightsActive() == 0 &&
                         cargo::itemCount(pl) == 2;
    std::printf("refinery unit way blocked %d '%s'\n", blocked, blockedMsg.c_str());
    world.setView(World::View::Cockpit);  // FUN_005380c0: the beam point must lie on the platform
    world.aimBeamAt(Vec3{float(p0.x + 800), 0, float(p0.z)});
    int riBeside = -1;
    const bool beside = world.selectedPlatform(&riBeside) < 0;  // 8 m beside it: no target
    world.aimBeamAt(Vec3{float(p0.x), 0, float(p0.z)});
    int riOn = -1;
    const bool onIt = world.selectedPlatform(&riOn) == 1 && riOn == 0;
    std::printf("refinery beam target: beside %d, on place 1 %d\n", beside, onIt);
    std::string msg = world.fireKey();
    // FUN_005118a0: the unit flies (500 cm/s) and is set on arrival (FUN_0051a110), then the claim message
    const bool flew = msg.empty() && world.unitFlightsActive() == 1 && r.state == 0;
    int unitTicks = 0;
    for (; unitTicks < 1000 && world.unitFlightsActive() > 0; ++unitTicks) world.update(0.02f);
    if (msg.empty()) msg = world.popMessage();
    std::printf("refinery unit flight: flew %d, %d ticks\n", flew, unitTicks);
    const bool claimed = flew && blocked && beside && onIt && r.state == 1 && r.level() == 1 && cargo::itemCount(pl) == 1 && pl.refineries.size() == 1;
    // dock: heading +x, probe = sub + reach on gate 0 (local (-491, -197, 455))
    const float reach = world.shipClassData().dockingReach;
    const float gx = float(r.x) - 491, gz = float(r.z) + 455;
    const float sx = gx - reach;
    Vec3 gate{gx, 0, gz};
    world.setPose(world.worldToCellX(sx), world.worldToCellZ(gz), 0, 90, 0);
    const float groundAtSub = world.groundHeight(sx, gz);
    (void)gate;
    const int dockedBefore = world.dockableRefinery();
    // move the sub to the gate height (instance y - 197)
    world.setPose(world.worldToCellX(sx), world.worldToCellZ(gz), world.refineryGateY(0) - groundAtSub, 90, 0);
    const int noDevice = world.dockableRefinery();  // FUN_004c4160: docking device (+0x28C, key D) needed
    const bool on = world.toggleDockingDevice();
    const int docked = world.dockableRefinery();
    world.toggleDockingDevice();  // off ...
    const bool tooSoon = !world.toggleDockingDevice();  // ... on again only after 2000 ms (FUN_004bef40, +0x2A4)
    for (int i = 0; i < 101; ++i) world.update(0.02f);
    const bool later = world.toggleDockingDevice();
    // FUN_00533600 / FUN_0054ee50: the own refinery is a blue 5x5 square on the sonar (16 frame pixels)
    int blueSq = 0;
    {
      // (with the docking device out the display shows the docking camera, FUN_00532890 -> FUN_0043b350)
      if (world.dockingDevice()) world.toggleDockingDevice();
      world.setView(World::View::Cockpit);
      std::vector<uint16_t> fb(640 * 480, 0);
      world.draw(fb.data());
      for (int y = 302; y < 302 + 94; ++y)
        for (int x = 512; x < 512 + 112; ++x) blueSq += fb[size_t(y) * 640 + x] == 0x001F;
    }
    std::printf("refinery sonar marker: %d blue pixels\n", blueSq);
    refDockOk = CK(rules) && CK(claimed) && CK(noDevice == -1) && CK(on) && CK(docked == 0) && CK(tooSoon) && CK(later) && CK(blueSq >= 12);  // one frame pixel may lie under the centre marker
    // FUN_00519e70: the place is taken while the unit (level 3) flies -> a new unit lies as a salvage object nearby
    {
      if (world.dockingDevice()) world.toggleDockingDevice();
      const RefineryPlace& p2 = r.places[2];
      world.setPose(world.worldToCellX(float(p2.x)), world.worldToCellZ(float(p2.z - 1600)), 600, 0, 0);
      world.update(0.02f);
      if (!world.beamOn()) world.toggleBeam();
      for (int slot = 1; slot <= 4; ++slot) {  // the weapon slot holding REFINERY_BOX_3
        const int wb = weapons::weaponBay(pl, slot);
        const CatalogItem* wi = wb >= 0 ? cat.find(pl.cargo[size_t(wb)]) : nullptr;
        if (wi && wi->keyword == "REFINERY_BOX_3") { weapons::select(pl, cat, slot); break; }
      }
      cargo::sync(pl);  // FUN_005118a0 / FUN_00519e70: the device damage (+0x28) travels with the unit (+0x210)
      if (const int a = cargo::anchorOf(pl, weapons::weaponBay(pl, pl.activeWeapon)); a >= 0) pl.cargoDamage[size_t(a)] = 33333;
      world.setView(World::View::Cockpit);
      world.aimBeamAt(Vec3{float(p2.x), 0, float(p2.z)});
      const int carc0 = world.carcassCount();
      const std::string m3 = world.fireKey();
      const bool flying3 = m3.empty() && world.unitFlightsActive() == 1;
      r.places[2].level = 2;  // taken meanwhile
      for (int t = 0; t < 1000 && world.unitFlightsActive() > 0; ++t) world.update(0.02f);
      for (int t = 0; t < 5000 && world.carcassFalling(carc0); ++t) world.update(0.02f);  // sinks (FUN_005221c0)
      const bool dropped = flying3 && world.carcassCount() == carc0 + 1 && r.places[2].level == 2 &&
                           world.debugCarcassDamage(carc0) == 33333 && !world.carcassFalling(carc0);
      std::printf("refinery unit on a taken place: flying %d '%s', dropped as salvage %d\n", flying3, m3.c_str(), dropped);
      refDockOk = CK(refDockOk) && CK(dropped);
    }
    std::printf("refinery dock: rules %d claim '%s' state %d level %d docked %d (before %d, without device %d), device "
                "on again too soon %d / after 2 s %d\n", rules, msg.c_str(), r.state, r.level(), docked, dockedBefore,
                noDevice, !tooSoon, later);
  }
  // Refinery economy (FUN_00510490 / FUN_00518090): 20 full containers of Jjenek (p = 54/57/77/19, fill 300 = 150 units each)
  // give 3240/3420/4620 points; a light cartridge costs its p1..p3; p4 (19 * 6000 / 100 = 1140) -> 570 units of 152
  if (section({"refEco"})) {
    const Catalog cat = loadCatalog(*vfs);
    const CatalogItem* jj = cat.find(30);
    const CatalogItem* lc = nullptr;
    for (const auto& it : cat.items) if (it.keyword == "LIGHT_TORPEDO_CARTRIDGE") lc = &it;
    RefineryEconomy e;
    for (int i = 0; i < 20; ++i) e.deposit(30, 150);  // full raw container: fill 300 -> 150 units
    const int r0 = e.resource(cat, 0), r1 = e.resource(cat, 1), r2 = e.resource(cat, 2);
    e.order(lc ? lc->id : 0, 1);
    bool full = false;
    const bool made = e.produce(cat, &full);
    const int c0 = lc ? lc->price[0] : 0, c1 = lc ? lc->price[1] : 0, c2 = lc ? lc->price[2] : 0;
    refEcoOk = CK(jj) && CK(lc) && CK(e.goods.size() == 1) && CK(r0 == 3240) && CK(r1 == 3420) && CK(r2 == 4620) && CK(made) && CK(!full) &&
               CK(e.producedCount() == 1) && CK(e.points[0] == 3240 - c0) && CK(e.points[1] == 3420 - c1) && CK(e.points[2] == 4620 - c2) &&
               CK(e.goods.size() == 1) && CK(e.goods[0].first == 152) && CK(e.goods[0].second == 570) && CK(e.queue.empty());
    // not enough for 10 more: piece by piece
    e.order(lc ? lc->id : 0, 10);
    e.produce(cat, &full);
    std::printf("refinery economy: points %d/%d/%d, cost %d/%d/%d, produced %d, left %d/%d/%d, refined %d, queue %zu\n",
                r0, r1, r2, c0, c1, c2, e.producedCount(), e.points[0], e.points[1], e.points[2],
                e.goods.empty() ? 0 : e.goods[0].second, e.queue.size());
  }
  // Refinery trade (FUN_00508b10 put/get/fill, FUN_0050b0a0 take, screens FUN_00478b80): 2 full Jjenek containers
  // (fill 300 -> 150 units each) go in with "all", one comes back packed (fill 300 = 300 units); a light cartridge is
  // produced and taken into the cargo; the own refinery opens on the hub OWNERBOR.DLG
  if (section({"refTrade"})) {
    FrontEnd fe(*vfs);
    Player& p = fe.player;
    const Catalog& cat = fe.catalog();
    const CatalogItem* jj = cat.find(30);
    const CatalogItem* lc = nullptr;
    for (const auto& it : cat.items) if (it.keyword == "LIGHT_TORPEDO_CARTRIDGE") lc = &it;
    std::fill(p.cargo.begin(), p.cargo.end(), -1);
    p.cargoAnchor.clear(); p.cargoFill.clear(); p.cargoState.clear(); p.cargoAmmo.clear(); p.cargoPacked.clear();
    RefineryEconomy& e = p.refinery(5).eco;
    bool ok = jj && lc && cargo::place(p, *jj) && cargo::place(p, *jj);
    const int bay = ok ? cargo::anchorOf(p, int(std::find(p.cargo.begin(), p.cargo.end(), 30) - p.cargo.begin())) : 0;
    const int units = ok ? reftrade::unitsOf(p, cat, bay) : 0;
    const int put = ok ? reftrade::put(p, cat, e, bay, true) : 0;
    const bool emptied = std::count(p.cargo.begin(), p.cargo.end(), 30) == 0;
    // FUN_00508b10 -> FUN_0040fa70 at the selected field: refused on a taken field, then placed at a free one (bay 3)
    bool fieldOk = true;
    if (ok) {
      Player q = p;
      RefineryEconomy eq = e;
      cargo::place(q, *lc, 3, 0);  // field 3 taken
      fieldOk = !reftrade::get(q, cat, eq, 0, 3) && reftrade::get(q, cat, eq, 0, 7) && cargo::anchorOf(q, 7) >= 0 &&
                q.cargo[7] == 30;
    }
    const bool got = ok && fieldOk && reftrade::get(p, cat, e, 0);
    const int gb = int(std::find(p.cargo.begin(), p.cargo.end(), 30) - p.cargo.begin());
    const int gotUnits = got && gb < int(p.cargo.size()) ? reftrade::unitsOf(p, cat, gb) : 0;  // packed: 300
    const bool packed = got && gb < int(p.cargoPacked.size()) && p.cargoPacked[size_t(gb)] == 1;
    const int left = e.goods.empty() ? -1 : e.goods[0].second;  // 0 -> entry removed (300 taken of 300)
    reftrade::put(p, cat, e, gb, false);  // back in: 300 units (not enough for a cartridge: leftover points)
    e.points[0] = e.points[1] = e.points[2] = 5000;
    e.order(lc ? lc->id : 0, 1);
    const bool made = e.produce(cat);
    const bool taken = made && reftrade::takeProduced(p, cat, e, 0) && e.produced.empty() &&
                       std::count(p.cargo.begin(), p.cargo.end(), lc ? lc->id : -2) == 1;
    // flow: own refinery -> hub, 211 raw goods = class RefOwnerDialog, 214 factory, 212 storage (empty: stays)
    fe.refinery = {};
    FrontEnd::RefineryInfo ri;
    ri.index = 5; ri.name = "Test"; ri.own = true;
    fe.enterRefinery(ri);
    const bool hub = fe.refineryScreen() == RefineryScreens::Screen::Hub;
    fe.openRefineryScreen(RefineryScreens::Screen::Factory);
    const bool fac = fe.refineryScreen() == RefineryScreens::Screen::Factory;
    // map screen (FUN_0050ecc0 0xF): home city ellipse at window + MAPX/MAPZ (blue, top point y-4), neutral cities
    // not drawn, refinery = blue 2 px cross, player = red cross
    bool refMapOk = false;
    {
      const int oldHome = fe.homeCity;
      fe.homeCity = 2;
      fe.refinery.cityMap = {{{50, 60}, {213, 100}, {300, 300}, {100, 400}}};
      fe.refinery.x = 0; fe.refinery.z = 0; fe.refinery.playerX = 1000000; fe.refinery.playerZ = 0;
      fe.openRefineryScreen(RefineryScreens::Screen::Map);
      Framebuffer fb;
      fe.draw(fb);
      auto at = [&](int x, int y) { return fb.px[size_t(y) * kScreenW + x]; };
      refMapOk = fe.refineryScreen() == RefineryScreens::Screen::Map && at(15 + 213, 18 + 100 - 4) == 0x001F &&
                 at(15 + 213 + 4, 18 + 100) == 0x001F && at(15 + 50, 18 + 60 - 4) != 0x07E0 &&
                 at(240, 243) == 0x001F && at(239, 240) == 0x001F && at(242, 242) == 0x001F &&
                 at(347, 243) == 0xF800 && at(347, 241) == 0xF800;
      std::printf("refinery map: %d (city %04x, refinery %04x, player %04x)\n", refMapOk, at(228, 114), at(240, 243),
                  at(347, 243));
      fe.homeCity = oldHome;
      fe.openRefineryScreen(RefineryScreens::Screen::Factory);
    }
    // raw goods list 661 (FUN_005086a0): category line -> type code FUN_00417be0 (4, 0, 2, 3, 1, 5), "%d kg" column
    bool rawCatOk = false;
    {
      auto byKind = [&](const char* k) {
        for (const CatalogItem& it : cat.items) if (it.kind == k) return &it;
        return static_cast<const CatalogItem*>(nullptr);
      };
      const CatalogItem *veg = byKind("Vegetable"), *fish = byKind("SmallFish"), *meat = byKind("Meat"),
                        *food = byKind("RefinedFood"), *stone = byKind("MetStone");
      if (veg && fish && meat && food && stone) {
        RefineryEconomy er;
        er.goods = {{veg->id, 10}, {fish->id, 20}, {meat->id, 30}, {food->id, 40}, {stone->id, 50}};
        Player pr = p;
        RefineryScreens rs(cat, pr);
        DialogView v;
        rs.attach(v, RefineryScreens::Screen::Raw, er);
        auto lines = [&](int c) { rs.setCategory(v, c); return v.linesOverride[661]; };
        const auto l0 = lines(0), l2 = lines(2), l3 = lines(3), l4 = lines(4), l5 = lines(5);
        rawCatOk = l0.size() == 1 && l0[0] == veg->name + "\t10 " + cat.text(344) && l2.size() == 1 &&
                   l2[0].rfind(fish->name, 0) == 0 && l3.size() == 1 && l3[0].rfind(meat->name, 0) == 0 &&
                   l4.size() == 1 && l4[0].rfind(stone->name, 0) == 0 && l5.size() == 1 && l5[0].rfind(food->name, 0) == 0;
        // the list has tab stops (fields 16.., FUN_005632d0) for the second column
        int tabs = -1;
        if (auto d = loadDialog(*vfs, "dlg\\manpl\\rfown24.dlg"))
          for (const auto& w : d->widgets)
            if (w.id == 661 && w.fields.size() > 17) tabs = w.fields[16];
        rawCatOk = rawCatOk && tabs >= 2;
        // factory arrows (FUN_004f6c90 0x1C): no list selected -> 53/66 scroll 501 while lines remain below; after a
        // selection in 501 (0x26 -> DAT_006434ec = 1) they move the selection and keep it visible
        Ui ui(*vfs);
        DialogView fv;
        if (auto d = loadDialog(*vfs, "DLG\\MANPL\\rfmanpl.dlg")) fv.dlg = *d;
        RefineryScreens fs(cat, pr);
        fs.attach(fv, RefineryScreens::Screen::Factory, er);
        const int n = int(fv.linesOverride[501].size()), vis = ui.textBoxRows(fv, 501);
        for (int k = 0; k < n + 3; ++k) fs.click(ui, fv, 0, 0, 66);
        const int scrolled = fv.lineScroll[501];
        for (int k = 0; k < n + 3; ++k) fs.click(ui, fv, 0, 0, 53);
        const bool scrollOk = n > vis && scrolled == n - vis && fv.lineScroll[501] == 0 && fv.lineHighlight[501] == -1;
        const bool f11None = fs.describedItem() == -1;  // no list selected yet: F11 describes nothing
        fs.setFactorySelection(fv, 1, 0);
        const auto prods = reftrade::producible(cat);
        const bool f11Product = !prods.empty() && fs.describedItem() == prods[0]->id;
        for (int k = 0; k < vis + 1; ++k) fs.click(ui, fv, 0, 0, 66);
        const bool moveOk = fv.lineHighlight[501] == vis + 1 && fv.lineScroll[501] == 2;
        fs.click(ui, fv, 0, 0, 53);
        const bool backOk = fv.lineHighlight[501] == vis && fv.lineScroll[501] == 2;
        // upgrade options (FUN_004f8b60 / FUN_004f6c90 0x2B): queue entry of a light torpedo cartridge (levels
        // 1, 2, 4, 5), licences 1 and 2 -> rows 641/642, box 652 sets level 2 (+0x14), made piece carries it
        bool upOk = false;
        if (const CatalogItem* ltc = [&]() -> const CatalogItem* {
              for (const CatalogItem& it : cat.items) if (it.keyword == "LIGHT_TORPEDO_CARTRIDGE") return &it;
              return nullptr;
            }()) {
          const int lic = 0x06;
          fs.licences = &lic;
          RefineryEconomy eu;
          eu.points[0] = eu.points[1] = eu.points[2] = 100000;
          eu.order(ltc->id, 1);
          fs.attach(fv, RefineryScreens::Screen::Factory, eu);
          fs.setFactorySelection(fv, 2, 0);
          // F11 (FUN_004f6c90 0x16, A179): list 502 last selected -> the queue entry's type, not a product of 501
          const bool f11Queue = fs.describedItem() == ltc->id;
          const bool rows = !fv.hidden.count(641) && !fv.hidden.count(642) && fv.hidden.count(643) &&
                            fv.textOverride[642] == cat.text(379) && !fv.checks[652];
          int bx = -1, by = -1;
          for (const auto& w : fv.dlg.widgets) if (w.tag == 'k' && w.id == 652) { bx = w.x + 4; by = w.y + 4; }
          fs.click(ui, fv, bx, by, -1);
          const bool set = eu.queue[0].mask == 4 && fv.checks[652];
          const bool made = eu.produce(cat) && eu.produced.size() == 1 && eu.produced[0].mask == 4;
          Player pu = pr;
          const std::vector<int> before = pu.cargo;
          const bool taken = made && reftrade::takeProduced(pu, cat, eu, 0);
          int a = -1;
          for (int b = 0; b < int(pu.cargo.size()) && a < 0; ++b)
            if (pu.cargo[size_t(b)] == ltc->id && before[size_t(b)] != ltc->id) a = b;
          upOk = CK(rows) && CK(set) && CK(made) && CK(taken) && CK(a >= 0 && pu.cargoUpgrades[size_t(a)] == 4) &&
                 CK(f11Queue);
          std::printf("factory upgrades: rows %d set %d made %d taken %d\n", rows, set, made, taken);
          fs.licences = nullptr;
        }
        rawCatOk = rawCatOk && CK(upOk);
        // device list 501 (FUN_004184a0, vtable +0x180): no shock torpedo launcher, no decoder, no control box
        bool listOk = !reftrade::producible(cat).empty();
        for (const CatalogItem* it : reftrade::producible(cat))
          if (it->keyword == "SHOCK_TORPEDO_LAUNCHER" || it->keyword == "ALIEN_DECODER" ||
              it->keyword.find("CONTROL_BOX") != std::string::npos || it->keyword.rfind("REFINERY_BOX", 0) == 0 ||
              it->refill == Refill::Goods || it->artifact != CatalogItem::Artifact::None)
            listOk = false;
        rawCatOk = rawCatOk && CK(listOk);
        std::printf("factory arrows: %d lines, %d visible, scrolled %d, move %d back %d\n", n, vis, scrolled, moveOk, backOk);
        rawCatOk = rawCatOk && CK(scrollOk) && CK(moveOk) && CK(backOk) && CK(f11None) && CK(f11Product);
        std::printf("refinery raw list: %d ('%s', %d tabs)\n", rawCatOk, l0.empty() ? "" : l0[0].c_str(), tabs);
      }
    }
    // savegame round trip of the economy and the packed flag
    e.goods = {{30, 77}};
    e.queue = {{lc ? lc->id : 0, 3, 0x12}};
    e.produced = {{lc ? lc->id : 0, 2}};
    if (!p.cargoPacked.empty()) p.cargoPacked[0] = 1;
    SaveGame sg;
    sg.name = "reftest";
    sg.player = p;
    const auto file = tmpDir() / "opensarac_reftrade.sav";
    auto rd = writeSave(file, sg) ? readSave(file) : std::nullopt;
    std::filesystem::remove(file);
    const RefineryEconomy* re = nullptr;
    if (rd) for (const auto& r : rd->player.refineries) if (r.index == 5) re = &r.eco;
    const bool saved = re && re->goods == e.goods && re->queue.size() == 1 && re->queue[0].count == 3 &&
                       re->produced.size() == 1 && re->produced[0].count == 2 && re->queue[0].mask == 0x12 && re->points[0] == e.points[0] &&
                       !rd->player.cargoPacked.empty() && rd->player.cargoPacked[0] == 1;
    refTradeOk = CK(saved) && CK(ok) && CK(units == 150) && CK(put == 300) && CK(emptied) && CK(got) && CK(gotUnits == 300) && CK(packed) && CK(left == -1) &&
                 CK(made) && CK(taken) && CK(hub) && CK(fac) && CK(refMapOk) && CK(rawCatOk) && CK(!reftrade::producible(cat).empty());
    std::printf("refinery trade: units %d, put %d, emptied %d, get %d (%d units, packed %d), produced+taken %d, "
                "screens %d/%d, producible %zu, saved %d\n", units, put, emptied, got, gotUnits, packed, taken, hub, fac,
                reftrade::producible(cat).size(), saved);
  }
  // Refinery customer (FUN_0050c9c0): sell 2 Jjenek ("all") to a city refinery = 2 x city sell price; a launcher
  // is not accepted; a player refinery pays (regulator + 100) % from its account; buying moves the price to it
  if (section({"refCust"})) {
    FrontEnd fe(*vfs);
    Player& p = fe.player;
    const Catalog& cat = fe.catalog();
    const CatalogItem* jj = cat.find(30);
    const CatalogItem* lc = nullptr;
    for (const auto& it : cat.items) if (it.keyword == "LIGHT_TORPEDO_CARTRIDGE") lc = &it;
    std::fill(p.cargo.begin(), p.cargo.end(), -1);
    p.cargoAnchor.clear(); p.cargoFill.clear(); p.cargoState.clear(); p.cargoAmmo.clear(); p.cargoPacked.clear();
    bool ok = jj && lc && cargo::place(p, *jj) && cargo::place(p, *jj) && cargo::place(p, *lc);
    const int jb = int(std::find(p.cargo.begin(), p.cargo.end(), 30) - p.cargo.begin());
    const int lb = int(std::find(p.cargo.begin(), p.cargo.end(), lc ? lc->id : -2) - p.cargo.begin());
    const int c0 = p.credits;
    const long sold = ok ? reftrade::sellToRefinery(p, cat, jb, true, true, 0, nullptr) : 0;
    const bool soldOk = jj && sold == 2L * sellPrice(*jj, jj->fillMax) && p.credits == c0 + sold &&
                        std::count(p.cargo.begin(), p.cargo.end(), 30) == 0;
    const bool rejects = ok && reftrade::sellToRefinery(p, cat, lb, false, true, 0, nullptr) == -1;
    // player refinery: +50 %, account too small -> -2
    ok = ok && cargo::place(p, *jj);
    const int jb2 = int(std::find(p.cargo.begin(), p.cargo.end(), 30) - p.cargo.begin());
    long account = 1;
    const bool shortAcc = ok && reftrade::sellToRefinery(p, cat, jb2, false, false, 50, &account) == -2;
    account = 1000000;
    const long sold50 = ok ? reftrade::sellToRefinery(p, cat, jb2, false, false, 50, &account) : 0;
    const bool regOk = jj && sold50 == long(sellPrice(*jj, jj->fillMax) * 150 * 0.01) && account == 1000000 - sold50;
    RefineryEconomy e;
    e.produced = {{lc ? lc->id : 0, 1}};
    long acc2 = 0;
    const int c1 = p.credits;
    const int r = lc ? reftrade::buyFromRefinery(p, cat, e, 0, 0, &acc2) : -1;
    const bool bought = r == 0 && lc && p.credits == c1 - buyPrice(*lc, false) && acc2 == buyPrice(*lc, false) &&
                        e.produced.empty();
    refCustOk = CK(soldOk) && CK(rejects) && CK(shortAcc) && CK(regOk) && CK(bought);
    std::printf("refinery customer: sold %ld (%d), rejects device %d, account check %d, regulator %ld (%d), bought %d\n",
                sold, soldOk, rejects, shortAcc, sold50, regOk, bought);
  }
  // Torpedo towers (FUN_00559990) and transporters (FUN_004faa50 198..201, FUN_00552d00)
  if (section({"tower"})) {
    Refinery r;
    r.places = {{0, 0, 0, false}, {100, 0, 0, true}};
    const int noPlat = placeTorpedoTower(r, 0, true), noOwner = placeTorpedoTower(r, 1, true);
    r.state = 1;
    const int moving = placeTorpedoTower(r, 1, false), ok = placeTorpedoTower(r, 1, true);
    const bool arrived = ok == 0 && towerArrived(r, 1, 0);
    const int twice = placeTorpedoTower(r, 1, true);
    // FUN_00516000: 149 points survive, the 150th destroys the tower; repair price 500 * pts * 18 / 100
    const bool survives = !damageTower(r, 1, 149) && r.places[1].level == 1;
    const int price = towerRepairPrice(r.places[1], 18);
    const bool destroyedT = damageTower(r, 1, 1) && r.places[1].level == 0 && r.places[1].damage == 0;
    r.places[1].level = 1;
    r.state = 3;
    r.places[1].level = 0;
    const int foreign = placeTorpedoTower(r, 1, true);
    FrontEnd fe(*vfs);
    fe.homeCity = 2;
    FrontEnd::RefineryInfo ri;
    ri.index = 7; ri.name = "T"; ri.own = true; ri.towers = {1, 0}; ri.unitLevels = {1}; ri.level = 1;
    fe.enterRefinery(ri);
    const std::string empty = fe.callTransport(1);
    fe.player.refinery(7).eco.goods = {{30, 100}};
    fe.player.credits = 9000;
    const std::string tooPoor = fe.callTransport(1);   // 10000 (not the home city)
    // Transport_CanCall FUN_00552c10 - effective level 0, online at war with the target city: nothing
    fe.refinery.level = 0;
    const bool canCallLevel = fe.callTransport(2).empty() && fe.player.credits == 9000;
    fe.refinery.level = 1;
    fe.online = true;
    fe.playerAtWar = [](int c) { return c == 2; };
    const bool canCallWar = fe.callTransport(2).empty() && fe.player.credits == 9000 && fe.transportCalls.empty();
    fe.online = false;
    fe.playerAtWar = nullptr;
    const std::string called = fe.callTransport(2);    // 7500 (home city Gabriel)
    const int creditsAfterTransport = fe.player.credits;
    const bool transportEmptied = fe.player.refinery(7).eco.goods.empty();
    // hub repair (194..197): price from the damage, too few credits -> 235, else paid and repaired
    FrontEnd::RefineryInfo rt;
    rt.index = 8; rt.name = "R"; rt.own = true; rt.towers = {1}; rt.towerDamage = {75};
    fe.enterRefinery(rt);
    fe.player.credits = 10;
    const std::string poorRepair = fe.repairTower(0);
    int repairedIn = -1;
    fe.repairTowerInWorld = [&](int, int t) { repairedIn = t; };
    fe.player.credits = 100000;
    fe.repairTower(0);
    const int rate = fe.towerRepairRate();
    const bool repairOk = poorRepair == fe.catalog().text(235) && repairedIn == 0 && rate == 18 &&
                          fe.player.credits == 100000 - 500 * 75 * 18 / 100;
    // hub rows FUN_004fc480: "Schaden: %d %%" (text 159, at most 99), repair button + costs (text 285) only when
    // damaged; unit repair 189..193 (FUN_00514b80 rate REFINERY_BOX_n, FUN_00514ca0); price regulators DAT_00643534
    FrontEnd::RefineryInfo ru;
    ru.index = 9; ru.name = "U"; ru.own = true; ru.towers = {1, 1}; ru.towerDamage = {0, 150}; ru.unitLevels = {1, 2};
    ru.unitDamage = {0, 50};
    int unitRepaired = -1;
    fe.repairUnitInWorld = [&](int, int l) { unitRepaired = l; };
    fe.enterRefinery(ru);
    const bool hubRows = fe.debugText(522) == fe.catalog().text(159) + ": 0 %" && fe.debugHidden(189) && fe.debugHidden(524) &&
                         fe.debugHidden(525) && fe.debugText(532) == fe.catalog().text(159) + ": 20 %" && !fe.debugHidden(190) &&
                         fe.debugText(534).rfind(fe.catalog().text(285).substr(0, 10), 0) == 0 &&
                         fe.debugText(732) == fe.catalog().text(159) + ": 99 %" && !fe.debugHidden(195) && fe.debugHidden(194) &&
                         fe.debugHidden(542) && !fe.debugHidden(545);
    const int c0 = fe.player.credits;
    fe.pressButton(190);
    const bool unitRep = unitRepaired == 2 && fe.player.credits == c0 - 500 * 50 * fe.unitRepairRate(2) / 100 &&
                         fe.debugHidden(190) && fe.unitRepairRate(2) == 25;
    fe.pressButton(185);  // -10
    fe.pressButton(170);  // +1
    fe.pressButton(176);  // +10 on level 2
    const bool regs = fe.debugText(456) == "-9 %" && fe.debugText(466) == "10 %";
    std::printf("hub rows %d, unit repair %d (rate %d), regulators '%s' '%s'\n", hubRows, unitRep, fe.unitRepairRate(2),
                fe.debugText(456).c_str(), fe.debugText(466).c_str());
    towerOk = CK(noPlat == 240) && CK(noOwner == 602) && CK(moving == 140) && CK(ok == 0) && CK(arrived) && CK(twice == 241) && CK(survives) &&
              CK(price == 500 * 149 * 18 / 100) && CK(destroyedT) && CK(repairOk) && CK(hubRows) && CK(unitRep) && CK(regs) && CK(foreign == 227) &&
              CK(transportPrice(2, 2) == 7500) && CK(transportPrice(1, 2) == 10000) && CK(empty.find("leer") != std::string::npos) &&
              CK(tooPoor == fe.catalog().text(235)) && CK(creditsAfterTransport == 1500) && CK(transportEmptied) && CK(canCallLevel) && CK(canCallWar) &&
              CK(called.find("Gabriel") != std::string::npos) && CK(fe.transportRequest == std::make_pair(7, 2));
    std::printf("tower damage: survives 149 %d, destroyed at 150 %d, repair price %d, hub repair %d (rate %d)\n", survives,
                destroyedT, price, repairOk, rate);
    std::printf("towers/transport: codes %d %d %d %d %d %d, transport '%s' / '%s' / '%s', credits %d\n", noPlat, noOwner,
                moving, ok, twice, foreign, empty.c_str(), tooPoor.c_str(), called.c_str(), creditsAfterTransport);
  }
  // Tower flight in the world (FUN_00559b80 / FUN_0051a670 / FUN_0051a8b0): the tower weapon object flies at 500 cm/s
  // to the platform of the own refinery, arrives within 800 cm -> tower present + "Torpedoturm ist aktiviert"; a
  // direct torpedo hit damages it (FUN_00516000)
  if (section({"towerFlight"})) {
    const Catalog cat = loadCatalog(*vfs);
    TestWorld w0(*vfs);
    int ri = -1, pi = -1;
    for (int i = 0; i < int(w0.refineries().refineries.size()) && ri < 0; ++i)
      for (int k = 0; k < int(w0.refineries().refineries[size_t(i)].places.size()); ++k)
        if (w0.refineries().refineries[size_t(i)].places[size_t(k)].torpedo) { ri = i; pi = k; break; }
    Player pl;
    pl.ship.load(*vfs);
    if (ri >= 0) {
      Player::RefineryState rs;
      rs.index = ri; rs.state = 1;
      for (const RefineryPlace& p : w0.refineries().refineries[size_t(ri)].places) rs.levels.push_back(p.torpedo ? 0 : 1);
      pl.refineries.push_back(rs);
    }
    TestWorld world(*vfs);
    world.setCargo(&pl.cargo);
    world.setPlayer(&pl);
    world.setShip(&pl.ship);
    const CatalogItem* tower = nullptr;
    for (const auto& it : cat.items) if (it.keyword == "WEAPON_TORPEDO_TOWER") tower = &it;
    std::string fired = "-", msg;
    int flying = 0, ticks = 0;
    bool present = false;
    if (ri >= 0 && tower) {
      cargo::place(pl, *tower, -1, 2);  // installed in a weapon bay (starts in the cargo, A79)
      weapons::select(pl, cat, 1);
      // FUN_00559b80: +0x210 = (+0x28 / 10000) * 150 / vtable +0x1B0(10000) (150) -> 12 points on the platform
      cargo::sync(pl);
      if (const int a = cargo::anchorOf(pl, weapons::weaponBay(pl, pl.activeWeapon)); a >= 0)
        pl.cargoDamage[size_t(a)] = 12 * 10000 + 5;
      const RefineryPlace& p = world.refineries().refineries[size_t(ri)].places[size_t(pi)];
      // 30 m before it
      world.setPose(world.worldToCellX(float(p.x)), world.worldToCellZ(float(p.z - 3000)), 1500, 0, 0);
      world.update(0.02f);
      if (!world.beamOn()) world.toggleBeam();
      world.setView(World::View::Cockpit);  // FUN_005382d0: the beam point on the torpedo place
      world.aimBeamAt(Vec3{float(p.x), 0, float(p.z)});
      fired = world.fireKey();
      flying = world.towerFlightsActive();
      for (; ticks < 2000 && world.towerFlightsActive(); ++ticks) {
        world.update(0.02f);
        if (std::string m = world.popMessage(); !m.empty()) msg = m;
      }
      present = world.refineries().refineries[size_t(ri)].places[size_t(pi)].level == 1;
      world.debugHitRefineryPlace(ri, pi, 40);  // the torpedo hits the tower object (FUN_00533500 -> FUN_00516000)
    }
    const int dmg = ri >= 0 ? world.refineries().refineries[size_t(ri)].places[size_t(pi)].damage / 10000 : -1;
    // FUN_0051aa20: the place is taken during the flight -> a new tower (+0x28 = 7 points * 10000) 1 m back, +0x154 =
    // 200 cm/s, sinking (FUN_005221c0) until it lies on the ground
    bool towerDropped = false;
    if (ri >= 0 && tower && present) {
      auto& pl0 = world.refineries().refineries[size_t(ri)].places[size_t(pi)];
      const int keepLevel = pl0.level, keepDamage = pl0.damage;
      pl0.level = 0;
      cargo::place(pl, *tower, -1, 2);
      weapons::select(pl, cat, 1);
      cargo::sync(pl);
      if (const int a = cargo::anchorOf(pl, weapons::weaponBay(pl, pl.activeWeapon)); a >= 0)
        pl.cargoDamage[size_t(a)] = 7 * 10000;
      const RefineryPlace& p = world.refineries().refineries[size_t(ri)].places[size_t(pi)];
      world.setPose(world.worldToCellX(float(p.x)), world.worldToCellZ(float(p.z - 3000)), 1500, 0, 0);
      world.update(0.02f);
      if (!world.beamOn()) world.toggleBeam();
      world.aimBeamAt(Vec3{float(p.x), 0, float(p.z)});
      const int before = world.carcassCount();
      const bool fired2 = world.fireKey().empty() && world.towerFlightsActive() == 1;
      pl0.level = 1;  // taken meanwhile
      for (int t = 0; t < 2000 && world.towerFlightsActive(); ++t) world.update(0.02f);
      const bool falling = world.carcassFalling(before);
      for (int t = 0; t < 5000 && world.carcassFalling(before); ++t) world.update(0.02f);
      towerDropped = fired2 && world.carcassCount() == before + 1 && world.carcassItem(before) == tower->id &&
                     falling && !world.carcassFalling(before) && world.debugCarcassDamage(before) == 7 * 10000;
      std::printf("tower dropped: fired %d, falling %d, damage %d\n", fired2, falling,
                  world.debugCarcassDamage(before));
      pl0.level = keepLevel;
      pl0.damage = keepDamage;
    }
    // transport ship (FUN_00552960 / FUN_005516d0): waits 6.7 s, flies at 1805 cm/s to a Gabriel gate, then gone
    const bool tStarted = ri >= 0 && world.startTransport(ri, "Gabriel");
    const bool hasModel = loadObject(*vfs, "object\\refinery\\transpor\\transp.ob").has_value();
    const int tTicks = world.debugRunTransports(200000);  // transport logic only (whole world update took > 1 min)
    const bool transportOk = tStarted && hasModel && tTicks > 935 && !world.transportsActive();  // phases 1..5 = 18.7 s
    // route FUN_00550740 / FUN_005516d0: phases 1..12 in order, docked at L in phase 3 (6666 + 2000 ms), phase 9 at
    // ground + 22000 (DAT_005ddb30), the gate opens in phase 12 (1000 ms before the end), then the ship is gone
    bool routeOk = false;
    if (ri >= 0 && world.startTransport(ri, "Gabriel")) {
      int last = 1, cruise = -1;
      bool ordered = world.transportPhaseOf(0) == 1, opened = false;
      for (int n = 0; n < 200000 && world.transportsActive(); ++n) {
        world.debugTransportTick();
        if (!world.transportsActive()) break;
        const int ph = world.transportPhaseOf(0);
        if (ph < last) ordered = false;
        last = ph;
        const Vec3 p = world.transportPos(0);
        if (ph == 9 && cruise < 0) cruise = int(p.y - world.groundHeight(p.x, p.z));
        if (world.transportGateOpened(0)) opened = ph == 12 || opened;
      }
      // savegame (own addition, A97): refinery, city, elapsed time, damage -> same phase and position after loading
      bool savedOk = false;
      {
        Player ps;
        TestWorld ws(*vfs);
        ws.setPlayer(&ps);
        if (ws.startTransport(ri, "Gabriel")) {
          for (int n = 0; n < 1500; ++n) ws.debugTransportTick();  // 30 s: phase 6
          ws.debugTransportHit(0, 33);
          ws.syncTransports();
          SaveGame sg;
          sg.name = "transporttest";
          sg.player = ps;
          const auto file = tmpDir() / "opensarac_transport.sav";
          auto rd = writeSave(file, sg) ? readSave(file) : std::nullopt;
          std::filesystem::remove(file);
          if (rd && rd->player.transports.size() == 1) {
            Player p2 = rd->player;
            TestWorld w2(*vfs);
            w2.setPlayer(&p2);
            const Vec3 a = ws.transportPos(0), b = w2.transportsActive() == 1 ? w2.transportPos(0) : Vec3{};
            savedOk = w2.transportsActive() == 1 && w2.transportPhaseOf(0) == ws.transportPhaseOf(0) &&
                      w2.transportDamage(0) == 33 && std::abs(a.x - b.x) < 2 && std::abs(a.z - b.z) < 2;
          }
        }
      }
      // refinery lift (FUN_00514300 / FUN_00513b80): without a unit at top + 1000, with one raised to top + 2000 in
      // 10000 ms (DAT_005d98e0), half way after 5 s
      bool liftOk = false;
      {
        TestWorld wl(*vfs);
        int li = -1;
        for (int i = 0; i < int(wl.refineries().refineries.size()) && li < 0; ++i)
          if (wl.refineries().refineries[size_t(i)].level() == 0) li = i;
        if (li >= 0) {
          const int top = wl.refineryTop(li);
          const bool low = !wl.refineryRaised(li) && int(wl.refineryMainY(li)) == top + 1000;
          for (RefineryPlace& p : wl.refineries().refineries[size_t(li)].places)
            if (!p.torpedo) { p.level = 1; break; }
          for (int n = 0; n < 250; ++n) { wl.debugAdvanceClock(20); wl.updateRefineryLifts(); }
          const int mid = int(wl.refineryMainY(li));
          for (int n = 0; n < 300; ++n) { wl.debugAdvanceClock(20); wl.updateRefineryLifts(); }
          liftOk = CK(low) && CK(wl.refineryRaised(li)) && CK(std::abs(mid - (top + 1500)) <= 20) &&
                   CK(int(wl.refineryMainY(li)) == top + 2000) && CK(!wl.refineryLegsMove(li));
          std::printf("refinery lift: top %d, low %d, mid %d, high %d\n", top, low, mid, int(wl.refineryMainY(li)));
        }
      }
      routeOk = CK(liftOk) && CK(ordered) && CK(last == 12) && CK(cruise == 22000) && CK(opened) &&
                CK(!world.transportsActive()) && CK(savedOk);
      std::printf("transport route: last phase %d, cruise %d, gate %d\n", last, cruise, opened);
    }
    // route fingerprint per destination city (position, heading and phase every tick; --verbose): compared before and
    // after moving code, it must not change
    {
      Player pt;
      TestWorld wt(*vfs);
      wt.setPlayer(&pt);
      for (int sel = 1; sel <= 6; ++sel) {
        if (ri < 0 || !wt.startTransport(ri, wt.cityNameBySel(sel))) {
          std::printf("transport track %d: not started\n", sel);
          continue;
        }
        const int way = wt.transportWayMs(uint16_t(wt.transportTargetCode(0) - World::kTransportTarget));
        uint64_t h = 1469598103934665603ull;
        auto mix = [&](int64_t v) { h = (h ^ uint64_t(v)) * 1099511628211ull; };
        int n = 0;
        for (; n < 200000 && wt.transportsActive(); ++n) {
          wt.debugTransportTick();
          if (!wt.transportsActive()) break;
          const Vec3 p = wt.transportPos(0);
          mix(int64_t(p.x * 16));
          mix(int64_t(p.y * 16));
          mix(int64_t(p.z * 16));
          mix(int64_t(wt.transportYaw(0) * 65536));
          mix(wt.transportPhaseOf(0));
        }
        std::printf("transport track %d: way %d ms, %d ticks, %016llx\n", sel, way, n, (unsigned long long)h);
      }
    }
    std::printf("transport ship: started %d, model %d, arrived after %.1f s\n", tStarted, hasModel, tTicks * 0.02);
    // hits (A78): box test FUN_004b10c0 / FUN_004b0fd0, area FUN_00533320 (quarter <= 500 beyond the radius), damage
    // FUN_00552590 (600 points) -> FUN_00552d30: text 558 with the map square, ship gone
    bool transportHitOk = false;
    int goodsId = -1, goodsCap = 0;  // a raw-goods type for the contents copy (+0x2DC)
    for (const auto& it : cat.items)
      if (goodsId < 0 && it.refill == Refill::Goods && it.fillMax > 0) { goodsId = it.id; goodsCap = it.fillMax; }
    const int carc0 = world.carcassCount();
    if (ri >= 0 && world.startTransport(ri, "Gabriel", {{goodsId, 2 * goodsCap + 1}})) {
      world.debugRunTransports(50);
      const Vec3 tp = world.transportPos(0);
      const bool boxHit = world.debugTransportHitBy(tp) == 0 && world.debugTransportHitBy(tp + Vec3{30000, 0, 0}) == -1;
      // target selection FUN_00534690 takes it (vtable +0x50 = 1); info FUN_004407c0 type 0x2724: texts 256/295/258
      world.setPose(world.worldToCellX(tp.x), world.worldToCellZ(tp.z - 3000),
                    tp.y - world.groundHeight(tp.x, tp.z - 3000), 0, 0);
      if (world.beamOn()) world.toggleBeam();  // info only without a captured object (DAT_00643cd8 == 0)
      world.debugTargeting();
      const auto info = world.targetInfoLines();
      const bool targeted = CK(world.targetCandidate() == world.transportTargetCode(0)) && CK(info.size() == 4) &&
                            CK(info[0] == cat.text(256)) && CK(info[2].find("Gabriel") != std::string::npos);
      std::printf("transport target: %s / %s\n", info.size() > 2 ? info[1].c_str() : "-", info.size() > 3 ? info[3].c_str() : "-");
      world.debugTransportBlast(tp + Vec3{float(world.transportRadius() + 400), 0, 0}, 100);
      const bool quarter = world.transportDamage(0) == 25;
      // lying mine 1000 cm under the ship: phase 1 no contact (vtable +0x74 = FUN_005528c0); from phase 4 it goes off
      // (FUN_00533d40 -> FUN_005494d0, gap < 2000) and its blast (< 4000) costs the full 30 points
      const int mines0 = world.debugMineCount();
      world.debugLyingMine(world.transportPos(0) - Vec3{0, 1000, 0}, 30);
      const bool calm = world.debugMineCount() == mines0 + 1 && world.transportDamage(0) == 25;
      world.debugRunTransports(700);  // 14 s more: phase 4 (after 13.7 s)
      world.debugLyingMine(world.transportPos(0) - Vec3{0, 1000, 0}, 30);
      const bool boom = calm && world.debugMineCount() == mines0 + 1 && world.transportDamage(0) == 55;
      while (!world.popMessage().empty()) {}
      world.debugTransportHit(0, 544);
      const bool alive = world.transportsActive() == 1 && world.transportDamage(0) == 599;
      world.debugTransportHit(0, 1);
      const std::string m = world.popMessage();
      // FUN_00510aa0: the contents copy drops as packed containers (object 152) - capacity per container, 3 here
      int dropped = 0;
      for (int k = carc0; k < world.carcassCount(); ++k)
        dropped += world.carcassItem(k) == 152 && world.carcassFalling(k);
      std::printf("transport cargo: %d containers dropped\n", dropped);
      transportHitOk = CK(dropped == 3) && CK(boxHit) && CK(targeted) && CK(quarter) && CK(boom) && CK(alive) &&
                       CK(world.transportsActive() == 0) && CK(world.targetCandidate() == -1) &&
                       CK(m.rfind(cat.text(558).substr(0, 20), 0) == 0) && CK(m.find('%') == std::string::npos);
      std::printf("transport hit: '%s'\n", m.c_str());
      // a ship of the server (0x6A with ident and age): no own damage (0x6B queued), 0x9F text 556, 0x78
      // drops the cargo of the server, the own ship's arrival queues 0x7A with text 559
      bool netShip = false;
      if (world.startTransportNet(4711, ri, 2, 20000, true)) {
        const int ix = world.transportIndexOf(4711);
        const bool again = !world.startTransportNet(4711, ri, 2, 0, true);
        const int way = world.transportWayMs(4711);
        world.debugRunTransports(1);
        const bool phase = ix >= 0 && world.transportPhaseOf(ix) >= 4;
        world.takeTransportReports();
        world.debugTransportHit(ix, 50);
        const auto rep = world.takeTransportReports();
        const bool hitQueued = world.transportDamage(ix) == 0 && rep.size() == 1 &&
                               rep[0].kind == TransportReportKind::Hit && rep[0].id == 4711 && rep[0].value == 50;
        while (!world.popMessage().empty()) {}
        const std::string t556 = cat.text(556).substr(0, cat.text(556).find('%'));
        auto newsHas556 = [&] {
          for (const std::string& l : world.cityNewsFor(2).lines)
            if (!t556.empty() && l.rfind(t556, 0) == 0) return true;
          return false;
        };
        const bool quiet = !newsHas556();
        world.transportAttacked(4711);
        // FUN_004a8d60 +0x2D0 = now -> the city news of the ship's city show text 556 (FUN_00552e70)
        const bool attacked = world.popMessage().rfind(cat.text(556).substr(0, 14), 0) == 0 && quiet && newsHas556();
        const int c0 = world.carcassCount();
        const bool gone = world.transportDestroyedNet(4711, {{goodsId, goodsCap}}) && !world.transportKnown(4711) &&
                          world.carcassCount() == c0 + 1 && world.carcassItem(c0) == 152;
        while (!world.popMessage().empty()) {}
        const bool arrives = world.startTransportNet(4712, ri, 2, uint32_t(std::max(way - 100, 0)), true);
        world.debugRunTransports(50);
        const auto rep2 = world.takeTransportReports();
        const std::string m2 = world.popMessage();
        const bool arrival = arrives && !world.transportKnown(4712) && rep2.size() == 1 &&
                             rep2[0].kind == TransportReportKind::Arrived && rep2[0].id == 4712 &&
                             m2.find("Gabriel") != std::string::npos;
        std::printf("transport net: way %d ms, '%s'\n", way, m2.c_str());
        // ships fly on during a city stay (FUN_0041f8a0 -> FUN_00552ac0 with the city clock) - on the return
        // to sea the elapsed time runs at once: an own net ship that ended meanwhile queues 0x7A with text 559; a
        // single-player ship part-way keeps flying from the later phase, an ended one is gone without a report
        bool cityStay = false;
        if (world.startTransportNet(4713, ri, 2, 0, true)) {
          const int way3 = world.transportWayMs(4713);
          world.takeTransportReports();
          while (!world.popMessage().empty()) {}
          world.advanceTransports(way3 + 1000);
          const auto rep3 = world.takeTransportReports();
          const std::string m3 = world.popMessage();
          const bool netEnded = !world.transportKnown(4713) && rep3.size() == 1 &&
                                rep3[0].kind == TransportReportKind::Arrived && rep3[0].id == 4713 &&
                                m3.find("Gabriel") != std::string::npos;
          bool spMid = false, spEnded = false;
          if (world.startTransport(ri, "Gabriel")) {
            world.advanceTransports(10000);  // 6666 + 2000 ms down and in: docked at the refinery (phase 3)
            spMid = world.transportsActive() == 1 && world.transportPhaseOf(0) == 3;
            world.advanceTransports(100000000);
            spEnded = world.transportsActive() == 0 && world.takeTransportReports().empty();
          }
          cityStay = CK(netEnded) && CK(spMid) && CK(spEnded);
        }
        netShip = CK(again) && CK(way > 60000) && CK(phase) && CK(hitQueued) && CK(attacked) && CK(gone) && CK(arrival) &&
                  CK(cityStay);
      }
      transportHitOk = transportHitOk && CK(netShip);
    }
    const bool saved = !pl.refineries.empty() && pl.refineries[0].damages.size() > size_t(pi) &&
                       pl.refineries[0].damages[size_t(pi)] == 520000;
    // control units (FUN_005147f0 / FUN_00514d00 / FUN_005148d0): 249 points stay, the next hit destroys the level-1
    // unit and with it the ownership (FUN_00517430(0)) with text 557
    bool boxOk = false;
    if (ri >= 0) {
      const Refinery& rr = world.refineries().refineries[size_t(ri)];
      int bi = -1;
      for (int k = 0; k < int(rr.places.size()) && bi < 0; ++k) if (!rr.places[size_t(k)].torpedo) bi = k;
      if (bi >= 0) {
        const RefineryPlace bp = rr.places[size_t(bi)];
        const Vec3 at{float(bp.x), world.groundHeight(float(bp.x), float(bp.z)) + 100, float(bp.z)};
        while (!world.popMessage().empty()) {}
        // a lying mine 1200 cm away: a third (FUN_00514d00, full < 1000, a third < 2000); 20000 cm away: nothing
        const int d0 = rr.places[size_t(bi)].damage / 10000;
        world.debugMineBlast(at + Vec3{1200, 0, 0}, 30);
        world.debugMineBlast(at + Vec3{20000, 0, 0}, 30);
        const bool blast = rr.places[size_t(bi)].damage / 10000 == d0 + 10;
        world.debugHitRefineryPlace(ri, bi, 249 - rr.places[size_t(bi)].damage / 10000);
        const bool stays = blast && rr.places[size_t(bi)].level == 1 && rr.places[size_t(bi)].damage == 2490000 &&
                           rr.state == 1;
        world.debugHitRefineryPlace(ri, bi, 1);
        const std::string m = world.popMessage();
        boxOk = CK(stays) && CK(rr.places[size_t(bi)].level == 0) && CK(rr.state == 0) && CK(m.find(rr.name) != std::string::npos) &&
                CK(m.find(cat.text(557).substr(0, 10)) != std::string::npos);
        std::printf("refinery unit: stays %d, destroyed level %d state %d '%s'\n", stays, rr.places[size_t(bi)].level,
                    rr.state, m.c_str());
      }
    }
    towerFlightOk = CK(fired.empty()) && CK(flying == 1) && CK(present) && CK(msg.find(cat.text(239)) != std::string::npos) && CK(ticks > 10) &&
                    CK(dmg == 52) && CK(saved) && CK(transportOk) && CK(routeOk) && CK(transportHitOk) && CK(boxOk) && CK(towerDropped);
    std::printf("tower flight: fired '%s', flying %d, %d ticks, present %d '%s', hit damage %d, saved %d\n", fired.c_str(),
                flying, ticks, present, msg.c_str(), dmg, saved);
  }
  // Sprites (.BI$, FUN_00494470 / FUN_0052b1f0 / FUN_0052b350): all 7 files load (size + frames); an explosion lives
  // frames * 100 ms and brightens the picture while it plays
  if (section({"sprite"})) {
    struct Exp { const char* path; int size, frames; };
    const Exp exps[] = {{"OBJECT\\EXPL\\EXPL.BI", 800, 21}, {"OBJECT\\EXPL\\LOWEXPL.BI", 800, 14},
                        {"OBJECT\\EXPL\\BLEXPL.BI", 600, 10}, {"OBJECT\\EXPL\\AREXP_F.BI", 600, 1},
                        {"OBJECT\\EXPL\\AREXP_FI.BI", 600, 1}, {"OBJECT\\BLOOD\\BLOOD.BI", 500, 21},
                        {"OBJECT\\CLOUD\\CLOUD.BI", 150, 5}};
    int loaded = 0;
    for (const Exp& e : exps)
      if (auto a = loadBi(*vfs, e.path); a && a->size == e.size && int(a->frames.size()) == e.frames) ++loaded;
    TestWorld world(*vfs);
    world.setPose(690, 500, 2500, 90, 0);
    world.setView(World::View::Forward);
    std::vector<uint16_t> fb(640 * 480);
    auto bright = [&] {
      world.draw(fb.data());
      long long sum = 0;
      for (uint16_t c : fb) sum += (c >> 11) + ((c >> 5) & 63) / 2 + (c & 31);
      return sum;
    };
    const long long before = bright();
    world.spawnEffect("OBJECT\\EXPL\\EXPL.BI",
                      world.subPos() + Vec3{std::sin(world.subYaw()) * 1500.0f, 0, std::cos(world.subYaw()) * 1500.0f});
    for (int i = 0; i < 25; ++i) world.update(0.02f);  // frame 5
    const long long during = bright();
    // the explosion itself (emitter Smoke = 1); its clouds live on (FUN_0052b480)
    auto explAlive = [&] {
      for (const auto& e : world.debugEffects())
        if (e.emit == 1) return true;
      return false;
    };
    int ticks = 25;
    for (; ticks < 1000 && explAlive(); ++ticks) world.update(0.02f);
    for (int i = 0; i < 1000 && world.effectsActive(); ++i) world.update(0.02f);
    // sprite operations (FUN_004b1c50 -> FUN_00446e10, +0x5C): expl.bi lighten (no pixel darker, some brighter),
    // blood.bi darken (no pixel brighter, some darker), the shredded animal's expl.bi invisible (vtable 0x5957fc)
    bool spriteOps = false;
    {
      World::Graphics g;
      g.visualEffects = false;
      g.lights = false;
      world.setGraphics(g);
      std::vector<uint16_t> f0(640 * 480), f1(640 * 480);
      const Vec3 at = world.subPos() + Vec3{std::sin(world.subYaw()) * 1500.0f, 0, std::cos(world.subYaw()) * 1500.0f};
      auto cmp = [&](int& brighter, int& darker) {
        brighter = darker = 0;
        for (size_t i = 0; i < f0.size(); ++i) {
          const int a[3] = {f0[i] >> 11, (f0[i] >> 5) & 63, f0[i] & 31}, b[3] = {f1[i] >> 11, (f1[i] >> 5) & 63, f1[i] & 31};
          bool up = false, dn = false;
          for (int k = 0; k < 3; ++k) { up |= b[k] > a[k]; dn |= b[k] < a[k]; }
          brighter += up;
          darker += dn;
        }
      };
      world.draw(f0.data());
      world.spawnEffect("OBJECT\\EXPL\\EXPL.BI", at);
      world.draw(f1.data());
      int ub, ud, db, dd, ib, id;
      cmp(ub, ud);
      for (int i = 0; i < 500 && world.effectsActive(); ++i) world.update(0.02f);
      world.draw(f0.data());
      world.spawnEffect("OBJECT\\BLOOD\\BLOOD.BI", at);
      world.draw(f1.data());
      cmp(db, dd);
      for (int i = 0; i < 500 && world.effectsActive(); ++i) world.update(0.02f);
      world.draw(f0.data());
      if (auto* effect =
              world.spawnEffect("OBJECT\\EXPL\\EXPL.BI", at, {.frameMs = 200, .sizeCm = 100, .fixedFile = true})) {
        effect->op = 0;
        effect->visible = false;
      }
      world.draw(f1.data());
      cmp(ib, id);
      for (int i = 0; i < 1000 && world.effectsActive(); ++i) world.update(0.02f);
      std::printf("sprite ops: expl %d brighter / %d darker, blood %d / %d, invisible %d / %d\n", ub, ud, db, dd, ib, id);
      // point-light list DAT_006202d0 (FUN_0044fdf0 / FUN_0044feb0): kept across the frames, at most 5 - a laser lit
      // first keeps its entry when 5 explosions follow (one of them is left out), and leaves it when it is off screen
      World::Graphics gl = g;
      gl.lights = true;
      world.setGraphics(gl);
      world.debugAddLaser(at, Vec3{0, 0, 1});
      world.draw(f1.data());
      const bool laserFirst = world.pointLightCount() == 1 && world.debugLaserLit(0);
      for (int k = 0; k < 5; ++k) world.spawnEffect("OBJECT\\EXPL\\EXPL.BI", at + Vec3{float(k * 50), 0, 0});
      world.draw(f1.data());
      const bool laserKept = world.pointLightCount() == 5 && world.debugLaserLit(0);
      world.setGraphics(g);
      for (int i = 0; i < 3000 && (world.effectsActive() || world.laserCount()); ++i) world.update(0.02f);
      const bool lightListOk = CK(laserFirst) && CK(laserKept);
      std::printf("light list: laser first %d, kept with 5 explosions %d\n", laserFirst, laserKept);
      // emitters (vtable +0x34): an explosion puffs a cloud at once (size / 3, 250 ms) that rises (FUN_0052c200);
      // the shredded animal's light bleeds darkening blood.bi (size s, 100 ms)
      world.spawnEffect("OBJECT\\EXPL\\EXPL.BI", at, {.frameMs = 100, .sizeCm = 300, .fixedFile = true});
      world.update(0.02f);
      auto fx = world.debugEffects();
      const bool smoke = CK(fx.size() == 2) && CK(fx.size() == 2 && fx[1].emit == 0 && fx[1].size == 100 && fx[1].frameMs == 250 &&
                                                  fx[1].op == 0);
      const float y0 = fx.size() == 2 ? fx[1].y : 0;
      for (int i = 0; i < 40; ++i) world.update(0.02f);
      fx = world.debugEffects();
      int clouds = 0;
      for (const auto& e : fx) clouds += e.emit == 0;
      const bool rises = CK(fx.size() > 2) && CK(fx.size() > 2 && fx[1].y > y0 + 20) && CK(clouds >= 4) && CK(clouds <= 7);
      for (int i = 0; i < 1000 && world.effectsActive(); ++i) world.update(0.02f);
      if (auto* effect =
              world.spawnEffect("OBJECT\\EXPL\\EXPL.BI", at, {.frameMs = 200, .sizeCm = 120, .fixedFile = true})) {
        effect->op = 0;
        effect->visible = false;
        effect->emit = decltype(effect->emit)(2);
      }
      world.update(0.02f);
      fx = world.debugEffects();
      const bool bleed = CK(fx.size() == 2) && CK(fx.size() == 2 && fx[1].op == 2 && fx[1].size == 120 && fx[1].frameMs == 100);
      for (int i = 0; i < 1000 && world.effectsActive(); ++i) world.update(0.02f);
      // FUN_00549210: an explosion sets off a lying mine 3500 cm away when its 400 ms are reached (frame 4 at 100 ms)
      const Vec3 fwd{std::sin(world.subYaw()), 0, std::cos(world.subYaw())};
      world.debugLyingMine(at + fwd * 3500.0f, 0);
      const int m0 = world.debugMineCount();
      world.spawnEffect("OBJECT\\EXPL\\EXPL.BI", at, {.frameMs = 100, .sizeCm = 0, .fixedFile = true});
      int m19 = -1, m20 = -1;
      for (int i = 1; i <= 20; ++i) {
        world.update(0.02f);
        if (i == 19) m19 = world.debugMineCount();
        if (i == 20) m20 = world.debugMineCount();
      }
      for (int i = 0; i < 1000 && world.effectsActive(); ++i) world.update(0.02f);
      const bool chain = CK(m0 == 1) && CK(m19 == 1) && CK(m20 == 0);
      // engine bubbles (FUN_00520a20): engines on -> two cloud.bi (250 ms, size 100) at EnginesForward (+-380, -127,
      // -40 - v/20) of the Barracuda, at the latest every 200 ms
      world.subAction(SubAction::ThrottleUp, true);
      world.update(0.02f);
      world.subAction(SubAction::ThrottleUp, false);
      std::vector<TestWorld::EffectDebug> pair;
      std::vector<Vec3> pairPos;
      int bubbleTicks = 0;
      for (; bubbleTicks < 20 && pairPos.size() < 2; ++bubbleTicks) {
        world.update(0.02f);
        pairPos = world.debugEffectPositions(100, 250);
      }
      float sep = 0;
      if (pairPos.size() >= 2) {
        const Vec3 d = pairPos[0] - pairPos[1];
        sep = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
      }
      for (int i = 0; i < 1000 && world.effectsActive(); ++i) world.update(0.02f);
      const bool engineBubbles =
          CK(world.sub().engines) && CK(pairPos.size() == 2) && CK(bubbleTicks <= 10) && CK(sep > 755 && sep < 765);
      std::printf("engine bubbles: %zu after %d ticks, separation %.0f\n", pairPos.size(), bubbleTicks, sep);
      std::printf("sprite emit: smoke %d rises %d (%d clouds) bleed %d, mine chain %d/%d/%d\n", smoke, rises, clouds, bleed,
                  m0, m19, m20);
      spriteOps = CK(lightListOk) && CK(ub > 100) && CK(ud == 0) && CK(dd > 100) && CK(db == 0) && CK(ib == 0) && CK(id == 0) && CK(smoke) &&
                  CK(rises) && CK(bleed) && CK(chain) && CK(engineBubbles);
    }
    // point lights (docs/gameplay/18_world_rendering.md): a white wall at z 1000 fully fogged (fog end 1000); a light at the screen
    // centre with r 100 px and strength 0x80 lowers the fog level by 0.5 there (red 13 of 31 with the fog table),
    // nothing outside r (fully fogged = fog colour 0, the table leaves the lowest bits); a light behind
    // the wall (cos < -0.293) does not act
    bool pointLights = false;
    {
      Rasterizer rr(640, 480);
      std::vector<uint16_t> pb(640 * 480);
      Camera pc;
      pc.fogStart = 0;
      pc.fogEnd = 1000;
      pc.farZ = 5000;
      auto wall = [&](const Vec3& lightCam) {
        rr.begin(pc, pb.data(), 0);
        std::fill(pb.begin(), pb.end(), 0);
        rr.setPointLights({{320, 240, 100, 0.5f, lightCam}});
        RVertex q[4];
        const float xs[4] = {-2000, 2000, 2000, -2000}, ys[4] = {2000, 2000, -2000, -2000};
        for (int k = 0; k < 4; ++k) { q[k].p = {xs[k], ys[k], 1000}; q[k].light = 256; }
        rr.triangle(q[0], q[1], q[2], nullptr, 0xFFFF);
        rr.triangle(q[0], q[2], q[3], nullptr, 0xFFFF);
        return std::pair<uint16_t, uint16_t>{pb[240 * 640 + 320], pb[240 * 640 + 500]};
      };
      const auto front = wall({0, 0, 500}), behind = wall({0, 0, 1500});
      pointLights = CK((front.first >> 11) > 8) && CK((front.second >> 11) == 0) && CK(behind.first == front.second);
      std::printf("point light: centre %04x outside %04x, behind the wall %04x\n", front.first, front.second, behind.first);
    }
    // option Explosionen off (DAT_0060f29e = 0): lowexpl.bi (14 frames) instead of expl.bi (21): 70 instead of 105 ticks
    {
      World::Graphics g = world.graphics();
      g.explosions = false;
      world.setGraphics(g);
    }
    world.spawnEffect("OBJECT\\EXPL\\EXPL.BI", world.subPos() + Vec3{0, 0, 1500});
    int lowTicks = 0;
    for (; lowTicks < 1000 && explAlive(); ++lowTicks) world.update(0.02f);
    for (int i = 0; i < 1000 && world.effectsActive(); ++i) world.update(0.02f);
    world.setGraphics({});
    std::printf("explosion option off: gone after %d ticks\n", lowTicks);
    const bool lowExpl = lowTicks >= 69 && lowTicks <= 72;
    int ffr = 0, fms = 0, fdist = 0;
    const int flicks = world.debugFlick("OBJECT\\ANIMALS\\FISH1\\FISH1.OB", &ffr, &fms, &fdist);
    std::printf("flick textures: FISH1 %d facets, %d frames / %d ms, %d distinct images\n", flicks, ffr, fms, fdist);
    // TRN\SARAC.CL$ line 2 "88, 48, 18" -> (88 & 0xF8) << 8 | (48 & 0xFC) << 3 | 18 >> 3 (FUN_00543f70 / FUN_0045c450)
    // crawler (FUN_00541fc0) T 60, a 800, b 600: straight T * 1024 / 2pi = 9778 ms to z = b; at e 4889 z = 299 (half);
    // ellipse k = (e - 9778) / 60: e = 9778 -> (0, 600), k 256 (e 25138) -> (800, 0) heading -z
    int cx1, cz1, cx2, cz2, cx3, cz3;
    float cdx, cdz, cdx3, cdz3;
    World::crawlOffset(4889, 60, 800, 600, cx1, cz1, cdx, cdz);
    World::crawlOffset(9778, 60, 800, 600, cx2, cz2, cdx, cdz);
    World::crawlOffset(9778 + 256 * 60, 60, 800, 600, cx3, cz3, cdx3, cdz3);
    std::printf("crawler: %d,%d %d,%d %d,%d dir %.2f,%.2f\n", cx1, cz1, cx2, cz2, cx3, cz3, cdx3, cdz3);
    const bool crawlOk = cx1 == 0 && cz1 == 299 && cx2 == 0 && cz2 == 600 && cx3 == 800 && cz3 == 0 && cdz3 < -0.99f;
    const uint16_t gc1 = world.groundColor(1), gcWant = uint16_t((88 & 0xF8) << 8 | (48 & 0xFC) << 3 | 18 >> 3);
    std::printf("ground colours: texture 1 %04X (want %04X), texture 0 %04X\n", gc1, gcWant, world.groundColor(0));
    spriteOk = CK(spriteOps) && CK(pointLights) && CK(lowExpl) && CK(crawlOk) && CK(gc1 == gcWant) &&
               CK(world.groundColor(0) == 0) && CK(flicks == 2) && CK(ffr == 10) && CK(fms == 70) && CK(fdist == 10) &&
               CK(loaded == 7) && CK(during > before + 100000) && CK(ticks >= 104) && CK(ticks <= 106);
    std::printf("sprites: %d/7 .bi loaded, brightness %lld -> %lld, explosion gone after %d ticks\n", loaded, before,
                during, ticks);
  }
  // Outposts (CITY\\REMOTE.TX$, FUN_0051c2a0): 12 = 4 supply shops / 4 repair / 4 upgrade, 8 platforms and 8 energy
  // guns each, docking points build1 1 / build2 2 / build3 6; first: X 365 Z 169 -> (-602112, 1404928) cm
  if (section({"outpost"})) {
    std::vector<Outpost> op;
    const bool ok = loadOutposts(*vfs, op);
    int kinds[4] = {0, 0, 0, 0}, parts = 0, dock = 0, missing = 0;
    std::set<std::string> models;
    for (const Outpost& o : op) {
      if (o.kind >= 1 && o.kind <= 3) ++kinds[o.kind];
      parts += int(o.platforms.size() == 8 && o.guns.size() == 8);
      dock += int(o.docking.size());
      models.insert(o.building.model);
      for (const auto& p : o.platforms) { models.insert(p.model); models.insert(p.modelBox); }
      for (const auto& g : o.guns) models.insert(g.model);
    }
    for (const std::string& m : models) missing += loadObject(*vfs, m) ? 0 : 1;
    const Outpost* o0 = op.empty() ? nullptr : &op[0];
    outpostOk = CK(ok) && CK(op.size() == 12) && CK(kinds[1] == 4) && CK(kinds[2] == 4) && CK(kinds[3] == 4) && CK(parts == 12) &&
                CK(dock == 4 * 1 + 4 * 2 + 4 * 6) && CK(missing == 0) && CK(o0) && CK(o0->x == -602112) && CK(o0->z == 1404928) &&
                CK(o0->building.x == o0->x + 6000) && CK(o0->guns[0].platform == 0) && CK(o0->sizeX == 12288);
    std::printf("outposts: %zu (shop %d, repair %d, upgrade %d), complete %d, docking %d, models %zu (missing %d)\n",
                op.size(), kinds[1], kinds[2], kinds[3], parts, dock, models.size(), missing);
  }
  // Outpost ownership + docking (FUN_00511f30, FUN_0051cbb0, FUN_0051b830): 8 CITY_2 control boxes fired with the beam
  // on the 8 platforms of outpost 0 -> owner Gabriel (2); before: docking refused ("außer Funktion")
  if (section({"outpostDock"})) {
    const Catalog cat = loadCatalog(*vfs);
    TestWorld world(*vfs);
    Player pl;
    pl.ship.load(*vfs);
    world.setCargo(&pl.cargo);
    world.setPlayer(&pl);
    world.setShip(&pl.ship);
    const CatalogItem* box = nullptr;
    for (const auto& it : cat.items) if (it.keyword == "CITY_2_CONTROL_BOX") box = &it;
    for (const auto& it : cat.items)  // life support for the eight box flights
      if (it.keyword == "MAIN_OXYGEN_BALLOON" || it.keyword == "MAIN_POWER_STORAGE") {
        const ShipSystems::Tank t = ShipSystems::tankFromItem(it);
        if (const int s = pl.ship.freeTankSlot(t.kind); s >= 0) pl.ship.installTank(s, t);
      }
    const Outpost o0 = world.outposts().empty() ? Outpost{} : world.outposts()[0];
    const float reach = world.shipClassData().dockingReach;
    // FUN_0051b830: within ship radius + 800 of the docking point, heading against the gate normal (> 60 deg)
    Vec3 gc, gn;
    const bool hasGate = world.outpostGate(0, 0, gc, gn);
    auto poseAtDock = [&]() {
      const Vec3 d = world.outpostDockPoint(0, 0);
      float nx = gn.x, nz = gn.z;
      const float nl = std::hypot(nx, nz);
      if (nl > 0) {
        nx /= nl;
        nz /= nl;
      }
      const float sx = d.x + nx * reach * 0.5f, sz = d.z + nz * reach * 0.5f;
      world.setPose(world.worldToCellX(sx), world.worldToCellZ(sz), d.y - world.groundHeight(sx, sz),
                    std::atan2(-nx, -nz) * 57.2958f, 0);
    };
    // fingerprint (--verbose): messages, boxes, saved states, docking and pose at each step
    uint64_t fp = 1469598103934665603ull;
    int netOut = 0, pendings = 0;
    auto fmix = [&](int64_t x) { fp = (fp ^ uint64_t(x)) * 1099511628211ull; };
    auto fstr = [&](const std::string& m) { for (const char c : m) fmix(c); fmix(-1); };
    auto fsnap = [&](const std::string& m) {
      fstr(m);
      for (const OutpostPart& q : world.outposts()[0].platforms) fmix(q.box);
      for (const auto& st : pl.outposts) { fmix(st.index); for (const int b : st.boxes) fmix(b); }
      fmix(world.dockableOutpost());
      fmix(world.boxFlightsActive());
      const Vec3 sp = world.subPos();
      fmix(int64_t(sp.x * 16)); fmix(int64_t(sp.y * 16)); fmix(int64_t(sp.z * 16));
    };
    bool ok = box && o0.platforms.size() == 8 && !o0.docking.empty() && hasGate;
    int refusedDock = -2;
    std::string refusedMsg;
    if (ok) {
      poseAtDock();
      refusedDock = world.startDockingIfPossible() ? 1 : -1;  // owner 0 -> 224/213
      refusedMsg = world.popMessage();
      fsnap(refusedMsg);
      for (int k = 0; k < 3; ++k) {  // once per approach: again only after leaving the reach
        fmix(world.startDockingIfPossible());
        fsnap(world.popMessage());
        if (k == 1) {
          world.setPose(world.worldToCellX(gc.x + gn.x * 9000), world.worldToCellZ(gc.z + gn.z * 9000), 600, 0, 0);
          world.update(0.02f);
          fmix(world.startDockingIfPossible());
          poseAtDock();
        }
      }
    }
    std::string last;
    int placed = 0;
    const bool rules = [&] { Outpost c = o0; return placeControlBox(c, 0, 2, false) == 140 && placeControlBox(c, 0, 2, true) == 0 &&
                                                   placeControlBox(c, 0, 3, true) == 237 && outpostOwner(c) == 0; }();
    for (int k = 0; ok && k < 8; ++k) {
      cargo::place(pl, *box, -1, 2);  // installed in a weapon bay (starts in the cargo, A79)
      weapons::select(pl, cat, 1);
      const OutpostPart& p = o0.platforms[size_t(k)];
      // 16 m before it on the side away from the building (FUN_00511f30: the way must not cross the building)
      float ax = float(p.x - o0.building.x), az = float(p.z - o0.building.z);
      const float al = std::hypot(ax, az);
      if (al > 0) { ax /= al; az /= al; } else { ax = 0; az = -1; }
      world.setPose(world.worldToCellX(float(p.x) + ax * 1600), world.worldToCellZ(float(p.z) + az * 1600), 600,
                    std::atan2(-ax, -az) * 57.2958f, 0);
      world.update(0.02f);
      if (!world.beamOn()) world.toggleBeam();
      world.setView(World::View::Cockpit);  // FUN_005381c0: the beam point on the platform
      world.aimBeamAt(Vec3{float(p.x), 0, float(p.z)});
      const std::string fired = world.fireKey();  // the box flies (500 cm/s) and is placed on arrival
      const bool flying =
          world.boxFlightsActive() == 1 && world.outposts()[0].platforms[size_t(k)].box == 0 && fired.empty();
      for (int t = 0; t < 2000 && world.boxFlightsActive(); ++t) world.update(0.02f);
      if (std::string m = world.popMessage(); !m.empty()) last = m;
      fsnap(fired + last);
      placed += flying && world.outposts()[0].platforms[size_t(k)].box == 2;
    }
    // FUN_0051da00: the platform is taken while the box flies -> the box drops as a device with its damage
    bool dropped = false;
    if (ok) {
      world.outpostsMutable()[0].platforms[0].box = 0;
      cargo::place(pl, *box, -1, 2);
      weapons::select(pl, cat, 1);
      { cargo::sync(pl); const int wb = weapons::weaponBay(pl, pl.activeWeapon); const int a = cargo::anchorOf(pl, wb);
        if (a >= 0) pl.cargoDamage[size_t(a)] = 37 * 10000 + 123; }
      const OutpostPart& p = o0.platforms[0];
      world.setPose(world.worldToCellX(float(p.x)), world.worldToCellZ(float(p.z - 2000)), 600, 0, 0);
      world.update(0.02f);
      if (!world.beamOn()) world.toggleBeam();
      world.aimBeamAt(Vec3{float(p.x), 0, float(p.z)});
      const int before = world.carcassCount();
      const std::string fired = world.fireKey();
      world.outpostsMutable()[0].platforms[0].box = 3;
      for (int t = 0; t < 2000 && world.boxFlightsActive(); ++t) world.update(0.02f);
      dropped = fired.empty() && world.carcassCount() == before + 1 && world.carcassItem(before) == box->id &&
                world.debugCarcassDamage(before) == 37 * 10000 && world.outposts()[0].platforms[0].box == 3 &&
                world.popMessage().empty();
      std::printf("outpost box dropped: fired '%s' carcasses %d -> %d damage %d\n", fired.c_str(), before,
                  world.carcassCount(), world.debugCarcassDamage(before));
      fsnap(fired);
      world.outpostsMutable()[0].platforms[0].box = 2;
    }
    int docked = -2, ticks = 0, after = -2;
    bool bannedRefused = false, leftInFront = false;
    if (ok) {
      pl.banned = 1 << 1;  // expelled from Gabriel (owner 2): 111 / 115 / "aus Gabriel"
      poseAtDock();
      bannedRefused = !world.startDockingIfPossible() && world.popMessage().find(cat.text(115)) != std::string::npos;
      fmix(world.startDockingIfPossible());  // the same refusal again: no new message
      fsnap(world.popMessage());
      pl.banned = 0;
      poseAtDock();
      if (world.startDockingIfPossible())  // glide through the gate (FUN_0051b210 like FUN_00420630)
        while (world.dockableOutpost() < 0 && ticks < 500) {
          world.update(0.02f);
          ++ticks;
        }
      docked = world.dockableOutpost();
      world.undockOutpost(0);  // FUN_0051b210(.., 0): in front of the gate, along its normal
      after = world.dockableOutpost();
      const Vec3 p = world.subPos();
      leftInFront = (p.x - gc.x) * gn.x + (p.z - gc.z) * gn.z > 0;
      fsnap(world.popMessage());
      fmix(world.startDockingIfPossible());  // right after leaving: no refusal message (owner set, so it docks)
      fsnap(world.popMessage());
      world.undockOutpost(0);
      fsnap(world.popMessage());
    }
    if (ok) {  // online (A262): the launch request waits for the echo, a second one is not sent
      world.setNetRefineries(true);
      world.outpostsMutable()[0].platforms[1].box = 0;
      cargo::place(pl, *box, -1, 2);
      weapons::select(pl, cat, 1);
      const OutpostPart& p = o0.platforms[1];
      float ax = float(p.x - o0.building.x), az = float(p.z - o0.building.z);
      const float al = std::hypot(ax, az);
      if (al > 0) { ax /= al; az /= al; } else { ax = 0; az = -1; }
      world.setPose(world.worldToCellX(float(p.x) + ax * 1600), world.worldToCellZ(float(p.z) + az * 1600), 600,
                    std::atan2(-ax, -az) * 57.2958f, 0);
      world.update(0.02f);
      if (!world.beamOn()) world.toggleBeam();
      world.aimBeamAt(Vec3{float(p.x), 0, float(p.z)});
      for (int k = 0; k < 2; ++k) {
        fstr(world.fireKey());
        fmix(world.outpostLaunchPending());
        pendings += world.outpostLaunchPending();
        for (const auto& m : world.takeOutpostNet()) {
          ++netOut;
          fmix(m.kind);
          fmix(m.outpost);
          fmix(m.platform);
          fmix(m.city);
          fmix(m.damage);
        }
      }
      world.outpostLaunch(0, 1, 2, true, false, {}, {});
      fmix(world.outpostLaunchPending());
      for (int t = 0; t < 2000 && world.boxFlightsActive(); ++t) world.update(0.02f);
      for (const auto& m : world.takeOutpostNet()) {
        ++netOut;
        fmix(m.kind);
        fmix(m.outpost);
        fmix(m.platform);
        fmix(m.city);
        fmix(m.damage);
      }
      fsnap(world.popMessage());
      world.setNetRefineries(false);
      world.outpostsMutable()[0].platforms[1].box = 2;  // online the server sets it (0x44)
    }
    if (gVerbose) std::printf("outpostDockTrack: online %d requests pending, %d messages, %016llx\n", pendings, netOut,
                              (unsigned long long)fp);
    // FUN_0047a280 -> FUN_004f0d20: repair outpost (2) without upgrades, upgrade outpost (3) without repairs
    FrontEnd fe(*vfs);
    fe.enterOutpost(0, 2, 2);
    const bool rep = fe.dryDock().allowRepair && !fe.dryDock().allowUpgrade;
    fe.enterOutpost(0, 3, 2);
    const bool upg = !fe.dryDock().allowRepair && fe.dryDock().allowUpgrade;
    std::printf("outpost modes: repair-only %d upgrade-only %d\n", rep, upg);
    outpostDockOk = CK(rep) && CK(upg) && CK(ok) && CK(rules) && CK(refusedDock == -1) &&
                    CK(refusedMsg.find(cat.text(213)) != std::string::npos) && CK(placed == 8) &&
                    CK(world.outpostOwner(0) == 2) && CK(last.find("Gabriel") != std::string::npos) &&
                    CK(docked == 0) && CK(pl.outposts.size() == 1) && CK(dropped) && CK(bannedRefused) &&
                    CK(after == -1) && CK(leftInFront);
    std::printf("outpost dock: refused %d '%s', boxes %d, owner %d '%s', docked %d after %d ticks, banned %d, out %d\n",
                refusedDock, refusedMsg.c_str(), placed, world.outposts().empty() ? -1 : world.outpostOwner(0),
                last.c_str(), docked, ticks, bannedRefused, leftInFront);
  }
  // Outpost alignment (FUN_0054c8c0 with flag 1): the building's up vector is the unit ground normal (FUN_0054a040)
  if (section({"outpostAlign"})) {
    TestWorld world(*vfs);
    int aligned = 0, tilted = 0;
    for (int i = 0; i < int(world.outposts().size()); ++i) {
      const auto [full, up] = world.debugOutpostBuildingUp(i);
      const float len = std::sqrt(up.x * up.x + up.y * up.y + up.z * up.z);
      if (full && std::abs(len - 1.0f) < 1e-3f && up.y > 0.5f) ++aligned;
      if (full && up.y < 0.9999f) ++tilted;
    }
    outpostAlignOk = CK(!world.outposts().empty()) && CK(aligned == int(world.outposts().size()));
    std::printf("outpost align: %d/%zu aligned, %d tilted\n", aligned, world.outposts().size(), tilted);
  }
  // Outpost combat (FUN_0051bce0 / FUN_0051bd60 / FUN_0051bff0): direct torpedo hits on a Gabriel box mark the player as
  // attacker of Gabriel and destroy the box after 250 damage (+1 hit) -> owner 0 "ist deaktiviert"; the guns then fire
  // lasers (10 damage) at the player within 500 m
  if (section({"outpostFight"})) {
    TestWorld world(*vfs);
    Player pl;
    pl.ship.load(*vfs);
    world.setCargo(&pl.cargo);
    world.setPlayer(&pl);
    world.setShip(&pl.ship);
    bool ok = !world.outposts().empty();
    if (ok)
      for (auto& p : world.outpostsMutable()[0].platforms) p.box = 2;
    const OutpostPart p0 = ok ? world.outposts()[0].platforms[0] : OutpostPart{};
    const Vec3 at{float(p0.x), world.groundHeight(float(p0.x), float(p0.z)) + 100, float(p0.z)};
    const int ownerBefore = ok ? world.outpostOwner(0) : -1;
    int hits = 0;
    std::string msg;
    while (ok && world.outposts()[0].platforms[0].box != 0 && hits < 20) {
      world.debugHitOutpostPlatform(0, 0, 100);
      ++hits;
      if (const std::string m = world.popMessage(); !m.empty()) msg = m;
    }
    const bool flagged = (world.attackedCities() & (1u << 2)) != 0;
    // sub 300 m from a gun, standing still; 3 s of simulation
    const OutpostPart g = ok ? world.outposts()[0].guns[2] : OutpostPart{};
    world.setPose(world.worldToCellX(float(g.x)), world.worldToCellZ(float(g.z) - 30000), 1000, 0, 0);
    const int hull0 = pl.ship.hullPercent();
    size_t maxLasers = 0;
    // FUN_00523570: every laser on the screen is a point light (only with "Lichteffekte")
    size_t laserLights = 0, laserLightsOff = 99;
    std::vector<uint16_t> lfb(640 * 480);
    World::Graphics noLights;
    noLights.lights = false;
    for (int t = 0; t < 600; ++t) {
      world.update(0.02f);
      maxLasers = std::max(maxLasers, world.laserCount());
      if (world.laserCount() > 0 && laserLights == 0) {
        world.draw(lfb.data());
        laserLights = world.pointLightCount();
        world.setGraphics(noLights);
        world.draw(lfb.data());
        laserLightsOff = world.pointLightCount();
        world.setGraphics({});
      }
    }
    const int hull1 = pl.ship.hullPercent();
    outpostFightOk = CK(ok) && CK(ownerBefore == 2) && CK(hits == 4) && CK(flagged) && CK(world.outpostOwner(0) == 0) &&
                     CK(msg.find("Gabriel") != std::string::npos) && CK(maxLasers > 0) &&
                     CK(hull1 > hull0) &&  // hull damage percent rises
                     CK(laserLights > 0) && CK(laserLightsOff == 0);
    std::printf("outpost fight: owner %d, hits until destroyed %d, flag %d, '%s', lasers %zu, hull %d -> %d\n",
                ownerBefore, hits, flagged, msg.c_str(), maxLasers, hull0, hull1);
  }
  // A272: outpost gun flags (FUN_004c39f0 / FUN_0051d0d0) - in the zone +0x18C and the cities at war /
  // banning without their beacon, sticky inside, all cleared outside, in the capsule and by a teleport; attack flags
  // (FUN_0051bcfd) too; the own state carries bits 0..3 (byte +0x13 bits 4..7)
  if (section({"outpostGuns"})) {
    TestWorld world(*vfs);
    Player pl;
    pl.ship.load(*vfs);
    world.setCargo(&pl.cargo);
    world.setPlayer(&pl);
    world.setShip(&pl.ship);
    world.setHomeCity("Gabriel", 2);
    const bool ok = !world.outposts().empty();
    const Outpost o = ok ? world.outposts()[0] : Outpost{};
    auto zoneAny = [&](float x, float z) {
      for (const Outpost& q : world.outposts())
        if (sarac::inOutpostGunZone(q, x, z)) return true;
      return false;
    };
    const float ix = float(o.x - 50000), iz = float(o.z + o.sizeZ / 2);  // inside the zone, outside the area
    float ox = ix;
    for (int k = 1; k < 60 && zoneAny(ox, iz); ++k) ox = ix - 25000.0f * float(k);
    auto at = [&](float x, float z) {
      world.setPose(world.worldToCellX(x), world.worldToCellZ(z), 1000, 0, 0);
      world.update(0.02f);
      return int(world.gunCities());
    };
    const bool edges = sarac::inOutpostGunZone(o, o.x - 74999.0, o.z) && !sarac::inOutpostGunZone(o, o.x - 75000.0, o.z) &&
                       !sarac::inOutpostGunZone(o, o.x, o.z + o.sizeZ + 75000.0) && !zoneAny(ox, iz) && zoneAny(ix, iz);
    const int peace = ok ? at(ix, iz) : -1;
    const bool any = (world.attackedCities() & 0x20) != 0;  // +0x18C: city-0 guns fire at everybody in the zone
    std::array<std::array<uint8_t, 6>, 6> war{};
    war[0][1] = war[1][0] = 1;  // Passage / Gabriel
    world.applyWarFlags(war, false);
    const int atWar = ok ? at(ix, iz) : -1;
    const int report = world.ownReport().guns;
    const int outside = ok ? at(ox, iz) : -1;
    const bool cleared = world.attackedCities() == 0;
    int beaconId = -1;
    for (const CatalogItem& ci : cat.items)
      if (beaconId < 0 && cargo::isBeacon(ci)) beaconId = ci.id;
    pl.cargo[0] = beaconId;
    pl.cargoPacked.assign(pl.cargo.size(), 0);
    pl.cargoPacked[0] = 1;  // a beacon of Passage
    const int withBeacon = ok ? at(ix, iz) : -1;
    pl.cargo[0] = -1;
    pl.banned = 1 << 2;  // banned from city 3 (the war bit again: no beacon any more)
    const int banned = ok ? at(ix, iz) : -1;
    pl.banned = 0;
    world.applyWarFlags({}, false);
    const int sticky = ok ? at(ix, iz) : -1;  // no clearing inside the zone
    // an attack flag: a hit on a platform of city 4, cleared when leaving the zone
    if (ok) world.outpostsMutable()[0].platforms[0].box = 4;
    if (ok) world.debugHitOutpostPlatform(0, 0, 10);
    const int attacked = ok ? at(ix, iz) : -1;
    const int left = ok ? at(ox, iz) : -1;
    const int back = ok ? at(ix, iz) : -1;
    // a teleport and the capsule clear everything
    if (ok) world.debugHitOutpostPlatform(0, 0, 10);
    world.teleportTo(ix, iz, 10);
    const bool teleported = world.attackedCities() == 0;
    if (ok) world.debugHitOutpostPlatform(0, 0, 10);
    world.releaseCapsule();  // Alt+P (FUN_00460280): destroyed on purpose -> capsule
    for (int i = 0; i < 5; ++i) world.update(0.02f);
    const bool capsule = world.inCapsule() && world.attackedCities() == 0;
    // A272: the guns also fire at foreign SARACs with the city's gun flag (FUN_0051bff0, proxy +0x17C..+0x188
    // from status +0x13, +0x18C always) - lasers only to be seen; a city-0 gun at every proxy, a city-4 gun only at a
    // proxy with bit 4
    auto proxyLasers = [&](int box, uint8_t guns) {
      TestWorld w2(*vfs);
      Player p2;
      p2.ship.load(*vfs);
      w2.setCargo(&p2.cargo);
      w2.setPlayer(&p2);
      w2.setShip(&p2.ship);
      w2.setHomeCity("Gabriel", 2);
      if (w2.outposts().empty() || w2.outposts()[0].guns.empty()) return -1;
      for (auto& pf : w2.outpostsMutable()[0].platforms) pf.box = box;
      const Outpost& o2 = w2.outposts()[0];
      w2.setPose(w2.worldToCellX(ix), w2.worldToCellZ(iz), 1000, 0, 0);
      w2.update(0.02f);
      const OutpostPart& g = o2.guns[0];
      RemoteSubs::View pv;
      pv.station = 7;
      pv.fresh = true;
      pv.guns = guns;
      pv.pos = Vec3{float(g.x), w2.subPos().y, float(g.z) + 3000.0f};
      int most = 0;
      for (int k = 0; k < 150; ++k) {
        w2.setRemoteSubs({pv});
        w2.update(0.02f);
        most = std::max(most, w2.debugVisualLasers());
      }
      return most;
    };
    const int proxyAny = ok ? proxyLasers(0, 0) : -1, proxyNo = ok ? proxyLasers(4, 0) : -1,
              proxyCity = ok ? proxyLasers(4, 1 << 3) : -1;
    outpostGunsOk = CK(ok) && CK(proxyAny > 0) && CK(proxyNo == 0) && CK(proxyCity > 0) && CK(edges) && CK(peace == 0) &&
                    CK(any) && CK(atWar == 1) && CK(report == 1) &&
                    CK(outside == 0) && CK(cleared) && CK(beaconId >= 0) && CK(withBeacon == 0) && CK(banned == (1 | 4)) &&
                    CK(sticky == (1 | 4)) && CK(attacked == (1 | 4 | 8)) && CK(left == 0) && CK(back == 0) && CK(teleported) &&
                    CK(capsule);
    std::printf("outpost guns: peace %d war %d (report %d) outside %d beacon %d banned %d sticky %d attacked %d left %d, "
                "proxy lasers %d/%d/%d\n", peace, atWar, report, outside, withBeacon, banned, sticky, attacked, left, proxyAny,
                proxyNo, proxyCity);
  }
}
