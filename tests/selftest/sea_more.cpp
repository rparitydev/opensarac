// Self test: movers, attacks, points, police, intro and docking pictures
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
    World w(*vfs);
    std::vector<RefineryPillars> list;
    w.refineryPillars(list);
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
      const double a = -335 * 2 * 3.14159265358979 / 1024, px = -101, pz = 682;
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
    World w(*vfs);
    w.placeAtCity(0);
    w.update(0.02f);
    bool device = false, legs = false;
    std::vector<uint16_t> fb(640 * 480, 0);
    if (w.subMoveState() && w.shipClassData().dockingOn[0] == -335) {
      w.setView(World::View::External);
      w.draw(fb.data());
      const bool on = w.toggleDockingDevice();
      for (int i = 0; i < 75; ++i) w.update(0.02f);  // 1500 ms
      w.draw(fb.data());
      const int half = w.subMoveState()->moves[0].cur;
      for (int i = 0; i < 80; ++i) w.update(0.02f);
      w.draw(fb.data());
      device = on && half < -100 && half > -240 && w.subMoveState()->moves[0].cur == -335;
      std::printf("docking device parts: half way %d, open %d\n", half, w.subMoveState()->moves[0].cur);
    }
    // FUN_00514e50: torpedo platform at the highest ground + 600, legs (things 4..7) down to their corners
    for (int p = 0; p < 12 && !legs; ++p) {
      float y = 0;
      const MoveState* pm = w.placeMoveState(0, p, &y);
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
    World w(*vfs);
    w.placeAtCity(0);
    w.update(0.02f);
    std::vector<uint16_t> fb(640 * 480, 0);
    w.setView(World::View::External);
    w.draw(fb.data());
    const int relief = w.conesDrawn();  // relief on (player init +0x27C = 1): no own cones
    w.cycleSonarView();
    w.cycleSonarView();                 // (1,1) -> (1,0) -> (0,1): relief off
    w.draw(fb.data());
    const int lit = w.conesDrawn();
    w.setView(World::View::Cockpit);
    w.draw(fb.data());
    const int inside = w.conesDrawn();
    const bool cls = w.shipClassData().lightCones.size() == 4 && w.subConeCount() == 8;
    const bool vis = lit > relief && inside == relief;
    conesOk = CK(parsed) && CK(spans) && CK(cls) && CK(vis);
    std::printf("cones: blend facets %d/%d/%d spans %04X %04X %04X class %zu (%d objects) drawn relief %d off %d inside %d\n",
                n1, n2, n3, light, lighten, darken, w.shipClassData().lightCones.size(), w.subConeCount(), relief, lit, inside);
  }
  // Attack (Animal2.cpp): a Kealnock (Attack, DamagePts 50, AttackDistance 20000) starts chasing the SARAC waiting 100 m
  // away, hits it and turns back
  if (section({"attack"})) {
    World w(*vfs);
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
    w.setPlayer(&pl);
    w.setShip(&pl.ship);
    const auto& d = w.animalData();
    int target = -1;
    for (int i = 0; i < int(d.animals().size()) && target < 0; ++i)
      if (d.types()[size_t(d.animals()[size_t(i)].type)].trupIndex == 60) target = i;
    Vec3 a;
    w.animalPos(target, a);
    w.setPose(w.worldToCellX(a.x), w.worldToCellZ(a.z - 10000), a.y - w.groundHeight(a.x, a.z - 10000), 0, 0);
    const int hull0 = pl.ship.hullPercent();
    // states (0x403CD0): 1 chase -> contact -> 5 turn -> 2 straight back -> 3 turn to the path -> 4 catch-up -> 0
    int ticks = 0, chased = -1, back = -1, turned = -1, onPath = -1;
    std::vector<int> seq;
    while (ticks < 20000 && onPath < 0) {
      w.update(0.02f);
      ++ticks;
      const int st = w.animalState(target);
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
    World w(*vfs);
    w.setCargo(&fe.player.cargo);
    w.setPlayer(&fe.player);
    w.setShip(&fe.player.ship);
    w.setHomeCity("Gabriel", 2);
    for (int& c : fe.player.cargo) c = -1;
    w.debugDamageShip(100000000, 0);
    w.update(0.02f);
    const int inWorld = w.beaconsInWorld();
    const bool savedB = fe.player.carcasses.size() == 1 && fe.player.carcasses[0].bPoints == 750000;
    World w2(*vfs);  // a new world (savegame load) gets it back from the player
    w2.setPlayer(&fe.player);
    const bool restored = w2.beaconsInWorld() == 1;
    // FUN_005221c0: it starts 100 cm below the SARAC and sinks (-5 cm/s per tick down to -500) until it lies on the
    // ground (lowest model point = ground + 1)
    Vec3 b0{}, b1{};
    w.carcassPos(0, b0);
    const bool sinking = w.carcassFalling(0);
    int sinkTicks = 0;
    while (w.carcassFalling(0) && sinkTicks < 5000) { w.update(0.02f); ++sinkTicks; }
    w.carcassPos(0, b1);
    const bool landed = sinking && !w.carcassFalling(0) && b1.y < b0.y && sinkTicks > 10;
    std::printf("beacon sinks: %d ticks, y %.0f -> %.0f, ground %.0f\n", sinkTicks, b0.y, b1.y, w.groundHeight(b1.x, b1.z));
    // caught later by a repaired SARAC (in the capsule the beam does not switch on, FUN_00534ba0 +0x388)
    w.toggleBeam();
    const bool capsuleBeam = !w.beamOn();
    fe.player.ship.repairAll();
    World w3(*vfs);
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
    World w(*vfs);
    Player pl;
    pl.ship.load(*vfs);
    w.setCargo(&pl.cargo);
    w.setPlayer(&pl);
    w.setShip(&pl.ship);
    w.setPose(384.5f, 0.5f, 300, 0, 0);
    int d0, g0, d1, g1, d2, g2;
    w.debugSpawnCounts(0, d0, g0);
    if (!w.beamOn()) w.toggleBeam();
    if (Vec3 sp; w.nearestSpawn(sp)) w.debugAimBeam(sp);
    w.harvest(false);
    for (int i = 0; i < 20000 && w.catching(); ++i) w.update(0.02f);
    const std::string h = w.popMessage();
    w.setPose(384.5f, 0.5f, 300, 0, 0);
    w.debugSpawnCounts(0, d1, g1);
    w.setPose(384.5f, 20.5f, 300, 0, 0);
    w.update(0.02f);
    w.setPose(384.5f, 0.5f, 300, 0, 0);
    w.update(0.02f);
    w.debugSpawnCounts(0, d2, g2);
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
    World w(*vfs);
    Player pl;
    pl.ship.load(*vfs);
    w.setPlayer(&pl);
    w.setShip(&pl.ship);
    const auto& boats = w.police().boats();
    const bool count = boats.size() == 32;
    const PoliceBoat& b = boats.size() > 8 ? boats[8] : PoliceBoat{};  // Gabriel (original city 1), side 0 inner
    const Vec3 line = b.toWorld(0, b.offset);
    const Vec3 at = b.toWorld(0, b.offset + 8000);  // 80 m outside the patrol line, in the sector
    w.setPose(w.worldToCellX(at.x), w.worldToCellZ(at.z), 3000, 3.14159f, 0);
    for (int i = 0; i < 5; ++i) w.update(0.02f);
    const bool active = boats[8].active && boats[8].state == 0 && !boats[0].active;  // Passage far away
    // engine bubbles of a MAAT (FUN_0046d6d0 -> FUN_00520a20): speed +0x154 stays 0 -> a pair every 200 ms at
    // (+-423, -102, -90) of the boat
    int maatPairs = 0;
    for (int i = 0; i < 10; ++i) {
      w.update(0.02f);
      int near = 0;
      for (const Vec3& q : w.debugEffectPositions(100, 250)) {
        const Vec3 d = q - boats[8].pos;
        near += std::sqrt(d.x * d.x + d.z * d.z) < 500;
      }
      maatPairs = near / 2;
    }
    // sonar (FUN_0054d670, colour FUN_0046d6f0): a neutral city's boat is a green 2x2 dot
    auto sonarCount = [&](uint16_t c) {
      w.setView(World::View::Cockpit);
      std::vector<uint16_t> fb(640 * 480, 0);
      w.draw(fb.data());
      int k = 0;
      for (int y = 302; y < 302 + 94; ++y)
        for (int x = 512; x < 512 + 112; ++x) k += fb[size_t(y) * 640 + x] == c;
      return k;
    };
    const int green = sonarCount(0x07E0);
    const int red0 = sonarCount(0xF800);
    w.debugHitPolice(8, 50);                        // player hit: attacker flag of Gabriel
    for (int i = 0; i < 10; ++i) w.update(0.02f);
    const bool attack = w.attacker(1) && boats[8].state == 2;
    int ticks = 0, fired = -1, redTorp = -1;
    const int hull0 = pl.ship.hullPercent();
    while (ticks < 1500 && pl.ship.hullPercent() == hull0) {
      w.update(0.02f);
      ++ticks;
      if (fired < 0 && w.torpedoCount() > 0) fired = ticks;
      if (fired > 0 && ticks == fired + 60 && w.torpedoCount() > 0) redTorp = sonarCount(0xF800);  // released
    }
    const bool hit = fired > 0 && pl.ship.hullPercent() > hull0;
    // FUN_004701a0: the player leaves the sector (into the city) -> boat 8 returns (state 3) onto the line, then
    // patrols on from there (state 0)
    const Vec3 inCity = boats[8].toWorld(0, 0);
    w.setPose(w.worldToCellX(inCity.x), w.worldToCellZ(inCity.z), 3000, 0, 0);
    bool saw3 = false;
    int back8 = -1;
    for (int i = 0; i < 8000 && back8 < 0; ++i) {
      w.update(0.02f);
      saw3 = saw3 || boats[8].state == 3;
      if (saw3 && boats[8].state == 0) back8 = i;
    }
    float u8 = 0, v8 = 0;
    boats[8].toLocal(boats[8].pos.x, boats[8].pos.z, u8, v8);
    const bool retOk = saw3 && back8 > 0 && std::fabs(v8 - boats[8].offset) <= 2;
    const long p0 = pl.points;
    const int gate0 = w.debugPoliceGate(boats[9].city), fx0 = w.debugEffectCount();
    w.debugHitPolice(9, 1001);                      // Gabriel side 1: destroyed -> neutral +7500, wreck, state 4
    // FUN_00470e30 -> FUN_005349f0(EDX 1): the home gate opens for the new boat; no sprite of its own
    const bool gateOk = gate0 == 0 && w.debugPoliceGate(boats[9].city) == 1 && w.debugEffectCount() == fx0;
    std::printf("police gate: %d -> %d, effects %d -> %d\n", gate0, w.debugPoliceGate(boats[9].city), fx0, w.debugEffectCount());
    // FUN_00534540: the wreck breaks into debris that is gone after rand(-1000, 1000) + 10000 ms
    const int pieces = w.debrisCount();
    const bool killed = gateOk && w.policeWrecks() == 1 && pieces > 1 && pl.points == p0 + 7500 && boats[9].state == 4 &&
                        boats[9].damage == 0;
    std::printf("police debris: %d pieces\n", pieces);
    int expelled = 0;
    w.onExpel = [&]() { ++expelled; };
    w.setHomeCity("Gabriel", 2);
    pl.points = 20000;
    w.debugHitPolice(10, 1001);                     // home city boat: -15000 and expulsion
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
    w.update(0.02f);
    const bool atHome = std::fabs(boats[9].pos.x - h9.x) < 1 && std::fabs(boats[9].pos.z - h9.z) < 1;
    int back9 = -1;
    bool gateClosing = false;  // FUN_00534aa0: the gate, fully open, closes at once (3) and is shut again (0)
    for (int i = 0; i < 8000 && back9 < 0; ++i) {
      w.update(0.02f);
      gateClosing = gateClosing || w.debugPoliceGate(boats[9].city) == 3;
      if (boats[9].state == 0) back9 = i;
    }
    const bool gateCycle = gateClosing && w.debugPoliceGate(boats[9].city) == 0;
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
    World w(*vfs);
    int gc = 0, gf = 0;
    w.debugGateNormals(gc, gf);
    std::printf("gate normals: %d gates, %d pointing inwards\n", gc, gf);
    // six cities (FUN_00474b00): 21 gates in the four player cities + 5 in PIRATE / PIRATE2; names with '_' -> ' '
    const bool six = w.cityCount() == 6 && w.city(4).name == "Pirate City" && w.city(5).name == "Pirate City" &&
                     w.city(4).cellX == 782 && w.city(5).cellZ == 919 && w.city(0).name == "Gabriel";
    std::printf("cities: %d, pirates '%s' '%s'\n", w.cityCount(), w.cityCount() > 5 ? w.city(4).name.c_str() : "",
                w.cityCount() > 5 ? w.city(5).name.c_str() : "");
    const int noGate = w.debugDocksWithoutGate();  // every docking point has its gate facet (fallback unused)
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
    World w(*vfs);
    auto raw = [&](const std::string& n) { auto d = vfs->read(n); return d ? decodeImage(n, *d) : std::nullopt; };
    auto up = [](uint16_t v) {
      const int r = std::min(0xFF, int((v >> 8) & 0xF8) + 0x3C), g = std::min(0xFF, int((v >> 3) & 0xFC) + 0x3C),
                b = std::min(0xFF, int((v & 31) << 3) + 0x3C);
      return uint16_t((r & 0xF8) << 8 | (g & 0xFC) << 3 | b >> 3);
    };
    const auto beton = raw("TRN\\HICOLOR\\BETON.CLZ"), shod = raw("OBJECT\\GABRIEL\\0\\SHOD.CLZ"),
               expl = raw("OBJECT\\EXPL\\XEXPL009.CLZ");
    const Image* g = w.debugGroundTexture(10);
    const Image* o = w.debugTexture("object\\gabriel\\0\\", "shod");
    const Image* e = w.debugTexture("object\\expl\\", "xexpl009");
    const bool ground = beton && g && g->pixels16.size() == beton->pixels16.size() && g->pixels16[5] == up(beton->pixels16[5]);
    const bool object = shod && o && o->pixels16.size() == shod->pixels16.size() && o->pixels16[7] == (shod->pixels16[7] ? up(shod->pixels16[7]) : 0);
    const bool kept = expl && e && e->pixels16 == expl->pixels16;
    std::printf("texBright: ground %d object %d expl unchanged %d\n", ground, object, kept);
    texBrightOk = CK(ground) && CK(object) && CK(kept);
  }
  // Every gate of every city (FUN_00420e20 for each object with a Docking list, whatever its flag; gate k = k-th
  // element of the head-inserted StoreFacet list): start 40 m in front facing the gate, one short burst of thrust,
  // no collision on the way (tag 0x88 boxes), docking reaches this gate and finishes
  if (section({"dockAll"})) {
    FrontEnd fe(*vfs);
    fe.newPlayer();
    World w(*vfs);
    w.setCargo(&fe.player.cargo);
    w.setPlayer(&fe.player);
    w.setShip(&fe.player.ship);
    w.setShipClass(fe.player.shipClass);
    int n = 0, ok = 0;
    for (const World::DebugGate& g : w.debugCityGates()) {
      ++n;
      Vec3 nh = g.normal;
      nh.y = 0;
      nh = nh * (1.0f / std::hypot(nh.x, nh.z));
      const Vec3 p = g.centre + nh * 4000.0f;
      w.setSubWorldPose(p.x, std::max(g.centre.y, w.groundHeight(p.x, p.z) + 800), p.z, std::atan2(-nh.x, -nh.z));
      w.subAction(SubAction::ThrottleUp, true);
      int t = 0, blocked = 0;
      for (; t < 600 && !w.canDock(); ++t) {
        w.update(0.02f);
        blocked += t > 0 && w.sub().blocked;  // PIRATE2: a barrel touches the start pose in front of Mbuild
        if (t == 30) w.subAction(SubAction::ThrottleUp, false);
      }
      w.subAction(SubAction::ThrottleUp, false);
      const bool started = w.startDockingIfPossible();
      const int gi = w.debugDockGate(), ii = w.debugDockInst();
      for (int k = 0; started && w.dockableCity() < 0 && k < 200; ++k) w.update(0.02f);
      const bool done = started && w.dockableCity() == g.city && ii == g.inst && gi == g.gate && blocked == 0;
      ok += done;
      if (!done) std::printf("dockAll: city %d inst %d gate %d failed (ticks %d, blocked %d, docked at %d/%d)\n", g.city, g.inst, g.gate, t, blocked, ii, gi);
      w.undock(g.city);
    }
    std::printf("dockAll: %d of %d city gates docked\n", ok, n);
    dockAllOk = CK(n == 26) && CK(ok == n);
  }
}
