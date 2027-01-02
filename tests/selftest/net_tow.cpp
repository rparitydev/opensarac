// Self test: towing online
#include "core/math_constants.h"
#include "selftest/common.h"

void runNetTow() {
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
    TestWorld wa(*vfs), wb(*vfs);
    auto setup = [](TestWorld& world, FrontEnd& front) {
      world.setCargo(&front.player.cargo);
      world.setPlayer(&front.player);
      world.setShip(&front.player.ship);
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
    // fingerprint of the tow, kingpin and winch state of both sides at every exchange (--verbose): compared before and
    // after moving code, it must not change
    uint64_t towHash = 1469598103934665603ull;
    auto mixT = [&](int64_t x) { towHash = (towHash ^ uint64_t(x)) * 1099511628211ull; };
    auto snap = [&](TestWorld& world, uint16_t other) {
      const Submarine& s = world.sub();
      mixT(int64_t(s.pos.x * 16));
      mixT(int64_t(s.pos.y * 16));
      mixT(int64_t(s.pos.z * 16));
      mixT(std::lround(s.yaw * 10000));
      mixT(std::lround(s.pitch * 10000));
      mixT(std::lround(s.roll * 10000));
      mixT(world.towing());
      mixT(world.towHooked());
      mixT(world.towedBy());
      mixT(world.towAttached());
      mixT(world.towTarget());
      mixT(world.towPending());
      mixT(world.winchOn());
      mixT(world.kingpinOut());
      mixT(world.kingpinSpeed());
      mixT(world.kingpinDistance());
      int ax = 0, ay = 0;
      world.winchAim(ax, ay);
      mixT(ax);
      mixT(ay);
      if (auto tv = world.towView(other)) {
        mixT(int64_t(tv->pos.x * 16));
        mixT(int64_t(tv->pos.y * 16));
        mixT(int64_t(tv->pos.z * 16));
        mixT(std::lround(tv->yaw * 10000));
        mixT(tv->attached);
      }
    };
    int snaps = 0;
    auto exchange = [&] {
      snap(wa, 5);
      snap(wb, 3);
      ++snaps;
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
    hv.yaw = ra.yaw + kPiF;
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
      toB = toB ||
            (h.station == 5 && (h.amount == 24 || h.amount == 25) && h.zone == 2 && h.kind == DamageKind::Collision);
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
      TestWorld wc(*vfs);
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
      NetRig rig(2);
      auto& srv = rig.srv;
      bool up = rig.start(cfg, 30008);
      if (up) {
        auto& ts2 = rig.ts;
        auto& cl = rig.cl;
        auto& inbox = rig.inbox;
        auto pump = [&](auto done, int limit) { return rig.pump(done, limit); };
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
    if (gVerbose) std::printf("netTowTrack: %d exchanges, %016llx\n", snaps, (unsigned long long)towHash);
  }
}
