// Self test: combat and the online game: mines, submarines, cargo
#include "selftest/common.h"

void runNetGame() {
  // combat between players: hit relay with sight check, exit causes and statistics after the original
  // the original server, kill notice, team counters every 20 s in team combat, arenas
  if (section({"combat"})) {
    using namespace sarac::net;
    using namespace sarac::server;
    Hits h{5, {{1, 0, 3, 200}, {13, 2, 31, 255}}};
    auto hd = decodeHits(encode(h, false), false);
    auto ht = decodeHits(encode(h, true), true);
    Hits badO{5, {{1, 4, 0, 1}}}, badV{5, {{1, 0, 32, 1}}}, none{5, {}};  // origin 3 = mine
    auto dd = decodeDestroyed(encode(Destroyed{7, CauseKilled, 2}));
    KillNotice kn{CauseKilled, 3, 7, 2, "Opfer", "Schütze"};
    auto kd = decodeKillNotice(encode(kn));
    TeamScores ts;
    ts.team[2] = {1, 2, 3, 4};
    auto td = decodeTeamScores(encode(ts));
    const bool codec = hd && hd->station == 5 && hd->entries == h.entries && ht && !decodeHits(encode(h, true), false) &&
                       !decodeHits(encode(badO, false), false) && !decodeHits(encode(badV, false), false) &&
                       !decodeHits(encode(none, false), false) && dd && dd->shooter == 7 && dd->cause == CauseKilled &&
                       !decodeDestroyed(encode(Destroyed{0, 22, 0})) && !decodeDestroyed(encode(Destroyed{0, 1, 7})) &&
                       kd && kd->shooterName == "Schütze" && kd->victim == 3 && td && td->team[2] == ts.team[2] &&
                       decodeGameInfo(encode(GameInfo{1, 4, 1, 2, 3, 4}))->dz == 4;
    const GameInfo g1 = gameInfo(kTeamCombat, 1), g0 = gameInfo(kFreeForAll, 0), g6 = gameInfo(kTeamCombat, 6),
                   gw = gameInfo(10, 3);
    const bool arenas = g1.arena == 1 && g1.x0 == kWorldSize / 2 - 100000 && g1.dx == 200000 && g0.arena == 1 &&
                        g6.x0 == kWorldSize / 2 && g6.z0 == kWorldSize / 2 && gw.arena == 0 && gw.dx == kWorldSize;
    // statistics per cause (first = shooter, second = reporter), teams only in team combat
    auto run = [](uint8_t cause, bool team) {
      Stats a, b;
      TeamScores t;
      applyExitCause(cause, a, &b, 0, 1, team, t);
      return std::array<int, 10>{a.kills, a.downed, a.crashes, b.kills, b.downed, b.crashes, t.team[0].kills,
                                 t.team[0].losses + t.team[0].crashes * 100, t.team[1].kills, t.team[1].losses};
    };
    const bool causes = run(CauseKilled, true) == std::array<int, 10>{1, 0, 0, 0, 1, 0, 1, 0, 0, 1} &&
                        run(CauseMutual, true) == std::array<int, 10>{1, 1, 0, 1, 1, 0, 1, 1, 1, 1} &&
                        run(CauseCrash, true) == std::array<int, 10>{0, 0, 1, 0, 0, 0, 0, 100, 0, 0} &&
                        run(CauseCrash2, true) == std::array<int, 10>{0, 0, 1, 0, 0, 0, 0, 0, 0, 0} &&
                        run(CauseDownedTeam, true) == std::array<int, 10>{0, 1, 0, 0, 0, 0, 0, 1, 0, 0} &&
                        run(CauseDowned, true) == std::array<int, 10>{0, 1, 0, 0, 0, 0, 0, 0, 0, 0} &&
                        run(CauseDowned3, true) == std::array<int, 10>{0, 1, 0, 0, 0, 0, 0, 0, 0, 0} &&
                        run(CauseKilled, false) == std::array<int, 10>{1, 0, 0, 0, 1, 0, 0, 0, 0, 0} &&
                        run(5, true) == std::array<int, 10>{};
    // network: team combat, A (team 1) and B (team 2) near, C far
    bool net = false, relay = false, farDrop = false, kill = false, noCredit = false, scores = false, weapons = false,
         ended = false, mineSeen = false, mineHit = false, srvRam = false, srvDock = false, trade = false, srvCorrected = false,
         combatCargo = false;
    std::string err;
    if (initNetworking(&err)) {
      {
        Config cfg;
        cfg.checkJumps = cfg.checkStartPlace = false;  // the tests move the SARACs with the jump bit
        cfg.checkMoves = false;  // and place them freely (the movement check has its own tests)
        cfg.gameMode = kTeamCombat;
        cfg.maxCombatPlayers = 4;
        auto db = sarac::db::open("sqlite::memory:");
        std::unique_ptr<Transport> stp;
        std::unique_ptr<Server> srv;
        bool up = false;
        for (int k = 0; k < 32 && !up; ++k) {
          cfg.port = static_cast<uint16_t>(20000 + (sysPid() % 600) * 16 + k);
          cfg.gameDir = vfs->gameDir().string();
          stp = createTransport();
          srv = std::make_unique<Server>(cfg, *db, *stp);
          up = srv->start(1000000, nullptr);
        }
        std::vector<std::unique_ptr<Transport>> ts2;
        std::vector<std::unique_ptr<Client>> cs;
        std::vector<std::vector<std::vector<uint8_t>>> inbox(3);
        int64_t now = 0, step = 1;
        auto pump = [&](auto done, int limit) {
          for (int i = 0; i < limit && !done(); ++i) {
            now += step;
            srv->tick(now, 1000000);
            for (size_t k = 0; k < cs.size(); ++k) {
              cs[k]->tick(now);
              for (auto& m : cs[k]->takeInbox()) inbox[k].push_back(std::move(m));
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
          }
          return done();
        };
        auto find = [&](size_t k, MsgType t) -> std::optional<std::vector<uint8_t>> {
          for (auto& m : inbox[k])
            if (peekType(m) == t) return m;
          return std::nullopt;
        };
        const char* names[] = {"Ada", "Bob", "Cy"};
        const int32_t xs[] = {1000, 1600, 301000};
        for (int i = 0; i < 3 && up; ++i) {
          ts2.push_back(createTransport());
          cs.push_back(std::make_unique<Client>(*ts2.back()));
          cs.back()->start("127.0.0.1:" + std::to_string(cfg.port), names[i], kTeamCombat);
          SubState s;
          s.pos[0] = xs[i];
          cs.back()->setOwnState(s);
        }
        if (up) {
          Client &A = *cs[0], &B = *cs[1], &C = *cs[2];
          net = pump([&] { return A.state() == Client::State::Online && B.state() == Client::State::Online &&
                                  C.state() == Client::State::Online && A.gameInfo().arena == 1; }, 3000);
          const uint16_t sa = A.welcome().station, sb = B.welcome().station, sc = C.welcome().station;
          // teams through the original exit codes 3 (join city)
          A.send(encode(Destroyed{0, CauseJoinCity, 1}), Delivery::Reliable);
          B.send(encode(Destroyed{0, CauseJoinCity, 2}), Delivery::Reliable);
          C.send(encode(Destroyed{0, CauseJoinCity, 3}), Delivery::Reliable);
          pump([&] { return A.others().count(sb) && B.others().count(sa); }, 3000);  // all reports accepted
          pump([&] { return srv->station(sa)->player.city == 1 && srv->station(sb)->player.city == 2; }, 1000);
          Hits shot{sb, {{1, 1, 0, 120}}};
          A.send(encode(shot, false), Delivery::Reliable);
          relay = pump([&] { return find(1, MsgType::HitsTaken).has_value(); }, 2000);
          if (relay) {
            auto got = decodeHits(*find(1, MsgType::HitsTaken), true);
            relay = got && got->station == sa && got->entries == shot.entries;
          }
          Hits farShot{sc, {{1, 0, 0, 50}}};
          A.send(encode(farShot, false), Delivery::Reliable);
          farDrop = pump([&] { return srv->refusedHits() == 1; }, 2000) && !find(2, MsgType::HitsTaken);
          // stepInfo entries travel with the state (entries beyond the sight range dropped, A215); 0x0F relayed to the
          // stations within sight only
          SubState sw;
          sw.pos[0] = xs[0];
          sw.weapons = {{1, 5, {2000, 0, 0}, 0, 0, 3000, 6000}, {3, 6, {200000, 0, 0}, 0, 0, 0, 0}};
          A.setOwnState(sw);
          weapons = pump([&] {
            auto o = B.others().find(sa);
            return o != B.others().end() && o->second.state.weapons.size() == 1;
          }, 3000) && B.others().at(sa).state.weapons[0].id == 5 && srv->droppedWeapons() >= 1;
          A.send(encode(WeaponEnded{0, 1, 5, {2500, 0, 0}}), Delivery::Reliable);
          ended = pump([&] { return find(1, MsgType::WeaponEnded).has_value(); }, 2000) && !find(2, MsgType::WeaponEnded);
          if (ended) {
            auto e = decodeWeaponEnded(*find(1, MsgType::WeaponEnded));
            ended = e && e->station == sa && e->type == 1 && e->id == 5 && e->pos[0] == 2500;
          }
          // A215: a forged end far from any reported weapon and the submarine is refused (no mines go off
          // there); a new shock torpedo entry without a shock launcher in the server's inventory is dropped, with it
          // relayed
          {
            for (auto& ib : inbox) ib.clear();
            const int we0 = srv->refusedWeaponEnds(), wr0 = srv->refusedWeapons();
            A.send(encode(WeaponEnded{0, 1, 9, {60000, 0, 0}}), Delivery::Reliable);
            const bool forged = pump([&] { return srv->refusedWeaponEnds() == we0 + 1; }, 2000);
            Server::Session& sA = *const_cast<Server::Session*>(srv->station(sa));
            sA.items.clear();
            SubState sh = sw;
            sh.weapons = {{0x13, 11, {2000, 0, 0}, 0, 0, 3000, 6000}};
            A.setOwnState(sh);
            const bool noShock = pump([&] { return srv->refusedWeapons() == wr0 + 1; }, 3000);
            for (const CatalogItem& it : cat.items)
              if (it.launcher && it.ammoType == 2) {
                sA.items.push_back(inv::Item{0, it.id, 2, -1, -1, 0, 0, 0});
                break;
              }
            sh.weapons = {{0x13, 12, {2100, 0, 0}, 0, 0, 3000, 6000}};
            A.setOwnState(sh);
            const bool shock = pump([&] {
              auto o = B.others().find(sa);
              return o != B.others().end() && !o->second.state.weapons.empty() && o->second.state.weapons[0].type == 0x13;
            }, 3000);
            // A289: the flight rules - a shock torpedo appearing 30000 cm away from the SARAC is dropped; a
            // type 1 far away only once per tower shot the server fired at this station (TowerFire)
            const int wf0 = srv->refusedWeaponFlights();
            sh.weapons = {{0x13, 13, {31000, 0, 0}, 0, 0, 3000, 6000}};
            A.setOwnState(sh);
            const bool farLaunch = pump([&] { return srv->refusedWeaponFlights() == wf0 + 1; }, 3000) &&
                                   srv->weaponVerdicts(WeaponVerdict::Launch) >= 1;
            sA.towerShots.push_back({0, now});
            sh.weapons = {{1, 14, {31000, 0, 0}, 0, 0, 3000, 6000}};
            A.setOwnState(sh);
            const bool towerLaunch = pump([&] {
              auto o = B.others().find(sa);
              return o != B.others().end() && !o->second.state.weapons.empty() && o->second.state.weapons[0].id == 14;
            }, 3000) && srv->refusedWeaponFlights() == wf0 + 1;
            sh.weapons = {{1, 14, {31100, 0, 0}, 0, 0, 3000, 9000}, {1, 15, {32000, 0, 0}, 0, 0, 3000, 6000}};
            A.setOwnState(sh);
            const bool secondTower = pump([&] { return srv->refusedWeaponFlights() == wf0 + 2; }, 3000);
            ended = ended && CK(forged) && CK(noShock) && CK(shock) && CK(farLaunch) && CK(towerLaunch) &&
                    CK(secondTower) && CK(!find(1, MsgType::WeaponEnded));
            // A215: damage type 0x13 (shock) needs the shock launcher, 2 the heavy one (forged: refused,
            // not relayed); a leaving player's torpedo that has not ended sets off the mines where it flies (0x01)
            for (auto& ib : inbox) ib.clear();
            const int rh0 = srv->refusedHits();
            A.send(encode(Hits{sb, {{2, 1, 0, 20}}}, false), Delivery::Reliable);
            const bool noHeavy = pump([&] { return srv->refusedHits() == rh0 + 1; }, 2000) &&
                                 !find(1, MsgType::HitsTaken);
            A.send(encode(Hits{sb, {{0x13, 1, 0, 20}}}, false), Delivery::Reliable);
            bool shockHit = pump([&] { return find(1, MsgType::HitsTaken).has_value(); }, 2000);
            if (shockHit) {
              auto h = decodeHits(*find(1, MsgType::HitsTaken), true);
              shockHit = h && h->entries.size() == 1 && h->entries[0].kind == 0x13 && srv->refusedHits() == rh0 + 1;
            }
            // A215: the harpoon (type 3) hurts a SARAC only as the guided one (upgrade 4): forged without a
            // harpoon launcher and with a plain one refused, with the guided one relayed
            bool harpoonHit = false;
            {
              for (auto& ib : inbox) ib.clear();
              A.send(encode(Hits{sb, {{3, 1, 0, 20}}}, false), Delivery::Reliable);
              const bool noLauncher = pump([&] { return srv->refusedHits() == rh0 + 2; }, 2000);
              size_t hl = sA.items.size();
              for (const CatalogItem& it : cat.items)
                if (it.launcher && it.ammoType == 6) {
                  sA.items.push_back(inv::Item{1, it.id, 2, -1, -1, 0, 0, 0});
                  break;
                }
              A.send(encode(Hits{sb, {{3, 1, 0, 20}}}, false), Delivery::Reliable);
              const bool plain = hl < sA.items.size() && pump([&] { return srv->refusedHits() == rh0 + 3; }, 2000);
              if (hl < sA.items.size()) sA.items[hl].upgrades = 1 << 4;
              A.send(encode(Hits{sb, {{3, 1, 0, 20}}}, false), Delivery::Reliable);
              bool guided = pump([&] { return find(1, MsgType::HitsTaken).has_value(); }, 2000);
              if (guided) {
                auto h = decodeHits(*find(1, MsgType::HitsTaken), true);
                guided = h && h->entries.size() == 1 && h->entries[0].kind == 3 && srv->refusedHits() == rh0 + 3;
              }
              harpoonHit = CK(noLauncher) && CK(plain) && CK(guided);
            }
            MineSim gm;
            gm.fixed = gm.settled = true;
            gm.pos = {1000, 0, -20000};
            gm.damage = 10;
            const size_t nm0 = srv->mineField().mines().size();
            srv->mineField().lay(sa, 1, gm);
            sA.state.weapons = {{1, 40, {1000, 0, -20000}, 0, 0, 0, 3000}, {3, 41, {1000, 0, -20000}, 0, 0, 0, 3000}};
            sA.weaponsSeen[uint16_t(1 << 8 | 40)] = {{1000, 0, -20000}, 3000, 0};
            sA.weaponsSeen[uint16_t(3 << 8 | 41)] = {{1000, 0, -20000}, 3000, 0};
            const int gb0 = srv->goneWeaponBlasts();
            srv->debugOwnerGone(sa);
            const bool goneMine = srv->goneWeaponBlasts() == gb0 + 1 && sA.weaponsSeen.empty() &&
                                  pump([&] { return srv->mineField().mines().size() == nm0; }, 3000);
            ended = ended && CK(noHeavy) && CK(shockHit) && CK(harpoonHit) && CK(goneMine);
          }
          // mines on the server (A216): a launch at A is shown to B; a launch far from A is refused; a terrain mine at
          // B goes off: HitsTaken from the layer A (type 4) and MineGone to both
          srv->mineField().setFlat(-100000, {500, -500, 300, -300, 1000, -1000}, 1000);
          for (auto& ib : inbox) ib.clear();
          A.send(encode(MineLay{0, {1000, 0, 0}, 0, 0, 30, MineSmart}), Delivery::Reliable);
          A.send(encode(MineLay{1, {90000, 0, 0}, 0, 0, 30, 0}), Delivery::Reliable);
          mineSeen = pump([&] { return find(1, MsgType::Mines).has_value() && srv->refusedMines() == 1; }, 3000);
          if (mineSeen) {
            auto l = decodeMineList(*find(1, MsgType::Mines));
            mineSeen = l && l->mines.size() == 1 && l->mines[0].owner == sa && l->mines[0].kind == 0 &&
                       (l->mines[0].flags & MineSmart) && srv->mineField().mines().size() == 1 &&
                       srv->mineField().mines()[0].m.tag == 1 &&
                       srv->mineField().mines()[0].ownerPlayer == srv->station(sa)->player.index;
          }
          MineSim tm;
          tm.fixed = tm.settled = true;
          tm.pos = {1600, 0, 0};
          tm.damage = 40;
          srv->mineField().lay(sa, 1, tm);
          mineHit = pump([&] {
            return find(1, MsgType::HitsTaken).has_value() && find(1, MsgType::MineGone).has_value() &&
                   find(0, MsgType::MineGone).has_value();
          }, 3000);
          if (mineHit) {
            auto h = decodeHits(*find(1, MsgType::HitsTaken), true);
            mineHit = h && h->station == sa && h->entries.size() == 1 && h->entries[0].kind == 4 &&
                      h->entries[0].amount == 40 && !find(2, MsgType::MineGone);
          }
          // A220: the server checks with the client's rules - ramming limited by the reported speeds, the
          // 3000-ms lock, docking only with both devices and the computed pose, noise and capsule bit corrected
          {
            for (auto& ib : inbox) ib.clear();
            const int refused0 = srv->refusedHits();
            A.send(encode(Hits{sb, {{10, 0, 0, 30}}}, false), Delivery::Reliable);  // standing still: no damage
            pump([&] { return srv->refusedHits() == refused0 + 1; }, 2000);
            SubState fast;
            fast.pos[0] = xs[0];
            fast.vel[2] = 3000;
            fast.noise = 255;
            fast.flags = SubState::DockDevice | SubState::Capsule;
            A.setOwnState(fast);
            SubState bs;
            bs.pos[0] = xs[1];
            bs.flags = SubState::DockDevice;
            B.setOwnState(bs);
            const bool seen = pump([&] {
              auto o = B.others().find(sa);
              auto p = A.others().find(sb);
              return o != B.others().end() && o->second.state.vel[2] == 3000 && p != A.others().end() &&
                     (p->second.state.flags & SubState::DockDevice);
            }, 3000);
            const SubState seenA = B.others().at(sa).state;
            // A288: the noise is the server's - the client's rule at throttle 0 with the copy's ducts
            const Server::Session* sas = srv->station(sa);
            const int wantNoise = sas ? sensorValuesOf(srv->gameData().classes()[size_t(sas->state.shipType)], false, 0,
                                                       false, &sas->limitsPlayer.ship).noise : -1;
            srvCorrected = seen && CK(seenA.noise == wantNoise) && CK(wantNoise < 150) &&
                           !(seenA.flags & SubState::Capsule) && (seenA.flags & SubState::DockDevice) &&
                           CK(srv->correctedStates() >= 1) && CK(srv->correctedNoise() >= 1) &&
                           srv->refusedHits() == refused0 + 1 && !find(1, MsgType::HitsTaken);
            const int ownProven0 = srv->crashesProven(), ownConf0 = srv->crashesConfirmed();
            A.send(encode(Hits{sb, {{10, 0, 0, 30}}}, false), Delivery::Reliable);
            A.send(encode(Hits{sb, {{10, 0, 0, 30}}}, false), Delivery::Reliable);  // within 3000 ms: locked
            srvRam = pump([&] { return find(1, MsgType::HitsTaken).has_value() && srv->refusedHits() == refused0 + 2; },
                          2000);
            if (srvRam) {
              auto h = decodeHits(*find(1, MsgType::HitsTaken), true);
              const RamVerdict rv = ramVerdict(srv->station(sa)->state, *srv->mineField().ship(0),
                                               srv->station(sb)->state, *srv->mineField().ship(0));
              srvRam = h && h->station == sa && h->entries.size() == 1 && h->entries[0].kind == 10 &&
                       h->entries[0].amount == 30 && h->entries[0].value == rv.face && rv.contact && rv.limit >= 30;
              // A292: the rammer's own damage from the same impact (front 30, else 30 / 4) is expected
              // from A (EnvHit 3 naming B) - a report at another station does not match, A's own report does
              const int own = rv.face == 1 ? 30 : 30 / 4;
              const bool expected = CK(srv->crashesProven() == ownProven0 + 1);
              A.send(encode(EnvHit{3, uint8_t((sb + 1) & 0xFF), 10, 1, uint8_t(own)}), Delivery::Reliable);
              pump([&] { return false; }, 50);
              const bool other = CK(srv->crashesConfirmed() == ownConf0);
              A.send(encode(EnvHit{3, uint8_t(sb & 0xFF), 10, 1, uint8_t(own)}), Delivery::Reliable);
              const bool matched = pump([&] { return srv->crashesConfirmed() == ownConf0 + 1; }, 2000);
              srvRam = srvRam && expected && other && CK(matched);
            }
            // docking: a pose far from the computed one is refused, the right one relayed; the answer only to it
            const SubState& sa0 = srv->station(sa)->state;
            int aside[3], aup[3], afw[3];
            subAxesRad(unpackAngle(sa0.yaw), unpackAngle(sa0.pitch), unpackAngle(sa0.roll), aside, aup, afw);
            const ShipInfo& si = *srv->mineField().ship(0);
            const int apos[3] = {sa0.pos[0], sa0.pos[1], sa0.pos[2]};
            const DockPose dp = dockPose(apos, aside, aup, afw, si.dockingCoord, si.dockingCoord);
            DockRequest rq{sb, {dp.pos[0], dp.pos[1], dp.pos[2]}, {int16_t(dp.fwd[0]), int16_t(dp.fwd[1]), int16_t(dp.fwd[2])},
                           {int16_t(dp.up[0]), int16_t(dp.up[1]), int16_t(dp.up[2])}};
            DockRequest bad = rq;
            bad.pos[1] += 5000;
            A.send(encode(bad), Delivery::Reliable);
            B.send(encode(DockAccept{sa}), Delivery::Reliable);  // nobody asked B
            pump([&] { return srv->refusedDocks() == 2; }, 2000);
            A.send(encode(rq), Delivery::Reliable);
            const bool asked = pump([&] { return find(1, MsgType::DockRequest).has_value(); }, 2000);
            auto got = asked ? decodeDockRequest(*find(1, MsgType::DockRequest)) : std::nullopt;
            B.send(encode(DockAccept{sa}), Delivery::Reliable);
            const bool accepted = pump([&] { return find(0, MsgType::DockAccept).has_value(); }, 2000) &&
                                  srv->station(sa)->dockedWith == sb && srv->station(sb)->dockedWith == sa;
            {  // A242: trade room of the docked pair (0x17 kinds 6 / 7), forged requests refused
              auto privs = [&](int i) {
                std::vector<ChatPrivate> r;
                for (const auto& m : inbox[size_t(i)])
                  if (peekType(m) == MsgType::ChatPrivate) r.push_back(*decodeChatPrivate(m));
                return r;
              };
              const int rp0 = srv->refusedPrivate(), rc0 = srv->refusedChat();
              C.send(encode(ChatPrivate{sa, 6, 0, {}}), Delivery::Reliable);   // not docked with A
              B.send(encode(ChatPrivate{sa, 6, 1500, {}}), Delivery::Reliable);  // a room of its own choice
              pump([&] { return srv->refusedPrivate() == rp0 + 2; }, 2000);
              B.send(encode(ChatPrivate{sa, 6, 0, {}}), Delivery::Reliable);
              const bool made = pump([&] { return !privs(0).empty() && !privs(1).empty(); }, 2000) &&
                                srv->tradeRooms() == 1;
              const uint16_t room = made ? privs(0).back().room : 0;
              const bool both = made && privs(0).back().kind == 6 && privs(0).back().station == sb &&
                                privs(1).back().kind == 6 && privs(1).back().station == sa && privs(1).back().room == room;
              B.send(encode(ChatPrivate{sa, 6, 0, {}}), Delivery::Reliable);  // a second one
              A.send(encode(ChatChannel{5, room}), Delivery::Reliable);
              A.send(encode(ChatChannel{4, room}), Delivery::Reliable);      // not as a private room
              C.send(encode(ChatChannel{5, room}), Delivery::Reliable);      // not a member
              C.send(encode(ChatPrivate{sb, 7, room, {}}), Delivery::Reliable);
              C.send(encode(ChatPrivate{sa, 3, room, {}}), Delivery::Reliable);  // no invitations into it
              pump([&] { return srv->refusedPrivate() == rp0 + 5 && srv->refusedChat() == rc0 + 2; }, 2000);
              const bool forged = srv->refusedPrivate() == rp0 + 5 && srv->refusedChat() == rc0 + 2 &&
                                  srv->station(sa)->chatChannels[5] == room && srv->station(sc)->chatChannels[5] == 0 &&
                                  srv->tradeRooms() == 1;
              // A takes the device in: kind 7 to B, room gone
              const size_t nb = privs(1).size();
              A.send(encode(ChatPrivate{sb, 7, room, {}}), Delivery::Reliable);
              const bool closed = pump([&] { return privs(1).size() > nb; }, 2000) && privs(1).back().kind == 7 &&
                                  privs(1).back().room == room && srv->tradeRooms() == 0 &&
                                  srv->station(sa)->chatChannels[5] == 0;
              // a new one, then undocking (0xB8) closes it: kind 7 to both
              B.send(encode(ChatPrivate{sa, 6, 0, {}}), Delivery::Reliable);
              pump([&] { return srv->tradeRooms() == 1 && !privs(0).empty() && privs(0).back().kind == 6 && privs(0).back().room != room; }, 2000);
              const size_t na = privs(0).size();
              B.send(encode(DockRelease{sa}), Delivery::Reliable);
              const bool undock = pump([&] { return privs(0).size() >= na + 1 && srv->tradeRooms() == 0; }, 2000) &&
                                  privs(0).back().kind == 7 && privs(0).back().station == sb;
              trade = CK(made) && CK(both) && CK(forged) && CK(closed) && CK(undock);
            }
            const bool released = pump([&] { return find(0, MsgType::DockRelease).has_value(); }, 2000) &&
                                  srv->station(sa)->dockedWith == 0 && decodeDockRelease(*find(0, MsgType::DockRelease))->station == sb;
            srvDock = srv->refusedDocks() == 2 && got && got->station == sa && got->pos[2] == rq.pos[2] && accepted &&
                      released && !find(0, MsgType::DockRequest) && trade;
            SubState calm;
            calm.pos[0] = xs[0];
            A.setOwnState(calm);
            SubState bcalm;
            bcalm.pos[0] = xs[1];
            B.setOwnState(bcalm);
            pump([&] { return B.others().at(sa).state.vel[2] == 0; }, 2000);
          }
          // B destroyed by A: notice to all, A kills +1, B downed +1, teams
          for (auto& ib : inbox) ib.clear();
          B.send(encode(Destroyed{sa, CauseKilled, 2}), Delivery::Reliable);
          kill = pump([&] { return find(0, MsgType::KillNotice) && find(2, MsgType::KillNotice); }, 2000);
          if (kill) {
            auto n = decodeKillNotice(*find(2, MsgType::KillNotice));
            kill = n && n->victim == sb && n->shooter == sa && n->victimName == "Bob" && n->shooterName == "Ada" &&
                   srv->station(sa)->player.kills == 1 && srv->station(sb)->player.downed == 1 &&
                   srv->teamCounters().team[0].kills == 1 && srv->teamCounters().team[1].losses == 1;
            // A250: the server's points - A (team 1) killed B (team 2, rank 0): event 0 = 1250 / 5 in the
            // combat games; B: event 9 = -250 -> 0; A gets 0x91 with 250
            const auto sc0 = find(0, MsgType::Score);
            kill = kill && srv->station(sa)->player.score == 250 && srv->station(sb)->player.score == 0 && sc0 &&
                   decodeScore(*sc0) && decodeScore(*sc0)->score == 250;
          }
          // A claims C (far away) destroyed him: no credit, A downed only
          for (auto& ib : inbox) ib.clear();
          A.send(encode(Destroyed{sc, CauseKilled, 1}), Delivery::Reliable);
          noCredit = pump([&] { return find(1, MsgType::KillNotice).has_value(); }, 2000) &&
                     decodeKillNotice(*find(1, MsgType::KillNotice))->shooter == 0 &&
                     srv->station(sc)->player.kills == 0 && srv->station(sa)->player.downed == 1 &&
                     srv->station(sa)->player.kills == 1 && srv->teamCounters().team[2].kills == 0 &&
                     srv->station(sa)->player.score == 0 && srv->station(sc)->player.score == 0;  // A: event 9 -250
          // 20 s later: team counters to all
          step = 40;
          scores = pump([&] { return find(2, MsgType::TeamScores).has_value(); }, 1500);
          if (scores) {
            auto t = decodeTeamScores(*find(2, MsgType::TeamScores));
            scores = t && t->team[0].kills == 1 && t->team[0].losses == 0 && t->team[1].losses == 1 &&
                     t->team[0].members == 1 && t->team[1].members == 1 && t->team[2].members == 1 &&
                     t->team[3].members == 0;
          }
          {  // A275: combat cargo - fresh agent, no credits from reports, objects only from the server's copy
            using sarac::server::Server;
            const auto* scS = srv->station(sc);
            const sarac::inv::Items cItems = scS->items;
            const sarac::inv::Ship cShip = scS->ship;
            const int cls = scS->player.saracType;
            const bool freshCopy = !cItems.empty() && !cShip.empty();
            auto cargoFrom = [&](size_t k) -> std::optional<CargoState> {
              for (auto it = inbox[k].rbegin(); it != inbox[k].rend(); ++it)
                if (peekType(*it) == MsgType::CargoState) return decodeCargoState(*it);
              return std::nullopt;
            };
            // forged upgrade bits on a launcher: refused, the server's copy goes back
            sarac::inv::Items forged = cItems;
            for (auto& e : forged) e.upgrades = 0xFF;
            for (auto& ib : inbox) ib.clear();
            const int r0 = srv->refusedItems();
            C.send(encode(toCargo(0, cls, forged, cShip)), Delivery::Reliable);
            const bool forgedRefused = pump([&] { return srv->refusedItems() == r0 + 1; }, 2000) &&
                                       pump([&] { return cargoFrom(2).has_value(); }, 2000) &&
                                       srv->station(sc)->items == cItems;
            // credits are never taken from a combat report; the server's account goes back
            for (auto& ib : inbox) ib.clear();
            const int acc = srv->station(sc)->player.account;
            C.send(encode(toCargo(999999, cls, cItems, cShip)), Delivery::Reliable);
            const bool noCredits = pump([&] { return cargoFrom(2).has_value(); }, 2000) &&
                                   cargoFrom(2)->credits == acc && srv->station(sc)->player.account == acc &&
                                   srv->refusedItems() == r0 + 1;
            // a class change at sea: refused
            C.send(encode(toCargo(acc, cls == 0 ? 1 : 0, cItems, cShip)), Delivery::Reliable);
            const bool classKept = pump([&] { return srv->refusedItems() == r0 + 2; }, 2000) &&
                                   srv->station(sc)->player.saracType == cls;
            // the arena respawn: B (destroyed above) used up his first object, then jumps back and reports the renewed
            // start equipment - accepted; C (not destroyed) cannot get a used-up object back
            const auto* sbS = srv->station(sb);
            const sarac::inv::Items bFull = sbS->items;
            const sarac::inv::Ship bShip = sbS->ship;
            const int bCls = sbS->player.saracType;
            sarac::inv::Items bUsed = bFull;
            if (!bUsed.empty()) bUsed.erase(bUsed.begin());
            B.send(encode(toCargo(0, bCls, bUsed, bShip)), Delivery::Reliable);
            const bool used = !bFull.empty() && pump([&] { return srv->station(sb)->items == bUsed; }, 2000);
            SubState back;
            back.pos[0] = xs[1] + 50;
            back.flags = SubState::Teleported;
            B.setOwnState(back);
            pump([&] { return !srv->station(sb)->destroyed && srv->station(sb)->combatRenewUntilMs > 0; }, 2000);
            B.send(encode(toCargo(0, bCls, bFull, bShip)), Delivery::Reliable);
            const bool renewed = pump([&] { return srv->station(sb)->items == bFull; }, 2000) &&
                                 srv->refusedItems() == r0 + 2;
            sarac::inv::Items cUsed = cItems;
            if (!cUsed.empty()) cUsed.erase(cUsed.begin());
            C.send(encode(toCargo(acc, cls, cUsed, cShip)), Delivery::Reliable);
            pump([&] { return srv->station(sc)->items == cUsed; }, 2000);
            C.send(encode(toCargo(acc, cls, cItems, cShip)), Delivery::Reliable);
            const bool noRefill = pump([&] { return srv->refusedItems() == r0 + 3; }, 2000) &&
                                  srv->station(sc)->items == cUsed;
            // the agent search does not exist in a combat game (field 60 without input) - a forged 0xB3 is
            // refused without an answer
            const int rcf = srv->refusedChat();
            for (auto& ib : inbox) ib.clear();
            C.send(encode(ChatFind{"Ada"}), Delivery::Reliable);
            const bool noFind = pump([&] { return srv->refusedChat() == rcf + 1; }, 2000) &&
                                std::none_of(inbox[2].begin(), inbox[2].end(), [](const std::vector<uint8_t>& m) {
                                  return peekType(m) == MsgType::ChatFound || peekType(m) == MsgType::ChatNotFound;
                                });
            combatCargo = CK(freshCopy) && CK(forgedRefused) && CK(noCredits) && CK(classKept) && CK(used) &&
                          CK(renewed) && CK(noRefill) && CK(noFind);
          }
          PlayerStore ps(*db);
          auto ra = ps.find("Ada", kTeamCombat);
          scores = scores && ra && ra->kills == 1 && ra->downed == 1 && ra->city == 1;
          srv->stop(1000000);
        }
        cs.clear();
        ts2.clear();
        srv.reset();
      }
      shutdownNetworking();
    }
    combatOk = CK(codec) && CK(arenas) && CK(causes) && CK(net) && CK(relay) && CK(farDrop) && CK(kill) &&
               CK(noCredit) && CK(scores) && CK(weapons) && CK(ended) && CK(mineSeen) && CK(mineHit) && CK(srvRam) &&
               CK(srvDock) && CK(srvCorrected) && CK(combatCargo);
    std::printf("combat: codec/arenas/causes/relay/sight/kill/credit/team scores/weapons/mines %s\n", combatOk ? "ok" : "FAIL");
  }
  // combat in the game: own torpedo on a foreign SARAC (direct, face, fresh only), damage from another
  // player applied by the owner with message, destruction report with the shooter
  if (section({"netCombat"})) {
    World w(*vfs);
    FrontEnd fa(*vfs);
    fa.newPlayer();
    fa.installStartTanks();
    w.setCargo(&fa.player.cargo);
    w.setPlayer(&fa.player);
    w.setShip(&fa.player.ship);
    w.setPose(300.5f, 300.5f, 1500, 0, 0);
    w.update(0.02f);
    const RemoteReport own = w.ownReport();
    int sd[3], up[3], fw[3];
    subAxesRad(own.yaw, own.pitch, own.roll, sd, up, fw);
    const Vec3 fwd{float(fw[0]) / 1024, float(fw[1]) / 1024, float(fw[2]) / 1024};
    RemoteSubs::View v;
    v.station = 7;
    v.pos = own.pos + fwd * 4000.0f;
    v.yaw = own.yaw + 3.14159265f;  // facing the shooter: the torpedo hits its front
    v.fresh = true;
    std::vector<uint16_t> fb(640 * 480, 0);
    auto fire = [&](bool fresh) {
      RemoteSubs::View x = v;
      x.fresh = fresh;
      w.setRemoteSubs({x});
      w.draw(fb.data());  // loads the model of the ship class
      w.takeRemoteHits();
      w.debugFireTorpedo(own.pos + fwd * 600.0f, fwd, 100);
      std::vector<World::RemoteHit> hits;
      for (int i = 0; i < 300 && hits.empty(); ++i) {
        w.update(0.02f);
        for (auto& h : w.takeRemoteHits()) hits.push_back(h);
      }
      return hits;
    };
    const auto hits = fire(true);
    // torpedo of the player: damage type +0x20C = 1 (FUN_00524470(name, 1, ..))
    const bool direct = hits.size() == 1 && hits[0].station == 7 && hits[0].amount == 100 && hits[0].kind == 1 &&
                        hits[0].origin == 1 && hits[0].zone == 1;
    const auto stale = fire(false);
    const int life0 = w.lifePercent();
    w.applyRemoteHit(7, "Gegner", 10, 1, 40);
    const int life1 = w.lifePercent();
    const std::string msg = w.popMessage();
    uint16_t shooter = 99;
    const bool notYet = !w.takeDestroyedReport(shooter);
    for (int i = 0; i < 200 && !w.destroyed(); ++i) w.applyRemoteHit(9, "Zweiter", 10, 1 + i % 6, 255);
    int dtype = 0;
    const bool report = w.destroyed() && w.takeDestroyedReport(shooter, dtype) && shooter == 9 && dtype == 10 &&
                        !w.takeDestroyedReport(shooter);
    const bool applied = life1 < life0 && msg.find("Gegner " + w.text(39)) != std::string::npos && notYet;
    // Net_SendDestroyed FUN_004ab7e0: exit code from shooter and damage type
    using sarac::net::destroyedReport;
    const bool causes = destroyedReport(9, 10).cause == 0x0F && destroyedReport(9, 1).cause == 0x10 &&
                        destroyedReport(9, 4).cause == 0x10 && destroyedReport(0, 4).cause == 0x13 &&
                        destroyedReport(0, 0xC).cause == 0x12 && destroyedReport(0, 0xD, 3).cause == 0x11 &&
                        destroyedReport(0, 0xD, 3).city == 3 && destroyedReport(0, 0x10).cause == 0x15 &&
                        destroyedReport(0, 0x11).cause == 0x14 && destroyedReport(0, 0xB).cause == 0x0E &&
                        destroyedReport(0, 10).cause == 0x0E && destroyedReport(0, 0x80).cause == 0x0E &&
                        destroyedReport(0, 0x11).shooter == 0;
    netCombatOk = CK(direct) && CK(stale.empty()) && CK(applied) && CK(report) && CK(causes);
    std::printf("netCombat: hit %zu (zone %d, %d), life %d -> %d, shooter %u %s\n", hits.size(),
                hits.empty() ? -1 : hits[0].zone, hits.empty() ? -1 : hits[0].amount, life0, life1, shooter,
                netCombatOk ? "ok" : "FAIL");
  }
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
    const bool lying = f1.mines().empty() && h1.size() == 2 && h1[0].victim == 7 && h1[0].owner == 3 && h1[0].type == 4 &&
                       h1[0].amount == 30 && h1[0].origin == 0 && h1[1].victim == 8 && h1[1].amount == 10 &&
                       g1.size() == 1 && g1[0].exploded;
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
    const bool depth = h2.size() == 1 && h2[0].type == 0x80 && h2[0].origin == 3 && h2[0].amount == 45;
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
    World w(*vfs);
    Player pm;
    pm.ship.load(*vfs);
    w.setCargo(&pm.cargo);
    w.setPlayer(&pm);
    w.setShip(&pm.ship);
    w.setPose(300.5f, 300.5f, 3000, 0, 0);
    bool client = mlaunch && cargo::place(pm, *mlaunch);
    weapons::applyUpgrade(pm, cat, 0, 1);  // launcher -> its loaded cartridge (manual detonation)
    weapons::select(pm, cat, 1);
    w.setNetMines(true);
    w.update(0.02f);
    w.fireKey();
    const auto laid = w.takeMinesLaid();
    w.update(0.02f);
    w.manualDetonate();
    client = client && laid.size() == 1 && laid[0].kind == 0 && laid[0].manual && w.debugMineCount() == 0 &&
             w.takeMineIgnite();
    w.applyServerMines({{5, 3, 2, w.ownReport().pos + Vec3{0, -500, 2000}, false, false, false}});
    const bool shown = w.serverMines().size() == 1;
    w.serverMineGone(5, w.ownReport().pos, true);
    client = client && shown && w.serverMines().empty();
    // friend test of the world (own map colours, offline rules): unchanged
    const bool rules = w.debugMineHostile(-1, 1) && w.debugMineHostile(5, 5) && w.debugMineHostile(6, 1) &&
                       !w.debugMineHostile(0, 3) && w.debugMineHostile(0, 5) && !w.debugMineHostile(2, 2) &&
                       !w.debugMineHostile(2, 3) && w.debugMineHostile(2, 6);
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
    World w(*vfs);
    FrontEnd fa(*vfs);
    fa.newPlayer();
    fa.installStartTanks();
    w.setCargo(&fa.player.cargo);
    w.setPlayer(&fa.player);
    w.setShip(&fa.player.ship);
    w.setPose(300.5f, 300.5f, 1500, 0, 0);
    w.update(0.02f);
    const RemoteReport own = w.ownReport();
    const int* fw = w.debugSub().fwdRow();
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
    w.setRemoteSubs({v, q});
    std::vector<uint16_t> fb(640 * 480, 0);
    w.debugRenderSonar();
    const int shown = w.remoteOnSonar();
    // colours: same main city blue, pirate red, beacon bit of the own city blue, city bit red, else green; FFA red
    w.setHomeCity("Gabriel", 2);
    const int home = w.homeSelId();
    RemoteSubs::View c = v;
    const int other = home == 1 ? 2 : 1;
    c.city = home;
    const bool same = w.debugRemoteSonarColour(c) == 0x001F;
    c.city = 5;
    const bool pirate = w.debugRemoteSonarColour(c) == 0xF800;
    c.city = other;
    const bool neutral = w.debugRemoteSonarColour(c) == 0x07E0;
    c.beaconFlags = 1 << (home - 1);
    const bool beacon = w.debugRemoteSonarColour(c) == 0x001F;
    c.beaconFlags = 0;
    c.cityFlags = 1 << (home - 1);
    const bool flagged = w.debugRemoteSonarColour(c) == 0xF800;
    // ramming: full speed into the foreign SARAC ahead
    v.pos = own.pos + fwd * 4000.0f;
    w.setRemoteSubs({v});
    w.takeRemoteHits();
    auto damageSum = [&] {  // every device's damage (units of 1/10000)
      long long t = 0;
      for (int sl = 0; sl < 64; ++sl)
        if (const auto* d = fa.player.ship.device(sl)) t += d->damage;
      return t;
    };
    const long long hull0 = damageSum();
    w.debugSub().setAction(SubAction::ThrottleUp, true);
    std::vector<World::RemoteHit> rams;
    int steps = 0;
    for (; steps < 1500 && rams.empty(); ++steps) {
      w.update(0.02f);
      for (const auto& h : w.takeRemoteHits()) rams.push_back(h);
    }
    const bool rammed = rams.size() == 1 && rams[0].station == 7 && rams[0].kind == 10 && rams[0].amount > 0 &&
                        damageSum() > hull0;
    // the same station again within 3000 ms: no damage either side
    const long long hull1 = damageSum();
    int again = 0;
    for (int i = 0; i < 100; ++i) {
      w.update(0.02f);
      again += int(w.takeRemoteHits().size());
    }
    const bool locked = again == 0 && damageSum() == hull1;
    w.setCombatWars(2, 1);
    c.cityFlags = 0;
    c.city = home;
    const bool ffa = w.debugRemoteSonarColour(c) == 0xF800;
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
      const Vec3 p0 = w.ownReport().pos;
      RemoteSubs::View cv = v, qv = v;
      cv.pos = qv.pos = p0 + fwd * 6000.0f;
      cv.capsule = true;
      qv.quiet = true;
      qv.station = 9;
      w.setRemoteSubs({cv, qv});
      w.debugRenderSonar();
    }
    const int hidden = w.remoteOnSonar();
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
    World wa(*vfs), wb(*vfs);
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
    hv.yaw = ra.yaw + 3.14159265f;
    hv.vel = af * -2000.0f;
    hv.fresh = true;
    wa.setRemoteSubs({hv});
    wa.debugRam(0, 8);
    const auto hh = wa.takeRemoteHits();
    const std::string hmsg = wa.popMessage();
    const bool headOn = CK(hh.size() == 1 && hh[0].station == 7 && hh[0].amount == 6 && hh[0].zone == 1 &&
                           hh[0].kind == 10) && CK(hmsg.find("Schaden 6") != std::string::npos);
    // docking to another player: A (station 3) touches B (station 5) nose first, both devices out, no damage
    wa.setOwnStation(3);
    wb.setOwnStation(5);
    const bool devices = wa.toggleDockingDevice(false) && wb.toggleDockingDevice(false);
    RemoteSubs::View bv;
    bv.station = 5;
    bv.pos = ra.pos + af * 1700.0f;
    bv.yaw = ra.yaw + 3.14159265f;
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
  // the inventory on the server - shared rules (game/inventory.h), the server's game data (cargo spaces,
  // seabed objects), CargoRequest / CargoState / Pickup, artifacts only from pickups, the quiet bit only with the sonar
  // artifact in the server's inventory and its used time counted by the server
  if (section({"netCargo"})) {
    using namespace sarac::net;
    using namespace sarac::server;
    namespace inv = sarac::inv;
    GameData gd;
    std::string gerr;
    const bool loaded = gd.load(vfs->gameDir().string(), false, &gerr);
    const Catalog& cat = gd.catalog();
    int sonarId = -1, damperId = -1, goodId = -1;
    for (const auto& it : cat.items) {
      if (it.artifact == CatalogItem::Artifact::Sonar && sonarId < 0) sonarId = it.id;
      if (it.artifact == CatalogItem::Artifact::Damper && damperId < 0) damperId = it.id;
      if (goodId < 0 && it.artifact == CatalogItem::Artifact::None && !it.noData && it.w == 2 && it.h == 1 &&
          !sarac::cargo::installsInBays(it))
        goodId = it.id;
    }
    Player tp = gd.emptyPlayer(0);
    int weaponBay = -1, cargoBay = -1;
    for (int b = 0; b < int(tp.cargo.size()); ++b) {
      if (weaponBay < 0 && (tp.ship.bayFlags(b) & 0x10) && tp.ship.bayIsCargo(b)) weaponBay = b;
      if (cargoBay < 0 && !(tp.ship.bayFlags(b) & 0x10) &&
          !sarac::cargo::footprint(tp, b, sarac::cargo::Shape{2, 1}).empty())
        cargoBay = b;
    }
    const inv::Item art{weaponBay, sonarId, 2, -1, -1, 0, 0, 0}, good{cargoBay, goodId, 0, 150, -1, 0, 0, 0};
    const inv::Items two{art, good};
    // shared rules
    Player ap = gd.emptyPlayer(0);
    const bool applied = inv::apply(ap, cat, two) && inv::itemsOf(ap) == two && ap.cargo[size_t(weaponBay)] == sonarId;
    inv::Items rt;
    const bool text = inv::fromText(inv::toText(two), rt) && rt == two && inv::fromText(" ", rt) && rt.empty() &&
                      !inv::fromText("1:2:3", rt);
    inv::Item overlap = good;
    overlap.bay = art.bay;
    inv::Item uninstall = good;
    uninstall.state = 2;
    const bool refusals = !gd.validCargo(0, {art, overlap}) && !gd.validCargo(0, {{cargoBay, 30000, 0}}) &&
                          !gd.validCargo(0, {uninstall}) && gd.validCargo(0, two);
    const CatalogItem* sonarIt = cat.find(sonarId);
    const int life = sonarIt ? sonarIt->artifactLifeMs : 0;
    inv::Item stored = art;
    stored.state = 0;
    stored.bay = cargoBay;
    inv::Item worn = art;
    worn.fill = life + 1;
    inv::Item damper{-1, damperId, 2, -1, -1, 0, 0, 0};
    for (int b = weaponBay + 1; b < int(tp.cargo.size()); ++b)
      if ((tp.ship.bayFlags(b) & 0x10) && tp.ship.bayIsCargo(b)) { damper.bay = b; break; }
    const bool quietRule = inv::quietPossible({art}, cat, 60000) && !inv::quietPossible({art}, cat, 59999) &&
                           !inv::quietPossible({art, damper}, cat, 100000) && !inv::quietPossible({stored}, cat, 100000) &&
                           !inv::quietPossible({worn}, cat, 100000) && !inv::quietPossible({good}, cat, 100000);
    inv::Items use{art, good};
    const bool used1 = !inv::useSonarArtifacts(use, cat, 1000) && use[0].fill == 1000 && use[1].fill == 150;
    const bool expired = life > 0 && inv::useSonarArtifacts(use, cat, life) && use.size() == 1;
    // artifacts: none from nothing, one per pickup, the used time never lower than the server's
    inv::Items in1{art};
    bool fixed = false;
    const bool noNew = !inv::mergeArtifacts({}, {}, in1, cat, &fixed);
    const bool picked = inv::mergeArtifacts({}, {sonarId}, in1, cat, &fixed) && !fixed;
    inv::Item older = art;
    older.fill = 5000;
    inv::Items in2{art};  // the client says 0 again
    const bool raised = inv::mergeArtifacts({older}, {}, in2, cat, &fixed) && fixed && in2[0].fill == 5000;
    inv::Item movedTo = older;
    movedTo.bay = damper.bay;
    movedTo.fill = 10;
    inv::Items in3{movedTo};
    const bool moved = inv::mergeArtifacts({older}, {}, in3, cat, &fixed) && fixed && in3[0].fill == 5000;
    inv::Items in4{art, movedTo};
    const bool twice = !inv::mergeArtifacts({older}, {}, in4, cat, &fixed);
    const bool rules = CK(loaded) && CK(sonarId >= 0) && CK(damperId >= 0) && CK(goodId >= 0) && CK(weaponBay >= 0) &&
                       CK(cargoBay >= 0) && CK(damper.bay >= 0) && CK(applied) && CK(text) && CK(refusals) &&
                       CK(quietRule) && CK(used1) && CK(expired) && CK(noNew) && CK(picked) && CK(raised) && CK(moved) &&
                       CK(twice);
    // the server's seabed objects are the client's (deterministic placement)
    World w(*vfs);
    long long key0 = -1, key1 = -1;
    int id0 = -1, id1 = -1, sid = -1;
    Vec3 p0, p1;
    float sp[3] = {0, 0, 0};
    bool farFound = false;
    for (int t = 0; t < 40 && !w.debugSpawn(3, 0, key0, id0, p0); ++t) {  // away from the city until objects lie around
      Vec3 q = w.sub().pos;
      q.x += 60000.0f * float(1 + t % 5);
      q.z += 60000.0f * float(1 + t / 5);
      w.teleportSub(q);
    }
    if (key0 >= 0)
      for (int k = 1; !farFound && w.debugSpawn(5, k, key1, id1, p1); ++k)
        farFound = std::abs(p1.x - p0.x) + std::abs(p1.z - p0.z) > 12000;
    const bool same = CK(key0 >= 0) && CK(gd.spawn(key0, sid, sp)) && CK(sid == id0) && CK(std::abs(sp[0] - p0.x) < 1) &&
                      CK(std::abs(sp[2] - p0.z) < 1) && CK(!gd.spawn(key0 + 63, sid, sp) || sid >= 0) && CK(farFound);
    // codec
    CargoState cs0 = toCargo(5000, 1, two);
    auto cd = decodeCargoState(encode(cs0));
    CargoState badS = cs0;
    badS.items[0].state = 3;
    const bool codec = CK(cd && *cd == cs0 && fromCargo(*cd) == two) && CK(!decodeCargoState(encode(badS))) &&
                       CK(decodePickup(encode(Pickup{key0})).value_or(Pickup{-7}).key == key0) && CK(!decodePickup(encode(Pickup{-5}))) &&
                       CK(decodePickup(encode(Pickup{-5, 60})).value_or(Pickup{}).item == 60);
    // network: Ada has the sonar artifact on the server (record seeded), Bob has nothing
    bool conservation = false;
    bool net = false, gotOwn = false, grantsKept = false, damageKeptOk = false, fresh = false, refusedArt = false, pickOk = false, pickTwice = false,
         pickFar = false, artAfterPick = false, quietKept = false, quietGone = false, artBits = false, shotQuiet = false, jam = false, tradeNet = false, cityTradeNet = false, cityMissionNet = false, salaryNet = false, scoreNet = false, refineryNet = false, refineryScoreNet = false, offline = false, clock = false,
         saved = false, lower = false, scores = false, chat = false, prices = false;
    // best list (the original server): codec, at most ten, the asker left out
    ScoreList sl0;
    sl0.entries.push_back({"Ada", 2, 3, 4, 5, 1234});
    auto sl = decodeScoreList(encode(sl0));
    std::vector<uint8_t> badSl = encode(sl0);
    badSl[2] = 11;
    const bool scoreCodec = CK(sl && sl->entries.size() == 1 && sl->entries[0].name == "Ada" && sl->entries[0].rank == 2 &&
                               sl->entries[0].kills == 3 && sl->entries[0].downed == 4 && sl->entries[0].crashes == 5 &&
                               sl->entries[0].points == 1234) &&
                            CK(!decodeScoreList(badSl));
    std::string err;
    if (initNetworking(&err)) {
      Config cfg;
      cfg.checkJumps = cfg.checkStartPlace = false;  // the tests move the SARACs with the jump bit
      cfg.checkMoves = false;  // and place them freely (the movement check has its own tests)
      cfg.checkLife = false;   // the scripted SARACs carry no oxygen model (lifeBook has its own tests)
      auto db = sarac::db::open("sqlite::memory:");
      std::unique_ptr<Transport> stp;
      std::unique_ptr<Server> srv;
      bool up = false;
      for (int k = 0; k < 32 && !up; ++k) {
        cfg.port = static_cast<uint16_t>(30000 + (sysPid() % 600) * 16 + k);
        cfg.gameDir = vfs->gameDir().string();
        cfg.reportDir = (tmpDir() / ("opensarac_netreports_" + std::to_string(sysPid()))).string();
        std::filesystem::remove_all(cfg.reportDir);
        stp = createTransport();
        srv = std::make_unique<Server>(cfg, *db, *stp);
        up = srv->start(1000000, nullptr);
      }
      if (up) {
        PlayerStore ps(*db);
        PlayerRecord ada = ps.create("Ada", "Ada", cfg.gameMode, 1);
        ada.inGame = false;
        ada.city = 1;  // a member of Passage
        ada.currentCity = 2;  // A276: she left the server while in Gabriel (+0x1F8, column CurrentCity)
        ps.update(ada);
        // A270: a grant of her last session (CargoSpace3) comes back with the login
        ps.updateCargo(ada.index, 5000, {inv::toText(two), " ", inv::toText({{0, goodId, 0, -1, -1, 0, 0, 0}}), " "});
        // money booked for her while offline (the original server at the login: 0xA5, row deleted)
        ps.addMoneyTransaction({ada.index, 1, 700, 12345, "Cid"});
        std::vector<std::unique_ptr<Transport>> ts2;
        std::vector<std::unique_ptr<Client>> cl;
        std::vector<std::vector<std::vector<uint8_t>>> inbox(2);
        int64_t now = 0, netWall = 1000000;
        auto pump = [&](auto done, int limit) {
          for (int i = 0; i < limit && !done(); ++i) {
            now += 1;
            srv->tick(now, netWall);
            for (size_t k = 0; k < cl.size(); ++k) {
              cl[k]->tick(now);
              for (auto& m : cl[k]->takeInbox()) inbox[k].push_back(std::move(m));
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
          }
          return done();
        };
        auto last = [&](size_t k) -> std::optional<CargoState> {
          for (auto it = inbox[k].rbegin(); it != inbox[k].rend(); ++it)
            if (peekType(*it) == MsgType::CargoState) return decodeCargoState(*it);
          return std::nullopt;
        };
        auto count = [&](size_t k) {
          return std::count_if(inbox[k].begin(), inbox[k].end(),
                               [](const auto& m) { return peekType(m) == MsgType::CargoState; });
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
        auto used = [&](uint16_t st) {  // used time of the first item of a station, -1 = none
          const Server::Session* x = srv->station(st);
          return x && !x->items.empty() ? std::max(0, x->items[0].fill) : -1;
        };
        auto sess = [&](uint16_t st) -> Server::Session& {  // tests only: the station exists while it is online
          static Server::Session none;
          const Server::Session* x = srv->station(st);
          return x ? *const_cast<Server::Session*>(x) : none;
        };
      if (net) {
        A.send(encodeCargoRequest(), Delivery::Reliable);
        B.send(encodeCargoRequest(), Delivery::Reliable);
        // (5 s: under load, e.g. eight shards on six cores, 2 s were too short once)
        pump([&] { return count(0) >= 1 && count(1) >= 1; }, 5000);
        // the city members (0x0E) may come after the cargo
        pump([&] {
          for (const auto& m : inbox[1])
            if (peekType(m) == MsgType::CityInfo) return true;
          return false;
        }, 5000);
        gotOwn = last(0) && last(0)->credits == 5700 && fromCargo(*last(0)) == two;
        grantsKept = sess(sa).granted.size() == 1 && sess(sa).granted[0].id == goodId;
        // ... and is in it again after the restart until her first position report
        grantsKept = CK(grantsKept) && CK(sess(sa).inCity == 2) && CK(sess(sa).player.currentCity == 2);
        offline = ps.moneyTransactions(ada.index).empty();
        int offlineMsgs = 0;
        for (const auto& m : inbox[0])
          if (peekType(m) == MsgType::Money)
            if (const auto d = decodeMoney(m); d && d->source == 0xA5 && d->kind == 1 && d->amount == 700 &&
                                               d->time == 12345 && d->name == "Cid")
              ++offlineMsgs;
        offline = offline && offlineMsgs == 1;
        // a new agent has the original insert values (Account 0, empty cargo) and gets the city members (0x0E)
        fresh = last(1) && last(1)->credits == 0 && last(1)->items.empty();
        auto cityMsg = [&](size_t k) -> std::optional<CityInfo> {
          for (auto it = inbox[k].rbegin(); it != inbox[k].rend(); ++it)
            if (peekType(*it) == MsgType::CityInfo) return decodeCityInfo(*it);
          return std::nullopt;
        };
        const bool members = cityMsg(1) && cityMsg(1)->members[1] == 1 && cityMsg(1)->online[1] == 1 &&
                             cityMsg(1)->members[2] == 0;
        if (!members) {
          int n = 0;
          for (const auto& m : inbox[1]) n += peekType(m) == MsgType::CityInfo;
          const auto c = cityMsg(1);
          std::printf("  members: %d CityInfo, members %d/%d, online %d\n", n, c ? c->members[1] : -1, c ? c->members[2] : -1,
                      c ? c->online[1] : -1);
        }
        // credits before the first city: refused; Bob joins Gabriel (fewer members than Passage): (1 * 5 + 20) * 1000
        B.send(encode(toCargo(20000, 0, {})), Delivery::Reliable);
        const bool early = pump([&] { return srv->refusedCargo() == 1; }, 2000);
        B.send(encode(Destroyed{0, CauseJoinCity, 2}), Delivery::Reliable);
        const bool capital = pump([&] { return last(1) && last(1)->credits == 25000; }, 2000) &&
                             sess(sb).player.city == 2 && startCapital(cityMsg(1)->members, 1) == 20000;
        // a second join brings nothing
        B.send(encode(Destroyed{0, CauseJoinCity, 3}), Delivery::Reliable);
        pump([&] { return sess(sb).player.city == 3 && cityMsg(0) && cityMsg(0)->members[3] == 1; }, 2000);
        {  // best list: Ada asks and gets Bob only (with his counters), Bob gets Ada
          sess(sa).player.score = 500;
          sess(sb).player.score = 900;
          sess(sb).player.kills = 7;
          sess(sb).player.crashes = 2;
          auto list = [&](size_t k) -> std::optional<ScoreList> {
            for (auto it = inbox[k].rbegin(); it != inbox[k].rend(); ++it)
              if (peekType(*it) == MsgType::ScoreList) return decodeScoreList(*it);
            return std::nullopt;
          };
          A.send(encodeScoresRequest(), Delivery::Reliable);
          B.send(encodeScoresRequest(), Delivery::Reliable);
          pump([&] { return list(0) && list(1); }, 2000);
          scores = list(0) && list(0)->entries.size() == 1 && list(0)->entries[0].name == "Bob" &&
                   list(0)->entries[0].points == 900 && list(0)->entries[0].kills == 7 &&
                   list(0)->entries[0].crashes == 2 && list(1) && list(1)->entries.size() == 1 &&
                   list(1)->entries[0].name == "Ada";
        }
        {  // radio: relayed to subscribers only, never back; city channel by home city; channel 0 refused
          sess(sa).player.city = 1;
          sess(sb).player.city = 3;
          auto relays = [&](size_t k) {
            std::vector<ChatRelay> r;
            for (const auto& m : inbox[k])
              if (peekType(m) == MsgType::ChatRelay)
                if (auto c = decodeChatRelay(m)) r.push_back(*c);
            return r;
          };
          A.send(encode(ChatChannel{1, 20}), Delivery::Reliable);
          B.send(encode(ChatChannel{2, 20}), Delivery::Reliable);
          B.send(encode(ChatChannel{3, 0x3E1 + 1}), Delivery::Reliable);  // Bob listens on Passage's city channel
          pump([&] { return sess(sb).chatChannels[3] == 0x3E2; }, 2000);
          A.send(encode(ChatSay{20, "Hallo"}), Delivery::Reliable);
          A.send(encode(ChatSay{0x3E2, "geheim"}), Delivery::Reliable);  // Passage: Bob (Janus) has no descrambler
          A.send(encode(ChatSay{0, "nein"}), Delivery::Reliable);
          A.send(encode(ChatSay{20, "Ende"}), Delivery::Reliable);
          pump([&] { return relays(1).size() >= 2; }, 2000);
          const auto rb = relays(1);
          chat = rb.size() == 2 && rb[0].text == "Hallo" && rb[0].name == "Ada" && rb[0].station == sa &&
                 rb[0].channel == 20 && rb[1].text == "Ende" && relays(0).empty() && srv->refusedChat() == 1;
          // agent search (the original server): Bob found with his station; Ada (the asker
          // herself) and an unknown name -> not found (0xB5 with 0)
          auto finds = [&]() {
            std::vector<std::pair<int, int>> r;  // (found station, -1) / (-1, busy)
            for (const auto& m : inbox[0]) {
              if (peekType(m) == MsgType::ChatFound) r.push_back({decodeChatFound(m)->station, -1});
              if (peekType(m) == MsgType::ChatNotFound) r.push_back({-1, decodeChatNotFound(m)->busy});
            }
            return r;
          };
          A.send(encode(ChatFind{"Bob"}), Delivery::Reliable);
          A.send(encode(ChatFind{"Ada"}), Delivery::Reliable);
          A.send(encode(ChatFind{"Zed"}), Delivery::Reliable);
          pump([&] { return finds().size() >= 3; }, 2000);
          const auto fr = finds();
          const bool found = fr.size() == 3 && fr[0] == std::pair<int, int>{sb, -1} &&
                             fr[1] == std::pair<int, int>{-1, 0} && fr[2] == std::pair<int, int>{-1, 0};
          // private chat (the original server): Ada invites Bob (3), Bob accepts (0, room 0)
          // -> room 1001 for both with 0xB1 each way; Bob busy for the search; text on 1001; Ada leaves (5) -> Bob gets
          // 5 + 0xB2, his 5 deletes the room; an unknown receiver -> kind 1
          auto privs = [&](size_t k) {
            std::vector<ChatPrivate> r;
            for (const auto& m : inbox[k])
              if (peekType(m) == MsgType::ChatPrivate) r.push_back(*decodeChatPrivate(m));
            return r;
          };
          auto members = [&](size_t k) {
            std::vector<ChatMember> r;
            for (const auto& m : inbox[k])
              if (peekType(m) == MsgType::ChatMember) r.push_back(*decodeChatMember(m));
            return r;
          };
          // anti-manipulation, A238: accepting without an invitation, fake server answers, the agent meeting
          // kinds and leaving a foreign room are refused; nothing reaches Ada, no room comes up
          B.send(encode(ChatPrivate{uint16_t(sa), 0, 0, {}}), Delivery::Reliable);
          B.send(encode(ChatPrivate{uint16_t(sa), 4, 0, {}}), Delivery::Reliable);
          B.send(encode(ChatPrivate{uint16_t(sa), 7, 1001, {}}), Delivery::Reliable);
          B.send(encode(ChatPrivate{uint16_t(sa), 5, 1001, {}}), Delivery::Reliable);
          B.send(encode(ChatPrivate{uint16_t(sa), 2, 0, {}}), Delivery::Reliable);
          const bool forged = pump([&] { return srv->refusedPrivate() == 5; }, 2000) && privs(0).empty() &&
                              srv->privateRooms() == 0;
          A.send(encode(ChatPrivate{uint16_t(sb), 3, 0, {}}), Delivery::Reliable);
          pump([&] { return !privs(1).empty(); }, 2000);
          const bool invited = privs(1).size() == 1 && privs(1)[0].kind == 3 && privs(1)[0].station == sa &&
                               privs(1)[0].name == "Ada";
          B.send(encode(ChatPrivate{uint16_t(sa), 0, 0, {}}), Delivery::Reliable);
          pump([&] { return privs(0).size() >= 1 && privs(1).size() >= 2 && members(0).size() >= 1 &&
                            members(1).size() >= 1; }, 2000);
          const bool room = privs(0).size() == 1 && privs(0)[0].kind == 0 && privs(0)[0].room == 1001 &&
                            privs(0)[0].station == sb && privs(1)[1].room == 1001 && privs(1)[1].station == sa &&
                            members(0)[0].name == "Bob" && members(1)[0].name == "Ada" && srv->privateRooms() == 1;
          // listening to a foreign room or a room number in memories 0..3 / 5 is refused (A238)
          const int rc0 = srv->refusedChat();
          A.send(encode(ChatChannel{4, 1234}), Delivery::Reliable);
          A.send(encode(ChatChannel{2, 1001}), Delivery::Reliable);
          A.send(encode(ChatChannel{5, 1001}), Delivery::Reliable);
          const bool spy = pump([&] { return srv->refusedChat() == rc0 + 3; }, 2000) && sess(sa).chatChannels[4] == 0 &&
                           sess(sa).chatChannels[5] == 0;
          A.send(encode(ChatChannel{4, 1001}), Delivery::Reliable);
          B.send(encode(ChatChannel{4, 1001}), Delivery::Reliable);
          pump([&] { return sess(sa).chatChannels[4] == 1001 && sess(sb).chatChannels[4] == 1001; }, 2000);
          A.send(encode(ChatFind{"Bob"}), Delivery::Reliable);
          A.send(encode(ChatSay{1001, "privat"}), Delivery::Reliable);
          pump([&] { return finds().size() >= 4 && relays(1).size() >= 3; }, 2000);
          const bool busyFind = finds().size() == 4 && finds()[3] == std::pair<int, int>{-1, 1} &&
                                relays(1).size() == 3 && relays(1)[2].text == "privat";
          A.send(encode(ChatPrivate{uint16_t(sa), 5, 1001, {}}), Delivery::Reliable);
          pump([&] { return privs(1).size() >= 3 && members(1).size() >= 2; }, 2000);
          // Ada is out: her text on 1001 is refused, she stops listening (memory 4 cleared by the server)
          const int rc1 = srv->refusedChat();
          A.send(encode(ChatSay{1001, "draussen"}), Delivery::Reliable);
          const bool outsider = pump([&] { return srv->refusedChat() == rc1 + 1; }, 2000) &&
                                sess(sa).chatChannels[4] == 0 && relays(1).size() == 3;
          const bool partyLeft = privs(1).size() == 3 && privs(1)[2].kind == 5 && privs(1)[2].station == sa &&
                                 members(1)[1].joined == 0 && members(1)[1].name == "Ada" && srv->privateRooms() == 1;
          B.send(encode(ChatPrivate{uint16_t(sb), 5, 1001, {}}), Delivery::Reliable);
          A.send(encode(ChatPrivate{99, 3, 0, {}}), Delivery::Reliable);
          pump([&] { return srv->privateRooms() == 0 && privs(0).size() >= 2; }, 2000);
          const bool unknown = privs(0).size() == 2 && privs(0)[1].kind == 1 && srv->privateRooms() == 0;
          // A239: Bob reports Ada. Invented words of Ada, an unknown station and his own station are refused;
          // a real report is written with the unconfirmed context line marked '?'; a second one at once is refused
          B.send(encode(ReportPlayer{uint16_t(sa), "Ada", "x", {"Kanal 20", ">Ada : Ich bin gemein"}}), Delivery::Reliable);
          B.send(encode(ReportPlayer{99, "Zed", "x", {"Kanal 20", ">Zed : Hallo"}}), Delivery::Reliable);
          B.send(encode(ReportPlayer{uint16_t(sb), "Bob", "x", {"Kanal 20", ">Bob : Hallo"}}), Delivery::Reliable);
          B.send(encode(ReportPlayer{uint16_t(sa), "Eve", "Beleidigung",
                                     {"Kanal 20 \"Test\"", ">Ada : Hallo", "Bob : erfunden", "Ada : Ende"}}),
                 Delivery::Reliable);
          B.send(encode(ReportPlayer{uint16_t(sa), "Ada", "noch", {"Kanal 20", ">Ada : Hallo"}}), Delivery::Reliable);
          pump([&] { return srv->refusedReports() == 4 && srv->reportsWritten() == 1; }, 2000);
          const auto rh = srv->reports().headers();
          std::string rtext;
          if (rh.size() == 1) {
            std::ifstream rin(srv->reports().dir() / (rh[0].file + ".rep"));
            std::stringstream rs;
            rs << rin.rdbuf();
            rtext = rs.str();
          }
          const bool reported = srv->refusedReports() == 4 && srv->reportsWritten() == 1 && rh.size() == 1 &&
                                rh[0].reporter == "Bob" && rh[0].about == "Ada" && rh[0].subject == "Beleidigung" &&
                                rtext == "Report from player \"Bob\" about player \"Ada\"\nSubject : Beleidigung\n"
                                         " Kanal 20 \"Test\"\n>Ada : Hallo\n ?Bob : erfunden\n Ada : Ende\n\n";
          std::filesystem::remove_all(srv->reports().dir());
          A.send(encode(ChatChannel{4, 0}), Delivery::Reliable);
          B.send(encode(ChatChannel{4, 0}), Delivery::Reliable);
          pump([&] { return sess(sa).chatChannels[4] == 0 && sess(sb).chatChannels[4] == 0; }, 2000);
          chat = CK(chat) && CK(found) && CK(forged) && CK(invited) && CK(room) && CK(spy) && CK(busyFind) &&
                 CK(partyLeft) && CK(outsider) && CK(unknown) && CK(reported);
        }
        {  // city prices 0x1E / 0x1F (the original server): the server's values of the asked city only to
           // the asker; city 0 / 7 refused
          auto pricesOf = [&](size_t k) {
            std::vector<CityPrices> r;
            for (const auto& m : inbox[k])
              if (peekType(m) == MsgType::CityPrices)
                if (auto c = decodeCityPrices(m)) r.push_back(*c);
            return r;
          };
          const int rp = srv->refusedPrices();
          A.send(encode(CityPricesRequest{0}), Delivery::Reliable);
          A.send(encode(CityPricesRequest{7}), Delivery::Reliable);
          A.send(encode(CityPricesRequest{2}), Delivery::Reliable);
          pump([&] { return pricesOf(0).size() >= 1 && srv->refusedPrices() == rp + 2; }, 2000);
          const auto& g = srv->cityEconomy().city(2);
          const auto got = pricesOf(0);
          prices = CK(got.size() == 1) && CK(got[0].city == 2) && CK(got[0].buy == g.buy) && CK(got[0].sell == g.sell) &&
                   CK(pricesOf(1).empty()) && CK(srv->refusedPrices() == rp + 2);
          // the server stored the cities at its start (a restart continues with them)
          server::CityEconomy chk;
          prices = prices && CK(chk.load(cfg.economyDir)) && CK(server::loadEconomy(*db, chk)) &&
                   CK(chk.city(2).sell == g.sell) && CK(chk.lastCalc() == 1000000);
        }
        const bool once = sess(sb).player.account == 25000 && cityMsg(0) && cityMsg(0)->members[3] == 1;
        fresh = CK(fresh) && CK(members) && CK(early) && CK(capital) && CK(once);
        // A259: the start equipment at the first city is the server's (launcher, net launcher, two tanks)
        const bool startKit = CK(sess(sb).items.size() == 2) && CK(sess(sb).ship.size() == 2) && CK(sess(sb).shipKnown);
        // Bob claims an artifact: refused, the server's copy (start equipment) comes back
        const auto nb = count(1);
        B.send(encode(toCargo(25000, 0, {art})), Delivery::Reliable);
        refusedArt = pump([&] { return srv->refusedCargo() == 2 && count(1) > nb; }, 2000) &&
                     CK(last(1)->items.size() == sess(sb).items.size()) && startKit;
        // Bob at the first seabed object takes it with the beam: accepted once; one 200 m away is refused
        SubState bs;
        bs.pos[0] = wrapWorld(p0.x);
        bs.pos[1] = int32_t(std::lround(p0.y)) + 1000;
        bs.pos[2] = wrapWorld(p0.z);
        B.setOwnState(bs);
        pump([&] { return sess(sb).hasState; }, 2000);
        {  // A259: item conservation - Bob's start kit plus an invented good: refused, his copy stays; the
           // net launcher thrown away and caught again near that place: granted once; carcasses within the limit
          {  // A271: damage of a cargo item never goes down without the dock / a repair artifact
            const int rd0 = srv->refusedItems();
            const inv::Items k0 = sess(sb).items;
            const inv::Ship s0 = sess(sb).ship;
            sess(sb).items[0].damage = 5000;
            B.send(encode(toCargo(25000, 0, k0, s0)), Delivery::Reliable);
            const bool repairedRefused = pump([&] { return srv->refusedItems() == rd0 + 1; }, 2000) &&
                                         sess(sb).items[0].damage == 5000;
            inv::Items worse = k0;
            worse[0].damage = 6000;
            B.send(encode(toCargo(25000, 0, worse, s0)), Delivery::Reliable);
            const bool worseTaken = pump([&] { return sess(sb).items[0].damage == 6000; }, 2000) &&
                                    srv->refusedItems() == rd0 + 1;
            // a plate taken from the ship into the cargo comes back as new: refused (shared rule)
            inv::Ship plated{{1, 3, goodId, 4000, 0, 0}};
            const inv::Items none;
            const bool plateRule = !inv::damageKept(cat, none, plated, {}, {{0, goodId, 0, -1, -1, 0, 0, 0}}, {}) &&
                                   inv::damageKept(cat, none, plated, {}, {{0, goodId, 0, -1, -1, 4000, 0, 0}}, {}) &&
                                   inv::damageKept(cat, {{0, goodId, 0, -1, -1, 100, 0, 0}, {1, goodId, 0, -1, -1, 900, 0, 0}},
                                                   {}, {}, {{0, goodId, 0, -1, -1, 950, 0, 0}}, {});
            sess(sb).items = k0;
            B.send(encode(toCargo(25000, 0, k0, s0)), Delivery::Reliable);
            pump([&] { return sess(sb).items == k0; }, 2000);
            damageKeptOk = CK(repairedRefused) && CK(worseTaken) && CK(plateRule);
          }
          const int ri0 = srv->refusedItems(), rp0 = srv->refusedPickups();
          const inv::Items kit = sess(sb).items;
          const inv::Ship kitShip = sess(sb).ship;
          inv::Items forged = kit;
          forged.push_back(good);
          for (int b = 0; b < 64 && !gd.validCargo(0, forged); ++b) forged.back().bay = b;  // a free place
          B.send(encode(toCargo(25000, 0, forged, kitShip)), Delivery::Reliable);
          const bool invented = pump([&] { return srv->refusedItems() == ri0 + 1; }, 2000) && sess(sb).items == kit;
          const inv::Items less(kit.begin(), kit.end() - 1);
          const int lostId = kit.back().id;
          A.setOwnState(bs);  // A267: Ada near Bob sees his loss as a deposit and its end
          pump([&] { return sess(sa).hasState; }, 2000);
          auto deposits = [&](uint8_t kind) {
            int n = 0;
            for (const auto& m : inbox[0])
              if (peekType(m) == MsgType::Deposit)
                if (auto d = decodeDeposit(m); d && d->kind == kind && d->item == lostId) ++n;
            return n;
          };
          B.send(encode(toCargo(25000, 0, less, kitShip)), Delivery::Reliable);
          const bool dropped = pump([&] { return sess(sb).items.size() == less.size() && deposits(0) == 1; }, 2000) &&
                               CK(srv->deposits().all().size() == 1) && CK(sess(sb).depositsKnown.size() == 1) &&
                               CK(sess(sa).depositsKnown.size() == 1);
          B.send(encode(Pickup{-3, int16_t(sonarId)}), Delivery::Reliable);  // an artifact is never salvage
          B.send(encode(Pickup{-4, int16_t(lostId)}), Delivery::Reliable);
          B.send(encode(Pickup{-5, int16_t(lostId)}), Delivery::Reliable);  // only once
          pump([&] { return srv->refusedPickups() == rp0 + 2; }, 2000);
          const bool salvaged = sess(sb).granted.size() == 1 && sess(sb).granted[0].id == lostId &&
                                srv->deposits().all().empty() && pump([&] { return deposits(1) == 1; }, 2000) &&
                                CK(sess(sa).depositsKnown.empty());
          SubState origin;  // Ada back at the origin (far from Bob) for the jammer checks
          origin.flags = SubState::Teleported;
          A.setOwnState(origin);
          pump([&] { return sess(sa).state.pos[0] == 0 && sess(sa).state.pos[2] == 0; }, 2000);
          B.send(encode(toCargo(25000, 0, kit, kitShip)), Delivery::Reliable);
          const bool back = pump([&] { return sess(sb).items == kit && sess(sb).granted.empty(); }, 2000) &&
                            srv->refusedItems() == ri0 + 1;
          {  // A271: meat only from a pool of an accepted kill (CarcassPerMinute 0): six pieces near Bob
            sarac::server::Deposits::Pool meat;
            meat.kind = 1;
            meat.item = 60;
            meat.count = 6;
            std::copy(sess(sb).state.pos, sess(sb).state.pos + 3, meat.pos.begin());
            meat.atS = int64_t{1} << 40;  // not expiring during the test
            const_cast<sarac::server::Deposits&>(srv->deposits()).addPool(meat);
          }
          for (int k = 0; k < 7; ++k) B.send(encode(Pickup{-10 - k, 60}), Delivery::Reliable);
          pump([&] { return srv->refusedPickups() == rp0 + 3; }, 2000);
          const bool carcasses = sess(sb).granted.size() == 6 && srv->refusedPickups() == rp0 + 3;
          sess(sb).granted.clear();
          bool packedSalvage = false;
          {  // A271: a packed good thrown overboard is one refined container (152) - salvageable as such
            inv::Item pk = good;
            pk.packed = 1;
            sess(sb).items = kit;
            sess(sb).items.push_back(pk);
            B.send(encode(toCargo(25000, 0, kit, kitShip)), Delivery::Reliable);
            auto container = [&] {
              for (const auto& e : srv->deposits().all())
                if (e.item.id == 152 && e.owner == "Bob") return true;
              return false;
            };
            const bool dropped152 = pump([&] { return container(); }, 2000) && sess(sb).items == kit;
            B.send(encode(Pickup{-40, 152}), Delivery::Reliable);
            const bool caught152 = pump([&] { return !sess(sb).granted.empty(); }, 2000) && sess(sb).granted[0].id == 152;
            packedSalvage = CK(dropped152) && CK(caught152);
            sess(sb).granted.clear();
          }
          // jumps (A259): far away without a known jump -> refused (correction, the state stays); to a paid
          // teleporter's target -> accepted once; back with the check off for the rest of the test
          srv->setCheckJumps(true);
          const int rj0 = srv->refusedJumps();
          SubState far = bs;
          far.pos[0] = wrapWorld(float(bs.pos[0]) + 300000.0f);
          far.flags = SubState::Teleported;
          B.setOwnState(far);
          const bool jumpRefused = pump([&] { return srv->refusedJumps() > rj0; }, 3000) &&
                                   sess(sb).state.pos[0] == bs.pos[0];
          sess(sb).jumpPaid = true;
          sess(sb).jumpTo[0] = far.pos[0];
          sess(sb).jumpTo[1] = far.pos[2];
          // (the client sends less often while its reports are refused: up to kStateMaxMs)
          const bool jumpPaid = pump([&] { return sess(sb).state.pos[0] == far.pos[0]; }, 10000) && !sess(sb).jumpPaid;
          srv->setCheckJumps(false);
          // A321: a jump reported less than 250 ms after the last accepted report is taken at once (before, it was
          // ignored as too early; when the answer to the report before it cleared the client's jump bit, the jump came
          // back as an impossible move). Up to three tries: each starts right after an accepted report.
          bool earlyJump = false;
          for (int t = 0; t < 3 && !earlyJump; ++t) {
            const int64_t acc0 = sess(sb).lastAcceptMs;
            pump([&] { return sess(sb).lastAcceptMs != acc0; }, 2000);
            const int64_t acc1 = sess(sb).lastAcceptMs;
            SubState jump = bs;
            jump.pos[0] = wrapWorld(float(bs.pos[0]) + float(100000 + 50000 * t));
            jump.flags = SubState::Teleported;
            B.setOwnState(jump);
            earlyJump = pump([&] { return sess(sb).state.pos[0] == jump.pos[0]; }, 2000) &&
                        sess(sb).lastAcceptMs - acc1 < server::kMinReportMs;
          }
          SubState home = bs;
          home.flags = SubState::Teleported;
          // (set again while waiting: the answer to the paid jump may clear the bit of the next report)
          pump([&] {
            B.setOwnState(home);
            return sess(sb).state.pos[0] == bs.pos[0];
          }, 10000);
          conservation = CK(invented) && CK(dropped) && CK(salvaged) && CK(back) && CK(carcasses) && CK(packedSalvage) && CK(jumpRefused) &&
                         CK(jumpPaid) && CK(earlyJump) && CK(sess(sb).state.pos[0] == bs.pos[0]);
          std::printf("  goods kept: invented %d, lost %d, salvaged %d, back %d, carcasses %d, jump %d/%d\n",
                      invented, dropped, salvaged, back, carcasses, jumpRefused, jumpPaid);
        }
        const int rpBase = srv->refusedPickups();
        B.send(encode(Pickup{key0}), Delivery::Reliable);
        pickOk = pump([&] { return sess(sb).granted.size() == 1; }, 2000) && sess(sb).granted[0].id == id0;
        {  // A270: the grant is in the database at once (a restart before the next report keeps it)
          inv::Items stored;
          const auto rec = PlayerStore(*db).find(sess(sb).player.name, cfg.gameMode);
          grantsKept = grantsKept && rec && inv::fromText(rec->cargoSpace[2], stored) && stored.size() == 1 &&
                       stored[0].id == id0;
        }
        B.send(encode(Pickup{key0}), Delivery::Reliable);
        pickTwice = pump([&] { return srv->refusedPickups() == rpBase + 1; }, 2000);
        B.send(encode(Pickup{key1}), Delivery::Reliable);
        pickFar = pump([&] { return srv->refusedPickups() == rpBase + 2; }, 2000);
        // a picked-up artifact of the kind found is accepted (the seabed object of the test is no artifact: the
        // rule is checked with the session's list)
        sess(sb).granted.push_back({0, sonarId, 0, -1, -1, 0, 0, 0});
        // A258: the account is the server's - forged credits in the report are refused, the items taken
        const int rcr0 = srv->refusedCredits();
        B.send(encode(toCargo(99999, 0, {art})), Delivery::Reliable);
        artAfterPick = pump([&] { return sess(sb).items.size() == 1; }, 2000) &&
                       sess(sb).player.account == 25000 && sess(sb).granted.empty() && srv->refusedCredits() == rcr0 + 1;
        // quiet bit: kept for Ada (artifact, no shot), removed for Bob after he took the artifact out
        SubState as;
        as.flags = SubState::Quiet;
        A.setOwnState(as);
        quietKept = pump([&] { return sess(sa).hasState && (sess(sa).state.flags & SubState::Quiet); }, 2000) &&
                    (sess(sa).state.flags & SubState::Quiet);
        B.send(encode(toCargo(25000, 0, {})), Delivery::Reliable);
        pump([&] { return sess(sb).items.empty(); }, 2000);
        const int corr0 = srv->correctedStates();
        bs.flags = SubState::Quiet;
        bs.netTime = 0;
        B.setOwnState(bs);
        quietGone = pump([&] { return srv->correctedStates() > corr0; }, 2000) &&
                    !(sess(sb).state.flags & SubState::Quiet);
        {  // A272: shield / chaff / damper bits without the artifact in the server's inventory are removed,
           // the engine bit stays; with a shield artifact installed the shield bit is kept
          int shieldId = -1;
          for (const auto& it : cat.items)
            if (it.artifact == CatalogItem::Artifact::Shield && shieldId < 0) shieldId = it.id;
          const int c1 = srv->correctedStates();
          bs.flags = SubState::Shield | SubState::Chaff | SubState::Damper | SubState::Engine;
          bs.netTime = 0;
          B.setOwnState(bs);
          const bool forgedArt = pump([&] { return srv->correctedStates() >= c1 + 3; }, 2000) &&
                                 (sess(sb).state.flags & SubState::Engine) &&
                                 !(sess(sb).state.flags & (SubState::Shield | SubState::Chaff | SubState::Damper));
          sess(sb).items.push_back({0, shieldId, 2, 0, -1, 0, 0, 0});
          bs.flags = SubState::Shield;
          B.setOwnState(bs);
          const bool shieldKept = shieldId >= 0 && pump([&] { return (sess(sb).state.flags & SubState::Shield) != 0; }, 2000);
          sess(sb).items.clear();
          bs.flags = 0;
          B.setOwnState(bs);
          pump([&] { return sess(sb).state.flags == 0; }, 2000);
          artBits = CK(forgedArt) && CK(shieldKept);
        }
        // the artifact clock runs on the server while the bit is reported
        const int used0 = used(sa);
        clock = used0 >= 0 && pump([&] { return used(sa) >= used0 + 500; }, 3000);
        // the client reports a lower used time: the server keeps its own and answers with it
        const int usedNow = used(sa);
        const auto n0 = count(0);
        A.send(encode(toCargo(5000, 0, two)), Delivery::Reliable);
        lower = pump([&] { return count(0) > n0; }, 2000) && last(0) && !last(0)->items.empty() &&
                last(0)->items[0].fill >= usedNow;
        // a shot (new torpedo entry) silences the artifact for 60 s
        as.weapons = {{1, 9, {0, 0, 0}, 0, 0, 3000, 6000}};
        A.setOwnState(as);
        shotQuiet = pump([&] { return sess(sa).lastShotMs > 0 && !(sess(sa).state.flags & SubState::Quiet); }, 2000);
        {  // A241: jammer and descrambler on the server
          auto relaysB = [&]() {
            std::vector<ChatRelay> r;
            for (const auto& m : inbox[1])
              if (peekType(m) == MsgType::ChatRelay)
                if (auto c = decodeChatRelay(m)) r.push_back(*c);
            return r;
          };
          auto privsB = [&]() {
            std::vector<ChatPrivate> r;
            for (const auto& m : inbox[1])
              if (peekType(m) == MsgType::ChatPrivate) r.push_back(*decodeChatPrivate(m));
            return r;
          };
          sess(sa).player.city = 1;
          sess(sb).player.city = 3;
          A.send(encode(ChatChannel{1, 20}), Delivery::Reliable);
          B.send(encode(ChatChannel{2, 20}), Delivery::Reliable);
          B.send(encode(ChatChannel{3, 0x3E2}), Delivery::Reliable);
          pump([&] { return sess(sb).chatChannels[3] == 0x3E2 && sess(sa).chatChannels[1] == 20; }, 2000);
          const double far = std::hypot(double(wrapDelta(sess(sa).state.pos[0], sess(sb).state.pos[0])),
                                        double(wrapDelta(sess(sa).state.pos[2], sess(sb).state.pos[2])));
          // Ada's jammer runs: her text on 20 is refused (a client ignoring DAT_00603b64), Bob's invitation gets kind 2
          as.flags = SubState::Jammer;
          as.weapons.clear();
          A.setOwnState(as);
          pump([&] { return (sess(sa).state.flags & SubState::Jammer) != 0; }, 2000);
          const int rc0 = srv->refusedChat();
          const size_t r0 = relaysB().size(), p0 = privsB().size();
          A.send(encode(ChatSay{20, "trotzdem"}), Delivery::Reliable);
          B.send(encode(ChatPrivate{uint16_t(sa), 3, 0, {}}), Delivery::Reliable);
          pump([&] { return srv->refusedChat() == rc0 + 1 && privsB().size() > p0; }, 2000);
          const auto pb = privsB();
          const bool jamSay = srv->refusedChat() == rc0 + 1 && relaysB().size() == r0 && pb.size() == p0 + 1 &&
                              pb.back().kind == 2 && pb.back().station == sa;
          // the original server checks the jammer before every kind: an acceptance to the jammed Ada
          // (forged, no invitation) gets kind 2 with room 0 as well, nothing counted as refused, no room
          const int rp0 = srv->refusedPrivate();
          B.send(encode(ChatPrivate{uint16_t(sa), 0, 0, {}}), Delivery::Reliable);
          pump([&] { return privsB().size() > p0 + 1; }, 2000);
          const auto pb2 = privsB();
          const bool jamAll = pb2.size() == p0 + 2 && pb2.back().kind == 2 && pb2.back().room == 0 &&
                              srv->refusedPrivate() == rp0;
          // Bob near Ada (within 100000) is jammed by her: his text is refused too
          bs.flags = SubState::Teleported;
          bs.pos[0] = sess(sa).state.pos[0] + 50000;
          bs.pos[1] = sess(sa).state.pos[1];
          bs.pos[2] = sess(sa).state.pos[2];
          B.setOwnState(bs);
          pump([&] { return sess(sb).state.pos[0] == bs.pos[0]; }, 2000);
          B.send(encode(ChatSay{20, "auch"}), Delivery::Reliable);
          const bool jamNear = pump([&] { return srv->refusedChat() == rc0 + 2; }, 2000);
          // A54: in a city the jammer has no effect on the radio (agents' room, DAT_005dbd44): Ada (jammer
          // on) docks into Passage (accepted 0x01 code 3) and talks on 20; a forged entry far from the city changes
          // nothing; her next position report (at sea again) ends it
          bool cityTalk = false;
          {
            A.clearOwnState();  // the client reports only at sea
            pump([] { return false; }, 200);
            const int32_t keep[3] = {sess(sa).state.pos[0], sess(sa).state.pos[1], sess(sa).state.pos[2]};
            const bool started = sess(sa).started;
            sess(sa).started = true;
            const int rc1 = srv->refusedChat(), rce = srv->refusedCityEntries();
            const size_t r1 = relaysB().size();
            int ax = 0, az = 0, aw = 0, ad = 0;
            const bool area = srv->gameData().cityArea(1, ax, az, aw, ad);
            // Server::nearCityAt: the area plus 40000 around
            const bool farAway =
                std::abs(wrapDelta(wrapWorld(float(ax + aw / 2)), sess(sa).state.pos[0])) > aw / 2 + 40000 ||
                std::abs(wrapDelta(wrapWorld(float(az + ad / 2)), sess(sa).state.pos[2])) > ad / 2 + 40000;
            A.send(encode(CityEntered{0, 1}), Delivery::Reliable);  // forged: not at Passage
            A.send(encode(ChatSay{20, "gefaelscht"}), Delivery::Reliable);
            pump([&] { return srv->refusedChat() == rc1 + 1; }, 2000);
            const bool forged = area && farAway && srv->refusedCityEntries() == rce + 1 && sess(sa).inCity == 0 &&
                                srv->refusedChat() == rc1 + 1;
            sess(sa).state.pos[0] = wrapWorld(float(ax + aw / 2));
            sess(sa).state.pos[2] = wrapWorld(float(az + ad / 2));
            // A215: entering the city is the original 0x01 at the others - his torpedo that has not ended
            // sets off the mines where it flies once (as at the logout)
            const auto savedWeapons = sess(sa).state.weapons;
            const int gb0 = srv->goneWeaponBlasts();
            sess(sa).state.weapons = {{1, 50, {sess(sa).state.pos[0], sess(sa).state.pos[1], sess(sa).state.pos[2]}, 0, 0,
                                       0, 3000}};
            sess(sa).weaponsSeen[uint16_t(1 << 8 | 50)] = {
                {sess(sa).state.pos[0], sess(sa).state.pos[1], sess(sa).state.pos[2]}, 3000, 0};
            A.send(encode(CityEntered{0, 1}), Delivery::Reliable);
            pump([&] { return sess(sa).inCity == 1; }, 2000);
            const bool cityBlast = srv->goneWeaponBlasts() == gb0 + 1 && sess(sa).weaponsSeen.empty();
            sess(sa).state.weapons = savedWeapons;
            A.send(encode(ChatSay{20, "aus der Stadt"}), Delivery::Reliable);
            pump([&] { return relaysB().size() > r1; }, 2000);
            // A276: the current city +0x1F8 is the record's CurrentCity (saved at once)
            auto storedCity = [&] {
              PlayerStore ps(*db);
              const auto r = ps.find("Ada", cfg.gameMode);
              return r ? r->currentCity : -1;
            };
            const bool inCity = (sess(sa).state.flags & SubState::Jammer) && relaysB().size() == r1 + 1 &&
                                relaysB().back().text == "aus der Stadt" && srv->refusedChat() == rc1 + 1 &&
                                sess(sa).player.currentCity == 1 && storedCity() == 1;
            A.setOwnState(as);  // at sea again
            pump([&] { return sess(sa).inCity == 0; }, 2000);
            const bool cleared = sess(sa).player.currentCity == 0 && storedCity() == 0;
            for (int k = 0; k < 3; ++k) sess(sa).state.pos[k] = keep[k];
            A.send(encode(ChatSay{20, "wieder auf See"}), Delivery::Reliable);
            const bool atSeaAgain = pump([&] { return srv->refusedChat() == rc1 + 2; }, 2000) &&
                                    relaysB().size() == r1 + 1;
            sess(sa).started = started;
            cityTalk = CK(forged) && CK(inCity) && CK(cityBlast) && CK(atSeaAgain) && CK(cleared);
          }
          // jammer off; Passage's city channel reaches Bob (Janus) only with a descrambler in the server's inventory -
          // whatever his client says
          as.flags = 0;
          A.setOwnState(as);
          pump([&] { return !(sess(sa).state.flags & SubState::Jammer); }, 2000);
          const size_t rd = relaysB().size();  // after the city line above
          A.send(encode(ChatSay{0x3E2, "geheim1"}), Delivery::Reliable);
          A.send(encode(ChatSay{20, "offen"}), Delivery::Reliable);
          pump([&] { return relaysB().size() >= rd + 1; }, 2000);
          const bool noDesc = relaysB().size() == rd + 1 && relaysB().back().text == "offen";
          int descId = -1;
          for (const CatalogItem& it : srv->gameData().catalog().items)
            if (it.keyword == "RADIO_DESCRAMBLER") descId = it.id;
          sess(sb).items.push_back({0, descId, 1});
          A.send(encode(ChatSay{0x3E2, "geheim2"}), Delivery::Reliable);
          pump([&] { return relaysB().size() >= rd + 2; }, 2000);
          const bool withDesc = descId >= 0 && relaysB().size() == rd + 2 && relaysB().back().text == "geheim2";
          sess(sb).items.pop_back();
          jam = far >= 100000 && CK(jamSay) && CK(jamAll) && CK(jamNear) && CK(cityTalk) && CK(noDesc) && CK(withDesc);
        }
        {  // A243: trade of a docked pair - items / credits only as the server has them, moved on "taken"
          auto trades = [&](size_t k) {
            std::vector<sarac::net::Trade> r;
            for (const auto& m : inbox[k])
              if (peekType(m) == MsgType::Trade) r.push_back(*decodeTrade(m));
            return r;
          };
          auto toNet = [](const inv::Item& e) { return toCargo(0, 0, {e}).items[0]; };
          const int r0 = srv->refusedTrade();
          const inv::Item g = *std::find_if(sess(sa).items.begin(), sess(sa).items.end(),
                                            [&](const inv::Item& e) { return e.id == good.id; });
          A.send(encode(sarac::net::Trade{sb, 0, 0, 0, toNet(g)}), Delivery::Reliable);  // not docked yet
          pump([&] { return srv->refusedTrade() == r0 + 1; }, 2000);
          sess(sa).dockedWith = sb;
          sess(sb).dockedWith = sa;
          inv::Item fake = g;
          fake.fill = 9999;  // more than Ada has
          A.send(encode(sarac::net::Trade{sb, 3, 0, 0, toNet(fake)}), Delivery::Reliable);
          B.send(encode(sarac::net::Trade{sa, 3, 0, 0, toNet(g)}), Delivery::Reliable);         // Bob does not have it
          A.send(encode(sarac::net::Trade{sb, 4, 0, 999999, {}}), Delivery::Reliable);         // more credits than Ada has
          B.send(encode(sarac::net::Trade{sa, 5, 1, 0, {}}), Delivery::Reliable);              // an answer nobody asked for
          pump([&] { return srv->refusedTrade() == r0 + 5; }, 2000);
          const bool forgedT = srv->refusedTrade() == r0 + 5 && trades(1).empty();
          // Ada gives the good: Bob gets the server's copy, answers "taken" -> it leaves Ada's copy
          A.send(encode(sarac::net::Trade{sb, 3, 0, 0, toNet(g)}), Delivery::Reliable);
          A.send(encode(sarac::net::Trade{sb, 4, 0, 1000, {}}), Delivery::Reliable);  // a second give while one is open
          pump([&] { return !trades(1).empty() && srv->refusedTrade() == r0 + 6; }, 2000);
          const auto got = trades(1);
          const bool given = got.size() == 1 && got[0].kind == 3 && got[0].station == sa && got[0].item.id == g.id &&
                             got[0].item.fill == g.fill;
          const size_t nA = sess(sa).items.size();
          B.send(encode(sarac::net::Trade{sa, 5, 1, 0, {}}), Delivery::Reliable);
          pump([&] { return srv->tradesDone() == 1 && !trades(0).empty(); }, 2000);
          const bool moved = sess(sa).items.size() == nA - 1 && !sess(sb).granted.empty() &&
                             sess(sb).granted.back().id == g.id && trades(0).back().kind == 5 && trades(0).back().answer == 1;
          // credits: 1000 from Ada (5000) to Bob
          const int accA = sess(sa).player.account, accB = sess(sb).player.account;
          A.send(encode(sarac::net::Trade{sb, 4, 0, 1000, {}}), Delivery::Reliable);
          pump([&] { return trades(1).size() == 2; }, 2000);
          B.send(encode(sarac::net::Trade{sa, 5, 1, 0, {}}), Delivery::Reliable);  // wrong answer to a credits give
          B.send(encode(sarac::net::Trade{sa, 5, 4, 0, {}}), Delivery::Reliable);
          pump([&] { return srv->tradesDone() == 2; }, 2000);
          const bool credits = srv->refusedTrade() == r0 + 7 && sess(sa).player.account == accA - 1000 &&
                               sess(sb).player.account == accB + 1000;
          sess(sa).dockedWith = 0;
          sess(sb).dockedWith = 0;
          tradeNet = CK(forgedT) && CK(given) && CK(moved) && CK(credits);
        }
        {  // A247: trade with the city 0x20 (the original server) - the stocks change by the server's own
           // amounts, only at the city, only with items / prices / credits the server can confirm
          const Catalog& sc = srv->gameData().catalog();
          const CatalogItem* gi = sc.find(goodId);
          CityTrade ct;
          ct.kind = 3;
          CityTrade c7;
          c7.city = 7;
          CityTrade cr;
          cr.kind = 1;
          cr.city = 2;
          cr.parts = {1, -2, 3, 4};
          cr.item = int16_t(goodId);
          cr.slot = 5;
          cr.ammo = -1;
          cr.fill = 150;
          cr.amount = 150;
          cr.price = 777;
          const auto crd = decodeCityTrade(encode(cr));
          const bool tcodec = crd && crd->kind == 1 && crd->city == 2 && crd->parts == cr.parts && crd->item == goodId &&
                              crd->slot == 5 && crd->ammo == -1 && crd->fill == 150 && crd->amount == 150 &&
                              crd->price == 777 && !decodeCityTrade(encode(ct)) && !decodeCityTrade(encode(c7));
          // shared rules (KLP vtable +0x1F0.. / +0x204.. / +0x218..): contents scale the parts, the rest is refilled
          bool tparts = gi && gi->fillMax > 0 && buyParts(*gi) == gi->price;
          if (tparts) {
            const auto sp = sellParts(*gi, 150), rp = refillParts(*gi, 150), full = sellParts(*gi, -1);
            for (int k = 0; k < 4; ++k)
              tparts = tparts && sp[size_t(k)] == int((long long)gi->price[size_t(k)] * 150 / gi->fillMax) &&
                       rp[size_t(k)] == int((long long)gi->price[size_t(k)] * (gi->fillMax - 150) / gi->fillMax) &&
                       full[size_t(k)] == gi->price[size_t(k)];
          }
          const CatalogItem* launcher = nullptr;
          for (const CatalogItem& it : sc.items)
            if (!launcher && it.refill == Refill::Launcher && it.cartridgeId >= 0)
              for (const CatalogItem& m : sc.items)
                if (m.ammoType >= 0 && m.refill == Refill::Cartridge && m.ammoType == it.ammoType &&
                    m.price != std::array<int, 4>{}) { launcher = &it; break; }
          if (launcher) {
            const CatalogItem* mag = nullptr;
            for (const CatalogItem& m : sc.items)
              if (!mag && m.ammoType == launcher->ammoType && m.refill == Refill::Cartridge && m.price != std::array<int, 4>{})
                mag = &m;
            const auto lp = sellParts(*launcher, 1, mag), mp = sellParts(*mag, 1);
            for (int k = 0; k < 4; ++k) tparts = tparts && lp[size_t(k)] == launcher->price[size_t(k)] + mp[size_t(k)];
            tparts = tparts && refillParts(*launcher, 1, mag) == refillParts(*mag, 1) &&
                     refillParts(*launcher, 1, nullptr) == std::array<int, 4>{};
          }
          // CITY +0x18 = logged-in players of the home city (the original server), counted before
          // every price tick; the original server: stock -= round(stock * (+0x18 * MaxXCityUsed) / 10000)
          bool usageCount = false, usageCalc = false;
          {
            const int ca = sess(sa).player.city, cb = sess(sb).player.city;
            sess(sa).player.city = 1;
            sess(sb).player.city = 1;
            pump([&] { return srv->cityEconomy().city(1).usage == 2; }, 2000);
            const bool two = srv->cityEconomy().city(1).usage == 2;
            sess(sb).player.city = 2;
            pump([&] { return srv->cityEconomy().city(2).usage == 1; }, 2000);
            usageCount = CK(two) && CK(srv->cityEconomy().city(1).usage == 1) && CK(srv->cityEconomy().city(2).usage == 1) &&
                         CK(srv->cityEconomy().city(5).usage == 0);
            sess(sa).player.city = ca;
            sess(sb).player.city = cb;
            CityEconomy eco = srv->cityEconomy();
            eco.city(3).stock = {100000, 200000, 300000, 400000};
            eco.city(3).usage = 2;
            eco.calc();
            const double f = 2.0 * eco.params.cityUsed / 10000.0;
            usageCalc = eco.params.cityUsed > 0;
            const std::array<uint32_t, 4> st0 = {100000, 200000, 300000, 400000};
            for (int k = 0; k < 4; ++k)
              usageCalc = usageCalc && eco.city(3).stock[size_t(k)] == st0[size_t(k)] - uint32_t(std::llround(st0[size_t(k)] * f));
          }
          // Bob with a part-filled good at Passage (SEL_CITY 1)
          int ax = 0, az = 0, aw = 0, ad = 0;
          const bool area = srv->gameData().cityArea(1, ax, az, aw, ad) && aw > 0 && ad > 0;
          const inv::Item bgood{cargoBay, goodId, 0, 150, -1, 0, 0, 0};
          sess(sb).items = {bgood};
          sess(sb).player.account = 20000;
          const CityState& pc = srv->cityEconomy().city(1);
          EconomyTable tb;
          tb.city = 1;
          tb.low = pc.buy;
          tb.high = pc.sell;
          Player bp = srv->gameData().emptyPlayer(0);
          inv::apply(bp, sc, {bgood});
          Shop bshop(sc, bp);
          CityTrade sell;
          sell.kind = 1;
          sell.city = 1;
          sell.item = int16_t(goodId);
          sell.slot = int16_t(cargoBay);
          sell.fill = 150;
          sell.amount = 150;
          {
            ScopedEconomy e(tb);
            sell.price = bshop.bayValue(cargoBay);
            const auto bpart = bshop.bayParts(cargoBay, 1);
            for (int k = 0; k < 4; ++k) sell.parts[size_t(k)] = bpart[size_t(k)];
          }
          CityTrade buy;
          buy.city = 1;
          buy.item = int16_t(goodId);
          buy.slot = int16_t(cargoBay);
          buy.amount = gi ? gi->fillMax : 0;
          {
            ScopedEconomy e(tb);
            buy.price = gi ? buyPrice(*gi, false) : 0;
          }
          for (int k = 0; k < 4; ++k) buy.parts[size_t(k)] = gi ? gi->price[size_t(k)] : 0;
          const int rc = srv->refusedCityTrades(), done0 = srv->cityTrades();
          const auto stock0 = pc.stock;
          B.send(encode(sell), Delivery::Reliable);  // far from the city
          pump([&] { return srv->refusedCityTrades() == rc + 1; }, 2000);
          bs.flags = SubState::Teleported;
          bs.pos[0] = wrapWorld(float(ax + aw / 2));
          bs.pos[1] = 0;
          bs.pos[2] = wrapWorld(float(az + ad / 2));
          B.setOwnState(bs);
          pump([&] { return sess(sb).state.pos[0] == bs.pos[0] && sess(sb).state.pos[2] == bs.pos[2]; }, 2000);
          CityTrade f1 = sell, f2 = sell, f3 = sell, f4 = sell, f5 = sell, f6 = buy, f7 = buy;
          f1.price += 1;            // a better price than the city pays
          f2.parts[2] *= 2;         // more compound than the item holds
          f2.parts[2] += 1;
          f3.fill = -1;             // fuller than the server's copy
          f4.city = 2;              // another city than the one he is at
          f5.item = int16_t(sonarId);  // an artifact
          f6.price = 1;             // cheap
          f7.parts = {0, 0, 0, 0};  // takes nothing from the stocks
          for (const CityTrade* f : {&f1, &f2, &f3, &f4, &f5, &f6, &f7}) B.send(encode(*f), Delivery::Reliable);
          pump([&] { return srv->refusedCityTrades() == rc + 8; }, 2000);
          const bool tforged = srv->refusedCityTrades() == rc + 8 && srv->cityTrades() == done0 && pc.stock == stock0 &&
                               sess(sb).items.size() == 1;
          // A305: in the home city before the first position report of the session
          const int homeB = sess(sb).player.city;
          B.clearOwnState();
          pump([] { return false; }, 20);
          sess(sb).player.city = 1;
          sess(sb).hasState = false;
          B.send(encode(sell), Delivery::Reliable);
          pump([&] { return srv->cityTrades() == done0 + 1; }, 2000);
          sess(sb).player.city = homeB;
          sess(sb).hasState = true;
          B.setOwnState(bs);
          bool tsold = srv->cityTrades() == done0 + 1 && sess(sb).items.empty() &&
                       sess(sb).player.account == 20000 + sell.price && sell.price > 0;
          for (int k = 0; k < 4; ++k)
            tsold = tsold && pc.stock[size_t(k)] == stock0[size_t(k)] + uint32_t(sell.parts[size_t(k)]);
          B.send(encode(sell), Delivery::Reliable);  // sold already
          pump([&] { return srv->refusedCityTrades() == rc + 9; }, 2000);
          const auto stock1 = pc.stock;
          B.send(encode(buy), Delivery::Reliable);
          pump([&] { return srv->cityTrades() == done0 + 2; }, 2000);
          bool tbought = srv->cityTrades() == done0 + 2 && sess(sb).player.account == 20000 + sell.price - buy.price;
          for (int k = 0; k < 4; ++k)
            tbought = tbought && pc.stock[size_t(k)] == stock1[size_t(k)] - uint32_t(buy.parts[size_t(k)]);
          sess(sb).player.account = buy.price - 1;  // not enough credits
          B.send(encode(buy), Delivery::Reliable);
          pump([&] { return srv->refusedCityTrades() == rc + 10; }, 2000);
          const bool tpoor = srv->refusedCityTrades() == rc + 10 && srv->cityTrades() == done0 + 2;
          cityTradeNet = CK(tcodec) && CK(tparts) && CK(launcher != nullptr) && CK(area) && CK(tforged) && CK(tsold) &&
                         CK(tbought) && CK(tpoor) && CK(usageCount) && CK(usageCalc);
          {  // A275: plates / tanks only from the server's ship at their own damage; beacons keep their data and
             // bring the points of FUN_004f1320 from the server's copy; a destroyed SARAC leaves its beacon as a deposit
            const CatalogItem* plate = nullptr;
            int beaconId = -1;
            for (const CatalogItem& it : sc.items) {
              if (!plate && ShipSystems::armorFromItem(it).type >= 0 && ShipSystems::tankFromItem(it).kind < 0 &&
                  it.price != std::array<int, 4>{})
                plate = &it;
              if (beaconId < 0 && sarac::cargo::isBeacon(it)) beaconId = it.id;
            }
            bool platePhantom = false, plateWrong = false, plateSold = false;
            if (plate) {
              CityTrade ps;
              ps.kind = 1;
              ps.city = 1;
              ps.item = int16_t(plate->id);
              ps.slot = -1;
              ps.fill = -1;
              ps.amount = 0;
              {
                ScopedEconomy e(tb);
                ps.price = sellPrice(*plate, -1, 0);
              }
              const auto pp = sellParts(*plate, -1);
              for (int k = 0; k < 4; ++k) ps.parts[size_t(k)] = pp[size_t(k)];
              sess(sb).ship.clear();
              sess(sb).shipKnown = true;
              const int r1 = srv->refusedCityTrades(), d1 = srv->cityTrades(), acc1 = sess(sb).player.account;
              B.send(encode(ps), Delivery::Reliable);  // a plate the ship does not have
              platePhantom = pump([&] { return srv->refusedCityTrades() == r1 + 1; }, 2000) &&
                             sess(sb).player.account == acc1 && srv->cityTrades() == d1;
              const int dmg = std::max(1, ShipSystems::armorFromItem(*plate).max / 2);
              sess(sb).ship = {{1, 5, plate->id, dmg, 0, 0}};
              B.send(encode(ps), Delivery::Reliable);  // at the new value although it is damaged
              plateWrong = pump([&] { return srv->refusedCityTrades() == r1 + 2; }, 2000) && sess(sb).ship.size() == 1;
              CityTrade pd = ps;
              {
                ScopedEconomy e(tb);
                pd.price = sellPrice(*plate, -1, dmg);
              }
              B.send(encode(pd), Delivery::Reliable);
              plateSold = pump([&] { return srv->cityTrades() == d1 + 1; }, 2000) && sess(sb).ship.empty() &&
                          sess(sb).player.account == acc1 + pd.price && pd.price < ps.price;
            }
            // beacons: their data may not change (beaconsKept), the sale books event 3 with the rank of its points
            const inv::Item bcn{cargoBay, beaconId, 0, -1, -1, 300000, 0, 1};
            inv::Item bcnFake = bcn;
            bcnFake.damage = 3000000;
            const bool kept = inv::beaconsKept(sc, {bcn}, {}, {bcn}) && !inv::beaconsKept(sc, {bcn}, {}, {bcnFake}) &&
                              !inv::beaconsKept(sc, {}, {}, {bcn}) && inv::beaconsKept(sc, {}, {bcn}, {bcn});
            bool beaconSale = false;
            if (beaconId >= 0) {
              sess(sb).items = {bcn};
              Player bb = srv->gameData().emptyPlayer(0);
              inv::apply(bb, sc, {bcn});
              Shop bsh(sc, bb);
              CityTrade bs1;
              bs1.kind = 1;
              bs1.city = 1;
              bs1.item = int16_t(beaconId);
              bs1.slot = int16_t(cargoBay);
              bs1.fill = -1;
              bs1.ammo = -1;
              {
                ScopedEconomy e(tb);
                bs1.price = bsh.bayValue(cargoBay);
                const auto bpart = bsh.bayParts(cargoBay, 1);
                for (int k = 0; k < 4; ++k) bs1.parts[size_t(k)] = bpart[size_t(k)];
              }
              bs1.amount = 0;
              CityEconomy& we = srv->cityEconomy();
              for (int c = 1; c <= CityEconomy::kCities; ++c) we.city(c).war = {};
              const int bs0 = srv->beaconScores(), pts0 = sess(sb).player.score;
              const int want = srv->scoreTable().scoreByAction(3, srv->scoreTable().rankOf(300000));
              B.send(encode(sarac::net::ScoreEvent{3, false, uint16_t(srv->scoreTable().rankOf(300000))}),
                     Delivery::Reliable);  // the client's own 0x90 for it is refused
              B.send(encode(bs1), Delivery::Reliable);
              const int rcB = srv->refusedCityTrades();
              const bool booked = pump([&] { return srv->beaconScores() == bs0 + 1; }, 2000);
              const bool gone = sess(sb).items.empty();
              const bool pts = sess(sb).player.score == std::max(0, pts0 + want);
              beaconSale = CK(booked) && CK(gone) && CK(pts) && CK(srv->refusedCityTrades() == rcB);
            }
            // towing points (FUN_004bffc0): Bob tows Ada home to Passage - only with the server's tow pair, her rank, the
            // event of the war table, at her city, once per tow
            bool towPts = false;
            {
              Server::Session& ta = sess(sa);
              Server::Session& tb2 = sess(sb);
              // the pair is set by hand: the clients' reports (without the tow state) would end it - they rest here
              A.clearOwnState();
              B.clearOwnState();
              const int cityA = ta.player.city, rankA = ta.player.rank;
              ta.player.city = 1;
              ta.player.rank = 3;
              const int rs0 = srv->refusedScores(), ts0 = srv->towScores(), p0 = tb2.player.score;
              B.send(encode(sarac::net::ScoreEvent{0x1B, false, 3}), Delivery::Reliable);  // no tow pair
              pump([&] { return srv->refusedScores() == rs0 + 1; }, 2000);
              tb2.towing = sa;
              tb2.towScored = false;
              ta.towedBy = sb;
              B.send(encode(sarac::net::ScoreEvent{0x1B, false, 7}), Delivery::Reliable);  // not her rank
              B.send(encode(sarac::net::ScoreEvent{0x1C, false, 3}), Delivery::Reliable);  // no war with Passage
              pump([&] { return srv->refusedScores() == rs0 + 3; }, 2000);
              B.send(encode(sarac::net::ScoreEvent{0x1B, false, 3}), Delivery::Reliable);
              const bool ok1 = pump([&] { return srv->towScores() == ts0 + 1; }, 2000) &&
                               tb2.player.score == p0 + srv->scoreTable().scoreByAction(0x1B, 3);
              B.send(encode(sarac::net::ScoreEvent{0x1B, false, 3}), Delivery::Reliable);  // twice for one tow
              pump([&] { return srv->refusedScores() == rs0 + 4; }, 2000);
              towPts = CK(srv->refusedScores() == rs0 + 4) && CK(ok1) && CK(srv->towScores() == ts0 + 1);
              // A276: Bob docks into Passage with Ada in tow (0x01 exit code 3): her home -> 0x1D for her
              // (rank of her points, no war), she gets the city entry to follow, the pair ends. Forged: a city he is not
              // at; her own 0x1D refused
              const int rc0 = srv->refusedCityEntries(), ti0 = srv->towedIntoCity();
              ta.player.score = 100000;
              const int penalty = srv->scoreTable().scoreByAction(0x1D, srv->scoreTable().rankOf(100000));
              B.send(encode(sarac::net::CityEntered{0, 5}), Delivery::Reliable);  // not at Pirate city 5
              pump([&] { return srv->refusedCityEntries() == rc0 + 1; }, 2000);
              A.send(encode(sarac::net::ScoreEvent{0x1D, false, 0}), Delivery::Reliable);
              pump([&] { return srv->refusedScores() == rs0 + 5; }, 2000);
              const bool notYet = CK(ta.towedBy == sb) && CK(ta.player.score == 100000);
              const size_t ia = inbox[0].size();
              B.send(encode(sarac::net::CityEntered{0, 1}), Delivery::Reliable);
              pump([&] { return srv->towedIntoCity() == ti0 + 1; }, 2000);
              bool told = false;
              pump([&] {
                for (size_t i = ia; i < inbox[0].size(); ++i)
                  if (peekType(inbox[0][i]) == MsgType::CityEntered)
                    if (auto d = sarac::net::decodeCityEntered(inbox[0][i]); d && d->station == sb && d->city == 1) told = true;
                return told;
              }, 2000);
              const bool intoCity = CK(srv->towedIntoCity() == ti0 + 1) && CK(penalty < 0) &&
                                    CK(ta.player.score == 100000 + penalty) && CK(told) && CK(ta.towedBy == 0) &&
                                    CK(tb2.towing == 0) && CK(srv->refusedScores() == rs0 + 5);
              // the client side: towed by Bob -> into Passage once; another station's entry does nothing
              World tw(*vfs);
              tw.setTowedByForTest(7);
              tw.cityEnteredBy(8, 1);
              const bool other = tw.takeTowedIntoCity() == 0;
              tw.cityEnteredBy(7, 1);
              const bool follows = CK(other) && CK(tw.takeTowedIntoCity() == 1) && CK(tw.takeTowedIntoCity() == 0);
              std::printf("  towed in: refused %d, penalty %d, client %d\n", notYet, intoCity, follows);
              towPts = towPts && notYet && intoCity && follows;
              tb2.towing = 0;
              ta.towedBy = 0;
              ta.player.city = cityA;
              ta.player.rank = rankA;
              if (ta.hasState) A.setOwnState(ta.state);
              if (tb2.hasState) B.setOwnState(tb2.state);
            }
            cityTradeNet = cityTradeNet && CK(plate != nullptr) && CK(platePhantom) && CK(plateWrong) && CK(plateSold) &&
                           CK(beaconId >= 0) && CK(kept) && CK(beaconSale) && CK(towPts);
          }
          // A248: city missions - every running one at the login (the original server), priced with the
          // mission, sold goods count with the server's amount, the last sale ends it (0x74 to all)
          CityEconomy& ce = srv->cityEconomy();
          int running = 0, announced = 0;
          for (int c = 1; c <= CityEconomy::kMissionCities; ++c)
            for (const CityMissionState& ms : ce.city(c).missions)
              if (ms.ware != 0) {
                ++running;
                for (const auto& msg : inbox[1])
                  if (const auto d = peekType(msg) == MsgType::CityMission ? decodeCityMission(msg) : std::nullopt)
                    if (d->city == c && d->item == ms.ware && !d->done && d->price == ms.price) {
                      ++announced;
                      break;
                    }
              }
          const bool mlogin = running > 0 && announced == running;
          CityState& mc = ce.city(1);
          mc.missions[0] = {uint8_t(goodId), 400, 2000};
          const std::vector<sarac::CityMission> mset = {{1, goodId, 2000, 400}};
          auto missionSale = [&](int fill) {
            const inv::Item g{cargoBay, goodId, 0, fill, -1, 0, 0, 0};
            sess(sb).items = {g};
            Player mp = srv->gameData().emptyPlayer(0);
            inv::apply(mp, sc, {g});
            Shop ms(sc, mp);
            CityTrade t = sell;
            t.fill = fill;
            t.amount = fill < 0 ? (gi ? gi->fillMax : 0) : fill;
            ScopedEconomy e(tb);
            ScopedMissions m(mset);
            t.price = ms.bayValue(cargoBay);
            const auto pp = ms.bayParts(cargoBay, 1);
            for (int k = 0; k < 4; ++k) t.parts[size_t(k)] = pp[size_t(k)];
            return t;
          };
          const int rm = srv->refusedCityTrades(), dm = srv->cityTrades();
          const int pts0 = sess(sb).player.score;  // mission goods bring their amount as points (0x1A)
          CityTrade m1 = missionSale(150), mf = m1;
          mf.price = m1.price + 500;  // a better mission price than the city pays
          B.send(encode(mf), Delivery::Reliable);
          pump([&] { return srv->refusedCityTrades() == rm + 1; }, 2000);
          B.send(encode(m1), Delivery::Reliable);
          pump([&] { return srv->cityTrades() == dm + 1; }, 2000);
          const bool mpart = srv->refusedCityTrades() == rm + 1 && srv->cityTrades() == dm + 1 &&
                             m1.price == 2000 * 150 / 100 && mc.missions[0].rest == 250 && mc.missions[0].ware == goodId;
          const size_t in0 = inbox[1].size();
          CityTrade m2 = missionSale(300);
          B.send(encode(m2), Delivery::Reliable);
          auto doneSeen = [&] {
            for (size_t i = in0; i < inbox[1].size(); ++i)
              if (peekType(inbox[1][i]) == MsgType::CityMission)
                if (const auto d = decodeCityMission(inbox[1][i]); d && d->done && d->city == 1 && d->item == goodId)
                  return true;
            return false;
          };
          pump(doneSeen, 2000);
          const bool mdone = srv->cityTrades() == dm + 2 && doneSeen() && mc.missions[0].ware == 0 &&
                             mc.ended[0].ware == goodId && mc.ended[0].price == 2000;
          // the client may still sell at the ended mission's price until the next check; without one it is refused
          CityTrade m3 = missionSale(100);
          B.send(encode(m3), Delivery::Reliable);
          pump([&] { return srv->cityTrades() == dm + 3; }, 2000);
          mc.ended = {};
          CityTrade m4 = missionSale(100);
          B.send(encode(m4), Delivery::Reliable);
          pump([&] { return srv->refusedCityTrades() == rm + 2; }, 2000);
          const bool mended = srv->cityTrades() == dm + 3 && srv->refusedCityTrades() == rm + 2 &&
                              sess(sb).player.score == pts0 + 150 + 300 + 100;
          std::printf("  city missions: %d running, %d at login, part %d, done %d, after %d\n", running,
                      announced, mpart, mdone, mended);
          cityMissionNet = CK(mlogin) && CK(goodId > 0 && goodId < 256) && CK(mpart) && CK(mdone) && CK(mended);
          // A249: salary - the server pays only the hours at sea it counted itself (rank from its score)
          Server::Session& bob = sess(sb);
          bob.player.city = 1;
          bob.player.score = 0;
          const int rs = srv->refusedSalary();
          const int64_t ms0 = bob.salaryMs;
          bs.flags = 0;
          bs.pos[0] += 100;
          B.setOwnState(bs);
          const int64_t v0 = bob.stateVersion;
          pump([&] { return bob.stateVersion > v0; }, 3000);
          const bool counted = bob.salaryMs > ms0 && bob.salaryMs <= ms0 + 5000;
          bob.salaryMs = 0;
          B.send(encode(SalaryRequest{1}), Delivery::Reliable);  // no hour at sea
          pump([&] { return srv->refusedSalary() == rs + 1; }, 2000);
          bob.salaryMs = 2 * 3600000LL + 5;
          B.send(encode(SalaryRequest{3}), Delivery::Reliable);  // more than he was at sea
          pump([&] { return srv->refusedSalary() == rs + 2; }, 2000);
          const int acc0 = bob.player.account;
          const size_t in1 = inbox[1].size();
          B.send(encode(SalaryRequest{2}), Delivery::Reliable);
          auto salaryMsg = [&]() -> std::optional<Money> {
            for (size_t i = in1; i < inbox[1].size(); ++i)
              if (peekType(inbox[1][i]) == MsgType::Money) return decodeMoney(inbox[1][i]);
            return std::nullopt;
          };
          pump([&] { return salaryMsg().has_value(); }, 2000);
          const int wage = srv->scoreTable().rank(0).salary();
          const auto sm = salaryMsg();
          const bool paid = sm && sm->source == 0x25 && sm->kind == 5 && sm->amount == 2 * wage && wage == 5000 &&
                            bob.player.account == acc0 + 2 * wage && bob.salaryMs < 3600000 &&
                            srv->refusedSalary() == rs + 2;
          std::printf("  salary: counted %d, refused %d, paid %d (%d), offline %d\n", counted,
                      srv->refusedSalary() - rs, paid, sm ? sm->amount : -1, offline);
          salaryNet = CK(counted) && CK(paid) && CK(offline);
          // A250: points events of the client - the server takes only those that cost points
          bob.player.score = 60000;
          bob.player.rank = 0;  // the server's rank is set anew with the next event
          const int rq0 = srv->refusedScores();
          for (const ScoreEvent& e : {ScoreEvent{5, false, 0}, ScoreEvent{0, false, 3}, ScoreEvent{0x1A, false, 500},
                                      ScoreEvent{0x1B, false, 4}})
            B.send(encode(e), Delivery::Reliable);
          pump([&] { return srv->refusedScores() == rq0 + 4; }, 2000);
          const bool srefused = srv->refusedScores() == rq0 + 4 && bob.player.score == 60000;
          // A276: the penalties the server computes itself (Maat 7, transport 0x15, unit 0xE, towed home
          // 0x1D) are refused from the client as well - no double penalty, no self-chosen expulsion
          for (const ScoreEvent& e : {ScoreEvent{7, false, 0}, ScoreEvent{0x15, false, 0}, ScoreEvent{7, true, 0},
                                      ScoreEvent{0xE, false, 0}, ScoreEvent{0x1D, false, 0}, ScoreEvent{0x1E, false, 0}})
            B.send(encode(e), Delivery::Reliable);
          pump([&] { return srv->refusedScores() == rq0 + 10; }, 2000);
          const bool spenalty = srv->refusedScores() == rq0 + 10 && bob.player.score == 60000 && bob.player.city == 1;
          // the state of an expulsion from Passage for the tests below (formerly reached through the client's event 7)
          bob.player.city = 0;
          bob.player.lastCity = 1;
          bob.player.cityFlags |= 1;
          bob.player.score = 0;
          // A276: the expulsion (the original server) for every home 1..6 like the original, none without
          PlayerRecord pr;
          pr.city = 5;
          const bool pirate = expelFromHome(pr) && pr.city == 0 && pr.lastCity == 5 && pr.cityFlags == 0x10;
          pr.city = 6;
          const bool pirate6 = expelFromHome(pr) && pr.city == 0 && pr.lastCity == 6 && pr.cityFlags == 0x30;
          const bool homeless = !expelFromHome(pr) && pr.cityFlags == 0x30 && pr.lastCity == 6;
          const bool sexpel = CK(pirate) && CK(pirate6) && CK(homeless);
          std::printf("  points: refused %d, penalties refused %d, mission ware %d\n", srefused, spenalty,
                      bob.player.score);
          scoreNet = CK(srefused) && CK(spenalty) && CK(sexpel);
          // A251: refineries - every refinery at the login, control units only with the server's rules,
          // its inventory and the beam's reach, hits only after a shot and within the limits; a lost level 1 frees it
          {
            const auto& rb = srv->refineries();
            auto states = [&](size_t k, size_t from = 0) {
              std::vector<RefineryState> v;
              for (size_t i = from; i < inbox[k].size(); ++i)
                if (peekType(inbox[k][i]) == MsgType::RefineryState) v.push_back(*decodeRefineryState(inbox[k][i]));
              return v;
            };
            auto refusedBox = [&](size_t from) {
              for (size_t i = from; i < inbox[1].size(); ++i)
                if (peekType(inbox[1][i]) == MsgType::RefineryBox && decodeRefineryBox(inbox[1][i])->refused) return true;
              return false;
            };
            const bool rlogin = rb.count() > 0 && int(states(1).size()) >= rb.count();
            int k = -1;
            for (int j = 0; j < int(rb.refinery(0).places.size()) && k < 0; ++j)
              if (!rb.refinery(0).places[size_t(j)].torpedo && rb.refinery(0).places[size_t(j)].level == 0) k = j;
            int box1 = -1;
            for (const CatalogItem& ci : srv->gameData().catalog().items)
              if (ci.keyword == "REFINERY_BOX_1") box1 = ci.id;
            const int rr0 = srv->refusedRefinery();
            size_t mark = inbox[1].size();
            B.send(encode(RefineryBox{0, uint8_t(k), 1, 1, false}), Delivery::Reliable);  // arrival without launch
            pump([&] { return refusedBox(mark); }, 2000);
            const bool noLaunch = refusedBox(mark);
            mark = inbox[1].size();
            B.send(encode(RefineryBox{0, uint8_t(k), 1, 0, false}), Delivery::Reliable);  // far away (at the city)
            pump([&] { return refusedBox(mark); }, 2000);
            const bool far = refusedBox(mark);
            const RefineryPlace& pl = rb.refinery(0).places[size_t(k)];
            bs.flags = SubState::Teleported;
            bs.pos[0] = wrapWorld(float(pl.x));
            bs.pos[1] = 0;
            bs.pos[2] = wrapWorld(float(pl.z));
            B.setOwnState(bs);
            pump([&] { return bob.state.pos[0] == bs.pos[0] && bob.state.pos[2] == bs.pos[2]; }, 2000);
            mark = inbox[1].size();
            B.send(encode(RefineryBox{0, uint8_t(k), 1, 0, false}), Delivery::Reliable);  // no unit in the inventory
            pump([&] { return refusedBox(mark); }, 2000);
            const bool noItem = refusedBox(mark);
            inv::Item unit;
            unit.id = box1;
            unit.damage = 20000;
            bob.items.push_back(unit);
            mark = inbox[1].size();
            B.send(encode(RefineryBox{0, uint8_t(k), 2, 0, false}), Delivery::Reliable);  // level 2 first (602)
            pump([&] { return refusedBox(mark); }, 2000);
            const bool order = refusedBox(mark);
            // A251: a moving SARAC cannot launch (text 140 "Du musst anhalten")
            bs.flags = 0;
            bs.vel[0] = 1000;
            B.setOwnState(bs);
            pump([&] { return bob.state.vel[0] == 1000; }, 2000);
            mark = inbox[1].size();
            B.send(encode(RefineryBox{0, uint8_t(k), 1, 0, false}), Delivery::Reliable);  // launch while moving
            pump([&] { return refusedBox(mark); }, 2000);
            const bool moving = CK(refusedBox(mark)) && CK(bob.boxFlights.empty());
            bs.vel[0] = 0;
            B.setOwnState(bs);
            pump([&] { return bob.state.vel[0] == 0; }, 2000);
            B.send(encode(RefineryBox{0, uint8_t(k), 1, 0, false}), Delivery::Reliable);  // launch
            pump([&] { return bob.boxFlights.size() == 1; }, 2000);
            const bool launched = bob.boxFlights.size() == 1 && bob.items.size() + 0 == size_t(std::count_if(
                bob.items.begin(), bob.items.end(), [&](const inv::Item& i) { return i.id != box1; }));
            const size_t ma = inbox[0].size(), mb = inbox[1].size();
            // A276: points of the units come from the server (0xB at the setter, Level1 = 10000)
            const int lv1Set = srv->scoreTable().scoreByAction(0xB, 0), lv1Lost = srv->scoreTable().scoreByAction(0xD, 0);
            const int score0 = bob.player.score, rsc0 = srv->refineryScores();
            B.send(encode(RefineryBox{0, uint8_t(k), 1, 1, false}), Delivery::Reliable);  // arrival
            pump([&] { return !states(0, ma).empty() && !states(1, mb).empty(); }, 2000);
            const auto sa0 = states(0, ma), sb0 = states(1, mb);
            pump([&] { return srv->refineryScores() == rsc0 + 1; }, 2000);
            const bool setPts = CK(lv1Set == 10000) && CK(bob.player.score == score0 + lv1Set);
            // forged unit events: refused, the score stays
            const int rq1 = srv->refusedScores();
            for (const ScoreEvent& e : {ScoreEvent{0xB, false, 0}, ScoreEvent{0xC, false, 4}, ScoreEvent{0xD, false, 1},
                                        ScoreEvent{0xE, false, 0}})
              B.send(encode(e), Delivery::Reliable);
            pump([&] { return srv->refusedScores() == rq1 + 4; }, 2000);
            const bool forgedUnit = CK(srv->refusedScores() == rq1 + 4) && CK(bob.player.score == score0 + lv1Set);
            const bool claimed = !sa0.empty() && !sb0.empty() && sb0.back().owner == 1 && sa0.back().owner == 2 &&
                                 sa0.back().name == "Bob" && sb0.back().places[size_t(k)].level == 1 &&
                                 sb0.back().places[size_t(k)].damage == 20000 && rb.owner(0).player == bob.player.index &&
                                 bob.player.refineryCount == 1;
            // a restart: a second server on the same database loads owner and unit (the original server)
            bool restart = false;
            {
              Config c2 = cfg;
              auto t2 = createTransport();
              std::unique_ptr<Server> s2;
              for (int j = 1; j < 16 && !restart; ++j) {
                c2.port = uint16_t(cfg.port + 600 * 16 + j);
                s2 = std::make_unique<Server>(c2, *db, *t2);
                restart = s2->start(1000100, nullptr);
              }
              restart = restart && s2->refineries().owner(0) == rb.owner(0) &&
                        s2->refineries().refinery(0).places[size_t(k)].level == 1 &&
                        s2->refineries().refinery(0).places[size_t(k)].damage == 20000 &&
                        s2->refineries().refinery(0).places[size_t(k)].placedS == 1000000;
              s2.reset();
            }
            // hits: no shot, too strong, then three hits of 100 (the third destroys level 1 and frees the refinery)
            bob.lastShotMs = now - 61000;
            B.send(encode(RefineryDamage{0, uint8_t(k), 100}), Delivery::Reliable);
            pump([&] { return srv->refusedRefinery() == rr0 + 5; }, 2000);
            bob.lastShotMs = now;
            B.send(encode(RefineryDamage{0, uint8_t(k), 131}), Delivery::Reliable);
            pump([&] { return srv->refusedRefinery() == rr0 + 6; }, 2000);
            const bool hitRefused = srv->refusedRefinery() == rr0 + 6;
            for (int h = 0; h < 3; ++h) B.send(encode(RefineryDamage{0, uint8_t(k), 100}), Delivery::Reliable);
            pump([&] { const auto v = states(0, ma); return !v.empty() && v.back().owner == 0; }, 2000);
            const auto sa1 = states(0, ma);
            const bool freed = rb.owner(0).player == 0 && rb.refinery(0).places[size_t(k)].level == 0 &&
                               bob.player.refineryCount == 0 && !sa1.empty() && sa1.back().owner == 0;
            // own refinery destroyed while homeless (city 0 after the expulsion above): FUN_004c3ce0(0, 1) -> 0xD
            pump([&] { return srv->refineryScores() == rsc0 + 2; }, 2000);
            const bool lostPts = CK(bob.player.city == 0) && CK(srv->refineryScores() == rsc0 + 2) &&
                                 CK(bob.player.score == score0 + lv1Set + lv1Lost);
            refineryScoreNet = setPts && forgedUnit && lostPts;
            std::printf("  refinery: login %d, no launch %d, far %d, no unit %d, order %d, set %d, "
                        "hit refused %d, free %d, refused %d\n", rlogin, noLaunch, far, noItem, order,
                        claimed, hitRefused, freed, srv->refusedRefinery() - rr0);
            // war by supremacy - Bob (Passage) takes five refineries: with the fourth (half of the active ones
            // and more than 3) Passage is at war with Gabriel, Janus and Demeter (0x26 to all); losing one of five
            // leaves four: cease-fire (the original's test after the loss, A203)
            bob.player.city = 1;
            auto warsOf = [&](size_t who, size_t from) {
              std::vector<WarFlags> v;
              for (size_t i = from; i < inbox[who].size(); ++i)
                if (peekType(inbox[who][i]) == MsgType::WarFlags) v.push_back(*decodeWarFlags(inbox[who][i]));
              return v;
            };
            const bool warLogin = !warsOf(0, 0).empty() && !warsOf(1, 0).empty();
            auto claim = [&](int r) {
              int kk = -1;
              for (int j = 0; j < int(rb.refinery(r).places.size()) && kk < 0; ++j)
                if (!rb.refinery(r).places[size_t(j)].torpedo && rb.refinery(r).places[size_t(j)].level == 0) kk = j;
              if (kk < 0) return -1;
              const RefineryPlace& q = rb.refinery(r).places[size_t(kk)];
              bs.flags = SubState::Teleported;
              bs.pos[0] = wrapWorld(float(q.x));
              bs.pos[2] = wrapWorld(float(q.z));
              B.setOwnState(bs);
              pump([&] { return bob.state.pos[0] == bs.pos[0] && bob.state.pos[2] == bs.pos[2]; }, 2000);
              inv::Item u;
              u.id = box1;
              bob.items.push_back(u);
              B.send(encode(RefineryBox{uint8_t(r), uint8_t(kk), 1, 0, false}), Delivery::Reliable);
              B.send(encode(RefineryBox{uint8_t(r), uint8_t(kk), 1, 1, false}), Delivery::Reliable);
              pump([&] { return rb.owner(r).player == bob.player.index; }, 2000);
              return rb.owner(r).player == bob.player.index ? kk : -1;
            };
            std::vector<int> owned;
            size_t w3 = 0;
            bool noWarYet = true;
            for (int r = 1; r <= 5; ++r) {
              if (r == 4) w3 = inbox[0].size();
              owned.push_back(claim(r));
              if (r == 3) noWarYet = !srv->cityEconomy().city(1).war[1];
            }
            pump([&] { return !warsOf(0, w3).empty(); }, 2000);
            const auto wa = warsOf(0, w3);
            const bool atWar = std::count(owned.begin(), owned.end(), -1) == 0 && noWarYet && !wa.empty() &&
                               wa.front().war[0][1] && wa.front().war[0][2] && wa.front().war[0][3] && wa.front().war[1][0] &&
                               !wa.front().war[0][4] && !wa.front().war[1][2] && srv->cityEconomy().city(3).war[0];
            const size_t w5 = inbox[0].size();
            const RefineryPlace& lp = rb.refinery(5).places[size_t(owned.back())];
            bs.flags = SubState::Teleported;
            bs.pos[0] = wrapWorld(float(lp.x));
            bs.pos[2] = wrapWorld(float(lp.z));
            B.setOwnState(bs);
            pump([&] { return bob.state.pos[0] == bs.pos[0]; }, 2000);
            bob.player.score = 100000;
            const int rsc5 = srv->refineryScores();
            bob.lastShotMs = now;
            for (int h = 0; h < 3; ++h) B.send(encode(RefineryDamage{5, uint8_t(owned.back()), 100}), Delivery::Reliable);
            pump([&] { const auto v = warsOf(0, w5); return !v.empty() && !v.back().war[0][1]; }, 2000);
            const auto wp = warsOf(0, w5);
            const bool ceaseFire = rb.owner(5).player == 0 && !wp.empty() && !wp.back().war[0][1] && !wp.back().war[2][0] &&
                                   !srv->cityEconomy().city(1).war[3];
            // own refinery of the home city 1 destroyed by himself: 0xE (-Level1[3]) and no expulsion
            pump([&] { return srv->refineryScores() == rsc5 + 1; }, 2000);
            const bool ownLoss = CK(srv->refineryScores() == rsc5 + 1) &&
                                 CK(bob.player.score == 100000 + srv->scoreTable().scoreByAction(0xE, 0)) &&
                                 CK(srv->scoreTable().scoreByAction(0xE, 0) == -20000) && CK(bob.player.city == 1);
            refineryScoreNet = refineryScoreNet && ownLoss;
            std::printf("  refinery points: set %d, forged %d, lost %d, own %d\n", setPts, forgedUnit,
                        lostPts, ownLoss);
            std::printf("  supremacy: login %d, war %d, ceasefire %d\n", warLogin, atWar, ceaseFire);
            // A254: torpedo towers (0x55..0x5A), repairs (0x64..0x67) and the alarm (0x8E) on Bob's
            // refinery 1 - foreign launch, no device, arrival without launch, foreign / undamaged repair are refused
            bool towers = false;
            {
              Server::Session& ada = sess(sa);
              int tk = -1;
              for (int j = 0; j < int(rb.refinery(1).places.size()) && tk < 0; ++j)
                if (rb.refinery(1).places[size_t(j)].torpedo) tk = j;
              int towerId = -1;
              for (const CatalogItem& ci : srv->gameData().catalog().items)
                if (ci.keyword == "WEAPON_TORPEDO_TOWER") towerId = ci.id;
              const RefineryPlace& tp = rb.refinery(1).places[size_t(tk)];
              auto goTo = [&](Client& c, SubState& st, Server::Session& who) {
                st.flags = SubState::Teleported;
                st.pos[0] = wrapWorld(float(tp.x));
                st.pos[2] = wrapWorld(float(tp.z));
                c.setOwnState(st);
                pump([&] { return who.state.pos[0] == st.pos[0] && who.state.pos[2] == st.pos[2]; }, 2000);
              };
              auto alarms = [&](size_t who, size_t from) {
                int n = 0;
                for (size_t i = from; i < inbox[who].size(); ++i) n += peekType(inbox[who][i]) == MsgType::RefineryAlarm;
                return n;
              };
              auto repairs = [&](size_t who, size_t from) {
                std::vector<RefineryRepair> v;
                for (size_t i = from; i < inbox[who].size(); ++i)
                  if (peekType(inbox[who][i]) == MsgType::RefineryRepair) v.push_back(*decodeRefineryRepair(inbox[who][i]));
                return v;
              };
              const int rt = srv->refusedRefinery();
              SubState as;
              goTo(A, as, ada);
              goTo(B, bs, bob);
              inv::Item t;
              t.id = towerId;
              t.damage = 30 * 10000;
              ada.items.push_back(t);
              A.send(encode(RefineryBox{1, uint8_t(tk), 1, 0, false}), Delivery::Reliable);  // not her refinery
              B.send(encode(RefineryBox{1, uint8_t(tk), 1, 0, false}), Delivery::Reliable);  // no tower device
              B.send(encode(RefineryBox{1, uint8_t(tk), 1, 1, false}), Delivery::Reliable);  // arrival without launch
              pump([&] { return srv->refusedRefinery() == rt + 3; }, 2000);
              auto towersIn = [&](const inv::Items& v) {
                return std::count_if(v.begin(), v.end(), [&](const inv::Item& i) { return i.id == towerId; });
              };
              const bool adaKept = towersIn(ada.items) == 1;
              std::erase_if(ada.items, [&](const inv::Item& i) { return i.id == towerId; });
              bob.items.push_back(t);
              B.send(encode(RefineryBox{1, uint8_t(tk), 1, 0, false}), Delivery::Reliable);
              B.send(encode(RefineryBox{1, uint8_t(tk), 1, 1, false}), Delivery::Reliable);
              pump([&] { return tp.level == 1; }, 2000);
              const bool placed = tp.level == 1 && tp.damage == 30 * 10000 && towersIn(bob.items) == 0 &&
                                  srv->refusedRefinery() == rt + 3;
              // Ada hits the tower: 30 + 100 = 130 < 150; one alarm (Bob's home city), the second hit within 110 s none
              const size_t al = inbox[0].size();
              ada.lastShotMs = now;
              A.send(encode(RefineryDamage{1, uint8_t(tk), 100}), Delivery::Reliable);
              pump([&] { return tp.damage == 130 * 10000 && alarms(0, al) == 1; }, 2000);
              const bool hitT = tp.level == 1 && tp.damage == 130 * 10000 && alarms(0, al) == 1;
              // repair: Ada refused, Bob pays towerRepairPrice with the device's rate
              int rate = 0;
              for (const CatalogItem& ci : srv->gameData().catalog().items)
                if (ci.keyword == "WEAPON_TORPEDO_TOWER") rate = ci.numbers.empty() ? 0 : ci.numbers[0];
              const int price = towerRepairPrice(tp, rate);
              bob.player.account = price + 7;
              const size_t ra = inbox[0].size(), rbx = inbox[1].size();
              A.send(encode(RefineryRepair{1, uint8_t(tk), 0}), Delivery::Reliable);
              B.send(encode(RefineryRepair{1, uint8_t(tk), 0}), Delivery::Reliable);
              B.send(encode(RefineryRepair{1, uint8_t(tk), 0}), Delivery::Reliable);  // undamaged now
              pump([&] { return repairs(0, ra).size() == 1 && repairs(1, rbx).size() == 2; }, 2000);
              const auto rpa = repairs(0, ra), rpb = repairs(1, rbx);
              const bool repaired = price > 0 && rpa.size() == 1 && rpa[0].kind == 2 && rpb.size() == 2 && rpb[0].kind == 1 &&
                                    rpb[1].kind == 2 && tp.damage == 0 && bob.player.account == 7 &&
                                    srv->refusedRefinery() == rt + 5;
              // A259: a manual mine of Ada goes off 500 cm above the tower's ground - the server deals the blast
              // itself (0xA1, mineBlast: full 30 points within 4000 cm)
              const int mh0 = srv->refineryMineHits();
              as.pos[1] = int32_t(gd.groundHeight(float(tp.x), float(tp.z))) + 500;
              as.flags = SubState::Teleported;
              pump([&] {
                A.setOwnState(as);
                return ada.state.pos[1] == as.pos[1];
              }, 3000);
              A.send(encode(MineLay{0, {as.pos[0], as.pos[1], as.pos[2]}, 0, 0, 30, MineManual}), Delivery::Reliable);
              pump([&] { return !srv->mines().mines().empty(); }, 2000);
              A.send(encodeMineIgnite(), Delivery::Reliable);
              pump([&] { return srv->refineryMineHits() > mh0; }, 3000);
              // (units of the refinery near the tower take their share as well)
              const bool mineT = srv->refineryMineHits() > mh0 && tp.level == 1 && tp.damage == 30 * 10000;
              // destroyed: 30 + 100 + 100 >= 150, no second alarm
              ada.lastShotMs = now + 1;
              A.send(encode(RefineryDamage{1, uint8_t(tk), 100}), Delivery::Reliable);
              A.send(encode(RefineryDamage{1, uint8_t(tk), 100}), Delivery::Reliable);
              pump([&] { return tp.level == 0; }, 2000);
              const bool destroyedT = tp.level == 0 && tp.damage == 0 && alarms(0, al) == 1;
              std::printf("  towers: foreign %d, set %d, hit %d, repair %d (price %d), mine %d, destroyed %d\n", adaKept,
                          placed, hitT, repaired, price, mineT, destroyedT);
              towers = CK(tk >= 0) && CK(towerId >= 0) && CK(adaKept) && CK(placed) && CK(hitT) && CK(repaired) && CK(mineT) &&
                       CK(destroyedT);
            }
            // A256: stock and customers on Bob's refinery 3 (level 1 active after 10 s) - a sale without
            // docking, a visit at a free refinery, a sale beyond the refinery account, Ada's regulators, Bob's put from
            // afar, Ada's put and Ada's stock request are refused; the server repeats the actions on its cargo copy
            bool stockNet = false;
            {
              netWall = 1000030;
              Server::Session& ada = sess(sa);
              const int rs0 = srv->refusedRefinery();
              int veg = -1;
              for (const auto& it : cat.items)
                if (veg < 0 && it.refill == Refill::Goods && goodsTypeCode(it) == 4 && it.fillMax > 0 && !it.noData) veg = it.id;
              const CatalogItem* vi = cat.find(veg);
              auto bayFor = [&](int cls, int skip) {
                for (int b = 0; b < int(gd.emptyPlayer(cls).cargo.size()); ++b)
                  if (b != skip && gd.validCargo(cls, {inv::Item{b, veg, 0, vi ? vi->fillMax : 0, -1, 0, 0, 0}})) return b;
                return -1;
              };
              const int bayA = vi ? bayFor(ada.player.saracType, -1) : -1, bayB = vi ? bayFor(bob.player.saracType, -1) : -1;
              const int fill = vi ? vi->fillMax : 0;
              const inv::Items adaItems0 = ada.items;  // restored below (the logout test checks her inventory)
              const int adaAccount0 = ada.player.account;
              ada.items = {inv::Item{bayA, veg, 0, fill, -1, 0, 0, 0}};
              ada.player.account = 1000;
              auto infos = [&](size_t from) {
                std::vector<RefinerySellInfo> v;
                for (size_t i = from; i < inbox[0].size(); ++i)
                  if (peekType(inbox[0][i]) == MsgType::RefinerySellInfo) v.push_back(*decodeRefinerySellInfo(inbox[0][i]));
                return v;
              };
              auto stocks = [&](size_t who, size_t from) {
                std::vector<RefineryStock> v;
                for (size_t i = from; i < inbox[who].size(); ++i)
                  if (peekType(inbox[who][i]) == MsgType::RefineryStock) v.push_back(*decodeRefineryStock(inbox[who][i]));
                return v;
              };
              const Refinery& rf3 = rb.refinery(3);
              A.send(encode(RefineryGoods{3, 3, uint8_t(bayA), 0, 0, -1}), Delivery::Reliable);  // not docked
              A.send(encode(RefineryVisit{0, 1}), Delivery::Reliable);  // refinery 0 is free again
              pump([&] { return srv->refusedRefinery() == rs0 + 2; }, 2000);
              SubState c3;
              c3.flags = SubState::Teleported;
              c3.pos[0] = wrapWorld(float(rf3.x));
              c3.pos[2] = wrapWorld(float(rf3.z));
              A.setOwnState(c3);
              B.setOwnState(c3);
              pump([&] { return ada.state.pos[0] == c3.pos[0] && bob.state.pos[0] == c3.pos[0] && ada.state.pos[2] == c3.pos[2]; }, 2000);
              size_t ia = inbox[0].size();
              A.send(encode(RefineryVisit{3, 1}), Delivery::Reliable);
              pump([&] { return !infos(ia).empty(); }, 2000);
              const auto in1 = infos(ia);
              const bool docked = ada.visiting == 3 && !in1.empty() && in1.back().cityOwned == 0 && rf3.activeLevel(netWall) >= 1;
              const int64_t acc0 = rb.owner(3).account;
              if (acc0 == 0) {  // the refinery account cannot pay: refused (-2)
                A.send(encode(RefineryGoods{3, 3, uint8_t(bayA), 0, 0, -1}), Delivery::Reliable);
                pump([&] { return srv->refusedRefinery() == rs0 + 3; }, 2000);
              }
              const bool noMoney = acc0 != 0 || srv->refusedRefinery() == rs0 + 3;
              bob.player.account = 100000;
              B.send(encode(RefineryAccount{3, 0, 50000}), Delivery::Reliable);
              B.send(encode(RefineryRegulators{3, {10, 20, 30, 40}}), Delivery::Reliable);
              A.send(encode(RefineryRegulators{3, {-100, -100, -100, -100}}), Delivery::Reliable);  // not hers
              pump([&] { return srv->refusedRefinery() == rs0 + 4 && rb.owner(3).regulators[0] == 10; }, 2000);
              const int64_t acc1 = rb.owner(3).account;
              ia = inbox[0].size();
              size_t ib = inbox[1].size();
              A.send(encode(RefineryGoods{3, 3, uint8_t(bayA), 0, 0, -1}), Delivery::Reliable);
              pump([&] { return ada.items.empty() && !stocks(1, ib).empty() && !infos(ia).empty() && infos(ia).back().total; }, 2000);
              const int price = vi ? [&] {  // A279: with Ada's price table and missions
                ScopedEconomy e(srv->clientPrices(ada));
                ScopedMissions ms(srv->clientMissions(ada));
                return int(long(sellPrice(*vi, fill)) * 110 * 0.01);
              }() : -1;
              const auto in2 = infos(ia);
              const bool sold = ada.items.empty() && ada.player.account == 1000 + price && rb.owner(3).account == acc1 - price &&
                                rb.stockOf(3).totalUnits() == fill / 2 && !in2.empty() && in2.back().total == fill / 2 &&
                                in2.back().regulators[0] == 10 && !stocks(1, ib).empty() && stocks(1, ib).back().total == fill / 2;
              // Bob puts from his cargo at the refinery (from afar refused), Ada may not put into his
              bob.items = {inv::Item{bayB, veg, 0, fill, -1, 0, 0, 0}};
              SubState far = c3;
              far.pos[0] = wrapWorld(float(rf3.x) + 60000.0f);
              B.setOwnState(far);
              pump([&] { return bob.state.pos[0] == far.pos[0]; }, 2000);
              B.send(encode(RefineryGoods{3, 0, uint8_t(bayB), 0, 0, -1}), Delivery::Reliable);
              A.send(encode(RefineryGoods{3, 0, uint8_t(bayA), 0, 0, -1}), Delivery::Reliable);
              pump([&] { return srv->refusedRefinery() == rs0 + 6; }, 2000);
              B.setOwnState(c3);
              pump([&] { return bob.state.pos[0] == c3.pos[0]; }, 2000);
              ib = inbox[1].size();
              B.send(encode(RefineryGoods{3, 0, uint8_t(bayB), 0, 0, -1}), Delivery::Reliable);
              pump([&] { return bob.items.empty() && !stocks(1, ib).empty(); }, 2000);
              const bool put = bob.items.empty() && rb.stockOf(3).totalUnits() == fill && stocks(1, ib).back().total == fill;
              // get: a packed container of the stock at an empty field
              B.send(encode(RefineryGoods{3, 1, 0, 0, uint16_t(veg), int16_t(bayB)}), Delivery::Reliable);
              pump([&] { return !bob.items.empty(); }, 2000);
              const bool got = bob.items.size() == 1 && bob.items[0].id == veg && bob.items[0].packed == 1 &&
                               rb.stockOf(3).totalUnits() == fill - std::min(fill, vi ? vi->fillMax : 0);
              // stock request: Ada refused, Bob answered
              RefineryStock q;
              q.refinery = 3;
              q.request = true;
              ib = inbox[1].size();
              A.send(encode(q), Delivery::Reliable);
              B.send(encode(q), Delivery::Reliable);
              pump([&] { return srv->refusedRefinery() == rs0 + 7 && !stocks(1, ib).empty(); }, 2000);
              const bool asked = srv->refusedRefinery() == rs0 + 7 && !stocks(1, ib).empty() && stocks(1, ib).back().regulators[3] == 40;
              A.send(encode(RefineryVisit{3, 0}), Delivery::Reliable);
              pump([&] { return ada.visiting == -1; }, 2000);
              std::printf("  store: docked %d, account %d, sale %d (price %d), put %d, take %d, stock %d, "
                          "refused %d\n", docked, noMoney, sold, price, put, got, asked, srv->refusedRefinery() - rs0);
              stockNet = CK(veg >= 0) && CK(bayA >= 0) && CK(bayB >= 0) && CK(docked) && CK(noMoney) && CK(sold) && CK(put) &&
                         CK(got) && CK(asked) && CK(ada.visiting == -1);
              // A257: the factory - Ada's queue, a goods container as order, an upgrade without licence,
              // Ada's automatic production, Ada producing, taking from an empty store, buying without docking and
              // giving back a licence are refused; Bob's order is produced from the stock, a piece is taken and one
              // bought by Ada (the price to the refinery account)
              {
                const int rf0 = srv->refusedRefinery();
                const auto made = reftrade::producible(cat);
                const CatalogItem* prod = nullptr;
                int need = 1000;
                RefineryEconomy one;
                one.deposit(veg, fill / 2);
                for (const CatalogItem* c : made) {
                  int n = 1;
                  for (int kk = 0; kk < 3; ++kk) {
                    const int have = one.resource(cat, kk), cst = RefineryEconomy::cost(cat, *c, kk);
                    if (cst > 0) n = std::max(n, have > 0 ? (cst + have - 1) / have : 1000);
                  }
                  if (n < need) { need = n; prod = c; }
                }
                ib = inbox[1].size();
                B.setOwnState(c3);
                A.setOwnState(c3);
                pump([&] { return bob.state.pos[0] == c3.pos[0] && ada.state.pos[0] == c3.pos[0]; }, 2000);
                const int stored0 = rb.stockOf(3).totalUnits();
                for (int n = 0; n < 2 * need && n < 8; ++n) {  // goods for two pieces (Bob's put, the server repeats it)
                  bob.items = {inv::Item{bayB, veg, 0, fill, -1, 0, 0, 0}};
                  B.send(encode(RefineryGoods{3, 0, uint8_t(bayB), 0, 0, -1}), Delivery::Reliable);
                  pump([&] { return bob.items.empty(); }, 2000);
                }
                const bool enough = need <= 4 && rb.stockOf(3).totalUnits() == stored0 + 2 * need * (fill / 2);
                const int pid = prod ? prod->id : 0;
                A.send(encode(RefineryQueue{3, {{pid, 1, 0}}}), Delivery::Reliable);          // not hers
                B.send(encode(RefineryQueue{3, {{veg, 1, 0}}}), Delivery::Reliable);          // goods are not made
                B.send(encode(RefineryQueue{3, {{pid, 1, 1}}}), Delivery::Reliable);          // level 1 without licence
                A.send(encode(RefineryOwnerAction{3, 2, 1}), Delivery::Reliable);             // not hers
                A.send(encode(RefineryGoods{3, 4, 0, 0, 0, -1}), Delivery::Reliable);         // not hers
                B.send(encode(RefineryGoods{3, 5, 0, 0, 0, int16_t(bayB)}), Delivery::Reliable);  // store empty
                A.send(encode(RefineryGoods{3, 6, 0, 0, 0, int16_t(bayA)}), Delivery::Reliable);  // not docked
                pump([&] { return srv->refusedRefinery() == rf0 + 7; }, 2000);
                const bool refused7 = srv->refusedRefinery() == rf0 + 7 && rb.stockOf(3).queue.empty();
                B.send(encode(RefineryQueue{3, {{pid, 2, 0}}}), Delivery::Reliable);
                pump([&] { return !rb.stockOf(3).queue.empty(); }, 2000);
                B.send(encode(RefineryGoods{3, 4, 0, 0, 0, -1}), Delivery::Reliable);  // produce
                pump([&] { return !rb.stockOf(3).produced.empty() || rb.stockOf(3).queue.empty(); }, 2000);
                const int madeNow = rb.stockOf(3).producedCount();
                // Bob takes one piece into his cargo, Ada docks and buys one
                bob.items.clear();
                B.send(encode(RefineryGoods{3, 5, 0, 0, 0, int16_t(bayB)}), Delivery::Reliable);
                pump([&] { return !bob.items.empty(); }, 2000);
                const bool taken = madeNow > 0 && bob.items.size() == 1 && bob.items[0].id == pid;
                A.send(encode(RefineryVisit{3, 1}), Delivery::Reliable);
                pump([&] { return ada.visiting == 3; }, 2000);
                // DAT_006427fc: visit announced, then sailed away - buying from afar is refused
                SubState farA = c3;
                farA.pos[0] = wrapWorld(float(rf3.x) + 60000.0f);
                A.setOwnState(farA);
                pump([&] { return ada.state.pos[0] == farA.pos[0]; }, 2000);
                const int rfFar = srv->refusedRefinery();
                ada.items.clear();
                ada.player.account = 10000000;
                A.send(encode(RefineryGoods{3, 6, 0, 0, 0, int16_t(bayA)}), Delivery::Reliable);
                pump([&] { return srv->refusedRefinery() == rfFar + 1; }, 2000);
                const bool farRefused = srv->refusedRefinery() == rfFar + 1 && ada.items.empty() && ada.visiting == 3;
                if (!farRefused)
                  std::printf("  farRefused: refused %d (+%d), items %zu, visiting %d, pos %d/%d, speed %d, future %d, jumps %d\n",
                              srv->refusedRefinery(), srv->refusedRefinery() - rfFar, ada.items.size(), ada.visiting,
                              ada.state.pos[0], farA.pos[0], srv->refusedSpeed(), srv->futureReports(), srv->refusedJumps());
                A.setOwnState(c3);
                pump([&] { return ada.state.pos[0] == c3.pos[0]; }, 2000);
                ada.items.clear();
                ada.player.account = 10000000;
                const int64_t accB = rb.owner(3).account;
                A.send(encode(RefineryGoods{3, 6, 0, 0, 0, int16_t(bayA)}), Delivery::Reliable);
                pump([&] { return !ada.items.empty(); }, 2000);
                const int piece = prod ? [&] {  // A279: with Ada's price table and missions
                  ScopedEconomy e(srv->clientPrices(ada));
                  ScopedMissions ms(srv->clientMissions(ada));
                  return buyPrice(*prod, false);
                }() : 0;
                const bool bought = madeNow > 1 && ada.items.size() == 1 && ada.items[0].id == pid &&
                                    ada.player.account == 10000000 - piece && rb.owner(3).account == accB + piece &&
                                    rb.stockOf(3).producedCount() == madeNow - 2;
                B.send(encode(RefineryOwnerAction{3, 2, 1}), Delivery::Reliable);
                pump([&] { return rb.owner(3).autoProduction; }, 2000);
                // licences: bought only in a city (price from the server's account), never given back
                ada.player.upgradeLicense = 1;
                const int rpl = srv->refusedPurchases();
                A.send(encode(UpgradeLicence{3, 1}), Delivery::Reliable);  // far from Passage
                pump([&] { return srv->refusedPurchases() == rpl + 1; }, 2000);
                A.send(encode(UpgradeLicence{0}), Delivery::Reliable);
                pump([&] { return srv->refusedRefinery() == rf0 + 9; }, 2000);
                const bool licence = ada.player.upgradeLicense == 1 && srv->refusedRefinery() == rf0 + 9 &&
                                     srv->refusedPurchases() == rpl + 1;
                A.send(encode(RefineryVisit{3, 0}), Delivery::Reliable);
                pump([&] { return ada.visiting == -1; }, 2000);
                std::printf("  production: %s from %d containers, refused %d, made %d, taken %d, bought %d (%d), "
                            "automatic %d, licence %d\n", prod ? prod->name.c_str() : "-", need, refused7, madeNow, taken,
                            bought, piece, rb.owner(3).autoProduction, licence);
                stockNet = stockNet && CK(prod) && CK(enough) && CK(refused7) && CK(farRefused) && CK(madeNow == 2) && CK(taken) && CK(bought) &&
                           CK(rb.owner(3).autoProduction) && CK(licence);
                ada.player.upgradeLicense = 0;
                // cameras (0x9C / 0x9D): set at the own SARAC, far away / a second time / beyond MaxCameras refused,
                // delete of an unknown name refused, stored in the database (0x9E at the next login)
                const int rc0 = srv->refusedCameras();
                Player::Camera cam;
                cam.name = "Bucht";
                cam.x = float(rf3.x);
                cam.y = 100.0f;
                cam.z = float(rf3.z);
                cam.yaw = 1.25f;
                Player::Camera farCam = cam;
                farCam.name = "Fern";
                farCam.x += 20000.0f;
                auto camMsg = [](uint8_t kind, const Player::Camera& c) {
                  sarac::net::Camera m;
                  m.kind = kind;
                  m.cameras = {toCameraEntry(c)};
                  return encode(m);
                };
                A.send(camMsg(0, cam), Delivery::Reliable);
                A.send(camMsg(0, farCam), Delivery::Reliable);
                A.send(camMsg(0, cam), Delivery::Reliable);
                A.send(camMsg(1, farCam), Delivery::Reliable);
                pump([&] { return srv->refusedCameras() == rc0 + 3; }, 2000);
                auto camsA = sarac::server::loadCameras(*db, ada.player.index);
                const bool camSet = srv->refusedCameras() == rc0 + 3 && camsA.size() == 1 && camsA[0].name == "Bucht" &&
                                    camsA[0].yaw == 125 && camsA[0].time == netWall &&
                                    fromCameraEntry(camsA[0]).name == "Bucht";
                A.send(camMsg(1, cam), Delivery::Reliable);
                pump([&] { return sarac::server::loadCameras(*db, ada.player.index).empty(); }, 2000);
                const bool camDel = sarac::server::loadCameras(*db, ada.player.index).empty();
                std::printf("  cameras: set %d, deleted %d, refused %d\n", camSet, camDel, srv->refusedCameras() - rc0);
                stockNet = stockNet && CK(camSet) && CK(camDel);
                // A258: the account is the server's - licence, dry dock, shipyard, teleporter and transfer are
                // priced by the server with the client's own code; forged credits and forged repairs are refused
                {
                  const GameData& gd = srv->gameData();
                  const Catalog& gcat = gd.catalog();
                  const auto acc0 = ada.player.account;
                  const auto items0 = ada.items;
                  const int class0 = ada.player.saracType;
                  int ax = 0, az = 0, aw = 0, ad = 0;
                  gd.cityArea(1, ax, az, aw, ad);
                  SubState inCity;
                  inCity.flags = SubState::Teleported;
                  inCity.pos[0] = wrapWorld(float(ax + aw / 2));
                  inCity.pos[1] = 100;
                  inCity.pos[2] = wrapWorld(float(az + ad / 2));
                  A.setOwnState(inCity);
                  pump([&] { return ada.state.pos[0] == inCity.pos[0]; }, 2000);
                  ada.player.account = 5000000;
                  ada.items.clear();
                  ada.ship.clear();
                  ada.shipKnown = true;
                  const int rp0 = srv->refusedPurchases(), pu0 = srv->purchases(), rcr = srv->refusedCredits();
                  // licence: level 3 (armour) only in Gabriel -> refused; level 1 at home = 300000
                  A.send(encode(UpgradeLicence{1 | 8, 1}), Delivery::Reliable);
                  A.send(encode(UpgradeLicence{1 | 2, 1}), Delivery::Reliable);
                  pump([&] { return ada.player.upgradeLicense == 3; }, 2000);
                  const bool licBought = ada.player.upgradeLicense == 3 && ada.player.account == 5000000 - 2 * 300000 &&
                                         srv->refusedPurchases() == rp0 + 1;
                  // dry dock: a damaged device repaired at the server's price
                  Player dp = gd.emptyPlayer(class0);
                  int slot = -1, dmg = 0;
                  for (int k = 0; k < int(dp.ship.slots().size()) && slot < 0; ++k)
                    if (const ShipSystems::Device* d = dp.ship.device(k); d && dp.ship.maxDamage(*d) >= 2) {
                      dp.ship.setDamage(k, dp.ship.maxDamage(*d) / 2);
                      if (dp.ship.repairPrice(k, false) > 0) { slot = k; dmg = dp.ship.maxDamage(*d) / 2; }
                    }
                  ada.ship = {{0, slot, -1, dmg, 0, 0}};
                  Player chk;
                  gd.playerOf(class0, {}, ada.ship, chk);
                  DryDock dd(gcat, chk);
                  dd.setPlace(false, 1);
                  dd.selectSlot(slot);
                  const int repPrice = [&] {  // A279: with Ada's price table and missions
                    ScopedEconomy e(srv->clientPrices(ada));
                    ScopedMissions ms(srv->clientMissions(ada));
                    return dd.actionPrice(DryDock::kActRepair, 0);
                  }();
                  // a report with the device repaired but without the dock: refused, the damage stays
                  A.send(encode(toCargo(ada.player.account, class0, {}, {})), Delivery::Reliable);
                  pump([&] { return srv->refusedCredits() == rcr + 1; }, 2000);
                  const bool fakeRepair = srv->refusedCredits() == rcr + 1 && ada.ship.size() == 1;
                  const int accBefore = ada.player.account;
                  // A305: in the home city before the first position report of the session
                  A.clearOwnState();
                  pump([] { return false; }, 20);
                  ada.hasState = false;
                  A.send(encode(Purchase{1, 1, int16_t(slot), 0, 0, 0}), Delivery::Reliable);
                  pump([&] { return srv->purchases() == pu0 + 1; }, 2000);
                  ada.hasState = true;
                  A.setOwnState(inCity);
                  const bool repaired = repPrice > 0 && srv->purchases() == pu0 + 1 && ada.ship.empty() &&
                                        ada.player.account == accBefore - repPrice;
                  // nothing to repair now / a city far away: refused
                  A.send(encode(Purchase{1, 1, int16_t(slot), 0, 0, 0}), Delivery::Reliable);
                  A.send(encode(Purchase{2, 4, -1, 0, 0, 0}), Delivery::Reliable);
                  pump([&] { return srv->refusedPurchases() == rp0 + 3; }, 2000);
                  // shipyard: another class at the home city's price (ShipYard::buyClass on the same copy)
                  int boughtClass = -1, yardPrice = 0;
                  for (int c = 0; c < gd.shipClasses() && boughtClass < 0; ++c) {
                    if (c == class0) continue;
                    Player yp;
                    gd.playerOf(class0, {}, {}, yp);
                    yp.credits = ada.player.account;
                    yp.points = std::max(ada.player.score, 0);
                    ShipYard y(gd.vfs(), gcat, yp, gd.classes(), gd.ranks());
                    y.setPlace(false);
                    if (y.buyClass(c)) { boughtClass = c; yardPrice = ada.player.account - yp.credits; }
                  }
                  const int accYard = ada.player.account;
                  if (boughtClass >= 0) A.send(encode(Purchase{4, 1, -1, boughtClass, 0, 0}), Delivery::Reliable);
                  pump([&] { return srv->purchases() == pu0 + 2; }, 2000);
                  const bool yard = boughtClass >= 0 && ada.player.saracType == boughtClass &&
                                    ada.player.account == accYard - yardPrice;
                  // teleporter: the height check and the price from the server's terrain and the last report
                  const float tx = float(inCity.pos[0]) + 30000.0f, tz = float(inCity.pos[2]);
                  const float g = gd.groundHeight(tx, tz);
                  int h = -1;
                  for (int k = 4; k <= 300 && h < 0; ++k)
                    if (teleportHeightCheck(gd.seaLevel(), g, k) == 0) h = k;
                  const int tcost = teleportLine(inCity.pos[0], inCity.pos[1], inCity.pos[2], wrapWorld(tx), wrapWorld(tz),
                                                 int(g), h, kWorldSize, kWorldSize).cost;
                  const int accTel = ada.player.account;
                  A.send(encode(Purchase{5, 0, -1, 1, int32_t(tx), int32_t(tz)}), Delivery::Reliable);  // 1 m: too low
                  A.send(encode(Purchase{5, 0, -1, h, int32_t(tx), int32_t(tz)}), Delivery::Reliable);
                  pump([&] { return srv->purchases() == pu0 + 3; }, 2000);
                  const bool teleport = h >= 4 && tcost > 0 && ada.player.account == accTel - tcost &&
                                        srv->refusedPurchases() == rp0 + 4 && ada.jumpPaid &&  // target kept
                                        ada.jumpTo[0] == wrapWorld(tx) && ada.jumpTo[1] == wrapWorld(tz);
                  // transfer: to Bob online, to the offline Cleo (MoneyTransactions), unknown name (0x24), too much
                  PlayerStore tps(*db);
                  PlayerRecord cleo = tps.create("Cleo", "Cleo", cfg.gameMode, 1);
                  cleo.inGame = false;
                  tps.update(cleo);
                  const int rt0 = srv->refusedTransfers();
                  const auto bobAcc = bob.player.account, accTr = ada.player.account;
                  const size_t ia = inbox[0].size(), ib = inbox[1].size();
                  A.send(encode(MoneyTransfer{0, 1000, "Bob"}), Delivery::Reliable);
                  A.send(encode(MoneyTransfer{0, 2000, "Cleo"}), Delivery::Reliable);
                  A.send(encode(MoneyTransfer{0, 50, "Niemand"}), Delivery::Reliable);
                  A.send(encode(MoneyTransfer{0, accTr, "Bob"}), Delivery::Reliable);  // more than is left
                  A.send(encode(MoneyTransfer{0, 10, "Ada"}), Delivery::Reliable);     // own name
                  auto transfers = [&](size_t k, size_t from) {
                    std::vector<MoneyTransfer> v;
                    for (size_t i = from; i < inbox[k].size(); ++i)
                      if (peekType(inbox[k][i]) == MsgType::MoneyTransfer) v.push_back(*decodeMoneyTransfer(inbox[k][i]));
                    return v;
                  };
                  pump([&] { return transfers(0, ia).size() == 3 && srv->refusedTransfers() == rt0 + 2; }, 2000);
                  const auto ta = transfers(0, ia), tb = transfers(1, ib);
                  const auto cleoRows = tps.moneyTransactions(cleo.index);
                  const bool transfer = ta.size() == 3 && ta[0].result == 0 && ta[1].result == 0 && ta[1].name == "Cleo" &&
                                        ta[2].result == 2 && ta[2].name == "Niemand" && tb.size() == 1 &&
                                        tb[0].result == 1 && tb[0].amount == 1000 && tb[0].name == "Ada" &&
                                        bob.player.account == bobAcc + 1000 && ada.player.account == accTr - 3000 &&
                                        cleoRows.size() == 1 && cleoRows[0].amount == 2000 && cleoRows[0].name == "Ada" &&
                                        srv->refusedTransfers() == rt0 + 2;
                  std::printf("  account: licence %d, repair %d (%d), false repair %d, shipyard %d (class %d, %d), "
                              "teleport %d (%d m, %d), transfer %d\n", licBought, repaired, repPrice, fakeRepair, yard,
                              boughtClass, yardPrice, teleport, h, tcost, transfer);
                  stockNet = stockNet && CK(licBought) && CK(fakeRepair) && CK(repaired) && CK(yard) && CK(teleport) &&
                             CK(transfer);
                  ada.player.account = acc0;
                  ada.items = items0;
                  ada.player.saracType = class0;
                  ada.ship.clear();
                  ada.player.upgradeLicense = 0;
                }
              }
              // A260: transport ships of Bob's refinery 3 - Ada's call, a bad city, a call without money, a way
              // time from Ada, a second way time, a hit without a launch, a hit above MaxHit and an early arrival are
              // refused; Bob's ship flies (way time clamped), takes a hit and a mine, is stored, arrives and pays; a
              // second one is destroyed by Ada (cargo to her, the containers catchable, points); the automatic one starts
              // from the refinery account above AutoAmount
              {
                auto& rbm = const_cast<sarac::server::RefineryBoard&>(rb);
                Server::Session& ada = sess(sa);
                const int rt0 = srv->refusedTransports();
                auto tinfos = [&](size_t who, size_t from) {
                  std::vector<TransportInfo> v;
                  for (size_t i = from; i < inbox[who].size(); ++i)
                    if (peekType(inbox[who][i]) == MsgType::TransportInfo) v.push_back(*decodeTransportInfo(inbox[who][i]));
                  return v;
                };
                B.setOwnState(c3);
                A.setOwnState(c3);
                pump([&] { return bob.state.pos[0] == c3.pos[0] && ada.state.pos[0] == c3.pos[0]; }, 2000);
                const int home = bob.player.city >= 1 && bob.player.city <= 4 ? bob.player.city : 2;
                bob.player.city = home;
                const auto& pp = srv->cityEconomy().params;
                rbm.stock(3).goods = {{veg, 900}};
                bob.player.account = 100;
                A.send(encode(TransportReport{0, 0, 3, uint8_t(home), 0, 0}), Delivery::Reliable);  // not her refinery
                B.send(encode(TransportReport{0, 0, 3, 5, 0, 0}), Delivery::Reliable);              // no main city
                B.send(encode(TransportReport{0, 0, 3, uint8_t(home), 0, 0}), Delivery::Reliable);  // no money
                pump([&] { return srv->refusedTransports() == rt0 + 3; }, 2000);
                bool callRefused = srv->refusedTransports() == rt0 + 3 && srv->transports().all().empty();
                bob.player.account = pp.transportOwn + 50;
                {  // effective level 0 (units not ready, FUN_00552c10 -> FUN_00516ce0(1)) -> refused
                  auto& r3 = const_cast<sarac::Refinery&>(rb.refinery(3));
                  std::vector<long long> keep;
                  for (auto& pl : r3.places) {
                    keep.push_back(pl.placedS);
                    if (!pl.torpedo) pl.placedS = 1LL << 40;
                  }
                  B.send(encode(TransportReport{0, 0, 3, uint8_t(home), 0, 0}), Delivery::Reliable);
                  pump([&] { return srv->refusedTransports() == rt0 + 4; }, 2000);
                  callRefused = CK(callRefused) && CK(srv->refusedTransports() == rt0 + 4) &&
                                CK(srv->transports().all().empty()) && CK(bob.player.account == pp.transportOwn + 50);
                  for (size_t k = 0; k < r3.places.size(); ++k) r3.places[k].placedS = keep[k];
                }
                const size_t ia = inbox[0].size(), ibb = inbox[1].size();
                B.send(encode(TransportReport{0, 0, 3, uint8_t(home), 0, 0}), Delivery::Reliable);
                pump([&] { return tinfos(1, ibb).size() >= 2 && !tinfos(0, ia).empty(); }, 2000);
                const auto tb = tinfos(1, ibb), ta = tinfos(0, ia);
                const bool started = srv->transports().all().size() == 1 && bob.player.account == 50 &&
                                     rb.stockOf(3).goods.empty() && tb.size() >= 2 && tb[0].kind == 0 && tb[0].flags == 0x40 &&
                                     tb[1].kind == 2 && !ta.empty() && ta[0].kind == 0 && ta[0].flags == 0 &&
                                     ta[0].city == home && ta[0].refinery == 3 && ta[0].name == "Bob";
                const uint16_t id1 = srv->transports().all().empty() ? 0 : srv->transports().all()[0].id;
                const int32_t est = srv->transports().all().empty() ? 0 : srv->transports().all()[0].wayMs;
                // way time: Ada (not the asker) refused, Bob's 1 ms clamped to the minimum, a second report refused
                A.send(encode(TransportReport{1, id1, 0, 0, 90000, 0}), Delivery::Reliable);
                B.send(encode(TransportReport{1, id1, 0, 0, 1, 0}), Delivery::Reliable);
                B.send(encode(TransportReport{1, id1, 0, 0, 90000, 0}), Delivery::Reliable);
                pump([&] { return srv->refusedTransports() == rt0 + 6; }, 2000);
                const ShipTransport* t1 = srv->transports().all().empty() ? nullptr : &srv->transports().all()[0];
                const int32_t wayMin = int32_t(int64_t{est} * 50 / 100);
                const bool way = t1 && t1->wayReported && t1->wayMs == wayMin && srv->refusedTransports() == rt0 + 6;
                // hits: without a launch / above MaxHit refused, 100 points and a mine of Ada (30) counted, 0x9F once
                ada.lastShotMs = -1000000;
                A.send(encode(TransportReport{2, id1, 0, 0, 100, 0}), Delivery::Reliable);
                pump([&] { return srv->refusedTransports() == rt0 + 7; }, 2000);
                ada.lastShotMs = now;
                const size_t ia2 = inbox[0].size();
                A.send(encode(TransportReport{2, id1, 0, 0, 131, 0}), Delivery::Reliable);
                A.send(encode(TransportReport{2, id1, 0, 0, 100, 0}), Delivery::Reliable);
                pump([&] { return srv->refusedTransports() == rt0 + 8 && t1 && t1->damage == 100 && !tinfos(0, ia2).empty(); }, 2000);
                const auto notices = tinfos(0, ia2);
                const bool hit = t1 && t1->damage == 100 && notices.size() == 1 && notices[0].kind == 3 && notices[0].id == id1;
                const size_t mines0 = srv->mines().mines().size();
                ada.lastMineMs = -1000000;
                A.send(encode(MineLay{0, {ada.state.pos[0], ada.state.pos[1], ada.state.pos[2]}, 0, 0, 30, MineManual}),
                       Delivery::Reliable);
                pump([&] { return srv->mines().mines().size() > mines0; }, 2000);
                const uint32_t mineId = srv->mines().mines().size() > mines0 ? srv->mines().mines().back().id : 0;
                A.send(encode(TransportReport{3, id1, 0, 0, 0, mineId}), Delivery::Reliable);
                A.send(encode(TransportReport{3, id1, 0, 0, 0, 999999}), Delivery::Reliable);  // no such mine
                pump([&] { return srv->refusedTransports() == rt0 + 9 && srv->mines().mines().size() == mines0; }, 3000);
                bool mine = mineId != 0 && t1 && t1->damage == 130 && srv->mines().mines().size() == mines0;
                // the same mine reported again (the original server: once per ship and mine) -
                // the server set it off, so the report is refused and the damage stays
                A.send(encode(TransportReport{3, id1, 0, 0, 0, mineId}), Delivery::Reliable);
                pump([&] { return srv->refusedTransports() == rt0 + 10; }, 2000);
                mine = CK(mine) && CK(srv->refusedTransports() == rt0 + 10) && CK(t1 && t1->damage == 130);
                // early arrival refused; the stored list is the server's (restart)
                B.send(encode(TransportReport{4, id1, 0, 0, 0, 0}), Delivery::Reliable);
                pump([&] { return srv->refusedTransports() == rt0 + 11; }, 2000);
                sarac::server::TransportBoard tb2;
                sarac::server::loadTransports(*db, tb2);
                const bool stored = srv->refusedTransports() == rt0 + 11 && tb2.all() == srv->transports().all();
                // arrival after the way time: the city pays Bob (0x25 kind 4)
                CityEconomy eco = srv->cityEconomy();
                const int64_t expect = eco.transportRevenue(home, {{veg, 900}});
                const int acc1 = bob.player.account;
                const size_t ib3 = inbox[1].size();
                netWall += wayMin / 1000 + 2;
                pump([&] { return srv->transports().all().empty(); }, 2000);
                pump([&] {
                  for (size_t i = ib3; i < inbox[1].size(); ++i)
                    if (peekType(inbox[1][i]) == MsgType::Money) return true;
                  return false;
                }, 2000);
                std::optional<Money> paid;
                for (size_t i = ib3; i < inbox[1].size(); ++i)
                  if (peekType(inbox[1][i]) == MsgType::Money) paid = decodeMoney(inbox[1][i]);
                const bool arrived = srv->transports().all().empty() && srv->transportsArrived() == 1 && expect > 0 &&
                                     bob.player.account == acc1 + expect && paid && paid->kind == 4 && paid->amount == expect;
                // a second ship destroyed by Ada: 5 hits of 130 >= 600; 0x6C to Bob, 0x78 with the cargo to Ada, the
                // containers catchable near her (WreckItem), her points from the server
                rbm.stock(3).goods = {{veg, 900}};
                bob.player.account = pp.transportOther + 10;
                const int other = home == 1 ? 2 : 1;
                B.send(encode(TransportReport{0, 0, 3, uint8_t(other), 0, 0}), Delivery::Reliable);
                pump([&] { return srv->transports().all().size() == 1; }, 2000);
                const uint16_t id2 = srv->transports().all().empty() ? 0 : srv->transports().all()[0].id;
                const bool otherPrice = bob.player.account == 10 && id2 != 0 && id2 != id1;
                const int score0 = ada.player.score;
                const size_t ia4 = inbox[0].size(), ib4 = inbox[1].size();
                ada.lastShotMs = now + 5;
                for (int k = 0; k < 5; ++k) A.send(encode(TransportReport{2, id2, 0, 0, 130, 0}), Delivery::Reliable);
                pump([&] { return srv->transports().all().empty(); }, 2000);
                pump([&] {
                  const auto a = tinfos(0, ia4), b = tinfos(1, ib4);
                  return !a.empty() && a.back().kind == 5 && !b.empty() && b.back().kind == 4;
                }, 2000);
                const auto da = tinfos(0, ia4), db4 = tinfos(1, ib4);
                const bool destroyed = srv->transports().all().empty() && !da.empty() && da.back().kind == 5 &&
                                       da.back().goods.size() == 1 && da.back().goods[0].second == 900 && !db4.empty() &&
                                       db4.back().kind == 4 && srv->wrecks() == 1 && ada.player.score > score0;
                const int wreck = srv->config().gameMode >= 0 ? 152 : 0;
                const size_t g0 = ada.granted.size();
                A.send(encode(Pickup{-77, int16_t(wreck)}), Delivery::Reliable);
                pump([&] { return ada.granted.size() > g0; }, 2000);
                const bool salvage = ada.granted.size() == g0 + 1 && ada.granted.back().id == wreck;
                ada.granted.resize(g0);
                // automatic: on with more than AutoAmount units, paid from the refinery account
                rbm.stock(3).goods = {{veg, 21500}};
                rbm.changeAccount(3, pp.transportOwn);
                const int64_t racc = rb.owner(3).account;
                B.send(encode(RefineryOwnerAction{3, 1, 1}), Delivery::Reliable);
                pump([&] { return srv->transports().all().size() == 1; }, 2000);
                const bool autoT = srv->transports().all().size() == 1 && srv->transports().all()[0].automatic &&
                                   rb.owner(3).account == racc - pp.transportOwn && rb.stockOf(3).goods.empty();
                netWall += 3600;
                pump([&] { return srv->transports().all().empty(); }, 2000);
                B.send(encode(RefineryOwnerAction{3, 1, 0}), Delivery::Reliable);
                pump([&] { return !rb.owner(3).autoTransport; }, 2000);
                std::printf("  transports: refused %d, started %d, flight time %d (%d ms), hit %d, mine %d, stored %d, "
                            "arrived %d (%lld), foreign city %d, destroyed %d, salvage %d, automatic %d\n", callRefused,
                            started, way, wayMin, hit, mine, stored, arrived, (long long)expect, otherPrice, destroyed,
                            salvage, autoT);
                stockNet = stockNet && CK(callRefused) && CK(started) && CK(way) && CK(hit) && CK(mine) && CK(stored) &&
                           CK(arrived) && CK(otherPrice) && CK(destroyed) && CK(salvage) && CK(autoT) &&
                           CK(srv->transports().all().empty());
              }
              // A261: torpedo towers fire by the server's decision (0x5F), tower kills (0x8D), the refinery
              // name (0x7C/0xA3), the owner's upgrade prices (0x83), the refinery bonus (0x25 kind 3) and 0x71
              {
                auto& rbm = const_cast<sarac::server::RefineryBoard&>(rb);
                auto& rf3 = const_cast<sarac::Refinery&>(rb.refinery(3));
                Server::Session& ada = sess(sa);
                auto fires = [&](size_t who, size_t from) {
                  std::vector<TowerFire> v;
                  for (size_t i = from; i < inbox[who].size(); ++i)
                    if (peekType(inbox[who][i]) == MsgType::TowerFire)
                      if (auto f = decodeTowerFire(inbox[who][i]); f && f->refinery == 3) v.push_back(*f);
                  return v;
                };
                auto typed = [&](size_t who, size_t from, MsgType t) {
                  std::vector<std::vector<uint8_t>> v;
                  for (size_t i = from; i < inbox[who].size(); ++i)
                    if (peekType(inbox[who][i]) == t) v.push_back(inbox[who][i]);
                  return v;
                };
                int k3 = -1;
                for (int j = 0; j < int(rf3.places.size()) && k3 < 0; ++j)
                  if (rf3.places[size_t(j)].torpedo && !rf3.places[size_t(j)].level) k3 = j;
                const int oc = rb.owner(3).city;
                const int adaCity0 = ada.player.city, adaFlags0 = ada.player.cityFlags;
                SubState at3 = c3;
                at3.flags = SubState::Teleported;
                A.setOwnState(at3);
                B.setOwnState(at3);
                pump([&] { return ada.state.pos[0] == at3.pos[0] && !ada.destroyed && bob.state.pos[0] == at3.pos[0]; }, 2000);
                rbm.setTower(3, k3, 0, bob.player.index, 0x24);
                const RefineryPlace& t3 = rf3.places[size_t(k3)];
                // a friend of the owner's city (or of nobody's city) and the owner himself are not shot at
                ada.player.city = oc >= 1 && oc <= 4 ? oc : 1;
                ada.player.cityFlags = 0;
                const int shots0 = srv->towerShotsFired();
                const size_t fa0 = inbox[0].size();
                now += 9000;
                pump([&] { return false; }, 300);
                const bool friendly = k3 >= 0 && t3.level == 1 && t3.ammo == srv->refineryRules().towerShots &&
                                      fires(0, fa0).empty() && fires(1, fa0 < inbox[1].size() ? inbox[1].size() : 0).empty();
                (void)shots0;
                // hostile: banned from the owner's city (or a pirate when the refinery has no main city)
                if (oc >= 1 && oc <= 4) {
                  ada.player.city = oc % 4 + 1;
                  ada.player.cityFlags = 1 << (oc - 1);
                } else {
                  ada.player.city = 5;
                }
                const size_t fa1 = inbox[0].size(), fb1 = inbox[1].size();
                now += 9000;
                pump([&] { return !fires(0, fa1).empty() && !fires(1, fb1).empty(); }, 2000);
                const auto f1 = fires(0, fa1), g1 = fires(1, fb1);
                const bool fired = f1.size() == 1 && f1[0].target == sa && f1[0].place == k3 && f1[0].upgrades == 0x24 &&
                                   f1[0].last == 0 && g1.size() == 1 && t3.ammo == srv->refineryRules().towerShots - 1;
                // the shots left are stored (restart)
                sarac::server::RefineryBoard b2 = rb;
                b2.fireTower(3, k3);
                b2.fireTower(3, k3);
                const bool ammoStored = sarac::server::loadRefineries(*db, b2) &&
                                        b2.refinery(3).places[size_t(k3)].ammo == t3.ammo &&
                                        b2.refinery(3).places[size_t(k3)].upgrades == 0x24;
                // within TowerShotSeconds no second shot
                const size_t fa2 = inbox[0].size();
                now += 1000;
                pump([&] { return false; }, 200);
                const bool paced = fires(0, fa2).empty();
                // A291: the server flies the tower torpedo itself. Ada stands where the server's own
                // flight hits her (a heavy tower 0x20); she keeps silent about the hit -> the server delivers it (Hits
                // from 0, type 0x11, 45); forged reports (no shot, wrong damage, twice) refused; an honest report is
                // booked at once and matched by the server's sure hit
                bool towerSim = false;
                {
                  const sarac::server::Config& scfg = srv->config();
                  const sarac::server::TowerTolerance ttol{scfg.towerHitMarginCm, scfg.towerLaunchLagMs,
                                                           scfg.towerLaunchWindowMs, scfg.towerLaunchStepMs,
                                                           scfg.towerOthersCm, scfg.towerTraceGapMs};
                  const sarac::server::ShipInfo* tsi = srv->mines().ship(c3.shipType);
                  sarac::server::TowerEnv tenv;
                  tenv.launch = [&](int r, int pk, int u, const Vec3& tg, sarac::torpedo_sim::Flight& f, int& dmg) {
                    return srv->gameData().towerLaunch(r, pk, u, tg, f, dmg);
                  };
                  tenv.probe = [&](const sarac::torpedo_sim::Flight& f, Vec3 pts[10], bool obj[10], bool& ground) {
                    return srv->gameData().torpedoProbe(f, pts, obj, ground);
                  };
                  SubState spot = c3;
                  bool found = false;
                  for (int a = 0; a < 24 && tsi && !found; ++a)
                    for (int h : {900, 1500, 2500}) {
                      const float x = float(t3.x) + std::sin(a * 0.2618f) * 5000.0f, z = float(t3.z) + std::cos(a * 0.2618f) * 5000.0f;
                      const int32_t pos[3] = {wrapWorld(x), int32_t(srv->gameData().groundHeight(x, z)) + h, wrapWorld(z)};
                      std::vector<sarac::server::VictimPoint> tr;
                      for (int64_t t = 0; t <= 8000; t += 250) tr.push_back({{pos[0], pos[1], pos[2]}, t});
                      sarac::server::TowerShot probe = sarac::server::towerShot(3, k3, 0x20, 0, ttol);
                      sarac::server::towerAdvance(probe, tr, 0, 0, 0, 0, *tsi, tenv, ttol);
                      if (probe.result == sarac::server::TowerResult::Hit) {
                        std::copy(pos, pos + 3, spot.pos);
                        found = true;
                        break;
                      }
                    }
                  const int ups0 = t3.upgrades;
                  const_cast<RefineryPlace&>(t3).upgrades = 0x20;  // without upgrade 4 (the victim may set it off)
                  SubState bobAway = at3;  // another SARAC near the torpedo would make the flight unsure
                  bobAway.pos[0] = wrapWorld(float(at3.pos[0]) + 40000.0f);
                  bobAway.flags = SubState::Teleported;
                  B.setOwnState(bobAway);
                  spot.flags = SubState::Teleported;
                  A.setOwnState(spot);
                  pump([&] { return ada.state.pos[0] == spot.pos[0] && ada.state.pos[1] == spot.pos[1] &&
                                    bob.state.pos[0] == bobAway.pos[0]; }, 2000);
                  spot.flags = 0;
                  A.setOwnState(spot);
                  const int sure0 = srv->towerSureHits(), forced0 = srv->towerHitsForced(), conf0 = srv->towerHitsConfirmed();
                  const int booked0 = srv->envHitsBooked(), refused0 = srv->refusedEnvHits();
                  // a report without a shot at her from that refinery / before any shot
                  A.send(encode(EnvHit{1, 1, 0x11, 1, 45}), Delivery::Reliable);
                  pump([&] { return srv->refusedEnvHits() == refused0 + 1; }, 2000);
                  // the time up to the next shot: a jump to shortly before it, then steady reports (a gap in the
                  // reports makes the server's flight unsure)
                  const int64_t towerGap =
                      int64_t{std::max(srv->refineryRules().towerFireSeconds, srv->refineryRules().towerShotSeconds)} * 1000;
                  // shot 1: silent
                  size_t ka = inbox[0].size();
                  now += towerGap - 600;
                  pump([&] { return !fires(0, ka).empty(); }, 2000);
                  const bool shot1 = fires(0, ka).size() == 1;
                  auto towerHitIn = [&](size_t from) {
                    for (const auto& m : typed(0, from, MsgType::HitsTaken))
                      if (auto h = decodeHits(m, true); h && h->station == 0 && h->entries.size() == 1 &&
                                                         h->entries[0].kind == 0x11 && h->entries[0].amount == 45)
                        return true;
                    return false;
                  };
                  pump([&] { return srv->towerHitsForced() == forced0 + 1 && towerHitIn(ka); }, 6000);
                  const bool delivered = towerHitIn(ka);
                  // shot 2: wrong damage refused, the honest report booked at once and matched; a second one refused
                  ka = inbox[0].size();
                  now += towerGap - 600;
                  pump([&] { return !fires(0, ka).empty(); }, 2000);
                  const bool shot2 = fires(0, ka).size() == 1;
                  const inv::Items items0 = ada.items;
                  // three shots of refinery 3 at her in the window (the first one before): at most three reports
                  A.send(encode(EnvHit{1, 3, 0x11, 1, 99}), Delivery::Reliable);
                  for (int i = 0; i < 4; ++i) A.send(encode(EnvHit{1, 3, 0x11, 1, 45}), Delivery::Reliable);
                  pump([&] { return srv->towerHitsConfirmed() == conf0 + 1 && srv->refusedEnvHits() == refused0 + 3; }, 6000);
                  pump([&] { return false; }, 2200);  // no forced hit after the report
                  std::printf("  tower flight: place %d, sure %d, forced %d, confirmed %d, booked %d, refused %d\n", int(found),
                              srv->towerSureHits() - sure0, srv->towerHitsForced() - forced0,
                              srv->towerHitsConfirmed() - conf0, srv->envHitsBooked() - booked0,
                              srv->refusedEnvHits() - refused0);
                  towerSim = CK(found) && CK(shot1) && CK(delivered) && CK(shot2) && CK(srv->towerSureHits() == sure0 + 2) &&
                             CK(srv->towerHitsForced() == forced0 + 1) && CK(srv->towerHitsConfirmed() == conf0 + 1) &&
                             CK(srv->envHitsBooked() == booked0 + 3) && CK(srv->refusedEnvHits() == refused0 + 3) &&
                             CK(!(ada.items == items0));
                  const_cast<RefineryPlace&>(t3).upgrades = ups0;
                  A.setOwnState(at3);
                  B.setOwnState(at3);
                  pump([&] { return ada.state.pos[0] == at3.pos[0] && bob.state.pos[0] == at3.pos[0]; }, 2000);
                }
                // A292: a crash the server proves. An offline client runs at refineries until the server's
                // rule proves a crash from two of its reports; Ada replays the three reports (a jump, then the pair) with
                // their net times. Silent: the server delivers the damage (Hits from 0, type 10); forged collision
                // reports (wrong type / zone, nothing) refused; honest: booked at once and matched; too low: the rest
                // booked on top (shortfall)
                bool crashNet = false;
                {
                  const sarac::server::Config& scfg = srv->config();
                  SubState trip[3];
                  int clientDmg = 0, bound = 0;
                  soakCrashTrip(*vfs, *srv, c3.shipType, trip, bound, clientDmg);
                  // Bob far away, Ada replays; the server's net time is `now`
                  SubState bobAway = at3;
                  bobAway.pos[0] = wrapWorld(float(at3.pos[0]) + 40000.0f);
                  bobAway.flags = SubState::Teleported;
                  B.setOwnState(bobAway);
                  pump([&] { return bob.state.pos[0] == bobAway.pos[0]; }, 2000);
                  A.clearOwnState();
                  pump([&] { return false; }, 50);
                  // the jump to the first report through her client (the server's jump rules), then the pair directly
                  auto replay = [&]() {
                    SubState j = trip[0];
                    j.shipType = c3.shipType;
                    j.flags |= SubState::Teleported;
                    A.setOwnState(j);
                    pump([&] { return ada.state.pos[0] == j.pos[0] && ada.state.pos[2] == j.pos[2]; }, 3000);
                    A.clearOwnState();
                    // her last own report may carry a later net time (the client's clock estimate) and the server takes one
                    // report per kMinReportMs: wait a little
                    pump([&] { return now > ada.state.netTime + 300; }, 3000);
                    for (int k = 1; k < 3; ++k) {
                      if (k > 1) pump([&] { return false; }, int(trip[k].netTime - trip[k - 1].netTime));
                      SubState s = trip[k];
                      s.netTime = now;
                      s.shipType = c3.shipType;
                      A.send(encode(s), Delivery::Unreliable);
                      pump([&] { return ada.state.netTime == s.netTime; }, 500);
                    }
                  };
                  // the server's bound uses her own top speed (not the offline client's): 1..the client's damage
                  int servedAmount = 0;
                  auto crashHitIn = [&](size_t from, int) {
                    for (const auto& m : typed(0, from, MsgType::HitsTaken))
                      if (auto h = decodeHits(m, true); h && h->station == 0 && h->entries.size() == 1 &&
                                                         h->entries[0].kind == 10 && h->entries[0].amount >= 1) {
                        servedAmount = h->entries[0].amount;
                        return true;
                      }
                    return false;
                  };
                  const int proven0 = srv->crashesProven(), forced0 = srv->crashesForced(),
                            conf0 = srv->crashesConfirmed(), short0 = srv->crashShortfalls(),
                            refused0 = srv->refusedEnvHits();
                  // 1: silent -> delivered after EnvHitAckMs
                  size_t ka = inbox[0].size();
                  if (bound > 0) replay();
                  const bool proven1 = srv->crashesProven() == proven0 + 1;
                  pump([&] { return srv->crashesForced() == forced0 + 1 && crashHitIn(ka, bound); }, scfg.envHitAckMs + 3000);
                  const bool delivered = crashHitIn(ka, bound);
                  // forged: wrong type, wrong zone, nothing - refused
                  A.send(encode(EnvHit{2, 0, 0x11, 1, 5}), Delivery::Reliable);
                  A.send(encode(EnvHit{4, 0, 10, 1, 5}), Delivery::Reliable);
                  A.send(encode(EnvHit{2, 0, 10, 1, 0}), Delivery::Reliable);
                  pump([&] { return srv->refusedEnvHits() == refused0 + 3; }, 2000);
                  // 2: honest (the client's own damage, at least the bound) reported before the pair -> matched
                  pump([&] { return false; }, 1500);
                  A.send(encode(EnvHit{2, 0, 10, 1, uint8_t(std::max(clientDmg, bound))}), Delivery::Reliable);
                  pump([&] { return false; }, 30);
                  ka = inbox[0].size();
                  replay();
                  pump([&] { return false; }, scfg.envHitAckMs + 500);
                  const bool honest = srv->crashesConfirmed() == conf0 + 1 && srv->crashesForced() == forced0 + 1 &&
                                      !crashHitIn(ka, bound);
                  // 3: reported too low -> the rest booked on top
                  pump([&] { return false; }, 1500);
                  const bool lowPossible = bound > 1;
                  if (lowPossible) {
                    A.send(encode(EnvHit{2, 0, 10, 1, 1}), Delivery::Reliable);
                    pump([&] { return false; }, 30);
                    replay();
                    pump([&] { return srv->crashShortfalls() == short0 + 1; }, 1000);
                  }
                  std::printf("  crash: bound %d / server %d, client %d, proven %d, forced %d, confirmed %d, too little %d, "
                              "refused %d\n", bound, servedAmount, clientDmg, srv->crashesProven() - proven0,
                              srv->crashesForced() - forced0, srv->crashesConfirmed() - conf0,
                              srv->crashShortfalls() - short0, srv->refusedEnvHits() - refused0);
                  crashNet = CK(bound > 0) && CK(clientDmg >= bound) && CK(proven1) && CK(delivered) &&
                             CK(servedAmount <= clientDmg) &&
                             CK(srv->refusedEnvHits() == refused0 + 3) && CK(honest) &&
                             CK(!lowPossible || srv->crashShortfalls() == short0 + 1);
                  A.setOwnState(at3);
                  B.setOwnState(at3);
                  SubState back = at3;
                  back.flags = SubState::Teleported;
                  A.setOwnState(back);
                  B.setOwnState(back);
                  pump([&] { return ada.state.pos[0] == at3.pos[0] && bob.state.pos[0] == at3.pos[0]; }, 2000);
                }
                // tower kill: forged before the destruction, from a refinery that did not shoot, twice -> refused
                const int tk0 = srv->towerKills(), rtk0 = srv->refusedTowerKills();
                const long long bobScore0 = bob.player.score;
                const int bobKills0 = bob.player.kills;
                A.send(encode(TowerKill{3, 0}), Delivery::Reliable);
                pump([&] { return srv->refusedTowerKills() == rtk0 + 1; }, 2000);
                const size_t kb = inbox[1].size();
                A.send(encode(destroyedReport(0, 0x11)), Delivery::Reliable);
                pump([&] { return ada.destroyed; }, 2000);
                A.send(encode(TowerKill{1, 0}), Delivery::Reliable);
                A.send(encode(TowerKill{3, 0}), Delivery::Reliable);
                A.send(encode(TowerKill{3, 0}), Delivery::Reliable);
                pump([&] { return srv->towerKills() == tk0 + 1 && srv->refusedTowerKills() == rtk0 + 3 &&
                                  !typed(1, kb, MsgType::TowerKill).empty(); }, 2000);
                const bool towerKill = srv->towerKills() == tk0 + 1 && srv->refusedTowerKills() == rtk0 + 3 &&
                                       typed(1, kb, MsgType::TowerKill).size() == 1 && bob.player.kills == bobKills0 + 1 &&
                                       bob.player.score >= bobScore0;
                A.setOwnState(at3);  // respawn
                pump([&] { return !ada.destroyed && ada.hasState; }, 2000);
                // the last shot removes the tower for everybody
                const_cast<RefineryPlace&>(t3).ammo = 1;
                const size_t fa3 = inbox[0].size();
                now += 9000;
                pump([&] { return !fires(0, fa3).empty(); }, 2000);
                const auto f3 = fires(0, fa3);
                const bool lastShot = f3.size() == 1 && f3[0].last == 1 && t3.level == 0 && t3.ammo == 0 && t3.upgrades == 0;
                ada.player.city = adaCity0;
                ada.player.cityFlags = adaFlags0;
                // the name: Ada not the owner (2), a name in use (1, any case), a control character (1), Bob's name (0)
                const int rn0 = srv->refusedNames();
                const size_t na = inbox[0].size(), nb = inbox[1].size();
                A.send(encode(RefineryName{3, 0, "Sonne"}), Delivery::Reliable);
                B.send(encode(RefineryName{3, 0, "  Sonne"}), Delivery::Reliable);
                B.send(encode(RefineryName{1, 0, "sONNE"}), Delivery::Reliable);
                B.send(encode(RefineryName{1, 0, std::string("Mo\x01nd")}), Delivery::Reliable);
                pump([&] { return typed(1, nb, MsgType::RefineryName).size() == 3 && !typed(0, na, MsgType::RefineryName).empty(); },
                     2000);
                std::vector<uint8_t> ans;
                for (const auto& m : typed(1, nb, MsgType::RefineryName)) ans.push_back(decodeRefineryName(m)->result);
                const auto aa = typed(0, na, MsgType::RefineryName);
                pump([&] {
                  for (const auto& m : typed(0, na, MsgType::RefineryState))
                    if (auto st = decodeRefineryState(m); st && st->refinery == 3 && st->refName == "Sonne") return true;
                  return false;
                }, 2000);
                bool seen = false;
                for (const auto& m : typed(0, na, MsgType::RefineryState))
                  if (auto st = decodeRefineryState(m); st && st->refinery == 3 && st->refName == "Sonne") seen = true;
                sarac::server::RefineryBoard b3 = rb;
                b3.setRefName(3, "x");
                const bool reloaded3 = sarac::server::loadRefineries(*db, b3);
                const bool named = ans == std::vector<uint8_t>{0, 1, 1} && aa.size() == 1 &&
                                   decodeRefineryName(aa[0])->result == 2 && rb.owner(3).refName == "Sonne" &&
                                   rb.owner(1).refName.empty() && seen && srv->refusedNames() == rn0 + 3 &&
                                   reloaded3 && b3.owner(3).refName == "Sonne";
                // upgrade prices: Ada refused, Bob below level 5 refused, at level 5 stored, echoed and kept
                const int ru0 = srv->refusedUpgradePrices();
                RefineryUpgradePrices up;
                up.refinery = 3;
                up.prices = {200, 210, 300, 800, 400, 450};
                A.send(encode(up), Delivery::Reliable);
                B.send(encode(up), Delivery::Reliable);
                pump([&] { return srv->refusedUpgradePrices() == ru0 + 2; }, 2000);
                const bool unchanged = rb.owner(3).upgradePrices == srv->cityEconomy().params.upgradePrices;
                std::vector<int> raised;
                for (int lv = rf3.level() + 1, j = 0; lv <= 5 && j < int(rf3.places.size()); ++j)
                  if (!rf3.places[size_t(j)].torpedo && !rf3.places[size_t(j)].level) {
                    rf3.places[size_t(j)].level = lv++;
                    raised.push_back(j);
                  }
                const size_t ub = inbox[1].size();
                B.send(encode(up), Delivery::Reliable);
                pump([&] { return !typed(1, ub, MsgType::RefineryUpgradePrices).empty(); }, 2000);
                const auto ue = typed(1, ub, MsgType::RefineryUpgradePrices);
                sarac::server::RefineryBoard b4 = rb;
                b4.setUpgradePrices(3, {});
                const bool reloaded = sarac::server::loadRefineries(*db, b4);
                const bool prices = rf3.level() == 5 && unchanged && reloaded &&
                                    srv->refusedUpgradePrices() == ru0 + 2 && !ue.empty() &&
                                    decodeRefineryUpgradePrices(ue.back())->prices == up.prices &&
                                    rb.owner(3).upgradePrices == std::array<int, 6>{200, 210, 300, 800, 400, 450} &&
                                    b4.owner(3).upgradePrices == rb.owner(3).upgradePrices;
                for (int j : raised) rf3.places[size_t(j)].level = 0;
                // a piece with level 1 installed costs the customer price_1 x base_1 more (FUN_0042a000 / FUN_0042a040)
                bool surcharge = false;
                for (const CatalogItem& ci : srv->gameData().catalog().items)
                  if (!surcharge && ci.upgradeBase[0] > 0 && buyPrice(ci, false) > 0) {
                    const RefineryOrder o{ci.id, 1, 1};
                    const std::array<int, 6> pr{200, 0, 0, 0, 0, 0};
                    surcharge = reftrade::piecePrice(srv->gameData().catalog(), o, 0, &pr) ==
                                reftrade::piecePrice(srv->gameData().catalog(), o, 0, nullptr) + 200L * ci.upgradeBase[0];
                  }
                // refinery bonus: one day for the online players of each city by its share of refineries, stored
                const auto& pp = srv->cityEconomy().params;
                int sum = 0;
                for (int c = 1; c <= 4; ++c) sum += rb.cityCount(c);
                const int bc = bob.player.city;
                const long long expect = sum > 0 && bc >= 1 && bc <= 4
                                             ? std::llround(double(pp.refineryBonus) * 100.0 * rb.cityCount(bc) / sum) : 0;
                const int bacc = bob.player.account, aacc = ada.player.account;
                const size_t mb = inbox[1].size();
                srv->debugRefineryBonus(netWall);
                pump([&] { return !typed(1, mb, MsgType::Money).empty(); }, 2000);
                ada.player.account = aacc;  // her bonus is not part of the account checks below
                std::optional<Money> bm;
                for (const auto& m : typed(1, mb, MsgType::Money)) bm = decodeMoney(m);
                bool rowStored = false;
                for (const auto& row : sarac::server::loadRefineryBonus(*db))
                  rowStored = rowStored || (row.city == bc && row.amount == expect && row.time >= netWall);
                const bool bonus = expect > 0 && bm && bm->kind == 3 && bm->amount == expect &&
                                   bob.player.account == bacc + expect && rowStored;
                // 0x71: all missions of the cities again
                int missions = 0;
                for (int c = 1; c <= CityEconomy::kMissionCities; ++c)
                  for (const auto& m : srv->cityEconomy().city(c).missions) missions += m.ware != 0;
                const size_t ma = inbox[0].size();
                A.send(encodeMissionsRequest(), Delivery::Reliable);
                pump([&] { return int(typed(0, ma, MsgType::CityMission).size()) >= missions && (missions || true); }, 300);
                const bool missionsAgain = int(typed(0, ma, MsgType::CityMission).size()) == missions;
                std::printf("  towers/names (235): friendly %d, shot %d, stored %d, tick %d, shot down %d, last %d, "
                            "name %d, prices %d, markup %d, bonus %d (%lld), missions %d (%d)\n", friendly, fired, ammoStored,
                            paced, towerKill, lastShot, named, prices, surcharge, bonus, expect, missionsAgain, missions);
                stockNet = stockNet && CK(friendly) && CK(fired) && CK(ammoStored) && CK(paced) && CK(towerSim) && CK(crashNet) && CK(towerKill) &&
                           CK(lastShot) && CK(named) && CK(prices) && CK(surcharge) && CK(bonus) && CK(missionsAgain);
              }
              netWall = 1000000;
              A.setOwnState(far);  // back out of reach for the tests below
              B.setOwnState(far);
              pump([&] { return ada.state.pos[0] == far.pos[0] && bob.state.pos[0] == far.pos[0]; }, 2000);
              bob.items.clear();
              ada.items = adaItems0;
              ada.player.account = adaAccount0;
            }
            // A255: owner actions and the mailbox on Bob's refinery 3 - Ada's actions, a sale below level 4,
            // a post from afar, Ada reading the mailbox and a report with a forged line are refused
            bool mailNet = false;
            {
              Server::Session& ada = sess(sa);
              auto boxes3 = [&](size_t who, size_t from) {
                std::vector<RefineryMailbox> v;
                for (size_t i = from; i < inbox[who].size(); ++i)
                  if (peekType(inbox[who][i]) == MsgType::RefineryMailbox) v.push_back(*decodeRefineryMailbox(inbox[who][i]));
                return v;
              };
              const int rm = srv->refusedRefinery();
              size_t ma3 = inbox[0].size(), mb3 = inbox[1].size();
              B.send(encode(RefineryOwnerAction{3, 1, 1}), Delivery::Reliable);  // automatic transport on
              A.send(encode(RefineryOwnerAction{3, 1, 0}), Delivery::Reliable);  // not hers
              B.send(encode(RefineryOwnerAction{3, 0, 0}), Delivery::Reliable);  // sale: level 1 only (needs > 3)
              A.send(encode(RefineryOwnerAction{3, 0, 0}), Delivery::Reliable);  // not hers
              pump([&] { return srv->refusedRefinery() == rm + 3 && rb.owner(3).autoTransport; }, 2000);
              pump([&] {
                const auto b = states(1, mb3), a = states(0, ma3);
                return !b.empty() && b.back().autoTransport == 1 && !a.empty();
              }, 2000);
              const auto sb3 = states(1, mb3), sa3 = states(0, ma3);
              const bool actions = rb.owner(3).autoTransport && rb.owner(3).player == bob.player.index &&
                                   !sb3.empty() && sb3.back().autoTransport == 1 && !sa3.empty() &&
                                   sa3.back().autoTransport == 0 && srv->refusedRefinery() == rm + 3;
              // Ada posts from afar (refused), then at the refinery: Bob's mailbox follows (0x63)
              A.send(encode(RefineryPost{3, "aus der Ferne"}), Delivery::Reliable);
              pump([&] { return srv->refusedRefinery() == rm + 4; }, 2000);
              const RefineryPlace& p3 = rb.refinery(3).places[size_t(owned[2])];
              SubState a3;
              a3.flags = SubState::Teleported;
              a3.pos[0] = wrapWorld(float(p3.x));
              a3.pos[2] = wrapWorld(float(p3.z));
              A.setOwnState(a3);
              pump([&] { return ada.state.pos[0] == a3.pos[0] && ada.state.pos[2] == a3.pos[2]; }, 2000);
              ada.lastPostMs = INT64_MIN;
              mb3 = inbox[1].size();
              A.send(encode(RefineryPost{3, std::string("Guten\x01 Tag")}), Delivery::Reliable);
              pump([&] { return !boxes3(1, mb3).empty(); }, 2000);
              const auto bx = boxes3(1, mb3);
              const bool posted = rb.mailbox(3).size() == 1 && rb.mailbox(3)[0].name == "Ada" &&
                                  rb.mailbox(3)[0].text == "Guten Tag" && !bx.empty() && bx.back().lines.size() == 1;
              // reading: Ada refused, Bob gets it
              RefineryMailbox q;
              q.refinery = 3;
              q.request = true;
              ma3 = inbox[0].size();
              mb3 = inbox[1].size();
              A.send(encode(q), Delivery::Reliable);
              B.send(encode(q), Delivery::Reliable);
              pump([&] { return !boxes3(1, mb3).empty() && srv->refusedRefinery() == rm + 5; }, 2000);
              const bool read = !boxes3(1, mb3).empty() && boxes3(0, ma3).empty();
              // report: a forged time refused, the real one written
              const int rw = srv->reportsWritten();
              B.send(encode(RefineryReport{3, "Spam", {rb.mailbox(3)[0].time + 1}}), Delivery::Reliable);
              B.send(encode(RefineryReport{3, "Spam", {rb.mailbox(3)[0].time}}), Delivery::Reliable);
              pump([&] { return srv->reportsWritten() == rw + 1 && srv->refusedRefinery() == rm + 6; }, 2000);
              const bool reported = srv->reportsWritten() == rw + 1 && srv->refusedRefinery() == rm + 6;
              std::printf("  mailbox: actions %d, message %d, read %d, report %d\n", actions, posted, read, reported);
              mailNet = CK(actions) && CK(posted) && CK(read) && CK(reported);
            }
            // A253: the refinery account - only the owner, a deposit only from the server's credits, never
            // below 0; the loss brings it to the owner (online in the session, offline in the database)
            bool account = false;
            {
              Server::Session& ada = sess(sa);
              auto accAns = [&](size_t who, size_t from) {
                std::vector<RefineryAccount> v;
                for (size_t i = from; i < inbox[who].size(); ++i)
                  if (peekType(inbox[who][i]) == MsgType::RefineryAccount) v.push_back(*decodeRefineryAccount(inbox[who][i]));
                return v;
              };
              const int rr = srv->refusedRefinery();
              bob.player.account = 5000;
              size_t ma2 = inbox[0].size(), mb2 = inbox[1].size();
              A.send(encode(RefineryAccount{1, 0, 100}), Delivery::Reliable);   // not hers
              B.send(encode(RefineryAccount{1, 0, 6000}), Delivery::Reliable);  // more than his credits
              B.send(encode(RefineryAccount{1, 0, 3000}), Delivery::Reliable);  // deposit
              B.send(encode(RefineryAccount{1, 0, -4000}), Delivery::Reliable); // below 0
              pump([&] { return accAns(1, mb2).size() == 3 && accAns(0, ma2).size() == 1; }, 2000);
              const auto ab = accAns(1, mb2);
              const bool booked = ab.size() == 3 && ab[0].kind == 2 && ab[1].kind == 1 && ab[1].amount == 3000 &&
                                  ab[2].kind == 2 && accAns(0, ma2).size() == 1 && accAns(0, ma2)[0].kind == 2 &&
                                  rb.owner(1).account == 3000 && bob.player.account == 2000 &&
                                  srv->refusedRefinery() == rr + 3;
              pump([&] { const auto v = states(1, mb2); return !v.empty() && v.back().refinery == 1; }, 2000);
              const auto sb2 = states(1, mb2), sa2 = states(0, ma2);
              const bool shown = !sb2.empty() && sb2.back().account == 3000 && !sa2.empty() && sa2.back().account == 0;
              // the loss while online: +3000 to his credits
              const RefineryPlace& p1 = rb.refinery(1).places[size_t(owned[0])];
              bs.flags = SubState::Teleported;
              bs.pos[0] = wrapWorld(float(p1.x));
              bs.pos[2] = wrapWorld(float(p1.z));
              B.setOwnState(bs);
              pump([&] { return bob.state.pos[0] == bs.pos[0]; }, 2000);
              bob.lastShotMs = now;
              for (int h = 0; h < 3; ++h) B.send(encode(RefineryDamage{1, uint8_t(owned[0]), 100}), Delivery::Reliable);
              pump([&] { return rb.owner(1).player == 0; }, 2000);
              const bool lostOnline = rb.owner(1).player == 0 && bob.player.account == 5000;
              // deposit 1000 into refinery 2, Bob leaves, Ada destroys its level 1: +1000 in the database
              B.send(encode(RefineryAccount{2, 0, 1000}), Delivery::Reliable);
              pump([&] { return rb.owner(2).account == 1000; }, 2000);
              // A275: Bob destroyed (FUN_004be760(1)) - his beacon with the server's points (before the
              // penalty), home and CityFlags as a deposit for everybody
              bool dropped = false;
              {
                int beaconId = -1;
                for (const CatalogItem& it : srv->gameData().catalog().items)
                  if (beaconId < 0 && sarac::cargo::isBeacon(it)) beaconId = it.id;
                const int dr0 = srv->beaconsDropped();
                const int score = bob.player.score, home = bob.player.city, flags = bob.player.cityFlags & 0x3F;
                B.send(encode(Destroyed{0, CauseCrash, 0}), Delivery::Reliable);
                dropped = pump([&] { return srv->beaconsDropped() == dr0 + 1; }, 2000);
                bool found = false;
                for (const Deposits::Entry& e : srv->deposits().all())
                  found = found || (e.item.id == beaconId && e.item.damage == std::max(score, 0) &&
                                    e.item.packed == (home | flags << 8));
                std::printf("  beacon: dropped %d, values %d (%d)\n", dropped, found, score);
                dropped = CK(beaconId >= 0) && CK(dropped) && CK(found);
              }
              const uint32_t bobIndex = bob.player.index;
              B.leave();
              pump([&] { return srv->station(sb) == nullptr; }, 2000);
              const RefineryPlace& p2 = rb.refinery(2).places[size_t(owned[1])];
              SubState as2;
              as2.flags = SubState::Teleported;
              as2.pos[0] = wrapWorld(float(p2.x));
              as2.pos[2] = wrapWorld(float(p2.z));
              A.setOwnState(as2);
              pump([&] { return ada.state.pos[0] == as2.pos[0]; }, 2000);
              ada.lastShotMs = now;
              for (int h = 0; h < 3; ++h) A.send(encode(RefineryDamage{2, uint8_t(owned[1]), 100}), Delivery::Reliable);
              pump([&] { return rb.owner(2).player == 0; }, 2000);
              PlayerStore pst(*db);
              const auto rec = pst.byIndex(bobIndex);
              const bool lostOffline = rb.owner(2).player == 0 && rec && rec->account == 4000 + 1000;
              std::printf("  account: booked %d, shown %d, loss online %d, offline %d (%d)\n", booked, shown, lostOnline,
                          lostOffline, rec ? rec->account : -1);
              account = CK(booked) && CK(shown) && CK(lostOnline) && CK(lostOffline) && CK(dropped);
              // the original server at the login - the bonus of his city since his exit (1..179 days)
              {
                const auto& pp = srv->cityEconomy().params;
                const int64_t exitT = rec ? rec->lastExitTime : 0;
                const int bc = rec ? rec->city : 0;
                netWall = exitT + 2 * int64_t{pp.bonusSeconds};
                const int aacc = sess(sa).player.account;
                srv->debugRefineryBonus(netWall);
                sess(sa).player.account = aacc;  // Ada online: not part of her account check below
                int64_t expect = 0;
                for (const auto& row : sarac::server::loadRefineryBonus(*db))
                  if (row.city == bc && row.time > exitT) expect += row.amount;
                netWall += 10;
                ts2.push_back(createTransport());
                cl.push_back(std::make_unique<Client>(*ts2.back()));
                inbox.emplace_back();
                cl.back()->start("127.0.0.1:" + std::to_string(cfg.port), "Bob", uint8_t(cfg.gameMode));
                const size_t me = cl.size() - 1;
                pump([&] {
                  for (const auto& m : inbox[me])
                    if (peekType(m) == MsgType::Money && decodeMoney(m)->kind == 3) return true;
                  return false;
                }, 3000);
                std::optional<Money> lb;
                for (const auto& m : inbox[me])
                  if (peekType(m) == MsgType::Money && decodeMoney(m)->kind == 3) lb = decodeMoney(m);
                const auto rec2 = pst.byIndex(bobIndex);
                const bool loginBonus = expect > 0 && lb && lb->amount == expect && rec2 &&
                                        rec2->account == rec->account + expect;
                std::printf("  Login-Bonus: %d (%lld)\n", loginBonus, (long long)expect);
                account = account && CK(loginBonus);
                cl.back()->leave();
                pump([&] { return false; }, 50);
              }
            }
            refineryNet = CK(warLogin) && CK(atWar) && CK(ceaseFire) && CK(towers) && CK(stockNet) && CK(mailNet) && CK(account) && CK(rlogin) && CK(k >= 0) && CK(box1 > 0) && CK(noLaunch) && CK(moving) && CK(far) && CK(noItem) &&
                          CK(order) && CK(launched) && CK(claimed) && CK(restart) && CK(hitRefused) && CK(freed) &&
                          CK(srv->refusedRefinery() == rr0 + 7 + 5 + 7 + 9 + 6 + 3);  // + towers (228) + stock (230) + factory (231) + mailbox (229) + account (227)
          }
        }
        // logout writes the inventory
        A.leave();
        pump([&] { return srv->station(sa) == nullptr; }, 2000);
        if (auto r = ps.find("Ada", cfg.gameMode)) {
          inv::Items back;
          saved = inv::fromText(r->cargoSpace[0], back) && back.size() == 1 && back[0].fill >= usedNow &&  // the good traded away
                  r->account == 4700;  // 5000 + 700 offline money - 1000 traded away: the
                                       // server's account (her test client's reports without the 700 are refused)
        }
        B.leave();
        pump([] { return false; }, 50);
      }
      }
    }
    netCargoOk = rules && same && codec && CK(net) && CK(gotOwn) && CK(grantsKept) && CK(damageKeptOk) && CK(fresh) && CK(refusedArt) && CK(pickOk) &&
                 CK(conservation) &&
                 CK(pickTwice) && CK(pickFar) && CK(artAfterPick) && CK(quietKept) && CK(quietGone) && CK(artBits) && CK(clock) &&
                 CK(lower) && CK(shotQuiet) && CK(saved) && scoreCodec && CK(scores) && CK(chat) && CK(jam) && CK(tradeNet) &&
                 CK(prices) && CK(cityTradeNet) && CK(cityMissionNet) && CK(salaryNet) && CK(scoreNet) && CK(refineryNet) &&
                 CK(refineryScoreNet);
    std::printf("netCargo: sonar artifact %d (life %d ms), damper %d, weapon bay %d, cargo bay %d, %s\n", sonarId, life,
                damperId, weaponBay, cargoBay, netCargoOk ? "ok" : "FAIL");
  }
}
