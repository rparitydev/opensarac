// Self test: weapon copies and weapons online
#include "selftest/common.h"

void runNetWeapons() {
  // stepInfo entries of the own weapons, copies of foreign weapons, 0x0F, codec; friend tag of a
  // Smart mine from the time it was laid
  // fingerprint of the weapon copies (--verbose): every type, one kingpin, the catch-up by the report age, 300 ticks of
  // 20 ms; compared before and after moving code, it must not change
  if (section({"weaponCopyTrack"})) {
    TestWorld world(*vfs);
    FrontEnd fa(*vfs);
    fa.newPlayer();
    fa.installStartTanks();
    world.setCargo(&fa.player.cargo);
    world.setPlayer(&fa.player);
    world.setShip(&fa.player.ship);
    world.setPose(300.5f, 300.5f, 1500, 0, 0);
    world.update(0.02f);
    world.setOwnStation(3);
    const Vec3 me = world.ownReport().pos;
    RemoteSubs::View v;
    v.station = 7;
    v.pos = me + Vec3{30000, 0, 0};
    v.yaw = 0.5f;
    world.setRemoteSubs({v});
    const Vec3 o = v.pos;
    World::RemoteWeapons r{7, 1000, 700, {}};
    const WeaponType types[] = {WeaponType::LightTorpedo, WeaponType::HeavyTorpedo, WeaponType::Harpoon,
                                WeaponType::NetPackage,   WeaponType::Net,          WeaponType::ShockTorpedo};
    for (int k = 0; k < 6; ++k)
      r.steps.push_back({types[k], uint8_t(k + 1), o + Vec3{0, 500.0f * float(k), 2000}, Vec3{0.6f, 0, 0.8f}, 1000 + 300 * k,
                         6000, 0.1f * float(k)});
    KingpinStep ks;
    ks.id = 9;
    ks.speed = 200;
    ks.dist = 800;
    r.kingpin = ks;
    world.launcherShotFrom(7, WeaponType::HeavyTorpedo, 2, true, false);
    world.syncRemoteWeapons({r});
    uint64_t h = 1469598103934665603ull;
    auto mix = [&](int64_t x) { h = (h ^ uint64_t(x)) * 1099511628211ull; };
    auto state = [&]() {
      for (const auto& c : world.weaponCopies()) {
        mix(toByte(c.type));
        mix(int64_t(c.pos.x * 16));
        mix(int64_t(c.pos.y * 16));
        mix(int64_t(c.pos.z * 16));
        mix(c.speed);
        mix(c.hidden);
        mix(c.netPhase * 100000 + c.netT);
        mix(c.netDist);
        mix(c.pkgDist);
        mix(c.launched * 2 + c.aimed);
      }
      for (const auto& k : world.kingpinCopies()) {
        mix(int64_t(k.pos.x * 16));
        mix(int64_t(k.pos.y * 16));
        mix(int64_t(k.pos.z * 16));
        mix(k.speed);
        mix(k.dist);
        mix(k.shown);
      }
    };
    state();
    const size_t n0 = world.weaponCopies().size();
    for (int t = 0; t < 300; ++t) {
      world.debugTickWeaponCopies(1);
      state();
    }
    r.netTime = 2000;
    r.ageMs = 100;
    r.steps.resize(2);
    world.syncRemoteWeapons({r});
    state();
    world.remoteWeaponEnded(7, WeaponType::LightTorpedo, 1, o);
    world.ownerLeft(7);
    state();
    std::printf("weaponCopyTrack: %zu copies, bubbles %d, explosions %d, %016llx\n", n0, world.copyBubbles(),
                world.copyExplosions(), (unsigned long long)h);
    weaponCopyTrackOk = CK(n0 == 6) && CK(world.weaponCopies().empty());
  }
  if (section({"netWeapons"})) {
    using namespace sarac::net;
    SubState st;
    st.weapons = {{WeaponType::LightTorpedo, 1, {1, 2, 3}, 100, -200, 3000, 6000},
                  {WeaponType::Net, 63, {4, 5, 6}, 0, 0, 0, 0}};
    auto sd = decodeSubState(encode(st));
    SubState badT = st, badI = st;
    // 13 well-formed entries (encode itself stops at 12): count byte patched, one more 22-byte entry appended
    SubState twelve;
    twelve.weapons.assign(12, st.weapons[0]);
    std::vector<uint8_t> many = encode(twelve);
    const size_t countAt = encode(SubState{}).size() - 1;
    many[countAt] = 13;
    const std::vector<uint8_t> last(many.end() - 22, many.end());
    many.insert(many.end(), last.begin(), last.end());
    badT.weapons[0].type = WeaponType{4};  // no weapon has type 4
    badI.weapons[0].id = 64;
    Sightings sg{{{3, st}}};
    auto sgd = decodeSightings(encode(sg));
    auto we = decodeWeaponEnded(encode(WeaponEnded{9, WeaponType::Harpoon, 7, {10, -20, 30}}));
    const bool codec = CK(sd && *sd == st) && CK(!decodeSubState(many)) && CK(!decodeSubState(encode(badT))) &&
                       CK(!decodeSubState(encode(badI))) && CK(sgd && sgd->subs[0].state == st) &&
                       CK(we && we->station == 9 && we->pos[1] == -20) &&
                       CK(!decodeWeaponEnded(encode(WeaponEnded{0, WeaponType::Harpoon, 0, {}}))) &&
                       CK(!decodeWeaponEnded(encode(WeaponEnded{0, WeaponType{0x80}, 1, {}})));
    // direction through the bridge (yaw / pitch packed)
    WeaponStep ws{WeaponType::HeavyTorpedo, 9, {100, 200, 300}, Vec3{0.6f, 0.0f, 0.8f}, 2500, 9000};
    const WeaponStep back = toStep(toEntry(ws));
    const bool bridge = back.type == WeaponType::HeavyTorpedo && back.id == 9 && std::fabs(back.dir.x - 0.6f) < 1e-3f &&
                        std::fabs(back.dir.z - 0.8f) < 1e-3f && back.speed == 2500 && back.maxSpeed == 9000;

    TestWorld world(*vfs);
    FrontEnd fa(*vfs);
    fa.newPlayer();
    fa.installStartTanks();
    world.setCargo(&fa.player.cargo);
    world.setPlayer(&fa.player);
    world.setShip(&fa.player.ship);
    world.setPose(300.5f, 300.5f, 1500, 0, 0);
    world.update(0.02f);
    const Vec3 me = world.ownReport().pos;
    // own torpedo: one stepInfo entry with running number, 0x0F when it ends
    world.debugFireTorpedo(me + Vec3{0, 0, 2000}, {0, 0, 1}, 10);
    const RemoteReport rep = world.ownReport();
    const bool own = rep.weapons.size() == 1 && rep.weapons[0].type == WeaponType::LightTorpedo &&
                     rep.weapons[0].id >= 1 && rep.weapons[0].speed == 3000;
    const uint8_t firedId = own ? rep.weapons[0].id : 0;
    std::vector<WeaponGone> gone;
    for (int k = 0; k < 1000 && gone.empty(); ++k) {
      world.update(0.02f);
      gone = world.takeWeaponsGone();
    }
    const bool end = gone.size() == 1 && gone[0].id == firedId && gone[0].type == WeaponType::LightTorpedo &&
                     world.ownReport().weapons.empty();
    // copies: created from a report, caught up by its age, moved on, hidden at the own SARAC, removed when missing
    const Vec3 far = me + Vec3{20000, 0, 0};
    World::RemoteWeapons r1{7, 1000, 100, {{WeaponType::LightTorpedo, 4, far, {0, 0, 1}, 3000, 6000}}};
    world.syncRemoteWeapons({r1});
    const auto& cp = world.weaponCopies();
    const bool made = cp.size() == 1 && cp[0].station == 7 && cp[0].pos.z > far.z + 200 && cp[0].pos.z < far.z + 400 &&
                      !cp[0].hidden;
    const float z1 = made ? cp[0].pos.z : 0;
    world.update(0.1f);
    const bool moves = cp.size() == 1 && cp[0].pos.z > z1 + 200 && cp[0].speed > 3000;
    World::RemoteWeapons old = r1;
    old.netTime = 500;
    old.steps[0].pos = far + Vec3{0, 0, 50000};
    world.syncRemoteWeapons({old});  // older report: ignored
    const bool ignoreOld = cp.size() == 1 && cp[0].pos.z < far.z + 2000;
    World::RemoteWeapons r2{7, 2000, 0, {{WeaponType::LightTorpedo, 4, me, {0, 0, 1}, 0, 0}}};
    world.syncRemoteWeapons({r2});
    world.update(0.02f);
    const bool hides = cp.size() == 1 && cp[0].hidden;
    World::RemoteWeapons r3{7, 3000, 0, {{WeaponType::NetPackage, 5, far, {1, 0, 0}, 1000, 2000}}};
    world.syncRemoteWeapons({r3});
    // A215: the torpedo copy missing from the newer report keeps flying (FUN_004a28a0 removes none)
    const bool replaced = cp.size() == 2 && cp[0].type == WeaponType::LightTorpedo &&
                          cp[1].type == WeaponType::NetPackage && cp[1].id == 5 && !cp[1].hidden;
    world.remoteWeaponEnded(7, WeaponType::LightTorpedo, 4, far);
    world.remoteWeaponEnded(7, WeaponType::NetPackage, 5, far);
    const bool exploded = cp.empty();
    world.syncRemoteWeapons({r3});
    World::RemoteWeapons r4{7, 4000, 0, {{WeaponType::NetPackage, 5, far, {1, 0, 0}, 1000, 2000}}};
    world.syncRemoteWeapons({r4});
    const bool kept = cp.size() == 1;
    // A215: an owner who only stops reporting keeps his copies (no 0x01); ownerLeft ends them
    world.syncRemoteWeapons({});
    const bool silentKept = cp.size() == 1;
    world.ownerLeft(7);
    const bool dropped = silentKept && cp.empty();
    // A215: FUN_0054a240 hides a copy at any object but the owner's proxy, not at the ground; a copy without
    // entries for kCopyLostMs ends; the shock launcher reports 0x13 (FUN_00555ee0); harpoon / package +40 per tick
    bool proxies = false, ground = false, lost = false, shockType = false, steps = false;
    {
      TestWorld x(*vfs);
      x.setPose(300.5f, 300.5f, 1500, 0, 0);
      x.update(0.02f);
      const Vec3 o = x.ownReport().pos;
      RemoteSubs::View ow, ot;
      ow.station = 7;
      ow.pos = o + Vec3{20000, 0, 0};
      ow.fresh = true;
      ot = ow;
      ot.station = 8;
      ot.pos = o + Vec3{-20000, 0, 0};
      x.setRemoteSubs({ow, ot});
      const Vec3 po = x.remoteSubs()[0].pos, pt = x.remoteSubs()[1].pos;
      const Vec3 deep = o + Vec3{0, -400000, 30000};
      x.syncRemoteWeapons({{7, 1000, 0, {{WeaponType::LightTorpedo, 1, po, {0, 0, 1}, 0, 0},
                                         {WeaponType::LightTorpedo, 2, pt, {0, 0, 1}, 0, 0},
                                         {WeaponType::LightTorpedo, 3, deep, {0, 0, 1}, 0, 0}}}});
      x.update(0.02f);
      const auto& xc = x.weaponCopies();
      proxies = xc.size() == 3 && !xc[0].hidden && xc[1].hidden;
      ground = xc.size() == 3 && !xc[2].hidden;
      x.syncRemoteWeapons({{7, 2000, 0, {{WeaponType::LightTorpedo, 1, po, {0, 0, 1}, 0, 0}}}, {8, 2000, 0, {}}});
      const bool still = xc.size() == 3;
      x.debugAdvanceClock(World::kCopyLostMs + 100);
      x.syncRemoteWeapons({{7, 3000, 0, {}}, {8, 3000, 0, {}}});
      lost = still && xc.empty();
      shockType = World::launcherNetType(2) == WeaponType::ShockTorpedo &&
                  World::launcherNetType(0) == WeaponType::LightTorpedo &&
                  World::launcherNetType(4) == WeaponType::HeavyTorpedo &&
                  World::launcherNetType(6) == WeaponType::Harpoon &&
                  inv::launcherAmmoFor(WeaponType::ShockTorpedo) == 2 &&
                  inv::launcherAmmoFor(WeaponType::LightTorpedo) < 0 && inv::launcherAmmoFor(WeaponType::Net) == 14;
      const Vec3 ahead = o + Vec3{0, 0, 60000}, behind = o + Vec3{0, 0, -60000};
      x.syncRemoteWeapons({{7, 4000, 0, {{WeaponType::Harpoon, 9, ahead, {0, 0, 1}, 1000, 3000},
                                         {WeaponType::HeavyTorpedo, 10, behind, {0, 0, 1}, 1000, 3000}}}});
      x.update(0.02f);
      steps = xc.size() == 2 && xc[0].speed == 1040 && xc[1].speed == 1010;
    }
    // the kingpin (entry 0xFF) - own entry, codec, copy at the owner (distance grows), tow target, removed
    bool kpOwn = false, kpCodec = false, kpCopy = false, kpTarget = false, kpGone = false;
    {
      TestWorld kingpinWorld(*vfs);
      FrontEnd fa(*vfs);
      fa.newPlayer();
      fa.installStartTanks();
      kingpinWorld.setCargo(&fa.player.cargo);
      kingpinWorld.setPlayer(&fa.player);
      kingpinWorld.setShip(&fa.player.ship);
      kingpinWorld.setPose(300.5f, 300.5f, 1500, 0.4f, 0);
      kingpinWorld.setView(World::View::Cockpit);
      kingpinWorld.update(0.02f);
      kingpinWorld.toggleWinch();
      std::vector<uint16_t> fb(640 * 480, 0);
      kingpinWorld.setMouse(400, 300);
      kingpinWorld.draw(fb.data());
      kingpinWorld.beamClick();
      kingpinWorld.draw(fb.data());
      for (int i = 0; i < 10; ++i) kingpinWorld.update(0.02f);
      const RemoteReport own = kingpinWorld.ownReport();
      kpOwn = own.kingpin && own.kingpin->id >= 1 && own.kingpin->dist > 200 && own.kingpin->speed > 0;
      // codec: the rows survive; an id 0 or a speed beyond 1000 is refused
      SubState st = toSubState(own);
      auto back = decodeSubState(encode(st));
      kpCodec = kpOwn && back && back->kingpin && *back->kingpin == *st.kingpin;
      SubState bad = st;
      bad.kingpin->id = 0;
      kpCodec = kpCodec && !decodeSubState(encode(bad));
      bad.kingpin->id = 5;
      bad.kingpin->speed = 1001;
      kpCodec = kpCodec && !decodeSubState(encode(bad));
      // receiver: up = fwd x side (the sender's up row), position = owner - up * distance
      TestWorld receiver(*vfs);
      receiver.setPose(300.5f, 300.5f, 1500, 0, 0);
      receiver.update(0.02f);
      RemoteSubs::View v;
      v.station = 7;
      v.pos = receiver.ownReport().pos + Vec3{3000, 0, 0};
      v.fresh = true;
      receiver.setRemoteSubs({v});
      const KingpinStep ks = *toReport(7, *back).kingpin;
      receiver.syncRemoteWeapons({{7, 1000, 0, {}, ks}});
      bool upOk = false;
      if (receiver.kingpinCopies().size() == 1) {
        const auto& c = receiver.kingpinCopies()[0];
        const int* ownUp = kingpinWorld.debugKingpinUp();
        upOk = std::abs(c.up[0] - ownUp[0]) <= 2 && std::abs(c.up[1] - ownUp[1]) <= 2 && std::abs(c.up[2] - ownUp[2]) <= 2;
        const Vec3 d = c.pos - (v.pos - Vec3{float(c.up[0]), float(c.up[1]), float(c.up[2])} * (float(ks.dist) / 1024));
        kpCopy = upOk && c.shown && std::abs(d.x) + std::abs(d.y) + std::abs(d.z) < 6 && c.dist == ks.dist;
      }
      const int d0 = kpCopy ? receiver.kingpinCopies()[0].dist : 0;
      for (int i = 0; i < 25; ++i) receiver.update(0.02f);
      kpCopy = kpCopy && receiver.kingpinCopies()[0].dist > d0;
      // tow target: station 9 -> the kingpin sits on top of it, the cable reaches the owner
      RemoteSubs::View t = v;
      t.station = 9;
      t.pos = v.pos + Vec3{0, -2000, 1500};
      receiver.setRemoteSubs({v, t});
      KingpinStep towed = ks;
      towed.target = 9;
      towed.speed = 0;
      receiver.syncRemoteWeapons({{7, 2000, 0, {}, towed}, {9, 2000, 0, {}, std::nullopt}});
      if (receiver.kingpinCopies().size() == 1) {
        const auto& c = receiver.kingpinCopies()[0];
        const Vec3 o = receiver.remoteSubs()[0].pos - c.pos;  // owner view as clamped
        const float len = std::sqrt(o.x * o.x + o.y * o.y + o.z * o.z);
        const Vec3 tp = receiver.remoteSubs()[1].pos;  // the view as clamped (lifted above the ground)
        kpTarget = c.pos.y > tp.y && std::abs(c.pos.x - tp.x) < 5 && std::abs(c.dist - int(len)) <= 1 &&
                   std::abs(c.up[1] - int(std::lround(o.y * 1024 / len))) <= 2;  // towards the owner (target may be lifted)
      }
      receiver.syncRemoteWeapons({{7, 3000, 0, {}, std::nullopt}});
      kpGone = receiver.kingpinCopies().empty();
    }
    // A215: bubbles of a torpedo copy every 100 ms (FUN_00529840), the package copy at the owner's front
    // point at its own distance (FUN_0052a140) and gone without the owner's proxy, the torpedo copies of an owner who
    // left explode (0x01 FUN_004a33c0), not when only cleared; the ten box points hide a copy whose nose touches
    bool bubbles = false, pkgAt = false, pkgGone = false, goneBoom = false, boxPts = false;
    {
      TestWorld x(*vfs);
      x.setPose(300.5f, 300.5f, 1500, 0, 0);
      x.update(0.02f);
      const Vec3 o = x.ownReport().pos;
      RemoteSubs::View ow;
      ow.station = 7;
      ow.pos = o + Vec3{30000, 0, 0};
      ow.fresh = true;
      x.setRemoteSubs({ow});
      const Vec3 po = x.remoteSubs()[0].pos;
      x.syncRemoteWeapons({{7, 1000, 0, {{WeaponType::LightTorpedo, 1, o + Vec3{0, 0, 40000}, {0, 0, 1}, 3000, 6000},
                                         {WeaponType::NetPackage, 2, o + Vec3{-30000, 0, 0}, {1, 0, 0}, 1000, 2000}}}});
      const int b0 = x.copyBubbles();
      for (int k = 0; k < 10; ++k) x.update(0.02f);
      const auto& xc = x.weaponCopies();
      bubbles = x.copyBubbles() - b0 >= 1 && x.copyBubbles() - b0 <= 2;
      // n ticks: speed 0 + 40 n (FUN_0052a0e0 starts at 0, the reported 1000 does not count), distance sum
      // of speed * 20 / 1000; yaw 0: forward (0,0,1), up (0,1,0)
      if (xc.size() == 2 && xc[1].type == WeaponType::NetPackage) {
        const auto& p = xc[1];
        const int n = p.speed / 40;
        int dist = 0;
        for (int k = 1; k <= n; ++k) dist += 40 * k * 20 / 1000;
        pkgAt = n >= 9 && p.maxSpeed == World::kPackageCopyMaxSpeed && p.pkgDist == dist && std::fabs(p.pos.x - (int(po.x) + dist)) <= 1 &&
                std::fabs(p.pos.y - (int(po.y) - 100)) <= 1 && std::fabs(p.pos.z - (int(po.z) + 500)) <= 1;
        const int v0 = p.speed;
        x.syncRemoteWeapons({{7, 1001, 0, {{WeaponType::NetPackage, 2, o, {1, 0, 0}, 1900, 6000}}}});
        pkgAt = pkgAt && xc.size() == 2 && xc[1].speed == v0 && xc[1].maxSpeed == World::kPackageCopyMaxSpeed;
      }
      x.setRemoteSubs({});
      x.update(0.02f);
      pkgGone = xc.size() == 1 && xc[0].type == WeaponType::LightTorpedo;
      const int e0 = x.copyExplosions();
      x.clearRemoteWeapons();
      const bool quiet = xc.empty() && x.copyExplosions() == e0;
      x.syncRemoteWeapons({{7, 2000, 0, {{WeaponType::ShockTorpedo, 3, o + Vec3{0, 0, 40000}, {0, 0, 1}, 3000, 6000},
                                         {WeaponType::Harpoon, 4, o + Vec3{0, 0, 45000}, {0, 0, 1}, 3000, 6000}}}});
      x.ownerLeft(7);
      goneBoom = quiet && xc.empty() && x.copyExplosions() == e0 + 1;
      // box points: the first distance in front of the own SARAC at which the copy is hidden has its centre outside
      // the SARAC's box (the nose +0xC8 reaches in)
      int64_t nt = 3000;
      for (int d = 3000; d > 0 && !boxPts; d -= 10) {
        const Vec3 at = x.subPos() + Vec3{0, 0, float(-d)};
        x.syncRemoteWeapons({{7, nt++, 0, {{WeaponType::LightTorpedo, 5, at, {0, 0, 1}, 0, 0}}}});
        x.update(0.02f);
        if (xc.size() == 1 && xc[0].hidden) {
          boxPts = !x.sub().insideBox(xc[0].pos);
          break;
        }
      }
    }
    // A215: the side row of an entry travels as its roll (v44) and the copy takes it; the own torpedo ends
    // at a foreign SARAC with its nose (ten box points, the centre still outside); the unguided harpoon (FUN_005231f0)
    // speeds up by 40 per tick and ends at the SARAC without a hit (only animals take one)
    bool rollCodec = false, copyRoll = false, ownBox = false, harpoonPlain = false;
    {
      Vec3 sd, up;
      World::rowsFromRoll({0.6f, 0.0f, 0.8f}, 0.5f, sd, up);
      const float back = World::rollOfRows({0.6f, 0.0f, 0.8f}, sd);
      SubState st;
      st.weapons.push_back(
          toEntry(WeaponStep{WeaponType::LightTorpedo, 3, {100, 200, 300}, {0.6f, 0.0f, 0.8f}, 3000, 6000, 0.5f}));
      const auto dec = decodeSubState(encode(st));
      rollCodec = std::fabs(back - 0.5f) < 1e-4f && std::fabs(sd.y - std::sin(0.5f)) < 1e-3f && dec &&
                  dec->weapons.size() == 1 && dec->weapons[0] == st.weapons[0] &&
                  std::fabs(toStep(dec->weapons[0]).roll - 0.5f) < 1e-3f;
      TestWorld y(*vfs);
      y.setPose(300.5f, 300.5f, 1500, 0, 0);
      y.update(0.02f);
      const Vec3 o = y.ownReport().pos;
      RemoteSubs::View pv;
      pv.station = 7;
      pv.pos = o + Vec3{0, 0, 9000};
      pv.fresh = true;
      y.setRemoteSubs({pv});
      const Vec3 pp = y.remoteSubs()[0].pos;
      y.syncRemoteWeapons(
          {{7, 1000, 0, {{WeaponType::LightTorpedo, 1, o + Vec3{20000, 0, 0}, {0, 0, 1}, 0, 0, 0.7f}}}});
      copyRoll = y.weaponCopies().size() == 1 && std::fabs(y.weaponCopies()[0].roll - 0.7f) < 1e-6f;
      y.clearRemoteWeapons();
      y.takeRemoteHits();
      y.takeWeaponsGone();
      y.debugFireTorpedo(pp + Vec3{0, 0, -5000}, {0, 0, 1}, 10);
      std::vector<WeaponGone> gone;
      for (int k = 0; k < 200 && gone.empty(); ++k) {
        y.update(0.02f);
        gone = y.takeWeaponsGone();
      }
      const auto hits = y.takeRemoteHits();
      ownBox = gone.size() == 1 && !hits.empty() && hits[0].station == 7 && y.debugRemoteHitBy(gone[0].pos) < 0;
      const int h0 = y.harpoonEnds();
      y.debugFireTorpedo(pp + Vec3{0, 0, -5000}, {0, 0, 1}, 10, WeaponType::Harpoon);
      y.update(0.02f);
      const RemoteReport hr = y.ownReport();
      const bool faster =
          hr.weapons.size() == 1 && hr.weapons[0].type == WeaponType::Harpoon && hr.weapons[0].speed == 3040;
      gone.clear();
      for (int k = 0; k < 200 && gone.empty(); ++k) {
        y.update(0.02f);
        gone = y.takeWeaponsGone();
      }
      harpoonPlain = CK(faster) && CK(gone.size() == 1) && CK(gone[0].type == WeaponType::Harpoon) &&
                     CK(y.harpoonEnds() == h0 + 1) && CK(y.takeRemoteHits().empty());
    }
    // A215: the shock torpedo hits with damage type 0x13 (+0x20C) and drains that much energy at the target
    // (Player_TakeDamage FUN_004bf7b0 case 0x13); type 1 takes none
    bool shockDrain = false;
    {
      auto power = [&] {
        int sum = 0;
        for (int sl = 0; sl < 64; ++sl)
          if (const auto* t = fa.player.ship.tank(sl); t && t->kind == 1) sum += t->fill;
        return sum;
      };
      const int p0 = power();
      world.debugDamageShip(5, 0, DamageKind::LightTorpedo);
      const int p1 = power();
      world.debugDamageShip(5, 0, DamageKind::ShockTorpedo);
      const int p2 = power();
      shockDrain = p0 >= 10 && p1 == p0 && p2 == p1 - 5;
    }
    netWeaponsOk = CK(kpOwn) && CK(kpCodec) && CK(kpCopy) && CK(kpTarget) && CK(kpGone) && CK(codec) && CK(bridge) && CK(own) && CK(end) && CK(made) && CK(moves) && CK(ignoreOld) &&
                   CK(hides) && CK(replaced) && CK(exploded) && CK(kept) && CK(dropped) && CK(proxies) && CK(ground) &&
                   CK(lost) && CK(shockType) && CK(steps) && CK(bubbles) && CK(pkgAt) && CK(pkgGone) && CK(goneBoom) &&
                   CK(boxPts) && CK(shockDrain) && CK(rollCodec) && CK(copyRoll) && CK(ownBox) && CK(harpoonPlain);
    std::printf("netWeapons: codec/bridge, own step/0x0F, copies made/moved/hidden/ended/dropped %s\n",
                netWeaponsOk ? "ok" : "FAIL");
  }
}
