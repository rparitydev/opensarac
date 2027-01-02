// Self test: combat between players and its online relay
#include "core/math_constants.h"
#include "selftest/common.h"

void runNetCombat() {
  // combat between players: hit relay with sight check, exit causes and statistics after the original
  // the original server, kill notice, team counters every 20 s in team combat, arenas
  if (section({"combat"})) {
    using namespace sarac::net;
    using namespace sarac::server;
    Hits h{5, {{DamageKind::LightTorpedo, 0, 3, 200}, {DamageKind::City, 2, 31, 255}}};
    auto hd = decodeHits(encode(h, false), false);
    auto ht = decodeHits(encode(h, true), true);
    // origin 3 = mine
    Hits badO{5, {{DamageKind::LightTorpedo, 4, 0, 1}}}, badV{5, {{DamageKind::LightTorpedo, 0, 32, 1}}}, none{5, {}};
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
        NetRig rig(3);
        auto& db = rig.db;
        auto& srv = rig.srv;
        bool up = rig.start(cfg, 20000);
        auto& ts2 = rig.ts;
        auto& cs = rig.cl;
        auto& inbox = rig.inbox;
        auto& now = rig.now;
        auto& step = rig.step;
        auto pump = [&](auto done, int limit) { return rig.pump(done, limit); };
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
          Hits shot{sb, {{DamageKind::LightTorpedo, 1, 0, 120}}};
          A.send(encode(shot, false), Delivery::Reliable);
          relay = pump([&] { return find(1, MsgType::HitsTaken).has_value(); }, 2000);
          if (relay) {
            auto got = decodeHits(*find(1, MsgType::HitsTaken), true);
            relay = got && got->station == sa && got->entries == shot.entries;
          }
          Hits farShot{sc, {{DamageKind::LightTorpedo, 0, 0, 50}}};
          A.send(encode(farShot, false), Delivery::Reliable);
          farDrop = pump([&] { return srv->refusedHits() == 1; }, 2000) && !find(2, MsgType::HitsTaken);
          // stepInfo entries travel with the state (entries beyond the sight range dropped, A215); 0x0F relayed to the
          // stations within sight only
          SubState sw;
          sw.pos[0] = xs[0];
          sw.weapons = {{WeaponType::LightTorpedo, 5, {2000, 0, 0}, 0, 0, 3000, 6000},
                        {WeaponType::Harpoon, 6, {200000, 0, 0}, 0, 0, 0, 0}};
          A.setOwnState(sw);
          weapons = pump([&] {
            auto o = B.others().find(sa);
            return o != B.others().end() && o->second.state.weapons.size() == 1;
          }, 3000) && B.others().at(sa).state.weapons[0].id == 5 && srv->droppedWeapons() >= 1;
          A.send(encode(WeaponEnded{0, WeaponType::LightTorpedo, 5, {2500, 0, 0}}), Delivery::Reliable);
          ended = pump([&] { return find(1, MsgType::WeaponEnded).has_value(); }, 2000) && !find(2, MsgType::WeaponEnded);
          if (ended) {
            auto e = decodeWeaponEnded(*find(1, MsgType::WeaponEnded));
            ended = e && e->station == sa && e->type == WeaponType::LightTorpedo && e->id == 5 && e->pos[0] == 2500;
          }
          // A215: a forged end far from any reported weapon and the submarine is refused (no mines go off
          // there); a new shock torpedo entry without a shock launcher in the server's inventory is dropped, with it
          // relayed
          {
            for (auto& ib : inbox) ib.clear();
            const int we0 = srv->refusedWeaponEnds(), wr0 = srv->refusedWeapons();
            A.send(encode(WeaponEnded{0, WeaponType::LightTorpedo, 9, {60000, 0, 0}}), Delivery::Reliable);
            const bool forged = pump([&] { return srv->refusedWeaponEnds() == we0 + 1; }, 2000);
            Server::Session& sA = *const_cast<Server::Session*>(srv->station(sa));
            sA.items.clear();
            SubState sh = sw;
            sh.weapons = {{WeaponType::ShockTorpedo, 11, {2000, 0, 0}, 0, 0, 3000, 6000}};
            A.setOwnState(sh);
            const bool noShock = pump([&] { return srv->refusedWeapons() == wr0 + 1; }, 3000);
            for (const CatalogItem& it : cat.items)
              if (it.launcher && it.ammoType == 2) {
                sA.items.push_back(inv::Item{0, it.id, 2, -1, -1, 0, 0, 0});
                break;
              }
            sh.weapons = {{WeaponType::ShockTorpedo, 12, {2100, 0, 0}, 0, 0, 3000, 6000}};
            A.setOwnState(sh);
            const bool shock = pump([&] {
              auto o = B.others().find(sa);
              return o != B.others().end() && !o->second.state.weapons.empty() &&
                     o->second.state.weapons[0].type == WeaponType::ShockTorpedo;
            }, 3000);
            // A289: the flight rules - a shock torpedo appearing 30000 cm away from the SARAC is dropped; a
            // type 1 far away only once per tower shot the server fired at this station (TowerFire)
            const int wf0 = srv->refusedWeaponFlights();
            sh.weapons = {{WeaponType::ShockTorpedo, 13, {31000, 0, 0}, 0, 0, 3000, 6000}};
            A.setOwnState(sh);
            const bool farLaunch = pump([&] { return srv->refusedWeaponFlights() == wf0 + 1; }, 3000) &&
                                   srv->weaponVerdicts(WeaponVerdict::Launch) >= 1;
            sA.towerShots.push_back({0, now});
            sh.weapons = {{WeaponType::LightTorpedo, 14, {31000, 0, 0}, 0, 0, 3000, 6000}};
            A.setOwnState(sh);
            const bool towerLaunch = pump([&] {
              auto o = B.others().find(sa);
              return o != B.others().end() && !o->second.state.weapons.empty() && o->second.state.weapons[0].id == 14;
            }, 3000) && srv->refusedWeaponFlights() == wf0 + 1;
            sh.weapons = {{WeaponType::LightTorpedo, 14, {31100, 0, 0}, 0, 0, 3000, 9000},
                          {WeaponType::LightTorpedo, 15, {32000, 0, 0}, 0, 0, 3000, 6000}};
            A.setOwnState(sh);
            const bool secondTower = pump([&] { return srv->refusedWeaponFlights() == wf0 + 2; }, 3000);
            ended = ended && CK(forged) && CK(noShock) && CK(shock) && CK(farLaunch) && CK(towerLaunch) &&
                    CK(secondTower) && CK(!find(1, MsgType::WeaponEnded));
            // A215: damage type 0x13 (shock) needs the shock launcher, 2 the heavy one (forged: refused,
            // not relayed); a leaving player's torpedo that has not ended sets off the mines where it flies (0x01)
            for (auto& ib : inbox) ib.clear();
            const int rh0 = srv->refusedHits();
            A.send(encode(Hits{sb, {{DamageKind::HeavyTorpedo, 1, 0, 20}}}, false), Delivery::Reliable);
            const bool noHeavy = pump([&] { return srv->refusedHits() == rh0 + 1; }, 2000) &&
                                 !find(1, MsgType::HitsTaken);
            A.send(encode(Hits{sb, {{DamageKind::ShockTorpedo, 1, 0, 20}}}, false), Delivery::Reliable);
            bool shockHit = pump([&] { return find(1, MsgType::HitsTaken).has_value(); }, 2000);
            if (shockHit) {
              auto h = decodeHits(*find(1, MsgType::HitsTaken), true);
              shockHit = h && h->entries.size() == 1 && h->entries[0].kind == DamageKind::ShockTorpedo &&
                         srv->refusedHits() == rh0 + 1;
            }
            // A215: the harpoon (type 3) hurts a SARAC only as the guided one (upgrade 4): forged without a
            // harpoon launcher and with a plain one refused, with the guided one relayed
            bool harpoonHit = false;
            {
              for (auto& ib : inbox) ib.clear();
              A.send(encode(Hits{sb, {{DamageKind::Harpoon, 1, 0, 20}}}, false), Delivery::Reliable);
              const bool noLauncher = pump([&] { return srv->refusedHits() == rh0 + 2; }, 2000);
              size_t hl = sA.items.size();
              for (const CatalogItem& it : cat.items)
                if (it.launcher && it.ammoType == 6) {
                  sA.items.push_back(inv::Item{1, it.id, 2, -1, -1, 0, 0, 0});
                  break;
                }
              A.send(encode(Hits{sb, {{DamageKind::Harpoon, 1, 0, 20}}}, false), Delivery::Reliable);
              const bool plain = hl < sA.items.size() && pump([&] { return srv->refusedHits() == rh0 + 3; }, 2000);
              if (hl < sA.items.size()) sA.items[hl].upgrades = 1 << 4;
              A.send(encode(Hits{sb, {{DamageKind::Harpoon, 1, 0, 20}}}, false), Delivery::Reliable);
              bool guided = pump([&] { return find(1, MsgType::HitsTaken).has_value(); }, 2000);
              if (guided) {
                auto h = decodeHits(*find(1, MsgType::HitsTaken), true);
                guided = h && h->entries.size() == 1 && h->entries[0].kind == DamageKind::Harpoon &&
                         srv->refusedHits() == rh0 + 3;
              }
              harpoonHit = CK(noLauncher) && CK(plain) && CK(guided);
            }
            MineSim gm;
            gm.fixed = gm.settled = true;
            gm.pos = {1000, 0, -20000};
            gm.damage = 10;
            const size_t nm0 = srv->mineField().mines().size();
            srv->mineField().lay(sa, 1, gm);
            sA.state.weapons = {{WeaponType::LightTorpedo, 40, {1000, 0, -20000}, 0, 0, 0, 3000},
                                {WeaponType::Harpoon, 41, {1000, 0, -20000}, 0, 0, 0, 3000}};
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
            mineHit = h && h->station == sa && h->entries.size() == 1 && h->entries[0].kind == DamageKind::LyingMine &&
                      h->entries[0].amount == 40 && !find(2, MsgType::MineGone);
          }
          // A220: the server checks with the client's rules - ramming limited by the reported speeds, the
          // 3000-ms lock, docking only with both devices and the computed pose, noise and capsule bit corrected
          {
            for (auto& ib : inbox) ib.clear();
            const int refused0 = srv->refusedHits();
            // standing still: no damage
            A.send(encode(Hits{sb, {{DamageKind::Collision, 0, 0, 30}}}, false), Delivery::Reliable);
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
            A.send(encode(Hits{sb, {{DamageKind::Collision, 0, 0, 30}}}, false), Delivery::Reliable);
            // within 3000 ms: locked
            A.send(encode(Hits{sb, {{DamageKind::Collision, 0, 0, 30}}}, false), Delivery::Reliable);
            srvRam = pump([&] { return find(1, MsgType::HitsTaken).has_value() && srv->refusedHits() == refused0 + 2; },
                          2000);
            if (srvRam) {
              auto h = decodeHits(*find(1, MsgType::HitsTaken), true);
              const RamVerdict rv = ramVerdict(srv->station(sa)->state, *srv->mineField().ship(0),
                                               srv->station(sb)->state, *srv->mineField().ship(0));
              srvRam = h && h->station == sa && h->entries.size() == 1 && h->entries[0].kind == DamageKind::Collision &&
                       h->entries[0].amount == 30 && h->entries[0].value == rv.face && rv.contact && rv.limit >= 30;
              // A292: the rammer's own damage from the same impact (front 30, else 30 / 4) is expected
              // from A (EnvHit 3 naming B) - a report at another station does not match, A's own report does
              const int own = rv.face == 1 ? 30 : 30 / 4;
              const bool expected = CK(srv->crashesProven() == ownProven0 + 1);
              A.send(encode(EnvHit{3, uint8_t((sb + 1) & 0xFF), DamageKind::Collision, 1, uint8_t(own)}),
                     Delivery::Reliable);
              pump([&] { return false; }, 50);
              const bool other = CK(srv->crashesConfirmed() == ownConf0);
              A.send(encode(EnvHit{3, uint8_t(sb & 0xFF), DamageKind::Collision, 1, uint8_t(own)}), Delivery::Reliable);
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
    int sd[3], up[3], fw[3];
    subAxesRad(own.yaw, own.pitch, own.roll, sd, up, fw);
    const Vec3 fwd{float(fw[0]) / 1024, float(fw[1]) / 1024, float(fw[2]) / 1024};
    RemoteSubs::View v;
    v.station = 7;
    v.pos = own.pos + fwd * 4000.0f;
    v.yaw = own.yaw + kPiF;  // facing the shooter: the torpedo hits its front
    v.fresh = true;
    std::vector<uint16_t> fb(640 * 480, 0);
    auto fire = [&](bool fresh) {
      RemoteSubs::View x = v;
      x.fresh = fresh;
      world.setRemoteSubs({x});
      world.draw(fb.data());  // loads the model of the ship class
      world.takeRemoteHits();
      world.debugFireTorpedo(own.pos + fwd * 600.0f, fwd, 100);
      std::vector<World::RemoteHit> hits;
      for (int i = 0; i < 300 && hits.empty(); ++i) {
        world.update(0.02f);
        for (auto& h : world.takeRemoteHits()) hits.push_back(h);
      }
      return hits;
    };
    const auto hits = fire(true);
    // torpedo of the player: damage type +0x20C = 1 (FUN_00524470(name, 1, ..))
    const bool direct = hits.size() == 1 && hits[0].station == 7 && hits[0].amount == 100 &&
                        hits[0].kind == DamageKind::LightTorpedo && hits[0].origin == 1 && hits[0].zone == 1;
    const auto stale = fire(false);
    const int life0 = world.lifePercent();
    world.applyRemoteHit(7, "Gegner", DamageKind::Collision, 1, 40);
    const int life1 = world.lifePercent();
    const std::string msg = world.popMessage();
    uint16_t shooter = 99;
    const bool notYet = !world.takeDestroyedReport(shooter);
    for (int i = 0; i < 200 && !world.destroyed(); ++i)
      world.applyRemoteHit(9, "Zweiter", DamageKind::Collision, 1 + i % 6, 255);
    DamageKind dtype = DamageKind::Silent;
    const bool report = world.destroyed() && world.takeDestroyedReport(shooter, dtype) && shooter == 9 &&
                        dtype == DamageKind::Collision && !world.takeDestroyedReport(shooter);
    const bool applied = life1 < life0 && msg.find("Gegner " + world.text(39)) != std::string::npos && notYet;
    // Net_SendDestroyed FUN_004ab7e0: exit code from shooter and damage type
    using sarac::net::destroyedReport;
    const bool causes =
        destroyedReport(9, DamageKind::Collision).cause == 0x0F &&
        destroyedReport(9, DamageKind::LightTorpedo).cause == 0x10 &&
        destroyedReport(9, DamageKind::LyingMine).cause == 0x10 &&
        destroyedReport(0, DamageKind::LyingMine).cause == 0x13 &&
        destroyedReport(0, DamageKind::Animal).cause == 0x12 && destroyedReport(0, DamageKind::City, 3).cause == 0x11 &&
        destroyedReport(0, DamageKind::City, 3).city == 3 &&
        destroyedReport(0, DamageKind::EnergyDrain).cause == 0x15 &&
        destroyedReport(0, DamageKind::Tower).cause == 0x14 && destroyedReport(0, DamageKind::Oxygen).cause == 0x0E &&
        destroyedReport(0, DamageKind::Collision).cause == 0x0E &&
        destroyedReport(0, DamageKind::DepthCharge).cause == 0x0E && destroyedReport(0, DamageKind::Tower).shooter == 0;
    netCombatOk = CK(direct) && CK(stale.empty()) && CK(applied) && CK(report) && CK(causes);
    std::printf("netCombat: hit %zu (zone %d, %d), life %d -> %d, shooter %u %s\n", hits.size(),
                hits.empty() ? -1 : hits[0].zone, hits.empty() ? -1 : hits[0].amount, life0, life1, shooter,
                netCombatOk ? "ok" : "FAIL");
  }
}
