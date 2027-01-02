// Self test: movers, attacks, points, police, intro and docking pictures
#include "core/math_constants.h"
#include "selftest/common.h"

void runSeaMore() {
  // FUN_00512ed0 / asm 0x4b8de0: a pillar of a main refinery hitting the SARAC box counts as point 9 and pushes the
  // SARAC 128 units away from the refinery centre in x / z (A192)
  if (section({"refPillar"})) {
    Submarine ps;
    ps.setBox(380, -380, 120, -200, 805, -700);
    ps.pos = {0, 0, 0};
    ps.setAngles(0, 0, 0);
    CollisionEnv env;
    env.ground = [](float, float) { return -100000.0f; };
    env.solid = [](const Vec3&) { return false; };
    RefineryPillars rp;
    rp.cx = 600;
    rp.cz = 0;
    const int off[4][2] = {{-0x202, 0x205}, {-0x202, -0x204}, {0x203, -0x204}, {0x200, 0x205}};
    for (int i = 0; i < 4; ++i) {
      rp.top[i] = {600.0f + off[i][0], 500, float(off[i][1])};
      rp.bottom[i] = {600.0f + off[i][0], -1000, float(off[i][1])};
    }
    env.refineries.push_back(rp);
    ps.update(0.02f, env);
    const bool hit = ps.blocked, pushed = int(ps.pos.x) == -128 && int(ps.pos.z) == 0;
    Submarine far;
    far.setBox(380, -380, 120, -200, 805, -700);
    far.pos = {-3000, 0, 0};
    far.setAngles(0, 0, 0);
    far.update(0.02f, env);
    // A192: only a refinery in the cell list of the test point's cell - the same pillars with the
    // refinery's cells two cells away do not count, with the cell of the SARAC they do
    Submarine other;
    other.setBox(380, -380, 120, -200, 805, -700);
    other.pos = {0, 0, 0};
    other.setAngles(0, 0, 0);
    env.refineries[0].cellSize = 4096;
    env.refineries[0].x0 = env.refineries[0].x1 = 2;
    env.refineries[0].z0 = env.refineries[0].z1 = 0;
    other.update(0.02f, env);
    const bool cellOnly = !other.blocked;
    env.refineries[0].x0 = -1;
    env.refineries[0].x1 = 0;
    env.refineries[0].z0 = -1;
    env.refineries[0].z1 = 0;
    other.update(0.02f, env);
    const bool cellHit = other.blocked;
    TestWorld world(*vfs);
    std::vector<RefineryPillars> list;
    world.refineryPillars(list);
    bool tall = !list.empty(), cells = !list.empty();
    for (const RefineryPillars& r : list) {
      for (int i = 0; i < 4; ++i) tall = tall && r.top[i].y > r.bottom[i].y;
      cells = cells && r.cellSize > 0 && r.holds({r.cx, 0, r.cz}) && r.x1 >= r.x0 && r.z1 >= r.z0;
    }
    std::printf("refinery pillars: hit %d pos (%.0f, %.0f), far blocked %d, %zu main refineries, Zelle %d/%d\n", hit,
                ps.pos.x, ps.pos.z, far.blocked, list.size(), cellOnly, cellHit);
    refPillarOk = CK(hit) && CK(pushed) && CK(!far.blocked) && CK(tall) && CK(cellOnly) && CK(cellHit) && CK(cells);
  }
  // Move groups (Move.cpp, A155): loader, the movement types, MovedThing timing, swinging PermanentMove, docking
  // device in the outside view, net rings, refinery platform legs
  if (section({"moves"})) {
    auto sar = loadObject(*vfs, "object\\sarac\\yellow\\sarac.ob");
    auto net = loadObject(*vfs, "object\\weapon\\net\\net.ob");
    auto loco = loadObject(*vfs, "object\\janus\\parovoz\\parovoz.ob");
    bool parsed = sar && net && loco;
    int g1 = -1, k1 = -1;
    if (parsed) {
      g1 = sar->moveGroupIndex(1);
      parsed = sar->moves.size() == 3 && sar->moves[0].flags == 2 && sar->moves[2].flags == 6 && g1 >= 0 &&
               !sar->moveGroups[size_t(g1)].verts.empty() && net->moves.size() == 9 && net->moves[0].flags == 7 &&
               loco->moves.size() == 2 && loco->moves[0].flags == 0x1406 && loco->moves[0].permanent;
      if (parsed) k1 = sar->moveGroups[size_t(g1)].verts[0];
    }
    // type 2 (rotation about y through point 1 (-101, 6, 682)) by -335/1024 of a turn, at once
    bool rot = false, timed = false, swing = false, radial = false;
    if (parsed) {
      MoveState s;
      s.init(*sar, 0);
      s.set(*sar, 1, -335, 0, 0, 5000);
      s.apply(*sar, 5000, 20);
      const auto& b = sar->points[size_t(k1)];
      const double a = -335 * 2 * kPiShort / 1024, px = -101, pz = 682;
      const double ex = px + (b[0] - px) * std::cos(a) + (b[2] - pz) * std::sin(a);
      const double ez = pz - (b[0] - px) * std::sin(a) + (b[2] - pz) * std::cos(a);
      const auto& v = s.verts[size_t(k1)];
      rot = std::fabs(v[0] - ex) < 3 && std::fabs(v[2] - ez) < 3 && v[1] == b[1];
      // back to 0 in 3000 ms: half way after 1500 ms (FUN_0049fdd0 / FUN_0049fe90: (t * delta) / duration + start)
      s.set(*sar, 1, 0, 0, 3000, 8000);
      s.apply(*sar, 9500, 20);
      const int mid = s.moves[0].cur;
      s.apply(*sar, 11001, 20);
      timed = mid == -335 + 335 * 1500 / 3000 && s.moves[0].cur == 0 && s.verts[size_t(k1)] == b;
      // locomotive: flags 0x1406, 5000 ms, speed 4400: at 1250 ms sin(64) = 392 -> 392 * 4400 >> 10 = 1684, x1.5
      MoveState l;
      l.init(*loco, 0);
      l.apply(*loco, 1250, 20);
      const int lg = loco->moveGroupIndex(1);
      if (lg >= 0 && !loco->moveGroups[size_t(lg)].verts.empty()) {
        const int lk = loco->moveGroups[size_t(lg)].verts[0];
        swing = l.verts[size_t(lk)][2] - loco->points[size_t(lk)][2] == 1684 * 3 / 2;
      }
      // net ring 8 folded: p + p * (-580) / |p|
      MoveState n;
      n.init(*net, 0);
      n.set(*net, 8, -580, 0, 0, 10);
      n.apply(*net, 10, 20);
      const int ng = net->moveGroupIndex(8);
      if (ng >= 0 && !net->moveGroups[size_t(ng)].verts.empty()) {
        const int nk = net->moveGroups[size_t(ng)].verts[0];
        const auto& p = net->points[size_t(nk)];
        const int r = fx::length3(p[0], p[1], p[2]);
        radial = r > 0 && n.verts[size_t(nk)][0] == p[0] + p[0] * -580 / r && n.verts[size_t(nk)][2] == p[2] + p[2] * -580 / r;
      }
    }
    // deformation 0x8E (A156): Kealnock kind 7 (A 40, B 1000, C 100): x += 40 * sin(z + t) >> 10 at t = 300;
    // Ihtiandr kind 5: x += sin(t + z) >> 6, y += >> 5, z += >> 6
    bool deform = false;
    {
      auto kea = loadObject(*vfs, "object\\animals\\kealnock\\kealnock.ob");
      auto iht = loadObject(*vfs, "object\\animals\\ihtiandr\\ihtiandr.ob");
      if (kea && iht && kea->transforms.size() == 1 && kea->transforms[0].kind == 7 && iht->transforms.size() == 1) {
        MoveState a, b;
        a.apply(*kea, 300, 20);
        b.apply(*iht, 70000, 20);  // render clock & 0xFFFF
        const int g = kea->moveGroupIndex(1), h = iht->moveGroupIndex(1);
        int okA = 0, okB = 0, n = 0;
        if (g >= 0 && h >= 0) {
          for (int k : kea->moveGroups[size_t(g)].verts) {
            const auto& p = kea->points[size_t(k)];
            const int v = int32_t(uint64_t(int64_t(40) * fx::sin1024(p[2] * 100 / 100 + 300 * 1000 / 1000)) >> 10);
            okA += a.shown[size_t(k)][0] == p[0] + v && a.shown[size_t(k)][1] == p[1];
            ++n;
          }
          for (int k : iht->moveGroups[size_t(h)].verts) {
            const auto& p = iht->points[size_t(k)];
            const int s = fx::sin1024((70000 & 0xFFFF) + p[2]);
            okB += b.shown[size_t(k)] == std::array<int, 3>{p[0] + (s >> 6), p[1] + (s >> 5), p[2] + (s >> 6)};
          }
        }
        deform = n > 0 && okA == n && okB == int(iht->moveGroups[size_t(h)].verts.size()) && a.verts == kea->points;
        std::printf("deformations: kealnock %d/%d, ihtiandr %d\n", okA, n, okB);
      }
    }
    // debris split (FUN_004367d0 / FUN_00436750): every facet in exactly one piece, all but the last >= 1000
    bool split = false;
    if (sar) {
      const auto pcs = splitDebris(*sar);
      std::vector<int> cnt(sar->facets.size(), 0);
      bool big = true;
      for (size_t i = 0; i < pcs.size(); ++i) {
        for (int f : pcs[i].facets) ++cnt[size_t(f)];
        if (i + 1 < pcs.size()) big = big && pcs[i].size >= 1000;
      }
      split = pcs.size() > 1 && big && std::all_of(cnt.begin(), cnt.end(), [](int c) { return c == 1; });
      std::printf("debris split: %zu pieces of %zu facets\n", pcs.size(), sar->facets.size());
      // tick: falls, is removed at its end time
      MsRand rnd;
      Debris d = makeDebris(*sar, pcs[0], {0, 0, 0}, {0, 0, 1024}, {0, 1024, 0}, {1024, 0, 0}, 0, rnd);
      bool alive = true, cloud = false;
      const int y0 = d.pos[1];
      uint32_t t = 0;
      for (; alive && t < 20000; t += 20) alive = tickDebris(d, t, rnd, cloud);
      split = split && t >= 9000 && t <= 11040 && d.pos[1] < y0 - 1000;
    }
    // world: DockingOn of the class, the device opens in 3000 ms in the outside view
    TestWorld world(*vfs);
    world.placeAtCity(0);
    world.update(0.02f);
    bool device = false, legs = false;
    std::vector<uint16_t> fb(640 * 480, 0);
    if (world.subMoveState() && world.shipClassData().dockingOn[0] == -335) {
      world.setView(World::View::External);
      world.draw(fb.data());
      const bool on = world.toggleDockingDevice();
      for (int i = 0; i < 75; ++i) world.update(0.02f);  // 1500 ms
      world.draw(fb.data());
      const int half = world.subMoveState()->moves[0].cur;
      for (int i = 0; i < 80; ++i) world.update(0.02f);
      world.draw(fb.data());
      device = on && half < -100 && half > -240 && world.subMoveState()->moves[0].cur == -335;
      std::printf("docking device parts: half way %d, open %d\n", half, world.subMoveState()->moves[0].cur);
    }
    // FUN_00514e50: torpedo platform at the highest ground + 600, legs (things 4..7) down to their corners
    for (int p = 0; p < 12 && !legs; ++p) {
      float y = 0;
      const MoveState* pm = world.placeMoveState(0, p, &y);
      if (!pm || pm->moves.size() < 4) continue;
      int n4 = 0;
      for (const auto& mv : pm->moves) n4 += mv.target <= 244 && mv.target > -5000;
      legs = n4 >= 4 && std::fmod(y, 1.0f) == 0.0f;
      std::printf("platform legs: place %d y %.0f targets %d %d %d %d\n", p, y, pm->moves[1].target, pm->moves[2].target,
                  pm->moves[3].target, pm->moves[4].target);
    }
    movesOk = CK(parsed) && CK(rot) && CK(timed) && CK(swing) && CK(radial) && CK(device) && CK(legs) && CK(deform) && CK(split);
    std::printf("moves: parsed %d rot %d timed %d swing %d radial %d device %d legs %d\n", parsed, rot, timed, swing, radial,
                device, legs);
  }
  // Light cones and bitmap operations (A153): facet +0x5C from tags 0x84/0x86/0x87, the span formulas of modes 1/2/3,
  // LightCone entries of the class, visibility (own SARAC only outside and with the sonar relief off)
  if (section({"cones"})) {
    auto cone = loadObject(*vfs, "object\\lights\\mmconeo.ob");
    auto laser = loadObject(*vfs, "object\\weapon\\laser\\laser.ob");
    auto bubl = loadObject(*vfs, "object\\bubbles\\fxbubl.ob");
    int n3 = 0, n1 = 0, n2 = 0;
    if (cone) for (const ObFacet& f : cone->facets) n3 += f.blend == 3;
    if (laser) for (const ObFacet& f : laser->facets) n1 += f.blend == 1;
    if (bubl) for (const ObFacet& f : bubl->facets) n2 += f.blend == 2;
    const bool parsed = cone && n3 == int(cone->facets.size()) && n3 > 0 && n1 > 0 && n2 > 0;
    // span formulas on a 4x4 frame buffer, one texel colour, no fog
    auto span = [](Rasterizer::Blend b, uint16_t texel, uint16_t dest) {
      Rasterizer r(4, 4);
      std::vector<uint16_t> fbs(16, dest);
      Camera c;
      c.fogStart = 1e9f;
      c.fogEnd = 2e9f;
      r.begin(c, fbs.data(), 0);
      Image t;
      t.width = t.height = 1;
      t.pixels16 = {texel};
      r.setBlend(b);
      RVertex a, bb, cc;
      a.p = {-100, -100, 100};
      bb.p = {300, -100, 100};
      cc.p = {-100, 300, 100};
      r.triangle(a, bb, cc, &t, 0);  // (no back-face test: one triangle, no z write - drawn once)
      return fbs[5];
    };
    const uint16_t light = span(Rasterizer::Blend::Light, 0x001F, 0x0000);    // a = 31 towards white
    const uint16_t lighten = span(Rasterizer::Blend::Lighten, 0x8410, 0x0000);
    const uint16_t darken = span(Rasterizer::Blend::Darken, 0x8410, 0xFFFF);
    const bool spans = light == 0x39E7 && lighten == 0x630C && darken == 0x9CF3;
    TestWorld world(*vfs);
    world.placeAtCity(0);
    world.update(0.02f);
    std::vector<uint16_t> fb(640 * 480, 0);
    world.setView(World::View::External);
    world.draw(fb.data());
    const int relief = world.conesDrawn();  // relief on (player init +0x27C = 1): no own cones
    world.cycleSonarView();
    world.cycleSonarView();                 // (1,1) -> (1,0) -> (0,1): relief off
    world.draw(fb.data());
    const int lit = world.conesDrawn();
    world.setView(World::View::Cockpit);
    world.draw(fb.data());
    const int inside = world.conesDrawn();
    const bool cls = world.shipClassData().lightCones.size() == 4 && world.subConeCount() == 8;
    const bool vis = lit > relief && inside == relief;
    conesOk = CK(parsed) && CK(spans) && CK(cls) && CK(vis);
    std::printf(
        "cones: blend facets %d/%d/%d spans %04X %04X %04X class %zu (%d objects) drawn relief %d off %d inside %d\n",
        n1, n2, n3, light, lighten, darken, world.shipClassData().lightCones.size(), world.subConeCount(), relief, lit,
        inside);
  }
  // Attack (Animal2.cpp): a Kealnock (Attack, DamagePts 50, AttackDistance 20000) starts chasing the SARAC waiting 100 m
  // away, hits it and turns back
  if (section({"attack"})) {
    TestWorld world(*vfs);
    Player pl;
    pl.ship.load(*vfs);
    {
      const Catalog cat = loadCatalog(*vfs);  // breathing (life support) during the long wait
      for (const auto& it : cat.items)
        if (it.keyword == "MAIN_OXYGEN_BALLOON" || it.keyword == "MAIN_POWER_STORAGE") {
          const ShipSystems::Tank tk = ShipSystems::tankFromItem(it);
          pl.ship.installTank(pl.ship.freeTankSlot(tk.kind), tk);
        }
    }
    world.setPlayer(&pl);
    world.setShip(&pl.ship);
    const auto& d = world.animalData();
    int target = -1;
    for (int i = 0; i < int(d.animals().size()) && target < 0; ++i)
      if (d.types()[size_t(d.animals()[size_t(i)].type)].trupIndex == 60) target = i;
    Vec3 a;
    world.animalPos(target, a);
    world.setPose(world.worldToCellX(a.x), world.worldToCellZ(a.z - 10000), a.y - world.groundHeight(a.x, a.z - 10000),
                  0, 0);
    const int hull0 = pl.ship.hullPercent();
    // states (0x403CD0): 1 chase -> contact -> 5 turn -> 2 straight back -> 3 turn to the path -> 4 catch-up -> 0
    int ticks = 0, chased = -1, back = -1, turned = -1, onPath = -1;
    std::vector<int> seq;
    while (ticks < 20000 && onPath < 0) {
      world.update(0.02f);
      ++ticks;
      const int st = world.animalState(target);
      if (seq.empty() || seq.back() != st) seq.push_back(st);
      if (chased < 0 && st == 1) chased = ticks;
      if (chased >= 0 && back < 0 && st == 5) back = ticks;
      if (back >= 0 && turned < 0 && st == 2) turned = ticks;
      if (turned >= 0 && st == 0) onPath = ticks;
    }
    // the Kealnock has AttackSecondary: 2 -> 1 again while the SARAC stays near (within 120 s of the first start)
    bool seqOk = seq.size() >= 7 && seq[0] == 0 && seq[1] == 1 && seq[2] == 5 && seq[3] == 2 &&
                 seq[seq.size() - 3] == 3 && seq[seq.size() - 2] == 4 && seq.back() == 0;
    for (size_t k = 1; k + 3 < seq.size() && seqOk; ++k) {  // the middle: cycles 1 -> 5 -> 2 (-> 1 ...)
      const int a = seq[k], b = seq[k + 1];
      seqOk = (a == 1 && b == 5) || (a == 5 && b == 2) || (a == 2 && (b == 1 || b == 3));
    }
    attackOk = CK(target >= 0) && CK(chased >= 0) && CK(chased < 10) && CK(back > chased) && CK(pl.ship.hullPercent() > hull0) && CK(seqOk);
    std::string seqs;
    for (int v : seq) seqs += std::to_string(v) + " ";
    std::printf("attack: target %d chase at %d returns at %d (%.1f s) hull %d -> %d, states %s\n", target, chased, back,
                back * 0.02, hull0, pl.ship.hullPercent(), seqs.c_str());
  }
  // Points (CITY\RANKS.GX$ prizes, FUN_004c5250) and the city entry FUN_00471e40 (ASK2PAY / ASK2JOIN, expulsion)
  if (section({"points"})) {
    const PrizeTable pt = loadPrizes(*vfs);
    long pts = 0;
    awardPoints(pts, pt, kPtAnimalKill, 0);       // Kealnock (TrupIndex 60): 1250
    const long kill = pts;
    awardPoints(pts, pt, kPtMaatOwn, 0);          // -15000 -> clamped at 0
    const bool tableOk = pt.ranks.size() == 13 && pt.ranks[2].name == "Maat " && pt.ranks[12].points == 10500000 &&
                         kill == 1250 && pts == 0 && prize(pt, kPtBeaconOwnCity, 0) == 500 &&
                         prize(pt, kPtBeaconOwnCityWar, 1) == 1500 && prize(pt, kPtBeaconPrize, 0) == 10000 &&
                         prize(pt, kPtMaatNeutral, 0) == 7500 && prize(pt, kPtFishInNet, 3) == 60 &&
                         prize(pt, kPtMissionMaterial, 0) == 100 && prize(pt, 0xB, 0) == 10000 &&
                         prize(pt, kPtAnimalKill, 20) == 20 && prize(pt, kPtAnimalKill, 22) == 10000 &&
                         prize(pt, kPtAnimalKill, 23) == 0 && rankOf(pt, 100000) == 1 &&
                         std::abs(pt.ranks[12].factor - 5.0) < 1e-9;
    FrontEnd fe(*vfs);
    fe.homeCity = 2;                               // Gabriel
    fe.enterCity(1);                               // Janus (SEL 3): member of another city, not banned
    const bool guest = fe.state() == FrontEnd::State::City && !fe.cityLocked();
    fe.player.banned = 1 << 2;
    fe.player.credits = 25000;
    fe.enterCity(1);
    const bool ask = fe.state() == FrontEnd::State::AskPay;
    fe.pressButton(12);                            // "Zahle"
    const bool paid = fe.state() == FrontEnd::State::City && fe.player.credits == 15000 && fe.player.banned == 0;
    fe.expel();                                    // home Gabriel lost
    const bool expelled = fe.homeCity == 0 && fe.player.banned == 2 && fe.player.lastHome == 2 &&
                          fe.lastMessage.find("rausgeschmissen") != std::string::npos;
    fe.player.credits = 5000;
    fe.enterCity(0);                               // Gabriel, banned, too poor: SEL_DEP locked
    const bool locked = fe.state() == FrontEnd::State::City && fe.cityLocked();
    fe.enterCity(1);                               // homeless, not banned from Janus -> ASK2JOIN
    const bool join = fe.state() == FrontEnd::State::AskJoin;
    fe.pressButton(12);                            // "Wähle Stadt aus"
    const bool joined = fe.homeCity == 3 && fe.state() == FrontEnd::State::City;
    // A245: FUN_004c8a30 event 0x1A ignores the regions of DAT_005c9b24 while the price table is not valid
    // (online before the server's 0x1F) - departments and leaving; with the table the warehouse opens
    bool priceGate = false;
    {
      sarac::ScopedEconomy keepEco(sarac::economy());
      sarac::economy().valid = false;
      fe.pressButton(11);                          // Warenlager
      const bool heldShop = fe.state() == FrontEnd::State::City;
      fe.pressButton(1);                           // leave
      const bool heldLeave = fe.state() == FrontEnd::State::City && !fe.questionOpen() && !fe.leaveCityRequested;
      sarac::economy().valid = true;
      fe.pressButton(11);
      const bool opened = fe.state() == FrontEnd::State::Department;
      fe.enterCity(1);
      priceGate = CK(heldShop) && CK(heldLeave) && CK(opened) && CK(fe.state() == FrontEnd::State::City) &&
                  CK(FrontEnd::cityRegionListed(43)) && CK(!FrontEnd::cityRegionListed(80)) &&
                  CK(!FrontEnd::cityRegionListed(14));
    }
    for (int sl = 0; sl < int(fe.player.ship.slots().size()); ++sl) fe.player.ship.removeTank(sl);
    fe.tryLeaveCity();                             // no tanks: "Du hast keinen Sauerstoff" + 560
    const bool q1 = fe.questionOpen() && fe.okBox().find(fe.catalog().text(291)) == 0;
    fe.answerQuestion(true);                       // Ja -> next: no energy
    const bool q2 = fe.questionOpen() && fe.okBox().find(fe.catalog().text(292)) == 0;
    fe.answerQuestion(false);                      // Nein: stays in the city
    const bool stay = !fe.questionOpen() && fe.state() == FrontEnd::State::City && !fe.leaveCityRequested;
    fe.renderCity = [](int, std::vector<uint16_t>& b, std::vector<uint8_t>& ids) {
      b.assign(size_t(kScreenW) * kScreenH, 0x1234);
      ids.assign(b.size(), 0);
    };
    fe.tryLeaveCity();
    fe.answerQuestion(true);
    fe.answerQuestion(true);
    const bool left = fe.state() == FrontEnd::State::World && fe.leaveCityRequested;
    // FUN_00472180: rendered city + name + text 37, bar of 80: 20, 10, 10 (visual effects), 5, 10, 10 = 65 -> 438 px
    bool seaLoad = fe.seaLoading();
    {
      Framebuffer lfb;
      const uint16_t green = uint16_t((16 >> 3) << 11 | (252 >> 2) << 5 | (200 >> 3));
      auto lp = [&](int x, int y) { return lfb.px[size_t(y) * kScreenW + x]; };
      fe.draw(lfb);
      int nameRow = 0;  // city name (font 22, shaded towards (16,252,220)) from y 35, nothing above
      int above = 0;
      for (int y = 0; y < 70; ++y)
        for (int x = 0; x < kScreenW; ++x) (y < 35 ? above : nameRow) += lp(x, y) != 0x1234;
      seaLoad = CK(seaLoad) && CK(lp(5, 5) == 0x1234) && CK(nameRow > 100) && CK(above == 0) && CK(lp(49, 399) == 0xFFFF) && CK(lp(51, 410) != green);
      for (int i = 0; i < 6; ++i) fe.update(0);
      fe.draw(lfb);
      seaLoad = CK(seaLoad) && CK(fe.seaLoading()) && CK(lp(487, 410) == green) && CK(lp(488, 410) != green);
      fe.update(0);
      seaLoad = CK(seaLoad) && CK(!fe.seaLoading()) && CK(fe.state() == FrontEnd::State::World);
    }
    // "Verlasse Spiel" (FUN_004c8a30 event 0x1D): text 85 "Bist Du sicher?", Nein stays; DAT_00642f3c stays set, so
    // a later "Ja" in the leave checks also quits (event 0x2E); after reopening SEL_DEP "Ja" quits directly
    FrontEnd fq(*vfs);
    fq.homeCity = 2;
    fq.enterCity(0);
    fq.pressButton(80);
    const bool sure = fq.questionOpen() && fq.okBox() == fq.catalog().text(85);
    fq.answerQuestion(false);
    const bool sureNo = !fq.questionOpen() && fq.state() == FrontEnd::State::City;
    for (int sl = 0; sl < int(fq.player.ship.slots().size()); ++sl) fq.player.ship.removeTank(sl);
    fq.tryLeaveCity();
    fq.answerQuestion(true);
    const bool quirk = fq.state() == FrontEnd::State::MainMenu;
    fq.enterCity(0);
    fq.pressButton(80);
    fq.answerQuestion(true);
    const bool sureYes = fq.state() == FrontEnd::State::MainMenu;
    std::printf("quit question: %d %d %d %d\n", sure, sureNo, quirk, sureYes);
    // Pirate cities (FUN_00471e40: +0x3CC > 4): homeless -> ASK2JOIN, "Ja" makes the pirate city the home (5 / 6);
    // members of other cities get straight in. Their departments open the pirate dialogs (bspodlp background);
    // an expelled pirate loses the home without a ban bit (FUN_004bfd10)
    FrontEnd fp(*vfs);
    fp.homeCity = 2;
    fp.enterCity(4);                               // world city 4 = SEL 5 (PIRATE)
    const bool pGuest = fp.state() == FrontEnd::State::City;
    fp.pressButton(11);                            // Warenlager -> shop24_p.dlg
    std::string bg = fp.debugBackground();
    for (char& ch : bg) ch = char(std::tolower((unsigned char)ch));
    const bool pShop = bg.find("bspodlp") != std::string::npos;
    fp.homeCity = 0;
    fp.enterCity(5);                               // SEL 6 (PIRATE2), homeless -> ASK2JOIN
    const bool pAsk = fp.state() == FrontEnd::State::AskJoin;
    fp.pressButton(12);
    const bool pJoin = fp.homeCity == 6 && fp.state() == FrontEnd::State::City;
    fp.pressButton(41);                            // Werft in the own pirate city -> SARAC_P.DLG
    bg = fp.debugBackground();
    for (char& ch : bg) ch = char(std::tolower((unsigned char)ch));
    const bool pYard = bg.find("bspodlp") != std::string::npos;
    fp.enterCity(4);                               // the other pirate city: shipyard too (both > 4)
    fp.pressButton(41);
    const bool pYard2 = fp.state() == FrontEnd::State::Department;
    fp.player.banned = 0;
    fp.expel();
    const bool pExpel = fp.homeCity == 0 && fp.player.banned == 0 && fp.player.lastHome == 6 &&
                        fp.lastMessage.find(fp.cityNameBySel(6)) != std::string::npos && !fp.cityNameBySel(6).empty();
    const bool pirOk = pGuest && pShop && pAsk && pJoin && pYard && pYard2 && pExpel;
    std::printf("pirates: guest %d shop %d ask %d join %d yard %d/%d expel %d ('%s')\n", pGuest, pShop, pAsk, pJoin, pYard,
                pYard2, pExpel, fp.lastMessage.c_str());
    pointsOk = CK(tableOk) && CK(guest) && CK(ask) && CK(paid) && CK(expelled) && CK(locked) && CK(join) && CK(joined) && CK(priceGate) && CK(q1) && CK(q2) && CK(stay) && CK(left) &&
               CK(seaLoad) && CK(sure) && CK(sureNo) && CK(quirk) && CK(sureYes) && CK(pirOk);
    std::printf("points: table %d guest %d pay %d/%d expel %d locked %d join %d/%d leave %d %d %d %d\n", tableOk, guest,
                ask, paid, expelled, locked, join, joined, q1, q2, stay, left);
  }
  // Caught goods (FUN_00410310): fill 300 (1x1 full, 2x1 "Schwarzer Witwenmacher" 63 half); the second 2x1 catch
  // fills the first container (FUN_0042dec0), the third needs a new place
  if (section({"caught"})) {
    const Catalog cat = loadCatalog(*vfs);
    const CatalogItem* w63 = cat.find(63);
    Player p;
    p.ship.load(*vfs);
    cargo::sync(p);
    bool ok = w63 && w63->w * w63->h == 2 && w63->fillMax == 600;
    const int a1 = ok ? cargo::addCaught(p, cat, *w63) : -1;
    const int f1 = a1 >= 0 ? cargo::fill(p, cat, a1) : -1;
    const int a2 = ok ? cargo::addCaught(p, cat, *w63) : -1;
    const int f2 = a2 >= 0 ? cargo::fill(p, cat, a2) : -1;
    const int a3 = ok ? cargo::addCaught(p, cat, *w63) : -1;
    ok = ok && a1 >= 0 && f1 == 300 && a2 == a1 && f2 == 600 && a3 >= 0 && a3 != a1 &&
         cargo::cellsOf(p, a3).size() == 2 && cargo::fill(p, cat, a3) == 300;
    // FUN_00410310 order: goods (vtable +0x19C = 0, FUN_004182e0) start in the last bay column; an artifact (+0x19C = 1,
    // FUN_004183a0) is first installed (state 2, flag +4) at the first bay of the straight order (weapon row)
    const int n = int(p.cargo.size()), h = p.ship.bayNeighbour(0, true);
    const std::vector<int> seq0 = cargo::addSequence(p, false), seq1 = cargo::addSequence(p, true);
    const bool lastCol = h > 0 && !seq0.empty() && seq0[0] == (n - 1) / h * h && seq1[0] == 0 &&
                         [&] { for (int c : cargo::cellsOf(p, a1)) if (c / h == (n - 1) / h) return true; return false; }();
    const CatalogItem* art = nullptr;
    for (const CatalogItem& it : cat.items) if (it.keyword == "SONAR_ARTIFACT") art = &it;
    Player q;
    q.ship.load(*vfs);
    cargo::sync(q);
    const int aa = art ? cargo::addCaught(q, cat, *art) : -1;
    const bool artOk = art && cargo::addsStraight(*art) && !cargo::addsStraight(*w63) && aa == 0 && q.cargoState[0] == 2;
    ok = ok && lastCol && artOk;
    caughtOk = CK(ok) && CK(lastCol) && CK(artOk);
    std::printf("caught goods: %d (fill %d -> %d, third at %d, column height %d, artifact at %d state %d)\n", ok, f1, f2,
                a3, h, aa, aa >= 0 ? q.cargoState[size_t(aa)] : -1);
  }
  // Selection marks (FUN_004f49f0): galka at the anchor (cells = shape height), mode 2 on all of that kind, baksik on
  // the selected empty field; both pictures exist
  if (section({"mark"})) {
    const Catalog cat = loadCatalog(*vfs);
    const CatalogItem* launch = nullptr;
    for (const auto& it : cat.items) if (it.keyword == "LIGHT_TORPEDO_LAUNCHER") launch = &it;
    Player p;
    p.ship.load(*vfs);
    cargo::sync(p);
    // two launchers into the cargo bays (not the weapon slots): place three, the first two fill the slots
    bool ok = launch && cargo::place(p, *launch) && cargo::place(p, *launch) && cargo::place(p, *launch);
    int a = -1, empty = -1;
    for (int b = 0; b < int(p.cargo.size()); ++b) {
      if (a < 0 && p.cargo[size_t(b)] >= 0 && cargo::anchorOf(p, b) == b) a = b;
      if (empty < 0 && p.cargo[size_t(b)] < 0) empty = b;
    }
    DialogView v;
    cargo::addMarkers(p, cat, v, a, false, empty);
    const int h = ok && a >= 0 ? cargo::shapeOf(*launch, p.cargoState[size_t(a)]).h : -1;
    ok = ok && v.markers.size() == 2 && v.markers[0].image == "OBJECT\\ICO\\GALKA" && v.markers[0].cells == h &&
         v.markers[0].region == p.ship.bayMask(a) && v.markers[1].image == "OBJECT\\ICO\\BAKSIK" &&
         v.markers[1].cells == 1;
    // mode 2 (vtable +0x194 / +0x198 = FUN_0042e060): only goods containers of the same type and packed flag -
    // launchers stay one marker and cannot be multi-selected
    DialogView all;
    cargo::addMarkers(p, cat, all, a, true, -1);
    const bool launcherSingle = all.markers.size() == 1 && !cargo::multiSelectable(p, cat, a);
    const CatalogItem* goods = nullptr;
    for (const auto& it : cat.items)
      if (!goods && it.refill == Refill::Goods && it.kind != "Meat" && !cargo::isBeacon(it)) goods = &it;
    int g0 = -1, gn = 0;
    for (int k = 0; goods && k < 3; ++k) cargo::place(p, *goods);
    for (int b = 0; b < int(p.cargo.size()); ++b)
      if (goods && p.cargo[size_t(b)] == goods->id && cargo::anchorOf(p, b) == b) { if (g0 < 0) g0 = b; ++gn; }
    DialogView allGoods;
    cargo::addMarkers(p, cat, allGoods, g0, true, -1);
    bool goodsAll = gn == 3 && allGoods.markers.size() == 3 && cargo::multiSelectable(p, cat, g0);
    if (g0 >= 0 && p.cargoPacked.size() < p.cargo.size()) p.cargoPacked.resize(p.cargo.size(), 0);
    if (g0 >= 0) p.cargoPacked[size_t(g0)] = 1;  // +0xC8 differs: no longer compatible
    goodsAll = goodsAll && !cargo::multiSelectable(p, cat, g0);
    Ui mui(*vfs);
    markOk = CK(ok) && CK(launcherSingle) && CK(goodsAll) && CK(mui.image("OBJECT\\ICO\\GALKA")) && CK(mui.image("OBJECT\\ICO\\BAKSIK"));
    std::printf("selection marks: %d (galka cells %d, mode 2 %zu)\n", markOk, h, all.markers.size());
  }
  // Drag and drop in the cargo space (event 0x2D): move with grab offset, swap, recharge a launcher
  if (section({"drag"})) {
    const Catalog cat = loadCatalog(*vfs);
    auto byKw = [&](const char* k) -> const CatalogItem* {
      for (const auto& it : cat.items) if (it.keyword == k) return &it;
      return nullptr;
    };
    const CatalogItem *launch = byKw("LIGHT_TORPEDO_LAUNCHER"), *cart = byKw("LIGHT_TORPEDO_CARTRIDGE"),
                      *heavy = byKw("SHOCK_TORPEDO_CARTRIDGE");  // 1x1 like the light one
    Player p;
    p.ship.load(*vfs);
    cargo::sync(p);
    bool ok = launch && cart && heavy && cargo::place(p, *launch, 0, 0);  // 2x1 at bay 0 (cells 0, b4)
    const int b4 = p.ship.bayNeighbour(0, true), b8 = b4 >= 0 ? p.ship.bayNeighbour(b4, true) : -1;
    // grab the right cell (b4) and drop it on b8: the anchor moves to b4 (grab offset kept)
    const int na = ok ? cargo::dragDrop(p, cat, b4, b8) : -1;
    const bool moved = na == b4 && p.cargo[0] < 0 && p.cargo[size_t(b8)] == launch->id;
    // FUN_0040fcf0 (p5 = 0): the selected field counts as taken while dropping -> nothing happens
    bool reservedOk = false;
    {
      Player q;
      q.ship.load(*vfs);
      cargo::sync(q);
      if (launch && cargo::place(q, *launch, 0, 0) && b8 >= 0)
        reservedOk = cargo::dragDrop(q, cat, b4, b8, b8) == -1 && q.cargo[0] == launch->id && cargo::anchorOf(q, b4) == 0;
    }
    std::printf("drag: grab offset %d -> anchor %d, selected field kept free %d\n", b4, na, reservedOk);
    // FUN_0040f020 with an installed launcher (state 2 at bay 0) and a cargo one (state 0 at bay 2): each takes the other's
    // anchor in its first state of the other's shape - state 0 (2x1) comes before state 2
    bool swapInstalled = false;
    if (const CatalogItem* shockL = byKw("SHOCK_TORPEDO_LAUNCHER"); launch && shockL) {
      Player q;
      q.ship.load(*vfs);
      cargo::sync(q);
      if (cargo::place(q, *launch, 0, 2) && cargo::place(q, *shockL, 2, 0) && q.cargoState[0] == 2) {
        const int r = cargo::dragDrop(q, cat, 2, 0);
        swapInstalled = r == 0 && q.cargo[0] == shockL->id && q.cargo[2] == launch->id && q.cargoState[0] == 0 &&
                        q.cargoState[2] == 0;
      }
    }
    std::printf("drag: swap with an installed launcher %d\n", swapInstalled);
    reservedOk = reservedOk && swapInstalled;
    ok = ok && cargo::place(p, *cart, 2, 0) && cargo::place(p, *heavy, 3, 0);
    const int sw = cargo::dragDrop(p, cat, 2, 3);  // two 1x1: swap
    const bool swapped = sw == 3 && p.cargo[2] == heavy->id && p.cargo[3] == cart->id;
    p.cargoAmmo[size_t(b4)] = p.cargoAmmo[size_t(b8)] = -1;
    cargo::setFill(p, b4, 0);  // empty built-in cartridge
    const int rc = cargo::dragDrop(p, cat, 3, b4);  // light cartridge onto the launcher: recharged
    const bool recharged = rc == 3 && p.cargoAmmo[size_t(b4)] == cart->id && cargo::fill(p, cat, b4) == cart->fillMax &&
                           p.cargo[3] == launch->cartridgeId && cargo::fill(p, cat, 3) == 0;
    // refill surcharge (FUN_0042a4d0): light cartridge with Leitsystem (level 4, base 1 x 350) and 5 missing shots
    const int cb = 3;
    for (int c : cargo::cellsOf(p, cb)) p.cargoUpgrades[size_t(c)] = 1 << 4;
    const int sur = weapons::refillSurcharge(p, cat, cb, 5, false);
    const bool janus = weapons::refillAllowed(p, cat, cb, 3), gabriel = weapons::refillAllowed(p, cat, cb, 2);
    const bool surOk = sur == 5 * cart->upgradeBase[4] * 350 && janus && !gabriel;
    std::printf("refill surcharge %d janus %d gabriel %d\n", sur, janus, gabriel);
    dragOk = CK(ok) && CK(moved) && CK(reservedOk) && CK(swapped) && CK(recharged) && CK(surOk);
    std::printf("drag: moved %d swapped %d (sw %d, c2 %d c3 %d, ok %d) recharged %d (rc %d)\n", moved, swapped, sw, p.cargo[2], p.cargo[3], ok, recharged, rc);
  }
  // Beacon (FUN_004be760 -> FUN_005596c0): set free on destruction, caught by the beam, carries points/home; sold in
  // its city -> event 3 with the rank of its points; carrying it opens the city without fee checks (FUN_004bfc60)
  if (section({"beacon"})) {
    FrontEnd fe(*vfs);
    fe.homeCity = 2;
    fe.player.points = 750000;  // rank 2 ("Maat"): c[4] = 2000
    TestWorld world(*vfs);
    world.setCargo(&fe.player.cargo);
    world.setPlayer(&fe.player);
    world.setShip(&fe.player.ship);
    world.setHomeCity("Gabriel", 2);
    for (int& c : fe.player.cargo) c = -1;
    world.debugDamageShip(100000000, 0);
    world.update(0.02f);
    const int inWorld = world.beaconsInWorld();
    const bool savedB = fe.player.carcasses.size() == 1 && fe.player.carcasses[0].bPoints == 750000;
    TestWorld w2(*vfs);  // a new world (savegame load) gets it back from the player
    w2.setPlayer(&fe.player);
    const bool restored = w2.beaconsInWorld() == 1;
    // FUN_005221c0: it starts 100 cm below the SARAC and sinks (-5 cm/s per tick down to -500) until it lies on the
    // ground (lowest model point = ground + 1)
    Vec3 b0{}, b1{};
    world.carcassPos(0, b0);
    const bool sinking = world.carcassFalling(0);
    int sinkTicks = 0;
    while (world.carcassFalling(0) && sinkTicks < 5000) {
      world.update(0.02f);
      ++sinkTicks;
    }
    world.carcassPos(0, b1);
    const bool landed = sinking && !world.carcassFalling(0) && b1.y < b0.y && sinkTicks > 10;
    std::printf("beacon sinks: %d ticks, y %.0f -> %.0f, ground %.0f\n", sinkTicks, b0.y, b1.y,
                world.groundHeight(b1.x, b1.z));
    // caught later by a repaired SARAC (in the capsule the beam does not switch on, FUN_00534ba0 +0x388)
    world.toggleBeam();
    const bool capsuleBeam = !world.beamOn();
    fe.player.ship.repairAll();
    TestWorld w3(*vfs);
    w3.setCargo(&fe.player.cargo);
    w3.setPlayer(&fe.player);
    w3.setShip(&fe.player.ship);
    w3.setHomeCity("Gabriel", 2);
    if (Vec3 bp; w3.carcassPos(0, bp)) { w3.debugAimBeam(bp); w3.toggleBeam(); w3.aimBeamAt(bp); }
    w3.update(0.02f);
    w3.harvest(false);
    for (int i = 0; i < 20000 && w3.catching(); ++i) w3.update(0.02f);
    const std::string got = w3.popMessage();
    int bay = -1;
    for (int b = 0; b < int(fe.player.cargo.size()) && bay < 0; ++b)
      if (const CatalogItem* it = fe.catalog().find(fe.player.cargo[size_t(b)]); it && cargo::isBeacon(*it)) bay = b;
    const bool carried = bay >= 0 && cargo::beaconHome(fe.player, bay) == 2 && cargo::beaconPoints(fe.player, bay) == 750000;
    // homeless and banned from Gabriel, but with its beacon: SEL_DEP without lock
    fe.homeCity = 0;
    fe.player.banned = 1 << 1;
    fe.player.credits = 50000;
    fe.enterCity(0);
    const bool free = fe.state() == FrontEnd::State::City && !fe.cityLocked();
    // sell it in Gabriel (its home): FUN_004f1320 -> event 3, rank of 750000 = 2 -> +2000
    fe.openDepartment(fe.shopDialog());
    auto centre = [&](int id, int& cx, int& cy) {
      cx = cy = -1;
      for (int y = 0; y < 480 && cx < 0; ++y)
        for (int x = 0; x < 640; ++x)
          if (fe.debugMaskAt(x, y) == id) { cx = x + 3; cy = y + 3; break; }
    };
    const long before = fe.player.points;
    int qx, qy, sx, sy;
    centre(fe.player.ship.bayMask(bay), qx, qy);
    centre(225, sx, sy);
    if (qx >= 0 && sx >= 0) { fe.click(qx, qy); fe.click(sx, sy); }
    const bool sold = fe.player.points == before + 2000 && fe.player.cargo[size_t(bay)] < 0 && savedB && restored;
    beaconOk = CK(inWorld == 1) && CK(landed) && CK(capsuleBeam) && CK(carried) && CK(free) && CK(sold);
    std::printf("beacon: in world %d, '%s', carried %d (bay %d), free entry %d, sold %d (%ld -> %ld)\n", inWorld, got.c_str(),
                carried, bay, free, sold, before, fe.player.points);
  }
  // Placement (FUN_00548ce0) and regrowth (FUN_00549060: records dropped when the cell leaves the visible area)
  if (section({"regrow"})) {
    TestWorld world(*vfs);
    Player pl;
    pl.ship.load(*vfs);
    world.setCargo(&pl.cargo);
    world.setPlayer(&pl);
    world.setShip(&pl.ship);
    world.setPose(384.5f, 0.5f, 300, 0, 0);
    int d0, g0, d1, g1, d2, g2;
    world.debugSpawnCounts(0, d0, g0);
    if (!world.beamOn()) world.toggleBeam();
    if (Vec3 sp; world.nearestSpawn(sp)) world.debugAimBeam(sp);
    world.harvest(false);
    for (int i = 0; i < 20000 && world.catching(); ++i) world.update(0.02f);
    const std::string h = world.popMessage();
    world.setPose(384.5f, 0.5f, 300, 0, 0);
    world.debugSpawnCounts(0, d1, g1);
    world.setPose(384.5f, 20.5f, 300, 0, 0);
    world.update(0.02f);
    world.setPose(384.5f, 0.5f, 300, 0, 0);
    world.update(0.02f);
    world.debugSpawnCounts(0, d2, g2);
    regrowOk = CK(g0 > 0) && CK(d0 > 0) && CK(g1 == g0 - 1) && CK(g2 == g0);
    std::printf("placement: decor %d goods %d, harvested '%s' -> %d, after leaving %d\n", d0, g0, h.c_str(), g1, g2);
  }
  // Refinery sale to the home city (FUN_00517bb0 / FUN_00517c00 / FUN_00517ce0)
  if (section({"refSale"})) {
    RefineryData rd;
    loadRefineries(*vfs, rd);
    Refinery* r = nullptr;
    for (auto& x : rd.refineries) if (x.ownerMask != 0 && !r) r = &x;
    if (r) {
      int home = 1;
      while (home <= 4 && !((r->ownerMask >> (home - 1)) & 1)) ++home;
      r->state = 1;
      int boxes = 0;
      for (auto& pl : r->places) if (!pl.torpedo) pl.level = ++boxes <= 5 ? boxes : 0;
      const long long T = 1000000;
      const bool can = canSellToCity(*r, home, T) && !canSellToCity(*r, home == 4 ? 1 : home + 1, T) == !((r->ownerMask >> (home == 4 ? 0 : home)) & 1);
      const int price = cityPrice(*r, cat);
      // a damaged level-4 unit lowers the price by its repair price 500 * 10 * 35 / 100 (FUN_00514b80, rate of
      // REFINERY_BOX_4); a level-5 unit only below 50000
      int b4 = -1, b5 = -1;
      for (int k = 0; k < int(r->places.size()); ++k)
        if (!r->places[size_t(k)].torpedo) {
          if (r->places[size_t(k)].level == 4) b4 = k;
          if (r->places[size_t(k)].level == 5) b5 = k;
        }
      if (b4 >= 0) damageBox(*r, b4, 10);
      const int damaged = cityPrice(*r, cat);
      if (b5 >= 0) damageBox(*r, b5, 249);  // 500 * 249 * 40 / 100 = 49800 < 50000: deducted
      const int damaged5 = cityPrice(*r, cat);
      std::printf("refinery sale: damaged prices %d / %d\n", damaged, damaged5);
      sellToCity(*r, home);
      refSaleOk = CK(can) && CK(price == 225000) && CK(damaged == 225000 - 1750) && CK(damaged5 == 225000 - 1750 - 49800) && CK(r->state == 3) && CK(r->ownerCity == home) && CK(r->level() == 4);
      std::printf("refinery sale: %s mask %x home %d can %d price %d -> level %d\n", r->name.c_str(), r->ownerMask, home, can, price, r->level());
    }
  }
  // A96: effective level FUN_00516ce0(1), acceptance vtable +0x178, packed sale price FUN_0042d9e0
  if (section({"refLevel"})) {
    const Catalog cat = loadCatalog(*vfs);
    Refinery r;
    for (int l = 1; l <= 5; ++l) { RefineryPlace pl; pl.level = l; pl.placedS = 5000; r.places.push_back(pl); }
    const int a0 = r.activeLevel(5009), a1 = r.activeLevel(5010), a2 = r.activeLevel(5000 + 1809), a3 = r.activeLevel(5000 + 1810);
    const int a4 = r.activeLevel(5000 + 18009), a5 = r.activeLevel(5000 + 18010);
    r.places[4].placedS = 5000 + 20000;  // level 5 placed later: ready = placed + 7200
    const int b4 = r.activeLevel(5000 + 20000 + 7199), b5 = r.activeLevel(5000 + 20000 + 7200);
    Refinery gap = r;
    gap.places[1].level = 0;  // levels 1, 3, 4, 5: only 1 counts
    const CatalogItem *veg = nullptr, *metal = nullptr;
    for (const auto& it : cat.items) {
      if (!veg && it.kind == "Vegetable") veg = &it;
      if (!metal && it.kind == "Metal") metal = &it;
    }
    const bool acc = veg && metal && refineryAccepts(*veg, false, true, 1) && !refineryAccepts(*metal, false, true, 3) &&
                     refineryAccepts(*metal, false, true, 4) && !refineryAccepts(*veg, true, true, 5) &&
                     refineryAccepts(*veg, true, false, 5) && refineryGroup(*veg) == 1 && refineryGroup(*metal) == 4;
    const int pp = veg ? packedSellPrice(*veg, 150) : -1;
    const int unit = veg ? sellPrice(*veg, -1) * 100 / (300 * veg->w * veg->h) : 0;  // full price = unit * cap / 100
    std::printf("refinery level: %d %d %d %d %d %d / %d %d gap %d accept %d packed %d (unit %d)\n", a0, a1, a2, a3, a4,
                a5, b4, b5, gap.level(), acc, pp, unit);
    levelOk = CK(a0 == 0) && CK(a1 == 1) && CK(a2 == 1) && CK(a3 == 2) && CK(a4 == 4) && CK(a5 == 5) && CK(b4 == 4) && CK(b5 == 5) && CK(gap.level() == 1) &&
              CK(r.level() == 5) && CK(acc) && CK(veg) && CK(pp == int((long long)int(unit * 2.6) * (300 * veg->w * veg->h) / 100 * 150 / (300 * veg->w * veg->h)));
  }
  // Item descriptions 601..605 (FUN_0042fbf0 / FUN_00429a80)
  if (section({"desc"})) {
    const Catalog cat = loadCatalog(*vfs);
    const CatalogItem* armor = nullptr, *cart = nullptr;
    for (const auto& it : cat.items) {
      if (it.keyword == "LIGHT_ARMOR") armor = &it;
      if (it.keyword == "LIGHT_TORPEDO_CARTRIDGE") cart = &it;
    }
    std::vector<std::string> a, c;
    if (armor) a = cargo::describe(cat, *armor, 23, 2, 0);
    if (cart) c = cargo::describe(cat, *cart, -1, 0, (1 << 0) | (1 << 1) | (1 << 4));
    // FUN_0042b270: sell value minus repair cost (LIGHT_ARMOR rate 4: 2.5 units -> 3 * 500 * 4 / 100 = 60), not below scrap
    const int s0 = armor ? sellPrice(*armor, -1, 0) : 0, s1 = armor ? sellPrice(*armor, -1, 25000) : 0;
    const int sMax = armor ? sellPrice(*armor, -1, 100000000) : 0;
    const bool sellOk = armor && repairCost(*armor, 25000) == 60 && s0 - s1 == 60 && sMax > 0 && sMax < s1;
    std::printf("sell with damage: %d -> %d (scrap floor %d)\n", s0, s1, sMax);
    // fill lines (FUN_0042a340 / FUN_0042b660 / FUN_00418750, A130): new cartridge "12 Torpedos (12 max.)" before the
    // upgrade lines; a good in the cargo "<fill> kg <name> (<cap> max.)", packed "Raffiniert <name>"; the mode-2 sum
    std::vector<std::string> cf, gf;
    cargo::FillLine fl;
    if (cart && cargo::fillLineNew(cat, *cart, fl)) cf = cargo::describe(cat, *cart, -1, 0, 1, &fl);
    const bool cartLine = cf.size() == 3 && cf[1] == "12 " + cat.text(523) + " (12 max.)" && cf[2] == cat.text(383);
    const CatalogItem* good = nullptr;
    for (const auto& it : cat.items)
      if (it.refill == Refill::Goods && it.kind != "Meat" && it.w * it.h == 1 && !good) good = &it;
    FrontEnd gfe(*vfs);
    gfe.newPlayer();
    Player& gp = gfe.player;
    std::fill(gp.cargo.begin(), gp.cargo.end(), -1);
    gp.cargoAnchor.clear(); gp.cargoFill.clear(); gp.cargoState.clear(); gp.cargoAmmo.clear(); gp.cargoPacked.clear();
    gp.cargoUpgrades.clear(); gp.cargoDamage.clear();
    const int nb = int(gp.cargo.size());
    int gb = -1, gb2 = -1;
    std::string sum, nameP;
    if (good && cargo::place(gp, *good)) {
      for (int b = 0; b < nb; ++b) if (gp.cargo[size_t(b)] == good->id && gb < 0) gb = b;
      cargo::setFill(gp, gb, 120);
      if (cargo::place(gp, *good))
        for (int b = 0; b < nb; ++b) if (gp.cargo[size_t(b)] == good->id && b != gb && gb2 < 0) gb2 = b;
      if (gb2 >= 0) cargo::setFill(gp, gb2, 200);
      if (cargo::fillLineOf(gp, cat, gb, fl)) gf = cargo::describe(cat, *good, -1, 0, 0, &fl);
      cargo::goodsSumLine(gp, cat, gb, {gb, gb2}, sum);
      gp.cargoPacked[size_t(gb)] = 1;
      if (cargo::fillLineOf(gp, cat, gb, fl)) nameP = fl.name;
    }
    const bool goodLine = good && gf.size() == 2 && gf[1] == "120 kg " + good->name + " (" + std::to_string(good->fillMax) + " max.)" &&
                          sum == "320 kg " + good->name && nameP == cat.text(361) + " " + good->name;
    descOk = CK(sellOk) && CK(a.size() == 1) && CK(a[0].rfind("Schaden: 23%   ", 0) == 0) && CK(a[0].find("x") != std::string::npos) &&
             CK(c.size() == 3) && CK(c[1] == cat.text(383) + "   " + cat.text(384)) && CK(c[2] == cat.text(387)) && CK(cartLine) && CK(goodLine);
    std::printf("describe: '%s' / %zu lines '%s' '%s' / cartridge '%s' / good '%s' sum '%s' packed '%s'\n",
                a.empty() ? "" : a[0].c_str(), c.size(), c.empty() ? "" : c[0].c_str(), c.size() > 1 ? c[1].c_str() : "",
                cf.size() > 1 ? cf[1].c_str() : "", gf.size() > 1 ? gf[1].c_str() : "", sum.c_str(), nameP.c_str());
  }
  // City police MAAT (game/police.h): 4 x 8 boats, activation near the zone, attack after a hit, guided torpedo at
  // the player, destruction -> wreck, points (6 neutral / 7 home + expulsion), new boat (state 4)
  if (section({"police"})) {
    TestWorld world(*vfs);
    Player pl;
    pl.ship.load(*vfs);
    world.setPlayer(&pl);
    world.setShip(&pl.ship);
    const auto& boats = world.police().boats();
    const bool count = boats.size() == 32;
    const PoliceBoat& b = boats.size() > 8 ? boats[8] : PoliceBoat{};  // Gabriel (original city 1), side 0 inner
    const Vec3 line = b.toWorld(0, b.offset);
    const Vec3 at = b.toWorld(0, b.offset + 8000);  // 80 m outside the patrol line, in the sector
    world.setPose(world.worldToCellX(at.x), world.worldToCellZ(at.z), 3000, 3.14159f, 0);
    for (int i = 0; i < 5; ++i) world.update(0.02f);
    const bool active = boats[8].active && boats[8].state == 0 && !boats[0].active;  // Passage far away
    // engine bubbles of a MAAT (FUN_0046d6d0 -> FUN_00520a20): speed +0x154 stays 0 -> a pair every 200 ms at
    // (+-423, -102, -90) of the boat
    int maatPairs = 0;
    for (int i = 0; i < 10; ++i) {
      world.update(0.02f);
      int near = 0;
      for (const Vec3& q : world.debugEffectPositions(100, 250)) {
        const Vec3 d = q - boats[8].pos;
        near += std::sqrt(d.x * d.x + d.z * d.z) < 500;
      }
      maatPairs = near / 2;
    }
    // sonar (FUN_0054d670, colour FUN_0046d6f0): a neutral city's boat is a green 2x2 dot
    auto sonarCount = [&](uint16_t c) {
      world.setView(World::View::Cockpit);
      std::vector<uint16_t> fb(640 * 480, 0);
      world.draw(fb.data());
      int k = 0;
      for (int y = 302; y < 302 + 94; ++y)
        for (int x = 512; x < 512 + 112; ++x) k += fb[size_t(y) * 640 + x] == c;
      return k;
    };
    const int green = sonarCount(0x07E0);
    const int red0 = sonarCount(0xF800);
    world.debugHitPolice(8, 50);  // player hit: attacker flag of Gabriel
    for (int i = 0; i < 10; ++i) world.update(0.02f);
    const bool attack = world.attacker(1) && boats[8].state == 2;
    int ticks = 0, fired = -1, redTorp = -1;
    const int hull0 = pl.ship.hullPercent();
    while (ticks < 1500 && pl.ship.hullPercent() == hull0) {
      world.update(0.02f);
      ++ticks;
      if (fired < 0 && world.torpedoCount() > 0) fired = ticks;
      if (fired > 0 && ticks == fired + 60 && world.torpedoCount() > 0) redTorp = sonarCount(0xF800);  // released
    }
    const bool hit = fired > 0 && pl.ship.hullPercent() > hull0;
    // FUN_004701a0: the player leaves the sector (into the city) -> boat 8 returns (state 3) onto the line, then
    // patrols on from there (state 0)
    const Vec3 inCity = boats[8].toWorld(0, 0);
    world.setPose(world.worldToCellX(inCity.x), world.worldToCellZ(inCity.z), 3000, 0, 0);
    bool saw3 = false;
    int back8 = -1;
    for (int i = 0; i < 8000 && back8 < 0; ++i) {
      world.update(0.02f);
      saw3 = saw3 || boats[8].state == 3;
      if (saw3 && boats[8].state == 0) back8 = i;
    }
    float u8 = 0, v8 = 0;
    boats[8].toLocal(boats[8].pos.x, boats[8].pos.z, u8, v8);
    const bool retOk = saw3 && back8 > 0 && std::fabs(v8 - boats[8].offset) <= 2;
    const long p0 = pl.points;
    const int gate0 = world.debugPoliceGate(boats[9].city), fx0 = world.debugEffectCount();
    world.debugHitPolice(9, 1001);  // Gabriel side 1: destroyed -> neutral +7500, wreck, state 4
    // FUN_00470e30 -> FUN_005349f0(EDX 1): the home gate opens for the new boat; no sprite of its own
    const bool gateOk = gate0 == 0 && world.debugPoliceGate(boats[9].city) == 1 && world.debugEffectCount() == fx0;
    std::printf("police gate: %d -> %d, effects %d -> %d\n", gate0, world.debugPoliceGate(boats[9].city), fx0,
                world.debugEffectCount());
    // FUN_00534540: the wreck breaks into debris that is gone after rand(-1000, 1000) + 10000 ms
    const int pieces = world.debrisCount();
    const bool killed = gateOk && world.policeWrecks() == 1 && pieces > 1 && pl.points == p0 + 7500 &&
                        boats[9].state == 4 && boats[9].damage == 0;
    std::printf("police debris: %d pieces\n", pieces);
    int expelled = 0;
    world.onExpel = [&]() { ++expelled; };
    world.setHomeCity("Gabriel", 2);
    pl.points = 20000;
    world.debugHitPolice(10, 1001);  // home city boat: -15000 and expulsion
    const bool own = expelled == 1 && pl.points == 5000;
    (void)line;
    // FUN_0046db80: start of the line facing +u, 500 cm/s, at the end a 180-degree turn of 10240 ms through
    // (a.z, -a.x) of the old direction (side 0: +u = +x -> turning through -z)
    PoliceBoat pb = boats[8];
    pb.stateStartMs = 0; pb.s0 = 0; pb.atEnd = true; pb.flag = 1; pb.cur[0] = pb.plus[0]; pb.cur[1] = pb.plus[1];
    int dd[2];
    const int sMid = Police::patrolAt(pb, pb.legMs / 2.0, dd);
    const bool midOk = std::abs(sMid - pb.lenI / 2) <= 1 && dd[0] == 1024;
    const int sEnd = Police::patrolAt(pb, pb.legMs + 5120.0, dd);
    const bool turnOk = sEnd == pb.lenI && dd[1] < -1000;
    // FUN_004705a0: the new boat (boat 9) waits 2 s at the first docking point, goes out, climbs, flies to the line
    // and sinks onto it, then patrols again
    const Vec3 h9{float(boats[9].home[0]), 0, float(boats[9].home[2])};
    world.update(0.02f);
    const bool atHome = std::fabs(boats[9].pos.x - h9.x) < 1 && std::fabs(boats[9].pos.z - h9.z) < 1;
    int back9 = -1;
    bool gateClosing = false;  // FUN_00534aa0: the gate, fully open, closes at once (3) and is shut again (0)
    for (int i = 0; i < 8000 && back9 < 0; ++i) {
      world.update(0.02f);
      gateClosing = gateClosing || world.debugPoliceGate(boats[9].city) == 3;
      if (boats[9].state == 0) back9 = i;
    }
    const bool gateCycle = gateClosing && world.debugPoliceGate(boats[9].city) == 0;
    float u9 = 0, v9 = 0;
    boats[9].toLocal(boats[9].pos.x, boats[9].pos.z, u9, v9);
    const bool newOk = atHome && back9 > 0 && std::fabs(v9 - boats[9].offset) <= 2;
    policeOk = CK(count) && CK(active) && CK(maatPairs >= 1) && CK(maatPairs <= 2) && CK(attack) && CK(hit) && CK(killed) && CK(own) && CK(midOk) && CK(turnOk) && CK(newOk) && CK(retOk) && CK(green >= 4) && CK(redTorp > red0) && CK(gateCycle);
    std::printf("police: %zu boats active %d attack %d fired at %d hull %d -> %d (tick %d) killed %d own %d, patrol "
                "mid %d turn %d, new boat home %d back on the line after %d ticks (v %.0f / %.0f), return %d, sonar %d, "
                "torpedo red %d -> %d\n",
                boats.size(), active, attack, fired, hull0, pl.ship.hullPercent(), ticks, killed, own, midOk, turnOk,
                atHome, back9, v9, boats[9].offset, retOk, green, red0, redTorp);
  }
  // Text button look (FUN_0055e0a0): background darkened by 4 * effect, 3D frame (light top/left, dark bottom/right,
  // swapped while pressed), no hover highlight
  if (section({"button"})) {
    Ui ui(*vfs);
    DialogView v;
    Widget b;
    b.tag = 'd';
    b.id = 7;
    b.x = 100, b.y = 100, b.w = 120, b.h = 30;
    b.fields = {1, 1, 2, 10, 16, 252, 220, 0, 0, 0, 13, 0, 0};
    b.texts = {"Ok"};
    b.color = {16, 252, 220};
    b.fontHeight = 13;
    v.dlg.widgets.push_back(b);
    const std::vector<uint16_t> bg(size_t(kScreenW) * kScreenH, uint16_t((25 << 11) | (50 << 5) | 25));  // (200,200,200)
    v.externalBackground = &bg;
    Framebuffer fb;
    ui.drawDialog(fb, v, 150, 115, 0);  // mouse over the button: no highlight
    auto px = [&](int x, int y) { return fb.px[size_t(y) * kScreenW + x]; };
    const uint16_t light = 0xFFFF, shade = uint16_t((16 << 11) | (32 << 5) | 16);
    const uint16_t darkened = uint16_t((20 << 11) | (40 << 5) | 20);  // 200 - 40 = 160
    const bool up = px(100, 100) == light && px(101, 101) == light && px(219, 129) == shade && px(218, 128) == shade &&
                    px(105, 125) == darkened && px(99, 99) == bg[0];
    v.pressed = 7;
    ui.drawDialog(fb, v, 0, 0, 0);
    const bool down = px(100, 100) == shade && px(219, 129) == light;
    // Hit order (FUN_00434760 -> FUN_0055c0d0): file order, a preceding non-clickable element swallows the click
    Widget lab;
    lab.tag = 'g';
    lab.id = 8;
    lab.x = 90, lab.y = 90, lab.w = 30, lab.h = 20;
    lab.texts = {"x"};
    DialogView v2 = v;
    v2.pressed = -1;
    v2.dlg.widgets.insert(v2.dlg.widgets.begin(), lab);
    const bool hitOk = ui.hitTest(v2, 105, 105) == -1 && ui.hitTest(v2, 150, 115) == 7 && ui.hitTest(v, 105, 105) == 7;
    v2.hidden.insert(8);
    const bool hitHidden = ui.hitTest(v2, 105, 105) == 7;
    std::printf("hit order: %d/%d\n", hitOk, hitHidden);
    buttonOk = CK(up) && CK(down) && CK(hitOk) && CK(hitHidden);
    std::printf("text button: frame/darkening %d pressed %d (%04x %04x %04x)\n", up, down, px(100, 100), px(219, 129),
                px(105, 125));
  }
  // Loading screen (State_Intro FUN_00474b00 / FUN_00471550): frame (49,399) 542x22 white, bar fill (16,252,200) from
  // (50,400), full after the intro time, then the code name dialog
  if (section({"intro"})) {
    FrontEnd fe(*vfs);
    Framebuffer fb;
    fe.draw(fb);
    auto px = [&](int x, int y) { return fb.px[size_t(y) * kScreenW + x]; };
    const uint16_t green = uint16_t((16 >> 3) << 11 | (252 >> 2) << 5 | (200 >> 3));
    const bool frame = px(49, 399) == 0xFFFF && px(590, 420) == 0xFFFF && px(51, 410) != green;
    // FUN_00474b00 steps 5,3,3,3,3, terrain 15 + 3 * 12 textures + 5 + 5 + 176 city objects, 2 = 256 of 300 ->
    // 540 * 256 / 300 = 460 px; (1, 0) only redraws
    bool preloaded = false;
    fe.preloadWorld = [&] { preloaded = true; };
    fe.update(0);
    fe.draw(fb);
    const bool first = px(50, 410) == green && px(58, 410) == green && px(59, 410) != green;  // 540 * 5 / 300 = 9
    for (int i = 0; i < 4; ++i) fe.update(0);
    fe.draw(fb);
    const bool five = px(79, 410) == green && px(80, 410) != green && !preloaded;  // 17 -> 30 px
    for (int i = 0; i < 2; ++i) fe.update(0);
    fe.draw(fb);
    const bool filled = px(51, 401) == green && px(509, 410) == green && px(510, 410) != green &&
                        px(590, 410) == 0xFFFF && preloaded && fe.state() == FrontEnd::State::Intro;
    fe.update(0);
    introOk = CK(frame) && CK(first) && CK(five) && CK(filled) && CK(fe.state() == FrontEnd::State::CodeName);
    std::printf("loading screen: frame %d filled %d next %d\n", frame, filled, int(fe.state()));
  }
  // New agent (FUN_004b61b0 credits 15000, FUN_00476db0 after the city choice (n * 5 + 20) * 1000 = 20000 offline)
  if (section({"intro"})) {
    FrontEnd fe(*vfs);
    const int init = fe.player.credits;
    fe.jumpTo(FrontEnd::State::SelectCity);
    auto clickId = [&](int id) {
      for (int y = 0; y < 480; y += 3)
        for (int x = 0; x < 640; x += 3)
          if (fe.debugHitAt(x, y) == id) { fe.click(x, y); return true; }
      return false;
    };
    const bool chose = clickId(2) && clickId(6);
    const bool capital = init == 15000 && chose && fe.player.credits == 20000 && fe.homeCity == 2;
    std::printf("new agent: credits %d -> %d (city %d)\n", init, fe.player.credits, fe.homeCity);
    introOk = CK(introOk) && CK(capital);
  }
  if (section({"dock"})) {  // gate normals (FUN_00420630: cross product of the first facet points): how many point into the building
    TestWorld world(*vfs);
    int gc = 0, gf = 0;
    world.debugGateNormals(gc, gf);
    std::printf("gate normals: %d gates, %d pointing inwards\n", gc, gf);
    // six cities (FUN_00474b00): 21 gates in the four player cities + 5 in PIRATE / PIRATE2; names with '_' -> ' '
    const bool six = world.cityCount() == 6 && world.city(4).name == "Pirate City" &&
                     world.city(5).name == "Pirate City" && world.city(4).cellX == 782 && world.city(5).cellZ == 919 &&
                     world.city(0).name == "Gabriel";
    std::printf("cities: %d, pirates '%s' '%s'\n", world.cityCount(),
                world.cityCount() > 5 ? world.city(4).name.c_str() : "",
                world.cityCount() > 5 ? world.city(5).name.c_str() : "");
    const int noGate = world.debugDocksWithoutGate();  // every docking point has its gate facet (fallback unused)
    dockOk = CK(dockOk) && CK(six) && CK(gc == 26) && CK(gf == 0) && CK(noGate == 0);
  }
  // Tag 0x88 collision boxes (Ob_ParseGeometry case -0x78): 67 models with 456 boxes; gor1 has 7. A point inside the
  // model box but outside every list box is free (FUN_004b0fd0)
  if (section({"obBoxes"})) {
    int models = 0, boxes = 0, empty = 0, noColour = 0, gouraud = 0;
    for (const auto& n : names) {
      const std::string up = Vfs::normalize(n);
      if (up.size() < 4 || up.substr(up.size() - 4) != ".OB$") continue;
      auto d = vfs->read(n);
      auto m = d ? parseObject(*d) : std::nullopt;
      if (m)  // tag 0x1E without colour byte (A197) and Gouraud facets (needs block tag 0x34, none in the data)
        for (const ObFacet& f : m->facets) { noColour += f.texture < 0 && !f.hasColor; gouraud += f.gouraud; }
      if (!m || m->boxes.empty()) continue;
      ++models;
      boxes += int(m->boxes.size());
      for (const ObBox& b : m->boxes) empty += b.pointIdx.empty() || b.minX > b.maxX;
    }
    const auto g = loadObject(*vfs, "object\\gabriel\\1\\gor1.ob");
    bool gor1 = false, freeInModel = false;
    if (g && g->boxes.size() == 7) {
      const ObBox& b = g->boxes[0];
      gor1 = b.minX == -3935 && b.maxX == 3884 && b.minY == -2539 && b.maxY == -1969 && b.minZ == -3724 && b.maxZ == 6461;
      freeInModel = !g->inBoxList(0, g->maxY, 0) && g->inBoxList(0, -2000, 0);
    }
    std::printf("obBoxes: %d models, %d boxes (%d empty), gor1 %zu boxes\n", models, boxes, empty, g ? g->boxes.size() : 0);
    std::printf("facets without colour byte %d, Gouraud facets %d\n", noColour, gouraud);
    obBoxesOk = CK(noColour == 592) && CK(gouraud == 0) && CK(models == 67) && CK(boxes == 456) && CK(empty == 0) && CK(gor1) && CK(freeInModel);
  }
  // FUN_00493b50 (16-bit): TRN\HICOLOR textures fully and OBJECT* textures (non-zero pixels, not EXPL/CLOUD/BLOOD/
  // BUBBLES/\LIGHTS\/ICO) brightened by 0x3C per 8-bit channel at load (A200)
  if (section({"texBright"})) {
    TestWorld world(*vfs);
    auto raw = [&](const std::string& n) { auto d = vfs->read(n); return d ? decodeImage(n, *d) : std::nullopt; };
    auto up = [](uint16_t v) {
      const int r = std::min(0xFF, int((v >> 8) & 0xF8) + 0x3C), g = std::min(0xFF, int((v >> 3) & 0xFC) + 0x3C),
                b = std::min(0xFF, int((v & 31) << 3) + 0x3C);
      return uint16_t((r & 0xF8) << 8 | (g & 0xFC) << 3 | b >> 3);
    };
    const auto beton = raw("TRN\\HICOLOR\\BETON.CLZ"), shod = raw("OBJECT\\GABRIEL\\0\\SHOD.CLZ"),
               expl = raw("OBJECT\\EXPL\\XEXPL009.CLZ");
    const Image* g = world.debugGroundTexture(10);
    const Image* o = world.debugTexture("object\\gabriel\\0\\", "shod");
    const Image* e = world.debugTexture("object\\expl\\", "xexpl009");
    const bool ground = beton && g && g->pixels16.size() == beton->pixels16.size() && g->pixels16[5] == up(beton->pixels16[5]);
    const bool object = shod && o && o->pixels16.size() == shod->pixels16.size() && o->pixels16[7] == (shod->pixels16[7] ? up(shod->pixels16[7]) : 0);
    const bool kept = expl && e && e->pixels16 == expl->pixels16;
    std::printf("texBright: ground %d object %d expl unchanged %d\n", ground, object, kept);
    texBrightOk = CK(ground) && CK(object) && CK(kept);
  }
  // Every gate of every city (FUN_00420e20 for each object with a Docking list, whatever its flag; gate k = k-th
  // element of the head-inserted StoreFacet list): start 40 m in front facing the gate, one short burst of thrust,
  // no collision on the way (tag 0x88 boxes), docking reaches this gate and finishes
  // fingerprint of the dock run (--verbose): every city gate as in dockAll; per tick of the glide the pose (position,
  // angles in 1/10000 rad), the gate states, then the pose after undocking
  // fingerprint of the police on the world side (--verbose): 400 pseudo-random events - server states, attacks,
  // returns, wrecks, escorts, the server's shots, hits by the player, explosions - offline and online, with world
  // ticks; per event all boats (state, active, remote, pose), the outgoing messages, escorts, wrecks and points
  if (section({"policeTrack"})) {
    FrontEnd fe(*vfs);
    fe.newPlayer();
    TestWorld world(*vfs);
    world.setCargo(&fe.player.cargo);
    world.setPlayer(&fe.player);
    world.setShip(&fe.player.ship);
    world.setShipClass(fe.player.shipClass);
    world.setOwnStation(4);
    world.setHomeCity("Gabriel", 2);
    uint64_t h = 1469598103934665603ull;
    auto mix = [&](int64_t x) { h = (h ^ uint64_t(x)) * 1099511628211ull; };
    auto mixv = [&](const Vec3& v) { mix(int64_t(v.x * 16)); mix(int64_t(v.y * 16)); mix(int64_t(v.z * 16)); };
    uint32_t r = 11;
    auto rnd = [&](int n) { r = r * 1103515245u + 12345u; return int((r >> 16) % uint32_t(n)); };
    int msgs = 0, escorts = 0;
    const int nBoats = int(world.police().boats().size());
    for (int e = 0; e < 400 && nBoats >= 32; ++e) {
      const int city = 1 + rnd(4), boat = rnd(8), op = rnd(10);
      const PoliceBoat& b = world.police().boats()[size_t((city - 1) * 8 + boat)];
      const Vec3 at = b.pos + Vec3{float(rnd(4000) - 2000), float(rnd(400) - 200), float(rnd(4000) - 2000)};
      const Vec3 dir{std::sin(float(rnd(628)) / 100), 0, std::cos(float(rnd(628)) / 100)};
      if (e == 200) world.setNetRefineries(true);
      if (op == 0)
        world.applyPoliceState(0, city, boat, rnd(5), uint16_t(rnd(3) == 0 ? 4 : rnd(8)), at, dir, rnd(3000));
      else if (op == 1) world.applyPoliceState(1, city, boat, 0, uint16_t(rnd(8)), at, dir, rnd(3000));
      else if (op == 2) world.applyPoliceState(2, city, boat, 0, uint16_t(rnd(8)), at, dir, rnd(3000));
      else if (op == 3) world.policeDestroyed(city, boat, rnd(3000));
      else if (op == 4) world.policeEscort(uint16_t(rnd(8)), city, boat, at, dir, rnd(8000));
      else if (op == 5) world.policeFire(city, boat, at, dir);
      else if (op == 6) world.debugHitPolice((city - 1) * 8 + boat, rnd(1200));
      else if (op == 7) world.setSubWorldPose(b.pos.x + 3000, b.pos.y, b.pos.z, 0);
      for (int t = 0, n = rnd(30); t < n; ++t) world.update(0.02f);
      for (const PoliceBoat& q : world.police().boats()) {
        mix(q.state); mix(q.active); mix(q.remote); mix(q.damage); mixv(q.pos); mixv(q.dir);
      }
      for (const auto& m : world.takePoliceNet()) {
        ++msgs;
        mix(m.kind); mix(m.city); mix(m.boat); mix(m.mask); mix(m.damage); mixv(m.pos);
      }
      for (const auto& es : world.policeEscorts()) {
        ++escorts;
        mix(es.city);
        mix(es.boat);
        mixv(es.pos);
      }
      mix(world.policeWrecks());
      mix(fe.player.points);
      for (int c = 0; c < 4; ++c) mix(world.attacker(c));
    }
    std::printf("policeTrack: %d boats, %d messages, %d escorts, %d wrecks, %016llx\n", nBoats, msgs, escorts,
                world.policeWrecks(), (unsigned long long)h);
    policeTrackOk = CK(nBoats == 32) && CK(msgs > 10) && CK(world.policeWrecks() > 0);
  }
  // fingerprint of the refineries on the world side (--verbose): 300 pseudo-random events - unit levels with ages
  // (level checks, sale questions with Y / N / timeout), repairs offline and online, attacks, wall time and ticks; per
  // event the question, messages, lifts (raised, height), outgoing messages and the attack times in the city news
  if (section({"refineryTrack"})) {
    TestWorld world(*vfs);
    // the wall clock moves only with the events (no second boundary of the real one)
    world.debugFreezeWall(1798000000);
    Player pl;
    pl.ship.load(*vfs);
    world.setCargo(&pl.cargo);
    world.setPlayer(&pl);
    world.setShip(&pl.ship);
    uint64_t h = 1469598103934665603ull;
    auto mix = [&](int64_t x) { h = (h ^ uint64_t(x)) * 1099511628211ull; };
    auto mixs = [&](const std::string& m) { for (const char c : m) mix(c); mix(-1); };
    uint32_t r = 5;
    auto rnd = [&](int n) { r = r * 1103515245u + 12345u; return int((r >> 16) % uint32_t(n)); };
    auto& refs = world.refineries().refineries;
    const int n = int(refs.size());
    int asked = 0, sold = 0, msgs = 0;
    for (int e = 0; e < 300 && n > 0; ++e) {
      const int k = rnd(n), op = rnd(9);
      Refinery& rf = refs[size_t(k)];
      if (e == 150) world.setNetRefineries(true);
      if (op == 0 || op == 1) {  // units with ages: up to five levels, the next one ready soon
        int home = 1 + rnd(4);
        rf.ownerMask |= 1 << (home - 1);
        if (rnd(2)) world.setHomeCity("", home);
        rf.state = rnd(3) == 0 ? 0 : 1;
        const long long now = world.wallS();
        int lv = 0;
        const int top = 1 + rnd(6);
        for (auto& p : rf.places)
          if (!p.torpedo) {
            p.level = ++lv <= top ? lv : 0;
            p.placedS = lv < top ? now - 100000 : now - 5400 + rnd(4);
            p.damage = rnd(3) == 0 ? rnd(200) : 0;
          }
        world.noteRefineryLevel(k);
      } else if (op == 2) {
        if (world.sellQuestionOpen()) {
          const int a = world.answerSellQuestion(rnd(2) == 0);
          sold += a >= 0;
          mix(a);
        }
      } else if (op == 3) {
        world.repairTower(k, rnd(4));
      } else if (op == 4) {
        world.repairUnit(k, 1 + rnd(5));
      } else if (op == 5) {
        world.refineryAttacked(k);
      } else if (op == 6) {
        world.debugAdvanceWall(1 + rnd(3));
      }
      for (int t = 0, m = rnd(60); t < m; ++t) world.update(0.02f);
      asked += world.sellQuestionOpen();
      mix(world.sellQuestionOpen());
      if (const std::string m = world.popMessage(); !m.empty()) {
        ++msgs;
        mixs(m);
        mix(world.messageMs());
      }
      for (int i = 0; i < n; ++i) {
        mix(world.refineryRaised(i));
        mix(int64_t(world.refineryMainY(i) * 16));
      }
      for (const auto& q : world.takeRefineryNet()) {
        mix(q.kind);
        mix(q.refinery);
        mix(q.place);
        mix(q.level);
        mix(q.damage);
      }
      for (const auto& p : rf.places) mix(p.damage);
      for (int c = 1; c <= 4; ++c) {
        const Radio::News nw = world.cityNewsFor(c);
        for (const auto& l : nw.lines) mixs(l);
        mix(nw.newestAttackMs);
      }
    }
    std::printf("refineryTrack: %d refineries, %d open, %d sold, %d messages, %016llx\n", n, asked, sold, msgs,
                (unsigned long long)h);
    refineryTrackOk = CK(n > 0) && CK(asked > 0) && CK(msgs > 0);
  }
  // fingerprint of the animal square index (--verbose): the SARAC at 300 pseudo-random places, offline then online,
  // with ticks; per place the animals near (count for three radii, radius of each type) and the outgoing animal
  // messages (the square question 0x37 and whatever the attackers send)
  if (section({"animalTrack"})) {
    TestWorld world(*vfs);
    Player pl;
    pl.ship.load(*vfs);
    world.setCargo(&pl.cargo);
    world.setPlayer(&pl);
    world.setShip(&pl.ship);
    uint64_t h = 1469598103934665603ull;
    auto mix = [&](int64_t x) { h = (h ^ uint64_t(x)) * 1099511628211ull; };
    uint32_t r = 9;
    auto rnd = [&](int n) { r = r * 1103515245u + 12345u; return int((r >> 16) % uint32_t(n)); };
    const auto& d = world.animalData();
    int msgs = 0, near = 0;
    for (int e = 0; e < 300 && !d.animals().empty(); ++e) {
      if (e == 150) world.setNetRefineries(true);
      const Animal& an = d.animals()[size_t(rnd(int(d.animals().size())))];
      const float x = an.cx + float(rnd(60000) - 30000), z = an.cz + float(rnd(60000) - 30000);
      world.setPose(world.worldToCellX(x), world.worldToCellZ(z), 500 + rnd(3000), float(rnd(360)), 0);
      for (int t = 0, n = 1 + rnd(5); t < n; ++t) world.update(0.02f);
      for (const float rad : {5000.0f, 25000.0f, 140000.0f}) {
        const int c = world.animalsNearCount(rad);
        near += c;
        mix(c);
      }
      for (const auto& message : world.takeAnimalNet()) {
        ++msgs;
        mix(int64_t(message.kind));
        mix(message.animal);
        mix(message.value);
      }
    }
    for (int i = 0; i < int(d.animals().size()); i += 7) mix(int64_t(world.debugAnimalRadius(i) * 16));
    std::printf("animalTrack: %zu animals, %d near, %d messages, %016llx\n", d.animals().size(), near, msgs,
                (unsigned long long)h);
    animalTrackOk = CK(!d.animals().empty()) && CK(near > 0) && CK(msgs > 0);
  }
  // fingerprint of the outposts' energy guns (--verbose): 240 pseudo-random events - control boxes of random cities on
  // the platforms of a random outpost, direct hits that set the attack flags, the SARAC near or far (also beyond the
  // 90000 cm of the guns and the 50000 cm of a shot, on either side of the building), foreign SARACs with gun flags,
  // positions and velocities; per tick the lasers (place, direction, way, seen only), the guns' clocks and round
  // robin, the hull
  if (section({"laserTrack"})) {
    TestWorld world(*vfs);
    world.debugFreezeWall(1798000000);
    Player pl;
    pl.ship.load(*vfs);
    world.setCargo(&pl.cargo);
    world.setPlayer(&pl);
    world.setShip(&pl.ship);
    world.setHomeCity("Gabriel", 2);
    uint64_t h = 1469598103934665603ull;
    auto mix = [&](int64_t x) { h = (h ^ uint64_t(x)) * 1099511628211ull; };
    auto mixv = [&](const Vec3& v) { mix(int64_t(v.x * 16)); mix(int64_t(v.y * 16)); mix(int64_t(v.z * 16)); };
    uint32_t r = 17;
    auto rnd = [&](int n) { r = r * 1103515245u + 12345u; return int((r >> 16) % uint32_t(n)); };
    const int n = int(world.outposts().size());
    int shots = 0, seen = 0, own = 0, hits = 0, most = 0, ticks = 0;
    std::vector<RemoteSubs::View> proxies;
    int oi = 0;
    for (int e = 0; e < 240 && n > 0; ++e) {
      if (e % 30 == 0) {  // another outpost with new boxes, sometimes attacked
        oi = rnd(n);
        for (OutpostPart& p : world.outpostsMutable()[size_t(oi)].platforms) p.box = rnd(5);
        if (rnd(2) && !world.outposts()[size_t(oi)].platforms.empty()) world.debugHitOutpostPlatform(oi, 0, 1);
      }
      const Outpost& o = world.outposts()[size_t(oi)];
      const int op = rnd(4);
      const float range = op == 0 ? 120000.0f : op == 1 ? 60000.0f : 30000.0f;
      if (op != 3) {
        const float x = float(o.building.x) + (float(rnd(2000)) / 1000 - 1) * range;
        const float z = float(o.building.z) + (float(rnd(2000)) / 1000 - 1) * range;
        world.setPose(world.worldToCellX(x), world.worldToCellZ(z), 300 + rnd(3000), float(rnd(360)), 0);
      } else {  // foreign SARACs near the guns
        proxies.clear();
        for (int k = 0, m = rnd(4); k < m; ++k) {
          RemoteSubs::View pv;
          pv.station = uint16_t(1 + rnd(9));
          pv.fresh = rnd(5) != 0;
          pv.guns = uint8_t(rnd(16));
          pv.pos = Vec3{float(o.building.x + rnd(60000) - 30000), world.subPos().y + float(rnd(2000) - 1000),
                        float(o.building.z + rnd(60000) - 30000)};
          pv.vel = Vec3{float(rnd(2000) - 1000), float(rnd(200) - 100), float(rnd(2000) - 1000)};
          proxies.push_back(pv);
        }
      }
      for (int t = 0, m = 1 + rnd(120); t < m; ++t) {
        world.setRemoteSubs(proxies);
        const int before = int(world.debugLaserList().size()), hull0 = pl.ship.hullPercent();
        world.update(0.02f);
        hits += pl.ship.hullPercent() != hull0;
        for (int sl = 0; sl < int(pl.ship.slots().size()); ++sl) {  // the raw damage of every device and armour
          if (const auto* dv = pl.ship.device(sl)) mix(dv->damage);
          if (const auto* ar = pl.ship.armor(sl)) mix(ar->damage);
        }
        ++ticks;
        const auto& ls = world.debugLaserList();
        shots += std::max(0, int(ls.size()) - before);
        most = std::max(most, int(ls.size()));
        mix(int64_t(ls.size()));
        for (const auto& l : ls) { mixv(l.pos); mixv(l.dir); mix(int64_t(l.travelled * 16)); mix(l.visual); seen += l.visual; own += !l.visual; }
        mix(pl.ship.hullPercent());
      }
      for (const Outpost& q : world.outposts()) {
        mix(q.gunsActive);
        for (const OutpostPart& g : q.guns) { mix(int64_t(g.lastShotMs)); mix(int64_t(g.remoteShotMs)); mix(g.remoteLast); }
      }
      mix(world.attackedCities());
      pl.ship.repairAll();
    }
    std::printf("laserTrack: %d outposts, %d ticks, %d shots, at most %d, %d own / %d seen-only laser ticks, %d hits, "
                "%016llx\n", n, ticks, shots, most, own, seen, hits, (unsigned long long)h);
    laserTrackOk = CK(n > 0) && CK(shots > 20) && CK(own > 0) && CK(seen > 0) && CK(hits > 0);
  }
  // fingerprint of the bleeding animals (--verbose): 150 events - bleeds at animals near the SARAC (hit points around
  // the body, delays 0..3000 ms), foreign bleeds, a kill now and then, moving away, jumps to the end; per tick the number of bleeds and every blood
  // sprite with its place
  // an armed depth charge goes off only within mine radius + 1999 of the SARAC (FUN_00522a90), even where the gap to
  // the SARAC's box is below 2000 (game/mine_sim.h mineReach)
  if (section({"depthChargeReach"})) {
    TestWorld world(*vfs);
    const Vec3 s0 = world.subPos();
    world.setSubWorldPose(std::round(s0.x), std::round(s0.y), std::round(s0.z), 0);
    const Vec3 me = world.subPos();
    const int r = world.debugMineRadius();
    const Vec3 fwd{0, 0, 1};
    const Vec3 in = me + fwd * float(r + 1999), out = me + fwd * float(r + 2000);
    const int gapIn = world.debugSubMineGap(in), gapOut = world.debugSubMineGap(out);
    world.debugClearMines();
    world.debugArmedDepthCharge(out, 0);
    const bool spared = CK(world.debugMineCount() == 1);
    world.debugClearMines();
    world.debugArmedDepthCharge(in, 0);
    const bool hit = CK(world.debugMineCount() == 0);
    std::printf("depthChargeReach: mine radius %d, gaps %d / %d\n", r, gapIn, gapOut);
    depthChargeReachOk = CK(r > 0) && CK(gapIn >= 0 && gapIn < 2000) && CK(gapOut >= 0 && gapOut < 2000) && spared && hit;
  }
  if (section({"bleedTrack"})) {
    TestWorld world(*vfs);
    world.debugFreezeWall(1798000000);
    const auto& d = world.animalData();
    uint64_t h = 1469598103934665603ull;
    auto mix = [&](int64_t x) { h = (h ^ uint64_t(x)) * 1099511628211ull; };
    uint32_t r = 23;
    auto rnd = [&](int n) { r = r * 1103515245u + 12345u; return int((r >> 16) % uint32_t(n)); };
    int started = 0, maxBleeds = 0, bloodTicks = 0, target = -1;
    for (int e = 0; e < 150 && !d.animals().empty(); ++e) {
      const int op = rnd(6);
      Vec3 a;
      if (op == 0 || target < 0) {  // next animal (alive): the SARAC 6000 cm beside it
        for (int k = 0; k < 20; ++k) {
          const int c = rnd(int(d.animals().size()));
          if (!d.animals()[size_t(c)].dead && world.animalPos(c, a)) {
            target = c;
            break;
          }
        }
        if (target >= 0 && world.animalPos(target, a)) world.setSubWorldPose(a.x + 6000, a.y, a.z, 0);
      } else if (op <= 3 && world.animalPos(target, a)) {
        const Vec3 at = a + Vec3{float(rnd(4000) - 2000), float(rnd(1000) - 500), float(rnd(4000) - 2000)};
        world.debugStartBleed(target, rnd(4) * 1000, at);
        ++started;
      } else if (op == 4 && rnd(4) == 0) {
        world.debugHitAnimal(target, 100000, a);  // kills every animal; amount * 10000 stays within int
      } else if (op == 4 && world.animalPos(target, a)) {  // a foreign station's bleed (0x35): from now, at point 0
        world.applyAnimalEvent(AnimalEventKind::Bleed, target, 7, 0, 0);
        ++started;
      } else if (op == 5 && rnd(3) == 0) {
        world.setSubWorldPose(a.x + 40000, a.y, a.z, 0);  // out of the 25000-cm reach
      } else if (op == 5 && rnd(2) == 0) {
        world.debugAdvanceClock(899000.0 + rnd(3) * 1000.0);  // just before / at / after the 900000-ms end
      }
      for (int t = 0, n = 20 + rnd(150); t < n; ++t) {
        world.update(0.02f);
        maxBleeds = std::max(maxBleeds, world.debugBleeds());
        mix(world.debugBleeds());
        int blood = 0;
        for (const auto& ef : world.debugEffects())
          if (ef.op == 2 && ef.frameMs == 200) {
            ++blood;
            mix(ef.size); mix(int64_t(ef.y * 16));
          }
        bloodTicks += blood > 0;
        for (const auto& ef : world.debugEffects())
          if (ef.op == 2 && ef.frameMs == 200)
            for (const Vec3& q : world.debugEffectPositions(ef.size, 200)) {
              mix(int64_t(q.x * 16));
              mix(int64_t(q.z * 16));
            }
      }
    }
    std::printf("bleedTrack: %d started, max %d at once, %d ticks with blood, %016llx\n", started, maxBleeds, bloodTicks,
                (unsigned long long)h);
    // A322: a foreign bleed with a point outside the model's list is dropped, one that got in anyway ends at the next
    // tick (the original reads past the list); a fresh world with only these bleeds
    bool badPoint = false;
    {
      TestWorld w2(*vfs);
      const auto& d2 = w2.animalData();
      int alive = -1;
      Vec3 q;
      for (int k = 0; k < int(d2.animals().size()) && alive < 0; ++k)
        if (!d2.animals()[size_t(k)].dead && w2.animalPos(k, q)) alive = k;
      if (alive >= 0) {
        w2.setSubWorldPose(q.x + 6000, q.y, q.z, 0);
        w2.update(0.02f);
        w2.applyAnimalEvent(AnimalEventKind::Bleed, alive, 7, 60000, 0);
        w2.applyAnimalEvent(AnimalEventKind::Bleed, alive, 7, -1, 0);
        const int net = w2.debugBleeds();
        w2.debugAddBleed(alive, 60000);
        w2.debugAddBleed(alive, -1);
        w2.debugAddBleed(alive, 0);  // a valid one stays
        const int stored = w2.debugBleeds();
        w2.update(0.02f);
        badPoint = CK(net == 0) && CK(stored == 3) && CK(w2.debugBleeds() == 1);
      }
    }
    bleedTrackOk = CK(started > 30) && CK(maxBleeds >= 2) && CK(bloodTicks > 100) && badPoint;
  }
  // fingerprint of smoke and sparks (--verbose): 200 pseudo-random events - the sonic emitter near animals, police
  // boats and a transport ship (smoke of the own SARAC and of every object in reach), the effects of a foreign SARAC's
  // emitter (smoke around it) and anti-artefact weapon (sparks while the own SARAC is in reach), inside and outside
  // views; per tick the clocks, the smoking objects and every sprite
  if (section({"smokeTrack"})) {
    FrontEnd fe(*vfs);
    fe.newPlayer();
    fe.installStartTanks();
    const Catalog& cat = fe.catalog();
    Player& p = fe.player;
    std::fill(p.cargo.begin(), p.cargo.end(), -1);
    p.cargoAnchor.clear(); p.cargoFill.clear(); p.cargoState.clear(); p.cargoAmmo.clear(); p.cargoPacked.clear();
    p.cargoUpgrades.clear();
    bool placed = false;
    for (const auto& it : cat.items)
      if (it.keyword == "SONIC_RESONATOR") placed = cargo::place(p, it, -1, 2) && weapons::select(p, cat, 1);
    TestWorld world(*vfs);
    world.debugFreezeWall(1798000000);
    world.setCargo(&p.cargo);
    world.setPlayer(&p);
    world.setShip(&p.ship);
    world.setHomeCity("Gabriel", 2);
    int ri = -1;
    for (int i = 0; i < int(world.refineries().refineries.size()) && ri < 0; ++i)
      for (const RefineryPlace& rp : world.refineries().refineries[size_t(i)].places)
        if (rp.torpedo) ri = i;
    uint64_t h = 1469598103934665603ull;
    auto mix = [&](int64_t x) { h = (h ^ uint64_t(x)) * 1099511628211ull; };
    auto mixv = [&](const Vec3& v) { mix(int64_t(v.x * 16)); mix(int64_t(v.y * 16)); mix(int64_t(v.z * 16)); };
    uint32_t r = 19;
    auto rnd = [&](int n) { r = r * 1103515245u + 12345u; return int((r >> 16) % uint32_t(n)); };
    const auto& d = world.animalData();
    const auto& boats = world.police().boats();
    const World::View views[4] = {World::View::Cockpit, World::View::External, World::View::Forward, World::View::Photo};
    int smokeTicks = 0, sparkTicks = 0, smokerTicks = 0, puffs = 0;
    for (int e = 0; e < 200 && placed && ri >= 0 && !d.animals().empty() && boats.size() >= 32; ++e) {
      if (world.transportsActive() == 0 && e % 25 == 0 && world.startTransport(ri, "Gabriel"))
        world.debugRunTransports(700);
      for (int sl = 0; sl < int(p.ship.slots().size()); ++sl)  // power for the emitter
        if (ShipSystems::Tank* t = p.ship.tank(sl); t && t->kind == 1) t->fill = t->max;
      const int op = rnd(8);
      const Vec3 off{float(rnd(6000) - 3000), float(rnd(1000) - 500), float(rnd(6000) - 3000)};
      if (op == 0) {
        const Vec3 b = boats[size_t(rnd(32))].pos + off;
        world.setSubWorldPose(b.x, b.y, b.z, float(rnd(628)) / 100);
        for (int t = 0; t < 5; ++t) world.update(0.02f);  // the boats near become active
      } else if (op == 1) {
        Vec3 a;
        if (world.animalPos(rnd(int(d.animals().size())), a))
          world.setSubWorldPose(a.x + off.x, a.y + off.y, a.z + off.z, 0);
      } else if (op == 2 && world.transportsActive() > 0) {
        const Vec3 t = world.transportPos(0) + off;
        world.setSubWorldPose(t.x, t.y, t.z, float(rnd(628)) / 100);
      } else if (op == 3 || op == 4) {
        mix(world.fireEmitter());
      } else if (op == 5 || op == 6) {  // a foreign SARAC's emitter (1) or anti-artefact weapon (2)
        RemoteSubs::View pv;
        pv.station = 7;
        pv.fresh = true;
        pv.pos = world.subPos() + off * 2.0f;
        world.setRemoteSubs({pv});
        world.applyWeaponEffect(op == 5 ? 1 : 2, 7, 2000 + rnd(20000));
      } else {
        world.setView(views[rnd(4)]);
      }
      for (int t = 0, n = rnd(80); t < n; ++t) {
        const size_t fx0 = world.debugEffects().size();
        world.update(0.02f);
        smokeTicks += world.smokeMs() > 0;
        sparkTicks += world.debugSparkMs() > 0;
        smokerTicks += world.debugSmokers();
        puffs += int(world.debugEffects().size()) > int(fx0);
        mix(world.smokeMs());
        mix(world.debugSparkMs());
        mix(world.debugSmokers());
        for (const auto& ef : world.debugEffects()) {
          mix(ef.emit);
          mix(ef.op);
          mix(ef.size);
          mix(ef.frameMs);
          mix(int64_t(ef.y * 16));
        }
        for (const auto& ef : world.debugEffects())  // the place of every sprite (by its size and frame time)
          for (const Vec3& q : world.debugEffectPositions(ef.size, ef.frameMs)) mixv(q);
      }
      while (!world.popMessage().empty()) {}
      p.ship.repairAll();
    }
    std::printf("smokeTrack: %d smoke ticks, %d spark ticks, %d smoker ticks, %d ticks with new sprites, %016llx\n",
                smokeTicks, sparkTicks, smokerTicks, puffs, (unsigned long long)h);
    smokeTrackOk = CK(placed) && CK(ri >= 0) && CK(smokeTicks > 0) && CK(sparkTicks > 0) && CK(smokerTicks > 0);
  }
  // the damage bands at their limits in the world (game/blast_rules.h): FUN_00533320 on police boats and animals (gap =
  // distance - radius as a float: full up to 0, a quarter up to 500, an eighth up to 1000), the band of 0x98 for a
  // server mine's blast at a boat, a lying mine's blast at an outpost box (full below 1500, a third below 2500) and the
  // sonic emitter (reach 7500, damage 20: 3x up to 2500, 2x up to 5000, 1x up to 7500 beyond both radii)
  if (section({"blastBands"})) {
    FrontEnd fe(*vfs);
    fe.newPlayer();
    fe.installStartTanks();
    const Catalog& cat = fe.catalog();
    Player& pl = fe.player;
    TestWorld world(*vfs);
    world.setCargo(&pl.cargo);
    world.setPlayer(&pl);
    world.setShip(&pl.ship);
    world.setPose(300.5f, 300.5f, 1500, 0, 0);
    world.update(0.02f);
    const std::vector<float> gaps{-1.0f, 0.0f, 0.5f, 499.5f, 500.5f, 999.5f, 1000.5f};
    const std::vector<int> bands16{16, 16, 4, 4, 2, 2, 0};
    PoliceBoat& b = world.policeForTests().boats()[0];
    b.active = true;
    b.state = 0;
    b.pos = world.subPos() + Vec3{20000, 0, 0};
    const float pr = world.debugPoliceRadius();
    std::vector<int> boat;
    for (const float gap : gaps) {
      const int d0 = b.damage;
      world.debugAreaBlast(b.pos + Vec3{pr + gap, 0, 0}, 16);
      boat.push_back(b.damage - d0);
    }
    const auto& d = world.animalData();
    int ai = -1;  // a living animal that survives the seven blasts (8 points each), radius below 900 (search 2000)
    for (int i = 0; i < int(d.animals().size()) && ai < 0; ++i)
      if (!d.animals()[size_t(i)].dead && d.animals()[size_t(i)].hp / 10000 >= 50 && world.debugAnimalRadius(i) < 900)
        ai = i;
    std::vector<int> animal;
    Vec3 ap;
    if (ai >= 0 && world.animalPos(ai, ap)) {
      const float r = world.debugAnimalRadius(ai);
      for (const float gap : gaps) {
        const int d0 = d.animals()[size_t(ai)].damage;
        world.debugAreaBlast(ap + Vec3{0, 0, r + gap}, 8);
        animal.push_back((d.animals()[size_t(ai)].damage - d0) / 10000);
      }
    }
    // a control box on platform 0 of outpost 0, a lying mine 1499 / 1500 / 2499 / 2500 cm from it (damage 9)
    std::vector<int> box;
    if (!world.outposts().empty() && !world.outposts()[0].platforms.empty()) {
      world.applyOutpostBox(0, 0, 1, 0, 1, 1, "Ada");
      const Vec3 q = world.debugOutpostPartPoint(0, 0);
      for (const float dist : {1499.0f, 1500.0f, 2499.0f, 2500.0f}) {
        const int d0 = world.outposts()[0].platforms[0].boxDamage;
        world.debugMineBlast(q + Vec3{0, dist, 0}, 9);
        box.push_back(world.outposts()[0].platforms[0].boxDamage - d0);
      }
    }
    // the sonic emitter at the boat 2498 .. 7503 cm beyond both radii (integer gap)
    const CatalogItem* em = nullptr;
    for (const auto& it : cat.items) if (it.keyword == "SONIC_RESONATOR") em = &it;
    std::fill(pl.cargo.begin(), pl.cargo.end(), -1);
    pl.cargoAnchor.clear(); pl.cargoFill.clear(); pl.cargoState.clear(); pl.cargoAmmo.clear(); pl.cargoPacked.clear();
    pl.cargoUpgrades.clear();
    std::vector<int> sonic;
    if (em && cargo::place(pl, *em, -1, 2) && weapons::select(pl, cat, 1)) {
      const float own = float(int(world.debugSubRadius())) + float(int(pr));
      for (const int gap : {2498, 2503, 4998, 5003, 7498, 7503}) {
        const Vec3 s = world.subPos();
        b.pos = {s.x, s.y, std::floor(s.z) + own + float(gap) + 0.25f};
        const int d0 = b.damage;
        world.fireEmitter();
        sonic.push_back(b.damage - d0);
      }
    }
    // online: a server mine's blast reports the band of each boat in reach (0x98)
    world.setNetRefineries(true);
    world.takePoliceNet();
    std::vector<int> net;
    b.pos = world.subPos() + Vec3{20000, 0, 0};
    for (const float gap : gaps) {
      world.serverMineGone(77, b.pos + Vec3{0, 0, pr + gap}, true);
      int band = -1;
      for (const auto& m : world.takePoliceNet())
        if (m.kind == 5 && m.mineId == 77) band = m.band;
      net.push_back(band);
    }
    auto show = [](const std::vector<int>& v) { std::string t; for (int x : v) t += std::to_string(x) + " "; return t; };
    std::printf("blast bands: boat %s| animal %s| box %s| sonic %s| 0x98 %s\n", show(boat).c_str(), show(animal).c_str(),
                show(box).c_str(), show(sonic).c_str(), show(net).c_str());
    blastBandsOk = CK(boat == bands16) && CK((animal == std::vector<int>{8, 8, 2, 2, 1, 1, 0})) && CK((box == std::vector<int>{9, 3, 3, 0})) &&
                   CK((sonic == std::vector<int>{60, 40, 40, 20, 20, 0})) &&
                   CK((net == std::vector<int>{0, 0, 1, 1, 2, 2, -1}));
  }
  // fingerprint of the weapons on the world side (--verbose): 300 pseudo-random events - own torpedoes (light, heavy,
  // shock, harpoon) at police boats, animals, outpost platforms, refinery towers, a transport ship and a foreign SARAC,
  // guided ones at a locked animal, police and tower torpedoes at the SARAC, lying mines, depth charges, lasers and
  // blasts, offline and online; per event the flights, mines, lasers, the damage of every target, effects, messages
  // and the outgoing reports
  if (section({"weaponTrack"})) {
    const Catalog cat = loadCatalog(*vfs);
    Player pl;
    pl.ship.load(*vfs);
    for (const auto& it : cat.items)
      if (it.keyword == "LIGHT_TORPEDO_LAUNCHER") cargo::place(pl, it);
    weapons::applyUpgrade(pl, cat, 0, 4);
    weapons::select(pl, cat, 1);
    TestWorld world(*vfs);
    world.debugFreezeWall(1798000000);
    world.setCargo(&pl.cargo);
    world.setPlayer(&pl);
    world.setShip(&pl.ship);
    world.setHomeCity("Gabriel", 2);
    uint64_t h = 1469598103934665603ull;
    auto mix = [&](int64_t x) { h = (h ^ uint64_t(x)) * 1099511628211ull; };
    auto mixv = [&](const Vec3& v) { mix(int64_t(v.x * 16)); mix(int64_t(v.y * 16)); mix(int64_t(v.z * 16)); };
    auto mixs = [&](const std::string& m) { for (const char c : m) mix(c); mix(-1); };
    uint32_t r = 13;
    auto rnd = [&](int n) { r = r * 1103515245u + 12345u; return int((r >> 16) % uint32_t(n)); };
    auto unit = [](Vec3 d) { const float l = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z); return l > 0 ? d * (1.0f / l) : Vec3{0, 0, 1}; };
    int ri = -1, pi = -1;
    for (int i = 0; i < int(world.refineries().refineries.size()) && ri < 0; ++i)
      for (int k = 0; k < int(world.refineries().refineries[size_t(i)].places.size()); ++k)
        if (world.refineries().refineries[size_t(i)].places[size_t(k)].torpedo) {
          ri = i;
          pi = k;
          break;
        }
    if (ri >= 0 && world.startTransport(ri, "Gabriel")) world.debugRunTransports(700);
    world.setPose(489, 330.5f, 600, 0, 0);
    world.update(0.02f);
    const auto& d = world.animalData();
    const auto& boats = world.police().boats();
    const WeaponType kinds[4] = {WeaponType::LightTorpedo, WeaponType::HeavyTorpedo, WeaponType::ShockTorpedo,
                                 WeaponType::Harpoon};
    int fired = 0, gone = 0, envHits = 0, remoteHits = 0, msgs = 0, maxMines = 0, maxLasers = 0;
    Vec3 home = world.subPos();
    for (int e = 0; e < 300 && ri >= 0 && !d.animals().empty() && boats.size() >= 32; ++e) {
      if (e == 150) {
        world.setNetRefineries(true);
        world.setNetDepth(true);
      }
      if (e == 60 || e == 120) world.setDockingDevice(e == 60);  // torpedoes at the SARAC roll an aim mode (chaff)
      const Vec3 me = world.subPos();
      RemoteSubs::View pv;  // a foreign SARAC 6000 cm ahead of the starting place
      pv.station = 7;
      pv.pos = home + Vec3{0, 0, 6000};
      pv.pos.y = world.groundHeight(pv.pos.x, pv.pos.z) + 300;
      pv.fresh = true;
      if (e % 50 == 0) world.setRemoteSubs({pv});
      if (world.transportsActive() == 0 && e % 20 == 0 && world.startTransport(ri, "Gabriel"))
        world.debugRunTransports(700);
      const int op = rnd(14);
      const Vec3 off{float(rnd(16000) - 8000), float(rnd(1600) - 800), float(rnd(16000) - 8000)};
      const WeaponType kind = kinds[rnd(4)];
      const int dmg = 5 + rnd(120);
      auto shootAt = [&](const Vec3& at, float dist = 4000.0f) {
        const Vec3 from = at + unit(off) * dist;
        world.debugFireTorpedo(from, unit(at - from), dmg, kind);
        ++fired;
      };
      if (op == 0) {
        size_t k = size_t(rnd(32));  // an active boat if there is one
        for (size_t j = 0; j < 32 && !boats[k].active; ++j) k = (k + 1) % 32;
        shootAt(boats[k].pos);
      } else if (op == 1) {
        Vec3 a;
        if (world.animalPos(rnd(int(d.animals().size())), a)) shootAt(a);
      } else if (op == 2 && !world.outposts().empty()) {
        const Outpost& o = world.outposts()[size_t(rnd(int(world.outposts().size())))];
        if (!o.platforms.empty()) {
          const OutpostPart& p = o.platforms[size_t(rnd(int(o.platforms.size())))];
          shootAt({float(p.x), world.groundHeight(float(p.x), float(p.z)) + 300, float(p.z)});
        }
      } else if (op == 3) {
        const Refinery& rf = world.refineries().refineries[size_t(rnd(int(world.refineries().refineries.size())))];
        if (!rf.places.empty()) {
          const RefineryPlace& p = rf.places[size_t(rnd(int(rf.places.size())))];
          shootAt({float(p.x), world.groundHeight(float(p.x), float(p.z)) + 300, float(p.z)});
        }
      } else if (op == 4) {
        if (world.transportsActive() > 0 && rnd(2)) shootAt(world.transportPos(0), 300.0f);
        else if (!world.remoteSubs().empty()) shootAt(world.remoteSubs()[0].pos);
      } else if (op == 5) {
        world.debugPoliceTorpedo(me + Vec3{off.x, std::fabs(off.y), off.z} * 0.3f);
      } else if (op == 6) {
        if (rnd(2)) world.debugTowerTorpedo(me + Vec3{off.x, std::fabs(off.y), off.z} * 0.3f);
        else mix(world.towerFire(ri, pi, rnd(8)));
      } else if (op == 7) {
        const Vec3 at = world.transportsActive() > 0 && rnd(3) == 0
                            ? world.transportPos(0) + Vec3{off.x * 0.5f, -1000, off.z * 0.5f}
                            : me + off * 0.4f;
        world.debugLyingMine(at, dmg, rnd(3) == 0, rnd(2) == 0);
      } else if (op == 8) {
        world.debugArmedDepthCharge(me + off * 0.3f, dmg);
      } else if (op == 9) {
        const Vec3 from = me + off * 2.0f;
        world.debugAddLaser(from, unit(me - from));
      } else if (op == 10) {  // move the SARAC: to a police boat, an animal, the transport ship or back
        const int where = rnd(4);
        Vec3 to = home;
        if (where == 0) to = boats[size_t(rnd(2) ? 0 : rnd(32))].pos + Vec3{3000, 0, 0};
        else if (where == 1) world.animalPos(rnd(int(d.animals().size())), to);
        else if (where == 2 && world.transportsActive() > 0) to = world.transportPos(0) + Vec3{0, 0, -5000};
        world.setSubWorldPose(to.x, to.y, to.z, float(rnd(628)) / 100);
      } else if (op == 11) {  // a guided torpedo at a locked animal 120 m ahead
        Vec3 a;
        const int target = rnd(int(d.animals().size()));
        for (int k = 0; k < 60 && world.animalPos(target, a); ++k) {
          world.setPose(world.worldToCellX(a.x), world.worldToCellZ(a.z - 12000),
                        a.y - world.groundHeight(a.x, a.z - 12000), 0, 0);
          world.update(0.02f);
        }
        mix(world.lockedTarget());
        world.fireKey();
      } else if (op == 12) {  // blasts and direct hits
        const int which = rnd(3);
        if (which == 0 && world.transportsActive() > 0)
          world.debugTransportBlast(world.transportPos(0) + off * 0.1f, dmg);
        else if (which == 1) {  // a lying mine's blast near a refinery place or an outpost platform
          Vec3 at = me + off * 0.2f;
          const Refinery& rf = world.refineries().refineries[size_t(rnd(int(world.refineries().refineries.size())))];
          const Outpost& o = world.outposts()[size_t(rnd(int(world.outposts().size())))];
          if (rnd(2) && !rf.places.empty()) {
            const RefineryPlace& p = rf.places[size_t(rnd(int(rf.places.size())))];
            at = {float(p.x), 0, float(p.z)};
          } else if (!o.platforms.empty()) {
            const OutpostPart& p = o.platforms[size_t(rnd(int(o.platforms.size())))];
            at = {float(p.x), 0, float(p.z)};
          }
          at = at + Vec3{off.x * 0.3f, 0, off.z * 0.3f};
          at.y = world.groundHeight(at.x, at.z) + float(rnd(1500));
          world.debugMineBlast(at, dmg);
        } else {
          world.debugHitPolice(rnd(32), dmg * 4);
        }
      } else {  // a near miss: a torpedo straight down to the ground 300..1500 cm beside a target near the ground
        const int which = rnd(4);
        Vec3 tp = me;
        if (which == 0) {
          for (int k = 0; k < 200; ++k) {
            Vec3 a;
            if (world.animalPos(rnd(int(d.animals().size())), a) && a.y - world.groundHeight(a.x, a.z) < 1500) {
              tp = a;
              break;
            }
          }
        } else if (which == 1) {
          for (const PoliceBoat& b : boats)
            if (b.active) { tp = b.pos; break; }
        } else if (which == 2 && !world.remoteSubs().empty()) {
          tp = world.remoteSubs()[0].pos;
        }
        const float a = float(rnd(628)) / 100, dist = float(300 + rnd(1200));
        Vec3 at{tp.x + std::sin(a) * dist, 0, tp.z + std::cos(a) * dist};
        at.y = std::max(world.groundHeight(at.x, at.z), tp.y - 1200) + 400;
        world.debugFireTorpedo(at, {0, -1, 0}, dmg, kinds[rnd(3)]);
        ++fired;
      }
      for (int t = 0, n = rnd(60); t < n; ++t) {
        world.update(0.02f);
        maxMines = std::max(maxMines, world.debugMineCount());
        maxLasers = std::max(maxLasers, world.debugLasers());
      }
      for (size_t i = 0; const torpedo_sim::Flight* f = world.debugTorpedoFlight(i); ++i) {
        mixv(f->pos); mixv(f->dir); mix(int64_t(f->travelled)); mix(int64_t(f->speed));
      }
      mix(world.debugTorpedoAim());
      mix(world.policeTorpedoesOnBurst());
      mix(world.towerTorpedoes());
      mix(world.debugMineCount());
      for (int i = 0; i < world.debugMineCount(); ++i) mix(world.mineFixed(i));
      mix(world.debugLasers());
      mix(pl.ship.hullPercent());
      for (int s = 0; s < int(pl.ship.slots().size()); ++s) mix(pl.ship.damagePercent(s));
      for (const PoliceBoat& b : boats) { mix(b.active); mix(b.damage); mix(b.state); }
      mix(world.policeWrecks());
      mix(world.transportsActive());
      for (int i = 0; i < world.transportsActive(); ++i) {
        mix(world.transportDamage(i));
        mixv(world.transportPos(i));
      }
      for (const Animal& an : d.animals()) { mix(an.damage); mix(an.dead); }
      for (const Outpost& o : world.outposts())
        for (const OutpostPart& p : o.platforms) { mix(p.box); mix(p.boxDamage); }
      for (const Refinery& rf : world.refineries().refineries)
        for (const RefineryPlace& p : rf.places) { mix(p.level); mix(p.damage); }
      const auto fx = world.debugEffects();
      mix(int64_t(fx.size()));
      for (const auto& ef : fx) { mix(ef.emit); mix(ef.op); mix(ef.size); mix(ef.frameMs); mix(int64_t(ef.y * 16)); }
      for (const WeaponGone& g : world.takeWeaponsGone()) {
        ++gone;
        mix(toByte(g.type));
        mixv(g.pos);
      }
      for (const auto& eh : world.takeEnvHits()) {
        ++envHits;
        mix(eh.source);
        mix(eh.ref);
        mix(toByte(eh.kind));
        mix(eh.zone);
        mix(eh.amount);
      }
      for (const auto& rh : world.takeRemoteHits()) {
        ++remoteHits;
        mix(rh.station);
        mix(toByte(rh.kind));
        mix(rh.origin);
        mix(rh.zone);
        mix(rh.amount);
      }
      for (const auto& m : world.takePoliceNet()) {
        mix(m.kind);
        mix(m.city);
        mix(m.boat);
        mix(m.damage);
      }
      for (std::string m; !(m = world.popMessage()).empty();) {
        ++msgs;
        mixs(m);
      }
      mix(world.harpoonEnds());
      mix(world.debugBleeds());
      mix(world.carcassCount());
      mix(pl.points);
      for (int c = 0; c < 4; ++c) mix(world.attacker(c));
      if (world.inCapsule()) world.recoverFromCapsule();
      pl.ship.repairAll();  // the SARAC stays a target
      home = e % 40 == 39 ? world.subPos() : home;
    }
    std::printf("weaponTrack: %d fired, %d gone, %d env hits, %d remote hits, %d messages, mines <= %d, lasers <= %d, "
                "%016llx\n", fired, gone, envHits, remoteHits, msgs, maxMines, maxLasers, (unsigned long long)h);
    weaponTrackOk = CK(ri >= 0) && CK(fired > 50) && CK(envHits > 0) && CK(gone > 20) && CK(remoteHits > 0) && CK(maxMines > 0) &&
                    CK(maxLasers > 0);
  }
  if (section({"dockTrack"})) {
    FrontEnd fe(*vfs);
    fe.newPlayer();
    TestWorld world(*vfs);
    world.setCargo(&fe.player.cargo);
    world.setPlayer(&fe.player);
    world.setShip(&fe.player.ship);
    world.setShipClass(fe.player.shipClass);
    uint64_t h = 1469598103934665603ull;
    auto mix = [&](int64_t x) { h = (h ^ uint64_t(x)) * 1099511628211ull; };
    auto pose = [&]() {
      const Submarine& s = world.sub();
      mix(int64_t(s.pos.x * 16));
      mix(int64_t(s.pos.y * 16));
      mix(int64_t(s.pos.z * 16));
      mix(std::lround(s.yaw * 10000));
      mix(std::lround(s.pitch * 10000));
      mix(std::lround(s.roll * 10000));
    };
    int n = 0, docked = 0, glideTicks = 0;
    for (const TestWorld::DebugGate& gate : world.debugCityGates()) {
      ++n;
      Vec3 nh = gate.normal;
      nh.y = 0;
      nh = nh * (1.0f / std::hypot(nh.x, nh.z));
      const Vec3 p = gate.centre + nh * 4000.0f;
      world.setSubWorldPose(p.x, std::max(gate.centre.y, world.groundHeight(p.x, p.z) + 800), p.z,
                            std::atan2(-nh.x, -nh.z));
      world.subAction(SubAction::ThrottleUp, true);
      for (int t = 0; t < 600 && !world.canDock(); ++t) {
        world.update(0.02f);
        if (t == 30) world.subAction(SubAction::ThrottleUp, false);
      }
      world.subAction(SubAction::ThrottleUp, false);
      pose();
      if (world.startDockingIfPossible()) {
        mix(world.debugDockInst());
        mix(world.debugDockGate());
        for (int k = 0; world.dockableCity() < 0 && k < 200; ++k, ++glideTicks) {
          world.update(0.02f);
          pose();
        }
        docked += world.dockableCity() == gate.city;
      }
      world.undock(gate.city);
      pose();
      for (int k = 0; k < 10; ++k) {
        world.update(0.02f);
        pose();
      }
    }
    std::printf("dockTrack: %d gates, %d docked, %d glide ticks, %016llx\n", n, docked, glideTicks, (unsigned long long)h);
    dockTrackOk = CK(n == 26) && CK(docked == n);
  }
  if (section({"dockAll"})) {
    FrontEnd fe(*vfs);
    fe.newPlayer();
    TestWorld world(*vfs);
    world.setCargo(&fe.player.cargo);
    world.setPlayer(&fe.player);
    world.setShip(&fe.player.ship);
    world.setShipClass(fe.player.shipClass);
    int n = 0, ok = 0;
    for (const TestWorld::DebugGate& gate : world.debugCityGates()) {
      ++n;
      Vec3 nh = gate.normal;
      nh.y = 0;
      nh = nh * (1.0f / std::hypot(nh.x, nh.z));
      const Vec3 p = gate.centre + nh * 4000.0f;
      world.setSubWorldPose(p.x, std::max(gate.centre.y, world.groundHeight(p.x, p.z) + 800), p.z,
                            std::atan2(-nh.x, -nh.z));
      world.subAction(SubAction::ThrottleUp, true);
      int t = 0, blocked = 0;
      for (; t < 600 && !world.canDock(); ++t) {
        world.update(0.02f);
        blocked += t > 0 && world.sub().blocked;  // PIRATE2: a barrel touches the start pose in front of Mbuild
        if (t == 30) world.subAction(SubAction::ThrottleUp, false);
      }
      world.subAction(SubAction::ThrottleUp, false);
      const bool started = world.startDockingIfPossible();
      const int gi = world.debugDockGate(), ii = world.debugDockInst();
      for (int k = 0; started && world.dockableCity() < 0 && k < 200; ++k) world.update(0.02f);
      const bool done =
          started && world.dockableCity() == gate.city && ii == gate.inst && gi == gate.gate && blocked == 0;
      ok += done;
      if (!done)
        std::printf("dockAll: city %d inst %d gate %d failed (ticks %d, blocked %d, docked at %d/%d)\n", gate.city,
                    gate.inst, gate.gate, t, blocked, ii, gi);
      world.undock(gate.city);
    }
    std::printf("dockAll: %d of %d city gates docked\n", ok, n);
    dockAllOk = CK(n == 26) && CK(ok == n);
  }
}
