// Self test: the server's books: animals, life support, artifacts, noise, chat, damage, moves
#include "selftest/common.h"

void runServerBooks() {
  // A281: the server's damage book - every delivered hit is numbered (HitsTaken::seq) and booked on the
  // server's copy of the victim's ship / cargo with the client's damage function (inv::applyDamage): an honest client
  // that books and confirms it is never refused; a godmode client (confirms without the damage) gets the server's copy
  // back; an unconfirmed hit is booked after hitAckMs and saved; a SARAC the booked damage destroys is destroyed by the
  // server when its own report does not come (its late report is not booked twice); leaving does not escape a hit.
  // A283: forged animal collisions - the server follows the attacks it granted. A client that keeps a
  // collision quiet gets the server's hit (from 0, type 0xC, DamagePts) and the end for all; an end without a reason
  // the server sees is refused (the chase goes on); a claimed collision is booked at once; a chase start far from the
  // asker / a restart far from the asked pose is refused
  if (section({"animalCheat"})) {
    using namespace sarac::net;
    using namespace sarac::server;
    bool up = false, quiet = false, earlyEnd = false, claim = false, farAsk = false, farStart = false, clean = false;
    std::string err;
    if (initNetworking(&err)) {
      auto db = sarac::db::open("sqlite::memory:");
      Config cfg;
      cfg.checkJumps = cfg.checkStartPlace = false;
      cfg.checkMoves = false;  // placed freely (the movement check has its own tests)
      cfg.gameDir = vfs->gameDir().string();
      cfg.reportDir = (tmpDir() / ("opensarac_anc_rep_" + std::to_string(sysPid()))).string();
      std::unique_ptr<Transport> stp;
      std::unique_ptr<Server> srv;
      int64_t now = 0;
      const int64_t wall = 1000000;
      for (int k = 0; k < 32 && !up; ++k) {
        cfg.port = static_cast<uint16_t>(23000 + (sysPid() % 500) * 16 + k);
        stp = createTransport();
        srv = std::make_unique<Server>(cfg, *db, *stp);
        up = srv->start(wall, nullptr);
      }
      auto ts = up ? createTransport() : nullptr;
      std::unique_ptr<Client> A;
      std::vector<std::vector<uint8_t>> inbox;
      auto pump = [&](auto done, int limit, int step = 1) {
        for (int i = 0; i < limit && !done(); ++i) {
          now += step;
          srv->tick(now, wall);
          A->tick(now);
          for (auto& m : A->takeInbox()) inbox.push_back(std::move(m));
          std::this_thread::sleep_for(std::chrono::microseconds(300));
        }
        return done();
      };
      const Animals* an = up ? srv->gameData().animals() : nullptr;
      // three attacking animals near each other (one SARAC near all of them)
      std::vector<int> att;
      if (an)
        for (int i = 0; i < int(an->animals().size()) && att.size() < 3; ++i) {
          const Animal& a = an->animals()[size_t(i)];
          const AnimalType& ty = an->types()[size_t(a.type)];
          if (!ty.attack || ty.group || ty.damagePts <= 0 || !srv->gameData().animalOb(a.type)) continue;
          if (!att.empty() && std::abs(a.cx - an->animals()[size_t(att[0])].cx) + std::abs(a.cz - an->animals()[size_t(att[0])].cz) > 60000)
            continue;
          att.push_back(i);
        }
      up = up && att.size() == 3;
      SubState st;
      if (up) {
        A = std::make_unique<Client>(*ts);
        A->start("127.0.0.1:" + std::to_string(cfg.port), "Ada", 10);
        up = pump([&] { return A->state() == Client::State::Online; }, 5000);
      }
      const uint16_t sa = up ? A->welcome().station : 0;
      if (up) {
        const Animal& a0 = an->animals()[size_t(att[0])];
        st.pos[0] = wrapWorld(a0.cx);
        st.pos[2] = wrapWorld(a0.cz);
        st.pos[1] = int32_t(srv->gameData().groundHeight(a0.cx, a0.cz)) + 3000;
        st.flags = SubState::Engine | SubState::Teleported;
        A->setOwnState(st);
        A->send(encode(Destroyed{0, CauseJoinCity, 1}), Delivery::Reliable);
        up = pump([&] {
          const Server::Session* s = srv->station(sa);
          return s && s->hasState && s->shipKnown && s->started && !s->inCity && s->state.pos[0] == st.pos[0];
        }, 5000);
      }
      auto attacks = [&](size_t from) {
        std::vector<AnimalAttack> v;
        for (size_t i = from; i < inbox.size(); ++i)
          if (peekType(inbox[i]) == MsgType::AnimalAttack)
            if (auto m = decodeAnimalAttack(inbox[i])) v.push_back(*m);
        return v;
      };
      auto animalHits = [&](size_t from) {
        std::vector<Hits> v;
        for (size_t i = from; i < inbox.size(); ++i)
          if (peekType(inbox[i]) == MsgType::HitsTaken)
            if (auto h = decodeHits(inbox[i], true);
                h && h->station == 0 && !h->entries.empty() && h->entries[0].kind == DamageKind::Animal)
              v.push_back(*h);
        return v;
      };
      // the animal 30 m beside the SARAC, heading for it
      auto msg = [&](AnimalAttackKind kind, int animal, int dx, uint8_t reason = 0) {
        AnimalAttack m{kind, uint16_t(animal), sa, now};
        m.pos[0] = st.pos[0] + dx;
        m.pos[1] = st.pos[1];
        m.pos[2] = st.pos[2];
        m.dir[0] = int16_t(dx > 0 ? -1024 : 1024);
        m.reason = reason;
        return encode(m);
      };
      auto granted = [&](size_t from, int animal) {
        for (const AnimalAttack& m : attacks(from))
          if (m.animal == animal && m.kind == AnimalAttackKind::Granted) return true;
        return false;
      };
      if (up) {
        const int r0 = srv->refusedAnimals();
        const int dmg0 = an->types()[size_t(an->animals()[size_t(att[0])].type)].damagePts;
        // 1. quiet: asked, granted, started - and never a word of the collision: the server's hit and the end
        size_t m0 = inbox.size();
        A->send(msg(AnimalAttackKind::Ask, att[0], 3000), Delivery::Reliable);
        const bool g0 = pump([&] { return granted(m0, att[0]); }, 3000);
        A->send(msg(AnimalAttackKind::ChaseStarted, att[0], 3000), Delivery::Reliable);
        m0 = inbox.size();
        quiet = CK(g0) && CK(pump([&] { return srv->forcedAnimalHits() == 1; }, 2000, 20)) &&
                CK(pump([&] { return !animalHits(m0).empty() && !attacks(m0).empty(); }, 3000)) &&
                CK(animalHits(m0)[0].entries[0].amount == dmg0) && CK(attacks(m0)[0].kind == AnimalAttackKind::Ended) &&
                CK(attacks(m0)[0].station == sa) && CK(srv->animals().at(att[0]).station == 0) &&
                CK(srv->animalHits() == 1) && CK(srv->refusedAnimals() == r0);
        // 2. an end without a reason (no shot, near, early) is refused: no end for the others, the board keeps it
        m0 = inbox.size();
        A->send(msg(AnimalAttackKind::Ask, att[1], -3000), Delivery::Reliable);
        const bool g1 = pump([&] { return granted(m0, att[1]); }, 3000);
        m0 = inbox.size();
        A->send(msg(AnimalAttackKind::Ended, att[1], 0), Delivery::Reliable);
        earlyEnd = CK(g1) && CK(pump([&] { return srv->refusedAnimalEnds() == 1; }, 3000)) && CK(attacks(m0).empty()) &&
                   CK(srv->animals().at(att[1]).station == sa);
        // 3. a restart far from the asked pose is refused; then the claimed collision: booked at once, not forced
        A->send(msg(AnimalAttackKind::ChaseStarted, att[1], -3000 - 20000), Delivery::Reliable);
        farStart = CK(pump([&] { return srv->refusedAnimals() == r0 + 1; }, 3000));
        m0 = inbox.size();
        A->send(msg(AnimalAttackKind::Ended, att[1], 0, 1), Delivery::Reliable);
        claim = CK(pump([&] { return srv->animalHits() == 2; }, 3000)) &&
                CK(pump([&] { return !animalHits(m0).empty() && !attacks(m0).empty(); }, 3000)) &&
                CK(srv->forcedAnimalHits() == 1) && CK(srv->animals().at(att[1]).station == 0);
        // 4. an ask with the animal far from the asker: refused (0x22)
        m0 = inbox.size();
        A->send(msg(AnimalAttackKind::Ask, att[2], 60000), Delivery::Reliable);
        farAsk = CK(pump([&] { return !attacks(m0).empty(); }, 3000)) &&
                 CK(attacks(m0)[0].kind == AnimalAttackKind::Refused) && CK(srv->refusedAnimals() == r0 + 2) &&
                 CK(srv->animals().at(att[2]).station == 0);
        clean = CK(srv->refusedAnimalEnds() == 1);
      }
      if (A && up) {
        A->leave();
        pump([&] { return srv->onlineCount() == 0; }, 3000);
      }
      if (srv && up) srv->stop(wall);
      A.reset();
      ts.reset();
      srv.reset();
      stp.reset();
      std::error_code ec;
      std::filesystem::remove_all(cfg.reportDir, ec);
    }
    animalCheatOk = CK(up) && CK(quiet) && CK(earlyEnd) && CK(farStart) && CK(claim) && CK(farAsk) && CK(clean);
  }
  // A285: oxygen and energy of the server's copy with the client's model (LifeSupport) - an honest
  // client (its own LifeSupport at full throttle with light, a jammer that pays its units) is never corrected; full
  // tanks reported later are refused, a restart keeps the units, a jammer without energy loses its bit, a SARAC out of
  // oxygen that keeps quiet is destroyed by the server
  if (section({"lifeBook"})) {
    using namespace sarac::net;
    using namespace sarac::server;
    namespace inv = sarac::inv;
    bool up = false, honest = false, used = false, fullHack = false, throttleHack = false, restarted = false, jamOff = false, suffocated = false;
    std::string err;
    if (initNetworking(&err)) {
      auto db = sarac::db::open("sqlite::memory:");
      Config cfg;
      cfg.checkJumps = cfg.checkStartPlace = false;
      cfg.checkMoves = false;
      cfg.gameDir = vfs->gameDir().string();
      cfg.reportDir = (tmpDir() / ("opensarac_life_rep_" + std::to_string(sysPid()))).string();
      std::unique_ptr<Transport> stp, ct;
      std::unique_ptr<Server> srv;
      std::unique_ptr<Client> A;
      std::vector<std::vector<uint8_t>> inbox;
      int64_t now = 0;
      const int64_t wall = 1000000;
      auto startServer = [&]() {
        for (int k = 0; k < 32; ++k) {
          cfg.port = static_cast<uint16_t>(23000 + (sysPid() % 500) * 16 + k);
          stp = createTransport();
          srv = std::make_unique<Server>(cfg, *db, *stp);
          if (srv->start(wall, nullptr)) return true;
        }
        return false;
      };
      std::function<void()> perStep;  // the client's 20-ms tick
      auto pump = [&](auto done, int limit) {
        for (int i = 0; i < limit && !done(); ++i) {
          now += 20;
          if (perStep) perStep();
          srv->tick(now, wall);
          A->tick(now);
          for (auto& m : A->takeInbox()) inbox.push_back(std::move(m));
          std::this_thread::sleep_for(std::chrono::microseconds(300));
        }
        return done();
      };
      auto count = [&](MsgType t) {
        size_t n = 0;
        for (auto& m : inbox) n += peekType(m) == t;
        return n;
      };
      SubState st;
      st.pos[0] = 1000;
      st.flags = SubState::Engine;
      uint16_t me = 0;
      auto connect = [&]() {
        ct = createTransport();
        A = std::make_unique<Client>(*ct);
        A->start("127.0.0.1:" + std::to_string(cfg.port), "Lia", 10);
        A->setOwnState(st);
        return pump([&] { return A->state() == Client::State::Online; }, 5000) &&
               (me = A->welcome().station, true) &&
               pump([&] { return srv->station(me) && srv->station(me)->hasState; }, 5000);
      };
      up = startServer() && connect();
      if (up) A->send(encode(Destroyed{0, CauseJoinCity, 1}), Delivery::Reliable);
      up = up && pump([&] { return srv->station(me)->started && srv->station(me)->shipKnown; }, 5000);
      // (the server restarts below: its game data is read through srv, never kept)
      const Catalog cat = srv->gameData().catalog();  // a copy (srv restarts)
      auto copy = [&]() {
        const Server::Session* s = srv->station(me);
        Player p;
        srv->gameData().playerOf(s->player.saracType, s->items, s->ship, p);
        p.credits = int(s->player.account);
        p.shipClass = s->player.saracType;
        return p;
      };
      LifeSupport probe;
      auto units = [&](const inv::Ship& sh, int kind) {
        Player p;
        srv->gameData().playerOf(srv->station(me)->player.saracType, srv->station(me)->items, sh, p);
        return kind == 0 ? probe.oxygenUnits(p.ship) : probe.energyUnits(p.ship);
      };
      auto report = [&](const Player& p) {
        A->send(encode(toCargo(p.credits, p.shipClass, inv::itemsOf(p), inv::shipOf(p))), Delivery::Reliable);
      };
      if (up) {
        // 1. honest: the client's own model at full throttle and light 1, every change reported (at most every 250 ms
        //    like main.cpp); 30 s of it with the jammer (2 units at once and every 10 s, ShipSystems::usePower)
        Player p = copy();
        const ShipClass& cls = srv->gameData().classes()[size_t(p.shipClass)];
        LifeSupport life;
        LifeSupport::Input in;
        in.engines = true;
        in.throttlePct = 100;
        in.lightMode = 1;
        inv::Ship sent = inv::shipOf(p);
        int64_t sentMs = now, jamMs = -1;
        const int o0 = units(sent, 0), e0 = units(sent, 1);
        st.throttlePct = 100;  // v47: reported like World::ownReport (it stands: a jump keeps it in place)
        st.light = 1;
        st.flags = SubState::Engine | SubState::Throttle;
        A->setOwnState(st);
        perStep = [&]() {
          life.tick(p.ship, cls, in);
          if (jamMs >= 0 && now - jamMs >= 10000) {
            jamMs = now;
            p.ship.usePower(2);
          }
          if (now - sentMs >= 250 && inv::shipOf(p) != sent) {
            sent = inv::shipOf(p);
            sentMs = now;
            report(p);
          }
        };
        pump([] { return false; }, 120 * 50);
        jamMs = now;
        p.ship.usePower(2);
        st.flags = SubState::Engine | SubState::Throttle | SubState::Jammer;
        A->setOwnState(st);
        pump([] { return false; }, 30 * 50);
        st.flags = SubState::Engine | SubState::Throttle;
        A->setOwnState(st);
        jamMs = -1;
        pump([] { return false; }, 30 * 50);
        perStep = nullptr;
        pump([] { return false; }, 50);
        const inv::Ship& sv = srv->station(me)->ship;
        std::printf("lifeBook: honest 3 min - oxygen %d -> client %d server %d, energy %d -> client %d server %d, "
                    "synced %d refused %d\n", o0, units(inv::shipOf(p), 0), units(sv, 0), e0, units(inv::shipOf(p), 1),
                    units(sv, 1), srv->lifeSynced(), srv->refusedLife());
        honest = CK(srv->refusedLife() == 0) && CK(srv->lifeResent() == 0) && CK(srv->lifeSynced() <= 2) &&
                 CK(count(MsgType::CargoState) <= 1) &&
                 CK(units(sv, 0) == units(inv::shipOf(p), 0)) && CK(units(sv, 1) == units(inv::shipOf(p), 1));
        used = CK(units(sv, 0) <= o0 - 9) && CK(units(sv, 1) <= e0 - 6);
        // 1b. a client that stops reporting its consumption: the server's copy goes down by itself (40 s at 3.5 / min)
        {
          const int o1 = units(srv->station(me)->ship, 0);
          pump([] { return false; }, 40 * 50);
          used = used && CK(units(srv->station(me)->ship, 0) <= o1 - 2);
          if (used) p.ship = copy().ship;  // the client takes the server's copy (as with its next CargoState)
        }
        // 2. the tanks reported full again: refused, the server's copy goes back
        {
          Player f = p;
          for (int sl = 0; sl < int(f.ship.slots().size()); ++sl)
            if (ShipSystems::Tank* t = f.ship.tank(sl)) t->fill = t->max;
          const int r0 = srv->refusedLife();
          const size_t n0 = count(MsgType::CargoState);
          report(f);
          fullHack = CK(pump([&] { return count(MsgType::CargoState) > n0; }, 2000)) && CK(srv->refusedLife() == r0 + 1) &&
                     CK(units(srv->station(me)->ship, 0) == units(inv::shipOf(p), 0));
        }
        // 2b. full speed (22 m/s, 60 s) with the throttle reported 0 and the engines off - the server charges
        //     the engine at full throttle (3.5 / min more than the base load)
        {
          st.throttlePct = 0;
          st.light = 3;
          st.flags = 0;
          A->setOwnState(st);
          pump([] { return false; }, 50);
          const int e1 = units(srv->station(me)->ship, 1), c0 = srv->correctedThrottle();
          double x = st.pos[0];
          for (int k = 0; k < 60 * 50; ++k) {
            x += 2200 * 0.02;
            st.pos[0] = wrapWorld(float(x));
            A->setOwnState(st);
            pump([] { return false; }, 1);
          }
          const int e2 = units(srv->station(me)->ship, 1);
          std::printf("lifeBook: throttle 0 at full speed - corrected %d, energy %d -> %d\n",
                      srv->correctedThrottle() - c0, e1, e2);
          throttleHack = CK(srv->correctedThrottle() - c0 > 100) && CK(e1 - e2 >= 3) && CK(c0 == 0);
        }
        // 3. a restart keeps the units (the copy is saved with every unit)
        {
          const inv::Ship was = srv->station(me)->ship;
          A->leave();
          pump([&] { return srv->onlineCount() == 0; }, 3000);
          srv->stop(wall);
          A.reset();
          ct.reset();
          srv.reset();
          stp.reset();
          inbox.clear();
          restarted = CK(startServer()) && CK(connect()) && CK(srv->station(me)->ship == was);
        }
        // 4. energy: the client reports its cells empty, the reserve runs out (jammer 12 units / min) - the jammer bit
        //    is dropped from then on
        if (restarted) {
          Player e = copy();
          for (int sl = 0; sl < int(e.ship.slots().size()); ++sl)
            if (ShipSystems::Tank* t = e.ship.tank(sl); t && t->kind == 1) t->fill = 0;
          report(e);
          st.flags = SubState::Engine | SubState::Jammer;
          A->setOwnState(st);
          jamOff = CK(pump([&] { return srv->energyBits() > 0; }, 30 * 50)) &&
                   CK(pump([&] { return (srv->station(me)->state.flags & SubState::Jammer) == 0; }, 100)) &&
                   CK(srv->refusedLife() == 0);
        }
        // 5. oxygen: reported empty, the reserve (1 unit) runs out, no Destroyed from the client - the server destroys
        //    the SARAC (KillNotice cause 0x0E, suffocation type 0xB)
        if (restarted) {
          Player o = copy();
          for (int sl = 0; sl < int(o.ship.slots().size()); ++sl)
            if (ShipSystems::Tank* t = o.ship.tank(sl); t && t->kind == 0) t->fill = 0;
          report(o);
          const size_t k0 = count(MsgType::KillNotice);
          suffocated = CK(pump([&] { return srv->oxygenKills() > 0; }, 60 * 50)) &&
                       CK(pump([&] { return count(MsgType::KillNotice) > k0; }, 500)) && CK(srv->station(me)->destroyed);
          if (suffocated)
            for (auto it = inbox.rbegin(); it != inbox.rend(); ++it)
              if (peekType(*it) == MsgType::KillNotice) {
                const auto k = decodeKillNotice(*it);
                suffocated = CK(k && k->cause == CauseCrash && k->victim == me);
                break;
              }
        }
      }
      if (A) A->leave();
      if (srv) srv->stop(wall);
    }
    lifeBookOk = CK(up) && CK(honest) && CK(used) && CK(fullHack) && CK(throttleHack) && CK(restarted) && CK(jamOff) && CK(suffocated);
  }
  // A287: the artifacts' used time counted by the server - an honest client (its own count every 20 ms,
  // reported with its cargo) is never raised; a client that resets its time is raised, a restart keeps the time, an
  // honest client removes a used-up artifact without a refusal, one that keeps a used-up artifact loses it
  if (section({"artifactTime"})) {
    using namespace sarac::net;
    using namespace sarac::server;
    namespace inv = sarac::inv;
    bool up = false, honest = false, reset = false, restarted = false, expired = false, kept = false;
    std::string err;
    if (initNetworking(&err)) {
      auto db = sarac::db::open("sqlite::memory:");
      Config cfg;
      cfg.checkJumps = cfg.checkStartPlace = false;
      cfg.checkMoves = false;
      cfg.checkLife = false;  // the tanks are lifeBook's (the client here does not use them up)
      cfg.gameDir = vfs->gameDir().string();
      cfg.reportDir = (tmpDir() / ("opensarac_art_rep_" + std::to_string(sysPid()))).string();
      std::unique_ptr<Transport> stp, ct;
      std::unique_ptr<Server> srv;
      std::unique_ptr<Client> A;
      std::vector<std::vector<uint8_t>> inbox;
      int64_t now = 0;
      const int64_t wall = 1000000;
      auto startServer = [&]() {
        for (int k = 0; k < 32; ++k) {
          cfg.port = static_cast<uint16_t>(23500 + (sysPid() % 500) * 16 + k);
          stp = createTransport();
          srv = std::make_unique<Server>(cfg, *db, *stp);
          if (srv->start(wall, nullptr)) return true;
        }
        return false;
      };
      std::function<void()> perStep;
      auto pump = [&](auto done, int limit) {
        for (int i = 0; i < limit && !done(); ++i) {
          now += 20;
          if (perStep) perStep();
          srv->tick(now, wall);
          A->tick(now);
          for (auto& m : A->takeInbox()) inbox.push_back(std::move(m));
          std::this_thread::sleep_for(std::chrono::microseconds(300));
        }
        return done();
      };
      auto count = [&](MsgType t) {
        size_t n = 0;
        for (auto& m : inbox) n += peekType(m) == t;
        return n;
      };
      SubState st;
      st.pos[0] = 1000;
      st.flags = SubState::Engine;
      uint16_t me = 0;
      auto connect = [&]() {
        ct = createTransport();
        A = std::make_unique<Client>(*ct);
        A->start("127.0.0.1:" + std::to_string(cfg.port), "Ari", 10);
        A->setOwnState(st);
        return pump([&] { return A->state() == Client::State::Online; }, 5000) && (me = A->welcome().station, true) &&
               pump([&] { return srv->station(me) && srv->station(me)->hasState; }, 5000);
      };
      up = startServer() && connect();
      if (up) A->send(encode(Destroyed{0, CauseJoinCity, 1}), Delivery::Reliable);
      up = up && pump([&] { return srv->station(me)->started && srv->station(me)->shipKnown; }, 5000);
      // (the server restarts below: its game data is read through srv, never kept)
      const Catalog cat = srv->gameData().catalog();  // a copy (srv restarts)
      auto sess = [&]() -> Server::Session& { return *const_cast<Server::Session*>(srv->station(me)); };
      // a sonar artifact installed in a free bay of the server's copy (as a verified pickup would put it)
      int sonarId = -1;
      for (const auto& it : cat.items)
        if (it.artifact == CatalogItem::Artifact::Sonar && sonarId < 0) sonarId = it.id;
      const int life = sonarId >= 0 ? cat.find(sonarId)->artifactLifeMs : 0;
      auto install = [&](int used) {
        Server::Session& s = sess();
        Player tp = srv->gameData().emptyPlayer(s.player.saracType);
        for (int b = 0; b < int(tp.cargo.size()); ++b) {
          if (!(tp.ship.bayFlags(b) & 0x10) || !tp.ship.bayIsCargo(b)) continue;
          inv::Items with = s.items;
          with.push_back({b, sonarId, 2, used, -1, 0, 0, 0});
          if (srv->gameData().validCargo(s.player.saracType, with)) {
            s.items = with;
            return b;
          }
        }
        return -1;
      };
      auto usedOn = [&](const inv::Items& items, int bay) {
        for (const inv::Item& e : items)
          if (e.bay == bay && e.id == sonarId) return std::max(0, e.fill);
        return -1;
      };
      // the client: the server's items, its own count of the artifact (World::updateArtifacts), reported at most every
      // 250 ms (main.cpp)
      inv::Items mine;
      int bay = -1, sentUsed = -1;
      bool counting = true;
      int64_t sentMs = 0;
      const auto report = [&]() {
        const Server::Session& s = sess();
        A->send(encode(toCargo(int(s.player.account), s.player.saracType, mine, s.ship)), Delivery::Reliable);
      };
      perStep = [&]() {
        if (bay < 0) return;
        for (auto i = mine.begin(); i != mine.end(); ++i)
          if (i->bay == bay && i->id == sonarId) {
            if (counting) i->fill = std::max(0, i->fill) + 20;
            if (life > 0 && i->fill > life) mine.erase(i);  // FUN_0040eaa0: gone
            break;
          }
        const int u = usedOn(mine, bay);
        if (now - sentMs >= 250 && u != sentUsed) {
          sentUsed = u;
          sentMs = now;
          report();
        }
      };
      if (up && life > 0) {
        pump([] { return false; }, 100);  // the answers to the city entry
        bay = install(0);
        mine = sess().items;
        // 1. honest 60 s
        const size_t c0 = count(MsgType::CargoState);
        pump([] { return false; }, 60 * 50);
        const int su = usedOn(sess().items, bay), cu = usedOn(mine, bay);
        std::printf("artifactTime: honest 60 s - client %d server %d ms, raised %d, cargo refused %d, cargo sent %d, "
                    "items %d credits %d\n", cu, su, srv->artifactsRaised(), srv->refusedCargo(),
                    int(count(MsgType::CargoState) - c0), srv->refusedItems(), srv->refusedCredits());
        honest = CK(bay >= 0) && CK(srv->artifactsRaised() == 0) && CK(srv->refusedCargo() == 0) &&
                 CK(count(MsgType::CargoState) == c0) && CK(cu >= 59000) && CK(std::abs(su - cu) <= cfg.artifactSlackMs);
        // 2. the client says 0 again: raised, the server's copy goes back
        {
          const size_t n0 = count(MsgType::CargoState);
          for (inv::Item& e : mine)
            if (e.bay == bay) e.fill = 0;
          reset = CK(pump([&] { return count(MsgType::CargoState) > n0; }, 500)) && CK(srv->artifactsRaised() >= 1) &&
                  CK(usedOn(sess().items, bay) >= cu);
          if (auto cs = decodeCargoState(inbox.back())) mine = fromCargo(*cs);  // the client takes the server's copy
        }
        // 3. a restart keeps the time (saved with the reports, at the latest every ArtifactSaveMs)
        {
          perStep = nullptr;
          const int was = usedOn(sess().items, bay);
          A->leave();
          pump([&] { return srv->onlineCount() == 0; }, 3000);
          srv->stop(wall);
          A.reset();
          ct.reset();
          srv.reset();
          stp.reset();
          inbox.clear();
          restarted = CK(startServer()) && CK(connect()) && CK(usedOn(sess().items, bay) >= was - cfg.artifactSaveMs) &&
                      CK(usedOn(sess().items, bay) <= was + 1000);
          mine = sess().items;
          sentUsed = -1;
        }
        // 4. honest to the end of its life: the client removes it, nothing refused
        if (restarted) {
          for (inv::Items* l : {&sess().items, &mine})
            for (inv::Item& e : *l)
              if (e.bay == bay && e.id == sonarId) e.fill = life - 3000;
          const int r0 = srv->refusedCargo(), x0 = srv->artifactsExpired();
          perStep = [&]() {  // as above
            for (auto i = mine.begin(); i != mine.end(); ++i)
              if (i->bay == bay && i->id == sonarId) {
                i->fill = std::max(0, i->fill) + 20;
                if (i->fill > life) mine.erase(i);
                break;
              }
            const int u = usedOn(mine, bay);
            if (now - sentMs >= 250 && u != sentUsed) {
              sentUsed = u;
              sentMs = now;
              report();
            }
          };
          pump([] { return false; }, 8 * 50);
          expired = CK(usedOn(mine, bay) < 0) && CK(usedOn(sess().items, bay) < 0) && CK(srv->refusedCargo() == r0) &&
                    CK(srv->artifactsExpired() == x0);
        }
        // 5. a client that stops its count and keeps the artifact: raised with every report, gone at the server's
        //    lifetime (+ ArtifactSlackMs), its later reports with it refused
        if (expired) {
          bay = install(life - 4000);
          mine = sess().items;
          counting = false;
          perStep = [&]() {
            if (now - sentMs >= 250) {
              sentMs = now;
              report();
            }
          };
          const int r0 = srv->refusedCargo();
          pump([] { return false; }, 10 * 50);
          kept = CK(srv->artifactsExpired() >= 1) && CK(usedOn(sess().items, bay) < 0) && CK(srv->refusedCargo() > r0);
        }
      }
      if (A) A->leave();
      if (srv) srv->stop(wall);
    }
    artifactTimeOk = CK(up) && CK(honest) && CK(reset) && CK(restarted) && CK(expired) && CK(kept);
  }
  // A288: the noise is the server's - a World reporting online (full throttle, slow, relief sonar,
  // silent running and its end) is never corrected; a forged noise, silent running at full throttle and the relief
  // sonar in silent running are
  if (section({"noiseCheck"})) {
    using namespace sarac::net;
    using namespace sarac::server;
    bool up = false, honest = false, forgedNoise = false, forgedSilent = false, forgedRelief = false;
    int kinds = 0;
    std::string err;
    if (initNetworking(&err)) {
      auto db = sarac::db::open("sqlite::memory:");
      Config cfg;
      cfg.checkJumps = cfg.checkStartPlace = false;
      cfg.gameDir = vfs->gameDir().string();
      cfg.reportDir = (tmpDir() / ("opensarac_noise_rep_" + std::to_string(sysPid()))).string();
      std::unique_ptr<Transport> stp;
      std::unique_ptr<Server> srv;
      for (int k = 0; k < 32 && !up; ++k) {
        cfg.port = static_cast<uint16_t>(24000 + (sysPid() % 500) * 16 + k);
        stp = createTransport();
        srv = std::make_unique<Server>(cfg, *db, *stp);
        up = srv->start(1000000, nullptr);
      }
      auto ct = createTransport();
      Client A(*ct);
      int64_t now = 0;
      std::function<void()> perStep;
      auto pump = [&](auto done, int limit) {
        for (int i = 0; i < limit && !done(); ++i) {
          now += 20;
          if (perStep) perStep();
          srv->tick(now, 1000000);
          A.tick(now);
          A.takeInbox();
          std::this_thread::sleep_for(std::chrono::microseconds(300));
        }
        return done();
      };
      FrontEnd fe(*vfs);
      fe.newPlayer();
      TestWorld world(*vfs);
      world.setCargo(&fe.player.cargo);
      world.setPlayer(&fe.player);
      world.setShip(&fe.player.ship);
      world.setShipClass(fe.player.shipClass);
      // (the server restarts below: its game data is read through srv, never kept)
      int cx = 0, cz = 0, cw = 0, cd = 0;
      up = up && srv->gameData().cityArea(1, cx, cz, cw, cd);
      float x0 = float(cx + cw / 2) + 40000.0f, z0 = float(cz + cd / 2);
      for (int k = 0; up && k < 50 && srv->gameData().insideObject(x0, srv->gameData().groundHeight(x0, z0) + 3000, z0); ++k) x0 += 2000.0f;
      world.setSubWorldPose(x0, srv->gameData().groundHeight(x0, z0) + 6000, z0, 0);
      bool first = true;
      perStep = [&]() {
        world.update(0.02f);
        SubState s = toSubState(world.ownReport());
        if (first) s.flags |= SubState::Teleported;
        A.setOwnState(s);
      };
      uint16_t me = 0;
      if (up) {
        A.start("127.0.0.1:" + std::to_string(cfg.port), "Noi", 10);
        up = pump([&] { return A.state() == Client::State::Online; }, 5000) && (me = A.welcome().station, true) &&
             pump([&] { return srv->station(me) && srv->station(me)->hasState; }, 5000);
        first = false;
      }
      if (up) {
        std::set<int> seen;
        auto hold = [&](int ticks) {
          for (int k = 0; k < ticks; ++k) {
            pump([] { return false; }, 1);
            seen.insert(srv->station(me)->state.noise);
          }
        };
        const int c0 = srv->correctedNoise(), s0 = srv->correctedStates();
        world.subAction(SubAction::ThrottleUp, true);
        hold(150);
        world.subAction(SubAction::ThrottleUp, false);
        hold(150);
        world.subAction(SubAction::ThrottleDown, true);
        hold(60);
        world.subAction(SubAction::ThrottleDown, false);
        hold(100);
        for (int k = 0; k < 4 && !world.reliefActive(); ++k)
          world.cycleSonarView();  // FUN_004bef00: every second press
        hold(150);
        const bool relief = world.reliefActive();
        world.silentKey();
        hold(300);
        const bool silent = world.silentRunning();
        world.silentKey();  // ends after 5000 ms
        hold(400);
        kinds = int(seen.size());
        std::printf("noiseCheck: honest - %d noise values, relief %d silent %d, corrected noise %d states %d\n", kinds,
                    relief, silent, srv->correctedNoise() - c0, srv->correctedStates() - s0);
        honest = CK(relief) && CK(silent) && CK(!world.silentRunning()) && CK(kinds >= 3) &&
                 CK(srv->correctedNoise() == c0) && CK(srv->correctedStates() == s0);
        // forged reports (the World stops; a jump puts the SARAC where it is)
        perStep = nullptr;
        const SubState base = srv->station(me)->state;
        const ShipClass& sc = srv->gameData().classes()[size_t(base.shipType)];
        const ShipSystems& ducts = srv->station(me)->limitsPlayer.ship;
        auto send = [&](SubState s) {
          s.flags |= SubState::Teleported;
          A.setOwnState(s);
          pump([] { return false; }, 30);
          return srv->station(me)->state;
        };
        {
          SubState f = base;
          f.throttlePct = 100;
          f.flags = SubState::Engine | SubState::Throttle;
          f.noise = 0;
          const SubState g = send(f);
          forgedNoise = CK(g.noise == sensorValuesOf(sc, false, 100, false, &ducts).noise) && CK(g.noise > 0);
        }
        {
          SubState f = base;
          f.throttlePct = 100;
          f.flags = SubState::Engine | SubState::Throttle | SubState::Silent;
          f.noise = uint8_t(sensorValuesOf(sc, true, 0, false, &ducts).noise);
          const SubState g = send(f);
          forgedSilent = CK(!(g.flags & SubState::Silent)) && CK(g.noise == sensorValuesOf(sc, false, 100, false, &ducts).noise);
        }
        {
          SubState f = base;
          f.throttlePct = 0;
          f.flags = SubState::Silent | SubState::Relief;
          const SubState g = send(f);
          forgedRelief = CK((g.flags & SubState::Silent) != 0) && CK(!(g.flags & SubState::Relief)) &&
                         CK(g.noise == sensorValuesOf(sc, true, 0, false, &ducts).noise);
        }
      }
      A.leave();
      if (srv) srv->stop(1000000);
    }
    noiseCheckOk = CK(up) && CK(honest) && CK(forgedNoise) && CK(forgedSilent) && CK(forgedRelief);
  }
  // A284: radio flood limit - a token bucket per player (by name) for ChatSay / ChatPrivate / ChatFind /
  // ReportPlayer; honest radio (one message every 1.5 s) untouched, a flood cut to the burst, a new login does not
  // refill the bucket, a pause does
  if (section({"chatFlood"})) {
    using namespace sarac::net;
    using namespace sarac::server;
    TokenBucket tb;
    int got = 0;
    for (int i = 0; i < 30; ++i) got += tb.take(0, 60, 20);
    const bool bucket = CK(got == 20) && CK(!tb.take(500, 60, 20)) && CK(tb.take(1000, 60, 20)) && CK(!tb.take(1000, 60, 20));
    Config pc;
    const bool cfgOk = CK(parseConfig("ChatPerMinute = 30\nChatBurst = 5\nFutureSlackMs = 2000\n", pc) && pc.chatPerMinute == 30 &&
                            pc.chatBurst == 5 && pc.futureSlackMs == 2000) &&
                       CK(!parseConfig("ChatBurst = 0\n", pc));
    bool up = false, honest = false, flood = false, relog = false, pause = false, others = false;
    std::string err;
    if (initNetworking(&err)) {
      auto db = sarac::db::open("sqlite::memory:");
      Config cfg;
      cfg.checkJumps = cfg.checkStartPlace = false;
      cfg.checkMoves = false;
      cfg.gameDir = vfs->gameDir().string();
      cfg.reportDir = (tmpDir() / ("opensarac_flood_rep_" + std::to_string(sysPid()))).string();
      std::unique_ptr<Transport> stp;
      std::unique_ptr<Server> srv;
      int64_t now = 0;
      const int64_t wall = 1000000;
      for (int k = 0; k < 32 && !up; ++k) {
        cfg.port = static_cast<uint16_t>(25000 + (sysPid() % 500) * 16 + k);
        stp = createTransport();
        srv = std::make_unique<Server>(cfg, *db, *stp);
        up = srv->start(wall, nullptr);
      }
      std::vector<std::unique_ptr<Transport>> ts(2);
      std::vector<std::unique_ptr<Client>> cs(2);
      std::vector<std::vector<std::vector<uint8_t>>> inbox(2);
      auto pump = [&](auto done, int limit, int step = 1) {
        for (int i = 0; i < limit && !done(); ++i) {
          now += step;
          srv->tick(now, wall);
          for (size_t k = 0; k < cs.size(); ++k) {
            if (!cs[k]) continue;
            cs[k]->tick(now);
            for (auto& m : cs[k]->takeInbox()) inbox[k].push_back(std::move(m));
          }
          std::this_thread::sleep_for(std::chrono::microseconds(300));
        }
        return done();
      };
      const char* names[] = {"Ada", "Bob"};
      auto connect = [&](size_t i) {
        ts[i] = createTransport();
        cs[i] = std::make_unique<Client>(*ts[i]);
        cs[i]->start("127.0.0.1:" + std::to_string(cfg.port), names[i], 10);
        if (!pump([&] { return cs[i]->state() == Client::State::Online; }, 5000)) return false;
        cs[i]->send(encode(ChatChannel{1, 20}), Delivery::Reliable);
        cs[i]->send(encode(Destroyed{0, CauseJoinCity, 1}), Delivery::Reliable);
        const uint16_t st = cs[i]->welcome().station;
        return pump([&] {
          const Server::Session* x = srv->station(st);
          return x && x->player.city == 1 && x->chatChannels[1] == 20;
        }, 5000);
      };
      up = up && connect(0) && connect(1);
      auto heard = [&] {
        size_t n = 0;
        for (const auto& m : inbox[1]) n += peekType(m) == MsgType::ChatRelay;
        return n;
      };
      if (up) {
        // 1. honest: 40 messages, one every 1.5 s - all relayed
        for (int i = 0; i < 40; ++i) {
          cs[0]->send(encode(ChatSay{20, "Zeile " + std::to_string(i)}), Delivery::Reliable);
          pump([&] { return heard() >= size_t(i + 1); }, 1500);
          pump([] { return false; }, 15, 100);
        }
        honest = CK(heard() == 40) && CK(srv->refusedChatFlood() == 0);
        // 2. a flood of 300 at once: the burst (20, plus what refills meanwhile) gets through
        const size_t h0 = heard();
        for (int i = 0; i < 300; ++i) cs[0]->send(encode(ChatSay{20, "Flut"}), Delivery::Reliable);
        pump([&] { return srv->refusedChatFlood() + int(heard() - h0) >= 300; }, 5000);
        flood = CK(heard() - h0 >= 20) && CK(heard() - h0 <= 25) && CK(srv->refusedChatFlood() >= 275);
        // 3. Ada logs in again: her bucket stays empty
        const int f0 = srv->refusedChatFlood();
        cs[0]->leave();
        pump([&] { return srv->onlineCount() == 1; }, 3000);
        relog = CK(connect(0));
        for (int i = 0; i < 5; ++i) cs[0]->send(encode(ChatFind{"Bob"}), Delivery::Reliable);
        relog = relog && CK(pump([&] { return srv->refusedChatFlood() >= f0 + 4; }, 3000));
        // 4. Bob is not affected; after a pause Ada may talk again
        const size_t h1 = heard();
        cs[1]->send(encode(ChatSay{20, "Bob"}), Delivery::Reliable);
        others = CK(pump([&] {
          for (const auto& m : inbox[0])
            if (peekType(m) == MsgType::ChatRelay)
              if (auto c = decodeChatRelay(m); c && c->text == "Bob") return true;
          return false;
        }, 3000));
        pump([] { return false; }, 30, 1000);
        const int f1 = srv->refusedChatFlood();
        for (int i = 0; i < 20; ++i) cs[0]->send(encode(ChatSay{20, "wieder"}), Delivery::Reliable);
        pause = CK(pump([&] { return heard() >= h1 + 20; }, 3000)) && CK(srv->refusedChatFlood() == f1);
        for (auto& c : cs)
          if (c) c->leave();
        pump([&] { return srv->onlineCount() == 0; }, 3000);
        srv->stop(wall);
      }
      cs.clear();
      ts.clear();
      srv.reset();
      stp.reset();
      std::error_code ec;
      std::filesystem::remove_all(cfg.reportDir, ec);
    }
    chatFloodOk = CK(bucket) && CK(cfgOk) && CK(up) && CK(honest) && CK(flood) && CK(relog) && CK(others) && CK(pause);
  }
  if (section({"damageBook"})) {
    using namespace sarac::net;
    using namespace sarac::server;
    namespace inv = sarac::inv;
    bool up = false, honest = false, godmode = false, noAck = false, saved = false, restarted = false, forced = false,
         lateIgnored = false, leaveBooked = false, clean = false;
    std::string err;
    if (initNetworking(&err)) {
      auto db = sarac::db::open("sqlite::memory:");
      Config cfg;
      cfg.checkJumps = cfg.checkStartPlace = false;
      cfg.checkMoves = false;  // and place them freely (the movement check has its own tests)
      cfg.gameDir = vfs->gameDir().string();
      cfg.reportDir = (tmpDir() / ("opensarac_dmg_rep_" + std::to_string(sysPid()))).string();
      std::unique_ptr<Transport> stp;
      std::unique_ptr<Server> srv;
      int64_t now = 0;
      const int64_t wall = 1000000;
      auto startServer = [&]() {
        for (int k = 0; k < 32; ++k) {
          cfg.port = static_cast<uint16_t>(21000 + (sysPid() % 500) * 16 + k);
          stp = createTransport();
          srv = std::make_unique<Server>(cfg, *db, *stp);
          if (srv->start(wall, nullptr)) return true;
        }
        return false;
      };
      std::vector<std::unique_ptr<Transport>> ts;
      std::vector<std::unique_ptr<Client>> cs;
      std::vector<std::vector<std::vector<uint8_t>>> inbox(3);
      auto pump = [&](auto done, int limit, int step = 1) {
        for (int i = 0; i < limit && !done(); ++i) {
          now += step;
          srv->tick(now, wall);
          for (size_t k = 0; k < cs.size(); ++k) {
            if (!cs[k]) continue;
            cs[k]->tick(now);
            for (auto& m : cs[k]->takeInbox()) inbox[k].push_back(std::move(m));
          }
          std::this_thread::sleep_for(std::chrono::microseconds(500));
        }
        return done();
      };
      auto count = [&](size_t k, MsgType t) {
        size_t n = 0;
        for (auto& m : inbox[k]) n += peekType(m) == t;
        return n;
      };
      auto last = [&](size_t k, MsgType t) -> std::optional<std::vector<uint8_t>> {
        for (auto it = inbox[k].rbegin(); it != inbox[k].rend(); ++it)
          if (peekType(*it) == t) return *it;
        return std::nullopt;
      };
      const char* names[] = {"Ada", "Bob", "Cid"};
      auto connect = [&](size_t i) {
        ts.resize(3);
        cs.resize(3);
        ts[i] = createTransport();
        cs[i] = std::make_unique<Client>(*ts[i]);
        cs[i]->start("127.0.0.1:" + std::to_string(cfg.port), names[i], 10);
        SubState st;
        st.pos[0] = 1000 + int32_t(i) * 600;
        st.flags = SubState::Engine;
        cs[i]->setOwnState(st);
      };
      up = startServer();
      for (size_t i = 0; up && i < 3; ++i) connect(i);
      up = up && pump([&] {
        for (auto& c : cs)
          if (c->state() != Client::State::Online) return false;
        return true;
      }, 5000);
      uint16_t st[3] = {};
      for (size_t i = 0; up && i < 3; ++i) {
        st[i] = cs[i]->welcome().station;
        cs[i]->send(encode(Destroyed{0, CauseJoinCity, uint8_t(i + 1)}), Delivery::Reliable);
      }
      up = up && pump([&] {
        for (int i = 0; i < 3; ++i) {
          const Server::Session* s = srv->station(st[i]);
          if (!s || !s->hasState || !s->shipKnown || !s->started) return false;
        }
        return true;
      }, 5000);
      // (the server restarts below: its game data is read through srv, never kept)
      const Catalog cat = srv->gameData().catalog();  // a copy (srv restarts)
      // the client side: its copy (= the server's), the hit booked like World::damageShip, confirmed
      auto copyOf = [&](int i) {
        const Server::Session* s = srv->station(st[i]);
        Player p;
        srv->gameData().playerOf(s->player.saracType, s->items, s->ship, p);
        p.credits = int(s->player.account);
        return p;
      };
      auto reportOf = [&](int i, const Player& p, uint32_t seq) {
        auto m = toCargo(p.credits, p.shipClass, inv::itemsOf(p), inv::shipOf(p));
        m.hitsApplied = seq;
        cs[size_t(i)]->send(encode(m), Delivery::Reliable);
      };
      auto hit = [&](int from, int to, const std::vector<HitEntry>& e) -> std::optional<Hits> {
        const size_t n0 = count(size_t(to), MsgType::HitsTaken);
        cs[size_t(from)]->send(encode(Hits{st[to], e}, false), Delivery::Reliable);
        if (!pump([&] { return count(size_t(to), MsgType::HitsTaken) > n0; }, 3000)) return std::nullopt;
        return decodeHits(*last(size_t(to), MsgType::HitsTaken), true);
      };
      auto hull = [&](const inv::Ship& sh) {  // all damage of the ship's parts
        long long d = 0;
        for (const inv::ShipPart& e : sh) d += e.damage;
        return d;
      };
      if (up) {
        // 1. honest: Ada books Bob's hit with the shared damage function and confirms it - accepted as reported
        {
          Player p = copyOf(0);
          const auto h = hit(1, 0, {{DamageKind::LightTorpedo, 1, 1, 60}});
          if (h) for (const HitEntry& e : h->entries) inv::applyDamage(p, cat, e.amount, e.value, e.kind);
          if (h) reportOf(0, p, h->seq);
          honest = CK(h && h->seq == 1) &&
                   CK(pump([&] { return srv->station(st[0])->ship == inv::shipOf(p) &&
                                        srv->station(st[0])->pendingHits.empty(); }, 3000)) &&
                   CK(srv->refusedDamage() == 0) && CK(hull(inv::shipOf(p)) > 0);
        }
        // 2. godmode: Ada confirms the next hit but reports her old state - refused, the server's copy goes back
        {
          const Player p = copyOf(0);
          const auto h = hit(1, 0, {{DamageKind::LightTorpedo, 1, 1, 60}});
          const size_t c0 = count(0, MsgType::CargoState);
          if (h) reportOf(0, p, h->seq);
          godmode = CK(h && h->seq == 2) && CK(pump([&] { return srv->refusedDamage() == 1; }, 3000)) &&
                    CK(pump([&] { return count(0, MsgType::CargoState) > c0; }, 3000));
          if (godmode) {
            const auto back = decodeCargoState(*last(0, MsgType::CargoState));
            godmode = CK(back && hull(fromShipEntries(back->ship)) > hull(inv::shipOf(p))) &&
                      CK(srv->station(st[0])->ship == fromShipEntries(back->ship));
          }
        }
        // 3. no confirmation: booked by the server after hitAckMs, sent and saved (Players.CargoSpace2)
        {
          const long long before = hull(srv->station(st[0])->ship);
          const size_t c0 = count(0, MsgType::CargoState);
          const auto h = hit(1, 0, {{DamageKind::LightTorpedo, 1, 1, 60}});
          noAck = CK(h.has_value()) && CK(!srv->station(st[0])->pendingHits.empty()) &&
                  CK(pump([&] { return srv->refusedHitAcks() == 1; }, 200, 20)) &&
                  CK(pump([&] { return count(0, MsgType::CargoState) > c0; }, 3000)) &&
                  CK(hull(srv->station(st[0])->ship) > before);
          PlayerStore ps(*db);
          const auto r = ps.find("Ada", cfg.gameMode);
          inv::Ship dbShip;
          saved = CK(r.has_value()) && CK(r && inv::shipFromText(r->cargoSpace[1], dbShip)) &&
                  CK(dbShip == srv->station(st[0])->ship);
        }
        // 4. a restart keeps the booked damage (the cargo is loaded from the record at login)
        {
          const inv::Ship was = srv->station(st[0])->ship;
          for (auto& c : cs) c->leave();
          pump([&] { return srv->onlineCount() == 0; }, 3000);
          srv->stop(wall);
          cs.clear();
          ts.clear();
          srv.reset();
          stp.reset();
          inbox.assign(3, {});
          restarted = CK(startServer());
          for (size_t i = 0; restarted && i < 3; ++i) connect(i);
          restarted = restarted && CK(pump([&] {
            for (auto& c : cs)
              if (c->state() != Client::State::Online) return false;
            return true;
          }, 5000));
          for (size_t i = 0; restarted && i < 3; ++i) st[i] = cs[i]->welcome().station;
          restarted = restarted && CK(pump([&] {
            for (int i = 0; i < 3; ++i)
              if (!srv->station(st[i]) || !srv->station(st[i])->hasState) return false;
            return true;
          }, 5000)) && CK(srv->station(st[0])->ship == was);
        }
        // 5. the booked damage destroys Ada; she does not report it - the server destroys her (KillNotice, Bob gets
        //    the kill); her late own report is not booked again
        if (restarted) {
          Player p = copyOf(0);
          std::vector<HitEntry> lethal;
          while (!p.ship.destroyed() && lethal.size() < kMaxHitEntries) {
            lethal.push_back({DamageKind::LightTorpedo, 1, 1, 255});
            inv::applyDamage(p, cat, 255, 1, DamageKind::LightTorpedo, cfg.hitKlpPad);
          }
          const long long kills0 = srv->station(st[1])->player.kills;
          const auto h = hit(1, 0, lethal);
          forced = CK(h.has_value()) && CK(p.ship.destroyed()) &&
                   CK(pump([&] { return srv->forcedKills() == 1; }, 400, 20)) && CK(srv->station(st[0])->destroyed) &&
                   CK(srv->station(st[1])->player.kills == kills0 + 1) &&
                   CK(pump([&] { return last(0, MsgType::KillNotice).has_value(); }, 3000));
          if (forced) {
            const auto n = decodeKillNotice(*last(0, MsgType::KillNotice));
            forced = CK(n && n->victim == st[0] && n->shooter == st[1]);
          }
          const long long downed = srv->station(st[0])->player.downed;
          cs[0]->send(encode(Destroyed{st[1], CauseKilled, 0}), Delivery::Reliable);
          pump([] { return false; }, 200);
          lateIgnored = CK(srv->station(st[0])->player.downed == downed) &&
                        CK(srv->station(st[1])->player.kills == kills0 + 1);
        }
        // 6. leaving with an unconfirmed hit: booked before the cargo is saved
        if (restarted) {
          const long long before = hull(srv->station(st[2])->ship);
          const auto h = hit(1, 2, {{DamageKind::LightTorpedo, 1, 1, 60}});
          cs[2]->leave();
          pump([&] { return srv->onlineCount() == 2; }, 3000);
          PlayerStore ps(*db);
          const auto r = ps.find("Cid", cfg.gameMode);
          inv::Ship dbShip;
          leaveBooked = CK(h.has_value()) && CK(r && inv::shipFromText(r->cargoSpace[1], dbShip)) &&
                        CK(hull(dbShip) > before);
        }
        // no other refusal on the way (honest steps stay clean)
        std::string what;
        // (the test clients' standing reports are corrected - not part of this test)
        clean = CK(soakRefusedSum(*srv, &what) ==
                   srv->refusedDamage() + srv->refusedHitAcks() + srv->forcedKills() + srv->correctedStates() +
                   srv->correctedNoise());
        if (!clean) std::printf("damageBook: refusals%s\n", what.c_str());
        for (auto& c : cs)
          if (c) c->leave();
        pump([&] { return srv->onlineCount() == 0; }, 3000);
        srv->stop(wall);
      }
      cs.clear();
      ts.clear();
      srv.reset();
      stp.reset();
      std::filesystem::remove_all(cfg.reportDir);
    }
    damageBookOk = CK(up) && CK(honest) && CK(godmode) && CK(noAck) && CK(saved) && CK(restarted) && CK(forced) &&
                   CK(lateIgnored) && CK(leaveBooked) && CK(clean);
    std::printf("damageBook: up %d honest %d godmode %d noAck %d saved %d restart %d forced %d late %d leave %d %s\n", up,
                honest, godmode, noAck, saved, restarted, forced, lateIgnored, leaveBooked, damageBookOk ? "ok" : "FAIL");
  }
  // A282: the server's movement check against cheating clients - a speedhack (twice the ship's speed), a
  // report below the seabed and above the surface, a drive through a city building (the second report inside is
  // refused, the correction puts it back outside), pressure damage near the surface dealt by the server (station 0,
  // type 10); an honest drive at 90 % of the ship's speed is never refused
  if (section({"moveCheat"})) {
    using namespace sarac::net;
    using namespace sarac::server;
    bool up = false, honest = false, speed = false, ground = false, surface = false, wall = false, pressure = false;
    std::string wallWhy;
    int vmax = 0;
    std::string err;
    if (initNetworking(&err)) {
      auto db = sarac::db::open("sqlite::memory:");
      Config cfg;
      cfg.checkJumps = cfg.checkStartPlace = false;  // the test puts the SARAC in place with the jump bit; the movement check stays on
      cfg.gameDir = vfs->gameDir().string();
      cfg.reportDir = (tmpDir() / ("opensarac_mv_rep_" + std::to_string(sysPid()))).string();
      std::unique_ptr<Transport> stp;
      std::unique_ptr<Server> srv;
      for (int k = 0; k < 32 && !up; ++k) {
        cfg.port = static_cast<uint16_t>(22000 + (sysPid() % 500) * 16 + k);
        stp = createTransport();
        srv = std::make_unique<Server>(cfg, *db, *stp);
        up = srv->start(1000000, nullptr);
      }
      auto ct = createTransport();
      Client A(*ct);
      std::vector<std::vector<uint8_t>> inbox;
      int64_t now = 0;
      int corrections = 0;
      std::optional<SubState> lastCorr;
      auto pump = [&](auto done, int limit) {
        for (int i = 0; i < limit && !done(); ++i) {
          now += 20;
          srv->tick(now, 1000000);
          A.tick(now);
          for (auto& m : A.takeInbox()) inbox.push_back(std::move(m));
          if (auto c = A.takeCorrection()) {
            ++corrections;
            lastCorr = c;
          }
          std::this_thread::sleep_for(std::chrono::microseconds(300));
        }
        return done();
      };
      const GameData& gd = srv->gameData();
      SubState st;
      st.flags = SubState::Engine;
      auto at = [&](float x, float y, float z, bool jump) {
        st.pos[0] = wrapWorld(x);
        st.pos[1] = int32_t(y);
        st.pos[2] = wrapWorld(z);
        st.flags = SubState::Engine | (jump ? SubState::Teleported : 0u);
        A.setOwnState(st);
      };
      // an open-sea place: city 1's centre + 40 km, nothing solid there
      int cx = 0, cz = 0, cw = 0, cd = 0;
      up = up && gd.cityArea(1, cx, cz, cw, cd);
      float x0 = float(cx + cw / 2) + 40000.0f, z0 = float(cz + cd / 2);
      for (int k = 0; up && k < 50 && gd.insideObject(x0, gd.groundHeight(x0, z0) + 3000, z0); ++k) x0 += 2000.0f;
      if (up) {
        A.start("127.0.0.1:" + std::to_string(cfg.port), "Mover", 10);
        at(x0, gd.groundHeight(x0, z0) + 3000, z0, false);
        up = pump([&] { return A.state() == Client::State::Online && srv->station(A.welcome().station) &&
                               srv->station(A.welcome().station)->hasState; }, 5000);
      }
      if (up) {
        const uint16_t me = A.welcome().station;
        {
          Player p = gd.emptyPlayer(0);
          vmax = move::maxSpeed(gd.classes()[0], p, gd.catalog(), false);
        }
        // a drive along x at the given speed for ms; the terrain lifts it (y >= ground + 1500)
        auto drive = [&](double v, int ms) {
          double x = st.pos[0];
          for (int t = 0; t < ms; t += 20) {
            x += v * 0.02;
            const float g = gd.groundHeight(float(x), float(st.pos[2]));
            at(float(x), std::max(float(st.pos[1]), g + 1500.0f), float(st.pos[2]), false);
            pump([] { return false; }, 1);
          }
        };
        // 1. honest at 90 %
        drive(vmax * 0.9, 8000);
        honest = CK(srv->refusedMoves() == 0) && CK(corrections == 0);
        // 2. speedhack: twice the speed - refused within the window, corrected
        drive(vmax * 2.0, 8000);
        speed = CK(srv->refusedMoves() > 0) && CK(corrections > 0);
        // back in place by a jump (the server's last accepted position)
        const Server::Session* s = srv->station(me);
        at(float(s->state.pos[0]), float(s->state.pos[1]), float(s->state.pos[2]), true);
        pump([] { return false; }, 50);
        st.flags = SubState::Engine;
        A.setOwnState(st);
        pump([] { return false; }, 50);
        // 3. below the seabed / above the surface
        int r0 = srv->refusedMoves();
        const float gx = float(st.pos[0]), gz = float(st.pos[2]);
        at(gx, gd.groundHeight(gx, gz) - 2000.0f, gz, false);
        ground = CK(pump([&] { return srv->refusedMoves() > r0; }, 100)) &&
                 CK(srv->station(me)->state.pos[1] >= gd.groundHeight(gx, gz) - 300);
        at(gx, gd.groundHeight(gx, gz) + 3000, gz, false);
        pump([] { return false; }, 30);
        // just below the surface (a jump, waited for: under the load of the parallel shards a report may take long),
        // then 1000 cm above it
        at(gx, gd.seaLevel() + 29000.0f, gz, true);
        pump([&] { return srv->station(me)->state.pos[1] == st.pos[1]; }, 1000);
        st.flags = SubState::Engine;
        A.setOwnState(st);
        pump([] { return false; }, 30);
        r0 = srv->refusedMoves();
        at(gx, gd.seaLevel() + 29500.0f + 1000.0f, gz, false);
        surface = CK(pump([&] { return srv->refusedMoves() > r0; }, 1000));
        if (!surface)
          std::printf("moveCheat: sea %.0f ground %.0f reported %d server %d\n", gd.seaLevel(), gd.groundHeight(gx, gz),
                      st.pos[1], srv->station(me)->state.pos[1]);
        at(gx, gd.groundHeight(gx, gz) + 3000, gz, false);
        pump([] { return false; }, 30);
        // 4. through a city building: a point inside (a city's centre, scanned upwards), the free place in front of it;
        // for city 1 and a city at negative world coordinates (the net positions wrap there, A292)
        auto wallhack = [&](int city, std::string& why) {
          int ax = 0, az = 0, aw = 0, ad = 0;
          if (!gd.cityArea(city, ax, az, aw, ad)) return false;
          float bx = 0, bz = 0, by = 0;
          bool found = false;
          for (int gx2 = ax; gx2 < ax + aw && !found; gx2 += 2000)
            for (int gz2 = az; gz2 < az + ad && !found; gz2 += 2000)
              for (float y = gd.groundHeight(float(gx2), float(gz2)) + 500; y < gd.groundHeight(float(gx2), float(gz2)) + 20000 && !found; y += 500)
                if (gd.insideObject(float(gx2), y, float(gz2)) && gd.insideObject(float(gx2) - 1500, y, float(gz2))) {
                  bx = float(gx2);
                  bz = float(gz2);
                  by = y;
                  found = true;
                }
          if (!found) {
            why += " city" + std::to_string(city) + ":none";
            return false;
          }
          float fx = bx;
          while (gd.insideObject(fx, by, bz) && fx < bx + 40000) fx += 100;
          fx += 3000;
          at(fx, by, bz, true);
          pump([] { return false; }, 50);
          st.flags = SubState::Engine;
          A.setOwnState(st);
          pump([] { return false; }, 30);
          const int r1 = srv->refusedMoves(), i1 = srv->refusedInside();
          const int c0 = corrections;
          double x = fx;
          bool refusedIn = false;
          for (int t = 0; t < 30000 && !refusedIn; t += 20) {  // straight into the wall at 80 % (a wallhack)
            x -= vmax * 0.8 * 0.02;
            at(float(x), by, bz, false);
            pump([] { return false; }, 1);
            refusedIn = srv->refusedMoves() > r1;
          }
          pump([&] { return corrections > c0; }, 50);
          const Server::Session* ss = srv->station(me);
          const bool ok = CK(refusedIn) && CK(srv->refusedInside() > i1) && CK(corrections > c0) && CK(lastCorr.has_value()) &&
                          CK(!gd.insideObjectNet(float(ss->state.pos[0]), float(ss->state.pos[1]), float(ss->state.pos[2]))) &&
                          CK(lastCorr && !gd.insideObjectNet(float(lastCorr->pos[0]), float(lastCorr->pos[1]), float(lastCorr->pos[2])));
          why += " city" + std::to_string(city) + "@(" + std::to_string(int(bx)) + "," + std::to_string(int(bz)) + "):" +
                 (ok ? "1" : "0");
          return ok;
        };
        {
          int negCity = 0;
          for (int c = 1; c <= 16 && !negCity; ++c) {
            int ax = 0, az = 0, aw = 0, ad = 0;
            if (gd.cityArea(c, ax, az, aw, ad) && (ax + aw / 2 < 0 || az + ad / 2 < 0)) negCity = c;
          }
          wall = CK(wallhack(1, wallWhy)) && CK(negCity != 0) && CK(wallhack(negCity, wallWhy));
          std::printf("moveCheat: wallhack%s\n", wallWhy.c_str());
        }
        // 5. pressure: near the surface (depth < 1000: FUN_004bf650 200 per tick) - the server deals station-0 hits
        at(x0, gd.seaLevel() + 29300.0f, z0, true);
        pump([] { return false; }, 50);
        st.flags = SubState::Engine;
        A.setOwnState(st);
        const int d0 = srv->depthHits();
        pump([&] { return srv->depthHits() >= d0 + 2; }, 300);
        bool fromServer = false;
        for (auto& m : inbox)
          if (peekType(m) == MsgType::HitsTaken)
            if (auto h = decodeHits(m, true); h && h->station == 0 && h->entries.size() &&
                                              h->entries[0].kind == DamageKind::Collision && h->entries[0].amount == 6)
              fromServer = true;
        pressure = CK(srv->depthHits() >= d0 + 2) && CK(fromServer);
        A.leave();
        pump([&] { return srv->onlineCount() == 0; }, 500);
        srv->stop(1000000);
      }
      std::filesystem::remove_all(cfg.reportDir);
    }
    moveCheatOk = CK(up) && CK(honest) && CK(speed) && CK(ground) && CK(surface) && CK(wall) && CK(pressure);
    std::printf("moveCheat: vmax %d, honest %d speed %d ground %d surface %d wall %d pressure %d %s\n", vmax, honest,
                speed, ground, surface, wall, pressure, moveCheatOk ? "ok" : "FAIL");
  }
  if (section({"combatStart"})) {
    // combat start like FUN_00476000 - free for all -> CSARAC.DLG, team combat -> SEL_CITY (team) -> CSARAC;
    // the choice (224) takes any class for free, ESC keeps the current one; both continue to the sea (FUN_00472180)
    bool ffaDlg = false, chosen = false, teamSel = false, teamDlg = false, kept = false, equipCombat = false, equipFull = false,
         scoresDlg = false;
    auto centre = [](FrontEnd& fe, int id, int& x, int& y) {  // first screen point whose hit test gives the widget
      for (y = 0; y < 480; y += 2)
        for (x = 0; x < 640; x += 2)
          if (fe.debugHitAt(x, y) == id) return true;
      return false;
    };
    {
      FrontEnd fe(*vfs);
      fe.playerName = "Ada";
      fe.mode = GameMode::FreeForAll;
      fe.jumpTo(FrontEnd::State::MainMenu);
      fe.pressButton(4);  // "Spiel"
      const long credits = fe.player.credits;
      // Cargo_StartEquipment FUN_004169f0(1), combat: main oxygen 0x10/0x11, main power 0x12/0x13, light launcher bay 0
      auto tankKind = [&](int s) { const ShipSystems::Tank* t = fe.player.ship.tank(s); return t ? t->kind : -1; };
      const CatalogItem* lt = nullptr;
      for (const auto& it : fe.catalog().items)
        if (it.keyword == "LIGHT_TORPEDO_LAUNCHER") lt = &it;
      equipCombat = tankKind(0x10) == 0 && tankKind(0x11) == 0 && tankKind(0x12) == 1 && tankKind(0x13) == 1 && lt &&
                    !fe.player.cargo.empty() && fe.player.cargo[0] == lt->id && cargo::itemCount(fe.player) == 1;
      ffaDlg = fe.state() == FrontEnd::State::CombatSarac && fe.debugBackground().find("bspodl") != std::string::npos &&
               fe.debugViewShown(224) && !fe.debugViewShown(228) && fe.debugViewShown(240) &&
               fe.debugText(454) == fe.catalog().text(347) && fe.debugText(601).find(" : ") != std::string::npos;
      int x = 0, y = 0;
      if (centre(fe, 240, x, y)) fe.click(x, y);  // hull down: class 3
      if (centre(fe, 224, x, y)) fe.click(x, y);
      chosen = fe.state() == FrontEnd::State::World && fe.resumeAtSea && fe.player.shipClass == 3 &&
               fe.player.credits == credits;
    }
    {  // full game, new agent (rank 0): tanks 0x11/0x13, light launcher bay 0, net launcher bay 1
      FrontEnd fe(*vfs);
      fe.playerName = "Eve";
      fe.mode = GameMode::Full;
      fe.jumpTo(FrontEnd::State::MainMenu);
      fe.pressButton(4);
      auto tankKind = [&](int s) { const ShipSystems::Tank* t = fe.player.ship.tank(s); return t ? t->kind : -1; };
      const CatalogItem* lt = nullptr;
      const CatalogItem* na = nullptr;
      for (const auto& it : fe.catalog().items) {
        if (it.keyword == "LIGHT_TORPEDO_LAUNCHER") lt = &it;
        if (it.keyword == "NET_ARRAY_LAUNCHER") na = &it;
      }
      const auto& cg = fe.player.cargo;
      equipFull = fe.state() == FrontEnd::State::Titles && tankKind(0x11) == 0 && tankKind(0x13) == 1 &&
                  tankKind(0x10) == -1 && tankKind(0x12) == -1 && lt && na && cg.size() > 1 && cg[0] == lt->id &&
                  cargo::anchorOf(fe.player, 1) == 1 && cg[1] == na->id && cargo::itemCount(fe.player) == 2;
    }
    {
      FrontEnd fe(*vfs);
      fe.playerName = "Bob";
      fe.mode = GameMode::TeamCombat;
      fe.jumpTo(FrontEnd::State::MainMenu);
      fe.pressButton(4);
      teamSel = fe.state() == FrontEnd::State::SelectCity;
      fe.pressButton(2);  // team 2
      fe.pressButton(6);
      teamDlg = fe.state() == FrontEnd::State::CombatSarac && fe.homeCity == 2 && !fe.cityJoins.empty() &&
                fe.cityJoins.back() == 2;
      const int cls = fe.player.shipClass;
      fe.key(27);  // ESC: FUN_004cbad0 0x14 closes with the current class
      kept = fe.state() == FrontEnd::State::World && fe.player.shipClass == cls;
      // leaving (GO_DORM "Ok" in combat) -> SCORES.DLG: "Lade..." until the server's list, then the entries
      // newest first (List_Prepend), the own one last, the four teams below; "Exit" (2) -> CODENAME
      fe.openScores(true, {1, 2, 3}, {{{4, 5, 6}, {0, 0, 0}, {0, 0, 0}, {0, 0, 0}}});
      const bool loading = fe.state() == FrontEnd::State::Scores && fe.takeScoresRequest() && fe.debugHidden(1) &&
                           !fe.debugHidden(100) && fe.debugScoreLines().empty();
      fe.scoresReceived({{"Cid", 0, 9, 0, 0, 900}, {"Dan", 0, 8, 0, 0, 800}});
      const auto ln = fe.debugScoreLines();
      const bool rows = ln.size() == 7 && ln[0].rfind("Dan\t", 0) == 0 && ln[1].rfind("Cid\t", 0) == 0 &&
                        ln[2].rfind("Bob\t", 0) == 0 && ln[2].size() > 6 && ln[2].substr(ln[2].size() - 6) == "\t1\t2\t3" &&
                        ln[3] == "Passage\t\t4\t5\t6" && fe.debugHidden(100);
      fe.pressButton(2);
      scoresDlg = CK(loading) && CK(rows) && CK(fe.state() == FrontEnd::State::CodeName);
      fe.openScores(false, {0, 0, 0}, {});  // offline: no request, the list at once
      scoresDlg = scoresDlg && CK(!fe.takeScoresRequest()) && CK(fe.debugScoreLines().size() == 5);
    }
    bool equipDemo = false;
    {  // A225: demo (DAT_0063971c == 4, asm 0x416a86..0x416b4f) - its own list in the bays of cargo type 1
       // (converted to the own type), ducts 0x21 in slot 0x1B; the cartridges only with cargo type != 0
      FrontEnd fe(*vfs);
      fe.mode = GameMode::Demo;
      fe.newAgent();
      auto kwId = [&](const char* k) {
        for (const auto& it : fe.catalog().items)
          if (it.keyword == k) return it.id;
        return -1;
      };
      auto has = [&](const char* k) {
        int n = 0;
        for (int b = 0; b < int(fe.player.cargo.size()); ++b)
          n += cargo::anchorOf(fe.player, b) == b && fe.player.cargo[size_t(b)] == kwId(k);
        return n;
      };
      const ShipSystems::Tank* duct = nullptr;
      for (int sl = 0; sl < int(fe.player.ship.slots().size()); ++sl)
        if (const ShipSystems::Tank* t = fe.player.ship.tank(sl); t && t->kind == 2) duct = t;
      const bool big = fe.player.ship.cargoType() != 0;
      std::printf("  demo: cargo type %d, harpoon %d light %d heavy %d net %d net cartr. %d cartridges %d/%d/%d nozzles %d\n",
                  fe.player.ship.cargoType(), has("HARPOON_LAUNCHER"), has("LIGHT_TORPEDO_LAUNCHER"),
                  has("HEAVY_TORPEDO_LAUNCHER"), has("NET_ARRAY_LAUNCHER"), has("NET_ARRAY_CARTRIDGE"),
                  has("HARPOON_CARTRIDGE"), has("LIGHT_TORPEDO_CARTRIDGE"), has("HEAVY_TORPEDO_CARTRIDGE"), duct != nullptr);
      equipDemo = CK(has("HARPOON_LAUNCHER") == 1) && CK(has("LIGHT_TORPEDO_LAUNCHER") == 1) &&
                  CK(has("HEAVY_TORPEDO_LAUNCHER") == 1) && CK(has("NET_ARRAY_LAUNCHER") == 1) && CK(duct != nullptr) &&
                  CK(has("NET_ARRAY_CARTRIDGE") == (big ? 2 : 1)) && CK(has("HARPOON_CARTRIDGE") == (big ? 2 : 0)) &&
                  CK(has("LIGHT_TORPEDO_CARTRIDGE") == (big ? 2 : 0)) && CK(has("HEAVY_TORPEDO_CARTRIDGE") == (big ? 2 : 0));
    }
    combatStartOk = CK(ffaDlg) && CK(chosen) && CK(teamSel) && CK(teamDlg) && CK(kept) && CK(equipCombat) && CK(equipFull) &&
                    CK(scoresDlg) && CK(equipDemo);
    std::printf("combatStart: CSARAC.DLG, free choice, team via SEL_CITY, ESC %s\n", combatStartOk ? "ok" : "FAIL");
  }
}
