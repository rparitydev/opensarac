// Self test: the server checks with the client rules (honest and cheating clients)
#include "selftest/common.h"

void runServerRules() {
  // A282: honest drives with the real submarine model against the server's movement rule
  // (game/move_rules.h): every ship class, random steering over the seabed and full speed into the city walls; the
  // reports every 260 ms (13 ticks) must pass move::plausible with the default tolerance; the largest share of the
  // allowed distance is printed (the measured margin of the tolerance)
  if (section({"moveHonest"})) {
    FrontEnd fe(*vfs);
    fe.newPlayer();
    TestWorld world(*vfs);
    world.setCargo(&fe.player.cargo);
    world.setPlayer(&fe.player);
    world.setShip(&fe.player.ship);
    const move::Tolerance tol;
    const server::Config dcfg;  // the server's defaults: window, tolerance, slack and push (Server::moveVerdict)
    const move::Tolerance stol{dcfg.moveTolerancePercent, dcfg.moveSlackCm + dcfg.movePushCm};
    const int windowReports = (dcfg.moveWindowMs + 259) / 260;
    double worstH = 0, worstDown = 0, worstWin[9] = {};
    int reports = 0, refused = 0, below = 0, inside = 0, dockInside = 0, docks = 0, streak = 0, maxStreak = 0;
    std::mt19937 rng(260);
    const auto gates = world.debugCityGates();
    for (int cls = 0; cls < int(fe.shipClasses().size()); ++cls) {
      fe.player.shipClass = cls;
      fe.loadShip();
      world.setShip(&fe.player.ship);
      world.setShipClass(cls);
      const ShipClass& sc = fe.shipClasses()[size_t(cls)];
      const int vmax = move::maxSpeed(sc, fe.player, fe.catalog(), false), vv = move::maxVertSpeed(sc);
      for (int run = 0; run < 6; ++run) {
        const TestWorld::DebugGate& gate = gates[size_t(rng() % gates.size())];
        Vec3 nh = gate.normal;
        nh.y = 0;
        nh = nh * (1.0f / std::hypot(nh.x, nh.z));
        // runs 0..2: towards a city building from 60 m (it collides, slides, gets pushed); 3..5: random steering
        const float back = run < 3 ? 6000.0f : 30000.0f;
        const Vec3 p = gate.centre + nh * back;
        const float yaw = run < 3 ? std::atan2(-nh.x, -nh.z) : float(rng() % 628) / 100.0f;
        world.setSubWorldPose(p.x, std::max(gate.centre.y, world.groundHeight(p.x, p.z) + 800), p.z, yaw);
        for (SubAction a : {SubAction::ThrottleUp, SubAction::Sink, SubAction::NoseDown, SubAction::YawLeft})
          world.subAction(a, false);
        world.subAction(SubAction::ThrottleUp, true);
        Vec3 last = world.subPos();
        std::vector<Vec3> hist{last};
        streak = 0;
        int tick = 0;
        for (; tick < 50 * 20; ++tick) {
          if (run >= 3 && tick % 50 == 0) {  // a new random input every second
            const SubAction acts[] = {SubAction::Sink, SubAction::Climb, SubAction::NoseDown, SubAction::NoseUp,
                                      SubAction::YawLeft, SubAction::YawRight, SubAction::RollLeft, SubAction::Level};
            for (SubAction a : acts) world.subAction(a, false);
            world.subAction(acts[rng() % 8], true);
          }
          world.update(0.02f);
          if ((tick + 1) % 13 == 0) {
            const Vec3 q = world.subPos();
            const double dx = q.x - last.x, dy = q.y - last.y, dz = q.z - last.z;
            const double s = 0.26 * (100.0 + tol.percent) / 100.0;
            worstH = std::max(worstH, (std::hypot(dx, dz) - tol.slackCm) / (vmax * s));
            worstDown = std::max(worstDown, (-dy - tol.slackCm) / ((vmax + vv) * s));
            ++reports;
            // the server's rule: from the newest report at least MoveWindowMs old (else the oldest of this run)
            const Vec3& o = hist[hist.size() > size_t(windowReports) ? hist.size() - size_t(windowReports) : 0];
            const int64_t odt = 260 * int64_t(std::min<size_t>(hist.size(), size_t(windowReports)));
            if (!move::plausible(q.x - o.x, q.y - o.y, q.z - o.z, odt, vmax, vv, stol)) {
              ++refused;
              if (refused <= 5)
                std::printf("moveHonest: class %d run %d tick %d move (%.0f %.0f %.0f) vmax %d vert %d\n", cls, run,
                            tick, dx, dy, dz, vmax, vv);
            }
            below += q.y < world.groundHeight(q.x, q.z) - 1;
            const bool in = world.insideObject(q);
            inside += in;
            streak = in ? streak + 1 : 0;
            maxStreak = std::max(maxStreak, streak);
            last = q;
            hist.push_back(q);
            for (int k = 1; k <= 8 && k < int(hist.size()); ++k) {
              const Vec3& o = hist[hist.size() - 1 - size_t(k)];
              const double sk = 0.26 * k * (100.0 + tol.percent) / 100.0;
              worstWin[k] = std::max(worstWin[k], (std::hypot(q.x - o.x, q.z - o.z) - tol.slackCm) / (vmax * sk));
            }
          }
        }
        for (SubAction a : {SubAction::ThrottleUp, SubAction::Sink, SubAction::Climb, SubAction::NoseDown,
                            SubAction::NoseUp, SubAction::YawLeft, SubAction::YawRight, SubAction::RollLeft,
                            SubAction::Level})
          world.subAction(a, false);
        world.subAction(SubAction::Stop, true);
        world.subAction(SubAction::Stop, false);
      }
    }
    // docking flights into every gate (a fresh world like dockAll): the centre on the way (positions the client still
    // reports)
    {
      FrontEnd f2(*vfs);
      f2.newPlayer();
      TestWorld w2(*vfs);
      w2.setCargo(&f2.player.cargo);
      w2.setPlayer(&f2.player);
      w2.setShip(&f2.player.ship);
      w2.setShipClass(f2.player.shipClass);
      for (const TestWorld::DebugGate& gate : w2.debugCityGates()) {
        Vec3 nh = gate.normal;
        nh.y = 0;
        nh = nh * (1.0f / std::hypot(nh.x, nh.z));
        const Vec3 p = gate.centre + nh * 4000.0f;
        w2.setSubWorldPose(p.x, std::max(gate.centre.y, w2.groundHeight(p.x, p.z) + 800), p.z,
                           std::atan2(-nh.x, -nh.z));
        w2.subAction(SubAction::ThrottleUp, true);
        for (int t = 0; t < 600 && !w2.canDock(); ++t) {
          w2.update(0.02f);
          dockInside += w2.insideObject(w2.subPos());
          if (t == 30) w2.subAction(SubAction::ThrottleUp, false);
        }
        w2.subAction(SubAction::ThrottleUp, false);
        if (w2.startDockingIfPossible()) {
          ++docks;
          for (int k = 0; w2.dockableCity() < 0 && k < 200; ++k) {
            w2.update(0.02f);
            dockInside += w2.insideObject(w2.subPos());
          }
        }
        w2.undock(gate.city);
      }
    }
    std::printf("moveHonest: centre inside an object %d (drives, longest run %d reports), %d (%d docking flights)\n",
                inside, maxStreak, dockInside, docks);
    for (int k = 1; k <= 8; ++k) std::printf("moveHonest: window %d reports worst share %.2f\n", k, worstWin[k]);
    std::printf("moveHonest: %d reports, %d refused, %d below ground, worst share horizontal %.2f, down %.2f\n", reports,
                refused, below, worstH, worstDown);
    moveHonestOk = CK(reports > 1000) && CK(refused == 0) && CK(below == 0) && CK(worstH > 0.5) && CK(maxStreak <= 1) &&
                   CK(dockInside == 0) && CK(docks == 26);
  }
  // A286: the server's bound of the reported throttle (move::SpeedBound, the client's speed integration
  // with the higher throttle of two reports) measured with the real submarine model - random throttle (forward,
  // reverse, stop, engines off), steering, drives into city buildings (pushes), docking flights; a report every 260 ms,
  // checked like the server over MoveWindowMs. Never too far for the reported throttle.
  if (section({"throttleHonest"})) {
    FrontEnd fe(*vfs);
    fe.newPlayer();
    TestWorld world(*vfs);
    world.setCargo(&fe.player.cargo);
    world.setPlayer(&fe.player);
    world.setShip(&fe.player.ship);
    const server::Config dcfg;
    const move::Tolerance tol{dcfg.moveTolerancePercent, dcfg.moveSlackCm + dcfg.movePushCm};
    int reports = 0, flagged = 0;
    double worst = 0;
    std::mt19937 rng(263);
    const auto gates = world.debugCityGates();
    struct Pt { Vec3 p; double reach; int64_t t; };
    auto judge = [&](std::vector<Pt>& hist, const Vec3& q, double reach, int64_t t, const char* what) {
      const Pt* a = &hist.front();
      for (const Pt& h : hist)
        if (h.t <= t - dcfg.moveWindowMs) a = &h;
      const double d = std::hypot(q.x - a->p.x, q.z - a->p.z);
      const double allow = (reach - a->reach) * (100.0 + tol.percent) / 100.0 + tol.slackCm;
      worst = std::max(worst, (d - tol.slackCm) / std::max(1.0, allow - tol.slackCm));
      ++reports;
      if (d > allow && ++flagged <= 5) std::printf("throttleHonest: %s distance %.0f allowed %.0f\n", what, d, allow);
      hist.push_back({q, reach, t});
    };
    for (int cls = 0; cls < int(fe.shipClasses().size()); ++cls) {
      fe.player.shipClass = cls;
      fe.loadShip();
      world.setShip(&fe.player.ship);
      world.setShipClass(cls);
      const ShipClass& sc = fe.shipClasses()[size_t(cls)];
      int vmax = 0, vrev = 0;
      move::maxSpeeds(sc, fe.player, fe.catalog(), false, vmax, vrev);
      for (int run = 0; run < 3; ++run) {
        const TestWorld::DebugGate& gate = gates[size_t(rng() % gates.size())];
        Vec3 nh = gate.normal;
        nh.y = 0;
        nh = nh * (1.0f / std::hypot(nh.x, nh.z));
        const float back = run < 1 ? 6000.0f : 30000.0f;
        const Vec3 p = gate.centre + nh * back;
        const float yaw = run < 1 ? std::atan2(-nh.x, -nh.z) : float(rng() % 628) / 100.0f;
        world.setSubWorldPose(p.x, std::max(gate.centre.y, world.groundHeight(p.x, p.z) + 800), p.z, yaw);
        for (SubAction a : {SubAction::ThrottleUp, SubAction::ThrottleDown, SubAction::Reverse, SubAction::Sink,
                            SubAction::NoseDown, SubAction::YawLeft})
          world.subAction(a, false);
        world.subAction(SubAction::ThrottleUp, true);
        move::SpeedBound b;
        std::vector<Pt> hist{{world.subPos(), 0, 0}};
        int tPrev = world.sub().throttlePercent();
        SubAction held = SubAction::ThrottleUp;
        for (int tick = 0; tick < 50 * 30; ++tick) {
          if (tick % 25 == 0 && (run >= 1 || tick > 50 * 3)) {  // a new throttle / steering input every half second
            world.subAction(held, false);
            const SubAction acts[] = {SubAction::ThrottleUp, SubAction::ThrottleUp, SubAction::ThrottleDown,
                                      SubAction::Reverse, SubAction::Stop, SubAction::YawLeft, SubAction::NoseDown,
                                      SubAction::NoseUp, SubAction::EngineToggle};
            held = acts[rng() % 9];
            world.subAction(held, true);
            if (held == SubAction::Stop || held == SubAction::EngineToggle) {
              world.subAction(held, false);
              held = SubAction::Level;
            }
          }
          world.update(0.02f);
          if ((tick + 1) % 13 == 0) {
            const int t = world.sub().throttlePercent();
            b.step(260, tPrev, t, vmax, vrev);
            tPrev = t;
            judge(hist, world.subPos(), b.reach, int64_t(tick + 1) * 20, "drive");
          }
        }
        world.subAction(held, false);
        world.subAction(SubAction::Stop, true);
        world.subAction(SubAction::Stop, false);
        if (!world.sub().engines)
          world.subAction(SubAction::EngineToggle, true), world.subAction(SubAction::EngineToggle, false);
      }
    }
    // docking flights into every gate (the docking moves the SARAC itself)
    int docks = 0;
    {
      FrontEnd f2(*vfs);
      f2.newPlayer();
      TestWorld w2(*vfs);
      w2.setCargo(&f2.player.cargo);
      w2.setPlayer(&f2.player);
      w2.setShip(&f2.player.ship);
      w2.setShipClass(f2.player.shipClass);
      int vmax = 0, vrev = 0;
      move::maxSpeeds(f2.shipClasses()[size_t(f2.player.shipClass)], f2.player, f2.catalog(), false, vmax, vrev);
      for (const TestWorld::DebugGate& gate : w2.debugCityGates()) {
        Vec3 nh = gate.normal;
        nh.y = 0;
        nh = nh * (1.0f / std::hypot(nh.x, nh.z));
        const Vec3 p = gate.centre + nh * 4000.0f;
        w2.setSubWorldPose(p.x, std::max(gate.centre.y, w2.groundHeight(p.x, p.z) + 800), p.z,
                           std::atan2(-nh.x, -nh.z));
        move::SpeedBound b;
        std::vector<Pt> hist{{w2.subPos(), 0, 0}};
        int tPrev = w2.sub().throttlePercent(), tick = 0;
        auto stepRep = [&]() {
          w2.update(0.02f);
          if (++tick % 13 == 0) {
            const int t = w2.sub().throttlePercent();
            b.step(260, tPrev, t, vmax, vrev);
            tPrev = t;
            judge(hist, w2.subPos(), b.reach, int64_t(tick) * 20, "dock");
          }
        };
        w2.subAction(SubAction::ThrottleUp, true);
        for (int t = 0; t < 600 && !w2.canDock(); ++t) {
          stepRep();
          if (t == 30) w2.subAction(SubAction::ThrottleUp, false);
        }
        w2.subAction(SubAction::ThrottleUp, false);
        if (w2.startDockingIfPossible()) {
          ++docks;
          for (int k = 0; w2.dockableCity() < 0 && k < 200; ++k) stepRep();
        }
        w2.undock(gate.city);
      }
    }
    std::printf("throttleHonest: %d reports, %d too far, worst share %.2f, %d docking flights\n", reports, flagged, worst,
                docks);
    throttleHonestOk = CK(reports > 1000) && CK(flagged == 0) && CK(worst > 0.2) && CK(docks == 26);
  }
  // A288: the server's ram check measured with real clients - a World rams another World (it sees the
  // victim through RemoteSubs with network latency), both report every 260 ms, the server gets the reports and the
  // hit after random latencies and judges the hit with ramVerdict (the reports moved on to the hit's arrival). The
  // honest hit must be a contact and within the limit; the needs (contact excess, impact slack) are printed.
  if (section({"ramHonest"})) {
    using namespace sarac::net;
    using namespace sarac::server;
    MineField mf;
    const bool mfOk = mf.load(vfs->gameDir().string());
    const Config dcfg;
    const RamTolerance tol{dcfg.ramContactSlackCm, dcfg.ramContactSpeedPercent, dcfg.ramImpactSlackCm,
                           dcfg.ramImpactSpeedPercent, dcfg.ramExtrapolateMs, dcfg.ramSpeedWindowMs};
    FrontEnd fe(*vfs), fv(*vfs);
    fe.newPlayer();
    fv.newPlayer();
    TestWorld world(*vfs), otherWorld(*vfs);
    for (auto [eachWorld, eachFront] : {std::pair<TestWorld*, FrontEnd*>{&world, &fe}, {&otherWorld, &fv}}) {
      eachWorld->setCargo(&eachFront->player.cargo);
      eachWorld->setPlayer(&eachFront->player);
      eachWorld->setShip(&eachFront->player.ship);
      eachWorld->setShipClass(eachFront->player.shipClass);
    }
    std::mt19937 rng(265);
    int hits = 0, noContact = 0, over = 0, faceDiff = 0;
    double worstExcess = -1e9, worstImpact = -1e9;
    int64_t sumAmount = 0, sumAllowed = 0;
    const auto gates = world.debugCityGates();
    for (int cls = 0; mfOk && cls < int(fe.shipClasses().size()); ++cls) {
      fe.player.shipClass = cls;
      fe.loadShip();
      fe.installStartTanks();
      world.setShip(&fe.player.ship);
      world.setShipClass(cls);
      const ShipInfo* ri = mf.ship(cls);
      const ShipInfo* vi = mf.ship(fv.player.shipClass);
      if (!ri || !vi) continue;
      for (int run = 0; run < 10; ++run) {
        const TestWorld::DebugGate& gate = gates[size_t(rng() % gates.size())];
        Vec3 nh = gate.normal;
        nh.y = 0;
        nh = nh * (1.0f / std::hypot(nh.x, nh.z));
        Vec3 P = gate.centre + nh * 40000.0f;
        P.y = world.groundHeight(P.x, P.z) + 8000;
        otherWorld.setSubWorldPose(P.x, P.y, P.z, float(rng() % 628) / 100.0f);
        for (SubAction a : {SubAction::ThrottleUp, SubAction::ThrottleDown}) otherWorld.subAction(a, false);
        otherWorld.subAction(SubAction::Stop, true);
        otherWorld.subAction(SubAction::Stop, false);
        const bool victimMoves = run % 3 == 2;
        if (victimMoves) otherWorld.subAction(SubAction::ThrottleUp, true);
        const float ang = float(rng() % 628) / 100.0f, d = 5000.0f + float(rng() % 4000);
        const Vec3 aim{P.x + float(int(rng() % 801) - 400), P.y, P.z + float(int(rng() % 801) - 400)};
        const Vec3 R{P.x + std::sin(ang) * d, P.y + float(int(rng() % 601) - 300), P.z + std::cos(ang) * d};
        world.setSubWorldPose(R.x, R.y, R.z, std::atan2(aim.x - R.x, aim.z - R.z));
        for (SubAction a : {SubAction::ThrottleUp, SubAction::ThrottleDown}) world.subAction(a, false);
        world.subAction(SubAction::Stop, true);
        world.subAction(SubAction::Stop, false);
        world.subAction(SubAction::ThrottleUp, true);
        const int holdUp = 25 + int(rng() % 150);
        RemoteSubs rs;
        struct Q { int64_t at; SubState s; };
        std::deque<Q> toSrvA, toSrvB, toRammer;
        std::optional<SubState> lastA, lastB;
        std::deque<SubState> histA, histB;  // the server's reports (speed window)
        auto topSpeed = [&](const std::deque<SubState>& h, int64_t at) {
          int top = -1;
          for (const SubState& s : h)
            if (s.netTime >= at - tol.speedWindowMs) {
              const int vv[3] = {s.vel[0], s.vel[1], s.vel[2]};
              top = std::max(top, netSpeed(vv));
            }
          return top;
        };
        struct PendingHit { int64_t at; int amount, zone; };
        std::optional<PendingHit> ph;
        const int phaseA = int(rng() % 13), phaseB = int(rng() % 13);
        const int64_t lat = run % 2 ? 300 : 150;  // the highest one-way latency of this run (ms)
        int64_t now = 0;
        bool done = false;
        for (int tick = 0; tick < 50 * 20 && !done; ++tick) {
          now += 20;
          if (tick == holdUp) world.subAction(SubAction::ThrottleUp, false);
          if (victimMoves && tick == 40) otherWorld.subAction(SubAction::ThrottleUp, false);
          world.update(0.02f);
          otherWorld.update(0.02f);
          if ((tick + phaseA) % 13 == 0) {
            SubState s = toSubState(world.ownReport());
            s.netTime = now;
            toSrvA.push_back({now + 30 + int64_t(rng() % (lat - 29)), s});
          }
          if ((tick + phaseB) % 13 == 0) {
            SubState s = toSubState(otherWorld.ownReport());
            s.netTime = now;
            const int64_t l1 = 30 + int64_t(rng() % (lat - 29));
            toSrvB.push_back({now + l1, s});
            toRammer.push_back({now + l1 + 30 + int64_t(rng() % (lat - 29)), s});
          }
          while (!toSrvA.empty() && toSrvA.front().at <= now) {
            lastA = toSrvA.front().s;
            histA.push_back(*lastA);
            toSrvA.pop_front();
          }
          while (!toSrvB.empty() && toSrvB.front().at <= now) {
            lastB = toSrvB.front().s;
            histB.push_back(*lastB);
            toSrvB.pop_front();
          }
          while (!toRammer.empty() && toRammer.front().at <= now) {
            rs.report(toReport(2, toRammer.front().s), now);
            toRammer.pop_front();
          }
          rs.update(now, RemoteSubs::kDropMs, [&](const sarac::RemoteReport& r, const Vec3& p) {
            return world.remoteGroundStep(r.shipClass, r.yaw, r.pitch, r.roll, p);
          });
          std::vector<RemoteSubs::View> views = rs.views();
          for (auto& vw : views) vw.pos = nearestImage(vw.pos, world.subPos());  // main.cpp
          world.setRemoteSubs(views);
          int amount = 0, zone = 0;
          for (const World::RemoteHit& h : world.takeRemoteHits())
            if (h.kind == DamageKind::Collision) {
              amount += h.amount;
              zone = h.zone;
            }
          if (amount > 0 && !ph) ph = PendingHit{now + 30 + int64_t(rng() % (lat - 29)), amount, zone};
          if (ph && ph->at <= now && lastA && lastB) {
            std::vector<RamTrace> ha, hb;
            for (const SubState& s : histA) ha.push_back({{s.pos[0], s.pos[1], s.pos[2]}, {s.vel[0], s.vel[1], s.vel[2]}, s.netTime});
            for (const SubState& s : histB) hb.push_back({{s.pos[0], s.pos[1], s.pos[2]}, {s.vel[0], s.vel[1], s.vel[2]}, s.netTime});
            const RamVerdict nv = ramVerdict(*lastA, *ri, *lastB, *vi, now, tol, &ha, &hb);
            const int sp = std::max(0, topSpeed(histA, now)) + std::max(0, topSpeed(histB, now));
            ++hits;
            sumAmount += ph->amount;
            sumAllowed += std::min(ph->amount, nv.limit);
            const double ex = double(nv.dist - nv.reach) - double(sp) * tol.contactSpeedPercent / 100.0;
            worstExcess = std::max(worstExcess, ex);
            const int div = nv.face == 1 ? 200 : 50;
            worstImpact = std::max(worstImpact, double(ph->amount * div + 0x2ee - nv.impact) -
                                                    double(sp) * tol.impactSpeedPercent / 100.0);
            faceDiff += nv.face != ph->zone;
            if (!nv.contact) ++noContact;
            if (nv.limit < ph->amount) ++over;
            if ((!nv.contact || nv.limit < ph->amount) && noContact + over <= 6)
              std::printf("ramHonest: class %d run %d amount %d limit %d face %d/%d dist %lld reach %lld speeds %d\n", cls,
                          run, ph->amount, nv.limit, ph->zone, nv.face, (long long)nv.dist, (long long)nv.reach, sp);
            done = true;
          }
        }
        if (victimMoves) otherWorld.subAction(SubAction::ThrottleUp, false);
        world.setRemoteSubs({});
      }
    }
    std::printf("ramHonest: %d hits, no contact %d, over the limit %d, face differs %d, amount %lld "
                "allowed %lld, worst contact excess %.0f cm, worst impact need %.0f\n",
                hits, noContact, over, faceDiff, (long long)sumAmount, (long long)sumAllowed,
                worstExcess, worstImpact);
    ramHonestOk = CK(mfOk) && CK(hits >= 20) && CK(noContact == 0) && CK(over == 0);
  }
  // A288: exaggerated rams with the server's tolerances - a slow push claiming a hard hit, a hit from far
  // away that an old fast report does not cover, a speed report older than the window; the honest fast pass inside
  // the window counts
  if (section({"ramCheat"})) {
    using namespace sarac::net;
    using namespace sarac::server;
    MineField mf;
    const bool mfOk = mf.load(vfs->gameDir().string());
    const Config dcfg;
    const RamTolerance tol{dcfg.ramContactSlackCm, dcfg.ramContactSpeedPercent, dcfg.ramImpactSlackCm,
                           dcfg.ramImpactSpeedPercent, dcfg.ramExtrapolateMs, dcfg.ramSpeedWindowMs};
    const ShipInfo* si = mfOk ? mf.ship(0) : nullptr;
    bool slowLimited = false, farRefused = false, staleIgnored = false, windowCounts = false, extrapolated = false;
    if (si) {
      const int64_t now = 100000;
      const int reach = si->radius * 2;
      SubState a, b;  // a heads +z (yaw 0) towards b
      a.pos[0] = b.pos[0] = 500000;
      a.pos[1] = b.pos[1] = 400000;
      a.pos[2] = 500000;
      b.pos[2] = 500000 + reach;
      a.netTime = b.netTime = now - 100;
      a.vel[2] = 150;  // a slow push: at most a few points
      const RamVerdict slow = ramVerdict(a, *si, b, *si, now, tol);
      slowLimited = CK(slow.contact) && CK(slow.limit < 30);
      // the same place 3000 cm farther: no contact, even with a fast report 3 s ago (outside the window)
      SubState far = b;
      far.pos[2] += 3000;
      const std::vector<RamTrace> oldFast{{{a.pos[0], a.pos[1], a.pos[2] - 6000}, {0, 0, 2000}, now - 3000}};
      const RamVerdict fv = ramVerdict(a, *si, far, *si, now, tol, &oldFast, nullptr);
      farRefused = CK(!fv.contact);
      const RamVerdict sv = ramVerdict(a, *si, b, *si, now, tol, &oldFast, nullptr);
      staleIgnored = CK(sv.limit == slow.limit);
      // a fast report 400 ms ago (the collision stopped the SARAC since): its speed counts
      const std::vector<RamTrace> recent{{{a.pos[0], a.pos[1], a.pos[2] - 800}, {0, 0, 2000}, now - 400}};
      const RamVerdict rv = ramVerdict(a, *si, b, *si, now, tol, &recent, nullptr);
      windowCounts = CK(rv.limit > slow.limit) && CK(rv.limit >= 20);
      // moving reports: the gap at the report time closes by the hit's arrival
      SubState c = a, d = b;
      c.pos[2] -= 1500;
      c.vel[2] = 1500;
      c.netTime = now - 900;
      d.netTime = now - 900;
      d.vel[2] = 0;
      const RamVerdict ev = ramVerdict(c, *si, d, *si, now, tol);
      RamTolerance noEx = tol;
      noEx.extrapolateMs = 0;
      const RamVerdict nv = ramVerdict(c, *si, d, *si, now, noEx);
      extrapolated = CK(ev.dist < nv.dist) && CK(ev.contact);
    }
    std::printf("ramCheat: slow %d far %d stale %d window %d extrapolated %d\n", slowLimited, farRefused,
                staleIgnored, windowCounts, extrapolated);
    ramCheatOk = CK(si != nullptr) && slowLimited && farRefused && staleIgnored && windowCounts && extrapolated;
  }
  // A289: the server's flight rules of the weapon entries measured with a real client - a World fires
  // every launcher (light, shock, heavy, harpoon, net; plain, upgrade 2 range / speed, upgrade 4 guided at a foreign
  // SARAC that moves aside) while it turns and changes its throttle; its reports every 260 ms go through
  // weaponLaunch / weaponStep with the limits from its inventory (weaponLimitsOf). No honest entry may be dropped; the
  // needs (launch distance, way, speed, turn) are printed.
  if (section({"weaponHonest"})) {
    using namespace sarac::net;
    using namespace sarac::server;
    const Config dcfg;
    const WeaponTolerance tol{dcfg.weaponLaunchSlackCm, dcfg.weaponLaunchMs, dcfg.weaponPosSlackCm,
                              dcfg.weaponSpeedSlack,    dcfg.weaponTurnSlackMrad, dcfg.weaponRangeSlackCm,
                              dcfg.weaponHoldSlackMs};
    MineField mf;
    const bool mfOk = mf.load(vfs->gameDir().string());
    FrontEnd fe(*vfs);
    TestWorld world(*vfs);
    const Catalog& cat = fe.catalog();
    std::mt19937 rng(266);
    int entries = 0, reports = 0, dropped = 0, guidedTurns = 0, configs = 0;
    std::array<int, 6> why{}, strictWhy{};
    const char* kLaunchers[] = {"LIGHT_TORPEDO_LAUNCHER", "SHOCK_TORPEDO_LAUNCHER", "HEAVY_TORPEDO_LAUNCHER",
                                "HARPOON_LAUNCHER", "NET_ARRAY_LAUNCHER"};
    for (const char* kw : kLaunchers)
      for (int ups : {0, 4, 16, 20}) {  // bit 2 = upgrade 2, bit 4 = upgrade 4
        const CatalogItem* launcher = nullptr;
        for (const CatalogItem& it : cat.items)
          if (it.keyword == kw) launcher = &it;
        if (!launcher || !mfOk) continue;
        fe.newPlayer();
        fe.installStartTanks();
        Player& p = fe.player;
        world.setCargo(&p.cargo);
        world.setPlayer(&p);
        world.setShip(&p.ship);
        world.setShipClass(p.shipClass);
        int anchor = -1;
        if (!cargo::place(p, *launcher, -1, -1, &anchor)) continue;
        int slot = -1;
        for (int k = 1; k <= 4; ++k)
          if (weapons::weaponBay(p, k) == anchor) slot = k;
        if (slot < 0 || !weapons::select(p, cat, slot)) continue;
        bool upOk = true;
        for (int lv : {2, 4})
          if (ups >> lv & 1) upOk = upOk && weapons::applyUpgrade(p, cat, anchor, lv);
        if (!upOk) continue;
        ++configs;
        const ShipInfo* si = mf.ship(p.shipClass);
        const int radius = si ? si->radius : 1000;
        const inv::Items items = inv::itemsOf(p);
        // open sea, 6000 cm above the ground
        const float x = 300.5f + float(rng() % 40), z = 300.5f + float(rng() % 40);
        world.setPose(x, z, 6000, float(rng() % 628) / 100.0f, 0);
        for (SubAction a : {SubAction::ThrottleUp, SubAction::ThrottleDown, SubAction::YawLeft, SubAction::YawRight})
          world.subAction(a, false);
        world.subAction(SubAction::ThrottleUp, true);
        std::map<uint8_t, WeaponTrack> tracks, strict, strictNext;
        int64_t now = 0;
        const int phase = int(rng() % 13);
        Vec3 target, aside;
        bool targetSet = false;
        int shots = 0;
        for (int tick = 0; tick < 50 * 16; ++tick) {
          now += 20;
          if (tick == 60) world.subAction(SubAction::ThrottleUp, false);
          if (tick % 90 == 30) {  // turn left / right / straight in turns
            world.subAction(SubAction::YawLeft, false);
            world.subAction(SubAction::YawRight, false);
            const int r = int(rng() % 3);
            if (r == 0) world.subAction(SubAction::YawLeft, true);
            if (r == 1) world.subAction(SubAction::YawRight, true);
          }
          if (!targetSet) {  // a foreign SARAC ahead, aside, moving aside (guided aim)
            const RemoteReport me = world.ownReport();
            const float yaw = me.yaw;
            target = me.pos + Vec3{std::sin(yaw + 0.3f) * 10000.0f, 1500.0f, std::cos(yaw + 0.3f) * 10000.0f};
            aside = Vec3{std::cos(yaw) * 8.0f, 0, -std::sin(yaw) * 8.0f};
            targetSet = true;
          }
          target = target + aside;
          RemoteSubs::View tv;
          tv.station = 9;
          tv.pos = target;
          tv.fresh = true;
          world.setRemoteSubs({tv});
          if (tick == 75 || tick == 260 || tick == 445) {
            world.fireKey();
            ++shots;
          }
          world.update(0.02f);
          if ((tick + phase) % 13 == 0) {
            SubState s = toSubState(world.ownReport());
            s.netTime = now;
            ++reports;
            const int sv[3] = {s.vel[0], s.vel[1], s.vel[2]};
            const int spd = netSpeed(sv);
            std::map<uint8_t, WeaponTrack> next;
            for (const WeaponEntry& e : s.weapons) {
              {  // the same entry with zero tolerances (the needs): a separate track set
                WeaponTrack z;
                auto zt = strict.find(e.id);
                const WeaponTolerance zero{0, tol.launchMs, 0, 0, 0, 0, tol.holdSlackMs};
                const WeaponVerdict zv = zt != strict.end()
                                             ? (z = zt->second, weaponStep(z, e, s.pos, radius, spd, now, zero))
                                             : weaponLaunch(e, s.pos, radius, spd, now,
                                                            weaponLimitsOf(items, cat, e.type, false), zero, false, z);
                if (zv != WeaponVerdict::Ok) ++strictWhy[size_t(zv)];
                strictNext[e.id] = z;  // follow the reported flight either way
              }
              WeaponTrack tr;
              WeaponVerdict v;
              auto it = tracks.find(e.id);
              if (it != tracks.end() && (it->second.type == e.type ||
                                         (it->second.type == WeaponType::NetPackage && e.type == WeaponType::Net))) {
                tr = it->second;
                const float d0[3] = {tr.dir[0], tr.dir[1], tr.dir[2]};
                v = weaponStep(tr, e, s.pos, radius, spd, now, tol);
                if (v == WeaponVerdict::Ok && tr.lim.guided &&
                    d0[0] * tr.dir[0] + d0[1] * tr.dir[1] + d0[2] * tr.dir[2] < 0.9995f)
                  ++guidedTurns;
              } else {
                ++entries;
                v = weaponLaunch(e, s.pos, radius, spd, now, weaponLimitsOf(items, cat, e.type, false), tol, false, tr);
              }
              if (v != WeaponVerdict::Ok) {
                ++dropped;
                ++why[size_t(v)];
                if (dropped <= 40)
                  std::printf("weaponHonest: %s ups %d type %d id %d verdict %d t %lld speed %d toSub %.0f radius %d new %d\n", kw, ups, int(e.type),
                              e.id, int(v), (long long)now, e.speed,
                              std::sqrt(double(e.pos[0] - s.pos[0]) * (e.pos[0] - s.pos[0]) + double(e.pos[1] - s.pos[1]) * (e.pos[1] - s.pos[1]) + double(e.pos[2] - s.pos[2]) * (e.pos[2] - s.pos[2])),
                              radius, int(it == tracks.end()));
                continue;
              }
              next[e.id] = tr;
            }
            tracks.swap(next);
            strict.swap(strictNext);
            strictNext.clear();
          }
        }
        world.setRemoteSubs({});
      }
    std::printf("weaponHonest: %d configs, %d entries, %d reports, %d dropped (launch %d speed %d way %d turn %d range %d), "
                "%d guided turns; without tolerances: launch %d speed %d way %d turn %d range %d\n",
                configs, entries, reports, dropped, why[1], why[2], why[3], why[4], why[5], guidedTurns, strictWhy[1],
                strictWhy[2], strictWhy[3], strictWhy[4], strictWhy[5]);
    weaponHonestOk = CK(configs >= 12) && CK(entries >= 30) && CK(dropped == 0) && CK(guidedTurns > 0);
  }
  // A289: forged weapon flights against the rules - a torpedo starting far from its SARAC, faster than
  // its launcher, jumping, an unguided one turning, a guided one turning faster than sin1024(2) per tick, one beyond
  // its range; the honest flight of the same entries passes
  if (section({"weaponCheat"})) {
    using namespace sarac::net;
    using namespace sarac::server;
    const WeaponTolerance tol;
    const int32_t sub[3] = {500000, 400000, 500000};
    const int radius = 1000;
    WeaponLimits light{6000, 25000, false, false, false}, guided{6000, 25000, true, false, false};
    auto entry = [&](int32_t dz, float yaw, int speed, int32_t dx = 0) {
      WeaponEntry e;
      e.type = WeaponType::LightTorpedo;  // the light torpedo in every case here
      e.id = 7;
      e.pos[0] = sub[0] + dx;
      e.pos[1] = sub[1];
      e.pos[2] = sub[2] + dz;
      e.yaw = packAngle(yaw);
      e.speed = uint16_t(speed);
      e.maxSpeed = 6000;
      return e;
    };
    WeaponTrack tr;
    const bool far =
        weaponLaunch(entry(30000, 0, 3000), sub, radius, 0, 0, light, tol, false, tr) == WeaponVerdict::Launch;
    const bool fast =
        weaponLaunch(entry(600, 0, 9000), sub, radius, 0, 0, light, tol, false, tr) == WeaponVerdict::Speed;
    // honest: start 600 ahead at 3000, 260 ms later (13 ticks: speed 3130, way <= 13 * 62.6)
    bool honest = weaponLaunch(entry(600, 0, 3000), sub, radius, 0, 0, light, tol, false, tr) == WeaponVerdict::Ok;
    WeaponTrack t2 = tr;
    honest = honest && weaponStep(t2, entry(600 + 790, 0, 3130), sub, radius, 0, 260, tol) == WeaponVerdict::Ok;
    WeaponTrack t3 = tr;
    const bool jump = weaponStep(t3, entry(600 + 3000, 0, 3130), sub, radius, 0, 260, tol) == WeaponVerdict::Way;
    WeaponTrack t4 = tr;
    const bool speedUp = weaponStep(t4, entry(600 + 790, 0, 6000), sub, radius, 0, 260, tol) == WeaponVerdict::Speed;
    WeaponTrack t5 = tr;
    const bool unguidedTurn =
        weaponStep(t5, entry(600 + 780, 0.2f, 3130, 100), sub, radius, 0, 260, tol) == WeaponVerdict::Turn;
    // guided: after the hold (1000 ms at the SARAC) 13 ticks may turn 13 * 0.0127 = 0.165 rad, not 0.5
    WeaponTrack g;
    bool gHonest = weaponLaunch(entry(600, 0, 3000), sub, radius, 0, 0, guided, tol, false, g) == WeaponVerdict::Ok;
    gHonest = gHonest && weaponStep(g, entry(600, 0, 3000), sub, radius, 0, 1700, tol) == WeaponVerdict::Ok;  // held
    gHonest = gHonest && weaponStep(g, entry(600 + 790, 0, 3520), sub, radius, 0, 1960, tol) == WeaponVerdict::Ok;
    WeaponTrack g2 = g;
    gHonest =
        gHonest && weaponStep(g2, entry(600 + 1500, 0.15f, 4000, 100), sub, radius, 0, 2220, tol) == WeaponVerdict::Ok;
    WeaponTrack g3 = g;
    const bool guidedTurn =
        weaponStep(g3, entry(600 + 1500, 0.5f, 4000, 300), sub, radius, 0, 2220, tol) == WeaponVerdict::Turn;
    // range: 25000 + 500; an unguided torpedo at full speed for 5 s (30000 cm) is past it
    WeaponTrack r = tr;
    r.speed = 6000;
    WeaponVerdict rv = WeaponVerdict::Ok;
    for (int k = 1; k <= 20 && rv == WeaponVerdict::Ok; ++k)
      rv = weaponStep(r, entry(600 + k * 1560, 0, 6000), sub, radius, 0, k * 260, tol);
    const bool range = rv == WeaponVerdict::Range;
    std::printf("weaponCheat: far %d fast %d honest %d jump %d speedUp %d unguidedTurn %d guided %d/%d range %d\n", far,
                fast, honest, jump, speedUp, unguidedTurn, gHonest, guidedTurn, range);
    weaponCheatOk = CK(far) && CK(fast) && CK(honest) && CK(jump) && CK(speedUp) && CK(unguidedTurn) && CK(gHonest) &&
                    CK(guidedTurn) && CK(range);
  }
  // A289: the escort path bound measured with a real client - police boats of every city attack a World
  // (hit by it) that flees, circles, climbs or dives; the attacked client's escort entries (every 260 ms, World::
  // policeEscorts) reach the server after random latencies (30..300 ms) and go through escortBound from the attack
  // start. No honest entry may be corrected; the needs (horizontal / vertical) are printed.
  if (section({"policeHonest"})) {
    using namespace sarac::net;
    using namespace sarac::server;
    const Config dcfg;
    const EscortTolerance tol{dcfg.escortTolerancePercent, dcfg.escortSlackCm, dcfg.escortLiftCm};
    std::mt19937 rng(2661);
    int runs = 0, entries = 0, corrected = 0, attacks = 0;
    double worstH = 0, worstV = 0;  // the largest way beyond the movement (cm)
    for (int run = 0; run < 12; ++run) {
      TestWorld world(*vfs);
      Player pl;
      pl.ship.load(*vfs);
      world.setPlayer(&pl);
      world.setShip(&pl.ship);
      const auto& boats = world.police().boats();
      if (boats.size() != 32) break;
      const int bi = (run % 4) * 8 + int(rng() % 8);
      const PoliceBoat& b = boats[size_t(bi)];
      const Vec3 at = b.toWorld(float(int(rng() % 8001) - 4000), b.offset + 6000 + float(rng() % 4000));
      world.setPose(world.worldToCellX(at.x), world.worldToCellZ(at.z), 2000 + float(rng() % 4000),
                    float(rng() % 628) / 100.0f, 0);
      for (int i = 0; i < 5; ++i) world.update(0.02f);
      world.debugHitPolice(bi, 50);
      const int mode = run % 4;  // 0 flee at full speed, 1 circle, 2 climb, 3 dive and turn
      world.subAction(SubAction::ThrottleUp, true);
      if (mode == 1 || mode == 3) world.subAction(SubAction::YawLeft, true);
      if (mode == 2) world.subAction(SubAction::Climb, true);
      if (mode == 3) world.subAction(SubAction::Sink, true);
      const int lat = run % 2 ? 300 : 150;
      struct Arr { int64_t at; int boat; int32_t pos[3]; };
      std::vector<Arr> queue;
      std::map<int, std::pair<std::array<int32_t, 3>, int64_t>> rec;  // the server's record: place, time
      int64_t now = 0;
      const int phase = int(rng() % 13);
      bool started = false;
      for (int tick = 0; tick < 50 * 25; ++tick) {
        now += 20;
        if (tick == 80) world.subAction(SubAction::ThrottleUp, false);
        world.update(0.02f);
        const PoliceBoat& bb = world.police().boats()[size_t(bi)];
        if (!started && bb.state == 2) {  // 0x29 with the start place
          started = true;
          ++attacks;
          Arr a{now + 30 + int64_t(rng() % (lat - 29)), -1, {wrapWorld(bb.pos.x), int32_t(bb.pos.y), wrapWorld(bb.pos.z)}};
          queue.push_back(a);
        }
        if (started && (tick + phase) % 13 == 0) {
          const int64_t arrive = now + 30 + int64_t(rng() % (lat - 29));
          for (const World::EscortOut& e : world.policeEscorts())
            if ((e.city - 1) * 8 + e.boat == bi)
              queue.push_back({arrive, bi, {wrapWorld(e.pos.x), int32_t(e.pos.y), wrapWorld(e.pos.z)}});
        }
        std::stable_sort(queue.begin(), queue.end(), [](const Arr& a, const Arr& b) { return a.at < b.at; });
        while (!queue.empty() && queue.front().at <= now) {
          Arr a = queue.front();
          queue.erase(queue.begin());
          if (a.boat < 0) {
            rec[bi] = {{a.pos[0], a.pos[1], a.pos[2]}, a.at};
            continue;
          }
          auto it = rec.find(bi);
          if (it == rec.end()) continue;  // before the start reached the server: the server drops it (not attacking)
          ++entries;
          const int32_t from[3] = {it->second.first[0], it->second.first[1], it->second.first[2]};
          const int64_t dt = a.at - it->second.second;
          int32_t to[3] = {a.pos[0], a.pos[1], a.pos[2]};
          if (escortBound(from, dt, to, tol)) ++corrected;
          const double hd = std::hypot(double(wrapDelta(from[0], a.pos[0])), double(wrapDelta(from[2], a.pos[2])));
          worstH = std::max(worstH, hd - double(kPoliceChaseFast) * double(dt) / 1000.0);
          worstV = std::max(worstV, std::abs(double(a.pos[1] - from[1])) - double(kPoliceClimb) * double(dt) / 1000.0);
          it->second = {{to[0], to[1], to[2]}, a.at};
        }
      }
      ++runs;
    }
    std::printf("policeHonest: %d runs, %d attacks, %d escort entries, %d corrected, worst beyond the movement: "
                "horizontal %.0f cm, vertical %.0f cm\n", runs, attacks, entries, corrected, worstH, worstV);
    policeHonestOk = CK(runs == 12) && CK(attacks >= 10) && CK(entries >= 500) && CK(corrected == 0);
  }
  // A293: the server runs the attacking boats and flies their torpedoes - measured with a real client.
  // A World is attacked by a boat of every city (hit by it) while it stands, flees, circles, climbs or dives; the
  // server's copy of the boat (policeChaseAdvance with the server's game data) follows its reports after a latency of
  // 30..300 ms and decides the shots; the client gets each PoliceFire 0..200 ms later (World::policeFire) and the
  // server flies the shot (policeShot / towerAdvance). A sure hit without a client hit must never happen.
  if (section({"policeShotHonest"})) {
    using namespace sarac::net;
    using namespace sarac::server;
    const Config dcfg;
    const TowerTolerance tol{dcfg.towerHitMarginCm, dcfg.towerLaunchLagMs, dcfg.towerLaunchWindowMs,
                             dcfg.towerLaunchStepMs, dcfg.towerOthersCm, dcfg.towerTraceGapMs};
    GameData gd;
    const bool gdOk = gd.load(vfs->gameDir().string(), false);
    MineField mf;
    const bool mfOk = mf.load(vfs->gameDir().string());
    TowerEnv env;
    env.probe = [&](const torpedo_sim::Flight& f, Vec3 pts[10], bool obj[10], bool& ground) {
      return gd.torpedoProbe(f, pts, obj, ground);
    };
    env.chase = [&](PoliceBoat& b, const Vec3& v) { gd.policeChase(b, v); };
    std::mt19937 rng(2710);
    int runs = 0, attacks = 0, shots = 0, clientHits = 0, sure = 0, matched = 0, falseSure = 0, unsure = 0, miss = 0;
    int reportsOk = 0;
    for (int run = 0; run < 40 && gdOk && mfOk; ++run) {
      TestWorld world(*vfs);
      Player pl;
      pl.ship.load(*vfs);
      world.setPlayer(&pl);
      world.setShip(&pl.ship);
      world.setNetDepth(true);
      const ShipInfo* si = mf.ship(pl.shipClass);
      const auto& boats = world.police().boats();
      if (boats.size() != 32 || !si) break;
      const int bi = (run % 4) * 8 + int(rng() % 8);
      const PoliceBoat& b0 = boats[size_t(bi)];
      const Vec3 at = b0.toWorld(float(int(rng() % 8001) - 4000), b0.offset + 6000 + float(rng() % 4000));
      world.setPose(world.worldToCellX(at.x), world.worldToCellZ(at.z), 2000 + float(rng() % 4000),
                    float(rng() % 628) / 100.0f, 0);
      for (int i = 0; i < 5; ++i) world.update(0.02f);
      world.debugHitPolice(bi, 50);
      const int mode = run % 5;  // 0 stands, 1 flees, 2 circles, 3 climbs, 4 dives and turns
      if (mode) world.subAction(SubAction::ThrottleUp, true);
      if (mode == 2 || mode == 4) world.subAction(SubAction::YawLeft, true);
      if (mode == 3) world.subAction(SubAction::Climb, true);
      if (mode == 4) world.subAction(SubAction::Sink, true);
      const int lat = 30 + int(rng() % 271), lagTicks = int(rng() % 11);
      std::vector<VictimPoint> sent, trace;  // all reports / those the server has
      std::vector<int64_t> sentAt;
      SubState last{};
      PoliceChase pc;
      bool started = false;
      std::vector<sarac::server::TowerShot> sims;
      struct Pending { int64_t at; Vec3 pos, dir; };
      std::vector<Pending> pending;
      std::vector<int64_t> hitsAt;
      int64_t now = 0;
      const int phase = int(rng() % 13);
      for (int tick = 0; tick < 50 * 30; ++tick) {
        now += 20;
        if (tick == 80 && mode) world.subAction(SubAction::ThrottleUp, false);
        for (size_t k = 0; k < pending.size();)
          if (pending[k].at <= now) {
            world.policeFire(bi / 8 + 1, bi % 8, pending[k].pos, pending[k].dir);
            pending.erase(pending.begin() + long(k));
          } else {
            ++k;
          }
        world.update(0.02f);
        for (const World::EnvHit& e : world.takeEnvHits()) {
          if (e.source != 5) continue;
          hitsAt.push_back(now);
          reportsOk += e.ref == bi && e.kind == kPoliceTorpedoType && e.amount == kPoliceTorpedoDamage && e.zone <= 6;
        }
        const PoliceBoat& bb = world.police().boats()[size_t(bi)];
        if (!started && bb.state == 2) {  // 0x29: the server's copy starts here; the client fires no more itself
          started = true;
          ++attacks;
          world.setNetRefineries(true);
          gd.policeBoat(bi, pc.b);
          pc.boat = bi;
          pc.b.pos = bb.pos;
          pc.b.dir = bb.dir;
          pc.b.state = 2;
          pc.b.pitch = std::asin(std::clamp(bb.dir.y, -1.0f, 1.0f));
          pc.t = now;
        }
        if ((tick + phase) % 13 == 0) {
          last = toSubState(world.ownReport());
          sent.push_back({{last.pos[0], last.pos[1], last.pos[2]}, now});
          sentAt.push_back(now + lat);
        }
        bool newReport = false;
        while (trace.size() < sent.size() && sentAt[trace.size()] <= now) {
          trace.push_back(sent[trace.size()]);
          newReport = true;
        }
        if (!started || !newReport) continue;
        const VictimPoint& tv = trace.back();
        (void)tv;
        for (auto& sm : sims)
          towerAdvance(sm, trace, unpackAngle(last.yaw), unpackAngle(last.pitch), unpackAngle(last.roll), last.flags,
                       *si, env, tol);
        const bool inFlight = std::any_of(sims.begin(), sims.end(), [](const sarac::server::TowerShot& x) {
          return x.result == TowerResult::Flying;
        });
        Vec3 fp, fd;
        int64_t ft = 0;
        if (!world.destroyed() && policeChaseAdvance(pc, trace, inFlight, env.chase, tol.maxGapMs, fp, fd, ft)) {
          ++shots;
          PoliceBoat shotBoat = pc.b;
          shotBoat.pos = fp;
          shotBoat.dir = fd;
          sims.push_back(policeShot(bi, shotBoat, now, tol));
          pending.push_back({now + lagTicks * 20, fp, fd});
        }
        if (world.destroyed()) break;
      }
      ++runs;
      clientHits += int(hitsAt.size());
      std::vector<bool> used(hitsAt.size(), false);
      for (const auto& sm : sims) {
        if (sm.result == TowerResult::Hit) {
          ++sure;
          const int64_t ht = sm.flights[sm.flights.size() / 2].t;
          bool ok = false;
          for (size_t k = 0; k < hitsAt.size() && !ok; ++k)
            if (!used[k] && std::llabs(hitsAt[k] - ht) <= 1500) used[k] = ok = true;
          if (ok) ++matched;
          else {
            ++falseSure;
            std::printf("policeShotHonest: false sure hit - run %d boat %d mode %d lat %d lag %d\n", run, bi, mode, lat,
                        lagTicks * 20);
          }
        } else if (sm.result == TowerResult::Miss) {
          ++miss;
        } else {
          ++unsure;
        }
      }
    }
    std::printf("policeShotHonest: %d runs, %d attacks, %d shots, client hits %d, server sure %d (matched %d, false %d), "
                "miss %d, unsure/open %d, reports ok %d\n",
                runs, attacks, shots, clientHits, sure, matched, falseSure, miss, unsure, reportsOk);
    policeShotHonestOk = CK(gdOk) && CK(mfOk) && CK(runs == 40) && CK(attacks >= 30) && CK(shots >= 40) &&
                         CK(falseSure == 0) && CK(clientHits >= 10) && CK(matched * 2 >= clientHits) &&
                         CK(reportsOk == clientHits);
  }
  // the shared torpedo flight (game/torpedo_sim.h) - World's torpedoes (a guided tower torpedo at the
  // turning SARAC, an unguided torpedo, a harpoon) flown alongside with torpedo_sim::step from the same start: the same
  // place, direction, speed and way every tick; the shared box test equals Submarine::insideBox
  if (section({"torpedoSim"})) {
    int ticks = 0, differ = 0, cases = 0;
    for (int kind = 0; kind < 3; ++kind) {
      TestWorld world(*vfs);
      Player pl;
      pl.ship.load(*vfs);
      world.setPlayer(&pl);
      world.setShip(&pl.ship);
      world.setPose(300.5f, 300.5f, 6000, 0.3f, 0);
      world.update(0.02f);
      world.subAction(SubAction::ThrottleUp, true);
      world.subAction(SubAction::YawLeft, true);
      for (int i = 0; i < 40; ++i) world.update(0.02f);
      const Vec3 me = world.subPos();
      if (kind == 0) world.debugTowerTorpedo(me + Vec3{12000, 300, 4000});
      else
        world.debugFireTorpedo(me + Vec3{6000, 0, -3000}, Vec3{-0.6f, 0.0f, 0.8f}, 10,
                               kind == 1 ? WeaponType::LightTorpedo : WeaponType::Harpoon);
      const torpedo_sim::Flight* wf = world.debugTorpedoFlight(0);
      if (!wf) continue;
      ++cases;
      torpedo_sim::Flight f = *wf;
      for (int i = 0; i < 150; ++i) {
        world.update(0.02f);
        wf = world.debugTorpedoFlight(0);
        if (!wf) break;  // ended (ground, range, hit)
        const Vec3 target = world.subPos();
        torpedo_sim::step(f, kind == 0, kind == 2, kind == 0 ? &target : nullptr);
        ++ticks;
        const bool same = f.pos.x == wf->pos.x && f.pos.y == wf->pos.y && f.pos.z == wf->pos.z && f.speed == wf->speed &&
                          f.travelled == wf->travelled && f.dI[0] == wf->dI[0] && f.dI[1] == wf->dI[1] &&
                          f.dI[2] == wf->dI[2];
        if (!same) {
          if (differ < 3)
            std::printf("torpedoSim: kind %d tick %d (%.0f %.0f %.0f) vs (%.0f %.0f %.0f) speed %d/%d\n", kind, i, f.pos.x,
                        f.pos.y, f.pos.z, wf->pos.x, wf->pos.y, wf->pos.z, f.speed, wf->speed);
          ++differ;
          f = *wf;  // follow on from the world's state
        }
      }
    }
    // the box test: Submarine::insideBox and torpedo_sim::insideBox with its frame
    Submarine sub;
    sub.pos = {1000, 2000, 3000};
    sub.yaw = 0.7f;
    sub.pitch = -0.2f;
    double r[3], u[3], fw[3];
    sub.frame(r, u, fw);
    const int box[6] = {380, -380, 120, -200, 805, -700};
    int boxSame = 0;
    std::mt19937 rng(268);
    for (int k = 0; k < 2000; ++k) {
      const Vec3 p{1000.0f + float(int(rng() % 2001) - 1000), 2000.0f + float(int(rng() % 801) - 400),
                   3000.0f + float(int(rng() % 2001) - 1000)};
      boxSame += sub.insideBox(p) == torpedo_sim::insideBox(box, sub.pos, r, u, fw, p);
    }
    std::printf("torpedoSim: %d cases, %d ticks, %d differ, box test %d/2000\n", cases, ticks, differ, boxSame);
    torpedoSimOk = CK(cases == 3) && CK(ticks >= 200) && CK(differ == 0) && CK(boxSame == 2000);
  }
  // A291: the server's flight of the tower torpedoes measured with a real client - a World is shot at
  // by towers of every refinery (plain, guided 0x10, heavy 0x20, both) while it stands, cruises or turns; its reports
  // every 260 ms drive towerAdvance with the server's game data. A sure hit where the client was not hit must never
  // happen (it would cost an honest player); the share of the client's hits the server is sure of is printed.
  if (section({"towerHonest"})) {
    using namespace sarac::net;
    using namespace sarac::server;
    const Config dcfg;
    const TowerTolerance tol{dcfg.towerHitMarginCm, dcfg.towerLaunchLagMs, dcfg.towerLaunchWindowMs,
                             dcfg.towerLaunchStepMs, dcfg.towerOthersCm, dcfg.towerTraceGapMs};
    GameData gd;
    const bool gdOk = gd.load(vfs->gameDir().string(), false);
    MineField mf;
    const bool mfOk = mf.load(vfs->gameDir().string());
    FrontEnd fe(*vfs);
    TestWorld world(*vfs);
    world.setNetDepth(true);
    const RefineryData& rd = world.refineries();
    std::mt19937 rng(269);
    int shots = 0, clientHits = 0, sure = 0, both = 0, falseSure = 0, unsure = 0, miss = 0, missedHit = 0, faceSame = 0;
    int amountOk = 0;
    const int kUps[5] = {0, 0x10, 0x20, 0x30, 0x14};
    for (int sc = 0; sc < 160 && gdOk && mfOk; ++sc) {
      const int ri = int(rng() % rd.refineries.size());
      const Refinery& rf = rd.refineries[size_t(ri)];
      std::vector<int> tps;
      for (int j = 0; j < int(rf.places.size()); ++j)
        if (rf.places[size_t(j)].torpedo) tps.push_back(j);
      if (tps.empty()) continue;
      const int k = tps[rng() % tps.size()];
      const int ups = kUps[sc % 5];
      fe.newPlayer();
      fe.installStartTanks();
      Player& p = fe.player;
      world.setCargo(&p.cargo);
      world.setPlayer(&p);
      world.setShip(&p.ship);
      world.setShipClass(p.shipClass);
      const ShipInfo* si = mf.ship(p.shipClass);
      if (!si) continue;
      const RefineryPlace& pl = rf.places[size_t(k)];
      const float a = float(rng() % 6283) / 1000.0f, d = 3000.0f + float(rng() % 15000);
      const float x = float(pl.x) + std::sin(a) * d, z = float(pl.z) + std::cos(a) * d;
      world.setPose(world.worldToCellX(x), world.worldToCellZ(z), 400.0f + float(rng() % 2500), float(rng() % 360), 0);
      for (SubAction s : {SubAction::ThrottleUp, SubAction::ThrottleDown, SubAction::YawLeft, SubAction::YawRight})
        world.subAction(s, false);
      const int mode = int(rng() % 3);  // 0 stands, 1 cruises, 2 cruises and turns
      if (mode) world.subAction(SubAction::ThrottleUp, true);
      if (mode == 2) world.subAction(rng() % 2 ? SubAction::YawLeft : SubAction::YawRight, true);
      world.takeEnvHits();
      std::vector<VictimPoint> trace;
      sarac::server::TowerShot sim;
      SubState last{};
      bool fired = false, clientHit = false;
      int clientFace = -1, clientAmount = 0;
      int64_t now = 0;
      const int phase = int(rng() % 13);
      const int lagTicks = int(rng() % 11);  // the client launches 0..200 ms after the server's TowerFire
      TowerEnv env;
      env.launch = [&](int r, int pk, int up, const Vec3& target, torpedo_sim::Flight& f, int& dmg) {
        return gd.towerLaunch(r, pk, up, target, f, dmg);
      };
      env.probe = [&](const torpedo_sim::Flight& f, Vec3 pts[10], bool obj[10], bool& ground) {
        return gd.torpedoProbe(f, pts, obj, ground);
      };
      for (int tick = 0; tick < 50 * 12; ++tick) {
        now += 20;
        if (tick == 40) sim = towerShot(ri, k, ups, now - 20, tol);  // the server's TowerFire
        if (tick == 40 + lagTicks) {
          if (mode) world.subAction(SubAction::ThrottleUp, false);
          fired = world.towerFire(ri, k, ups);  // the launch takes the place before this update
          if (fired) ++shots;
        }
        world.update(0.02f);
        for (const World::EnvHit& e : world.takeEnvHits()) {
          if (e.source != 1) continue;  // collisions
          clientHit = true;
          clientFace = e.zone;
          clientAmount = e.amount;
          amountOk += e.source == 1 && e.ref == ri && e.kind == DamageKind::Tower;
        }
        if ((tick + phase) % 13 == 0 || tick == 0) {
          last = toSubState(world.ownReport());
          last.netTime = now;
          trace.push_back({{last.pos[0], last.pos[1], last.pos[2]}, now});
          if (fired)
            towerAdvance(sim, trace, unpackAngle(last.yaw), unpackAngle(last.pitch), unpackAngle(last.roll), last.flags,
                         *si, env, tol);
        }
        if (fired && tick > 60 && world.towerTorpedoes() == 0 && sim.result != TowerResult::Flying) break;
      }
      if (!fired) continue;
      clientHits += clientHit;
      if (sim.result == TowerResult::Hit) {
        ++sure;
        if (clientHit) {
          ++both;
          faceSame += sim.face == clientFace && sim.damage == clientAmount;
        } else {
          ++falseSure;
          std::printf("towerHonest: false sure hit - refinery %d place %d ups 0x%x mode %d dist %.0f\n", ri, k, ups, mode, d);
        }
      } else if (sim.result == TowerResult::Miss) {
        ++miss;
        if (clientHit) ++missedHit;
      } else {
        ++unsure;
      }
    }
    world.setPlayer(nullptr);
    std::printf("towerHonest: %d shots, client hits %d, server sure %d (both %d, face/damage equal %d), false sure %d, "
                "miss %d (client hit %d), unsure %d, reports ok %d\n",
                shots, clientHits, sure, both, faceSame, falseSure, miss, missedHit, unsure, amountOk);
    towerHonestOk = CK(gdOk) && CK(mfOk) && CK(shots >= 100) && CK(falseSure == 0) && CK(clientHits >= 20) &&
                    CK(both * 2 >= clientHits) && CK(amountOk == clientHits);
  }
  // A292: the server's crash bounds measured with a real client - a World dives into the seabed (nose
  // down, sinking, full throttle) or runs at refineries; its reports every 260 ms go through objectCrashLower /
  // groundCrashLower with the server's game data. A bound above the damage the client took in that interval must never
  // happen; the share of the client's hits the server proves and the highest velocity change per second without a
  // contact (CrashVelChange) are printed.
  if (section({"crashHonest"})) {
    using namespace sarac::net;
    using namespace sarac::server;
    const Config dcfg;
    const CrashTolerance tol{dcfg.crashStopSlack, dcfg.crashContactCm, dcfg.crashGapMs, dcfg.crashVelChange,
                             dcfg.crashGroundCm};
    GameData gd;
    const bool gdOk = gd.load(vfs->gameDir().string(), false);
    MineField mf;
    const bool mfOk = mf.load(vfs->gameDir().string());
    FrontEnd fe(*vfs);
    TestWorld world(*vfs);
    world.setNetDepth(true);
    const RefineryData& rd = world.refineries();
    CrashEnv env;
    env.solid = [&](const Vec3& p) { return gd.insideObjectNet(p.x, p.y, p.z); };
    env.ground = [&](float x, float z) { return gd.groundHeight(x, z); };
    env.normal = [&](float x, float z) { return gd.groundNormal(x, z); };
    std::mt19937 rng(270);
    int runs = 0, objHits = 0, groundHits = 0, objProved = 0, groundProved = 0, falseObj = 0, falseGround = 0;
    double maxChange = 0;
    for (int sc = 0; sc < 240 && gdOk && mfOk; ++sc) {
      fe.newPlayer();
      fe.installStartTanks();
      Player& p = fe.player;
      world.setCargo(&p.cargo);
      world.setPlayer(&p);
      world.setShip(&p.ship);
      world.setShipClass(p.shipClass);
      const ShipInfo* si = mf.ship(p.shipClass);
      if (!si) continue;
      int vmax = 0, vrev = 0;
      move::maxSpeeds(world.shipClassData(), p, fe.catalog(), true, vmax, vrev);
      const int kind = sc % 2;  // 0 seabed, 1 refinery
      for (int a = 0; a < int(SubAction::Count); ++a) world.subAction(SubAction(a), false);
      if (kind == 0) {
        world.setPose(300.5f + float(rng() % 400), 300.5f + float(rng() % 400), 600.0f + float(rng() % 3500),
                      float(rng() % 360), 0);
      } else {
        const Refinery& rf = rd.refineries[rng() % rd.refineries.size()];
        const float a = float(rng() % 6283) / 1000.0f, d = 4000.0f + float(rng() % 6000);
        const float x = float(rf.x) + std::sin(a) * d, z = float(rf.z) + std::cos(a) * d;
        const float yawDeg = std::atan2(float(rf.x) - x, float(rf.z) - z) * 57.2958f + float(int(rng() % 21) - 10);
        world.setPose(world.worldToCellX(x), world.worldToCellZ(z), 300.0f + float(rng() % 1500), yawDeg, 0);
      }
      world.update(0.02f);
      world.takeEnvHits();
      world.subAction(SubAction::ThrottleUp, true);
      if (kind == 0) {
        world.subAction(SubAction::NoseDown, true);
        if (rng() % 2) world.subAction(SubAction::Sink, true);
      }
      struct Hit { int64_t t; int source, amount; };
      std::vector<Hit> hits;
      std::vector<CrashReport> reps;
      int64_t now = 0;
      const int phase = int(rng() % 13);
      Vec3 lastVel{};
      bool lastFree = false;
      for (int tick = 0; tick < 50 * 7; ++tick) {
        now += 20;
        if (tick == 60) world.subAction(SubAction::ThrottleUp, false);
        if (kind == 0 && tick == 25 + int(rng() % 40)) world.subAction(SubAction::NoseDown, false);
        world.update(0.02f);
        for (const World::EnvHit& e : world.takeEnvHits()) hits.push_back({now, e.source, e.amount});
        const RemoteReport me = world.ownReport();
        const bool free = !world.sub().groundContact && !world.sub().blocked;
        if (free && lastFree) {
          const Vec3 dv = me.vel - lastVel;
          maxChange = std::max(maxChange, double(std::sqrt(dv.x * dv.x + dv.y * dv.y + dv.z * dv.z)) * 50.0);
        }
        lastVel = me.vel;
        lastFree = free;
        if ((tick + phase) % 13 == 0) {
          const SubState s = toSubState(me);
          CrashReport r;
          r.pos = {s.pos[0], s.pos[1], s.pos[2]};
          r.vel = {s.vel[0], s.vel[1], s.vel[2]};
          r.yaw = unpackAngle(s.yaw);
          r.pitch = unpackAngle(s.pitch);
          r.roll = unpackAngle(s.roll);
          r.t = now;
          r.flags = s.flags;
          reps.push_back(r);
        }
        if (world.destroyed()) break;
      }
      ++runs;
      for (const Hit& h : hits) (h.source == 4 ? groundHits : objHits) += 1;
      int64_t lastGround = -1000000;  // the server knows the client's ground hits from its reports (EnvHit 4)
      for (size_t i = 1; i < reps.size(); ++i) {
        for (const Hit& h : hits)
          if (h.source == 4 && h.t <= reps[i - 1].t) lastGround = std::max(lastGround, h.t);
        const int ob = objectCrashLower(reps[i - 1], reps[i], si->box, vmax, vrev, env, tol);
        const int gb = groundCrashLower(reps[i - 1], reps[i], si->box, env, tol, lastGround);
        auto took = [&](int source) {
          int m = 0;
          for (const Hit& h : hits)
            if (h.source == source && h.t > reps[i - 1].t - 20 && h.t <= reps[i].t) m = std::max(m, h.amount);
          return m;
        };
        if (ob > 0) {
          const int t2 = took(2);
          if (t2 >= ob) ++objProved;
          else {
            ++falseObj;
            std::printf("crashHonest: object bound %d, client %d (run %d, report %zu)\n", ob, t2, sc, i);
          }
        }
        if (gb > 0) {
          const int t4 = took(4);
          if (t4 >= gb) ++groundProved;
          else {
            ++falseGround;
            std::printf("crashHonest: ground bound %d, client %d (run %d, report %zu)\n", gb, t4, sc, i);
          }
        }
      }
    }
    world.setPlayer(nullptr);
    std::printf("crashHonest: %d runs, client object hits %d (proved %d, false %d), ground hits %d (proved %d, false %d), "
                "velocity change without contact up to %.0f cm/s per s\n",
                runs, objHits, objProved, falseObj, groundHits, groundProved, falseGround, maxChange);
    crashHonestOk = CK(gdOk) && CK(mfOk) && CK(runs >= 200) && CK(falseObj == 0) && CK(falseGround == 0) &&
                    CK(objHits > 0) && CK(groundHits > 0) && CK(objProved > 0) && CK(groundProved > 0) &&
                    CK(maxChange <= dcfg.crashVelChange);
  }
  // A283: the server's referee of animal collisions measured with the real model - a World attacked
  // online (it asks with the animal's pose, the grant comes after the round trip), its reports every 100 ms reach the
  // referee (ram_check chaseTarget / chaseInAnimal, chase::step) after a random latency. The referee must never find a
  // certain contact the client does not report as its collision within ContactGraceMs (a false forced hit)
  if (section({"animalHonest"})) {
    using namespace sarac::net;
    using namespace sarac::server;
    FrontEnd fe(*vfs);
    fe.newPlayer();
    TestWorld world(*vfs);
    world.setCargo(&fe.player.cargo);
    world.setPlayer(&fe.player);
    world.setShip(&fe.player.ship);
    world.setNetRefineries(true);
    world.setNetDepth(true);  // online: the pressure damage is the server's
    world.setOwnStation(3);
    MineField mf;
    const bool mfOk = mf.load(vfs->gameDir().string());
    AnimalRules rules;
    const bool rulesOk = rules.load(Config{}.economyDir);
    const auto& d = world.animalData();
    std::vector<int> att;
    for (int i = 0; i < int(d.animals().size()); ++i) {
      const AnimalType& ty = d.types()[size_t(d.animals()[size_t(i)].type)];
      if (ty.attack && !ty.group && ty.damagePts > 0 && world.animalOb(d.animals()[size_t(i)].type)) att.push_back(i);
    }
    std::mt19937 rng(261);
    int runs = 0, clientHits = 0, contacts = 0, falseForced = 0, unseen = 0, moving = 0, restarts = 0, silentFound = 0;
    int64_t worstFind = 0;  // a quiet collision: the referee's contact after the client's collision (ms)
    int64_t worstGap = -1000000;  // client collision at the server - the referee's contact (ms)
    double worstDev = 0;
    for (int cls = 0; mfOk && rulesOk && !att.empty() && cls < int(fe.shipClasses().size()); ++cls) {
      fe.player.shipClass = cls;
      fe.loadShip();
      fe.installStartTanks();  // without oxygen it would suffocate
      world.setShip(&fe.player.ship);
      world.setShipClass(cls);
      const ShipInfo* si = mf.ship(cls);
      if (!si) continue;
      for (int run = 0; run < 6; ++run) {
        const int pick = att[size_t(rng() % att.size())];
        Vec3 a;
        world.animalPos(pick, a);
        const AnimalType& pty = d.types()[size_t(d.animals()[size_t(pick)].type)];
        const float ang = float(rng() % 628) / 100.0f;
        const float dist = float(pty.attackDistance) * (0.15f + 0.25f * float(rng() % 100) / 100.0f);
        const float px = a.x + std::sin(ang) * dist, pz = a.z + std::cos(ang) * dist;
        const float py = std::max(a.y, world.groundHeight(px, pz) + 1500.0f);
        world.setPose(world.worldToCellX(px), world.worldToCellZ(pz), py - world.groundHeight(px, pz),
                      float(rng() % 628) / 100.0f, 0);
        world.debugSub().resetMotion();
        for (auto& an : const_cast<Animals&>(d).animals()) {  // a clean board: no attack, no hold
          an.state = 0;
          an.noAttack = false;
          an.target = 0;
        }
        (void)world.takeAnimalNet();
        int64_t T = 0;
        int subj = -1;
        World::AnimalNet ask;
        for (int k = 0; k < 100 && subj < 0; ++k) {
          world.update(0.02f);
          T += 20;
          for (const auto& n : world.takeAnimalNet())
            if (n.kind == AnimalNetKind::AttackAsk && subj < 0) {
              subj = n.animal;
              ask = n;
            }
        }
        if (subj < 0) continue;
        ++runs;
        const int lat = 30 + int(rng() % 120);  // one way
        Animal sim = d.animals()[size_t(subj)];
        const int32_t ref[3] = {wrapWorld(ask.pos.x), 0, wrapWorld(ask.pos.z)};
        const int p0[3] = {0, int(ask.pos.y), 0}, d0[3] = {int(ask.dir.x), int(ask.dir.y), int(ask.dir.z)};
        for (int k = 0; k < 3; ++k) {
          sim.pos[k] = sim.fp[k] = sim.ret[k] = p0[k];
          sim.dir[k] = d0[k];
          sim.fp[3 + k] = d0[k];
        }
        sim.state = 1;
        sim.target = 0;
        const ObModel& aob = *world.animalOb(sim.type);
        const auto g = [&](float x, float z) {
          return world.groundHeight(float(wrapWorld(float(ref[0]) + x)), float(wrapWorld(float(ref[2]) + z)));
        };
        int64_t simMs = T + lat, contact = -1, clientHit = -1;  // the request reaches the server after lat
        const int64_t grantAt = T + 2 * lat;
        bool granted = false, ended = false;
        int64_t startAt = -1, startT = 0;
        World::AnimalNet startPose;
        const bool drive = run % 2 == 1;
        moving += drive;
        std::deque<std::pair<int64_t, SubState>> wire;
        SubState seen;
        bool hasSeen = false;
        for (int f = 0; f < 3000 && !ended; ++f) {
          if (drive && granted) {
            world.debugSub().setAction(SubAction::ThrottleUp, f % 50 < 5);
            world.debugSub().setAction(SubAction::YawLeft, f % 200 < 30);
          }
          world.update(0.02f);
          T += 20;
          if (!granted && T >= grantAt) {
            world.applyAnimalAttack(AnimalAttackKind::Granted, subj, 3, 0);
            granted = true;
          }
          for (const auto& n : world.takeAnimalNet()) {
            if (n.kind == AnimalNetKind::AttackEnded && n.animal == subj) {
              ended = true;
              if (n.value == 1) clientHit = T;
            }
            // the start of the client's chase (AnimalAttack ChaseStarted) reaches the referee later
            if (n.kind == AnimalNetKind::ChaseStarted && n.animal == subj) {
              startAt = T + lat;
              startT = T;
              startPose = n;
            }
          }
          if (startAt >= 0 && T >= startAt) {  // Server::onAnimalAttack case 5
            const int sp[3] = {wrapDelta(ref[0], wrapWorld(startPose.pos.x)), int(startPose.pos.y),
                               wrapDelta(ref[2], wrapWorld(startPose.pos.z))};
            for (int k = 0; k < 3; ++k) {
              sim.pos[k] = sim.fp[k] = sim.ret[k] = sp[k];
              sim.dir[k] = int(k == 0 ? startPose.dir.x : k == 1 ? startPose.dir.y : startPose.dir.z);
              sim.fp[3 + k] = sim.dir[k];
            }
            simMs = startT;
            contact = -1;
            startAt = -1;
            ++restarts;
          }
          if (f % 5 == 0) {
            SubState st = toSubState(world.ownReport());
            st.netTime = T;
            wire.emplace_back(T + lat, st);
          }
          while (!wire.empty() && wire.front().first <= T) {
            seen = wire.front().second;
            hasSeen = true;
            wire.pop_front();
          }
          while (hasSeen && simMs + 20 <= T) {
            simMs += 20;
            int tg[3];
            chaseTarget(seen, ref, simMs, tg);
            chase::step(sim, tg, g);
            if (contact < 0 && chaseInAnimal(seen, *si, ref, simMs, sim.pos, sim.dir, aob, rules.contactMarginCm))
              contact = simMs;
          }
          if (granted && world.animalState(subj) == 1) {
            const Animal& ca = d.animals()[size_t(subj)];
            const double dx = wrapDelta(ref[0], wrapWorld(float(ca.pos[0]))) - sim.pos[0],
                         dy = double(ca.pos[1]) - sim.pos[1], dz = wrapDelta(ref[2], wrapWorld(float(ca.pos[2]))) - sim.pos[2];
            worstDev = std::max(worstDev, std::sqrt(dx * dx + dy * dy + dz * dz));
          }
          if (contact >= 0 && T - lat - contact > rules.contactGraceMs) break;  // the server's grace is over
        }
        if (drive) {
          world.debugSub().setAction(SubAction::ThrottleUp, false);
          world.debugSub().setAction(SubAction::YawLeft, false);
        }
        // the same attack with a client that keeps its collision quiet: the referee follows on (the SARAC stays where
        // the collision was) and must find the contact
        if (clientHit >= 0 && contact < 0) {
          Animal sil = sim;
          int64_t sMs = simMs, found = -1;
          SubState last = toSubState(world.ownReport());
          last.netTime = T;
          for (int k = 0; k < 1500 && found < 0; ++k) {  // 30 s
            sMs += 20;
            int tg[3];
            chaseTarget(last, ref, sMs, tg);
            chase::step(sil, tg, g);
            if (chaseInAnimal(last, *si, ref, sMs, sil.pos, sil.dir, aob, rules.contactMarginCm)) found = sMs;
          }
          if (found >= 0) {
            ++silentFound;
            worstFind = std::max<int64_t>(worstFind, found - clientHit);
          } else {
            std::printf("animalHonest: class %d run %d animal %d - a quiet collision not found\n", cls, run, subj);
          }
        }
        clientHits += clientHit >= 0;
        contacts += contact >= 0;
        if (clientHit >= 0 && contact < 0) ++unseen;
        if (contact >= 0) {
          const int64_t arrive = clientHit >= 0 ? clientHit + lat : INT64_MAX / 4;
          worstGap = std::max(worstGap, arrive == INT64_MAX / 4 ? int64_t(999999) : arrive - contact);
          if (arrive - contact > rules.contactGraceMs) {
            ++falseForced;
            std::printf("animalHonest: class %d run %d animal %d contact %lld client %lld lat %d\n", cls, run, subj,
                        (long long)contact, (long long)clientHit, lat);
          }
        }
      }
    }
    std::printf("animalHonest: %d attacks (%d driving, %d restarts), %d client collisions, %d referee contacts, %d unseen, "
                "%d false forced, worst gap %lld ms, worst deviation %.0f cm; quiet collisions found %d (latest %lld ms after)\n",
                runs, moving, restarts, clientHits, contacts, unseen, falseForced, (long long)worstGap, worstDev, silentFound,
                (long long)worstFind);
    animalHonestOk = CK(mfOk) && CK(rulesOk) && CK(runs >= 20) && CK(restarts >= runs - runs / 20) && CK(clientHits >= runs / 2) &&
                     CK(falseForced == 0) && CK(silentFound == clientHits - contacts);
  }
}
