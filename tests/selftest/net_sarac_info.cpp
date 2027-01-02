// Self test: SARAC information and the receiver effects online
#include "selftest/common.h"

void runNetSaracInfo() {
  // A272: receiver effects of the 0x0A status bits at a foreign SARAC proxy (0x4E22) - blind (+0x288)
  // hides only hostile (red) ones on the sonar (0x54dd50), sight (+0x27C) hides the model (FUN_005269a0) but not the
  // sonar blip, copy (+0x280) adds 3 blips at rolled offsets (FUN_00528c10, stable while set), shield (+0x284) draws it
  // all-lit, chaff (+0x28C) makes a guided torpedo roll its aim (0x5249d8), a foreign damper within 15000 suppresses
  // the own artefacts (FUN_00528ce0 / FUN_00535110), engine / turning give looping positioned voices (FUN_00459830)
  // Socrates info of a targeted foreign SARAC (FUN_004407c0 0x44124c..), target bracket colour = proxy
  // vtable +0x4C (FUN_00526c50), own engine / turning loops (GameSound_Poll FUN_00459830 also for the own player)
  if (section({"saracInfo"})) {
    TestWorld world(*vfs);
    FrontEnd fa(*vfs);
    fa.newPlayer();
    fa.installStartTanks();
    world.setCargo(&fa.player.cargo);
    world.setPlayer(&fa.player);
    world.setShip(&fa.player.ship);
    world.setPose(300.5f, 300.5f, 1500, 0, 0);
    world.update(0.02f);
    world.setHomeCity("Gabriel", 2);
    const RemoteReport own = world.ownReport();
    const int* fw = world.debugSub().fwdRow();
    const Vec3 fwd{fw[0] / 1024.0f, fw[1] / 1024.0f, fw[2] / 1024.0f};
    RemoteSubs::View v;
    v.station = 7;
    v.pos = own.pos + fwd * 6000.0f;
    v.fresh = true;
    v.shipClass = 3;
    v.name = "Nemo";
    v.rank = 2;
    v.city = 1;
    v.remain = 70;
    const Catalog& tc = world.catalogRef();
    auto lines = [&](const RemoteSubs::View& x) {
      world.setRemoteSubs({x});
      world.update(0.02f);
      return world.targetCandidate() == World::kSaracTarget + 7 ? world.infoLines() : std::vector<std::string>{};
    };
    char dmg[96], dist[96];
    std::snprintf(dmg, sizeof dmg, tc.text(280).c_str(), 30);
    std::snprintf(dist, sizeof dist, "%s %d%s", tc.text(64).c_str(), 60, tc.text(60).c_str());
    const std::vector<std::string> a = lines(v);
    char cityL[96];
    std::snprintf(cityL, sizeof cityL, tc.text(153).c_str(), world.cityNameBySel(1).c_str());
    const bool info1 = CK(a.size() == 5) && CK(a.size() == 5 && a[0] == "Nemo") &&
                       CK(a.size() == 5 && a[1].rfind(tc.text(108) + ": ", 0) == 0 && a[1].size() > tc.text(108).size() + 2) &&
                       CK(a.size() == 5 && a[2] == cityL) && CK(a.size() == 5 && a[3] == dmg) &&
                       CK(a.size() == 5 && std::abs(int(a[4].size()) - int(std::strlen(dist))) <= 1);
    RemoteSubs::View n = v;
    n.city = 0;
    const std::vector<std::string> b = lines(n);
    char noCity[96];
    std::snprintf(noCity, sizeof noCity, tc.text(128).c_str(), tc.text(107).c_str());
    const bool info2 = CK(b.size() == 5 && b[2] == noCity);
    n.name.clear();  // empty name: no target lines (asm 0x441457) -> the own data
    const std::vector<std::string> c = lines(n);
    const bool info3 = CK(c == world.playerInfoLines()) && CK(c != b);
    // bracket colour = sonar colour of the proxy
    RemoteSubs::View r = v;
    r.city = 5;
    world.setRemoteSubs({r});
    const uint16_t pirate = world.targetBracketColour(World::kSaracTarget + 7);
    r.city = world.homeSelId();
    world.setRemoteSubs({r});
    const uint16_t mate = world.targetBracketColour(World::kSaracTarget + 7);
    const bool bracket = CK(pirate == 0xF800) && CK(mate == 0x001F) && CK(mate == world.debugRemoteSonarColour(r));
    // own loops: engines -> 3 (ENGIN2C), turning -> 4 (ENGINE22)
    world.debugSub().engines = true;
    world.debugSub().turning = false;
    const std::vector<int> l1 = world.ownLoopCodes();
    world.debugSub().turning = true;
    const std::vector<int> l2 = world.ownLoopCodes();
    world.debugSub().engines = false;
    world.debugSub().turning = false;
    const std::vector<int> l3 = world.ownLoopCodes();
    const bool sound = CK(l1 == std::vector<int>{3}) && CK((l2 == std::vector<int>{3, 4})) && CK(l3.empty()) &&
                       CK(int(Sfx::Engine2) == 3) && CK(int(Sfx::Engine) == 4);
    world.setCombatWars(2, 2);  // free for all (0x83): the damage line replaces the city line
    const std::vector<std::string> d = lines(v);
    const bool info4 = CK(d.size() == 4 && d[2] == dmg);
    saracInfoOk = info1 && info2 && info3 && info4 && bracket && sound;
    std::printf("saracInfo: %zu/%zu/%zu/%zu lines, bracket %04x/%04x %s\n", a.size(), b.size(), c.size(), d.size(),
                pirate, mate, saracInfoOk ? "ok" : "FAIL");
  }
  if (section({"receiverFx"})) {
    TestWorld world(*vfs);
    FrontEnd fa(*vfs);
    fa.newPlayer();
    fa.installStartTanks();
    world.setCargo(&fa.player.cargo);
    world.setPlayer(&fa.player);
    world.setShip(&fa.player.ship);
    world.setPose(300.5f, 300.5f, 1500, 0, 0);
    world.update(0.02f);
    world.setHomeCity("Gabriel", 2);
    const RemoteReport own = world.ownReport();
    const int* fw = world.debugSub().fwdRow();
    const Vec3 fwd{fw[0] / 1024.0f, fw[1] / 1024.0f, fw[2] / 1024.0f};
    RemoteSubs::View v;
    v.station = 7;
    v.pos = own.pos + fwd * 6000.0f;
    v.fresh = true;
    v.noise = 100;
    v.shipClass = 3;
    auto sonarCount = [&](const RemoteSubs::View& x) {
      world.setRemoteSubs({x});
      world.debugRenderSonar();
      return world.remoteOnSonar();
    };
    // 1 blind: hostile (pirate, red) vanishes, the same main city (blue) stays
    RemoteSubs::View b = v;
    b.city = 5;
    const int hostile = sonarCount(b);
    b.blind = true;
    const int hostileBlind = sonarCount(b);
    b.city = world.homeSelId();
    const int friendBlind = sonarCount(b);
    const bool blind = CK(hostile == 1) && CK(hostileBlind == 0) && CK(friendBlind == 1);
    // 2 sight: not drawn, still on the sonar; 4 shield: drawn all-lit (other pixels than without)
    world.setView(World::View::Forward);
    World::Graphics still;
    still.visualEffects = false;
    world.setGraphics(still);
    std::vector<uint16_t> fbA(640 * 480, 0), fbB(640 * 480, 0);
    RemoteSubs::View d = v;
    d.city = 5;
    world.setRemoteSubs({d});
    world.draw(fbA.data());
    const int drawnPlain = world.remoteDrawn();
    d.shield = true;
    world.setRemoteSubs({d});
    world.draw(fbB.data());
    int lit = 0;
    for (size_t i = 0; i < fbA.size(); ++i) lit += fbA[i] != fbB[i];
    d.shield = false;
    d.sight = true;
    world.setRemoteSubs({d});
    world.draw(fbB.data());
    const int drawnSight = world.remoteDrawn();
    const int sonarSight = sonarCount(d);
    const bool sight = CK(drawnPlain == 1) && CK(drawnSight == 0) && CK(sonarSight == 1);
    const bool shield = CK(lit > 100);
    // 3 copy: 3 offset pairs in [-10000, 10000], stable while set, gone with the bit, extra blips
    RemoteSubs::View c = v;
    c.city = 5;
    const int one = sonarCount(c);
    c.copy = true;
    const int withCopies = sonarCount(c);
    const auto* g1 = world.debugCopyGhosts(7);
    const std::array<int, 6> first = g1 ? *g1 : std::array<int, 6>{};
    world.setRemoteSubs({c});
    const auto* g2 = world.debugCopyGhosts(7);
    const bool stable = g2 && *g2 == first;  // before the bit drops (the entry goes)
    bool inRange = g1 != nullptr;
    for (int o : first) inRange = inRange && o >= -10000 && o <= 10000 && o != 0;
    c.copy = false;
    world.setRemoteSubs({c});
    const bool dropped = world.debugCopyGhosts(7) == nullptr;
    const bool copy = CK(one == 1) && CK(withCopies >= 2) && CK(withCopies <= 4) && CK(inRange) && CK(stable) &&
                      CK(dropped);
    // 6 damper: own deep hull artefact suppressed by a foreign damper at 100 m, not at 200 m; the own damper bit stays 0
    bool damper = false;
    {
      const Catalog& cat = fa.catalog();
      const CatalogItem* deep = nullptr;
      for (const auto& it : cat.items)
        if (it.keyword == "DEEP_HULL_ARTIFACT") deep = &it;
      Player& p = fa.player;
      const bool placed = deep && cargo::place(p, *deep, -1, 2);
      RemoteSubs::View dm = v;
      dm.damper = true;
      dm.pos = world.subPos() + Vec3{0, 0, 10000};
      world.setRemoteSubs({dm});
      world.update(0.02f);
      const bool near = world.debugForeignDamperNear();
      const auto fNear = world.artifactFlags();
      dm.pos = world.subPos() + Vec3{0, 0, 20000};
      world.setRemoteSubs({dm});
      world.update(0.02f);
      const auto fFar = world.artifactFlags();
      damper = CK(placed) && CK(near) && CK(!fNear.deepHull) && CK(!fNear.damper) &&
               CK(!world.debugForeignDamperNear()) && CK(fFar.deepHull);
      world.setRemoteSubs({});
    }
    // 7 sounds: the pure helper gives code 3 for the engine, 4 for turning; the own turning flag goes into 0x0A
    RemoteSubs::View e = v;
    e.engine = true;
    const auto v1 = remoteSubVoices({e});
    e.turning = true;
    const auto v2 = remoteSubVoices({e});
    e.engine = false;
    const auto v3 = remoteSubVoices({e});
    e.turning = false;
    const auto v4 = remoteSubVoices({e});
    world.debugSub().setAction(SubAction::YawRight, true);
    world.update(0.02f);
    const bool turnOwn = world.ownReport().turning;
    world.debugSub().setAction(SubAction::YawRight, false);
    for (int i = 0; i < 5; ++i) world.update(0.02f);
    const bool turnOff = !world.ownReport().turning;
    RemoteReport tr;
    tr.turning = tr.engine = true;
    const bool turnBits = sarac::net::toReport(1, sarac::net::toSubState(tr)).turning &&
                          (sarac::net::toSubState(tr).flags & sarac::net::SubState::Turning);
    const bool sound = CK(v1.size() == 1) && CK(!v1.empty() && v1[0].code == 3 && v1[0].station == 7) && CK(v2.size() == 2) &&
                       CK(v2.size() == 2 && v2[1].code == 4) && CK(v3.size() == 1 && v3[0].code == 4) && CK(v4.empty()) &&
                       CK(turnOwn) && CK(turnOff) && CK(turnBits);
    // 5 chaff: a guided torpedo locked on a foreign SARAC rolls its aim mode only with the chaff bit (not the dock bit)
    auto aimAt = [&](bool chaffBit, bool dockBit) {
      const Catalog cat = loadCatalog(*vfs);
      const CatalogItem* launch = nullptr;
      for (const auto& it : cat.items) if (it.keyword == "LIGHT_TORPEDO_LAUNCHER") launch = &it;
      if (!launch) return -2;
      TestWorld tw(*vfs);
      Player pl;
      pl.ship.load(*vfs);
      cargo::place(pl, *launch);
      weapons::applyUpgrade(pl, cat, 0, 4);
      weapons::select(pl, cat, 1);
      tw.setCargo(&pl.cargo);
      tw.setPlayer(&pl);
      tw.setShip(&pl.ship);
      tw.setPose(300.5f, 300.5f, 1500, 0, 0);
      tw.update(0.02f);
      RemoteSubs::View t;
      t.station = 5;
      t.fresh = true;
      t.chaff = chaffBit;
      t.dockDevice = dockBit;
      for (int k = 0; k < 60; ++k) {
        t.pos = tw.subPos() + Vec3{0, 0, 10000};
        tw.setRemoteSubs({t});
        tw.update(0.02f);
      }
      tw.fireKey();
      int aim = 0;
      for (int k = 0; k < 150 && tw.debugTorpedoes() > 0; ++k) {
        tw.update(0.02f);
        aim = std::max(aim, tw.debugTorpedoAim());
      }
      return aim;
    };
    const int aimChaff = aimAt(true, false), aimDock = aimAt(false, true);
    const bool chaff = CK(aimChaff >= 1 && aimChaff <= 5) && CK(aimDock == 0);
    // A265: 0x81 of the foreign SARAC my guided torpedo is locked on (FUN_004a8150 -> FUN_00533800): a decoy
    // rises at its proxy + 300 and the torpedo switches to it with the chance (100: always, 0: never); at the decoy's
    // end the torpedo loses its target (FUN_005330f0)
    auto decoyAt = [&](int chance, int* lost) {
      const Catalog cat = loadCatalog(*vfs);
      const CatalogItem* launch = nullptr;
      for (const auto& it : cat.items) if (it.keyword == "LIGHT_TORPEDO_LAUNCHER") launch = &it;
      if (!launch) return -2;
      TestWorld tw(*vfs);
      Player pl;
      pl.ship.load(*vfs);
      cargo::place(pl, *launch);
      weapons::applyUpgrade(pl, cat, 0, 4);
      weapons::select(pl, cat, 1);
      tw.setCargo(&pl.cargo);
      tw.setPlayer(&pl);
      tw.setShip(&pl.ship);
      tw.setPose(300.5f, 300.5f, 1500, 0, 0);
      tw.update(0.02f);
      RemoteSubs::View t;
      t.station = 5;
      t.fresh = true;
      for (int k = 0; k < 60; ++k) {
        t.pos = tw.subPos() + Vec3{0, 0, 10000};
        tw.setRemoteSubs({t});
        tw.update(0.02f);
      }
      tw.fireKey();
      tw.update(0.02f);
      if (tw.debugTorpedoes() == 0) return -3;
      const int b0 = tw.burstsActive();
      tw.applyWeaponEffect(0, 5, chance);
      tw.applyWeaponEffect(0, 6, 100);  // an unknown station: nothing
      const int on = tw.ownTorpedoesOnBurst();
      if (tw.burstsActive() != b0 + 1) return -4;
      // the decoy outlives the torpedo's range (sprite frames * 400 ms): it ends as on hitting an object
      for (int k = 0; k < 10; ++k) {
        t.pos = tw.subPos() + Vec3{0, 0, 10000};
        tw.setRemoteSubs({t});
        tw.update(0.02f);
      }
      tw.debugEndBursts();
      if (tw.burstsActive() != 0) return -5;
      if (lost) *lost = tw.ownTorpedoesLost();
      return on;
    };
    int lost100 = 0, lost0 = 0;
    const int on100 = decoyAt(100, &lost100), on0 = decoyAt(0, &lost0);
    const bool decoy = CK(on100 == 1) && CK(on0 == 0) && CK(lost100 == 1) && CK(lost0 == 0);
    receiverFxOk = blind && sight && shield && copy && damper && sound && chaff && decoy;
    std::printf("receiverFx: sonar %d/%d/%d, drawn %d/%d lit %d, copies %d, aim %d/%d, decoy %d/%d lost %d %s\n", hostile,
                hostileBlind, friendBlind, drawnPlain, drawnSight, lit, withCopies, aimChaff, aimDock, on100, on0, lost100,
                receiverFxOk ? "ok" : "FAIL");
  }
}
