// Self test: animals online
#include "selftest/common.h"

void runNetAnimals() {
  // A264: animals online - codecs, the server's board (one attacker, 255 s, kills, ages, FreeStation,
  // restart), the client (ask and wait in state 6, granted / refused / foreign attack and end, kill, square, flee),
  // then two clients: forged / far asks refused, granted to all, busy, end only by the attacker, secondary attack,
  // kill only with an own shot and once (points from the server), events checked, square info, restart
  if (section({"netAnimals"})) {
    using namespace sarac::net;
    using namespace sarac::server;
    AnimalKilled k0;
    k0.animal = 77; k0.station = 4; k0.time = 99; k0.pos[0] = 5; k0.pos[1] = -6; k0.pos[2] = 7;
    k0.dir[2] = 1024; k0.up[1] = 1024; k0.shredded = true;
    AnimalSquareInfo q0;
    q0.first = 30; q0.time = 1234; q0.ages[3] = 17;
    auto badKind = encode(AnimalAttack{AnimalAttackKind::Granted, 2, 3, 4});
    badKind[2] = 6;
    const AnimalAttack secondary{AnimalAttackKind::Secondary, 12, 3, -5};
    const AnimalEvent flee{AnimalEventKind::Flee, 9, 1, 0, 55};
    const bool codec = CK(decodeAnimalAttack(encode(secondary)).value_or(AnimalAttack{}) == secondary) &&
                       CK(!decodeAnimalAttack(badKind)) &&
                       CK(decodeAnimalKilled(encode(k0)).value_or(AnimalKilled{}) == k0) &&
                       CK(decodeAnimalEvent(encode(flee)).value_or(AnimalEvent{}).time == 55) &&
                       CK(decodeAnimalSquare(encode(AnimalSquare{60})).value_or(AnimalSquare{}).first == 60) &&
                       CK(decodeAnimalSquareInfo(encode(q0)).value_or(AnimalSquareInfo{}) == q0);
    // the board
    AnimalBoard ab;
    ab.resize(100);
    const int64_t F = 255000;
    const bool b1 = ab.request(5, 2, 1000, F) && !ab.request(5, 3, 2000, F) && !ab.done(5, 3) && ab.done(5, 2) &&
                    !ab.request(5, 3, 3000, F) && ab.request(5, 3, 1000 + F + 1, F);
    const bool b2 = ab.kill(6, 5000, F) && !ab.kill(6, 6000, F) && ab.dead(6, 6000, F) && !ab.secondary(6, 2, 6000) &&
                    !ab.request(6, 2, 7000, F);
    const auto ag = ab.ages(5, 3, 15000, F);
    const bool b3 = ag.size() == 3 && ag[0] == 0 && ag[1] == 10 && ag[2] == 0 && ab.ages(6, 1, 5200, F)[0] == 1 &&
                    ab.ages(6, 1, 5000 + F + 1, F)[0] == 0 && !ab.dead(6, 5000 + F + 1, F);
    ab.request(7, 9, 100, F);
    const bool b4 = ab.secondary(7, 9, 200) && !ab.secondary(7, 8, 200) && ab.freeStation(9) == 1 && ab.at(7).station == 0;
    ab.kill(8, 50000, F);
    auto dba = sarac::db::open("sqlite::memory:");
    sarac::db::migrate(*dba);
    saveAnimals(*dba, ab, 60000, F);
    AnimalBoard ab2;
    ab2.resize(100);
    const bool b5 = loadAnimals(*dba, ab2, 0) && ab2.dead(8, 0, F) && ab2.ages(8, 1, 0, F)[0] == 10 && !ab2.dead(6, 0, F);
    AnimalRules arl;
    const bool cfgOk = arl.load(Config{}.economyDir) && arl.forgetSeconds == 255 && arl.reach > 0;
    const bool board = CK(b1) && CK(b2) && CK(b3) && CK(b4) && CK(b5) && CK(cfgOk);
    // the client
    bool client = false;
    int target = -1;
    {
      TestWorld world(*vfs);
      Player pl;
      pl.ship.load(*vfs);
      {  // with oxygen and power (else the SARAC suffocates and the attack ends without the collision)
        const Catalog cat = loadCatalog(*vfs);
        for (const auto& it : cat.items)
          if (it.keyword == "MAIN_OXYGEN_BALLOON" || it.keyword == "MAIN_POWER_STORAGE") {
            const ShipSystems::Tank tk = ShipSystems::tankFromItem(it);
            if (const int sl = pl.ship.freeTankSlot(tk.kind); sl >= 0) pl.ship.installTank(sl, tk);
          }
      }
      world.setPlayer(&pl);
      world.setShip(&pl.ship);
      world.setNetRefineries(true);
      world.setNetDepth(true);
      world.setOwnStation(3);
      const auto& d = world.animalData();
      int simple = -1, group = -1;
      for (int i = 0; i < int(d.animals().size()); ++i) {
        const AnimalType& ty = d.types()[size_t(d.animals()[size_t(i)].type)];
        if (target < 0 && ty.trupIndex == 60) target = i;
        if (simple < 0 && !ty.attack && !ty.group && ty.maxDamageLevel > 0) simple = i;
        if (group < 0 && ty.group) group = i;
      }
      if (target >= 0 && simple >= 0 && group >= 0) {
        Vec3 a;
        world.animalPos(target, a);
        world.setPose(world.worldToCellX(a.x), world.worldToCellZ(a.z - 10000),
                      a.y - world.groundHeight(a.x, a.z - 10000), 0, 0);
        std::vector<World::AnimalNet> out;
        int ticks = 0;
        while (ticks < 500 && world.animalState(target) != 6) {
          world.update(0.02f);
          ++ticks;
          for (auto& n : world.takeAnimalNet()) out.push_back(n);
        }
        auto has = [&](AnimalNetKind kind, int animal) {
          return std::any_of(out.begin(), out.end(), [&](const World::AnimalNet& message) {
            return message.kind == kind && message.animal == animal;
          });
        };
        const bool asked = world.animalState(target) == 6 && has(AnimalNetKind::AttackAsk, target) &&
                           std::any_of(out.begin(), out.end(), [](const World::AnimalNet& message) {
                             return message.kind == AnimalNetKind::SquareAsk;
                           });
        for (int k = 0; k < 20; ++k) world.update(0.02f);
        const bool waits = world.animalState(target) == 6;  // no attack before the answer
        // granted: the chase on the own player; the contact ends it -> 0x14
        world.applyAnimalAttack(AnimalAttackKind::Granted, target, 3, 0);
        const bool chase = world.animalState(target) == 1 && d.animals()[size_t(target)].target == 0;
        auto shipDamage = [&] {
          long long sum = 0;
          for (int k = 0; k < int(pl.ship.slots().size()); ++k)
            if (const auto* dv = pl.ship.device(k)) sum += dv->damage;
          return sum;
        };
        const long long dmg0 = shipDamage();
        out.clear();
        for (ticks = 0; ticks < 3000 && world.animalState(target) == 1; ++ticks) {
          world.update(0.02f);
          for (auto& n : world.takeAnimalNet()) out.push_back(n);
        }
        // A283: the end marks the collision; online the damage is the server's (none of its own)
        const bool ended =
            CK(world.animalState(target) != 1) && CK(has(AnimalNetKind::AttackEnded, target)) &&
            std::any_of(out.begin(), out.end(),
                        [&](const World::AnimalNet& n) {
                          return n.kind == AnimalNetKind::AttackEnded && n.animal == target && n.value == 1;
                        }) &&
            CK(shipDamage() == dmg0);
        // a foreign attack (station 7) and its end: no own 0x14
        RemoteSubs::View rv;
        rv.station = 7;
        world.animalPos(target, rv.pos);
        rv.pos.x += 3000;
        world.setRemoteSubs({rv});
        world.applyAnimalAttack(AnimalAttackKind::Granted, target, 7, 0);
        const bool foreign = world.animalState(target) == 1 && d.animals()[size_t(target)].target == 7;
        (void)world.takeAnimalNet();
        world.applyAnimalAttack(AnimalAttackKind::Ended, target, 5, 0);  // another station cannot end it
        const bool kept = world.animalState(target) == 1;
        world.applyAnimalAttack(AnimalAttackKind::Ended, target, 7, 0);
        const bool foreignEnd = world.animalState(target) != 1 && world.takeAnimalNet().empty();
        // refused: state 0 and +0x9E
        world.applyAnimalAttack(AnimalAttackKind::Refused, target, 3, 0);
        const bool refused = world.animalState(target) == 0 && d.animals()[size_t(target)].noAttack;
        // kill / flee / square from the server
        world.applyAnimalEvent(AnimalEventKind::Flee, simple, 7, 0, 0);
        const bool flee = world.animalState(simple) == 8;
        // FUN_004a50a0: only with station 7's net copy (0x4E2B) - none: nothing
        world.applyAnimalEvent(AnimalEventKind::Net, group, 7, 0, 0);
        const bool noCopy = world.animalState(group) != 7;
        Vec3 gp;
        world.animalPos(group, gp);
        world.syncRemoteWeapons({World::RemoteWeapons{7, 5000, 0, {{WeaponType::Net, 9, gp, {0, 0, 1}, 0, 0}}}});
        world.applyAnimalEvent(AnimalEventKind::Net, group, 7, 0, 0);
        // FUN_00405810: the members' real places relative to the copy, cut to its radius (600)
        const auto nl = world.debugNetted(group);
        const bool caught =
            CK(noCopy) && world.animalState(group) == 7 && !nl.empty() &&
            std::all_of(nl.begin(), nl.end(), [](const auto& l) { return std::hypot(l[0], l[1]) <= 600.5f; });
        world.applyAnimalKilled(simple, false, 0);
        const uint16_t ages[2] = {30, 0};
        world.applyAnimalSquare(group, ages, 2);
        const bool dead = d.animals()[size_t(simple)].dead && d.animals()[size_t(group)].dead &&
                          (size_t(group + 1) >= d.animals().size() || !d.animals()[size_t(group + 1)].dead);
        client = CK(asked) && CK(waits) && CK(chase) && CK(ended) && CK(foreign) && CK(kept) && CK(foreignEnd) &&
                 CK(refused) && CK(flee) && CK(caught) && CK(dead);
      }
    }
    // the network
    bool net = false;
    std::string err;
    GameData gd;
    std::string gerr;
    const bool loaded = gd.load(vfs->gameDir().string(), false, &gerr);
    if (loaded && gd.animals() && target >= 0 && initNetworking(&err)) {
      const Animals& an = *gd.animals();
      int simple = -1, group = -1;
      const Animal& ta = an.animals()[size_t(target)];
      for (int i = 0; i < int(an.animals().size()); ++i) {
        const AnimalType& ty = an.types()[size_t(an.animals()[size_t(i)].type)];
        const float dd = std::abs(an.animals()[size_t(i)].cx - ta.cx) + std::abs(an.animals()[size_t(i)].cz - ta.cz);
        if (dd > 100000) continue;
        if (simple < 0 && !ty.attack && !ty.group && ty.maxDamageLevel > 0) simple = i;
        if (group < 0 && ty.group) group = i;
      }
      Config cfg;
      cfg.checkJumps = cfg.checkStartPlace = false;
      cfg.checkMoves = false;  // and place them freely (the movement check has its own tests)
      NetRig rig(2);
      auto& db = rig.db;
      auto& srv = rig.srv;
      bool up = rig.start(cfg, 33000, "opensarac_animalreports_");
      if (up) {
        PlayerStore pst(*db);
        for (const char* n : {"Ada", "Bob"}) {
          PlayerRecord r = pst.create(n, n, cfg.gameMode, 1);
          r.city = n[0] == 'A' ? 1 : 2;
          r.inGame = false;
          pst.update(r);
        }
        auto& ts = rig.ts;
        auto& cl = rig.cl;
        auto& inbox = rig.inbox;
        auto& now = rig.now;
        auto pump = [&](auto done, int limit) { return rig.pump(done, limit); };
        auto attacks = [&](size_t k, size_t from) {
          std::vector<AnimalAttack> v;
          for (size_t i = from; i < inbox[k].size(); ++i)
            if (peekType(inbox[k][i]) == MsgType::AnimalAttack)
              if (auto m = decodeAnimalAttack(inbox[k][i])) v.push_back(*m);
          return v;
        };
        auto count = [&](size_t k, size_t from, MsgType t) {
          size_t n = 0;
          for (size_t i = from; i < inbox[k].size(); ++i) n += peekType(inbox[k][i]) == t;
          return n;
        };
        for (const char* n : {"Ada", "Bob"}) {
          ts.push_back(createTransport());
          cl.push_back(std::make_unique<Client>(*ts.back()));
          cl.back()->start("127.0.0.1:" + std::to_string(cfg.port), n, uint8_t(cfg.gameMode));
        }
        Client &A = *cl[0], &B = *cl[1];
        const bool online = pump([&] { return A.state() == Client::State::Online && B.state() == Client::State::Online; }, 3000);
        const uint16_t sa = A.welcome().station, sb = B.welcome().station;
        auto sess = [&](uint16_t st) -> Server::Session& {
          static Server::Session none;
          const Server::Session* x = srv->station(st);
          return x ? *const_cast<Server::Session*>(x) : none;
        };
        Server::Session &ada = sess(sa), &bob = sess(sb);
        SubState st;
        st.flags = SubState::Teleported;
        st.pos[0] = wrapWorld(ta.cx);
        st.pos[2] = wrapWorld(ta.cz);
        A.setOwnState(st);
        B.setOwnState(st);
        pump([&] { return ada.hasState && bob.hasState && ada.state.pos[0] == st.pos[0] && bob.state.pos[0] == st.pos[0]; }, 3000);
        const int r0 = srv->refusedAnimals();
        const uint16_t id = uint16_t(target);
        // A283: an ask carries the animal's pose near the asker (30 m away here)
        auto ask = [&](AnimalAttackKind kind, uint16_t station, int64_t time) {
          AnimalAttack m{kind, id, station, time};
          m.pos[0] = st.pos[0] + 3000;
          m.pos[1] = st.pos[1];
          m.pos[2] = st.pos[2];
          m.dir[2] = 1024;
          return encode(m);
        };
        // forged: Bob asks in Ada's name -> refused (0x22 to him)
        size_t mb = inbox[1].size();
        B.send(ask(AnimalAttackKind::Ask, sa, 0), Delivery::Reliable);
        pump([&] { return !attacks(1, mb).empty(); }, 2000);
        const bool forged = attacks(1, mb).size() == 1 && attacks(1, mb)[0].kind == AnimalAttackKind::Refused &&
                            srv->refusedAnimals() == r0 + 1 && srv->animals().at(target).station == 0;
        // granted to both
        size_t ma = inbox[0].size();
        mb = inbox[1].size();
        B.send(ask(AnimalAttackKind::Ask, sb, 0), Delivery::Reliable);
        pump([&] { return !attacks(0, ma).empty() && !attacks(1, mb).empty(); }, 2000);
        const bool granted = !attacks(0, ma).empty() && attacks(0, ma)[0].kind == AnimalAttackKind::Granted &&
                             attacks(0, ma)[0].station == sb && srv->animals().at(target).station == sb;
        // busy for Ada (no refusal count); Ada cannot end it; a secondary attack from the future is refused
        ma = inbox[0].size();
        A.send(ask(AnimalAttackKind::Ask, sa, 0), Delivery::Reliable);
        A.send(encode(AnimalAttack{AnimalAttackKind::Ended, id, sa, 0}), Delivery::Reliable);
        B.send(ask(AnimalAttackKind::Secondary, sb, now + 100000), Delivery::Reliable);
        pump([&] { return !attacks(0, ma).empty() && srv->refusedAnimals() == r0 + 3; }, 2000);
        const bool busy = !attacks(0, ma).empty() && attacks(0, ma)[0].kind == AnimalAttackKind::Refused &&
                          srv->refusedAnimals() == r0 + 3 && srv->animals().at(target).station == sb;
        // secondary (to all), then the end by Bob
        ma = inbox[0].size();
        B.send(ask(AnimalAttackKind::Secondary, sb, now - 1000), Delivery::Reliable);
        pump([&] { return !attacks(0, ma).empty(); }, 2000);
        bob.lastShotMs = now;  // the end with a reason the server sees (an own shot during the attack)
        B.send(encode(AnimalAttack{AnimalAttackKind::Ended, id, sb, 0}), Delivery::Reliable);
        pump([&] { return attacks(0, ma).size() >= 2; }, 2000);
        const auto am = attacks(0, ma);
        const bool second = CK(am.size() == 2) && CK(am[0].kind == AnimalAttackKind::Secondary) &&
                            CK(am[1].kind == AnimalAttackKind::Ended) && CK(srv->animals().at(target).station == 0);
        // kills: no shot -> refused; with a shot -> to all with points; again -> refused; a school -> refused
        AnimalKilled kk;
        kk.animal = id;
        kk.station = sb;
        kk.pos[0] = st.pos[0];
        kk.pos[2] = st.pos[2];
        bob.lastShotMs = now - 61000;
        B.send(encode(kk), Delivery::Reliable);
        pump([&] { return srv->refusedAnimals() == r0 + 4; }, 2000);
        const long long score0 = bob.player.score;
        bob.lastShotMs = now;
        ma = inbox[0].size();
        B.send(encode(kk), Delivery::Reliable);
        pump([&] { return count(0, ma, MsgType::AnimalKilled) == 1; }, 2000);
        bool kill = count(0, ma, MsgType::AnimalKilled) == 1 && srv->animals().at(target).killed &&
                    srv->refusedAnimals() == r0 + 4 && bob.player.score == score0;  // 0x1F: no points online
        {  // A271: the meat of the accepted kill is a pool at the reported place (upper bound place[3])
          const auto& ty = gd.animals()->types()[size_t(gd.animals()->animals()[id].type)];
          const CatalogItem* meat = gd.catalog().find(ty.trupIndex);
          bool pooled = !meat;
          for (const auto& p : srv->deposits().pools())
            if (meat && p.kind == 1 && p.item == meat->id && p.pos[0] == kk.pos[0] &&
                p.count == std::max(meat->place[2], meat->place[3]))
              pooled = true;
          kill = CK(kill) && CK(pooled);
        }
        B.send(encode(kk), Delivery::Reliable);
        AnimalKilled kg = kk;
        kg.animal = uint16_t(std::max(group, 0));
        if (group >= 0) B.send(encode(kg), Delivery::Reliable);
        pump([&] { return srv->refusedAnimals() == r0 + 5 + (group >= 0 ? 1 : 0); }, 2000);
        const bool once = srv->refusedAnimals() == r0 + 5 + (group >= 0 ? 1 : 0);
        // events: bleeding of a living animal to all; flee of the attacker / net on a simple animal refused
        const int r1 = srv->refusedAnimals();
        bool events = true;
        if (simple >= 0 && group >= 0) {
          ma = inbox[0].size();
          const uint16_t simpleId = uint16_t(simple);
          B.send(encode(AnimalEvent{AnimalEventKind::Bleed, simpleId, sb, 4, 0}), Delivery::Reliable);
          B.send(encode(AnimalEvent{AnimalEventKind::Net, uint16_t(group), sb, 0, 0}), Delivery::Reliable);
          B.send(encode(AnimalEvent{AnimalEventKind::Flee, id, sb, 0, 0}), Delivery::Reliable);  // dead, an attacker
          B.send(encode(AnimalEvent{AnimalEventKind::Net, simpleId, sb, 0, 0}), Delivery::Reliable);  // no school
          B.send(encode(AnimalEvent{AnimalEventKind::Bleed, simpleId, sa, 0, 0}), Delivery::Reliable);  // forged
          B.send(encode(AnimalEvent{AnimalEventKind::Bleed, simpleId, sb, 60000, 0}),  // A322: no such point
                 Delivery::Reliable);
          // A268: the school in the net only with Bob's net out (stepInfo 0x0F): refused first
          pump([&] { return count(0, ma, MsgType::AnimalEvent) == 1 && srv->refusedAnimals() == r1 + 5; }, 2000);
          events = CK(count(0, ma, MsgType::AnimalEvent) == 1) && CK(srv->refusedAnimals() == r1 + 5);
          SubState bn = bob.state;
          bn.netTime = 0;
          bn.weapons = {{WeaponType::Net, 7, {bn.pos[0], bn.pos[1], bn.pos[2]}, 0, 0, 0, 0}};
          for (const CatalogItem& it : cat.items)  // the net entry needs an installed net launcher
            if (it.launcher && it.ammoType == 14) {
              bob.items.push_back(inv::Item{0, it.id, 2, -1, -1, 0, 0, 0});
              break;
            }
          B.setOwnState(bn);
          pump([&] { return !bob.state.weapons.empty(); }, 2000);
          ma = inbox[0].size();
          B.send(encode(AnimalEvent{AnimalEventKind::Net, uint16_t(group), sb, 0, 0}), Delivery::Reliable);
          B.send(encode(AnimalEvent{AnimalEventKind::Net, uint16_t(group), sb, 0, 0}), Delivery::Reliable);  // once
          pump([&] { return count(0, ma, MsgType::AnimalEvent) == 1 && srv->refusedAnimals() == r1 + 6; }, 2000);
          const bool netted = CK(count(0, ma, MsgType::AnimalEvent) == 1) && CK(bob.netted.count(group) == 1);
          // caught: the school dies on the server, its count x TrupIndex is granted to Bob
          const size_t g0 = bob.granted.size();
          ma = inbox[0].size();
          AnimalKilled kn = kk;
          kn.animal = uint16_t(group);
          B.send(encode(kn), Delivery::Reliable);
          pump([&] { return count(0, ma, MsgType::AnimalKilled) == 1; }, 2000);
          const int fish = srv->gameData().animals()->animals()[size_t(group)].count;
          const bool caught = CK(count(0, ma, MsgType::AnimalKilled) == 1) && CK(srv->animals().at(group).killed) &&
                              CK(int(bob.granted.size() - g0) == fish) && CK(bob.netted.empty());
          bob.granted.resize(g0);
          events = events && netted && caught;
        }
        // the square info: the killed animal with its age, the others alive
        mb = inbox[1].size();
        B.send(encode(AnimalSquare{id}), Delivery::Reliable);
        B.send(encode(AnimalSquare{65535}), Delivery::Reliable);
        pump([&] { return count(1, mb, MsgType::AnimalSquareInfo) == 1 && srv->refusedAnimals() == r1 + 4; }, 2000);
        std::optional<AnimalSquareInfo> qi;
        for (size_t i = mb; i < inbox[1].size(); ++i)
          if (peekType(inbox[1][i]) == MsgType::AnimalSquareInfo) qi = decodeAnimalSquareInfo(inbox[1][i]);
        const bool square = qi && qi->first == id && qi->ages[0] >= 1 && qi->ages[1] == 0;
        // the restart: the kill is stored
        AnimalBoard back;
        back.resize(srv->animals().size());
        const bool restart = loadAnimals(*db, back, 0) && back.dead(target, 0, F);
        net = CK(online) && CK(forged) && CK(granted) && CK(busy) && CK(second) && CK(kill) && CK(once) && CK(events) &&
              CK(square) && CK(restart);
        A.leave();
        B.leave();
        pump([] { return false; }, 50);
      }
    }
    netAnimalsOk = codec && board && client && CK(loaded) && net;
    std::printf("netAnimals: %s\n", netAnimalsOk ? "ok" : "FAIL");
  }
}
