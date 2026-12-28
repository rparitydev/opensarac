// Self test: cargo, artefacts, seabed objects, trade, scores and the stored game online
#include "selftest/net_cargo.h"

void runNetCargo() {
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
      NetRig rig(2);
      auto& db = rig.db;
      auto& srv = rig.srv;
      bool up = rig.start(cfg, 30000, "opensarac_netreports_", true);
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
        auto& ts2 = rig.ts;
        auto& cl = rig.cl;
        auto& inbox = rig.inbox;
        auto pump = [&](auto done, int limit) { return rig.pump(done, limit); };
        auto last = [&](size_t k) -> std::optional<CargoState> {
          for (auto it = inbox[k].rbegin(); it != inbox[k].rend(); ++it)
            if (peekType(*it) == MsgType::CargoState) return decodeCargoState(*it);
          return std::nullopt;
        };
        auto count = [&](size_t k) {
          return std::count_if(inbox[k].begin(), inbox[k].end(),
                               [](const auto& m) { return peekType(m) == MsgType::CargoState; });
        };
        // F37: the city members (0x0E) come only with the login answer, so Bob logs in after Ada is online (both at
        // once, Bob's login could be handled first under load: Ada not yet online in his members)
        const char* names[] = {"Ada", "Bob"};
        for (int i = 0; i < 2; ++i) {
          ts2.push_back(createTransport());
          cl.push_back(std::make_unique<Client>(*ts2.back()));
        }
        Client &A = *cl[0], &B = *cl[1];
        A.start("127.0.0.1:" + std::to_string(cfg.port), names[0], uint8_t(cfg.gameMode));
        pump([&] { return A.state() == Client::State::Online; }, 3000);
        B.start("127.0.0.1:" + std::to_string(cfg.port), names[1], uint8_t(cfg.gameMode));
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
            CargoSession part{rig, cfg, gd, A, B, sa, sb, bob, bs, sess};
            cargoRefineries(part, refineryNet, refineryScoreNet);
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
