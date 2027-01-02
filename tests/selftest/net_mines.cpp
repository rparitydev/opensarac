// Self test: mines online
#include "selftest/common.h"

void runNetMines() {
  // the server owns the mines (A216). MineField: sinking / terrain mine / contact with a ship box,
  // friend test from the layer's view, damage types 4 / 0x80 with origin 0 / 3, chain, weapon end, manual ignition;
  // the client world only reports launches and shows the server's mines
  if (section({"netMines"})) {
    using sarac::server::MineField;
    const std::array<int, 6> box{500, -500, 300, -300, 1000, -1000};
    auto field = [&] {
      MineField f;
      f.setFlat(0, box, 1000);
      return f;
    };
    const auto ffa = [](int, int a, int b) { return a >= 1 && b >= 1; };
    const auto peace = [](int, int, int) { return false; };
    // combat mine 50 m above the ground: sinks, lies, becomes a terrain mine after 10 s, then a ship touches it
    MineField f1 = field();
    MineSim m;
    m.pos = {0, 5000, 0};
    m.dir = {0, 0, 1};
    m.damage = 30;
    f1.lay(3, 1, m);
    int steps = 0;
    for (; steps < 2000 && !f1.mines()[0].m.fixed; ++steps) f1.step({}, peace);
    const MineSim& lm = f1.mines()[0].m;
    // 100 ticks to -500 cm/s, then 10 cm per tick: on the ground after ~550 ticks (the 10 s timer has run out)
    const bool sinks = lm.fixed && lm.settled && lm.pos.y == 1 && steps >= 540 && steps <= 570;
    const MineField::Ship near{7, lm.pos + Vec3{0, 200, 0}, 0, 0, 0, 0, 2}, far{8, lm.pos + Vec3{6000, 0, 0}, 0, 0, 0, 0, 2};
    f1.step({near, far}, peace);
    auto h1 = f1.takeHits();
    auto g1 = f1.takeGone();
    const bool lying = f1.mines().empty() && h1.size() == 2 && h1[0].victim == 7 && h1[0].owner == 3 &&
                       h1[0].kind == DamageKind::LyingMine && h1[0].amount == 30 && h1[0].origin == 0 &&
                       h1[1].victim == 8 && h1[1].amount == 10 && g1.size() == 1 && g1[0].exploded;
    // Smart mine: tag 2 (laid by city 2) spares city 2, hits city 3 at war; peace -> nobody of a main city
    auto smartRun = [&](int tag, int city, const MineField::AtWar& w) {
      MineField f = field();
      MineSim s = m;
      s.fixed = s.settled = true;
      s.pos = {0, 1, 0};
      s.smart = true;
      s.tag = tag;
      f.lay(3, tag, s);
      f.step({{7, {0, 200, 0}, 0, 0, 0, 0, city}}, w);
      return !f.takeHits().empty();
    };
    const bool friendTest = !smartRun(2, 2, ffa) && smartRun(2, 3, ffa) && !smartRun(2, 3, peace) && smartRun(2, 5, peace);
    // armed depth charge (8 s) against a ship passing it: type 0x80, origin 3 (0x20)
    MineField f2 = field();
    MineSim dc = m;
    dc.kind = 2;
    dc.timer = 8000;
    dc.pos = {0, 3000, 0};
    dc.damage = 45;
    f2.lay(3, 1, dc);
    for (int k = 0; k < 400; ++k) f2.step({}, peace);
    f2.step({{7, f2.mines()[0].m.pos + Vec3{0, 0, 900}, 0, 0, 0, 0, 2}}, peace);
    auto h2 = f2.takeHits();
    const bool depth =
        h2.size() == 1 && h2[0].kind == DamageKind::DepthCharge && h2[0].origin == 3 && h2[0].amount == 45;
    // chain (FUN_00549210, 5000), weapon end at 500 cm, manual ignition of the owner only
    MineField f3 = field();
    MineSim t = m;
    t.fixed = t.settled = true;
    t.pos = {0, 1, 0};
    f3.lay(3, 1, t);
    t.pos = {4000, 1, 0};
    f3.lay(3, 1, t);
    t.pos = {20000, 1, 0};
    t.manual = true;
    f3.lay(4, 1, t);
    f3.triggerNear({0, 300, 0}, 500);
    f3.step({}, peace);
    bool first = f3.mines().size() == 2;
    for (int k = 0; k < 18; ++k) f3.step({}, peace);  // the neighbour 4000 cm away follows at 400 ms of the blast
    first = first && f3.mines().size() == 2;
    f3.step({}, peace);
    const bool chain = first && f3.mines().size() == 1;
    f3.ignite(3);
    f3.step({}, peace);
    const bool notOwner = f3.mines().size() == 1;
    f3.ignite(4);
    f3.step({}, peace);
    const bool ignite = notOwner && f3.mines().empty() && f3.takeGone().size() == 3;
    // A217: the mines are stored (table Mines, schema v2) and come back without a station; the owner's
    // station follows his login, a later occupant of the station does not own them
    bool persist = false;
    {
      auto c = sarac::db::open("sqlite::memory:");
      sarac::db::migrate(*c);
      MineField f4 = field();
      MineSim p = m;
      p.pos = {100, 2500, -300};
      p.dir = {0.6f, 0, 0.8f};
      p.hspeed = 120;
      p.manual = p.smart = true;
      p.tag = 3;
      f4.lay(5, 3, p, 42);
      p.kind = 2;
      p.stealth = true;
      p.timer = 1234;
      f4.lay(6, 2, p, 43);
      const uint64_t ch = f4.changes();
      sarac::server::saveMines(*c, f4.mines());
      MineField f5 = field();
      f5.restore(sarac::server::loadMines(*c));
      const auto& r = f5.mines();
      persist = ch == 2 && r.size() == 2 && r[0].id == 1 && r[0].owner == 0 && r[0].ownerPlayer == 42 &&
                r[0].ownerCity == 3 && r[0].m.pos.z == -300 && r[0].m.dir.z == 0.8f && r[0].m.hspeed == 120 &&
                r[0].m.manual && r[0].m.smart && r[0].m.tag == 3 && r[1].m.kind == 2 && r[1].m.stealth &&
                r[1].m.timer == 1234 && f5.lay(1, 1, m) == 3;
      f5.ignite(0);  // offline owner: nothing
      f5.step({}, peace);
      const bool offline = f5.mines().size() == 3;
      f5.attachOwner(42, 9);
      f5.detachOwner(6);  // nobody has station 6 any more
      f5.ignite(9);
      f5.step({}, peace);
      persist = persist && offline && f5.mines().size() == 2 && f5.mines()[0].owner == 0;
      f5.attachOwner(43, 4);
      f5.detachOwner(4);
      persist = persist && f5.mines()[0].owner == 0;
    }

    // client: launches go to the server, the world shows the server's list
    const Catalog cat = loadCatalog(*vfs);
    const CatalogItem* mlaunch = nullptr;
    for (const auto& it : cat.items)
      if (it.keyword == "COMBAT_MINES_LAUNCHER") mlaunch = &it;
    TestWorld world(*vfs);
    Player pm;
    pm.ship.load(*vfs);
    world.setCargo(&pm.cargo);
    world.setPlayer(&pm);
    world.setShip(&pm.ship);
    world.setPose(300.5f, 300.5f, 3000, 0, 0);
    bool client = mlaunch && cargo::place(pm, *mlaunch);
    weapons::applyUpgrade(pm, cat, 0, 1);  // launcher -> its loaded cartridge (manual detonation)
    weapons::select(pm, cat, 1);
    world.setNetMines(true);
    world.update(0.02f);
    world.fireKey();
    const auto laid = world.takeMinesLaid();
    world.update(0.02f);
    world.manualDetonate();
    client = client && laid.size() == 1 && laid[0].kind == 0 && laid[0].manual && world.debugMineCount() == 0 &&
             world.takeMineIgnite();
    world.applyServerMines({{5, 3, 2, world.ownReport().pos + Vec3{0, -500, 2000}, false, false, false}});
    const bool shown = world.serverMines().size() == 1;
    world.serverMineGone(5, world.ownReport().pos, true);
    client = client && shown && world.serverMines().empty();
    // friend test of the world (own map colours, offline rules): unchanged
    const bool rules = world.debugMineHostile(-1, 1) && world.debugMineHostile(5, 5) && world.debugMineHostile(6, 1) &&
                       !world.debugMineHostile(0, 3) && world.debugMineHostile(0, 5) && !world.debugMineHostile(2, 2) &&
                       !world.debugMineHostile(2, 3) && world.debugMineHostile(2, 6);
    // A216: full game smart mines follow the city war table (before: always peace)
    const auto table = [](int a, int b) { return (a == 2 && b == 3) || (a == 3 && b == 2); };
    const bool fullWar = sarac::server::mineLayerAtWar(10, 2, 3, 2, table) && !sarac::server::mineLayerAtWar(10, 2, 4, 2, table) &&
                         !sarac::server::mineLayerAtWar(10, 2, 2, 2, table) && sarac::server::mineLayerAtWar(2, 1, 4, 2, table) &&
                         !sarac::server::mineLayerAtWar(1, 2, 2, 1, table) && sarac::server::mineLayerAtWar(1, 2, 3, 1, table) &&
                         mineHostile(2, 3, [&](int c, int tg) { return sarac::server::mineLayerAtWar(10, 2, c, tg, table); }) &&
                         !mineHostile(2, 4, [&](int c, int tg) { return sarac::server::mineLayerAtWar(10, 2, c, tg, table); });
    netMinesOk = CK(sinks) && CK(lying) && CK(friendTest) && CK(depth) && CK(chain) && CK(ignite) && CK(persist) && CK(client) &&
                 CK(rules) && CK(fullWar);
    std::printf("netMines: server sinks %d steps, contact/friend/depth charge/chain/ignite, client %s\n", steps,
                netMinesOk ? "ok" : "FAIL");
  }
  // the server's reach before the box test (FUN_005494d0 / FUN_00522a90, game/mine_sim.h mineReach): a lying mine
  // only within ship radius + 2000, an armed depth charge only within mine radius + 1999 - even where the gap to the
  // ship's box is below 2000
  if (section({"serverMineReach"})) {
    using sarac::server::MineField;
    const std::array<int, 6> box{500, -500, 300, -300, 1000, -1000};
    const auto peace = [](int, int, int) { return false; };
    auto hits = [&](bool lying, const Vec3& at, int mineRadius) {
      MineField f;
      f.setFlat(-100000, box, 1000, mineRadius);
      MineSim m;
      m.pos = at;
      m.damage = 30;
      m.settled = true;
      if (lying) m.fixed = true;
      else { m.kind = 2; m.timer = 0; }
      f.lay(3, 1, m);
      f.step({{7, {0, 0, 0}, 0, 0, 0, 0, 2}}, peace);
      return !f.takeHits().empty();
    };
    const Vec3 corner{1334, 800, 2667};  // beyond the box corner: gap below 2000, 3087 cm from the ship
    const int gap = mineShipGap(box.data(), {0, 0, 0}, 0, 0, 0, corner);
    const bool lying = CK(gap >= 0 && gap < 2000) && CK(hits(true, {0, 0, 2900}, 0)) && CK(!hits(true, corner, 0));
    const bool charge = CK(!hits(false, {0, 0, 2500}, 0)) && CK(!hits(false, {0, 0, 2500}, 500)) &&
                        CK(hits(false, {0, 0, 2500}, 501)) && CK(hits(false, {0, 0, 1900}, 0));
    serverMineReachOk = lying && charge;
  }
}
