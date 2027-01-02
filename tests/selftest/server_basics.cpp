// Self test: database, protocol, server, accounts, sub states, remote submarines
#include "core/math_constants.h"
#include "selftest/common.h"

#include "server/args.h"

void runServerBasics() {
  // server database: portable interface, SQLite backend, schema v1 after the original tables
  if (section({"db"})) {
    using namespace sarac::db;
    using sarac::server::PlayerStore;
    bool unknown = false, migrated = false, created = false, found = false, updated = false, cargo = false,
         credit = false, kills = false, money = false, top = false, rollback = false, removed = false,
         persist = false, newer = false, inGame = false;
    try {
      try { open("postgresql://localhost/x"); } catch (const Error&) { unknown = true; }
      auto c = open("sqlite::memory:");
      migrate(*c);
      migrate(*c);  // idempotent
      migrated = storedSchemaVersion(*c) == schemaVersion() && schemaVersion() >= 1;
      PlayerStore ps(*c);
      auto a = ps.create("Alpha", "alpha", 10, 1);
      auto b = ps.create("Beta", "beta", 10, 1);
      auto x = ps.create("Alpha", "alpha", 0x82, 2);
      created = a.index == 1 && b.index == 2 && x.index == 3 && ps.count() == 3;
      auto fa = ps.find("Alpha", 10);
      found = fa && fa->index == 1 && fa->inGame && fa->chatChannels[1] == 20 && fa->cargoSpace[0] == " " &&
              !ps.find("Gamma", 10) && ps.find("Alpha", 0x82)->index == 3;
      fa->city = 2; fa->rank = 3; fa->score = 5000; fa->account = 1234; fa->downed = 4; fa->orgX = -77;
      fa->lastExitTime = 1000; fa->salaryTime = 5555; fa->chatChannels = {1, 990, 783, 7}; fa->inGame = false;
      ps.update(*fa);
      auto ra = ps.byIndex(1);
      updated = ra && ra->city == 2 && ra->rank == 3 && ra->score == 5000 && ra->downed == 4 && ra->orgX == -77 &&
                ra->salaryTime == 5555 && ra->chatChannels[1] == 990 && !ra->inGame && ra->name == "Alpha";
      ps.updateCargo(2, 99, {"a", "bb", "", "dddd"});
      auto rb = ps.byIndex(2);
      cargo = rb && rb->account == 99 && rb->cargoSpace[1] == "bb" && rb->cargoSpace[3] == "dddd";
      ps.addAccount(2, 1);
      credit = ps.byIndex(2)->account == 100;
      ps.addKillsScore(2, 2500);
      kills = ps.byIndex(2)->kills == 1 && ps.byIndex(2)->score == 2500;
      ps.addMoneyTransaction({2, 4, 26000, 777, "Transport"});
      ps.addMoneyTransaction({2, 5, 7500, 778, "Sold"});
      auto mt = ps.moneyTransactions(2);
      money = mt.size() == 2 && mt[0].amount == 26000 && mt[1].name == "Sold" && ps.moneyTransactions(1).empty();
      auto ts = ps.topScores(PlayerStore::TopBy::Score, 10, 19, 10);
      top = ts.size() == 2 && ts[0].name == "Alpha" && ts[1].score == 2500 &&
            ps.topScores(PlayerStore::TopBy::Kills, 10, 19, 10).size() == 1;
      {
        Transaction t(*c);
        ps.addAccount(2, 1000000);
      }  // no commit -> rolled back
      rollback = ps.byIndex(2)->account == 100;
      inGame = ps.nameInGame("Beta") && ps.nameInGame("Alpha") && !ps.nameInGame("Gamma");  // Alpha: mode 0x82 record
      ps.markAllNotInGame();
      inGame = inGame && !ps.nameInGame("Beta") && !ps.nameInGame("Alpha");
      // Alpha (10) left at t = 1000, the others at 0: remove before 500 -> Beta + Alpha(0x82) incl. money records
      removed = ps.removeInactive(500) == 2 && ps.count() == 1 && ps.moneyTransactions(2).empty();
      // file database survives a reopen; a newer schema is refused
      const auto file = tmpDir() / ("opensarac_dbtest_" + std::to_string(sysPid()) + ".db");
      std::filesystem::remove(file);
      {
        auto f = open("sqlite:" + file.string());
        migrate(*f);
        PlayerStore(*f).create("Delta", "delta", 10, 1);
      }
      {
        auto f = open("sqlite:" + file.string());
        migrate(*f);
        auto d = PlayerStore(*f).find("Delta", 10);
        persist = d && d->index == 1 && PlayerStore(*f).create("Eps", "eps", 10, 1).index == 2;
        f->run("UPDATE SchemaVersion SET Version = ?", {int64_t{schemaVersion() + 1}});
        try { migrate(*f); } catch (const Error&) { newer = true; }
      }
      for (const char* ext : {"", "-wal", "-shm"}) std::filesystem::remove(file.string() + ext);
    } catch (const std::exception& e) {
      std::printf("db exception: %s\n", e.what());
    }
    dbOk = CK(unknown) && CK(migrated) && CK(created) && CK(found) && CK(updated) && CK(cargo) && CK(credit) &&
           CK(kills) && CK(money) && CK(top) && CK(rollback) && CK(inGame) && CK(removed) && CK(persist) && CK(newer);
    std::printf("db: schema v%d, sqlite players/money/top/transactions/migration %s\n", schemaVersion(), dbOk ? "ok" : "FAIL");
  }
  // transport: GameNetworkingSockets over UDP on localhost, server and client in one process
  if (section({"transport"})) {
    using namespace sarac::net;
    bool init = false, listening = false, connected = false, reliable = false, unreliable = false, large = false,
         order = false, closed = false, badAddr = false;
    std::string err;
    init = initNetworking(&err);
    if (init) {
      {
        auto server = createTransport(), client = createTransport();
        // fixed port required: try a few in a per-process range (parallel shards / other programs may hold one)
        for (int k = 0; k < 32 && !listening; ++k) {
          const auto port = static_cast<uint16_t>(30000 + (sysPid() % 1000) * 16 + k);
          listening = server->listen(port, k == 31 ? &err : nullptr) && server->listenPort() == port;
          if (!listening) server = createTransport();
        }
        badAddr = client->connect("not an address", nullptr) == 0;
        const ConnId c = listening ? client->connect("127.0.0.1:" + std::to_string(server->listenPort()), &err) : 0;
        ConnId sc = 0;  // server side handle
        bool cConn = false, sConn = false;
        std::vector<Event> se, ce;
        auto pump = [&](auto done) {
          for (int i = 0; i < 3000 && !done(); ++i) {
            server->poll(se);
            client->poll(ce);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
          }
          return done();
        };
        pump([&] {
          for (auto& e : se) if (e.type == Event::Type::Connected) { sConn = true; sc = e.conn; }
          for (auto& e : ce) if (e.type == Event::Type::Connected && e.conn == c) cConn = true;
          se.clear(); ce.clear();
          return sConn && cConn;
        });
        connected = c != 0 && sConn && cConn;
        if (connected) {
          // reliable both directions, in order; one unreliable; one 200 kB reliable message (fragmented)
          for (uint8_t k = 0; k < 20; ++k) client->send(c, std::vector<uint8_t>{1, k}, Delivery::Reliable);
          client->send(c, std::vector<uint8_t>{2, 42}, Delivery::Unreliable);
          std::vector<uint8_t> big(200000);
          for (size_t k = 0; k < big.size(); ++k) big[k] = static_cast<uint8_t>(k * 7);
          server->send(sc, big, Delivery::Reliable);
          server->send(sc, std::vector<uint8_t>{3, 1}, Delivery::Reliable);
          std::vector<uint8_t> got;
          int unrel = 0;
          bool gotBig = false, gotAfter = false;
          pump([&] {
            for (auto& e : se) {
              if (e.type != Event::Type::Message || e.conn != sc) continue;
              if (e.data.size() == 2 && e.data[0] == 1) got.push_back(e.data[1]);
              if (e.data.size() == 2 && e.data[0] == 2 && e.data[1] == 42) ++unrel;
            }
            for (auto& e : ce) {
              if (e.type != Event::Type::Message || e.conn != c) continue;
              if (e.data == big) gotBig = true;
              else if (e.data == std::vector<uint8_t>{3, 1}) gotAfter = gotBig;  // after the big one
            }
            se.clear(); ce.clear();
            return got.size() == 20 && gotAfter && unrel > 0;
          });
          reliable = got.size() == 20;
          order = true;
          for (size_t k = 0; k < got.size(); ++k) order = order && got[k] == k;
          unreliable = unrel == 1;
          large = gotBig && gotAfter;
          client->close(c, "bye");
          bool disc = false;
          pump([&] {
            for (auto& e : se) if (e.type == Event::Type::Disconnected && e.conn == sc) disc = true;
            se.clear();
            return disc;
          });
          closed = disc;
        }
      }
      shutdownNetworking();
    }
    if (!err.empty()) std::printf("transport: %s\n", err.c_str());
    transportOk = CK(init) && CK(listening) && CK(badAddr) && CK(connected) && CK(reliable) && CK(order) && CK(unreliable) &&
            CK(large) && CK(closed);
    std::printf("transport: GameNetworkingSockets loopback connect/reliable/unreliable/200 kB/close %s\n", transportOk ? "ok" : "FAIL");
  }
  // protocol: versioned message format, strict decoding, network clock like the original's server time
  // the program version comes from project(VERSION ...) and is the same in every program
  if (section({"version"})) {
    char want[32];
    std::snprintf(want, sizeof want, "%d.%d.%d", OPENSARAC_VERSION_MAJOR, OPENSARAC_VERSION_MINOR, OPENSARAC_VERSION_PATCH);
    versionOk = CK(std::strcmp(OPENSARAC_VERSION, want) == 0) && CK(OPENSARAC_VERSION_MAJOR >= 1);
    std::printf("version: %s %s\n", OPENSARAC_VERSION, versionOk ? "OK" : "FAIL");
  }
  // language editions (core/edition.h) and the own texts (core/own_texts.h, config/lang): names, choice, placeholders,
  // UTF-8 -> code page, both language files with the same keys (A300, A301)
  if (section({"edition"})) {
    const bool names = CK(editionFileName("TEXT\\TEXTS.TXT", Edition::German) == "TEXT\\TEXTS.GXT") &&
                       CK(editionFileName("trn\\devices.txt", Edition::Japanese) == "trn\\devices.jxt") &&
                       CK(editionFileName("TRN\\SARAC00.KLP", Edition::German) == "TRN\\SARAC00.GLP") &&
                       CK(editionFileName("TEXT\\TEXTS.TXT", Edition::English) == "TEXT\\TEXTS.TXT") &&
                       CK(editionFileName("DLG\\A.B\\NOEXT", Edition::German) == "DLG\\A.B\\NOEXT") &&
                       CK(editionSuffixName("CABIN\\SARACC.CB$", Edition::German) == "CABIN\\SARACCG.CB$") &&
                       CK(editionSuffixName("cabin\\sarac.cbn", Edition::Japanese) == "cabin\\saracj.cbn") &&
                       CK(localizedCompiledName("DLG\\LOGIN\\ENTER.DLG", Edition::German) == "DLG\\LOGIN\\ENTER.GL$") &&
                       CK(localizedCompiledName("DLG\\LOGIN\\ENTER.DLG", Edition::English) == "DLG\\LOGIN\\ENTER.DL$");
    const bool parse = CK(parseEdition("DE") == Edition::German) && CK(parseEdition("english") == Edition::English) &&
                       CK(parseEdition("ja") == Edition::Japanese) && CK(!parseEdition("xx"));
    auto empty = Vfs::empty();  // no data: nothing present, the user's choice is reported as missing
    const EditionChoice none = chooseEdition(*empty, std::nullopt), forced = chooseEdition(*empty, Edition::German);
    const bool choice = CK(none.present.empty()) && CK(none.edition == Edition::English) && CK(none.missing) &&
                        CK(forced.overridden) && CK(forced.edition == Edition::German);
    OwnTexts t;
    t.addContent("# c\nhint.a = Schleuse {1}: {2} m{3}\nq = \"  - x \"\nu = Au\xC3\x9F" "en \xE2\x82\xAC\n");
    const bool texts = CK(t.get("hint.a", {"Gabriel", "12"}) == "Schleuse Gabriel: 12 m") &&
                       CK(t.get("q") == "  - x ") && CK(t.get("u") == "Au\xDF" "en ?") && CK(t.get("nope") == "[nope]");
    OwnTexts en, de;
    const std::filesystem::path dir = ownTextDir(nullptr);
    const bool files = CK(en.load(dir, "en")) && CK(de.load(dir, "de")) && CK(en.size() >= 10);
    bool sameKeys = files;
    if (files) {  // every English key is translated (de.cfg alone, without the English fallback)
      OwnTexts deOnly;
      std::ifstream f(dir / "de.cfg", std::ios::binary);
      std::string c((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
      sameKeys = CK(deOnly.addContent(c) == int(en.size())) && CK(de.size() == en.size()) &&
                 CK(de.get("hint.dock.ahead") == "voraus") && CK(en.get("hint.dock.ahead") == "ahead");
    }
    editionOk = names && parse && choice && texts && files && sameKeys;
    std::printf("edition: names %d parse %d choice %d texts %d files %d (%zu keys, %s) same keys %d %s\n", names, parse,
                choice, texts, files, en.size(), dir.string().c_str(), sameKeys, editionOk ? "OK" : "FAIL");
  }
  // the edition of the user's data (German release): detected from the files, its names and dialogs load, the
  // artifact names come from the EXE in the edition's language
  if (section({"editionData"})) {
    const EditionChoice ch = chooseEdition(*vfs, std::nullopt);
    const Catalog cat = loadCatalog(*vfs);
    std::string shield;
    for (const CatalogItem& it : cat.items)
      if (it.keyword == "SHIELD_ARTIFACT") shield = it.artifactName;
    std::string en;
    char c = 0;
    for (uint32_t va = 0x5a7dd4; en.size() < 16 && vfs->readExe(va, &c, 1) && c; ++va) en += c;
    editionDataOk = CK(ch.present.size() == 1) && CK(ch.edition == Edition::German) && CK(!ch.missing) &&
                    CK(vfs->edition() == Edition::German) && CK(vfs->local("CITY\\RANKS.TXT") == "CITY\\RANKS.GXT") &&
                    CK(loadDialog(*vfs, "DLG\\LOGIN\\SEL_CITY.DLG").has_value()) && CK(shield == "SCHILD") &&
                    CK(en == "SHIELD") && CK(!cat.items.empty());
    std::printf("editionData: %s; shield artifact '%s' (English '%s') %s\n", ch.describe().c_str(), shield.c_str(),
                en.c_str(), editionDataOk ? "OK" : "FAIL");
  }
  // A306: a refused version says who has to update - the text of 1.0.0 / 1.0.1 servers and of newer ones with the
  // download page; addresses the player would read are only plain https ones
  if (section({"versionNote"})) {
    using namespace sarac::net;
    const auto old = parseVersionReject("protocol version 52 (OpenSARAC 1.0.1)");
    const auto now = parseVersionReject(versionRejectText(60, "2.0.0", "https://example.org/opensarac"));
    const bool parse = CK(old && old->protocol == 52 && old->program == "1.0.1" && old->download.empty()) &&
                       CK(now && now->protocol == 60 && now->program == "2.0.0" &&
                          now->download == "https://example.org/opensarac") &&
                       CK(!parseVersionReject("wrong game")) && CK(!parseVersionReject("protocol version x")) &&
                       CK(!parseVersionReject("protocol version 9 (OpenSARAC 1.0<b>)"));
    auto url = [](const std::string& u) {
      const auto v = parseVersionReject("protocol version 9 (OpenSARAC 1.0.0); download: " + u);
      return v ? v->download : std::string("?");
    };
    const bool unsafe = CK(url("http://example.org").empty()) && CK(url("https://a b").empty()) &&
                        CK(url("https://" + std::string(200, 'a')).empty()) && CK(url("https://\xE4.org").empty()) &&
                        CK(url("javascript:alert(1)").empty()) && CK(url("https://ok.example/x") == "https://ok.example/x");
    using Note = std::vector<FrontEnd::NoteLine>;
    auto keys = [](const Note& n) {
      std::string k;
      for (const auto& l : n) k += l.key + (l.args.empty() ? "" : "(" + l.args[0] + ")") + ";";
      return k;
    };
    const Note newer = OnlineSession::versionNote(versionRejectText(60, "2.0.0", "https://example.org/dl"), 53, "1.0.2");
    const Note older = OnlineSession::versionNote("protocol version 52 (OpenSARAC 1.0.1)", 53, "1.0.2");
    const Note same = OnlineSession::versionNote(versionRejectText(53, "1.0.2", ""), 53, "1.0.2");
    const Note other = OnlineSession::versionNote("bad magic", 53, "1.0.2");
    const bool notes = CK(keys(newer) == "login.update(2.0.0);login.download(https://example.org/dl);") &&
                       CK(newer[0].args.size() == 2 && newer[0].args[1] == "1.0.2") &&
                       CK(keys(older) == "login.older(1.0.1);login.download(" OPENSARAC_RELEASES_URL ");") &&
                       CK(keys(same) == "login.version;") && CK(keys(other) == "login.version;");
    // the own texts take the versions (both languages have every key: section edition)
    OwnTexts en;
    const bool texts = CK(en.load(ownTextDir(nullptr), "en")) &&
                       CK(en.get("login.update", std::vector<std::string>{"2.0.0", "1.0.2"}) ==
                          "Server: OpenSARAC 2.0.0, yours: 1.0.2. Please update:") &&
                       CK(en.has("login.older") && en.has("login.download"));
    versionNoteOk = parse && unsafe && notes && texts;
    std::printf("versionNote: parse, unsafe addresses, who updates, texts %s\n", versionNoteOk ? "ok" : "FAIL");
  }
  if (section({"protocol"})) {
    using namespace sarac::net;
    Hello h;
    h.name = "Kapitän Nemo";
    h.gameMode = 10;
    h.arena = 7;  // v40
    auto hd = decodeHello(encode(h));
    const bool roundtrip = hd && hd->magic == kProtocolMagic && hd->version == kProtocolVersion && hd->name == h.name &&
                           hd->gameMode == 10 && hd->arena == 7;
    Welcome wc{7, -123456789012LL, true};
    wc.kills = 3;
    wc.downed = 2;
    wc.crashes = 65535;
    auto w = decodeWelcome(encode(wc));
    auto rj = decodeReject(encode(Reject{RejectReason::Full, "voll"}));
    auto tr = decodeTimeReply(encode(TimeReply{5, 9}));
    const bool others = w && w->station == 7 && w->serverTime == -123456789012LL && w->newPlayer && w->kills == 3 &&
                        w->downed == 2 && w->crashes == 65535 && rj &&
                        rj->reason == RejectReason::Full && rj->text == "voll" && tr && tr->clientTime == 5 &&
                        tr->serverTime == 9 && peekType(encodeBye()) == MsgType::Bye;
    // malformed: every truncation, one extra byte, wrong type, over-long name
    auto full = encode(h);
    bool truncated = true;
    for (size_t n = 0; n < full.size(); ++n)
      truncated = truncated && !decodeHello(std::vector<uint8_t>(full.begin(), full.begin() + static_cast<long>(n)));
    auto extra = full;
    extra.push_back(0);
    Hello longName = h;
    longName.name = std::string(32, 'x');
    const bool strict = truncated && !decodeHello(extra) && !decodeWelcome(full) && !decodeHello(encode(longName)) &&
                        !peekType({1});
    const bool names = validPlayerName("Nemo") && validPlayerName(std::string(31, 'a')) && !validPlayerName("") &&
                       !validPlayerName(std::string(32, 'a')) && !validPlayerName(" Nemo") && !validPlayerName("a\tb");
    // clock: local clock 5000 ms behind the server, asymmetric delays; the smallest round trip wins
    ClockSync cs;
    const int64_t skew = 5000;
    const int64_t delays[][2] = {{60, 140}, {30, 30}, {100, 20}, {25, 35}, {200, 200}};  // up, down
    int64_t now = 1000;
    for (auto& d : delays) {
      const int64_t t0 = now, ts = now + d[0] + skew, t1 = now + d[0] + d[1];
      cs.addSample(t0, ts, t1);
      now = t1 + 250;
    }
    const bool estimate = cs.valid() && cs.roundTrip() == 60 && cs.offset() >= skew - 30 && cs.offset() <= skew + 30;
    // monotonic: a backward correction (server clock 400 ms earlier) holds the clock instead of turning it back
    const int64_t before = cs.serverTime(now);
    ClockSync back = cs;
    for (int k = 0; k < 8; ++k) back.addSample(now + k, now + k + skew - 400, now + k);  // rtt 0, offset skew-400
    const int64_t after = back.serverTime(now);
    const bool monotonic = after >= before && back.serverTime(now + 1000) >= after;
    // implausible jump (> 20 min) ignored like the original
    const bool implausible = !cs.addSample(now, now + skew + ClockSync::kImplausibleMs + 1000, now) &&
                             cs.offset() >= skew - 30 && cs.offset() <= skew + 30 && !cs.addSample(10, 0, 5);
    // used only from kMinSamples on (one sample with a one-sided delay would put the clock ahead)
    ClockSync few;
    bool minSamples = true;
    for (size_t k = 0; k < ClockSync::kMinSamples; ++k) {
      minSamples = minSamples && !few.valid();
      few.addSample(int64_t(k) * 100, int64_t(k) * 100 + 5010, int64_t(k) * 100 + 20);
    }
    minSamples = minSamples && few.valid();
    protocolOk = CK(roundtrip) && CK(others) && CK(strict) && CK(names) && CK(estimate) && CK(monotonic) &&
                 CK(implausible) && CK(minSamples);
    std::printf("protocol: v%u, messages/strict decoding/clock (offset %lld, rtt %lld) %s\n", kProtocolVersion,
                static_cast<long long>(cs.offset()), static_cast<long long>(cs.roundTrip()), protocolOk ? "ok" : "FAIL");
  }
  // server: configuration, login rules (version, full, name in use, database), time service, logout
  // saving, login timeout, shutdown - server and clients in one process over UDP on localhost
  // the server's command line and its save intervals take only valid numbers: anything else stops the start with a
  // message instead of becoming another value (--port 70000 was 4464, "abc" 0 or one second)
  if (section({"serverArgs"})) {
    using namespace sarac::server;
    struct Parsed { bool ok; Config cfg; ServerArgs args; std::string err; };
    const auto parse = [](std::vector<std::string> line) {
      Parsed p{false, {}, {}, {}};
      p.ok = parseServerArgs(line, p.cfg, p.args, &p.err);
      return p;
    };
    const Parsed good = parse({"--port", "4465", "--mode", "10", "--db", "sqlite::memory:", "--data", "game"});
    const bool goodOk = CK(good.ok) && CK(good.cfg.port == 4465) && CK(good.cfg.gameMode == 10) &&
                        CK(good.cfg.database == "sqlite::memory:") && CK(good.args.dataDir == "game");
    bool badRefused = true;
    for (const auto& [option, value] : std::vector<std::pair<std::string, std::string>>{
             {"--port", "70000"}, {"--port", "0"}, {"--port", "abc"}, {"--port", "44x"}, {"--mode", "x"},
             {"--mode", "256"}, {"--mode", "-1"}}) {
      const Parsed bad = parse({option, value});
      badRefused = badRefused && CK(!bad.ok) && CK(!bad.args.usage) && CK(bad.err.find(option) != std::string::npos);
    }
    const Parsed version = parse({"--version", "--bogus"});
    const Parsed unknown = parse({"--bogus"});
    const Parsed incomplete = parse({"--port"});
    const bool otherOk = CK(version.ok && version.args.version) && CK(!unknown.ok && unknown.args.usage) &&
                         CK(!incomplete.ok && incomplete.args.usage);
    Config saves;
    std::string err;
    const bool savesOk = CK(parseConfig("EconomySaveSeconds = 30\nMineSaveSeconds = 45\n", saves, &err)) &&
                         CK(saves.economySaveSeconds == 30 && saves.mineSaveSeconds == 45);
    bool savesRefused = true;
    for (const char* key : {"EconomySaveSeconds", "MineSaveSeconds"})
      for (const char* value : {"0", "abc", "1e9", "86401"}) {
        Config c;
        savesRefused = savesRefused && CK(!parseConfig(std::string(key) + " = " + value + "\n", c, &err));
      }
    serverArgsOk = goodOk && badRefused && otherOk && savesOk && savesRefused;
  }
  // A323: a database that refuses writes (disk full, locked) loses nothing - the refinery bonus (a booking) and a
  // refinery's state are counted, logged and written once the database takes writes again, also across a restart
  if (section({"dbWriteFail"})) {
    using namespace sarac::server;
    NetRig rig(0);
    Config cfg;
    std::vector<std::string> log;
    bool bookedOnce = false, stateOnce = false, waitedWhileRefused = false, doneLater = false, keptAfterRestart = false;
    int bonusWrites = 0, refineryWrites = 0;
    size_t waitingWhileRefused = 0, rowsBefore = 0, rowsRefused = 0, rowsLater = 0, rowsAfterRestart = 0;
    std::string netError;
    const bool networking = sarac::net::initNetworking(&netError);
    if (networking && rig.start(cfg, 36500)) {
      rig.srv->setLog([&](const std::string& line) { log.push_back(line); });
      sarac::db::Connection& db = *rig.db;
      const auto bonusRows = [&] { return loadRefineryBonus(db).size(); };
      const auto logged = [&](const std::string& part) {
        return int(std::count_if(log.begin(), log.end(), [&](const std::string& l) { return l.find(part) != std::string::npos; }));
      };
      rowsBefore = bonusRows();
      db.exec("PRAGMA query_only = ON");  // from here the database refuses every write
      rig.srv->debugRefineryBonus(rig.wall);  // a booking: the bonus rows of the four cities
      rig.srv->debugSaveRefinery(0);          // a state, twice: one waiting write for it
      rig.srv->debugSaveRefinery(0);
      bonusWrites = logged("refinery bonus not written");
      refineryWrites = logged("refinery 0 not written");
      waitingWhileRefused = rig.srv->pendingWrites();
      rig.step = 1000;  // the retries run every 5 s
      rig.pump([] { return false; }, 12);
      rowsRefused = bonusRows();
      waitedWhileRefused = CK(rig.srv->pendingWrites() == waitingWhileRefused) && CK(rowsRefused == rowsBefore);
      db.exec("PRAGMA query_only = OFF");
      rig.pump([&] { return rig.srv->pendingWrites() == 0; }, 12);
      rowsLater = bonusRows();
      doneLater = CK(rig.srv->pendingWrites() == 0) && CK(rowsLater == rowsBefore + 4) && CK(logged("delayed writes done") >= 1);
      rig.pump([] { return false; }, 12);  // nothing is written twice
      bookedOnce = CK(bonusRows() == rowsLater);
      stateOnce = CK(waitingWhileRefused == 2);  // the bonus and refinery 0 (the second save replaced the first)
      rig.srv->stop(rig.wall);
      rig.srv.reset();
      rig.stp = sarac::net::createTransport();
      rig.srv = std::make_unique<Server>(cfg, db, *rig.stp);
      rowsAfterRestart = rig.srv->start(rig.wall + 10, nullptr) ? bonusRows() : 0;
      keptAfterRestart = CK(rowsAfterRestart == rowsLater);
    }
    rig.srv.reset();  // the server and its transport before the network library
    rig.stp.reset();
    if (networking) sarac::net::shutdownNetworking();
    std::printf("dbWriteFail: refused bonus %d, refinery %d, waiting %zu; bonus rows %zu -> %zu refused -> %zu later, "
                "%zu after a restart\n", bonusWrites, refineryWrites, waitingWhileRefused, rowsBefore, rowsRefused,
                rowsLater, rowsAfterRestart);
    dbWriteFailOk = CK(bonusWrites == 1) && CK(refineryWrites == 2) && stateOnce && waitedWhileRefused && doneLater &&
                    bookedOnce && keptAfterRestart;
  }
  if (section({"server"})) {
    using namespace sarac::net;
    using namespace sarac::server;
    bool cfgOk = false, alpha = false, dup = false, beta = false, full = false, version = false, garbage = false,
         clock = false, saved = false, again = false, timeout = false, shutdown = false;
    Config cfg;
    cfg.checkJumps = cfg.checkStartPlace = false;  // the tests move the SARACs with the jump bit
    cfg.checkMoves = false;  // and place them freely (the movement check has its own tests)
    std::string err;
    cfgOk = parseConfig("; test\nMaxPlayers = 2 ; two stations\nGameMode=10\nLoginTimeoutMs = 300\nFoo = \"bar\"\n", cfg,
                        &err) && cfg.maxPlayers == 2 && cfg.playerLimit() == 2 && cfg.loginTimeoutMs == 300 &&
            cfg.extra["foo"] == "bar" && !parseConfig("Port = 0\n", cfg, &err) && err.rfind("line 1", 0) == 0 &&
            !parseConfig("Nonsense\n", cfg) && cfg.maxPlayers == 2;
    {  // A292: the crash keys
      Config cc;
      cfgOk = cfgOk && CK(parseConfig("CheckCrashes = 0\nCrashVelChange = 7000\nEnvHitAckMs = 1500\n", cc)) &&
              CK(!cc.checkCrashes && cc.crashVelChange == 7000 && cc.envHitAckMs == 1500) &&
              CK(!parseConfig("CrashGapMs = 5\n", cc));
    }
    if (initNetworking(&err)) {
      {
        auto db = sarac::db::open("sqlite::memory:");
        auto st = createTransport();
        {  // no game data, no server
          Config bare = cfg;
          std::string e0;
          Server none(bare, *db, *st);
          cfgOk = cfgOk && !none.start(1000000, &e0) && e0.find("GameDir") != std::string::npos;
        }
        std::unique_ptr<Server> srv;
        bool up = false;
        for (int k = 0; k < 32 && !up; ++k) {
          cfg.port = static_cast<uint16_t>(40000 + (sysPid() % 1000) * 16 + k);
          cfg.gameDir = vfs->gameDir().string();
          st = createTransport();
          srv = std::make_unique<Server>(cfg, *db, *st);
          up = srv->start(1000000, k == 31 ? &err : nullptr);
        }
        const std::string addr = "127.0.0.1:" + std::to_string(cfg.port);
        int64_t now = 0, wall = 1000000;
        struct Peer { std::unique_ptr<Transport> t; std::unique_ptr<Client> c; };
        std::vector<Peer> peers;
        auto pump = [&](auto done, int limit = 3000) {
          for (int i = 0; i < limit && !done(); ++i) {
            ++now;
            srv->tick(now, wall);
            for (auto& p : peers) if (p.c) p.c->tick(now);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
          }
          return done();
        };
        auto join = [&](const std::string& name) -> Client& {
          peers.push_back({createTransport(), nullptr});
          peers.back().c = std::make_unique<Client>(*peers.back().t);
          Client& c = *peers.back().c;
          c.start(addr, name, 10);
          pump([&] { return c.state() == Client::State::Online || c.state() == Client::State::Rejected ||
                            c.state() == Client::State::Closed; });
          return c;
        };
        if (up) {
          Client& a = join("Alpha");
          alpha = a.state() == Client::State::Online && a.welcome().station == 1 && a.welcome().newPlayer;
          Client& a2 = join("Alpha");
          dup = a2.state() == Client::State::Rejected && a2.rejection().reason == RejectReason::NameInUse;
          Client& b = join("Beta");
          beta = b.state() == Client::State::Online && b.welcome().station == 2 && srv->onlineCount() == 2;
          Client& g = join("Gamma");
          full = g.state() == Client::State::Rejected && g.rejection().reason == RejectReason::Full;
          // raw peers: wrong protocol version, garbage
          auto raw = [&](const std::vector<uint8_t>& first) {
            auto t = createTransport();
            ConnId c = t->connect(addr);
            std::optional<Reject> got;
            bool sent = false;
            pump([&] {
              std::vector<Event> ev;
              t->poll(ev);
              for (auto& e : ev) {
                if (e.type == Event::Type::Connected && e.conn == c && !sent) { t->send(c, first, Delivery::Reliable); sent = true; }
                if (e.type == Event::Type::Message) got = decodeReject(e.data);
              }
              return got.has_value();
            });
            return got;
          };
          Hello old;
          old.name = "Old";
          old.gameMode = 10;
          old.version = 99;
          auto rv = raw(encode(old));
          version = rv && rv->reason == RejectReason::Version;
          {  // A306: the answer names the server's protocol, version and download page
            const auto vr = rv ? parseVersionReject(rv->text) : std::nullopt;
            version = CK(version) && CK(vr && vr->protocol == kProtocolVersion && vr->program == OPENSARAC_VERSION &&
                                        vr->download == cfg.downloadUrl && !cfg.downloadUrl.empty());
          }
          auto rg = raw({0xFF});
          garbage = rg && rg->reason == RejectReason::BadMessage;
          {  // A213: a login for another arena (game instance) is refused, the server's own is taken
            Hello other;
            other.name = "Arena";
            other.gameMode = 10;
            other.arena = 2;
            auto ra2 = raw(encode(other));
            garbage = CK(garbage) && CK(ra2 && ra2->reason == RejectReason::BadMessage && ra2->text == "wrong arena") &&
                      CK(srv->refusedArena() == 1);
          }
          pump([&] { return a.clock().roundTrip() >= 0 && a.clock().valid(); }, 1000);
          pump([] { return false; }, 600);  // burst of time requests
          clock = a.clock().valid() && a.clock().roundTrip() >= 0 && a.clock().roundTrip() < 200 &&
                  a.clock().serverTime(now) >= now - 200 && a.clock().serverTime(now) <= now + 200;
          // Alpha leaves: record saved with exit time, station freed
          wall = 1000500;
          a.leave();
          pump([&] { return srv->onlineCount() == 1; });
          PlayerStore ps(*db);
          auto ra = ps.find("Alpha", 10);
          saved = ra && !ra->inGame && ra->lastExitTime == 1000500 && srv->station(1) == nullptr;
          if (ra) {  // A226: the record's counters come with the login answer (FUN_004a2380)
            ra->kills = 3;
            ra->downed = 2;
            ra->crashes = 1;
            ps.update(*ra);
          }
          Client& a3 = join("Alpha");
          again = a3.state() == Client::State::Online && !a3.welcome().newPlayer && a3.welcome().station == 1 &&
                  srv->station(1) && srv->station(1)->player.index == ra->index;
          again = CK(again) && CK(a3.welcome().kills == 3) && CK(a3.welcome().downed == 2) && CK(a3.welcome().crashes == 1) &&
                  CK(a.welcome().kills == 0);
          // a connection that never says Hello is closed after LoginTimeoutMs (300 simulated ms)
          {
            auto t = createTransport();
            ConnId c = t->connect(addr);
            bool connected = false, dropped = false;
            pump([&] {
              std::vector<Event> ev;
              t->poll(ev);
              for (auto& e : ev) {
                if (e.type == Event::Type::Connected && e.conn == c) connected = true;
                if (e.type == Event::Type::Disconnected && e.conn == c) dropped = true;
              }
              return dropped;
            });
            timeout = connected && dropped;
          }
          srv->stop(wall);
          pump([&] { return b.state() == Client::State::Closed && a3.state() == Client::State::Closed; });
          shutdown = b.state() == Client::State::Closed && !ps.nameInGame("Beta") && !ps.nameInGame("Alpha");
        } else {
          std::printf("server: %s\n", err.c_str());
        }
        peers.clear();
        srv.reset();
      }
      shutdownNetworking();
    }
    serverOk = CK(cfgOk) && CK(alpha) && CK(dup) && CK(beta) && CK(full) && CK(version) && CK(garbage) && CK(clock) &&
               CK(saved) && CK(again) && CK(timeout) && CK(shutdown);
    std::printf("server: login/full/name/version/garbage/time/logout/timeout/shutdown %s\n", serverOk ? "ok" : "FAIL");
  }
  // A303: password login - the exchange itself (no game data needed)
  if (section({"auth"})) {
    using namespace sarac::net;
    const uint32_t it = auth::kMinIterations;
    auth::Verifier v;
    v.salt = auth::randomSalt();
    v.iterations = it;
    const auth::ClientKeys k = auth::deriveKeys("richtig geheim", v.salt, it);
    v.storedKey = k.storedKey;
    v.serverKey = k.serverKey;
    const auth::Exchange x{"Nemo", auth::randomKey(), auth::randomKey(), v.salt, it};
    const auth::Key good = auth::clientProof(k, x);
    auto changed = [&](auto f) { auth::Exchange y = x; f(y); return !auth::checkClientProof(v, y, good); };
    const bool bound = changed([](auto& y) { y.name = "Nem0"; }) && changed([](auto& y) { y.clientNonce[0] ^= 1; }) &&
                       changed([](auto& y) { y.serverNonce[31] ^= 1; }) && changed([](auto& y) { y.salt[3] ^= 1; }) &&
                       changed([](auto& y) { ++y.iterations; });
    auth::Key flipped = good;
    flipped[7] ^= 0x10;
    const bool proofs = auth::checkClientProof(v, x, good) && !auth::checkClientProof(v, x, flipped) &&
                        !auth::checkClientProof(v, x, auth::Key{}) && !auth::checkClientProof(v, x, v.storedKey) &&
                        !auth::checkClientProof(v, x, auth::clientProof(auth::deriveKeys("richtig geheiM", v.salt, it), x));
    // what the server stores is not enough to log in: a proof made from it without the client key fails
    auth::ClientKeys thief;
    thief.storedKey = v.storedKey;
    thief.serverKey = v.serverKey;
    const bool stolen = !auth::checkClientProof(v, x, auth::clientProof(thief, x));
    // PBKDF2-HMAC-SHA-256 / HMAC by a known value (Python hashlib/hmac: password "password", salt 0..15, 100000 rounds)
    auth::Salt salt{};
    for (size_t i = 0; i < salt.size(); ++i) salt[i] = uint8_t(i);
    const auth::ClientKeys ref = auth::deriveKeys("password", salt, 100000);
    std::string hex;
    for (int i = 0; i < 8; ++i) { char b[3]; std::snprintf(b, sizeof b, "%02x", ref.storedKey[size_t(i)]); hex += b; }
    const bool known = hex == "1cb10ee1c9f5c657";
    const bool rules = auth::validPassword("12345678") && !auth::validPassword("1234567") && !auth::validPassword("") &&
                       !auth::validPassword("\xC3\xA4\xC3\xA4\xC3\xA4\xC3\xA4") && !auth::validPassword("12345678\n") &&
                       !auth::validPassword(std::string(201, 'x')) && auth::validPassword(std::string(200, 'x'));
    AuthReply r;
    r.newAccount = true;
    r.clientNonce = x.clientNonce;
    r.proof = good;
    r.serverKey = v.serverKey;
    auto rd = decodeAuthReply(encode(r));
    auto cd = decodeAuthChallenge(encode(AuthChallenge{true, v.salt, it, x.serverNonce}));
    bool strict = rd && rd->newAccount && rd->clientNonce == r.clientNonce && rd->proof == good && rd->serverKey == v.serverKey &&
                  cd && cd->newAccount && cd->salt == v.salt && cd->iterations == it && cd->serverNonce == x.serverNonce;
    auto full = encode(r);
    for (size_t n = 0; n < full.size(); ++n)
      strict = strict && !decodeAuthReply(std::vector<uint8_t>(full.begin(), full.begin() + long(n)));
    full[2] = 3;
    strict = strict && !decodeAuthReply(full);
    full[2] = 2;  // A313: a key login
    strict = strict && decodeAuthReply(full) && decodeAuthReply(full)->keyLogin && !decodeAuthReply(full)->newAccount;
    sarac::server::AddressLimit lim;
    bool limits = !lim.reached("a", 0, 2, 1000);
    lim.add("a", 0, 1000);
    limits = limits && !lim.reached("a", 1, 2, 1000);
    lim.add("a", 500, 1000);
    limits = limits && lim.reached("a", 999, 2, 1000) && !lim.reached("b", 999, 2, 1000) && !lim.reached("a", 999, 0, 1000) &&
             !lim.reached("a", 1000, 2, 1000);
    authOk = CK(bound) && CK(proofs) && CK(stolen) && CK(known) && CK(rules) && CK(strict) && CK(limits);
    std::printf("auth: password exchange bound to its values, stored keys useless, limits %s\n", authOk ? "ok" : "FAIL");
  }
  // server addresses and the lookup of host names
  if (section({"address"})) {
    using namespace sarac::net;
    auto is = [](const char* t, const char* host, int port, bool numeric) {
      const auto a = parseAddress(t);
      return a && a->host == host && a->port == port && a->numeric == numeric;
    };
    bool parse = CK(is("play.example.org", "play.example.org", 27100, false)) && CK(is("localhost:5", "localhost", 5, false)) &&
                 CK(is("1.2.3.4", "1.2.3.4", 27100, true)) && CK(is("1.2.3.4:65535", "1.2.3.4", 65535, true)) &&
                 CK(is("::1", "::1", 27100, true)) && CK(is("[fe80::1]:7", "fe80::1", 7, true)) && CK(is("[::1]", "::1", 27100, true)) &&
                 CK(parseAddress("[::1]")->str() == "[::1]:27100") && CK(parseAddress("h")->str() == "h:27100");
    for (const char* bad : {"", ":5", "h:", "h:0", "h:65536", "h:99999999999", "h:5x", "h:-1", "a b", "[::1", "[::1]5", "[h]:5",
                            "1:2:3", "http://h", "u@h"})
      parse = parse && CK(!parseAddress(bad));
    struct Fake final : Transport {  // takes every address; fail(): the current attempt ends
      std::vector<std::string> tried;
      std::vector<Event> ev;
      bool listen(uint16_t, std::string*) override { return false; }
      uint16_t listenPort() const override { return 0; }
      ConnId connect(const std::string& a, std::string*) override { tried.push_back(a); return ConnId(tried.size()); }
      bool send(ConnId, const void*, size_t, Delivery) override { return true; }
      void close(ConnId, const std::string&) override {}
      void poll(std::vector<Event>& out) override { std::swap(out, ev); }
      ConnStats stats(ConnId) const override { return {}; }
      void fail() { ev.push_back({Event::Type::Disconnected, ConnId(tried.size()), {}, "timed out"}); }
    };
    using S = Client::State;
    auto wait = [](Client& c, auto done) {
      for (int i = 0; i < 5000 && !done(); ++i) {
        c.tick(i);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
      return done();
    };
    bool names = true;
    {
      Fake t;
      Client c(t);
      names = CK(c.start("1.2.3.4", "Nemo", 10)) && CK(t.tried == std::vector<std::string>{"1.2.3.4:27100"}) &&
              CK(!c.start("h:0", "Nemo", 10));
    }
    {
      Fake t;
      Client c(t);
      std::atomic<bool> go{false};
      auto release = std::shared_ptr<std::atomic<bool>>(&go, [](auto*) {});
      c.lookup = [release](const std::string& h) {
        while (!*release) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        return h == "two.test" ? std::vector<std::string>{"::1", "10.0.0.1"} : std::vector<std::string>{};
      };
      names = names && CK(c.start("two.test:9", "Nemo", 10));  // returns while the lookup hangs
      for (int i = 0; i < 20; ++i) c.tick(i);
      names = names && CK(c.state() == S::Connecting && t.tried.empty());
      go = true;
      names = names && CK(wait(c, [&] { return t.tried.size() == 1; })) && CK(t.tried[0] == "[::1]:9");
      t.fail();
      names = names && CK(wait(c, [&] { return t.tried.size() == 2; })) && CK(t.tried[1] == "10.0.0.1:9") &&
              CK(c.state() == S::Connecting);
      t.fail();
      names = names && CK(wait(c, [&] { return c.state() == S::Closed; })) && CK(!c.hostUnknown()) && CK(t.tried.size() == 2);
      names = names && CK(c.start("none.test", "Nemo", 10)) && CK(wait(c, [&] { return c.state() == S::Closed; })) &&
              CK(c.hostUnknown()) && CK(t.tried.size() == 2);
    }
    {  // left during the lookup: nothing is connected afterwards
      Fake t;
      Client c(t);
      c.lookup = [](const std::string&) {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        return std::vector<std::string>{"10.0.0.1"};
      };
      names = names && CK(c.start("slow.test", "Nemo", 10));
      c.leave();
      std::this_thread::sleep_for(std::chrono::milliseconds(60));
      c.tick(1);
      names = names && CK(c.state() == S::Closed) && CK(t.tried.empty());
    }
    addressOk = CK(parse) && CK(names);
    std::printf("address: default port, names looked up in the background, next address %s\n", addressOk ? "ok" : "FAIL");
  }
  // A303: accounts on the real server and forged logins
  // A312: the seal of the messages after the login (no game data)
  if (section({"seal"})) {
    using namespace sarac::net;
    const auth::Key a = auth::randomKey(), b = auth::randomKey();
    Seal tx({a, b}), rx({b, a}), other({b, b});
    const std::vector<uint8_t> m1 = encodeCargoRequest(), m2 = encodeBye();
    std::vector<std::vector<uint8_t>> f;
    for (int i = 0; i < 70; ++i) f.push_back(tx.wrap(i % 2 ? m2.data() : m1.data(), i % 2 ? m2.size() : m1.size()));
    bool ok = CK(f[0].size() == m1.size() + 26) && CK(peekType(f[0]) == MsgType::Sealed) && CK(rx.unwrap(f[0]) == m1) &&
              CK(!rx.unwrap(f[0]));  // taken once
    ok = ok && CK(rx.unwrap(f[3]) == m2) && CK(rx.unwrap(f[2]) == m1) && CK(rx.unwrap(f[1]) == m2) && CK(!rx.unwrap(f[2]));
    ok = ok && CK(rx.unwrap(f[69]) == m2) && CK(!rx.unwrap(f[5])) &&  // 64 behind the highest: too old
         CK(rx.unwrap(f[6]) == m1) && CK(!rx.unwrap(f[6]));        // 63 behind: still in the window, once
    auto changed = f[10];
    changed[11] ^= 1;
    auto shortTag = f[11];
    shortTag.pop_back();
    auto seqChanged = f[12];
    seqChanged[2] ^= 0x40;
    ok = ok && CK(!rx.unwrap(changed)) && CK(!rx.unwrap(shortTag)) && CK(!rx.unwrap(seqChanged)) && CK(!other.unwrap(f[13])) &&
         CK(!rx.unwrap(m1)) && CK(!rx.unwrap({})) && CK(rx.unwrap(f[13]) == m2);
    // the session keys: both sides agree, every exchange and secret gives other keys, the directions differ
    const auth::Exchange x{"Ada", auth::randomKey(), auth::randomKey(), auth::randomSalt(), 100000};
    auth::Exchange y = x;
    y.serverNonce[0] ^= 1;
    const auto c = auth::sessionKeys(a, x, true), s = auth::sessionKeys(a, x, false);
    ok = ok && CK(auth::equal(c.send, s.receive) && auth::equal(c.receive, s.send)) && CK(!auth::equal(c.send, c.receive)) &&
         CK(!auth::equal(auth::sessionKeys(a, y, true).send, c.send)) && CK(!auth::equal(auth::sessionKeys(b, x, true).send, c.send)) &&
         CK(!auth::equal(auth::sessionMask(a, x, "one"), auth::sessionMask(a, x, "two")));
    sealOk = ok;
    std::printf("seal: tag, once, window, changed / short / foreign refused, session keys %s\n", ok ? "ok" : "FAIL");
  }

  // A313: the device key - its file, signatures, X25519 (no game data)
  if (section({"deviceKeyFile"})) {
    using namespace sarac::net;
    namespace fs = std::filesystem;
    const fs::path dir = tmpDir() / ("opensarac_key_" + std::to_string(sysPid()));
    fs::remove_all(dir);
    const fs::path f = dir / "sub" / "opensarac.key";
    std::string err;
    const auto k1 = auth::deviceKey(f, &err);  // made
    const auto k2 = auth::deviceKey(f, &err);  // read
    bool ok = CK(k1 && k2) && CK(k1->seed == k2->seed && k1->pub == k2->pub) && CK(!fs::exists(f.string() + ".new"));
#ifndef _WIN32
    ok = ok && CK((fs::status(f).permissions() & (fs::perms::group_all | fs::perms::others_all)) == fs::perms::none);
#endif
    const auto k3 = auth::createDeviceKey(dir / "other.key");
    ok = ok && CK(k3 && k3->pub != k1->pub);
    {
      std::ofstream(dir / "bad.key") << "OpenSARAC device key 1\n" << std::string(63, 'a') << "\n";
      std::ofstream(dir / "bad2.key") << "OpenSARAC device key 2\n" << std::string(64, 'a') << "\n";
      std::ofstream(dir / "bad3.key") << "OpenSARAC device key 1\n" << std::string(63, 'a') << "g\n";
      std::ofstream(dir / "crlf.key") << "OpenSARAC device key 1\r\n" << std::string(64, 'a') << "\r\n";
    }
    ok = ok && CK(!auth::deviceKey(dir / "bad.key", &err)) && CK(!err.empty()) && CK(!auth::loadDeviceKey(dir / "bad2.key")) &&
         CK(!auth::loadDeviceKey(dir / "bad3.key")) && CK(auth::loadDeviceKey(dir / "crlf.key")) &&
         CK(fs::file_size(dir / "bad.key") > 0);  // a damaged file is not replaced
    // signatures: only the signed message, only the key
    const std::vector<uint8_t> m{1, 2, 3}, m2{1, 2, 4};
    const auto sig = auth::signWith(*k1, m);
    auto sigBad = sig;
    sigBad[10] ^= 1;
    ok = ok && CK(auth::verifySignature(k1->pub, m, sig)) && CK(!auth::verifySignature(k1->pub, m2, sig)) &&
         CK(!auth::verifySignature(k3->pub, m, sig)) && CK(!auth::verifySignature(k1->pub, m, sigBad)) &&
         CK(auth::validPublicKey(k1->pub)) && CK(!auth::validPublicKey(auth::PublicKey{}));
    // X25519: both sides agree; the zero value is refused
    const auto a = auth::ephemeral(), b = auth::ephemeral();
    const auto ab = auth::agree(a.priv, b.pub), ba = auth::agree(b.priv, a.pub);
    ok = ok && CK(ab && ba && auth::equal(*ab, *ba)) && CK(!auth::agree(a.priv, auth::PublicKey{}));
    // the transcript holds every value; KeyAdd and the key login fields survive coding
    const auth::Exchange x{"Ada", auth::randomKey(), auth::randomKey(), auth::randomSalt(), 100000};
    auth::Exchange y = x;
    y.name = "Bob";
    ok = ok && CK(auth::keyTranscript(x, a.pub, b.pub, k1->pub) != auth::keyTranscript(y, a.pub, b.pub, k1->pub)) &&
         CK(auth::keyTranscript(x, a.pub, b.pub, k1->pub) != auth::keyTranscript(x, b.pub, a.pub, k1->pub)) &&
         CK(auth::keyTranscript(x, a.pub, b.pub, k1->pub) != auth::keyTranscript(x, a.pub, b.pub, k3->pub));
    const auto ka = decodeKeyAdd(encode(KeyAdd{k1->pub}));
    AuthReply r;
    r.keyLogin = true;
    r.clientEph = a.pub;
    r.device = k1->pub;
    r.signature = sig;
    const auto rd = decodeAuthReply(encode(r));
    AuthChallenge c;
    c.keyLogin = true;
    c.serverEph = b.pub;
    const auto cd = decodeAuthChallenge(encode(c));
    AuthReply both = r;
    both.change = true;
    ok = ok && CK(ka && ka->device == k1->pub) && CK(rd && rd->keyLogin && rd->clientEph == a.pub && rd->device == k1->pub &&
                                                     rd->signature == sig) &&
         CK(cd && cd->keyLogin && cd->serverEph == b.pub) && CK(!decodeAuthReply(encode(both)));
    fs::remove_all(dir);
    deviceKeyFileOk = ok;
    std::printf("deviceKeyFile: made, read, owner only, damaged kept, signatures, X25519, coding %s\n", ok ? "ok" : "FAIL");
  }

  // A313: logins with the device key - registered after a password login, then without the password; an unknown key
  // falls back to the password; forged and repeated signatures, keys over the limit, a reset and a relay
  if (section({"keyLogin"})) {
    using namespace sarac::net;
    using namespace sarac::server;
    std::string err;
    if (initNetworking(&err)) {
      Config cfg;
      cfg.checkJumps = cfg.checkMoves = cfg.checkStartPlace = false;
      cfg.gameDir = vfs->gameDir().string();
      cfg.passwordIterations = int(auth::kMinIterations);
      cfg.maxDeviceKeys = 2;
      auto db = sarac::db::open("sqlite::memory:");
      std::unique_ptr<Transport> st;
      std::unique_ptr<Server> srv;
      auto boot = [&] {
        bool up = false;
        for (int k = 0; k < 32 && !up; ++k) {
          cfg.port = static_cast<uint16_t>(22000 + (sysPid() % 500) * 16 + k);
          st = createTransport();
          srv = std::make_unique<Server>(cfg, *db, *st);
          up = srv->start(1000000);
        }
        return up;
      };
      int64_t now = 0;
      std::vector<std::pair<std::unique_ptr<Transport>, std::unique_ptr<Client>>> clients;
      auto pump = [&](auto done, int limit = 3000) {
        for (int i = 0; i < limit && !done(); ++i) {
          ++now;
          srv->tick(now, 1000000);
          for (auto& [t, c] : clients) c->tick(now);
          std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return done();
      };
      auto join = [&](const std::optional<auth::DeviceKey>& key, const std::string& pw) -> Client& {
        clients.emplace_back(createTransport(), nullptr);
        clients.back().second = std::make_unique<Client>(*clients.back().first);
        Client& c = *clients.back().second;
        const std::string keep = std::exchange(Client::defaultPassword, "");
        c.createAccounts = true;
        c.setPassword(pw);
        if (key) c.setDeviceKey(*key);
        c.start("127.0.0.1:" + std::to_string(cfg.port), "Kim", 10);
        Client::defaultPassword = keep;
        pump([&] { return c.state() != Client::State::Connecting && c.state() != Client::State::LoggingIn; });
        return c;
      };
      auto leave = [&](Client& c) {
        c.leave();
        pump([&] { return srv->onlineCount() == 0; });
      };
      // a hand-made key login: answer(challenge) gives the reply; result = reject reason, 0 = sealed welcome, -1 none
      auto forged = [&](auto answer) {
        auto t = createTransport();
        const ConnId c = t->connect("127.0.0.1:" + std::to_string(cfg.port));
        int result = -1;
        bool challenged = false;
        pump([&] {
          std::vector<Event> ev;
          t->poll(ev);
          for (auto& e : ev) {
            if (e.type == Event::Type::Connected) {
              Hello h;
              h.name = "Kim";
              h.gameMode = 10;
              t->send(c, encode(h), Delivery::Reliable);
            } else if (e.type == Event::Type::Message) {
              if (auto ch = decodeAuthChallenge(e.data)) {
                if (challenged) result = 100;  // asked again (an unknown key)
                challenged = true;
                if (result < 0) t->send(c, answer(*ch), Delivery::Reliable);
              }
              if (auto r = decodeReject(e.data)) result = int(r->reason);
              if (peekType(e.data) == MsgType::Sealed) result = 0;
            }
          }
          return result >= 0;
        });
        t->close(c, "done");
        pump([&] { return srv->onlineCount() == 0; }, 200);
        return result;
      };
      const auto key1 = auth::createDeviceKey(tmpDir() / ("opensarac_k1_" + std::to_string(sysPid()))),
                 key2 = auth::createDeviceKey(tmpDir() / ("opensarac_k2_" + std::to_string(sysPid()))),
                 key3 = auth::createDeviceKey(tmpDir() / ("opensarac_k3_" + std::to_string(sysPid())));
      for (const char* n : {"opensarac_k1_", "opensarac_k2_", "opensarac_k3_"})
        std::filesystem::remove(tmpDir() / (n + std::to_string(sysPid())));
      bool ok = CK(boot()) && CK(key1 && key2 && key3);
      if (ok) {
        // first login: a new account with the password, the key is registered afterwards
        Client& first = join(key1, "kim's password");
        ok = CK(first.state() == Client::State::Online) && CK(!first.keyLogin()) &&
             CK(pump([&] { return srv->keysAdded() == 1; })) && CK(AccountStore(*db).keys("Kim").size() == 1);
        leave(first);
        // then without the password
        Client& byKey = join(key1, "");
        ok = ok && CK(byKey.state() == Client::State::Online) && CK(byKey.keyLogin()) && CK(srv->keyLogins() == 1) &&
             CK(srv->keysAdded() == 1);
        leave(byKey);
        // another device: the password is asked for, then its key is registered too
        Client& other = join(key2, "");
        ok = ok && CK(other.state() == Client::State::NeedPassword) && CK(other.keyRefused()) && CK(srv->refusedKeys() == 1) &&
             CK(other.providePassword("kim's password")) && CK(pump([&] { return other.state() == Client::State::Online; })) &&
             CK(pump([&] { return srv->keysAdded() == 2; }));
        leave(other);
        // with the password but no key file: the password login as before
        Client& plain = join(std::nullopt, "kim's password");
        ok = ok && CK(plain.state() == Client::State::Online) && CK(!plain.keyLogin());
        leave(plain);
        // a third device over the limit (2): its password login works, its key is not taken
        Client& third = join(key3, "kim's password");
        ok = ok && CK(third.state() == Client::State::Online) && CK(pump([&] { return srv->refusedKeys() == 2; })) &&
             CK(AccountStore(*db).keys("Kim").size() == 2);
        leave(third);

        // forged key logins
        std::vector<uint8_t> recorded;
        auto signedReply = [&](const AuthChallenge& c, const auth::DeviceKey& k, bool keep) {
          const auth::Ephemeral e = auth::ephemeral();
          AuthReply r;
          r.keyLogin = true;
          r.clientNonce = auth::randomKey();
          r.clientEph = e.pub;
          r.device = k.pub;
          r.signature = auth::signWith(k, auth::keyTranscript({"Kim", r.clientNonce, c.serverNonce, c.salt, c.iterations},
                                                              c.serverEph, e.pub, k.pub));
          auto out = encode(r);
          if (keep) recorded = out;
          return out;
        };
        const int kBad = int(RejectReason::BadMessage), kPw = int(RejectReason::BadPassword);
        ok = ok && CK(forged([&](const AuthChallenge& c) { return signedReply(c, *key1, true); }) == 0);  // the real one
        ok = ok && CK(forged([&](const AuthChallenge&) { return recorded; }) == kPw);                    // repeated
        ok = ok && CK(forged([&](const AuthChallenge& c) {  // key 1 named, key 3 signs
                   auto r = *decodeAuthReply(signedReply(c, *key3, false));
                   r.device = key1->pub;
                   return encode(r);
                 }) == kPw);
        ok = ok && CK(forged([&](const AuthChallenge& c) { return signedReply(c, *key3, false); }) == 100);  // unknown: asked again
        ok = ok && CK(forged([&](const AuthChallenge& c) {  // the server's X25519 value as the client's (zero secret? no: own)
                   auto r = *decodeAuthReply(signedReply(c, *key1, false));
                   r.clientEph = auth::PublicKey{};
                   return encode(r);
                 }) == kPw);
        const int keyLoginsBefore = srv->keyLogins();
        // KeyAdd before the login
        ok = ok && CK(forged([&](const AuthChallenge&) { return encode(KeyAdd{key3->pub}); }) == kBad);
        ok = ok && CK(srv->keyLogins() == keyLoginsBefore) && CK(srv->onlineCount() == 0);
        // the account's reset (--reset-password) takes the keys too
        now += cfg.authWindowMs;
        ok = ok && CK(AccountStore(*db).remove("Kim")) && CK(AccountStore(*db).keys("Kim").empty());
        Client& reset = join(key1, "kim's new password");
        ok = ok && CK(reset.state() == Client::State::Online) && CK(!reset.keyLogin()) &&
             CK(pump([&] { return AccountStore(*db).keys("Kim").size() == 1; }));
        leave(reset);
        // restart: the key is still there
        srv->stop(1000000);
        srv.reset();
        const bool rebooted = boot();  // always: the clients below need a server
        ok = ok && CK(rebooted);
        Client& again = join(key1, "");
        ok = ok && CK(again.state() == Client::State::Online) && CK(again.keyLogin());
        leave(again);
      }
      clients.clear();
      srv.reset();
      keyLoginOk = ok;
      std::printf("keyLogin: registered, without password, unknown key -> password, limit, forged, reset, restart %s\n",
                  ok ? "ok" : "FAIL");
    }
  }

  // A312: a relay on the network path (the transport's encryption ends there): it passes the login on, but cannot add,
  // change or repeat a message afterwards, and does not see the keys of a new password
  if (section({"relay"})) {
    using namespace sarac::net;
    using namespace sarac::server;
    std::string err;
    if (initNetworking(&err)) {
      Config cfg;
      cfg.checkJumps = cfg.checkMoves = cfg.checkStartPlace = false;
      cfg.gameDir = vfs->gameDir().string();
      cfg.passwordIterations = int(auth::kMinIterations);
      auto db = sarac::db::open("sqlite::memory:");
      std::unique_ptr<Transport> st;
      std::unique_ptr<Server> srv;
      bool up = false;
      for (int k = 0; k < 32 && !up; ++k) {
        cfg.port = static_cast<uint16_t>(21000 + (sysPid() % 500) * 16 + k);
        st = createTransport();
        srv = std::make_unique<Server>(cfg, *db, *st);
        up = srv->start(1000000);
      }
      // the relay: listens, and opens one connection to the server per client
      auto front = createTransport(), back = createTransport();
      uint16_t relayPort = 0;
      for (int k = 1; k < 64 && !relayPort; ++k)
        if (front->listen(uint16_t(cfg.port + 512 + k))) relayPort = uint16_t(cfg.port + 512 + k);
      ConnId toClient = 0, toServer = 0;
      bool serverUp = false;
      std::vector<std::vector<uint8_t>> pending, fromClient, fromServer;
      int64_t now = 0;
      std::vector<std::pair<std::unique_ptr<Transport>, std::unique_ptr<Client>>> clients;
      auto relay = [&] {
        std::vector<Event> ev;
        front->poll(ev);
        for (auto& e : ev) {
          if (e.type == Event::Type::Connected) {
            toClient = e.conn;
            toServer = back->connect("127.0.0.1:" + std::to_string(cfg.port));
            serverUp = false;
          } else if (e.type == Event::Type::Message && e.conn == toClient) {
            fromClient.push_back(e.data);
            if (serverUp) back->send(toServer, e.data, Delivery::Reliable);
            else pending.push_back(e.data);
          } else if (e.type == Event::Type::Disconnected && e.conn == toClient) {
            back->close(toServer);
          }
        }
        ev.clear();
        back->poll(ev);
        for (auto& e : ev) {
          if (e.conn != toServer) continue;
          if (e.type == Event::Type::Connected) {
            serverUp = true;
            for (auto& p : pending) back->send(toServer, p, Delivery::Reliable);
            pending.clear();
          } else if (e.type == Event::Type::Message) {
            fromServer.push_back(e.data);
            front->send(toClient, e.data, Delivery::Reliable);
          } else if (e.type == Event::Type::Disconnected) {
            front->close(toClient);
          }
        }
      };
      auto pump = [&](auto done, int limit = 3000) {
        for (int i = 0; i < limit && !done(); ++i) {
          ++now;
          srv->tick(now, 1000000);
          relay();
          for (auto& [t, c] : clients) c->tick(now);
          std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return done();
      };
      auto join = [&](uint16_t port, const std::string& pw, const std::string& newPw = {},
                      const std::optional<auth::DeviceKey>& key = std::nullopt) -> Client& {
        clients.emplace_back(createTransport(), nullptr);
        clients.back().second = std::make_unique<Client>(*clients.back().first);
        Client& c = *clients.back().second;
        const std::string keep = std::exchange(Client::defaultPassword, "");
        c.createAccounts = true;
        if (key) c.setDeviceKey(*key);
        if (newPw.empty()) c.setPassword(pw);
        c.start("127.0.0.1:" + std::to_string(port), "Vic", 10);
        Client::defaultPassword = keep;
        if (!newPw.empty() && pump([&] { return c.state() == Client::State::NeedPassword; }))
          c.providePassword(pw, newPw);
        pump([&] { return c.state() != Client::State::Connecting && c.state() != Client::State::LoggingIn &&
                          c.state() != Client::State::NeedPassword; });
        return c;
      };
      bool ok = CK(up) && CK(relayPort != 0);
      if (ok) {
        // the account is made directly (its first login sends the keys in the open, A312)
        Client& direct = join(cfg.port, "vic's password");
        ok = CK(direct.state() == Client::State::Online);
        direct.leave();
        pump([&] { return srv->onlineCount() == 0; });
        Client& c = join(relayPort, "vic's password");
        ok = ok && CK(c.state() == Client::State::Online) && CK(srv->refusedUnsealed() == 0);
        pump([&] { return fromClient.size() >= 4; });  // time requests and state reports go through
        const int base = srv->refusedUnsealed();
        // added, changed, repeated towards the server
        back->send(toServer, encodeCargoRequest(), Delivery::Reliable);
        auto changed = fromClient.back();
        changed[changed.size() / 2] ^= 0x10;
        back->send(toServer, changed, Delivery::Reliable);
        back->send(toServer, fromClient.back(), Delivery::Reliable);
        // and towards the client: a plain Bye, a repeated server message
        front->send(toClient, encodeBye(), Delivery::Reliable);
        front->send(toClient, fromServer.back(), Delivery::Reliable);
        pump([&] { return srv->refusedUnsealed() >= base + 3 && c.refusedUnsealed() >= 2; });
        ok = ok && CK(srv->refusedUnsealed() == base + 3) && CK(c.refusedUnsealed() == 2) &&
             CK(c.state() == Client::State::Online) && CK(srv->onlineCount() == 1);
        // the session still works: the server answers time requests (sealed)
        const size_t got = fromServer.size();
        ok = ok && CK(pump([&] { return fromServer.size() > got + 2; })) && CK(c.state() == Client::State::Online);
        c.leave();
        pump([&] { return srv->onlineCount() == 0; });
        // a password change through the relay: the new keys pass masked
        fromClient.clear();
        Client& ch = join(relayPort, "vic's password", "vic's new password");
        ok = ok && CK(ch.state() == Client::State::Online) && CK(ch.passwordChanged());
        std::optional<AuthReply> seen;
        for (const auto& m : fromClient)
          if (peekType(m) == MsgType::AuthReply) seen = decodeAuthReply(m);
        if (CK(seen && seen->change)) {
          const auto nk = auth::deriveKeys("vic's new password", seen->newSalt, uint32_t(cfg.passwordIterations));
          ok = ok && CK(!auth::equal(nk.storedKey, seen->newStoredKey)) && CK(!auth::equal(nk.serverKey, seen->newServerKey));
        } else {
          ok = false;
        }
        ch.leave();
        pump([&] { return srv->onlineCount() == 0; });
        // A313: a key login through the relay - the secret comes from X25519, the relay cannot add a message either
        const auto key = auth::createDeviceKey(tmpDir() / ("opensarac_rk_" + std::to_string(sysPid())));
        std::filesystem::remove(tmpDir() / ("opensarac_rk_" + std::to_string(sysPid())));
        Client& after = join(cfg.port, "vic's new password", {}, key);
        ok = ok && CK(after.state() == Client::State::Online) && CK(pump([&] { return srv->keysAdded() == 1; }));
        after.leave();
        pump([&] { return srv->onlineCount() == 0; });
        fromClient.clear();
        Client& viaKey = join(relayPort, "", {}, key);
        ok = ok && CK(viaKey.state() == Client::State::Online) && CK(viaKey.keyLogin());
        pump([&] { return fromClient.size() >= 4; });
        const int base2 = srv->refusedUnsealed();
        back->send(toServer, encodeCargoRequest(), Delivery::Reliable);
        back->send(toServer, fromClient.back(), Delivery::Reliable);
        ok = ok && CK(pump([&] { return srv->refusedUnsealed() >= base2 + 2; })) && CK(srv->refusedUnsealed() == base2 + 2) &&
             CK(viaKey.state() == Client::State::Online);
        viaKey.leave();
        pump([&] { return srv->onlineCount() == 0; });
      }
      clients.clear();
      srv.reset();
      relayOk = ok;
      std::printf("relay: added / changed / repeated messages refused both ways, new password masked %s\n",
                  ok ? "ok" : "FAIL");
    }
  }

  if (section({"accounts"})) {
    using namespace sarac::net;
    using namespace sarac::server;
    std::string err;
    if (initNetworking(&err)) {
      {
        Config cfg;
        cfg.checkJumps = cfg.checkMoves = cfg.checkStartPlace = false;
        cfg.gameDir = vfs->gameDir().string();
        cfg.authFailuresPerAddress = 4;
        cfg.newAccountsPerAddress = 6;
        cfg.passwordIterations = int(auth::kMinIterations);
        cfg.authTimeoutMs = 4000;
        cfg.loginTimeoutMs = 1500;
        auto db = sarac::db::open("sqlite::memory:");
        std::unique_ptr<Transport> st;
        std::unique_ptr<Server> srv;
        auto boot = [&] {
          bool up = false;
          for (int k = 0; k < 32 && !up; ++k) {
            cfg.port = static_cast<uint16_t>(20000 + (sysPid() % 600) * 16 + k);
            st = createTransport();
            srv = std::make_unique<Server>(cfg, *db, *st);
            up = srv->start(1000000, k == 31 ? &err : nullptr);
          }
          return up;
        };
        int64_t now = 0;
        struct Peer { std::unique_ptr<Transport> t; std::unique_ptr<Client> c; };
        std::vector<Peer> peers;
        auto pump = [&](auto done, int limit = 3000) {
          for (int i = 0; i < limit && !done(); ++i) {
            ++now;
            srv->tick(now, 1000000);
            for (auto& p : peers) if (p.c) p.c->tick(now);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
          }
          return done();
        };
        auto join = [&](const std::string& name, const std::string& pw, bool create = true) -> Client& {
          peers.push_back({createTransport(), nullptr});
          peers.back().c = std::make_unique<Client>(*peers.back().t);
          Client& c = *peers.back().c;
          const std::string keep = std::exchange(Client::defaultPassword, "");
          c.setPassword(pw);
          c.createAccounts = create;
          c.start("127.0.0.1:" + std::to_string(cfg.port), name, 10);
          Client::defaultPassword = keep;
          pump([&] { return c.state() != Client::State::Connecting && c.state() != Client::State::LoggingIn; });
          return c;
        };
        auto refusedWith = [](const Client& c, RejectReason r) {
          return c.state() == Client::State::Rejected && c.rejection().reason == r;
        };
        // a hand-made client: Hello, then whatever answer(challenge) returns; result = reject reason, 0 = welcome, -1 = none
        auto forged = [&](const std::string& name, bool hello, auto answer) {
          auto t = createTransport();
          const ConnId c = t->connect("127.0.0.1:" + std::to_string(cfg.port));
          int result = -1;
          pump([&] {
            std::vector<Event> ev;
            t->poll(ev);
            for (auto& e : ev) {
              if (e.type == Event::Type::Connected) {
                Hello h;
                h.name = name;
                h.gameMode = 10;
                if (hello) t->send(c, encode(h), Delivery::Reliable);
                else t->send(c, answer(AuthChallenge{}), Delivery::Reliable);
              } else if (e.type == Event::Type::Message) {
                if (auto ch = decodeAuthChallenge(e.data)) t->send(c, answer(*ch), Delivery::Reliable);
                if (auto r = decodeReject(e.data)) result = int(r->reason);
                if (decodeWelcome(e.data) || peekType(e.data) == MsgType::Sealed) result = 0;  // A312: sealed Welcome
              }
            }
            return result >= 0;
          });
          t->close(c, "done");
          return result;
        };
        const int kBad = int(RejectReason::BadMessage), kPw = int(RejectReason::BadPassword);
        if (CK(boot())) {
          Client& a = join("Ada", "ada's password");
          bool basics = CK(a.state() == Client::State::Online && a.welcome().newPlayer);
          a.leave();
          pump([&] { return srv->onlineCount() == 0; });
          basics = basics && CK(refusedWith(join("Ada", "bob's password"), RejectReason::BadPassword)) &&
                   CK(srv->refusedPasswords() == 1) && CK(srv->onlineCount() == 0);
          Client& a2 = join("Ada", "ada's password");
          basics = basics && CK(a2.state() == Client::State::Online && !a2.welcome().newPlayer);
          a2.leave();
          pump([&] { return srv->onlineCount() == 0; });
          // without a password the client asks; a new name needs an explicit choice
          peers.push_back({createTransport(), nullptr});  // by host name
          peers.back().c = std::make_unique<Client>(*peers.back().t);
          Client& byName = *peers.back().c;
          byName.setPassword("ada's password");
          basics = basics && CK(byName.start("localhost:" + std::to_string(cfg.port), "Ada", 10)) &&
                   CK(pump([&] { return byName.state() == Client::State::Online; }, 20000));
          byName.leave();
          pump([&] { return srv->onlineCount() == 0; });
          Client& ask = join("Ada", "");
          basics = basics && CK(ask.state() == Client::State::NeedPassword && !ask.newAccount());
          basics = basics && CK(ask.providePassword("ada's password")) &&
                   CK(pump([&] { return ask.state() == Client::State::Online; }));
          ask.leave();
          Client& fresh = join("Bea", "bea's password", false);
          basics = basics && CK(fresh.state() == Client::State::NeedPassword && fresh.newAccount()) &&
                   CK(!fresh.providePassword("short")) && CK(fresh.providePassword("bea's password")) &&
                   CK(pump([&] { return fresh.state() == Client::State::Online; }));
          fresh.leave();
          pump([&] { return srv->onlineCount() == 0; });

          // forged logins: none may reach the agent
          std::vector<uint8_t> recorded;
          auto proofFor = [&](const std::string& name, const std::string& pw, const AuthChallenge& ch) {
            const auto k = auth::deriveKeys(pw, ch.salt, ch.iterations);
            AuthReply r;
            r.clientNonce = auth::randomKey();
            r.proof = auth::clientProof(k, {name, r.clientNonce, ch.serverNonce, ch.salt, ch.iterations});
            return encode(r);
          };
          bool forge = CK(forged("Ada", true, [&](const AuthChallenge& ch) {
                         return recorded = proofFor("Ada", "ada's password", ch);
                       }) == 0);
          pump([&] { return srv->onlineCount() == 0; });
          forge = forge && CK(forged("Ada", true, [&](const AuthChallenge&) { return recorded; }) == kPw);  // replayed
          forge = forge && CK(forged("Ada", true, [&](const AuthChallenge& ch) {  // Bea's password for Ada
                    return proofFor("Ada", "bea's password", ch);
                  }) == kPw);
          forge = forge && CK(forged("Ada", true, [&](const AuthChallenge&) {  // take over as "new account"
                    AuthReply r;
                    r.newAccount = true;
                    return encode(r);
                  }) == kBad);
          forge = forge && CK(forged("Ada", true, [&](const AuthChallenge&) { return encode(SubState{}); }) == kBad);
          forge = forge && CK(forged("Ada", true, [&](const AuthChallenge&) { return encodeCargoRequest(); }) == kBad);
          forge = forge && CK(forged("Ada", false, [&](const AuthChallenge&) { return recorded; }) == kBad);  // no Hello
          forge = forge && CK(forged("Ada", true, [&](const AuthChallenge&) {  // second Hello for another name
                    Hello h;
                    h.name = "Bea";
                    h.gameMode = 10;
                    return encode(h);
                  }) == kBad);
          forge = forge && CK(srv->onlineCount() == 0) && CK(srv->refusedPasswords() == 3);

          // the limit per address: the fourth wrong password closes it, even for the right one, until the window ends
          bool limit = CK(refusedWith(join("Ada", "wrong password"), RejectReason::BadPassword)) &&
                       CK(refusedWith(join("Ada", "ada's password"), RejectReason::TooManyAttempts)) &&
                       CK(srv->refusedAuthLimit() == 1);
          now += cfg.authWindowMs;
          Client& later = join("Ada", "ada's password");
          limit = limit && CK(later.state() == Client::State::Online);
          later.leave();
          pump([&] { return srv->onlineCount() == 0; });

          // restart: the account is still there; nothing readable is stored
          srv->stop(1000000);
          srv.reset();
          bool restart = CK(boot()) && CK(refusedWith(join("Ada", "wrong password"), RejectReason::BadPassword));
          Client& back = join("Ada", "ada's password");
          restart = restart && CK(back.state() == Client::State::Online && !back.welcome().newPlayer);
          back.leave();
          pump([&] { return srv->onlineCount() == 0; });
          {
            auto q = db->prepare("SELECT Salt,StoredKey,ServerKey FROM Accounts");
            while (q->step())
              for (int i = 0; i < 3; ++i) restart = restart && CK(q->text(i).find("password") == std::string::npos);
          }
          // an agent of 1.0.0 (record without an account): the first login sets the password, then it is protected
          PlayerStore ps(*db);
          auto old = ps.create("Cato", "Cato", 10, 1);
          old.inGame = false;
          old.account = 777;
          ps.update(old);
          Client& c1 = join("Cato", "cato's password");
          bool legacy = CK(c1.state() == Client::State::Online && !c1.welcome().newPlayer) &&
                        CK(srv->station(c1.welcome().station)->player.account == 777);
          c1.leave();
          pump([&] { return srv->onlineCount() == 0; });
          legacy = legacy && CK(refusedWith(join("Cato", "other password"), RejectReason::BadPassword));
          // reset by the operator (sarac_server --reset-password)
          legacy = legacy && CK(AccountStore(*db).remove("Cato")) && CK(!AccountStore(*db).remove("Cato"));
          Client& c2 = join("Cato", "other password");
          legacy = legacy && CK(c2.state() == Client::State::Online && !c2.welcome().newPlayer);
          c2.leave();
          pump([&] { return srv->onlineCount() == 0; });
          // A310: a new password with the login (F3) - only together with the proof of the old one
          {
            Client& ch = join("Cato", "", false);
            bool change = CK(ch.state() == Client::State::NeedPassword) &&
                          CK(!ch.providePassword("other password", "short")) &&
                          CK(ch.providePassword("other password", "cato's new password")) &&
                          CK(pump([&] { return ch.state() == Client::State::Online; })) && CK(ch.passwordChanged()) &&
                          CK(srv->passwordChanges() == 1);
            ch.leave();
            pump([&] { return srv->onlineCount() == 0; });
            change = change && CK(refusedWith(join("Cato", "other password"), RejectReason::BadPassword));
            Client& n1 = join("Cato", "cato's new password");
            change = change && CK(n1.state() == Client::State::Online) && CK(!n1.passwordChanged());
            n1.leave();
            pump([&] { return srv->onlineCount() == 0; });
            // a wrong old password changes nothing
            Client& w = join("Cato", "", false);
            change = change && CK(w.providePassword("guessed password", "thief's password")) &&
                     CK(pump([&] { return w.state() == Client::State::Rejected; })) &&
                     CK(w.rejection().reason == RejectReason::BadPassword);
            now += cfg.authWindowMs;  // the wrong passwords count against this address
            // forged changes: empty keys, or keys without a valid proof
            auto changeReply = [&](const std::string& pw, const AuthChallenge& c, bool empty) {
              const auto k = auth::deriveKeys(pw, c.salt, c.iterations);
              AuthReply r;
              r.clientNonce = auth::randomKey();
              r.proof = auth::clientProof(k, {"Cato", r.clientNonce, c.serverNonce, c.salt, c.iterations});
              r.change = true;
              if (!empty) {
                r.newSalt = auth::randomSalt();
                const auto nk = auth::deriveKeys("thief's password", r.newSalt, c.newIterations);
                r.newStoredKey = nk.storedKey;
                r.newServerKey = nk.serverKey;
              }
              return encode(r);
            };
            change = change && CK(forged("Cato", true, [&](const AuthChallenge& c) {
                       return changeReply("cato's new password", c, true);
                     }) == kBad) &&
                     CK(srv->refusedPasswordChanges() == 1) &&
                     CK(forged("Cato", true, [&](const AuthChallenge& c) {
                       return changeReply("not cato's password", c, false);
                     }) == kPw);
            pump([&] { return srv->onlineCount() == 0; });
            change = change && CK(srv->passwordChanges() == 1) &&
                     CK(refusedWith(join("Cato", "thief's password"), RejectReason::BadPassword));
            Client& n2 = join("Cato", "cato's new password");
            change = change && CK(n2.state() == Client::State::Online);
            n2.leave();
            pump([&] { return srv->onlineCount() == 0; });
            legacy = legacy && change;
          }
          // two clients choose the first password of one name at the same time: only one gets it
          Client& r1 = join("Dora", "", false);
          Client& r2 = join("Dora", "", false);
          bool race = CK(r1.state() == Client::State::NeedPassword && r2.state() == Client::State::NeedPassword);
          r1.providePassword("dora's password");
          pump([&] { return r1.state() == Client::State::Online; });
          r1.leave();
          pump([&] { return srv->onlineCount() == 0; });
          r2.providePassword("thief's password");
          race = race && CK(pump([&] { return r2.state() == Client::State::Rejected; })) &&
                 CK(r2.rejection().reason == RejectReason::BadPassword);
          // nobody answers: the connection is closed after AuthTimeoutMs, not already after LoginTimeoutMs
          Client& idle = join("Ada", "");
          const int64_t t0 = now;
          race = race && CK(pump([&] { return idle.state() == Client::State::Closed; }, 6000)) &&
                 CK(now - t0 > cfg.loginTimeoutMs);
          srv->stop(1000000);

          // a false server: it accepts everything but cannot prove that it knows the account
          srv.reset();
          auto falseServer = [&](uint32_t iterations) {
            auto ft = createTransport();
            uint16_t port = 0;
            for (int k = 0; k < 32 && !port; ++k)
              if (ft->listen(uint16_t(cfg.port + k))) port = uint16_t(cfg.port + k);
            auto ct = createTransport();
            Client c(*ct);
            c.setPassword("ada's password");
            c.start("127.0.0.1:" + std::to_string(port), "Ada", 10);
            bool replied = false;
            for (int i = 0; i < 3000 && c.state() != Client::State::Closed && c.state() != Client::State::Online; ++i) {
              std::vector<Event> ev;
              ft->poll(ev);
              for (auto& e : ev) {
                if (e.type != Event::Type::Message) continue;
                if (decodeHello(e.data)) ft->send(e.conn, encode(AuthChallenge{false, {}, iterations, {}}), Delivery::Reliable);
                if (decodeAuthReply(e.data)) {
                  replied = true;
                  ft->send(e.conn, encode(Welcome{1, 0, false}), Delivery::Reliable);
                }
              }
              c.tick(i);
              std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            return std::pair{c.state() == Client::State::Closed, replied};
          };
          const bool fake = CK((falseServer(auth::kMinIterations) == std::pair{true, true})) &&
                            CK((falseServer(1) == std::pair{true, false}));  // cheap rounds: no answer at all

          // the prompt of the front end
          FrontEnd fe(*vfs);
          fe.netAddress = "x";
          fe.jumpTo(FrontEnd::State::NetEnter);
          fe.askPassword(true);
          fe.text("kurz");
          fe.key(13);
          bool prompt = CK(fe.wantsTextInput()) && CK(fe.passwordPrompt().note == "login.short") && CK(!fe.takePassword());
          fe.text("\xC3\xA4rger");  // "kurz" + "ärger" = 9 characters
          prompt = prompt && CK(fe.passwordPrompt().chars == 9);
          fe.key(13);
          prompt = prompt && CK(fe.passwordPrompt().repeat);
          fe.text("anders!!");
          fe.key(13);
          prompt = prompt && CK(fe.passwordPrompt().note == "login.differs" && !fe.passwordPrompt().repeat) && CK(!fe.takePassword());
          for (int i = 0; i < 2; ++i) {
            fe.text("geheim\xC3\xA4\xC3\xB6\xC3\xBC");
            fe.key(8);
            fe.key(13);
          }
          prompt = prompt && CK(fe.takePassword() == std::optional<std::string>("geheim\xC3\xA4\xC3\xB6")) &&
                   CK(!fe.takePassword()) && CK(!fe.passwordPrompt().active);
          // A310: F3 after the old password of a known name asks for a new one (twice); not for a new name
          fe.jumpTo(FrontEnd::State::NetEnter);
          fe.askPassword(true);
          fe.text("old password");
          fe.key(0x4000003C);
          prompt = prompt && CK(!fe.passwordPrompt().change);
          fe.jumpTo(FrontEnd::State::NetEnter);
          fe.askPassword(false);
          fe.key(0x4000003C);  // nothing typed yet
          prompt = prompt && CK(!fe.passwordPrompt().change);
          fe.text("old password");
          fe.key(0x4000003C);
          prompt = prompt && CK(fe.passwordPrompt().change) && CK(fe.passwordPrompt().chars == 0);
          fe.text("short");
          fe.key(13);
          prompt = prompt && CK(fe.passwordPrompt().note == "login.short");
          fe.text(" but longer");
          fe.key(13);
          fe.text("something else");
          fe.key(13);
          prompt = prompt && CK(fe.passwordPrompt().note == "login.differs") && CK(fe.passwordPrompt().change) &&
                   CK(!fe.takePassword());
          for (int i = 0; i < 2; ++i) {
            fe.text("new password");
            fe.key(13);
          }
          prompt = prompt && CK(fe.takePassword() == std::optional<std::string>("old password")) &&
                   CK(fe.takeNewPassword() == std::optional<std::string>("new password")) &&
                   CK(!fe.passwordPrompt().active);
          fe.jumpTo(FrontEnd::State::NetEnter);
          fe.askPassword(false);
          fe.text("plain");
          fe.key(13);
          prompt = prompt && CK(fe.takePassword() == std::optional<std::string>("plain")) && CK(!fe.takeNewPassword());
          fe.askPassword(false);
          fe.key(27);
          prompt = prompt && CK(fe.state() == FrontEnd::State::CodeName) && CK(!fe.passwordPrompt().active);
          accountsOk = CK(basics) && CK(forge) && CK(limit) && CK(restart) && CK(legacy) && CK(race) && CK(fake) && CK(prompt);
        }
        peers.clear();
        srv.reset();
      }
      shutdownNetworking();
    }
    std::printf("accounts: password, forged logins, limits, restart, agents of 1.0.0, false server, prompt %s\n",
                accountsOk ? "ok" : "FAIL");
  }
  // submarine state: reports, who sees whom (original 64x64 squares, 99 999 sum distance, 11 per answer),
  // plausibility (own), corrections, original client pacing - pure rules plus server and three clients over UDP
  if (section({"substate"})) {
    using namespace sarac::net;
    using namespace sarac::server;
    SubState st;
    st.netTime = 123456;
    st.pos[0] = -5;
    st.pos[1] = -4000;
    st.pos[2] = kWorldSize - 1;
    st.yaw = packAngle(3.0f);
    st.pitch = packAngle(-0.5f);
    st.vel[2] = -2778;
    st.shipType = 12;
    st.flags = SubState::Teleported;
    st.towedBy = 3;
    auto sd = decodeSubState(encode(st));
    Sightings sg;
    for (uint16_t i = 1; i <= 12; ++i) sg.subs.push_back({i, st});
    auto sgd = decodeSightings(encode(sg));
    auto bad = encode(Sightings{});
    bad[2] = 12;  // claims 12 entries
    const bool codec =
        sd && *sd == st && sgd && sgd->subs.size() == kMaxSightings && sgd->subs[10].state == st &&
        !decodeSightings(bad) && !decodeSubState(encodeCorrection(st)) && decodeCorrection(encodeCorrection(st)) &&
        std::abs(unpackAngle(packAngle(3.0f)) - 3.0f) < 0.001f && packAngle(7.0f) == packAngle(7.0f - kTwoPiF);
    const int32_t o[3] = {0, 0, 0};
    const int32_t edge[3] = {kWorldSize - 100, 0, 50};
    const bool geometry = wrapDelta(10, kWorldSize - 10) == -20 && sumDistance(o, edge) == 150 && neighbourSquares(o, edge) &&
                          squareX(0x10000) == 1 && answerBudget(250, 1800) == 11 && answerBudget(100, 1800) == 4 &&
                          answerBudget(10, 1800) == 1 && answerBudget(0, 1800) == 0;
    // 15 candidates at 1000 cm steps, a far one, an old one, the 99 999 boundary, one square too far in x
    std::vector<std::array<int32_t, 3>> pos;
    std::vector<Candidate> cands;
    for (int i = 1; i <= 19; ++i) pos.push_back({1000 * i, 0, 0});
    pos[15] = {200000, 0, 0};
    pos[17] = {99999 - 2 * 65536 + 65536, 0, 0};    // same row, sum 34 463
    pos[18] = {3 * 65536 - 30000, 0, 0};           // 166 608: two squares away
    pos[16] = {50000, 49999, 0};                    // sum 99 999: still visible
    for (int i = 0; i < 19; ++i) {
      Candidate c;
      c.station = static_cast<uint16_t>(i + 1);
      c.pos = pos[static_cast<size_t>(i)].data();
      c.newForReceiver = i != 4;                    // station 5 unchanged since the last transmission
      c.lastSentMs = i == 0 ? 5000 : 0;             // station 1 was just sent
      cands.push_back(c);
    }
    auto vis = selectVisible(o, cands, 11);
    auto all = selectVisible(o, cands, 30);
    const bool select = vis.size() == 11 && vis[0] == 2 && std::find(vis.begin(), vis.end(), 1) == vis.end() &&
                        std::find(all.begin(), all.end(), 5) == all.end() && std::find(all.begin(), all.end(), 16) == all.end() &&
                        std::find(all.begin(), all.end(), 19) == all.end() && std::find(all.begin(), all.end(), 17) != all.end() &&
                        all.back() == 1 && all.size() == 16;
    SubState a0, a1;
    a0.netTime = 1000;
    a1 = a0;
    a1.netTime = 2000;
    a1.pos[0] = 4000;
    SubState a2 = a1;
    a2.pos[0] = 6000;
    SubState a3 = a2;
    a3.flags = SubState::Teleported;
    a3.pos[0] = 1000000;
    SubState a4 = a1;
    a4.pos[0] = -3000;  // 3000 cm in 1 s, negative x side
    const bool plausible = plausibleMove(a0, a1, 5000) && !plausibleMove(a0, a2, 5000) && plausibleMove(a0, a3, 5000) &&
                           plausibleMove(a0, a4, 5000);
    // network: A and B 600 cm apart, C 200 000 cm away; A jumps without and then with teleport
    bool net = false, near = false, far = false, corrected = false, teleport = false, pacing = false;
    std::string err;
    if (initNetworking(&err)) {
      {
        Config cfg;
        cfg.checkJumps = cfg.checkStartPlace = false;  // the tests move the SARACs with the jump bit
        cfg.checkMoves = false;  // and place them freely (the movement check has its own tests)
        cfg.maxPlayers = 4;
        auto db = sarac::db::open("sqlite::memory:");
        std::unique_ptr<Transport> st2;
        std::unique_ptr<Server> srv;
        bool up = false;
        for (int k = 0; k < 32 && !up; ++k) {
          cfg.port = static_cast<uint16_t>(50000 + (sysPid() % 600) * 16 + k);
          cfg.gameDir = vfs->gameDir().string();
          st2 = createTransport();
          srv = std::make_unique<Server>(cfg, *db, *st2);
          up = srv->start(1000000, nullptr);
        }
        std::vector<std::unique_ptr<Transport>> ts;
        std::vector<std::unique_ptr<Client>> cs;
        int64_t now = 0;
        auto pump = [&](auto done, int limit) {
          for (int i = 0; i < limit && !done(); ++i) {
            ++now;
            srv->tick(now, 1000000);
            for (auto& c : cs) c->tick(now);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
          }
          return done();
        };
        const char* names[] = {"Anna", "Bert", "Cleo"};
        const int32_t xs[] = {1000, 1600, 201000};
        for (int i = 0; i < 3 && up; ++i) {
          ts.push_back(createTransport());
          cs.push_back(std::make_unique<Client>(*ts.back()));
          cs.back()->start("127.0.0.1:" + std::to_string(cfg.port), names[i], 10);
          SubState s;
          s.pos[0] = xs[i];
          s.shipType = static_cast<uint8_t>(i + 1);
          cs.back()->setOwnState(s);
        }
        if (up) {
          Client &A = *cs[0], &B = *cs[1], &C = *cs[2];
          net = pump([&] { return A.state() == Client::State::Online && B.state() == Client::State::Online &&
                                  C.state() == Client::State::Online; }, 8000);
          // generous limits: pump returns at once on success, 8 parallel shards can stall the loopback for seconds
          // station numbers follow the login order, which the loopback does not guarantee
          const uint16_t sa = A.welcome().station, sb = B.welcome().station, sc = C.welcome().station;
          near = pump([&] { return A.others().count(sb) && B.others().count(sa); }, 8000) &&
                 A.others().at(sb).state.pos[0] == 1600 && A.others().at(sb).state.shipType == 2;
          pump([] { return false; }, 600);
          far = A.others().count(sc) == 0 && C.others().empty() && A.stateInterval() <= 300;
          // A jumps 50 km without teleport: refused, correction to the last accepted state, B keeps the old position
          SubState j;
          j.pos[0] = 5000000 % kWorldSize;
          j.shipType = 1;
          A.setOwnState(j);
          std::optional<SubState> corr;
          pump([&] { if (!corr) corr = A.takeCorrection(); return corr.has_value(); }, 2000);
          corrected = corr && corr->pos[0] == 1000 && B.others().at(sa).state.pos[0] == 1000;
          // with the teleport flag the same jump is accepted; B no longer gets A (out of range)
          SubState back;
          back.pos[0] = 1200;
          back.shipType = 1;
          back.flags = SubState::Teleported;
          A.setOwnState(back);
          teleport = pump([&] { return B.others().at(sa).state.pos[0] == 1200; }, 3000);
          // pacing: after answers the interval stays small; without the server it grows to the 1000 ms cap
          srv->stop(1000000);
          pump([] { return false; }, 1500);
          pacing = B.stateInterval() > Client::kStateStartMs;
        }
        cs.clear();
        ts.clear();
        srv.reset();
      }
      shutdownNetworking();
    }
    substateOk = CK(codec) && CK(geometry) && CK(select) && CK(plausible) && CK(net) && CK(near) && CK(far) &&
                 CK(corrected) && CK(teleport) && CK(pacing);
    std::printf("substate: codec/geometry/selection/plausibility/sightings/correction/teleport %s\n",
                substateOk ? "ok" : "FAIL");
  }
  // foreign submarines in the game: movement in 20 ms steps as FUN_00526660 (A209), conversion game <-> network,
  // drawing with the model of the ship class
  if (section({"remote"})) {
    using namespace sarac::net;
    // A209: FUN_00526660 - 20 ms steps of trunc(vel * 20 / 1000) since the receive time, no cap; a new
    // report is shown at once (FUN_004a2580, no smoothing); towed: velocity 0; older reports ignored
    RemoteSubs rs;
    RemoteReport r;
    r.station = 2;
    r.netTime = 1000;
    r.vel = {1000, 0, 0};
    r.shipClass = 1;
    rs.report(r, 1000);
    rs.update(1500);
    const float s0 = rs.views().at(0).pos.x;  // 25 steps of 20 cm
    rs.update(4000);
    const float s1 = rs.views().at(0).pos.x;  // 3000 ms: 3000 cm, no limit
    rs.update(4019);
    const float s2 = rs.views().at(0).pos.x;  // not a whole step more
    RemoteReport r2 = r;
    r2.netTime = 4100;
    r2.pos = {700, 0, 0};
    r2.yaw = 1.5f;
    r2.vel = {999, 0, -999};
    rs.report(r2, 4100);
    rs.update(4100);
    const Vec3 snap = rs.views().at(0).pos;  // jumps to the report
    const float yawSnap = rs.views().at(0).yaw;
    rs.update(5100);
    const Vec3 trunc = rs.views().at(0).pos;  // 50 steps of trunc(19.98) = 19 (toward zero for -999)
    RemoteReport old = r;
    old.pos = {-99999, 0, 0};
    rs.report(old, 5100);  // older than the last report: ignored
    rs.update(5100);
    const float s3 = rs.views().at(0).pos.x;
    RemoteReport tw = r2;
    tw.netTime = 5200;
    tw.towedBy = 7;
    rs.report(tw, 5200);
    rs.update(6200);
    const RemoteSubs::View towedView = rs.views().at(0);
    rs.update(5200 + RemoteSubs::kDropMs + 1);
    const bool smoothing = CK(std::abs(s0 - 500) < 0.5f) && CK(std::abs(s1 - 3000) < 0.5f) &&
                           CK(std::abs(s2 - 3000) < 0.5f) && CK(std::abs(snap.x - 700) < 0.5f) &&
                           CK(std::abs(yawSnap - 1.5f) < 0.001f) && CK(std::abs(trunc.x - 1650) < 0.5f) &&
                           CK(std::abs(trunc.z + 950) < 0.5f) && CK(std::abs(s3 - 1650) < 0.5f) &&
                           CK(std::abs(towedView.pos.x - 700) < 0.5f) && CK(towedView.vel.x == 0) &&
                           CK(towedView.towedBy == 7) && CK(rs.size() == 0);
    RemoteReport g;
    g.netTime = 77;
    g.pos = {-10, -2500, float(kWorldSize) + 5};
    g.vel = {100000, -50, 3};
    g.yaw = 1.0f;
    g.pitch = -0.25f;
    g.shipClass = 4;
    g.teleported = true;
    const SubState gs = toSubState(g);
    const RemoteReport gb = toReport(9, gs);
    const Vec3 img = nearestImage({float(kWorldSize) - 100, 0, 10}, {50, 0, float(kWorldSize) - 20});
    const bool bridge = gs.pos[0] == kWorldSize - 10 && gs.pos[1] == -2500 && gs.pos[2] == 5 && gs.vel[0] == 32767 &&
                        gb.station == 9 && gb.shipClass == 4 && gb.teleported && std::abs(gb.yaw - 1.0f) < 0.001f &&
                        std::abs(gb.pitch + 0.25f) < 0.001f && gb.netTime == 77 && std::abs(img.x + 100) < 0.5f &&
                        std::abs(img.z - (10 + float(kWorldSize))) < 0.5f;
    // drawing: a foreign submarine 30 m ahead of the own one changes the forward view
    TestWorld world(*vfs);
    world.setPose(486, 318, 2500, 45, 0);
    world.setView(World::View::Forward);
    World::Graphics still;
    still.visualEffects = false;
    world.setGraphics(still);
    std::vector<uint16_t> fb(640 * 480, 0), fb2(640 * 480, 0);
    world.draw(fb.data());
    const RemoteReport own = world.ownReport();
    int sd[3], up[3], fw[3];
    subAxesRad(own.yaw, own.pitch, own.roll, sd, up, fw);
    RemoteSubs::View v;
    v.station = 2;
    v.pos = own.pos + Vec3{float(fw[0]), float(fw[1]), float(fw[2])} * (3000.0f / 1024);
    v.yaw = own.yaw + 1.5f;
    v.shipClass = 3;
    world.setRemoteSubs({v});
    world.draw(fb2.data());
    int changed = 0;
    for (size_t i = 0; i < fb.size(); ++i) changed += fb[i] != fb2[i];
    const bool drawn = world.remoteDrawn() == 1 && changed > 500;
    // height clamp of FUN_00526660 - above sea + 29500 held there, below the ground lifted (FUN_00527050,
    // every hull point >= ground + 1), in between unchanged
    bool heightClamp = false;
    {
      RemoteSubs::View hv = v;
      const float ground = world.groundHeight(hv.pos.x, hv.pos.z), sea = world.seaLevel();
      hv.pos.y = sea + 40000;
      world.setRemoteSubs({hv});
      const bool ceiled = std::abs(world.remoteSubs()[0].pos.y - (sea + World::kRemoteCeiling)) < 0.5f;
      hv.pos.y = ground - 3000;
      world.setRemoteSubs({hv});
      const bool lifted = world.remoteSubs()[0].pos.y > ground;
      const float mid = std::min(ground + 6000, sea + World::kRemoteCeiling - 1000);
      hv.pos.y = mid;
      world.setRemoteSubs({hv});
      const bool kept = std::abs(world.remoteSubs()[0].pos.y - mid) < 0.5f;
      heightClamp = CK(ceiled) && CK(lifted) && CK(kept) && CK(ground + 6000 < sea + World::kRemoteCeiling);
      world.setRemoteSubs({v});
    }
    // a foreign jammer closer than 100000 jams the own radio (FUN_00526660 -> DAT_00603b6c, FUN_0041f230 text
    // 199 once), farther away not; the bit travels in SubState
    world.popMessage();
    v.jammer = true;
    v.fresh = true;
    world.setRemoteSubs({v});
    world.update(0.02f);
    const std::string jm = world.popMessage();
    const bool jamNear =
        world.jammedByOthers() && world.jammed() && !world.jamming() && jm.find(world.text(199)) != std::string::npos;
    v.pos.x += 150000;
    world.setRemoteSubs({v});
    world.update(0.02f);
    RemoteReport jr;
    jr.jammer = true;
    const bool jamFar = !world.jammed() && toReport(1, toSubState(jr)).jammer &&
                        (toSubState(jr).flags & SubState::Jammer) && decodeSubState(encode(toSubState(jr)));
    // A209: with a corrector the proxy moves on from where the previous step left it - a ridge at
    // x 1000..2000 lifts it, the lift stays behind the ridge (stateless it would sink back); a report resets
    bool cumul = false;
    {
      RemoteSubs cs;
      RemoteReport cr;
      cr.station = 4;
      cr.netTime = 10;
      cr.vel = {1000, 0, 0};
      cs.report(cr, 0);
      int calls = 0;
      auto ridge = [&](const RemoteReport&, const Vec3& p) {
        ++calls;
        Vec3 q = p;
        const float g = p.x >= 1000 && p.x <= 2000 ? 500.0f : 0.0f;
        if (q.y <= g) q.y = g + 1;
        return q;
      };
      cs.update(3000, RemoteSubs::kDropMs, ridge);
      const RemoteSubs::View c1 = cs.views().at(0);
      cs.update(3000, RemoteSubs::kDropMs, ridge);  // no new step: no new call
      const bool once = calls == 150;
      cs.update(3000);  // without a corrector: predicted from the report alone
      const bool stateless = std::abs(cs.views().at(0).pos.y) < 0.5f && !cs.views().at(0).stepped;
      RemoteReport cr2 = cr;
      cr2.netTime = 20;
      cr2.pos = {5000, 0, 0};
      cs.report(cr2, 3000);
      cs.update(3100, RemoteSubs::kDropMs, ridge);
      const RemoteSubs::View c2 = cs.views().at(0);
      cumul = CK(std::abs(c1.pos.x - 3000) < 0.5f) && CK(std::abs(c1.pos.y - 501) < 0.5f) && CK(c1.stepped) &&
              CK(once) && CK(stateless) && CK(std::abs(c2.pos.x - 5100) < 0.5f) && CK(std::abs(c2.pos.y - 1) < 0.5f);
    }
    // A219: 0x11 into the proxy with the masks of FUN_004a2e90 / FUN_00526b00
    RemoteSubs::View pi;
    setProxyInfo(pi, "Zed", 0xFE, 0x1F, 0x3F, 0xFF);
    const bool info = CK(pi.city == 6) && CK(pi.rank == 15) && CK(pi.cityFlags == 0xF) && CK(pi.beaconFlags == 0x1F) &&
                      CK(pi.name == "Zed");
    // A223: FUN_0051e890 / FUN_004c59a0 - the angle fields from the rows, the follow towards the tower's
    bool towAngles = false;
    {
      int s3[3], u3[3], f3[3], a1 = 0, a2 = 0, a3 = 0;
      subAxes(600, 100 << 3, 50 << 3, s3, u3, f3);
      anglesFromRows(s3, f3, a1, a2, a3);
      int s4[3], u4[3], f4[3], b1 = 0, b2 = 0, b3 = 0;
      subAxes(2600, 0, 0, s4, u4, f4);  // heading behind (z < 0): 0x800 - asin(x), then + 0x1000
      anglesFromRows(s4, f4, b1, b2, b3);
      // asin(side.y) has the opposite sign of the roll FUN_0051e9c0 turns by (side.y = -sin(roll) cos(pitch)): the
      // original's FUN_0051e890 gives -roll, and FUN_0051eb30 rebuilds the rows with that (kept as in the original)
      const bool rows = CK(std::abs(a1 - 100) <= 2) && CK(std::abs(a2 + 50) <= 2) && CK(std::abs(a3 - 600) <= 2) &&
                        CK(std::abs(b3 - 2600) <= 2) && CK(b1 == 0) &&
                        CK(asin4096(1024) == 1024) && CK(asin4096(-512) == -341) && CK(asin4096(0) == 0);
      Vec3 fp{0, 0, 0};
      float fy = 0, fpitch = 0, fr = 0;
      int fa[3] = {0, 0, 0};
      // tower 3000 away, heading 1000 / 4096: T = max(distance (3000 - 400) / 250 s = 10400 ms, 1000 / 344 s) - one
      // 20 ms step turns trunc(1000 * 20 / 10400) = 1 unit, pitch / roll stay; later it hangs 400 below
      const bool notYet =
          !TestWorld::debugTowFollow(fp, fy, fpitch, fr, fa, {3000, 0, 0}, 1000 * 2 * kPiF / 4096, 0, 0, 20, 1);
      const bool turning = fa[2] > 0 && fa[2] < 1000 && fa[0] == 0 && fa[1] == 0;
      Vec3 hp{0, 0, 0};
      float hy = 0, hpitch = 0, hr = 0;
      int ha[3] = {0, 0, 0};
      const bool hooks =
          TestWorld::debugTowFollow(hp, hy, hpitch, hr, ha, {3000, 0, 0}, 1000 * 2 * kPiF / 4096, 0, 0, 20, 3000);
      towAngles = CK(rows) && CK(notYet) && CK(turning) && CK(hooks) && CK(std::abs(hp.x - 3000) < 1.0f) &&
                  CK(std::abs(hp.y + 400) < 1.0f);
    }
    // A268: a net copy runs its own phase (FUN_0052a550): radius 0 for 500 ms, unfolding for 4000 ms, full
    // until reeled in to 300, folding 3500 ms, then 0; without the owner's proxy it stands still
    bool netCopy = false;
    {
      TestWorld nw(*vfs);
      RemoteSubs::View owner;
      owner.station = 7;
      owner.pos = nw.subPos() + Vec3{0, 0, 20000};
      owner.shipClass = 3;
      nw.setRemoteSubs({owner});
      nw.syncRemoteWeapons(
          {World::RemoteWeapons{7, 5000, 0, {{WeaponType::Net, 9, owner.pos + Vec3{0, 0, 2500}, {0, 0, 1}, 0, 0}}}});
      const int r0 = nw.debugNetCopyRadius(7);
      nw.debugTickWeaponCopies(26);  // 500 ms + the switch: unfolding starts
      const int r1 = nw.debugNetCopyRadius(7);
      nw.debugTickWeaponCopies(200);  // 4000 ms open
      const int r2 = nw.debugNetCopyRadius(7);
      nw.debugTickWeaponCopies(100);  // reeled in (about 2000 cm, +40 cm/s per step up to 1000) and folding
      const int r3 = nw.debugNetCopyRadius(7);
      nw.debugTickWeaponCopies(400);
      const int r4 = nw.debugNetCopyRadius(7);
      TestWorld lone(*vfs);
      lone.syncRemoteWeapons(
          {World::RemoteWeapons{8, 5000, 0, {{WeaponType::Net, 3, lone.subPos(), {0, 0, 1}, 0, 0}}}});
      lone.debugTickWeaponCopies(300);
      netCopy = CK(r0 == 0) && CK(r1 >= 0 && r1 < 600) && CK(r2 == 600) && CK(r3 > 0 && r3 < 600) && CK(r4 == 0) &&
                CK(lone.debugNetCopyRadius(8) == 0) && CK(nw.debugNetCopyRadius(5) == -1);
    }
    remoteOk = CK(smoothing) && CK(bridge) && CK(drawn) && CK(heightClamp) && CK(jamNear) && CK(jamFar) && CK(cumul) &&
               CK(info) && CK(towAngles) && CK(netCopy);
    std::printf("remote: steps %.0f/%.0f/%.0f, drawn %d (%d px) %s\n", s0, s1, s2, world.remoteDrawn(), changed,
                remoteOk ? "ok" : "FAIL");
  }
}
