// Self test: the other SARACs online
#include "core/math_constants.h"
#include "selftest/common.h"

void runNetSubs() {
  // foreign SARACs on the sonar (FUN_00528af0 range, FUN_00526c50 colour) and as solid objects
  // for the own SARAC (FUN_004b66a0: own damage with the station as the shooter, impact damage for it, 3000 ms lock);
  // codec of the noise (+0x178) and the PlayerInfo city bits
  if (section({"netSubs"})) {
    using namespace sarac::net;
    auto pi = decodePlayerInfo(encode(PlayerInfo{4, 2, 0x05, 0x02, "Ada", 7}));
    SubState ss;
    ss.noise = 77;
    auto sb = decodeSubState(encode(ss));
    const bool codec = pi && pi->city == 2 && pi->cityFlags == 5 && pi->beaconFlags == 2 && pi->name == "Ada" &&
                       pi->rank == 7 && sb &&
                       sb->noise == 77 && toReport(1, *sb).noise == 77;
    TestWorld world(*vfs);
    FrontEnd fa(*vfs);
    fa.newPlayer();
    fa.installStartTanks();
    world.setCargo(&fa.player.cargo);
    world.setPlayer(&fa.player);
    world.setShip(&fa.player.ship);
    world.setPose(300.5f, 300.5f, 1500, 0, 0);
    world.update(0.02f);
    const RemoteReport own = world.ownReport();
    const int* fw = world.debugSub().fwdRow();
    const Vec3 fwd{fw[0] / 1024.0f, fw[1] / 1024.0f, fw[2] / 1024.0f};
    // sonar: noise 100 -> reach clamp(sens, 25, 150) * 500; noise 1 -> 12500; a quiet one at 20000 is not shown
    RemoteSubs::View v;
    v.station = 7;
    v.pos = own.pos + fwd * 6000.0f;
    v.fresh = true;
    v.city = 2;
    v.noise = 100;
    RemoteSubs::View q = v;
    q.station = 8;
    q.pos = own.pos + fwd * 20000.0f + Vec3{0, 0, 0};
    q.noise = 1;
    world.setRemoteSubs({v, q});
    std::vector<uint16_t> fb(640 * 480, 0);
    world.debugRenderSonar();
    const int shown = world.remoteOnSonar();
    // colours: same main city blue, pirate red, beacon bit of the own city blue, city bit red, else green; FFA red
    world.setHomeCity("Gabriel", 2);
    const int home = world.homeSelId();
    RemoteSubs::View c = v;
    const int other = home == 1 ? 2 : 1;
    c.city = home;
    const bool same = world.debugRemoteSonarColour(c) == 0x001F;
    c.city = 5;
    const bool pirate = world.debugRemoteSonarColour(c) == 0xF800;
    c.city = other;
    const bool neutral = world.debugRemoteSonarColour(c) == 0x07E0;
    c.beaconFlags = 1 << (home - 1);
    const bool beacon = world.debugRemoteSonarColour(c) == 0x001F;
    c.beaconFlags = 0;
    c.cityFlags = 1 << (home - 1);
    const bool flagged = world.debugRemoteSonarColour(c) == 0xF800;
    // ramming: full speed into the foreign SARAC ahead
    v.pos = own.pos + fwd * 4000.0f;
    world.setRemoteSubs({v});
    world.takeRemoteHits();
    auto damageSum = [&] {  // every device's damage (units of 1/10000)
      long long t = 0;
      for (int sl = 0; sl < 64; ++sl)
        if (const auto* d = fa.player.ship.device(sl)) t += d->damage;
      return t;
    };
    const long long hull0 = damageSum();
    world.debugSub().setAction(SubAction::ThrottleUp, true);
    std::vector<World::RemoteHit> rams;
    int steps = 0;
    for (; steps < 1500 && rams.empty(); ++steps) {
      world.update(0.02f);
      for (const auto& h : world.takeRemoteHits()) rams.push_back(h);
    }
    const bool rammed = rams.size() == 1 && rams[0].station == 7 && rams[0].kind == DamageKind::Collision &&
                        rams[0].amount > 0 && damageSum() > hull0;
    // the same station again within 3000 ms: no damage either side
    const long long hull1 = damageSum();
    int again = 0;
    for (int i = 0; i < 100; ++i) {
      world.update(0.02f);
      again += int(world.takeRemoteHits().size());
    }
    const bool locked = again == 0 && damageSum() == hull1;
    world.setCombatWars(2, 1);
    c.cityFlags = 0;
    c.city = home;
    const bool ffa = world.debugRemoteSonarColour(c) == 0xF800;
    // state bits and docking messages through the codec
    SubState fs;
    fs.flags = SubState::Quiet | SubState::DockDevice | SubState::Capsule;
    auto fsd = decodeSubState(encode(fs));
    SubState badF;
    badF.flags = 1u << 21;  // not a known bit (bits 9..13 Blind..Turning: 14/15, 16..19 guns, 270: 20)
    const RemoteReport fr = fsd ? toReport(1, *fsd) : RemoteReport{};
    const DockRequest dq{5, {1, -2, 3}, {0, 0, -1024}, {0, 1024, 0}};
    auto dqd = decodeDockRequest(encode(dq));
    DockRequest dqBad = dq;
    dqBad.fwd[0] = 2000;
    const bool codec2 = CK(fsd && fr.quiet && fr.dockDevice && fr.capsule) && CK(!decodeSubState(encode(badF))) &&
                        CK(dqd && *dqd == dq) && CK(!decodeDockRequest(encode(dqBad))) &&
                        CK(decodeDockAccept(encode(DockAccept{9}))->station == 9) &&
                        CK(decodeDockRelease(encode(DockRelease{4}))->station == 4);
    // sonar (FUN_00528af0): an escape capsule (+0x270) and the sonar artifact (+0x278) are never shown
    {
      const Vec3 p0 = world.ownReport().pos;
      RemoteSubs::View cv = v, qv = v;
      cv.pos = qv.pos = p0 + fwd * 6000.0f;
      cv.capsule = true;
      qv.quiet = true;
      qv.station = 9;
      world.setRemoteSubs({cv, qv});
      world.debugRenderSonar();
    }
    const int hidden = world.remoteOnSonar();
    // the shared rules (game/ram_sim.h): FUN_004bf6b0, relative speed, faces, the docking nose, the docking pose
    const int fz[3] = {0, 0, 1024}, bz[3] = {0, 0, -1024};
    const bool rules = CK(impactDamage(750, 1) == 0) && CK(impactDamage(1150, 1) == 2) && CK(impactDamage(1150, 2) == 8) &&
                       CK(ramImpact(1000, fz, 500, bz) == (fx::length3(1500 * 1024, 0, 0) >> 10)) &&
                       CK(std::abs(ramImpact(1000, fz, 500, bz) - 1500) <= 2) && CK(ramImpact(1000, fz, 1000, fz) == 0);
    RamBody rb;
    rb.box = {500, -500, 300, -300, 1000, -1000};
    rb.radius = 1200;
    rb.dockZ = 1600;
    const int front[3] = {0, 0, 1500}, back[3] = {0, 0, -1500}, nosePt[3] = {0, 0, 1300}, wide[3] = {450, 0, 1300};
    int ln[3], lw[3];
    rb.local(nosePt, ln);
    rb.local(wide, lw);
    const bool faces = CK(ramFace(rb, front, bz) == 1) && CK(ramFace(rb, back, fz) == 2) &&
                       CK(!ramBoxTest(rb, ln, false, true));
    rb.dockOut = true;
    const bool nose = CK(ramBoxTest(rb, ln, false, true)) && CK(ramFace(rb, front, bz) == 1) &&
                      CK(ramBoxTest(rb, ln, true, false)) && CK(!ramBoxTest(rb, lw, true, false));
    const int o0[3] = {0, 0, 0}, sx[3] = {1024, 0, 0}, uy[3] = {0, 1024, 0};
    const DockPose dpz = dockPose(o0, sx, uy, fz, {0, 0, 805}, {10, 20, 805});
    const bool pose = CK(dpz.pos[0] == 10 && dpz.pos[1] == -20 && dpz.pos[2] == 1610) && CK(dpz.fwd[2] == -1024) &&
                      CK(dpz.up[1] == 1024);
    // head-on (FUN_004b66a0 0x4b7552..): standing still, it comes at 2000 cm/s -> impact 2000 for both, nose point (mode
    // 1) and its front face (mode 1): (2000 - 750) / 200 = 6 each
    TestWorld wa(*vfs), wb(*vfs);
    wa.setPose(300.5f, 300.5f, 1500, 0, 0);
    wb.setPose(300.5f, 300.5f, 1500, 0, 0);
    wa.update(0.02f);
    wb.update(0.02f);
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
    wa.setRemoteSubs({hv});
    wa.debugRam(0, 8);
    const auto hh = wa.takeRemoteHits();
    const std::string hmsg = wa.popMessage();
    const bool headOn = CK(hh.size() == 1 && hh[0].station == 7 && hh[0].amount == 6 && hh[0].zone == 1 &&
                           hh[0].kind == DamageKind::Collision) &&
                        CK(hmsg.find("Schaden 6") != std::string::npos);
    // docking to another player: A (station 3) touches B (station 5) nose first, both devices out, no damage
    wa.setOwnStation(3);
    wb.setOwnStation(5);
    const bool devices = wa.toggleDockingDevice(false) && wb.toggleDockingDevice(false);
    RemoteSubs::View bv;
    bv.station = 5;
    bv.pos = ra.pos + af * 1700.0f;
    bv.yaw = ra.yaw + kPiF;
    bv.fresh = true;
    bv.dockDevice = true;
    RemoteSubs::View av;
    av.station = 3;
    av.pos = ra.pos;
    av.yaw = ra.yaw;
    av.fresh = true;
    av.dockDevice = true;
    wa.setRemoteSubs({bv});
    wb.setRemoteSubs({av});
    wa.takeRemoteHits();
    wa.debugRam(0, 8);
    auto ma = wa.takeDockMessages();
    const bool asking = CK(wa.playerDockState() == 1) && CK(ma.size() == 1 && ma[0].kind == 0 && ma[0].station == 5) &&
                        CK(wa.takeRemoteHits().empty());
    bool docked = false, frozen = false, undocked = false, timeout = false;
    if (asking) {
      wb.dockRequestFrom(3, ma[0].pose);
      auto mb = wb.takeDockMessages();
      const Vec3 bp = wb.ownReport().pos;
      wa.dockAcceptFrom(5);
      docked = CK(wb.playerDockState() == 2 && wb.playerDockPartner() == 3) && CK(mb.size() == 1 && mb[0].kind == 1) &&
               CK(std::fabs(bp.x - float(ma[0].pose.pos[0])) < 2 && std::fabs(bp.z - float(ma[0].pose.pos[2])) < 2) &&
               CK(wa.playerDockState() == 2 && wa.playerDockPartner() == 5);
      const Vec3 a0 = wa.ownReport().pos;
      wa.debugSub().setAction(SubAction::ThrottleUp, true);
      for (int i = 0; i < 50; ++i) wa.update(0.02f);
      wa.debugSub().setAction(SubAction::ThrottleUp, false);
      const Vec3 a1 = wa.ownReport().pos;
      frozen = CK(wa.playerDockState() == 2) && CK(std::fabs(a1.x - a0.x) + std::fabs(a1.z - a0.z) < 1);
      // B pulls its device in (FUN_004bef40 -> FUN_004c06e0): 0xB8 to A, both free
      wb.toggleDockingDevice(false);
      auto rel = wb.takeDockMessages();
      if (rel.size() == 1 && rel[0].kind == 2 && rel[0].station == 3) wa.dockReleaseFrom(5);
      undocked = CK(wb.playerDockState() == 0) && CK(wa.playerDockState() == 0) && CK(rel.size() == 1);
      // no answer: after 3000 ms back to 0 and 300 / 1024 of the forward row back
      wa.debugRam(0, 8);
      wa.takeDockMessages();
      const Vec3 t0 = wa.ownReport().pos;
      for (int i = 0; i < 149; ++i) wa.update(0.02f);
      const bool waiting = wa.playerDockState() == 1;
      for (int i = 0; i < 3; ++i) wa.update(0.02f);
      const Vec3 t1 = wa.ownReport().pos;
      const float back = (t0.x - t1.x) * af.x + (t0.y - t1.y) * af.y + (t0.z - t1.z) * af.z;
      timeout = CK(waiting) && CK(wa.playerDockState() == 0) && CK(back > 280 && back < 320);
    }
    netSubsOk = CK(codec) && CK(shown == 1) && CK(same) && CK(pirate) && CK(neutral) && CK(beacon) && CK(flagged) &&
                CK(rammed) && CK(locked) && CK(ffa) && codec2 && CK(hidden == 0) && rules && faces && nose && pose &&
                headOn && CK(devices) && asking && docked && frozen && undocked && timeout;
    std::printf("netSubs: sonar %d, rammed after %d ticks (%zu hits, amount %d, hull %d -> %d), %s\n", shown, steps,
                rams.size(), rams.empty() ? 0 : rams[0].amount, int(hull0), int(hull1), netSubsOk ? "ok" : "FAIL");
  }
}
